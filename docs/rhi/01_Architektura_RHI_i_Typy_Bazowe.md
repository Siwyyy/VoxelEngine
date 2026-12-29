# Architektura RHI i Typy Bazowe (`voxl::rhi`)

**Powrót do:** [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]] | [[00_Home|Strona główna]]

Warstwa **RHI** (*Render Hardware Interface*) w przestrzeni nazw `voxl::rhi` stanowi modularną abstrakcję nad **Vulkanem 1.3** oraz deklaratywnym grafem renderowania [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]]. Jej celem jest odizolowanie wysokopoziomowego [[api/renderer/Renderer|Renderera]] i poszczególnych passów ([[api/renderer/passes/GpuCullingPass|GpuCullingPass]], [[api/renderer/passes/VoxelGIPass|VoxelGIPass]], [[api/renderer/passes/PostProcessPass|PostProcessPass]]) od bezpośredniego zarządzania cyklem życia surowych uchwytów Vulkana, kolejnością zwalniania zasobów, barierami pamięci oraz alokacją stert VRAM.

> [!NOTE] Zakres abstrakcji RHI
> Warstwa `voxl::rhi` jest **modularną warstwą abstrakcji projektowaną pod Vulkan 1.3** — nagłówki interfejsów bezpośrednio importują `<vulkan/vulkan.h>` (np. `VkFormat`, `VkBufferUsageFlags`, `VkRenderingInfo`, `VkDeviceAddress`, `VkPipelineLayout`). Nie jest to wielosilnikowy backend pod DirectX 12 ani Metal, lecz czysta, bezpieczna typowo fasada nowoczesnego Vulkana 1.3 z natywną interoperacyjnością (gettery `getVk*`).

---

## 1. Mapa Modułów RHI

```mermaid
flowchart TD
    Renderer["Renderer i Passy (GpuCullingPass, VoxelGIPass, PostProcessPass)"]

    subgraph CoreRHI["Rdzeń RHI (src/renderer/RHI/)"]
        Base["RHIError, Result, ResourceHandle, ResourcePool, RHITypes"]
        Ifaces["Interfejsy: IRHI, IDevice, ICommandList"]
        Heap["MemoryHeap (VMA + VmaVirtualBlock)"]
        RG["RenderGraph (DAG + Sync2 + Aliasing)"]
        APM["AsyncPipelineManager (std::jthread + VkPipelineCache)"]
    end

    subgraph VkBackend["Backend Vulkan 1.3 (src/renderer/RHI/Vulkan/)"]
        VkRHI["VulkanRHI i VulkanDevice"]
        VkSwap["VulkanSwapchain (WSI)"]
        VkSync["VulkanSync (Timeline, QueueTransfer, Staging)"]
        VkCmd["VulkanCommandList i VulkanBindless"]
        VkRT["VulkanAccelerationStructureBuilder i ShaderBindingTable"]
    end

    Renderer --> Ifaces
    Renderer --> RG
    Renderer --> APM
    Ifaces --> Base
    Heap --> Base
    RG --> Heap
    RG --> VkCmd
    VkRHI --> Ifaces
    VkRHI --> VkSwap
    VkRHI --> VkSync
    VkRHI --> VkCmd
    VkRHI --> VkRT
```

**Pliki źródłowe rdzenia typów i interfejsów:**
- [RHIError.h](../../src/renderer/RHI/RHIError.h) — kody błędów `RHIError` i statusy swapchaina `SwapchainStatus`,
- [Result.h](../../src/renderer/RHI/Result.h) — alias `Result<T, E>` oparty na `std::expected` i makra propagacji,
- [ResourceHandle.h](../../src/renderer/RHI/ResourceHandle.h) — silnie typowane, 64-bitowe uchwyty generacyjne `ResourceHandle<Tag>`,
- [ResourcePool.h](../../src/renderer/RHI/ResourcePool.h) — szablonowa pula zasobów z listą wolnych slotów i walidacją generacji,
- [RHITypes.h](../../src/renderer/RHI/RHITypes.h) — typy wyliczeniowe i deskryptory (`BufferDesc`, `TextureDesc`, `SubmitDesc`, `FrameSyncInfo` itd.),
- [IRHI.h](../../src/renderer/RHI/IRHI.h) — interfejs cyklu życia aplikacji i pętli klatki,
- [IDevice.h](../../src/renderer/RHI/IDevice.h) — interfejs urządzenia GPU, zasobów, synchronizacji i list komend,
- [ICommandList.h](../../src/renderer/RHI/ICommandList.h) — czteropoziomowa hierarchia list komend z dziedziczeniem wirtualnym.

