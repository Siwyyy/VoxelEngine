# Faza 1 Architektury RHI: Typy Bazowe, Uchwyty i MemoryHeap (VMA)

Ten dokument to ekstremalnie szczegółowy, gotowy do skopiowania (copy-paste) przepis na implementację **Fazy 1** nowego RHI (Render Hardware Interface) w silniku. Celem tej fazy jest zbudowanie solidnych fundamentów w C++: obsługi błędów (`Result`), silnie typowanych uchwytów zasobów z generacjami (Generational Indices) oraz odseparowania alokacji pamięci od samych zasobów za pomocą Vulkan Memory Allocator (VMA) i koncepcji *Placed Resources*.

---

## 1. Definicje Błędów i Statusów
**Plik do utworzenia:** `src/renderer/RHI/RHIError.h`

Na początek tworzymy enumy reprezentujące stany operacji sprzętowych i błędy API RHI. Użycie `enum class` z `uint32_t` pozwoli na łatwą konwersję i integrację.

```cpp
#pragma once
#include <cstdint>

namespace VoxelEngine::RHI {

    // Globalne kody błędów zwracane przez metody RHI
    enum class RHIError : uint32_t {
        Success = 0,
        UnknownError,
        OutOfMemory,
        DeviceLost,
        ValidationFailed,
        InvalidHandle,
        NotSupported,
        Timeout,
        FormatNotSupported
    };

    // Specyficzne stany dla Swapchaina po operacjach Acquire/Present
    enum class SwapchainStatus : uint32_t {
        Optimal = 0,
        Suboptimal,
        OutOfDate,
        SurfaceLost
    };

} // namespace VoxelEngine::RHI
```

---

## 2. Monada `Result<T, E>` do kontroli przepływu
**Plik do utworzenia:** `src/renderer/RHI/Result.h`

Zamiast rzucać wyjątki (co w silnikach gier jest zabronione ze względów wydajnościowych), używamy C++23 `std::expected`. Tworzymy również makro `RHI_TRY` do wczesnego zwracania błędów, wzorowane na systemach z Rusta.

```cpp
#pragma once
#include "RHIError.h"
#include <expected>
#include <utility>

namespace VoxelEngine::RHI {

    // Alias na std::expected ułatwiający pisanie sygnatur funkcji (np. Result<BufferHandle>)
    template <typename T, typename E = RHIError>
    using Result = std::expected<T, E>;

    // Makro do propagacji błędów, minimalizujące boilerplate.
    // Użycie: auto handle = RHI_TRY(device->CreateBuffer(desc));
    #define RHI_CONCAT_IMPL(x, y) x##y
    #define RHI_CONCAT(x, y) RHI_CONCAT_IMPL(x, y)

    #define RHI_TRY(expr) \
        ({ \
            auto RHI_CONCAT(_res_, __LINE__) = (expr); \
            if (!RHI_CONCAT(_res_, __LINE__).has_value()) { \
                return std::unexpected(RHI_CONCAT(_res_, __LINE__).error()); \
            } \
            std::move(RHI_CONCAT(_res_, __LINE__).value()); \
        })

} // namespace VoxelEngine::RHI
```

---

## 3. Silnie Typowane Uchwyty (Generational Indices)
**Plik do utworzenia:** `src/renderer/RHI/ResourceHandle.h`

Implementacja 64-bitowych uchwytów: 32-bitowy indeks dla szybkiego dostępu do tablicy oraz 32-bitowa generacja chroniąca przed problemem "ABA" (użycie uchwytu po usunięciu zasobu i przypisaniu tego samego slotu nowemu zasobowi).

