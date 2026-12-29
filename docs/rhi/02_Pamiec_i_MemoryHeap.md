# Pamięć GPU i `MemoryHeap`

**Powrót do:** [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI]] | [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]]

Klasa `voxl::rhi::MemoryHeap` zarządza dużymi, jawnymi blokami fizycznej pamięci GPU (stertami) alokowanymi przez bibliotekę **VMA** (*Vulkan Memory Allocator*). Stanowi fundament pod **Placed Resources** (zasoby umieszczane pod jawnym offsetem w istniejącej pamięci) oraz **aliasing pamięci tymczasowej** w [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]].

**Pliki źródłowe:**
- [MemoryHeap.h](../../src/renderer/RHI/MemoryHeap.h)
- [MemoryHeap.cpp](../../src/renderer/RHI/MemoryHeap.cpp)

---

## 1. Model Alokacji i Współpraca z VMA

`MemoryHeap` łączy jedną dedykowaną alokację fizycznej pamięci `VkDeviceMemory` z opcjonalnym wirtualnym alokatorem podbloków `VmaVirtualBlock`. Dzięki temu warstwa wyższa może wybrać jeden z dwóch trybów bindowania zasobów:

```mermaid
flowchart LR
    Desc["MemoryHeapDesc (sizeInBytes, memoryType, memoryTypeBits)"] --> Init["MemoryHeap::initialize()"]
    Init --> VmaAlloc["vmaAllocateMemory (DEDICATED_MEMORY_BIT, alignment 64 KiB)"]
    Init --> VBlock["vmaCreateVirtualBlock (size = m_size)"]

    VmaAlloc --> DevMem["VkDeviceMemory (m_backingMemory + m_baseOffset)"]

    subgraph ModeA["Tryb 1: Sub-alokacja dynamiczna"]
        AllocVirt["allocateVirtualSpace(size, align)"] --> BindVirt["bindBufferToHeap / bindImageToHeap"]
    end

    subgraph ModeB["Tryb 2: Jawny offset (RenderGraph Aliasing)"]
        OffsetCalc["RenderGraph: algorytm pakowania przedziałów"] --> BindOff["bindBufferAtOffset / bindImageAtOffset"]
    end

    VBlock --> AllocVirt
    BindVirt --> DevMem
    BindOff --> DevMem
```

### Mapowanie `MemoryType` na flagi VMA

Podczas wywołania `MemoryHeap::initialize(VmaAllocator allocator, VkDevice device, const MemoryHeapDesc& desc)` budowana jest struktura `VkMemoryRequirements` z:
- `size = desc.sizeInBytes`,
- `alignment = 65536u` (64 KiB — bezpieczne wyrównanie bazowe dla tekstur optymalnych i buforów),
- `memoryTypeBits = (desc.memoryTypeBits != 0u) ? desc.memoryTypeBits : 0xFFFFFFFFu`.

Każda sterta otrzymuje flagę `VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT`, a typ pamięci z [RHITypes.h](../../src/renderer/RHI/RHITypes.h) mapowany jest następująco:

| `MemoryType` | `VmaMemoryUsage` | Dodatkowe flagi VMA | Trwałe mapowanie CPU |
| :--- | :--- | :--- | :---: |
| `MemoryType::DeviceLocal` | `VMA_MEMORY_USAGE_GPU_ONLY` | brak | Nie (`map()` zwraca `nullptr`) |
| `MemoryType::HostVisible` | `VMA_MEMORY_USAGE_CPU_TO_GPU` | `VMA_ALLOCATION_CREATE_MAPPED_BIT` | Tak (`m_persistentlyMapped = true`) |
| `MemoryType::HostReadback` | `VMA_MEMORY_USAGE_GPU_TO_CPU` | `VMA_ALLOCATION_CREATE_MAPPED_BIT` | Tak (`m_persistentlyMapped = true`) |

Jeśli pole `desc.debugName` nie jest równe `nullptr`, sterta zostaje nazwana przez `vmaSetAllocationName()` (widoczne w raportach VMA i narzędziach profilujących). Pole `desc.nodeMask` nie jest używane (silnik pracuje na pojedynczym GPU).

> [!NOTE] Bezpieczeństwo RAII i semantyka przenoszenia
> `MemoryHeap` ma usunięty konstruktor kopiujący i operator przypisania kopiującego, a implementuje pełną semantykę przenoszenia (`std::exchange`), dzięki czemu obiekty mogą być bezpiecznie przechowywane w `ResourcePool<MemoryHeapHandle, MemoryHeap>` wewnątrz [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanDevice]]. Destruktor automatycznie wywołuje `destroy()`, zwalniając najpierw `VmaVirtualBlock`, następnie (jeśli mapowanie nie było trwałe) wywołując `vmaUnmapMemory()`, a na końcu `vmaFreeMemory()`.

---

