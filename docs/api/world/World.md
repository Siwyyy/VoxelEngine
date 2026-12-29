# Klasa World

Klasa **`World`** stanowi wysokopoziomową fasadę świata wokselowego w silniku [[api/core/VoxelEngine|VoxelEngine]]. Koordynuje cykl życia świata (zapis, wczytywanie, przełączanie katalogu zapisu), konfiguruje parametry streamingu (`m_renderDistance = 24`, `m_memoryLimitGB = 8.0f`, interwał `CHUNK_UPDATE_INTERVAL = 0.1f`), deleguje zarządzanie chunkami do [[api/world/ChunkManager|ChunkManager]] oraz obsługuje interakcję gracza z wokselami za pomocą [[api/world/VoxelRaycaster|VoxelRaycaster]].

Definicja klasy znajduje się w pliku [World.h](../../../src/world/World.h), a jej implementacja w [World.cpp](../../../src/world/World.cpp).

---

## 🏗️ Definicja Klasy (`World.h`)

```cpp
namespace voxl
{
    class Renderer;

    class World
    {
    public:
        World() = delete;
        explicit World(Renderer* renderer);
        World(const World&)     = delete;
        World(World&&) noexcept = delete;
        ~World() noexcept;
        World& operator=(const World&)     = delete;
        World& operator=(World&&) noexcept = delete;

        void update(const glm::vec3& cameraPos, const glm::vec3& cameraFront, float deltaTime);
        void processPlayerInteraction(const glm::vec3& cameraPos, const glm::vec3& cameraFront, bool leftClick, bool rightClick);

        void saveWorld();
        void loadWorld();

        void changeWorld(const std::string& newPath);
        [[nodiscard]] const std::string& getWorldPath() const { return m_worldPath; }

        void setRenderDistance(int32_t distance) { m_renderDistance = distance; }
        [[nodiscard]] int32_t getRenderDistance() const { return m_renderDistance; }

        void setBlockAt(int32_t x, int32_t y, int32_t z, Block block);
        [[nodiscard]] Block getBlockAt(int32_t x, int32_t y, int32_t z) const;

        void saveAllChunks() const;
        [[nodiscard]] const std::vector<Chunk*>& getActiveChunks() const { return m_chunkManager.getActiveChunks(); }

        [[nodiscard]] size_t getQueuedChunksCount() const { return m_chunkManager.getQueuedChunksCount(); }
        [[nodiscard]] size_t getChunksToDeleteCount() const { return m_chunkManager.getChunksToDeleteCount(); }

        void setMemoryLimitGB(float limit) { m_memoryLimitGB = limit; }
        [[nodiscard]] float getMemoryLimitGB() const { return m_memoryLimitGB; }
        [[nodiscard]] float getEstimatedMemoryUsageGB() const { return m_chunkManager.getEstimatedMemoryUsageGB(); }

    private:
        std::string m_worldPath  = "saves/world1/";
        int32_t m_renderDistance = 24;
        float m_memoryLimitGB    = 8.0f;
        float m_updateTimer      = 0.0f;

        ChunkManager m_chunkManager;
    };
}
```

---

## 🔑 Kluczowe Metody i Ich Rola

### 1. `World(Renderer* renderer)` i `~World() noexcept`
* Konstruktor przekazuje wskaźnik `Renderer*` do `m_chunkManager` i wywołuje `loadWorld()`, tworząc katalog `m_worldPath` (`"saves/world1/"`) oraz uruchamiając pulę wątków [[api/utils/ThreadPool|ThreadPool]].
* Destruktor jest `noexcept` — bezpiecznie wywołuje `saveWorld()` wewnątrz bloku `try/catch`, zapisując zmodyfikowane chunki przed zamknięciem aplikacji.

### 2. `void update(const glm::vec3& cameraPos, const glm::vec3& cameraFront, float deltaTime)`
Wywoływana w każdej klatce z [[api/core/VoxelEngine|VoxelEngine]]. Akumuluje `deltaTime` w `m_updateTimer` i co `CHUNK_UPDATE_INTERVAL` (`0.1f` s) ustawia flagę `shouldStreamChunks = true`, po czym deleguje aktualizację do `m_chunkManager.update(...)`.

### 3. `void processPlayerInteraction(const glm::vec3& cameraPos, const glm::vec3& cameraFront, bool leftClick, bool rightClick)`
Jeśli wciśnięty jest lewy lub prawy przycisk myszy, wywołuje [[api/world/VoxelRaycaster|VoxelRaycaster]]::castRay() (z domyślnym zasięgiem `60.0f` wokseli = `3.0 m`):
* **Lewy przycisk (`leftClick`)**: niszczy trafiony blok (`m_chunkManager.setBlockAt(hitPos, Block(BlockType::Air))`).
* **Prawy przycisk (`rightClick`)**: stawia `BlockType::Stone` w `hit->placePos`, o ile nie pokrywa się ono z wokslem zajmowanym przez kamerę (`worldToVoxelCoord(cameraPos)`).

### 4. `saveWorld()`, `loadWorld()`, `changeWorld(const std::string& newPath)`, `saveAllChunks()`
* `saveWorld()` — zatrzymuje pulę wątków, synchronizuje GPU, zapisuje brudne chunki i czyści pamięć poprzez `m_chunkManager.shutdown(m_worldPath)`, zerując `m_updateTimer`.
* `loadWorld()` — tworzy katalog zapisu (`std::filesystem::create_directories`), zeruje `m_updateTimer` i inicjalizuje `ThreadPool` w `m_chunkManager`.
* `changeWorld()` — zamyka obecny świat (`saveWorld()`), zmienia `m_worldPath` i wywołuje `loadWorld()`.
* `saveAllChunks()` — zapisuje wszystkie załadowane, brudne chunki bez wyładowywania świata.

### 5. Zarządzanie blokami i telemetria pamięci
* `setBlockAt(x, y, z, block)` / `getBlockAt(x, y, z)` — bezpośrednie delegowanie do `m_chunkManager`.
* `getActiveChunks()` — zwraca posortowaną front-to-back listę gotowych do renderowania wskaźników `Chunk*` dla [[api/renderer/Renderer|Renderer]].
* `getQueuedChunksCount()`, `getChunksToDeleteCount()`, `getMemoryLimitGB()`, `setMemoryLimitGB()`, `getEstimatedMemoryUsageGB()` — statystyki i konfiguracja prezentowane w panelach diagnostycznych [[api/renderer/ImGuiLayer|ImGuiLayer]].

---

## 🔗 Relacje z Innymi Klasami Skarbca

* **[[api/world/ChunkManager|ChunkManager]]** — wewnętrzny zarządca chunków, wątków i zasobów GPU.
* **[[api/world/VoxelRaycaster|VoxelRaycaster]]** — bezstanowy rzutnik promieni DDA wywoływany przy kliknięciu myszą.
* **[[api/world/WorldTypes|WorldTypes]]** — stałe (`CHUNK_UPDATE_INTERVAL`, `VOXEL_SIZE`) i konwersje współrzędnych (`worldToVoxelCoord`).
* **[[api/renderer/Renderer|Renderer]]** — odbiorca wektora `getActiveChunks()` oraz dostawca buforów [[api/renderer/MegaBuffer|MegaBuffer]].
* **[[architecture/System_Swiata_i_Chunki|System Świata i Chunki]]** — opis architektury całego modułu świata.
