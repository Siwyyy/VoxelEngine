# Asynchroniczna Kompilacja Potoków (`AsyncPipelineManager`)

**Powrót do:** [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI]] | [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]]

`voxl::rhi::AsyncPipelineManager` odpowiada za wielowątkową kompilację potoków graficznych (`VkPipeline` dla Dynamic Rendering lub tradycyjnego `VkRenderPass`) i obliczeniowych (`Compute`) w tle oraz trwałe buforowanie skompilowanych binariów sterownika w pliku na dysku (w [[api/renderer/Renderer|Rendererze]]: `pipeline_cache.bin`). Eliminuje to mikroprzycięcia (*shader compilation stutter*) przy uruchamianiu silnika i przełączaniu stanów.

**Pliki źródłowe:**
- [AsyncPipelineManager.h](../../src/renderer/RHI/AsyncPipelineManager.h)
- [AsyncPipelineManager.cpp](../../src/renderer/RHI/AsyncPipelineManager.cpp)

---

## 1. Architektura Puli Wątków i Per-Worker `VkPipelineCache`

Aby uniknąć rywalizacji o wewnętrzne blokady sterownika Vulkan podczas równoczesnego wywoływania `vkCreateGraphicsPipelines` / `vkCreateComputePipelines` z wielu wątków, każdy wątek roboczy posiada **własny obiekt `VkPipelineCache`**:

```mermaid
flowchart LR
    Disk["pipeline_cache.bin na dysku"] --> MainCache["Główny m_pipelineCache"]
    Disk --> WC0["Worker 0: m_workerCaches[0]"]
    Disk --> WC1["Worker 1: m_workerCaches[1]"]
    Disk --> WCN["Worker N: m_workerCaches[N]"]

    Main["Wątek główny: compile*PipelineAsync()"] --> Queue["Kolejka zadań m_tasks (std::move_only_function)"]
    Queue --> WC0
    Queue --> WC1
    Queue --> WCN

    WC0 --> Pool["ResourcePool FuturePipelineHandle -> PipelineEntry"]
    WC1 --> Pool
    WCN --> Pool

    WC0 -. "shutdown(): vkMergePipelineCaches" .-> MainCache
    WC1 -. "shutdown(): vkMergePipelineCaches" .-> MainCache
    WCN -. "shutdown(): vkMergePipelineCaches" .-> MainCache
    MainCache -. "saveCacheToDisk()" .-> Disk
```

### Kluczowe mechanizmy działania

1. **Liczba wątków roboczych (`initialize(device, cacheFilePath, workerThreads = 0u)`):**
   - Gdy `workerThreads == 0u`, liczba wątków wynosi `max(1, std::thread::hardware_concurrency() - 1)`.
   - Wątki są utrzymywane jako `std::vector<std::jthread> m_workers`, pobierające zadania typu `std::move_only_function<void(uint32_t)>` z kolejki chronionej przez `m_queueMutex` i `m_queueCv`.
2. **Ładowanie cache z dysku:**
   - Plik cache (`cacheFilePath`) jest odczytywany binarnie i podawany jako `pInitialData` do głównego `m_pipelineCache` oraz wszystkich `m_workerCaches[i]`.
   - Jeżeli sterownik odrzuci nieaktualny lub uszkodzony plik cache (np. po aktualizacji sterowników GPU), menedżer automatycznie wykonuje fallback do utworzenia pustego `VkPipelineCache` (`initialDataSize = 0`).
3. **Scalanie i zapis przy zamykaniu (`shutdown()`):**
   - Zatrzymywane są wątki robocze (`stopWorkers()`), niszczone wszystkie aktywne potoki w `m_entries`,
   - Wywoływane jest `vkMergePipelineCaches(m_device, m_pipelineCache, ...)`, scalające rezultaty kompilacji ze wszystkich wątków roboczych do głównego cache,
   - `saveCacheToDisk()` pobiera zserializowany blok przez `vkGetPipelineCacheData()`, tworzy ewentualne katalogi nadrzędne i zapisuje plik na dysk (np. `pipeline_cache.bin`).

---

## 2. Deskryptory Potoków

### `ShaderStageDesc` i `SpecializationInfoDesc`
- `stage` (`VkShaderStageFlagBits`, domyślnie `VK_SHADER_STAGE_VERTEX_BIT`),
- `spirvPath` (`std::filesystem::path`) lub gotowy kod `spirvCode` (`std::vector<uint32_t>`) — jeśli `spirvCode` jest pusty, worker wczytuje plik SPIR-V z dysku (weryfikując, że rozmiar jest dodatnią wielokrotnością `sizeof(uint32_t)`),
- `entryPoint` (domyślnie `"main"`),
- opcjonalne `specialization` (`mapEntries` + surowe bajty `data`).

Moduły `VkShaderModule` są tworzone w wątku roboczym przez wewnętrzny strażnik RAII `ShaderModuleGuard` i automatycznie niszczone zaraz po zakończeniu `vkCreate*Pipelines`.