---

## 2. Obsługa Błędów: `RHIError`, `SwapchainStatus` i `Result<T, E>`

Warstwa RHI nie używa wyjątków C++ do sygnalizowania błędów API graficznego. Zamiast tego wykorzystuje typ wartościowy z C++23 zdefiniowany w [Result.h](../../src/renderer/RHI/Result.h):

```cpp
template <typename T, typename E = RHIError>
using Result = std::expected<T, E>;
```

### Kody błędów (`RHIError` i `SwapchainStatus`)

Zdefiniowane w [RHIError.h](../../src/renderer/RHI/RHIError.h):

| Typ | Wartości | Zastosowanie |
| :--- | :--- | :--- |
| `RHIError : uint32_t` | `Success`, `UnknownError`, `OutOfMemory`, `DeviceLost`, `ValidationFailed`, `InvalidHandle`, `NotSupported`, `Timeout`, `FormatNotSupported`, `InitializationFailed`, `SurfaceLost` | Ogólne błędy tworzenia urządzenia, alokacji pamięci, kompilacji potoków i synchronizacji. |
| `SwapchainStatus : uint32_t` | `Optimal`, `Suboptimal`, `OutOfDate`, `Occluded`, `SurfaceLost`, `Error` | Dedykowany typ błędu dla `IRHI::acquireNextImage()` oraz `IRHI::present()` (np. `Result<TextureHandle, SwapchainStatus>`), pozwalający na precyzyjną obsługę minimalizacji okna (`Occluded`) lub przebudowy swapchaina (`OutOfDate` / `Suboptimal`). |

### Makra propagacji błędów

Aby ograniczyć powtarzalny kod sprawdzania `std::expected`, w [Result.h](../../src/renderer/RHI/Result.h) udostępniono dwa makra z unikalnymi nazwami zmiennych tymczasowych (wykorzystującymi `__LINE__`):
- `RHI_TRY_VOID(expr)` — ewaluuje wyrażenie zwracające `Result<void>` i natychmiast zwraca `std::unexpected(err)` w razie porażki,
- `RHI_TRY_ASSIGN(decl, expr)` — w razie powodzenia przenosi wynik (`std::move(res.value())`) do deklaracji `decl`, w przeciwnym razie propaguje błąd w górę stosu wywołań.

---

## 3. Silnie Typowane Uchwyty i Pula Zasobów

### `ResourceHandle<Tag>` ([ResourceHandle.h](../../src/renderer/RHI/ResourceHandle.h))

Wszystkie zasoby RHI są identyfikowane przez lekkie, 64-bitowe uchwyty wartościowe pakujące dwa 32-bitowe pola:

| Bity `63..32` (32 bity) | Bity `31..0` (32 bity) |
| :---: | :---: |
| `generation` (`uint32_t`) | `index` (`uint32_t`) |

- Wartość nieprawidłowa to stała `kInvalidId = ~0ULL` (domyślny konstruktor `ResourceHandle()`).
- Metody `constexpr`: `isValid()`, `getIndex()`, `getGeneration()` oraz domyślny operator trójstronny `operator<=>`.
- Parametr szablonu `Tag` (puste struktury znacznikowe) gwarantuje na etapie kompilacji, że nie można pomylić uchwytu bufora z uchwytem tekstury czy semafora.