## 2. API Wirtualnej Sub-alokacji i Placed Resources

| Metoda | Opis działania |
| :--- | :--- |
| `initialize(allocator, device, desc)` | Waliduje uchwyty i `sizeInBytes > 0`, alokuje dedykowaną pamięć VMA i tworzy `VmaVirtualBlock`. W razie błędu sprząta częściowe zasoby i zwraca `RHIError::ValidationFailed`, `OutOfMemory` lub `InitializationFailed`. |
| `allocateVirtualSpace(size, alignment, outOffset)` | Wywołuje `vmaVirtualAllocate()` na `m_virtualBlock`, zwracając `Result<VmaVirtualAllocation>` i opcjonalnie zapisując obliczony offset w `*outOffset`. |
| `freeVirtualSpace(allocation)` | Zwalnia podblok w `VmaVirtualBlock` poprzez `vmaVirtualFree()`. |
| `bindBufferToHeap(buffer, virtualAlloc)` | Pobiera offset z `vmaGetVirtualAllocationInfo()` i deleguje do `bindBufferAtOffset()`. |
| `bindBufferAtOffset(buffer, offset)` | Wywołuje bezpośrednio `vkBindBufferMemory(m_device, buffer, m_backingMemory, m_baseOffset + offset)`. |
| `bindImageToHeap(image, virtualAlloc)` | Pobiera offset z `vmaGetVirtualAllocationInfo()` i deleguje do `bindImageAtOffset()`. |
| `bindImageAtOffset(image, offset)` | Wywołuje bezpośrednio `vkBindImageMemory(m_device, image, m_backingMemory, m_baseOffset + offset)`. |
| `map()` / `unmap()` | Dla `DeviceLocal` `map()` zawsze zwraca `nullptr`. Dla `HostVisible`/`HostReadback` zwraca istniejący wskaźnik z trwałego mapowania lub wywołuje `vmaMapMemory()`. `unmap()` odmapowuje pamięć tylko wtedy, gdy `!m_persistentlyMapped`. |
| `getDeviceMemory()`, `getSize()`, `isMapped()` | Lekkie akcesory stanu sterty. |

---

## 3. Integracja z `VulkanDevice` i `RenderGraph`

W [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanDevice]] zarządzanie stertami odbywa się przez pulę `m_memoryHeaps` oraz metody interfejsu `IDevice`:
- `allocateMemoryHeap(desc)` — tworzy `MemoryHeap` i zwraca `MemoryHeapHandle`,
- `freeMemoryHeap(handle)` — usuwa uchwyt z puli i przekazuje obiekt `MemoryHeap` do **kolejki opóźnionego usuwania** (`m_deletionQueues[m_currentFrameIndex]`), dzięki czemu sterta nigdy nie zostanie zwolniona, dopóki GPU nie zakończy bieżącej klatki,
- `createPlacedBuffer(desc, heap, offset)` — tworzy `VkBuffer` bez alokacji VMA (`vkCreateBuffer`), wiąże go przez `heap->bindBufferAtOffset(vkBuffer, offset)` i oznacza zasób flagą `isPlaced = true`,
- `createPlacedTexture(desc, heap, offset)` — tworzy `VkImage` (`VK_IMAGE_TILING_OPTIMAL`), wiąże go przez `heap->bindImageAtOffset(vkImage, offset)`, tworzy `VkImageView` i oznacza flagą `isPlaced = true`.

Podczas niszczenia zasobów oznaczonych `isPlaced = true` (`destroyBuffer` / `destroyTexture`) urządzenie wywołuje wyłącznie `vkDestroyBuffer` / `vkDestroyImage` (plus `vkDestroyImageView`), bez zwalniania fizycznej pamięci VMA — ta należy do `MemoryHeap` i pozostaje gotowa do ponownego użycia w kolejnych klatkach przez [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]].

> [!TIP] Dlaczego `RenderGraph` używa `bind*AtOffset`, a nie `VmaVirtualBlock`?
> `VmaVirtualBlock` obsługuje klasyczną, przestrzennie rozłączną sub-alokację (dwa żywe zasoby nie mogą dzielić bajtów). W [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] zasoby o **rozłącznych czasach życia** w ramach jednej klatki świadomie nakładają się na te same zakresy bajtów (*memory aliasing*). Dlatego graf samodzielnie wyznacza offsety przez zachłanne pakowanie przedziałów 2D (czas × bajty) i wiąże zasoby bezpośrednio przez `bindBufferAtOffset()` / `bindImageAtOffset()`.

---

## Zobacz również

- [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI i Typy Bazowe]]
- [[rhi/03_RenderGraph_i_Aliasing|RenderGraph i Aliasing Pamięci]]
- [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Backend Vulkan: Inicjalizacja i Urządzenie]]
- [[api/renderer/MegaBuffer|API: MegaBuffer]]
