# Backend Vulkan 1.3: Listy Komend i Global Bindless (`VulkanCommandList`, `VulkanBindless`)

**Powrót do:** [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Inicjalizacja i Urządzenie]] | [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]]

Ten dokument opisuje dwie kluczowe części wykonawcze backendu Vulkana: zunifikowaną klasę nagrywania komend `voxl::rhi::VulkanCommandList` (obsługującą jednocześnie transfer, obliczenia, rasteryzację Dynamic Rendering oraz Ray Tracing) oraz globalny rejestr deskryptorów `voxl::rhi::VulkanBindless` oparty na Vulkan 1.2 Descriptor Indexing.

**Pliki źródłowe:**
- [VulkanCommandList.h](../../../src/renderer/RHI/Vulkan/VulkanCommandList.h), [VulkanCommandList.cpp](../../../src/renderer/RHI/Vulkan/VulkanCommandList.cpp)
- [VulkanBindless.h](../../../src/renderer/RHI/Vulkan/VulkanBindless.h), [VulkanBindless.cpp](../../../src/renderer/RHI/Vulkan/VulkanBindless.cpp)

---

## 1. Zunifikowana Lista Komend (`VulkanCommandList`)

Dzięki wirtualnemu dziedziczeniu w [ICommandList.h](../../../src/renderer/RHI/ICommandList.h), pojedyncza klasa `VulkanCommandList final : public IGraphicsCommandList, public IRayTracingCommandList` implementuje wszystkie pięć poziomów interfejsu list komend na jednym uchwycie `VkCommandBuffer`.

Listy komend są wielokrotnie wykorzystywane między klatkami przez `VulkanDevice::allocateCommandList()` (wywołujące `reset(cmdBuffer, queueType)` po `vkResetCommandPool()`), co eliminuje alokacje sterty w trakcie klatki.

### Przegląd zaimplementowanych grup komend

| Interfejs | Metody `VulkanCommandList` | Implementacja Vulkan 1.3 |
| :--- | :--- | :--- |
| **`ICommandList`** | `begin()`, `end()` | `vkBeginCommandBuffer` z flagą `VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT` / `vkEndCommandBuffer`. |
| **`ICommandList`** | `queueOwnershipTransfer(resource, src, dst)` | Sprawdza rodziny kolejek; jeśli są różne, używa `std::visit` na `ResourceVariant` (`BufferHandle`/`TextureHandle`) i wywołuje `VulkanQueueTransfer::record*Release` (gdy `m_queueType == src`) lub `record*Acquire` (dla obrazów w layoucie `GENERAL`). |
| **`ICommandList`** | `insertBreadcrumb(markerName)` | Dynamicznie pobiera `vkCmdInsertDebugUtilsLabelEXT` z instancji i wstawia kolorową etykietę debugowania (`{0.2, 0.7, 1.0, 1.0}`). |
| **`ITransferCommandList`** | `copyBuffer()`, `fillBuffer()` | `vkCmdCopyBuffer()`, `vkCmdFillBuffer()` (używane m.in. w `ClearDrawCount` w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]]). Brak jeszcze `copyBufferToTexture()`. |
| **`IComputeCommandList`** | `bindGlobalDescriptorHeap(...)` | **Przeciążenie 3-argumentowe** (`bindPoint, layout, setIndex`) pobiera `m_device->getBindlessHeap()->getDescriptorSet()` i wywołuje `vkCmdBindDescriptorSets()`. **Przeciążenie bezargumentowe** `bindGlobalDescriptorHeap()` jest pustym stubem (Vulkan wymaga `bindPoint`, `layout` i `setIndex`). |
| **`IComputeCommandList`** | `pushConstants()`, `dispatchCompute()`, `dispatchComputeIndirect()` | `vkCmdPushConstants()`, `vkCmdDispatch()`, `vkCmdDispatchIndirect()`. |
| **`IGraphicsCommandList`** | `beginRendering()`, `endRendering()`, `setViewport()`, `setScissor()` | Dynamic Rendering (`vkCmdBeginRendering` / `vkCmdEndRendering`) bez obiektów `VkRenderPass` i `VkFramebuffer`. |
| **`IGraphicsCommandList`** | `draw()`, `drawIndexed()`, `drawIndexedIndirect()`, `drawIndexedIndirectCount()` | Standardowe i GPU-driven rysowanie pośrednie; `drawIndexedIndirectCount()` weryfikuje `m_device->isDrawIndirectCountSupported()` i wywołuje rdzeniowe `vkCmdDrawIndexedIndirectCount()` (Vulkan 1.2). |
| **`IRayTracingCommandList`** | `bindRayTracingPipeline()`, `bindRayTracingDescriptorSets()`, `buildAccelerationStructure()`, `accelerationStructureBarrier()`, `traceRays()` | Komendy `VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR`, budowa AS przez `vkCmdBuildAccelerationStructuresKHR`, bariera Sync2 (`ACCELERATION_STRUCTURE_BUILD` → `BUILD | RAY_TRACING_SHADER`) oraz `vkCmdTraceRaysKHR()` (każda zabezpieczona sprawdzeniem `m_device->isRayTracingSupported()`). |

---

## 2. Globalny Rejestr Deskryptorów (`VulkanBindless`)

