# Klasa Renderer

Klasa **`Renderer`** jest centralnym koordynatorem całego potoku graficznego **VoxelEngine**. Zarządza cyklem życia backendu [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanRHI / VulkanDevice]], swapchainem ([[rhi/vulkan/02_Swapchain_i_WSI|VulkanSwapchain]]), grafem klatki [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]], asynchronicznym menedżerem potoków [[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]], globalnymi buforami [[api/renderer/MegaBuffer|MegaBuffer]] oraz czterema wyspecjalizowanymi passami: [[api/renderer/passes/VoxelGIPass|VoxelGIPass]], [[api/renderer/passes/GpuCullingPass|GpuCullingPass]], [[api/renderer/passes/PostProcessPass|PostProcessPass]] i [[api/renderer/ImGuiLayer|ImGuiLayer]].

* **Nagłówek:** [Renderer.h](../../../src/renderer/Renderer.h)
* **Implementacja:** [Renderer.cpp](../../../src/renderer/Renderer.cpp)
* **Powiązane:** [Vertex.h](../../../src/renderer/Vertex.h), [VmaUsage.cpp](../../../src/renderer/VmaUsage.cpp)

---

## 🏗️ Interfejs Publiczny (`Renderer.h`)

```cpp
namespace voxl
{
    constexpr uint32_t MAX_FRAMES_IN_FLIGHT = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;

    class Renderer
    {
    public:
        static constexpr VkFormat HDR_COLOR_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;

        Renderer();
        ~Renderer();

        Renderer(const Renderer&)            = delete;
        Renderer& operator=(const Renderer&) = delete;

        void init(GLFWwindow* window);
        void cleanup();
        void deviceWaitIdle() const;
        void drawFrame(const glm::mat4& viewMatrix, const std::vector<Chunk*>& chunks);

        void onResize(uint32_t width, uint32_t height);
        [[nodiscard]] bool isOccluded() const;

        [[nodiscard]] VkDevice getDevice() const;
        [[nodiscard]] VkPhysicalDevice getPhysicalDevice() const;
        [[nodiscard]] VmaAllocator getAllocator() const;

        [[nodiscard]] uint32_t getDrawnChunksCount() const;
        [[nodiscard]] float getGpuFrameTime() const;
        [[nodiscard]] bool isRayTracingEnabled() const;

        [[nodiscard]] const RenderSettings& getSettings() const;
        [[nodiscard]] RenderSettings& getSettingsMutable();

        [[nodiscard]] MegaBuffer* getMegaVertexBuffer() const;
        [[nodiscard]] MegaBuffer* getMegaIndexBuffer() const;
    };
} // namespace voxl
```

---

## ⚙️ Kolejność Inicjalizacji (`Renderer::init`)

1. **Warstwa RHI i Urządzenie:** Tworzy `rhi::VulkanRHI`, wywołuje `init(window)` oraz `createDevice({})` i inicjalizuje globalną pulę [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]] (`initGlobalBindlessHeap()`, brak wsparcia generuje jedynie ostrzeżenie).
2. **Swapchain i Depth Buffer:** Tworzy `m_swapchainHandle`, wyszukuje format głębokości (`findDepthFormat()`: preferuje `VK_FORMAT_D32_SFLOAT`, następnie `D32_SFLOAT_S8_UINT`, `D24_UNORM_S8_UINT`) i tworzy `MAX_FRAMES_IN_FLIGHT` tekstur `DepthBuffer` (o ile okno nie jest zminimalizowane).
3. **`RenderGraph` i `AsyncPipelineManager`:** Inicjalizuje [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] oraz [[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]] z plikiem cache `"pipeline_cache.bin"`.
4. **Zasoby Sceny i Pomiar Czasu GPU:**
   * `createFallbackGIResources()` — tworzy teksturę 1×1 `R8G8B8A8_UNORM` i liniowy sampler używane w descriptor secie sceny, gdy RT GI jest niedostępne.
   * `createGraphicsPipelines()` — tworzy `DescriptorSetLayout` (2 bindingi fragmentu: `sampler2D voxelGIImage` + `UBO SceneLightingUBO`), `SceneLightingUBO` (`208 B`, `HostVisible`, stale zmapowany), `VkPipelineLayout` ze 128-bajtowym `GraphicsPushConstants` (`mvp`, `model`) oraz zleca asynchroniczną kompilację dwóch potoków do `HDR_COLOR_FORMAT` (`R16G16B16A16_SFLOAT`):
     * `VoxelMainHDRGraphicsPipeline` ([shader.vert](../../../shaders/shader.vert) + [shader.frag](../../../shaders/shader.frag), `BACK_BIT`, `CCW`, depth test/write ON, `COMPARE_OP_LESS`).
     * `ProceduralSkyHDRPipeline` ([sky.vert](../../../shaders/sky.vert) + [sky.frag](../../../shaders/sky.frag), `CULL_MODE_NONE`, depth test/write OFF).
   * `createQueryPool()` — alokuje `VkQueryPool` (`VK_QUERY_TYPE_TIMESTAMP`, `MAX_FRAMES_IN_FLIGHT * 2` zapytań) i zapamiętuje `m_timestampPeriod`.
5. **Bufory `MegaBuffer`:** Tworzy `m_megaVertexBuffer` (**512 MB**) i `m_megaIndexBuffer` (**256 MB**), dopisując flagi `ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | SHADER_DEVICE_ADDRESS_BIT`, jeśli urządzenie wspiera RT; rejestruje oba bufory w `VulkanBindless`.
6. **Inicjalizacja Passów:** Kolejno uruchamia `m_gpuCullingPass.init(...)`, `m_voxelGIPass.init(...)` (po czym aktualizuje `updateGraphicsDescriptorSets()`), `m_postProcessPass.init(...)` oraz `m_imguiLayer.init(...)`.

