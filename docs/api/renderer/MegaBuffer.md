# Klasa MegaBuffer

Klasa **`MegaBuffer`** realizuje niestandardowy pod-alokator pamięci wierzchołków i indeksów po stronie GPU. Zamiast tworzyć osobny obiekt `VkBuffer` dla każdego [[api/world/Chunk|chunku]] świata (co prowadziłoby do tysięcy alokacji VMA, przełączania bindingów i fragmentacji pamięci), silnik prealokuje dwa ogromne, ciągłe bufory i przydziela z nich mniejsze zakresy za pomocą wielowątkowo bezpiecznego algorytmu **First-Fit** z natychmiastową koalescencją wolnych bloków.

* **Nagłówek:** [MegaBuffer.h](../../../src/renderer/MegaBuffer.h)
* **Implementacja:** [MegaBuffer.cpp](../../../src/renderer/MegaBuffer.cpp)

---

## 🏗️ Definicja Klasy (`MegaBuffer.h`)

```cpp
namespace voxl
{
    struct BlockAllocation
    {
        uint32_t offset = 0u;
        uint32_t size   = 0u;
    };

    class MegaBuffer
    {
    public:
        MegaBuffer(VmaAllocator allocator, VkDeviceSize capacity, VkBufferUsageFlags usage);
        ~MegaBuffer();

        std::optional<BlockAllocation> allocate(uint32_t size);
        void free(const BlockAllocation& block);

        template <typename T>
        void upload(const BlockAllocation& block, std::span<const T> data) const
        {
            if (data.empty())
                return;
            const size_t bytesToCopy = data.size_bytes();
            if (bytesToCopy > block.size)
                throw std::runtime_error("Upload data exceeds block size!");
            std::memcpy(static_cast<char*>(m_mappedData) + block.offset, data.data(), bytesToCopy);
        }

        [[nodiscard]] VkBuffer getBuffer() const { return m_buffer; }

    private:
        VmaAllocator m_allocator;
        VkBuffer m_buffer          = VK_NULL_HANDLE;
        VmaAllocation m_allocation = VK_NULL_HANDLE;
        void* m_mappedData         = nullptr;

        std::list<BlockAllocation> m_freeBlocks;
        std::mutex m_mutex;
    };
} // namespace voxl
```

---

## 🔑 Kluczowe Metody i Mechanizmy

### 1. Konstruktor `MegaBuffer(VmaAllocator allocator, VkDeviceSize capacity, VkBufferUsageFlags usage)`
Tworzy pojedynczy, wyłączny (`VK_SHARING_MODE_EXCLUSIVE`) bufor Vulkan o rozmiarze `capacity` przy użyciu biblioteki **VMA** ([VmaUsage.cpp](../../../src/renderer/VmaUsage.cpp)):
* Flagi alokacji: `VMA_MEMORY_USAGE_CPU_TO_GPU` oraz `VMA_ALLOCATION_CREATE_MAPPED_BIT` (pamięć jest **trwale zmapowana** — wskaźnik `m_mappedData` pozostaje ważny przez cały czas życia obiektu).
* Inicjalizuje listę wolnych bloków `m_freeBlocks` jednym blokiem `{ .offset = 0u, .size = static_cast<uint32_t>(capacity) }`.
* Destruktor `~MegaBuffer()` bezpiecznie zwalnia zasób przez `vmaDestroyBuffer()`.

### 2. Alokacja `std::optional<BlockAllocation> allocate(uint32_t size)`
* Zwraca `std::nullopt`, jeśli `size == 0` lub brakuje odpowiednio dużego ciągłego wolnego bloku (Out of Memory).
* Chroniona blokadą `std::scoped_lock lock(m_mutex)` — bezpieczna do wywołania równolegle z wielu wątków [[api/utils/ThreadPool|ThreadPool]] podczas budowania siatek chunków.
* Stosuje strategię **First-Fit**: znajduje pierwszy blok spełniający `it->size >= size`. Jeśli pasuje idealnie, usuwa wpis z `m_freeBlocks`; w przeciwnym razie przesuwa `it->offset += size` i zmniejsza `it->size -= size`.

### 3. Zwalnianie i Koalescencja `void free(const BlockAllocation& block)`
Lista `m_freeBlocks` jest utrzymywana w kolejności rosnącej według `offset`:
1. Wyszukuje miejsce wstawienia za pomocą `std::ranges::find_if` (pierwszy blok z `fb.offset > block.offset`) — koszt $O(N)$ względem liczby dziur — i wstawia `block`.
2. Sprawdza sąsiada z prawej (`std::next(it)`) w czasie $O(1)$: jeśli `it->offset + it->size == next->offset`, scala oba bloki i usuwa `next`.
3. Sprawdza sąsiada z lewej (`std::prev(it)`) w czasie $O(1)$: jeśli `prev->offset + prev->size == it->offset`, scala oba bloki i usuwa `it`.

