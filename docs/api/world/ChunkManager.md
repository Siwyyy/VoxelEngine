# Klasa ChunkManager

Klasa **`ChunkManager`** jest centralnym zarządcą pamięci i cyklu życia [[api/world/Chunk|chunków]] w silniku [[api/core/VoxelEngine|VoxelEngine]]. Przejmuje całą niskopoziomową logikę wielowątkowego streamowania, priorytetowego budowania siatek w [[api/utils/ThreadPool|ThreadPool]], wiązania sąsiadów, limitowania pamięci RAM, sortowania aktywnych chunków oraz bezpiecznego, opóźnionego zwalniania zasobów GPU.

Definicja klasy znajduje się w pliku [ChunkManager.h](../../../src/world/ChunkManager.h), a jej implementacja w [ChunkManager.cpp](../../../src/world/ChunkManager.cpp).

---

## 🏗️ Definicja Klasy (`ChunkManager.h`)

```cpp
namespace voxl
{
    class Renderer;

    class ChunkManager
    {
    public:
        explicit ChunkManager(Renderer* renderer);
        ChunkManager(const ChunkManager&)     = delete;
        ChunkManager(ChunkManager&&) noexcept = delete;
        ~ChunkManager() noexcept;
        ChunkManager& operator=(const ChunkManager&)     = delete;
        ChunkManager& operator=(ChunkManager&&) noexcept = delete;

        void initializeThreadPool();
        void shutdown(const std::string& worldPath);

        void update(const glm::vec3& cameraPos,
                    const glm::vec3& cameraFront,
                    const std::string& worldPath,
                    int32_t renderDistance,
                    float memoryLimitGB,
                    bool shouldStreamChunks);

        void setBlockAt(int32_t x, int32_t y, int32_t z, Block block);
        [[nodiscard]] Block getBlockAt(int32_t x, int32_t y, int32_t z) const;

        void saveAllChunks(const std::string& worldPath) const;

        [[nodiscard]] const std::vector<Chunk*>& getActiveChunks() const noexcept;
        [[nodiscard]] size_t getQueuedChunksCount() const noexcept;
        [[nodiscard]] size_t getChunksToDeleteCount() const;
        [[nodiscard]] float getEstimatedMemoryUsageGB() const;

    private:
        struct ChunkGarbage
        {
            std::shared_ptr<Chunk> chunk;
            uint64_t frameRemoved = 0u;
        };

        // ... metody pomocnicze potoku streamingu i meshingu ...

        static constexpr size_t MAX_IN_FLIGHT_CHUNKS = 1024;
    };
}
```

> [!IMPORTANT]
> Pole `std::unique_ptr<ThreadPool> m_threadPool` jest świadomie zadeklarowane **jako ostatnie** w klasie (oraz czyszczone w `stopThreadPool()` w destruktorze), aby wszystkie wątki robocze zostały zatrzymane i dołączone przed zniszczeniem współdzielonych kontenerów i muteksu `m_deletionMutex`.

---

## 🔄 Przepływ Aktualizacji w Klatce (`update()`)

Metoda `update()` realizuje w każdej klatce uporządkowaną sekwencję kroków:

```mermaid
flowchart TD
    U["ChunkManager::update()"] --> M["1. processMeshingAndReadyChunks()"]
    M --> A["2. Aktualizacja atomowych koordynatow gracza i renderDistance"]
    A --> GC["3. collectGarbage() (opoznienie 3 klatek)"]
    GC --> Cond{"shouldStreamChunks?"}
    Cond -- "Tak (co 0.1 s)" --> S["4. streamChunks(): unload + rebuildSpawnQueue + queueMissingChunks"]
    Cond -- "Nie" --> F["5. collectReadyFutures()"]
    S --> F
    F --> R["6. rebuildActiveChunks() (sortowanie Front-to-Back)"]
```

### Szczegóły kluczowych etapów:

1. **`processMeshingAndReadyChunks()`**:
   * Sprawdza `m_meshingChunks` — dla chunków z `isMeshReady() == true` wywołuje `applyNewMesh()` i aktualizuje zbiór `m_activeChunkSet` (oznacza `m_activeChunksDirty = true`).
   * Przegląda `m_dirtyChunks` — dla wolnych chunków zleca `chunk->buildMesh()` w `m_threadPool->enqueueWithPriority()` z priorytetem **`0`** (gdy `isHighPriorityMesh()`, np. po kliknięciu gracza) lub **`50`** (zwykły streaming).