Zdefiniowane aliasy uchwytów:
- `BufferHandle`, `TextureHandle`, `SamplerHandle`, `ShaderHandle`, `PipelineHandle`, `FuturePipelineHandle`, `MemoryHeapHandle`, `SwapchainHandle`, `TimelineSemaphoreHandle`, `AccelerationStructureHandle`,
- `ResourceVariant = std::variant<BufferHandle, TextureHandle>` — używany m.in. w `ICommandList::queueOwnershipTransfer()`.

### `ResourcePool<HandleT, ResourceT>` ([ResourcePool.h](../../src/renderer/RHI/ResourcePool.h))

Generacyjna pula zasobów przechowująca obiekty w ciągłym wektorze `std::vector<Slot>` (każdy `Slot` zawiera `ResourceT resource`, `uint32_t generation = 1u` oraz `bool occupied = false`) wraz ze stosem wolnych indeksów `std::vector<uint32_t> m_freeList`:
- **`insert(ResourceT&&)`** — w czasie $O(1)$ ponownie wykorzystuje zwolniony indeks z `m_freeList` albo dopisuje nowy slot z `generation = 1u`,
- **`get(HandleT)`** — w czasie $O(1)$ weryfikuje `isValid()`, zakres indeksu, flagę `occupied` oraz zgodność `slot.generation == handle.getGeneration()`; w razie niezgodności (tzw. problem ABA / użycie po zwolnieniu) zwraca `nullptr`,
- **`remove(HandleT)`** — przenosi zasób do `std::optional<ResourceT>`, resetuje slot, inkrementuje `slot.generation` (z pominięciem `0u` po przepełnieniu) i zwraca indeks na `m_freeList`,
- **`isValid(HandleT)`** i **`clear()`** — walidacja uchwytu i czyszczenie całej puli.

---

## 4. Typy Bazowe i Deskryptory ([RHITypes.h](../../src/renderer/RHI/RHITypes.h))

Najważniejsze typy opisujące konfigurację zasobów i harmonogramowanie pracy GPU:

| Typ | Kluczowe pola / wartości | Przeznaczenie |
| :--- | :--- | :--- |
| `QueueType` | `Graphics`, `Compute`, `Transfer` | Wybór rodziny kolejki dla list komend i wysyłek `SubmitDesc`. |
| `AdapterType` | `Discrete`, `Integrated`, `Virtual`, `Cpu`, `Unknown` | Klasyfikacja fizycznego adaptera GPU. |
| `PhysicalAdapterInfo` | `name`, `vendorId`, `deviceId`, `deviceMask`, `type`, `dedicatedVideoMemory`, `adapterIndex` | Metadane fizycznych GPU zwracane przez `IRHI::enumerateAdapters()`. |
| `DeviceLimits` | `minUniformBufferOffsetAlignment`, `minStorageBufferOffsetAlignment`, `timestampPeriod` | Limity sprzętowe urządzenia odpytywane m.in. pod zapytania czasowe GPU. |
| `MemoryType` | `DeviceLocal`, `HostVisible`, `HostReadback` | Strategia alokacji pamięci (`GPU_ONLY`, `CPU_TO_GPU`, `GPU_TO_CPU`). |
| `MemoryHeapDesc` | `sizeInBytes`, `memoryType`, `memoryTypeBits`, `nodeMask`, `debugName` | Deskryptor sterty pamięci dla [[rhi/02_Pamiec_i_MemoryHeap|MemoryHeap]]. |
| `BufferDesc` | `size`, `usage` (`VkBufferUsageFlags`), `memoryType`, `mapped`, `debugName` | Deskryptor bufora GPU (zwykłego lub umieszczonego na stercie). |
| `TextureDesc` | `width`, `height`, `mipLevels`, `format`, `usage`, `aspectMask`, `debugName` | Deskryptor tekstury 2D. |
| `FrameSyncInfo` | `frameIndex`, `frameTimelineValue`, `frameSemaphore` | Stan synchronizacji bieżącej klatki zwracany przez `IRHI::beginFrame()`. |
| `SubmitDesc` | `queueType`, `cmdLists` (`std::span<ICommandList* const>`), `waitSem`/`waitVal`, `signalSem`/`signalVal`, `binaryWaitSem`, `binarySignalSem` | Opis pojedynczej wysyłki `vkQueueSubmit2` łączącej semafory timeline i binarne (WSI). |
| `AccelerationStructureDesc` | `type` (`VkAccelerationStructureTypeKHR`), `size`, `debugName` | Deskryptor struktury akceleracji RT (BLAS/TLAS). |

