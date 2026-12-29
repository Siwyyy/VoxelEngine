# Backend Vulkan 1.3: Inicjalizacja i Urządzenie (`VulkanRHI`, `VulkanDevice`)

**Powrót do:** [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI]] | [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]]

Klasy `voxl::rhi::VulkanRHI` oraz `voxl::rhi::VulkanDevice` stanowią konkretną implementację interfejsów `IRHI` i `IDevice` na **Vulkan 1.3** i **VMA** (*Vulkan Memory Allocator*). Odpowiadają za uruchomienie instancji Vulkana, wykrywanie adapterów GPU, negocjację rozszerzeń i funkcji sprzętowych, inicjalizację kolejek, zarządzanie pulami zasobów, bezpieczne opóźnione zwalnianie obiektów oraz wielowątkową alokację buforów komend.

**Pliki źródłowe:**
- [VulkanRHI.h](../../../src/renderer/RHI/Vulkan/VulkanRHI.h), [VulkanRHI.cpp](../../../src/renderer/RHI/Vulkan/VulkanRHI.cpp)
- [VulkanDevice.h](../../../src/renderer/RHI/Vulkan/VulkanDevice.h), [VulkanDevice.cpp](../../../src/renderer/RHI/Vulkan/VulkanDevice.cpp)

---

## 1. Inicjalizacja Instancji i Wybór GPU (`VulkanRHI`)

```mermaid
sequenceDiagram
    participant R as Renderer
    participant RHI as VulkanRHI
    participant Dev as VulkanDevice
    participant VMA as VmaAllocator

    R->>RHI: init(GLFWwindow*)
    RHI->>RHI: createInstance() (Vulkan 1.3 + GLFW + DebugUtils)
    RHI->>RHI: setupDebugMessenger() (ENABLE_VULKAN_VALIDATION)
    RHI->>RHI: glfwCreateWindowSurface() -> m_initialSurface
    RHI->>RHI: enumeratePhysicalDevices() -> m_adapters
    R->>RHI: createDevice(adapters)
    RHI->>Dev: initialize(instance, selectedGPU, m_initialSurface)
    Dev->>Dev: Wykrywanie 4 rodzin kolejek + sondowanie funkcji 1.2/1.3/RT
    Dev->>Dev: vkCreateDevice() + ładowanie 9 funkcji VulkanRTFunctions
    Dev->>VMA: vmaCreateAllocator(BUFFER_DEVICE_ADDRESS_BIT)
    RHI->>Dev: createTimelineSemaphore(0) -> m_frameTimelineSemaphore
```

### Instancja Vulkan 1.3 i warstwy walidacji
- `VulkanRHI::createInstance()` żąda `VK_API_VERSION_1_3` oraz rozszerzeń wymaganych przez GLFW (`glfwGetRequiredInstanceExtensions`).
- Gdy zdefiniowane jest makro kompilacji `ENABLE_VULKAN_VALIDATION` i system posiada warstwę `VK_LAYER_KHRONOS_validation`, dołączane są rozszerzenie `VK_EXT_debug_utils` oraz callback `debugCallback` raportujący komunikaty `WARNING` i `ERROR` na `stderr` (przez `std::println`).
- Podczas `init(GLFWwindow*)` tworzona jest wstępna powierzchnia `m_initialSurface` wykorzystywana do sprawdzenia obsługi prezentacji przy wykrywaniu kolejek, a następnie przekazywana do [[rhi/vulkan/02_Swapchain_i_WSI|VulkanSwapchain]] podczas `createSwapchain(window)`.

### Enumeracja i wybór pojedynczego adaptera GPU
`enumeratePhysicalDevices()` zbiera dla każdego urządzenia `VkPhysicalDeviceProperties` oraz sumę rozmiaru stert pamięci z flagą `VK_MEMORY_HEAP_DEVICE_LOCAL_BIT` (`dedicatedVideoMemory`), wypełniając `std::vector<PhysicalAdapterInfo>`.

Podczas `createDevice(std::span<const PhysicalAdapterInfo> adapters)`:
- jeśli przekazano niepusty `span`, wybierane jest **pierwsze** poprawne urządzenie z listy,
- jeśli `span` jest pusty, wybierane jest pierwsze urządzenie typu `AdapterType::Discrete`, a w razie jego braku — `m_physicalDevices[0]`.

> [!NOTE] Pojedynczy GPU
> Mimo parametru `std::span<const PhysicalAdapterInfo>` w sygnaturze `createDevice()`, `VulkanRHI` zawsze tworzy jedno urządzenie logiczne na pojedynczym fizycznym GPU.