---

## 🔄 Przebieg Klatki (`drawFrame` i `recordCommandBuffer`)

```mermaid
sequenceDiagram
    autonumber
    participant Eng as "VoxelEngine"
    participant R as "Renderer"
    participant RG as "RenderGraph"
    participant GI as "VoxelGIPass"
    participant Cull as "GpuCullingPass"
    participant Post as "PostProcessPass + ImGuiLayer"

    Eng->>R: drawFrame(viewMatrix, activeChunks)
    R->>R: beginFrame() + odczyt VkQueryPool i DrawCount
    R->>R: acquireNextImage() (obsluga OutOfDate / Suboptimal)
    R->>RG: reset(frameIndex) + import Swapchain, Depth + createTransient SceneHDRColor
    R->>GI: addPass() -> opcjonalny VoxelGI_RayTracing
    R->>R: aktualizacja SceneLightingUBO (208 B)
    R->>Cull: prepareAndAddPasses() -> ClearDrawCount + GPUFrustumCulling
    R->>RG: addPass("SceneHDRPass") -> Sky + Voxels MDI
    R->>Post: addPass("HDRPostProcessAndImGui") (sideEffect=true)
    R->>RG: compile() i execute()
    R->>Cull: recordReadbackCopy()
    R->>R: vkCmdWriteTimestamp(BOTTOM_OF_PIPE) + submitCommandLists() + present()
```

### Kluczowe Detale Wykonania Klatki
* **Projekcja i Skala Świata:** Kamera używa macierzy `glm::perspective(glm::radians(45.0f), aspect, 0.1f, 100.0f)` z odwróceniem osi Y (`proj[1][1] *= -1.0f`) dla układu Vulkan. Do ekstrakcji płaszczyzn [[api/core/Frustum|Frustum]] używana jest oryginalna macierz przed odwróceniem (`vpOriginal = projOriginal * viewMatrix`). Macierz modelu skaluje współrzędne wokseli przez `0.05f` (`VOXEL_SIZE`).
* **Ochrona przed Deadlockiem Timeline Semaphore:** Jeśli `acquireNextImage()` lub `getGraphicsCommandList()` nie powiedzie się (np. podczas zmiany rozmiaru okna), `Renderer` ręcznie sygnalizuje timeline semafor po stronie hosta (`m_device->signalTimelineSemaphore(...)`), zeruje flagę `m_firstFrame[frameIndex]` i resetuje slot cullingu, zapobiegając zakleszczeniu przy kolejnym `beginFrame()`.
* **Leniwe Rozwiązywanie Potoków:** Przed rozpoczęciem nagrywania `SceneHDRPass`, `Renderer` pobiera uchwyty z `AsyncPipelineManager` (`tryGetPipeline()`, a przy pierwszym razie blokujące `resolvePipeline()`).
* **Zmiana Rozmiaru (`onResize`):** Odtwarza swapchain, niszczy i tworzy na nowo `DepthBuffer`, informuje `m_voxelGIPass.onResize()` (i aktualizuje descriptor sety sceny), resetuje `m_firstFrame` oraz `m_gpuCullingPass.onResize()`.

---

## 🧹 Kolejność Sprzątania (`Renderer::cleanup`)

`cleanup()` zachowuje ścisłą kolejność zwalniania zależności Vulkan:
1. `m_imguiLayer.cleanup()` → `deviceWaitIdle()`.
2. Zniszczenie `m_queryPool`, zwolnienie tymczasowych stert `m_renderGraph->releaseTransientHeaps()`, wyczyszczenie `m_voxelGIPass`.
3. **Zamknięcie `m_pipelineManager->shutdown()`** *przed* zniszczeniem obiektów `VkPipelineLayout` należących do `Renderer` i passów (gwarantuje zapis `pipeline_cache.bin` i brak wyścigów wątków kompilujących).
4. Zniszczenie `m_postProcessPass`, potoków graficznych, zasobów fallback GI oraz `m_gpuCullingPass`.
5. Wyrejestrowanie i zwolnienie `m_megaVertexBuffer` oraz `m_megaIndexBuffer`, zniszczenie `DepthBuffer`, swapchaina oraz zamknięcie `m_rhi->shutdown()`.

---

## 🔗 Powiązania w Skarbcu

* [[architecture/Renderowanie_i_RHI|Renderowanie i Warstwa RHI]]
* [[api/core/VoxelEngine|VoxelEngine]] — wywołuje `init()`, `drawFrame()`, `onResize()`, `isOccluded()`, `deviceWaitIdle()` i `cleanup()`.
* [[api/renderer/MegaBuffer|MegaBuffer]] — globalne bufory geometrii udostępniane światu i passom.
* [[api/renderer/RenderSettings|RenderSettings]] — stan ustawień renderowania edytowany w ImGui.
* [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] | [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] | [[api/renderer/passes/PostProcessPass|PostProcessPass]] | [[api/renderer/ImGuiLayer|ImGuiLayer]]
* [[api/renderer/Shaders|Shadery i Układ Wierzchołka]]
* [[rhi/03_RenderGraph_i_Aliasing|03. RenderGraph i Aliasing]] | [[rhi/04_Asynchroniczna_Kompilacja_Potokow|04. Asynchroniczna Kompilacja Potoków]]