> [!IMPORTANT] Stan obsługi Multi-GPU (`nodeMask` / `deviceMask`)
> Pola `PhysicalAdapterInfo::deviceMask` oraz `MemoryHeapDesc::nodeMask` istnieją w strukturach danych, a `IRHI::createDevice()` przyjmuje `std::span<const PhysicalAdapterInfo>`. W praktyce jednak [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanRHI]] wybiera **jedną** kartę graficzną (domyślnie pierwszą dyskretną GPU), a `MemoryHeap` nie używa `nodeMask`. Funkcja `enumerateAdapters()` służy zatem do inspekcji i wyboru pojedynczego adaptera GPU.

---

## 5. Hierarchia Interfejsów: `IRHI`, `IDevice`, `ICommandList`

```mermaid
classDiagram
    class IRHI {
        <<interface>>
        +init(GLFWwindow* window) Result~void~
        +shutdown() void
        +waitIdle() void
        +enumerateAdapters() vector~PhysicalAdapterInfo~
        +createDevice(span adapters) Result~IDevice*~
        +getDevice() IDevice*
        +createSwapchain(GLFWwindow* window) Result~SwapchainHandle~
        +resizeSwapchain(SwapchainHandle, width, height) Result~void~
        +destroySwapchain(SwapchainHandle) void
        +beginFrame() Result~FrameSyncInfo~
        +acquireNextImage(SwapchainHandle, outImageIndex) Result~TextureHandle, SwapchainStatus~
        +endFrame() void
        +present(SwapchainHandle, waitSem, waitVal, imageIndex) Result~void, SwapchainStatus~
    }

    class IDevice {
        <<interface>>
        +getDeviceLimits() DeviceLimits
        +allocateMemoryHeap(MemoryHeapDesc) Result~MemoryHeapHandle~
        +createPlacedBuffer(BufferDesc, heap, offset) Result~BufferHandle~
        +createPlacedTexture(TextureDesc, heap, offset) Result~TextureHandle~
        +createBuffer(BufferDesc) Result~BufferHandle~
        +createTexture(TextureDesc) Result~TextureHandle~
        +createTimelineSemaphore(initialValue) Result~TimelineSemaphoreHandle~
        +getGraphicsCommandList() IGraphicsCommandList*
        +getComputeCommandList() IComputeCommandList*
        +getTransferCommandList() ITransferCommandList*
        +getRayTracingCommandList() IRayTracingCommandList*
        +submitCommandLists(SubmitDesc) Result~void~
        +initGlobalBindlessHeap() Result~void~
        +isRayTracingSupported() bool
        +createAccelerationStructure(desc) Result~AccelerationStructureHandle~
    }

    class ICommandList {
        <<interface>>
        +begin() void
        +end() void
        +queueOwnershipTransfer(ResourceVariant, src, dst) void
        +insertBreadcrumb(string_view markerName) void
    }

    class ITransferCommandList {
        <<interface>>
        +copyBuffer(src, dst, srcOffset, dstOffset, size) void
        +fillBuffer(dst, offset, size, data) void
    }

    class IComputeCommandList {
        <<interface>>
        +bindGlobalDescriptorHeap() void
        +bindGlobalDescriptorHeap(bindPoint, layout, setIndex) void
        +pushConstants(layout, stageFlags, offset, size, data) void
        +dispatchCompute(groupX, groupY, groupZ) void
        +dispatchComputeIndirect(argsBuffer, offset) void
    }

    class IGraphicsCommandList {
        <<interface>>
        +beginRendering(VkRenderingInfo) void
        +endRendering() void
        +setViewport(...) void
        +setScissor(...) void
        +draw(...) void
        +drawIndexed(...) void
        +drawIndexedIndirect(...) void
        +drawIndexedIndirectCount(...) void
    }

    class IRayTracingCommandList {
        <<interface>>
        +bindRayTracingPipeline(VkPipeline) void
        +bindRayTracingDescriptorSets(...) void
        +buildAccelerationStructure(...) void
        +accelerationStructureBarrier() void
        +traceRays(ShaderBindingTableRegions, w, h, d) void
    }

    IRHI ..> IDevice : tworzy
    IDevice ..> ICommandList : alokuje
    ICommandList <|-- ITransferCommandList
    ITransferCommandList <|-- IComputeCommandList
    IComputeCommandList <|-- IGraphicsCommandList : virtual
    IComputeCommandList <|-- IRayTracingCommandList : virtual
```