### Pętla klatki w `VulkanRHI`
`VulkanRHI` utrzymuje pojedynczy semafor timeline `m_frameTimelineSemaphore`, licznik monotoniczny `m_frameTimelineValue` oraz tablicę `m_frameValues[MAX_FRAMES_IN_FLIGHT]` (`2` klatki w locie):
1. `beginFrame()` — jeśli `m_frameValues[m_currentFrameIndex] > 0`, wywołuje `waitTimelineSemaphore(..., UINT64_MAX)`, następnie `m_device->flushDeletionQueue(m_currentFrameIndex)`, `m_device->beginFrame(m_currentFrameIndex)`, inkrementuje `m_frameTimelineValue` i zwraca `FrameSyncInfo`.
2. `acquireNextImage(swapchain, outImageIndex)` — deleguje do [[rhi/vulkan/02_Swapchain_i_WSI|VulkanSwapchain]] i zwraca zarejestrowany `TextureHandle`.
3. `present(swapchain, ...)` — deleguje prezentację obrazu do `VulkanSwapchain::present(imageIndex)`.
4. `endFrame()` — przesuwa indeks klatki cyklicznie: `(m_currentFrameIndex + 1u) % MAX_FRAMES_IN_FLIGHT`.

---

## 2. Rodziny Kolejek i Negocjacja Funkcji Sprzętowych (`VulkanDevice`)

### Wykrywanie 4 rodzin kolejek
`VulkanDevice::initialize()` skanuje wszystkie rodziny kolejek GPU i preferuje dedykowane kolejki sprzętowe, z bezpiecznym fallbackiem do kolejki graficznej:

| Rola kolejki | Preferowane kryterium | Fallback |
| :--- | :--- | :--- |
| **Graphics** (`m_graphicsQueueFamily`) | Pierwsza rodzina z `VK_QUEUE_GRAPHICS_BIT` (wymagana — brak zwraca `RHIError::NotSupported`) | brak |
| **Present** (`m_presentQueueFamily`) | Pierwsza rodzina z `vkGetPhysicalDeviceSurfaceSupportKHR == VK_TRUE` | `m_graphicsQueueFamily` |
| **Compute** (`m_computeQueueFamily`) | Dedykowana: `COMPUTE_BIT` bez `GRAPHICS_BIT` | `m_graphicsQueueFamily` |
| **Transfer** (`m_transferQueueFamily`) | Dedykowana: `TRANSFER_BIT` bez `GRAPHICS_BIT` i bez `COMPUTE_BIT` | `m_graphicsQueueFamily` |

Unikalne rodziny trafiają do `std::set<uint32_t>`, dzięki czemu każda rodzina dostaje dokładnie jedną kolejkę z priorytetem `1.0f`.

### Funkcje wymagane vs opcjonalne

`VulkanDevice` odpytuje możliwości urządzenia przez łańcuch `VkPhysicalDeviceFeatures2` → `Vulkan12Features` → `Vulkan13Features` (oraz opcjonalnie `AccelerationStructureFeaturesKHR` → `RayTracingPipelineFeaturesKHR`):

| Kategoria | Funkcje / Rozszerzenia | Skutek braku wsparcia |
| :--- | :--- | :--- |
| **Wymagane (Vulkan 1.2 / 1.3)** | `timelineSemaphore`, `bufferDeviceAddress`, `synchronization2`, `dynamicRendering` | `initialize()` kończy się błędem `RHIError::NotSupported`. |
| **Opcjonalne: Swapchain** | `VK_KHR_swapchain` | Pomijane, jeśli niedostępne (np. tryb headless). |
| **Opcjonalne: GPU-Driven** | `drawIndirectCount`, `multiDrawIndirect` | Ustawia `m_drawIndirectCountSupported = false`; [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] i [[api/renderer/Renderer|Renderer]] korzystają z bezpiecznego fallbacku CPU. |
| **Opcjonalne: Bindless** | `descriptorIndexing`, `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`, 3× `*NonUniformIndexing` i 3× `*UpdateAfterBind` (SSBO, SampledImage, StorageImage) | `m_bindlessSupported = false`; `initGlobalBindlessHeap()` zwraca `RHIError::NotSupported`. |
| **Opcjonalne: Hardware Ray Tracing** | 5 rozszerzeń KHR: `VK_KHR_acceleration_structure`, `VK_KHR_ray_tracing_pipeline`, `VK_KHR_deferred_host_operations`, `VK_KHR_spirv_1_4`, `VK_KHR_shader_float_controls` + funkcje `accelerationStructure` i `rayTracingPipeline` + 9 wskaźników funkcji w `VulkanRTFunctions` | `m_rayTracingSupported = false`; [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] wyłącza sprzętowe GI, a silnik działa dalej w trybie rasteryzacji. |

### Tablica funkcji Ray Tracing (`VulkanRTFunctions`) i właściwości
Gdy RT jest wspierane, `VulkanDevice` odpytuje `VkPhysicalDeviceRayTracingPipelinePropertiesKHR` (`m_rtProperties`, m.in. `maxRayRecursionDepth`, wyrównania SBT) oraz `VkPhysicalDeviceAccelerationStructurePropertiesKHR` (`m_asProperties`, m.in. `minAccelerationStructureScratchOffsetAlignment`) i ładuje przez `vkGetDeviceProcAddr` 9 wskaźników:
1. `vkGetBufferDeviceAddressKHR` (z fallbackiem do `vkGetBufferDeviceAddress`),
2. `vkCreateAccelerationStructureKHR`,
3. `vkDestroyAccelerationStructureKHR`,
4. `vkGetAccelerationStructureBuildSizesKHR`,
5. `vkCmdBuildAccelerationStructuresKHR`,
6. `vkGetAccelerationStructureDeviceAddressKHR`,
7. `vkCreateRayTracingPipelinesKHR`,
8. `vkCmdTraceRaysKHR`,
9. `vkGetRayTracingShaderGroupHandlesKHR`.