`VulkanBindless` implementuje pojedynczy, globalny `VkDescriptorSet` z flagami **Vulkan 1.2 Descriptor Indexing**:
- pula deskryptorów z flagą `VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT` (`maxSets = 1`),
- layout zestawu z flagą `VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT`,
- wszystkie 3 bindingi opatrzone flagami `VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT` oraz widocznością `VK_SHADER_STAGE_ALL`.

### Struktura 3 tablic (bindingów) i przycinanie do limitów GPU

Podczas `VulkanBindless::initialize(physicalDevice, device, config)` odpytywane są rzeczywiste limity sprzętowe z `VkPhysicalDeviceDescriptorIndexingProperties` (`maxDescriptorSetUpdateAfterBind*` oraz `maxPerStageDescriptorUpdateAfterBind*`), a domyślne rozmiary z `BindlessHeapConfig` są do nich bezpiecznie przycinane (`std::min`):

| Binding | Stała | Typ Vulkan | Domyślny limit (`BindlessHeapConfig`) | Metody rejestracji / zwalniania |
| :---: | :--- | :--- | :---: | :--- |
| **`0`** | `STORAGE_BUFFER_BINDING` | `VK_DESCRIPTOR_TYPE_STORAGE_BUFFER` | `4096` | `registerStorageBuffer(buf, offset, range)` / `unregisterStorageBuffer(idx)` |
| **`1`** | `SAMPLED_IMAGE_BINDING` | `VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER` | `1024` | `registerSampledImage(view, sampler, layout)` / `unregisterSampledImage(idx)` |
| **`2`** | `STORAGE_IMAGE_BINDING` | `VK_DESCRIPTOR_TYPE_STORAGE_IMAGE` | `512` | `registerStorageImage(view, layout)` / `unregisterStorageImage(idx)` |

### Wątkowo bezpieczny alokator slotów (`SlotPool`)
Każdy z trzech bindingów ma własny `SlotPool` (chroniony wspólnym `std::mutex m_mutex`):
- `allocate()` przydziela w czasie $O(1)$ indeks ze stosu `freeList` lub inkrementuje `nextSlot` aż do `capacity` (w razie przepełnienia zwraca `INVALID_BINDLESS_INDEX = UINT32_MAX`),
- `release(index)` sprawdza zakres i tablicę `occupied[index]` (chroni przed podwójnym zwolnieniem) i zwraca slot do `freeList`,
- rejestracja natychmiast aktualizuje pojedynczy element tablicy (`dstArrayElement = slot`) przez `vkUpdateDescriptorSets()` — dzięki `UPDATE_AFTER_BIND` może odbywać się bez przebudowywania zestawów deskryptorów.

```mermaid
flowchart LR
    subgraph CPU["Rejestracja zasobów (CPU — AKTYWNE)"]
        MB["Renderer: MegaBuffer VBO i IBO"] -->|binding 0| Pool0["SlotPool StorageBuffer"]
        Cull["GpuCullingPass: CullData i IndirectOut (x2)"] -->|binding 0| Pool0
        GI["VoxelGIPass: tekstura GI (x2)"] -->|binding 1| Pool1["SlotPool SampledImage"]
    end

    Pool0 --> DS["Globalny VkDescriptorSet (VulkanBindless)"]
    Pool1 --> DS
    Pool2["SlotPool StorageImage (binding 2)"] --> DS

    DS -. "Planowane podpięcie (set = 1 + nonuniformEXT)" .-> Shaders["Potoki i Shadery (obecnie klasyczne descriptor sety)"]
```

> [!IMPORTANT] Faktyczny stan integracji `VulkanBindless` w silniku
> Warto wyraźnie rozróżnić dwie warstwy w aktualnym kodzie:
> 1. **Gotowe i aktywne po stronie CPU / RHI:** `Renderer::init()` inicjalizuje globalny heap (`m_device->initGlobalBindlessHeap()`), a zasoby są do niego rejestrowane i poprawnie wyrejestrowywane przy zamykaniu:
>    - bufory wierzchołków i indeksów [[api/renderer/MegaBuffer|MegaBuffera]] w `Renderer.cpp` (binding 0),
>    - bufory `CullData` i `IndirectOut` (per klatka w locie) w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] (binding 0),
>    - tekstura wyjściowa GI z samplerem (per klatka w locie) w [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] (binding 1).
> 2. **Jeszcze niepodpięte po stronie potoków i shaderów:** Żaden `VkPipelineLayout` w [[api/renderer/Renderer|Rendererze]] ani w passach nie dołącza jeszcze `VulkanBindless::getDescriptorSetLayout()` (np. jako `set = 1`), żaden pass nie wywołuje `bindGlobalDescriptorHeap(bindPoint, layout, setIndex)`, a żaden z [[api/renderer/Shaders|shaderów GLSL]] nie korzysta jeszcze z `GL_EXT_nonuniform_qualifier` (`nonuniformEXT`). Aktualne shadery odwołują się do klasycznych, dedykowanych `VkDescriptorSet` per pass. Dokończenie tej integracji jest opisane w [[planning/Roadmap|Roadmapie]].

---

## Zobacz również

- [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI i Typy Bazowe]]
- [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Backend Vulkan: Inicjalizacja i Urządzenie]]
- [[rhi/vulkan/03_Synchronizacja_i_Transfery|Backend Vulkan: Synchronizacja i Transfery]]
- [[api/renderer/Shaders|Shadery i Układy Deskryptorów]]
- [[planning/Roadmap|Roadmap Rozwoju]]