2. **`collectGarbage()`**:
   * Inkrementuje `m_frameCount` i pod osłoną `m_deletionMutex` usuwa z `m_chunksToDelete` wpisy, dla których `m_frameCount - frameRemoved > GARBAGE_COLLECTION_DELAY_FRAMES` (`3`). Dopiero wtedy destruktor `Chunk` zwalnia bloki w [[api/renderer/MegaBuffer|MegaBuffer]].
3. **`streamChunks()`**:
   * Gdy zmieni się `playerChunk` lub `renderDistance`:
     * `unloadOutOfRangeChunks()` usuwa z `m_chunkMap` chunki niespełniające `isChunkInRange()` i zleca ich zapis w tle; po zapisie trafiają do `m_chunksToDelete`.
     * `rebuildSpawnQueue()` buduje listę brakujących chunków w zasięgu i sortuje ją malejąco według kosztu `score = dist * (2.0f - dot)` (gdzie `dot` to iloczyn skalarny kierunku do chunku i `cameraFront`), dzięki czemu najbliższe chunki przed kamerą są zdejmowane z końca wektora w $O(1)$.
   * `queueMissingChunks()` uruchamia zadania ładowania/generowania (domyślny priorytet `100`), dopóki `m_chunkFutures.size() < MAX_IN_FLIGHT_CHUNKS` (`1024`) oraz `getEstimatedMemoryUsageGB() < memoryLimitGB`. Wątki sprawdzają atomowo `isChunkOutOfRangeAsync()` przed i po generacji, aby natychmiast anulować nieaktualne chunki.
4. **`collectReadyFutures()`**:
   * Bez blokowania (`wait_for(0s)`) odbiera gotowe `std::shared_ptr<Chunk>`, wstawia je do `m_chunkMap`, wiąże z sąsiadami w `linkNeighbors()` i oznacza jako brudne (`markChunkDirty()`).
5. **`rebuildActiveChunks()`**:
   * Gdy zmienił się zbiór aktywnych chunków lub chunk gracza, przebudowuje `m_activeChunks` i sortuje je **od najbliższego do najdalszego** (`dot(dA, dA) < dot(dB, dB)`) pod sprzętowy Early-Z.

---

## 🧱 Edycja Bloków i Granice Chunków

* **`setBlockAt(x, y, z, block)`**: przelicza współrzędne przez `voxelToChunkCoord()` i `voxelToLocalCoord()`, modyfikuje blok w docelowym chunku, oznacza go w `m_dirtyChunks` oraz wywołuje `notifyNeighborBoundaries()`. Jeśli edytowany woksel leży na granicy (`0` lub `CHUNK_SIZE - 1`), sąsiedni chunk również otrzymuje `markChunkDirty()` i `setHighPriorityMesh(true)` (priorytet `0`).
* **`getBlockAt(x, y, z)`**: odpytuje odpowiedni chunk z `m_chunkMap`, a dla niezaładowanych współrzędnych zwraca `BlockType::Air`.
* **`shutdown(worldPath)`**: zatrzymuje pulę wątków, wywołuje `m_renderer->deviceWaitIdle()`, zapisuje wszystkie brudne chunki (`saveAllChunks`) i czyści wszystkie mapy oraz kolejkę GC.

---

## 🔗 Relacje z Innymi Klasami Skarbca

* **[[api/world/World|World]]** — właściciel i fasada wywołująca `ChunkManager`.
* **[[api/world/Chunk|Chunk]]** — zarządzane instancje `std::shared_ptr<Chunk>`.
* **[[api/world/WorldTypes|WorldTypes]]** — `ChunkCoord`, `ChunkCoordHash`, `NEIGHBOR_DIRECTIONS`, `isChunkInRange()`, `makeChunkFilePath()`.
* **[[api/utils/ThreadPool|ThreadPool]]** — priorytetowa pula wątków (`0`, `50`, `100`).
* **[[api/world/VoxelRaycaster|VoxelRaycaster]]** — odpytuje `ChunkManager::getBlockAt()` podczas marszu DDA.
* **[[api/renderer/Renderer|Renderer]]** — udostępnia `MegaBuffer*` oraz synchronizację `deviceWaitIdle()`.