### Inicjalizacja VMA
Alokator VMA tworzony jest z flagą `VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT` oraz `vulkanApiVersion = VK_API_VERSION_1_3`, co pozwala na bezpośrednie pobieranie 64-bitowych adresów GPU (`getBufferDeviceAddress()`) dla buforów w [[api/renderer/MegaBuffer|MegaBufferze]], SBT i strukturach akceleracji.

---

## 3. Pule Zasobów, Opóźnione Usuwanie i Pule Komend Per-Wątek

### 5 generacyjnych pul `ResourcePool`
`VulkanDevice` zarządza zasobami przez pięć odrębnych instancji [[rhi/01_Architektura_RHI_i_Typy_Bazowe|ResourcePool]]:
- `m_memoryHeaps` (`MemoryHeapHandle` → `MemoryHeap`),
- `m_buffers` (`BufferHandle` → `VulkanBufferResource`),
- `m_textures` (`TextureHandle` → `VulkanTextureResource`, w tym zasoby zewnętrzne rejestrowane przez `registerExternalTexture()` dla swapchaina),
- `m_timelineSemaphores` (`TimelineSemaphoreHandle` → `VulkanTimelineSemaphore`),
- `m_accelerationStructures` (`AccelerationStructureHandle` → `VulkanAccelerationStructureResource` z buforem zapleczowym `backingBuffer` i zapisanym `deviceAddress`).

### Kolejka opóźnionego usuwania (`DeletionQueue[2]`)
Aby uniknąć niszczenia zasobów nadal używanych przez GPU w locie:
- Każde wywołanie `destroyBuffer()`, `destroyTexture()`, `freeMemoryHeap()`, `destroyTimelineSemaphore()` lub `destroyAccelerationStructure()` natychmiast usuwa uchwyt z puli `ResourcePool` (unieważniając go dzięki inkrementacji generacji), a faktyczne wywołanie `vkDestroy*` / `vmaDestroy*` wrzuca jako `std::move_only_function<void()>` do `m_deletionQueues[m_currentFrameIndex]` (chronione przez `m_deletionMutex`).
- Podczas kolejnego wejścia w ten sam slot klatki (po zakończeniu oczekiwania na `m_frameTimelineSemaphore` w `VulkanRHI::beginFrame()`), `flushDeletionQueue(frameIndex)` wykonuje destruktory w **odwrotnej kolejności** (LIFO: `rbegin()` → `rend()`), co naturalnie respektuje zależności między obiektami.
- Przy `VulkanDevice::destroy()` wywoływane jest `vkDeviceWaitIdle()`, a następnie opróżniane są wszystkie kolejki usuwania.

### Wielowątkowe pule komend (`m_threadPools`)
`VulkanDevice` utrzymuje mapę `std::unordered_map<std::thread::id, std::unique_ptr<ThreadPoolEntry>>` (chronioną przez `m_threadPoolsMutex`). Każdy wątek dostaje strukturę `frames[MAX_FRAMES_IN_FLIGHT]` × `queues[3]` (`Graphics`, `Compute`, `Transfer`), gdzie każdy `QueuePoolState` zawiera:
- własny `VkCommandPool` z flagą `VK_COMMAND_POOL_CREATE_TRANSIENT_BIT`,
- wektor zaalokowanych `VkCommandBuffer` oraz opakowań `std::unique_ptr<VulkanCommandList>`,
- kursor `nextIndex` zerowany wraz z `vkResetCommandPool()` w `VulkanDevice::beginFrame(frameIndex)`.

Metody fabryczne interfejsu `IDevice`:
- `getGraphicsCommandList()` → `QueueType::Graphics`,
- `getComputeCommandList()` → `QueueType::Compute`,
- `getTransferCommandList()` → `QueueType::Transfer`,
- `getRayTracingCommandList()` → alokuje listę na `QueueType::Compute` (ponieważ każda kolejka `Compute`/`Graphics` w Vulkanie może wykonywać komendy RT, a gdy brak dedykowanej kolejki Compute, `m_computeQueueFamily` wskazuje na `m_graphicsQueueFamily`).

---

## Zobacz również

- [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI i Typy Bazowe]]
- [[rhi/vulkan/02_Swapchain_i_WSI|Backend Vulkan: Swapchain i WSI]]
- [[rhi/vulkan/03_Synchronizacja_i_Transfery|Backend Vulkan: Synchronizacja i Transfery]]
- [[rhi/vulkan/04_Komendy_i_Bindless|Backend Vulkan: Komendy i Bindless]]
- [[rhi/vulkan/05_Ray_Tracing_i_SBT|Backend Vulkan: Ray Tracing i SBT]]