### Kluczowe decyzje projektowe interfejsów

1. **Podział `IRHI` vs `IDevice`:**
   - `IRHI` ([IRHI.h](../../src/renderer/RHI/IRHI.h)) zarządza instancją API, enumeracją adapterów, życiem swapchainów (WSI) oraz zewnętrznym taktowaniem pętli klatki (`beginFrame` → `acquireNextImage` → `endFrame` → `present`).
   - `IDevice` ([IDevice.h](../../src/renderer/RHI/IDevice.h)) zarządza zasobami na wybranym urządzeniu GPU: stertami pamięci i Placed Resources, buforami, teksturami, semaforami timeline, listami komend, wysyłką `submitCommandLists`, kolejką opóźnionego usuwania (`flushDeletionQueue`), globalnym bindless heapem oraz strukturami akceleracji RT (wraz z odczytem 64-bitowych adresów BDA `VkDeviceAddress`).

2. **Dziedziczenie wirtualne w hierarchii `ICommandList`:**
   - W [ICommandList.h](../../src/renderer/RHI/ICommandList.h) zarówno `IGraphicsCommandList`, jak i `IRayTracingCommandList` dziedziczą **wirtualnie** po `IComputeCommandList` (a ta z kolei dziedziczy po `ITransferCommandList` → `ICommandList`).
   - Dzięki temu pojedyncza, zunifikowana klasa backendu [[rhi/vulkan/04_Komendy_i_Bindless|VulkanCommandList]] dziedziczy jednocześnie po `IGraphicsCommandList` i `IRayTracingCommandList` bez problemu diamentu (*diamond inheritance*) — istnieje dokładnie jedna podklasa bazowa `IComputeCommandList` i `ICommandList`.
   - Dodatkowo w [ICommandList.h](../../src/renderer/RHI/ICommandList.h) zdefiniowano dwie struktury pomocnicze dla RT:
     - `ShaderBindingTableRegions` — 4 regiony `VkStridedDeviceAddressRegionKHR` (`raygen`, `miss`, `hit`, `callable`),
     - `AccelerationStructureBuildParams` — para `VkAccelerationStructureBuildGeometryInfoKHR` + `VkAccelerationStructureBuildRangeInfoKHR`.

---

## Zobacz również

- [[rhi/02_Pamiec_i_MemoryHeap|Pamięć GPU i MemoryHeap]]
- [[rhi/03_RenderGraph_i_Aliasing|RenderGraph i Aliasing Pamięci]]
- [[rhi/04_Asynchroniczna_Kompilacja_Potokow|Asynchroniczna Kompilacja Potoków]]
- [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Backend Vulkan: Inicjalizacja i Urządzenie]]
- [[rhi/vulkan/04_Komendy_i_Bindless|Backend Vulkan: Komendy i Bindless]]