### 4. Bezpieczny Upload `template <typename T> void upload(const BlockAllocation& block, std::span<const T> data) const`
Nowoczesna, typowana metoda C++23 oparta na `std::span<const T>`:
* Jeśli `data.empty()`, natychmiast wraca.
* Weryfikuje granice alokacji (`data.size_bytes() > block.size` rzuca `std::runtime_error`).
* Kopiuje bajty bezpośrednio pod `static_cast<char*>(m_mappedData) + block.offset` przez `std::memcpy`.

---

## 🔄 Cykl Życia Alokacji i Koalescencji

```mermaid
sequenceDiagram
    autonumber
    participant C as "Chunk (watek roboczy)"
    participant MB as "MegaBuffer (CPU)"
    participant List as "m_freeBlocks (posortowana lista)"
    participant GPU as "Pamiec VRAM/PCIe (m_mappedData)"

    C->>MB: allocate(size)
    MB->>List: lock(m_mutex) i wyszukanie First-Fit
    alt Znaleziono blok
        List-->>MB: przyciecie lub usuniecie wolnego bloku
        MB-->>C: std::optional z BlockAllocation
        C->>MB: upload(alloc, std::span)
        MB->>GPU: std::memcpy pod m_mappedData + offset
    else Brak wystarczajacej luki
        MB-->>C: std::nullopt
    end

    Note over C,GPU: Po usunieciu chunka (po 3 klatkach GC w ChunkManager)
    C->>MB: free(block)
    MB->>List: insert w posortowanej pozycji (std::ranges::find_if)
    MB->>List: scalenie z std::next i std::prev w czasie O(1)
```

---

## ⚙️ Konfiguracja w [[api/renderer/Renderer|Renderer]]

Klasa [[api/renderer/Renderer|Renderer]] tworzy dwie globalne instancje `MegaBuffer`:

| Instancja | Pojemność | Bazowe flagi `VkBufferUsageFlags` | Dodatkowe flagi przy wsparciu Ray Tracingu |
| :--- | :---: | :--- | :--- |
| `m_megaVertexBuffer` | **512 MB** | `VERTEX_BUFFER_BIT \| STORAGE_BUFFER_BIT` | `ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR \| SHADER_DEVICE_ADDRESS_BIT` |
| `m_megaIndexBuffer` | **256 MB** | `INDEX_BUFFER_BIT \| STORAGE_BUFFER_BIT` | `ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR \| SHADER_DEVICE_ADDRESS_BIT` |

Dodatkowo oba bufory są:
* Rejestrowane jako Storage Buffers w globalnej puli [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]] (`m_megaVertexBindlessIndex`, `m_megaIndexBindlessIndex`) oraz wyrejestrowywane podczas `Renderer::cleanup()`.
* Udostępniane bezpośrednio jako SSBO (`binding = 4` i `binding = 5`) oraz źródło adresów BDA dla bezkopiowych struktur Triangle BLAS w [[api/renderer/passes/VoxelGIPass|VoxelGIPass]].

> [!IMPORTANT]
> Ponieważ `MegaBuffer` używa pamięci `VMA_MEMORY_USAGE_CPU_TO_GPU` (host-visible), nie wymaga jawnego staging bufora przy uploadzie siatki z wątków roboczych, ale przeniesienie buforów do `DeviceLocal` z transferem przez dedykowaną kolejkę `QueueType::Transfer` jest jedną z kluczowych optymalizacji zaplanowanych w [[planning/Roadmap|Roadmapie]].

---

## 🔗 Powiązania w Skarbcu

* [[api/renderer/Renderer|Renderer]] — właściciel instancji `m_megaVertexBuffer` i `m_megaIndexBuffer`.
* [[api/world/Chunk|Chunk]] — alokuje, podwójnie buforuje (`m_newVertexAllocation` / `m_newIndexAllocation`) i zwalnia zakresy wierzchołków oraz indeksów.
* [[api/world/ChunkManager|ChunkManager]] — opóźnia destrukcję chunków o 3 klatki (`GARBAGE_COLLECTION_DELAY_FRAMES`), zapewniając bezpieczne zwalnianie pamięci w `MegaBuffer`.
* [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] — wylicza `firstIndex = indexOffset / sizeof(uint32_t)` oraz `vertexOffset = vertexOffset / sizeof(Vertex)` dla komend MDI.
* [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] — używa `MegaBuffer` jako zero-copy źródła trójkątów do budowy BLAS oraz odczytu atrybutów w [voxel_gi.rchit](../../../shaders/voxel_gi.rchit).
* [[algorithms/Greedy_Meshing|Greedy Meshing]] — algorytm generujący geometrię zapisywaną w `MegaBuffer`.