```cpp
#pragma once
#include <cstdint>
#include <compare>

namespace VoxelEngine::RHI {

    // Szablon bazowy uchwytu przyjmujący "Tag", aby kompilator pilnował, 
    // by nie przekazać TextureHandle tam, gdzie wymagany jest BufferHandle.
    template <typename Tag>
    struct ResourceHandle {
        uint64_t id;

        static constexpr uint64_t kInvalidId = ~0ULL;

        // Konstruktory
        constexpr ResourceHandle() : id(kInvalidId) {}
        constexpr explicit ResourceHandle(uint64_t rawId) : id(rawId) {}
        
        // Budowanie 64-bitowego ID z indexu i generacji
        constexpr ResourceHandle(uint32_t index, uint32_t generation) {
            id = (static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(index);
        }

        // Akcesory do indeksu i generacji z użyciem maskowania bitowego
        [[nodiscard]] constexpr bool IsValid() const { return id != kInvalidId; }
        [[nodiscard]] constexpr uint32_t GetIndex() const { return static_cast<uint32_t>(id & 0xFFFFFFFF); }
        [[nodiscard]] constexpr uint32_t GetGeneration() const { return static_cast<uint32_t>((id >> 32) & 0xFFFFFFFF); }

        // C++20 default operator statków do porównań i użycia w mapach/setach
        auto operator<=>(const ResourceHandle&) const = default;
    };

    // Tagi dla poszczególnych zasobów RHI
    struct BufferTag {};
    struct TextureTag {};
    struct SamplerTag {};
    struct ShaderTag {};
    struct PipelineTag {};

    // Używane w kodzie aliasy
    using BufferHandle   = ResourceHandle<BufferTag>;
    using TextureHandle  = ResourceHandle<TextureTag>;
    using SamplerHandle  = ResourceHandle<SamplerTag>;
    using ShaderHandle   = ResourceHandle<ShaderTag>;
    using PipelineHandle = ResourceHandle<PipelineTag>;

} // namespace VoxelEngine::RHI
```

---

## 4. Rozdzielenie zasobów fizycznych - `MemoryHeap` (Deklaracja)
**Plik do utworzenia:** `src/renderer/RHI/MemoryHeap.h`

W nowoczesnym RHI (Vulkan/DX12) rezerwujemy duży blok pamięci sprzętowej (Heap), a następnie "kładziemy" (Place) na nim obiekty. VMA umożliwia to za pomocą klasy `VmaVirtualBlock`. Poniższa klasa zarządza dedykowanym, fizycznym kawałkiem VRAMu i śledzi zajętość jego poszczególnych segmentów.

```cpp
#pragma once
#include "RHIError.h"
#include "Result.h"
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace VoxelEngine::RHI {

    struct MemoryHeapDesc {
        uint64_t sizeInBytes;
        bool isDeviceLocal; // true = VRAM (Szybka pamięć GPU), false = RAM mapowany dla GPU
        const char* debugName;
    };

    class MemoryHeap {
    public:
        MemoryHeap() = default;
        ~MemoryHeap();

        // Inicjalizuje Heap z fizyczną alokacją i Virtual Allocatorem
        Result<void> Initialize(VmaAllocator allocator, VkDevice device, const MemoryHeapDesc& desc);
        void Destroy();

        // Alokuje "miejsce" na zasób bez fizycznego przypinania go do buffera
        Result<VmaVirtualAllocation> AllocateVirtualSpace(uint64_t size, uint64_t alignment);
        void FreeVirtualSpace(VmaVirtualAllocation allocation);

        [[nodiscard]] VkDeviceMemory GetDeviceMemory() const { return m_backingMemory; }
        [[nodiscard]] VkDevice GetDevice() const { return m_device; }

        // Metoda pomocnicza: przypięcie VmaVirtualAllocation do fizycznego bufora (Placed Resource)
        Result<void> BindBufferToHeap(VkBuffer buffer, VmaVirtualAllocation virtualAlloc);

    private:
        VkDevice m_device = VK_NULL_HANDLE;
        VmaAllocator m_allocator = VK_NULL_HANDLE;
        
        // Główna, ogromna alokacja z poziomu systemu (np. 128 MB VRAM)
        VmaAllocation m_mainAllocation = VK_NULL_HANDLE;
        VkDeviceMemory m_backingMemory = VK_NULL_HANDLE;
        
        // Narzędzie VMA do sub-alokacji wewnątrz m_mainAllocation
        VmaVirtualBlock m_virtualBlock = VK_NULL_HANDLE;
        
        uint64_t m_size = 0;
    };

} // namespace VoxelEngine::RHI
```

---

## 5. Implementacja VMA dla Placed Resources
**Plik do utworzenia:** `src/renderer/RHI/MemoryHeap.cpp`

Poniżej znajduje się czysta implementacja. Proces polega na 1) Poproszeniu VMA o surową alokację bez buffera, 2) Zbudowaniu bloku wirtualnego `VmaVirtualBlock` obejmującego ten zakres 3) Udostępnieniu logiki sub-alokacji za pomocą offsetów.