### `GraphicsPipelineDesc`
Pełny, kopiowalny opis stanu potoku graficznego:
- etapy shaderów (`stages`), opisy wejścia wierzchołków (`vertexBindings`, `vertexAttributes`), topologia (`VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST`),
- rasteryzacja (`polygonMode`, `cullMode = BACK`, `frontFace = COUNTER_CLOCKWISE`, `depthBias*`, `lineWidth = 1.0f`),
- multisampling (`VK_SAMPLE_COUNT_1_BIT`),
- test głębokości i szablonu (`depthTestEnable = VK_TRUE`, `depthWriteEnable = VK_TRUE`, `depthCompareOp = VK_COMPARE_OP_LESS`),
- blending kolorów (`colorBlendAttachments`; jeśli puste, a podano `colorAttachmentFormats`, automatycznie tworzone są domyślne załączniki bez blendingu z pełną maską `RGBA`),
- stany dynamiczne (domyślnie `VK_DYNAMIC_STATE_VIEWPORT` i `VK_DYNAMIC_STATE_SCISSOR`),
- **Obsługa Dynamic Rendering (Vulkan 1.3):** gdy `renderPass == VK_NULL_HANDLE`, do `pNext` struktury `VkGraphicsPipelineCreateInfo` podpinana jest automatycznie struktura `VkPipelineRenderingCreateInfo` z polami `viewMask`, `colorAttachmentFormats`, `depthAttachmentFormat`, `stencilAttachmentFormat`.

### `ComputePipelineDesc`
- pojedynczy etap `stage` (domyślnie `VK_SHADER_STAGE_COMPUTE_BIT`),
- `layout` (`VkPipelineLayout`), `flags` (`VkPipelineCreateFlags`) i `debugName`.

---

## 3. Cykl Życia `FuturePipelineHandle` i Odbiór Potoku

Współdzielone wpisy `PipelineEntry` (przechowywane jako `std::shared_ptr<PipelineEntry>` w `ResourcePool<FuturePipelineHandle, ...>`) umożliwiają bezpieczne rozdzielenie zlecenia kompilacji od jego odbioru lub przedwczesnego anulowania:

| Metoda | Zachowanie | Typowe użycie w silniku |
| :--- | :--- | :--- |
| `compileGraphicsPipelineAsync(desc)` | Alokuje `FuturePipelineHandle`, wrzuca zadanie do puli wątków i natychmiast zwraca uchwyt. | Inicjalizacja [[api/renderer/Renderer|Renderera]] (`m_graphicsPipelineHandle`, `m_skyPipelineHandle`) i [[api/renderer/passes/PostProcessPass|PostProcessPass]]. |
| `compileComputePipelineAsync(desc)` | Jak wyżej, dla potoku obliczeniowego. | Inicjalizacja [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] (`culling.comp`). |
| `isReady(handle)` | Nieblokująco sprawdza flagę `entry->ready`. | Diagnostyka / opóźnienie renderowania bez blokady. |
| `tryGetPipeline(handle, fallback = VK_NULL_HANDLE)` | Nieblokująco zwraca gotowy `VkPipeline` albo `fallback`, jeśli kompilacja nadal trwa lub zakończyła się błędem. | Gorąca ścieżka klatki w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] i [[api/renderer/Renderer|Rendererze]]. |
| `resolvePipeline(handle)` | **Blokująco** czeka na `entry->cv` aż `entry->ready == true` i zwraca `Result<VkPipeline>`. | Pierwsza klatka wymagająca gotowego potoku głównego. |
| `destroyPipeline(handle)` | Usuwa uchwyt z puli i ustawia `entry->destroyed = true`. Jeśli potok jest już gotowy, od razu wywołuje `vkDestroyPipeline()`; jeśli worker nadal kompiluje, sam worker zniszczy świeżo utworzony `VkPipeline` zaraz po zakończeniu kompilacji (brak wycieków i wyścigów). | Rekonstrukcja zasobów / zamykanie passów. |
| `getWorkerCount()`, `getPipelineCache()` | Akcesory informacyjne. | Diagnostyka i interoperacyjność. |

> [!WARNING] Potok Ray Tracing w `VoxelGIPass`
> `AsyncPipelineManager` obsługuje obecnie wyłącznie potoki **Graphics** i **Compute**. Potok Ray Tracing w [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] jest kompilowany synchronicznie przez funkcję pomocniczą `createVoxelGITriangleRayTracingPipeline()` z [[rhi/vulkan/05_Ray_Tracing_i_SBT|VulkanSBT]] bez użycia `VkPipelineCache`. Dodanie `compileRayTracingPipelineAsync()` znajduje się na liście zadań w [[planning/Roadmap|Roadmapie]].

---

## Zobacz również

- [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI i Typy Bazowe]]
- [[api/renderer/Shaders|Shadery i Kompilacja SPIR-V]]
- [[api/renderer/Renderer|API: Renderer]]
- [[api/renderer/passes/GpuCullingPass|API: GpuCullingPass]]
- [[api/renderer/passes/PostProcessPass|API: PostProcessPass]]
