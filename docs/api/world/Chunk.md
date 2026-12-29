# Klasa Chunk

Klasa **`Chunk`** reprezentuje sześcienny fragment świata o wymiarach $32 \times 32 \times 32$ wokseli. Odpowiada za przechowywanie danych blokowych w płaskiej tablicy `std::array` indeksowanej widokiem C++23 `std::mdspan`, proceduralne generowanie terenu (`FastNoiseLite`), budowanie zoptymalizowanej siatki wierzchołków algorytmem [[algorithms/Greedy_Meshing|Greedy Meshing]] z podwójnym buforowaniem alokacji w [[api/renderer/MegaBuffer|MegaBuffer]] oraz serializację [[algorithms/Kompresja_RLE|RLE]].

Definicja klasy znajduje się w pliku [Chunk.h](../../../src/world/Chunk.h), a jej implementacja w [Chunk.cpp](../../../src/world/Chunk.cpp).

---

## 🏗️ Definicja Klasy (`Chunk.h`)

```cpp
namespace voxl
{
    enum class BlockType : uint8_t
    {
        Air   = 0,
        Grass = 1,
        Dirt  = 2,
        Stone = 3,
        Water = 6
    };

    struct Block
    {
        BlockType type;

        Block() : type(BlockType::Air) {}
        Block(const BlockType t) : type(t) {}

        bool operator==(const Block& other) const { return type == other.type; }
        bool operator!=(const Block& other) const { return type != other.type; }
        bool operator==(const BlockType t) const { return type == t; }
        bool operator!=(const BlockType t) const { return type != t; }

        operator BlockType() const { return type; }
    };

    class Chunk
    {
    public:
        static constexpr size_t CHUNK_SIZE = 32;

        Chunk(glm::vec3 position, MegaBuffer* vb, MegaBuffer* ib);
        Chunk(Chunk&&)            = delete;
        Chunk& operator=(Chunk&&) = delete;
        ~Chunk();

        void generateTerrain();

        [[nodiscard]] glm::vec3 getPosition() const { return m_position; }
        void setNeighbor(int32_t direction, const std::weak_ptr<Chunk>& neighbor);

        bool setBlock(int32_t x, int32_t y, int32_t z, Block block);
        [[nodiscard]] Block getBlock(int32_t x, int32_t y, int32_t z) const;

        bool save(const std::string& filepath);
        bool load(const std::string& filepath);
        void setDirty(bool dirty);
        void setSaveDirty(bool dirty);
        void setHighPriorityMesh(bool priority);
        [[nodiscard]] bool isDirty() const;
        [[nodiscard]] bool isSaveDirty() const;
        [[nodiscard]] bool isHighPriorityMesh() const;

        void buildMesh();
        void applyNewMesh();
        [[nodiscard]] bool isMeshReady() const;

        void setMeshing(bool m);
        [[nodiscard]] bool isMeshing() const;
        [[nodiscard]] uint32_t getIndexCount() const;

        [[nodiscard]] bool hasValidAllocation() const;
        [[nodiscard]] uint32_t getVertexOffset() const;
        [[nodiscard]] uint32_t getIndexOffset() const;

    private:
        glm::vec3 m_position;
        std::array<std::weak_ptr<Chunk>, 6> m_neighbors; // X-, X+, Y-, Y+, Z-, Z+

        std::array<Block, CHUNK_SIZE * CHUNK_SIZE * CHUNK_SIZE> m_blocks{};
        FastNoiseLite m_noise;

        std::atomic<bool> m_isMeshing{false};
        std::atomic<bool> m_meshReady{false};
        bool m_isDirty          = false;
        bool m_isSaveDirty      = false;
        bool m_highPriorityMesh = false;

        uint32_t m_indexCount    = 0u;
        uint32_t m_newIndexCount = 0u;

        MegaBuffer* m_megaVertexBuffer;
        MegaBuffer* m_megaIndexBuffer;
        std::optional<BlockAllocation> m_vertexAllocation;
        std::optional<BlockAllocation> m_indexAllocation;
        std::optional<BlockAllocation> m_newVertexAllocation;
        std::optional<BlockAllocation> m_newIndexAllocation;
    };
}
```

---

## 🔑 Kluczowe Elementy i Metody

### 1. Struktura danych blokowych (`1 B` na woksel, `std::mdspan`)
* `Block` ma rozmiar **1 bajta** (wyłącznie `BlockType type`, bez zbędnych pól).
* Wszystkie $32^3 = 32\ 768$ bloków przechowywane są ciągle w pamięci w `std::array<Block, 32768> m_blocks` (32 KB), a w metodach `generateTerrain()`, `setBlock()` i `getBlock()` indeksowane trójwymiarowo przez widok `std::mdspan<Block, std::extents<size_t, CHUNK_SIZE, CHUNK_SIZE, CHUNK_SIZE>>`.