```cpp
#include "MemoryHeap.h"

namespace VoxelEngine::RHI {

    MemoryHeap::~MemoryHeap() {
        Destroy();
    }

    Result<void> MemoryHeap::Initialize(VmaAllocator allocator, VkDevice device, const MemoryHeapDesc& desc) {
        m_allocator = allocator;
        m_device = device;
        m_size = desc.sizeInBytes;

        // KROK 1: Alokacja surowego bloku pamięci za pomocą VMA
        VkMemoryRequirements memReqs = {};
        memReqs.size = m_size;
        memReqs.alignment = 256; // Standardowe wyrównanie
        
        // Zgłaszamy zapotrzebowanie na dowolny pasujący typ pamięci (W produkcji robisz zapytanie do physicalDevice)
        memReqs.memoryTypeBits = 0xFFFFFFFF; 

        VmaAllocationCreateInfo allocCreateInfo = {};
        allocCreateInfo.usage = desc.isDeviceLocal ? VMA_MEMORY_USAGE_GPU_ONLY : VMA_MEMORY_USAGE_CPU_TO_GPU;
        
        // Zezwalamy na aliasing i nie podpinamy pod specyficzny buffer/image
        allocCreateInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT; 

        VmaAllocationInfo allocInfo = {};
        VkResult vkRes = vmaAllocateMemory(m_allocator, &memReqs, &allocCreateInfo, &m_mainAllocation, &allocInfo);
        
        if (vkRes != VK_SUCCESS) {
            return std::unexpected(RHIError::OutOfMemory);
        }

        // Zapisujemy referencję do samej, wyciągniętej pamięci VkDeviceMemory
        m_backingMemory = allocInfo.deviceMemory;

        // KROK 2: Tworzenie VMA Virtual Block do ręcznego zarządzania wewnętrznymi sub-alokacjami
        VmaVirtualBlockCreateInfo blockCreateInfo = {};
        blockCreateInfo.size = m_size;

        vkRes = vmaCreateVirtualBlock(&blockCreateInfo, &m_virtualBlock);
        if (vkRes != VK_SUCCESS) {
            vmaFreeMemory(m_allocator, m_mainAllocation);
            m_mainAllocation = VK_NULL_HANDLE;
            return std::unexpected(RHIError::UnknownError);
        }

        return {};
    }

    void MemoryHeap::Destroy() {
        if (m_virtualBlock) {
            vmaDestroyVirtualBlock(m_virtualBlock);
            m_virtualBlock = VK_NULL_HANDLE;
        }
        if (m_mainAllocation) {
            vmaFreeMemory(m_allocator, m_mainAllocation);
            m_mainAllocation = VK_NULL_HANDLE;
        }
    }

    Result<VmaVirtualAllocation> MemoryHeap::AllocateVirtualSpace(uint64_t size, uint64_t alignment) {
        VmaVirtualAllocationCreateInfo allocInfo = {};
        allocInfo.size = size;
        allocInfo.alignment = alignment;

        VmaVirtualAllocation virtualAlloc;
        VkDeviceSize offset;
        VkResult vkRes = vmaVirtualAllocate(m_virtualBlock, &allocInfo, &virtualAlloc, &offset);
        
        if (vkRes != VK_SUCCESS) {
            return std::unexpected(RHIError::OutOfMemory);
        }

        return virtualAlloc;
    }

    void MemoryHeap::FreeVirtualSpace(VmaVirtualAllocation allocation) {
        if (allocation) {
            vmaVirtualFree(m_virtualBlock, allocation);
        }
    }

    Result<void> MemoryHeap::BindBufferToHeap(VkBuffer buffer, VmaVirtualAllocation virtualAlloc) {
        // Obliczamy offset dla subalokacji wewnątrz naszego wirtualnego bloku
        VmaVirtualAllocationInfo allocInfo;
        vmaGetVirtualAllocationInfo(m_virtualBlock, virtualAlloc, &allocInfo);

        // Surowe wywołanie Vulkana wiążące zasób z offsetem wewnątrz naszego fizycznego Heap'a
        VkResult vkRes = vkBindBufferMemory(m_device, buffer, m_backingMemory, allocInfo.offset);
        
        if (vkRes != VK_SUCCESS) {
            return std::unexpected(RHIError::UnknownError);
        }
        
        return {};
    }

} // namespace VoxelEngine::RHI
```