### 2. Sąsiedztwo (`m_neighbors`) i bezszwowy `getBlock()`
* Tablica `std::array<std::weak_ptr<Chunk>, 6> m_neighbors` przechowuje słabe referencje do sąsiadów w kolejności `X-, X+, Y-, Y+, Z-, Z+` (zgodnej z `NEIGHBOR_DIRECTIONS` w [[api/world/WorldTypes|WorldTypes]]).
* Gdy `getBlock(x, y, z)` otrzyma współrzędną poza przedziałem `[0, 31]`, blokuje (`lock()`) odpowiedniego sąsiada i odpytuje brzegowy blok po jego stronie (lub zwraca `BlockType::Air`, jeśli sąsiad nie istnieje). Dzięki temu [[algorithms/Greedy_Meshing|Greedy Meshing]] eliminuje niewidoczne ściany na granicach chunków.
* `setBlock(x, y, z, block)` aktualizuje woksel w zakresie `[0, 31]` i jeśli typ uległ zmianie, ustawia `m_isDirty = true`, `m_isSaveDirty = true` oraz `m_highPriorityMesh = true`.

### 3. `void generateTerrain()`
Generuje teren za pomocą `FastNoiseLite` (`NoiseType_OpenSimplex2`, `frequency = 0.003f`), iterując po parach `(x, z)` przez `std::views::cartesian_product`. Mapuje wartość szumu na wysokość `terrainHeight` w przedziale `15..75` wokseli i wypełnia kolumnę: wierzch `Grass`, 3 warstwy `Dirt`, poniżej `Stone`, powyżej `Air`. Ustawia `m_isDirty = true` i `m_isSaveDirty = true`.

### 4. Podwójne buforowanie siatki (`buildMesh()` → `applyNewMesh()`)
* **`buildMesh()`** (wykonywana na wątku roboczym [[api/utils/ThreadPool|ThreadPool]]): uruchamia [[algorithms/Greedy_Meshing|Greedy Meshing]], alokuje nowe bloki w `m_megaVertexBuffer` i `m_megaIndexBuffer` z użyciem `std::optional::and_then` oraz `std::span`, zapisuje je w `m_newVertexAllocation` / `m_newIndexAllocation` oraz `m_newIndexCount`, a na końcu ustawia atomową flagę `m_meshReady = true`.
* **`applyNewMesh()`** (wykonywana w głównym wątku przez [[api/world/ChunkManager|ChunkManager]]): zwalnia stare alokacje `m_vertexAllocation` / `m_indexAllocation`, podmienia je na nowe, aktualizuje `m_indexCount` i resetuje `m_meshReady` oraz `m_isMeshing`.
* **`~Chunk()`**: zwalnia aktywne alokacje `m_vertexAllocation` i `m_indexAllocation` z [[api/renderer/MegaBuffer|MegaBuffer]] (bezpiecznie wywoływany po 3-klatkowym opóźnieniu GC).

### 5. `bool save(const std::string& filepath)` i `bool load(const std::string& filepath)`
Zapisuje i odczytuje płaską tablicę `m_blocks` w formacie [[algorithms/Kompresja_RLE|RLE]] (`[BlockType (1 B)][count (4 B)]`). `save()` pomija zapis, jeśli `!m_isSaveDirty`.

---

## 🔗 Relacje z Innymi Klasami Skarbca

* **[[api/world/ChunkManager|ChunkManager]]** — zarządza czasem życia chunków (`std::shared_ptr<Chunk>`), łączy sąsiadów (`setNeighbor`), kolejkuje `buildMesh()` i wywołuje `applyNewMesh()`.
* **[[api/renderer/MegaBuffer|MegaBuffer]]** — dostarcza `std::optional<BlockAllocation>` dla geometrii wierzchołków i indeksów GPU.
* **[[api/renderer/passes/GpuCullingPass|GpuCullingPass]]** — odczytuje `getPosition()`, `getIndexCount()`, `hasValidAllocation()`, `getVertexOffset()` i `getIndexOffset()` do budowania komend indirect draw i AABB.
* **[[algorithms/Greedy_Meshing|Greedy Meshing]]** oraz **[[algorithms/Kompresja_RLE|Kompresja RLE]]** — szczegółowy opis algorytmów zaimplementowanych w `Chunk.cpp`.
