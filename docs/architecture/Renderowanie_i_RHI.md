# ⚡ Renderowanie i Warstwa RHI

Podsystem graficzny silnika **VoxelEngine** jest zbudowany jako nowoczesny, modułowy potok oparty na **Vulkan 1.3** i wewnętrznej warstwie abstrakcji **`voxl::rhi`**. Centralnym koordynatorem klatki jest klasa [[api/renderer/Renderer|Renderer]], która łączy deklaratywny graf renderowania (`RenderGraph`), asynchroniczną kompilację potoków, selekcję widoczności po stronie GPU (GPU-Driven Culling), opcjonalne sprzętowe śledzenie promieni dla cieni i globalnego oświetlenia (Hardware RT Voxel GI) oraz potok **HDR + Bloom + ACES Filmic Tone Mapping**.

---

## 🏗️ 1. Architektura Stosu Graficznego

Stos renderowania dzieli się na cztery wyraźne warstwy, od wysokopoziomowego koordynatora klatki aż po konkretny backend Vulkan 1.3 i shadery SPIR-V:

```mermaid
flowchart TD
    Engine["VoxelEngine (pętla główna)"] --> Rend["Renderer (koordynator klatki)"]

    Rend --> Passes["Passy Renderujące"]
    Rend --> Memory["MegaBuffer (512 MB VB / 256 MB IB)"]
    Rend --> Settings["RenderSettings i SceneLightingUBO"]
    Rend --> RHI["Rdzeń RHI (voxl::rhi)"]

    Passes --> GI["VoxelGIPass (RT Shadows i 1-bounce GI)"]
    Passes --> Cull["GpuCullingPass (Compute Culling + MDI)"]
    Passes --> Post["PostProcessPass (HDR Bloom + ACES)"]
    Passes --> UI["ImGuiLayer (UI w Dynamic Rendering)"]

    RHI --> RG["RenderGraph (bariery Sync2 i aliasing)"]
    RHI --> APM["AsyncPipelineManager (pipeline_cache.bin)"]
    RHI --> Heap["MemoryHeap (VMA Placed Resources)"]
    RHI --> Vk["Backend Vulkan 1.3 (src/renderer/RHI/Vulkan)"]

    Passes --> Shaders["Shadery GLSL -> SPIR-V (glslc vulkan1.3)"]
```

### Mapa Dokumentacji Modułu Renderowania

* **Koordynator i Zasoby Wysokopoziomowe:**
  * [[api/renderer/Renderer|Renderer]] — główny obiekt renderera, inicjalizacja RHI, pętla klatki, potoki sceny i nieba, `VkQueryPool`.
  * [[api/renderer/MegaBuffer|MegaBuffer]] — globalne pule wierzchołków (512 MB) i indeksów (256 MB) z alokatorem First-Fit i koalescencją O(1).
  * [[api/renderer/RenderSettings|RenderSettings]] — parametry cyklu dnia/nocy, atmosfery, mgły, HDR/ACES, RT GI i distance cullingu (`computeAtmosphereParams()`, `SceneLightingUBO`).
  * [[api/renderer/Shaders|Shadery i Format Wierzchołka]] — kompletny wykaz 10 aktywnych shaderów GLSL, kompilacja `glslc --target-env=vulkan1.3`, układ `Vertex` (24 B) oraz nota o historycznym `voxel_gi.rint`.
* **Passy Renderujące:**
  * [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] — sprzętowe RT na trójkątach z [[api/renderer/MegaBuffer|MegaBuffer]] (per-chunk Triangle BLAS z budżetem 32/klatkę, leniwy TLAS, SBT).
  * [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] — GPU frustum i distance culling w `culling.comp` + `vkCmdDrawIndexedIndirectCount` (z fallbackiem CPU).
  * [[api/renderer/passes/PostProcessPass|PostProcessPass]] — 17-próbkowy bloom, ACES Filmic, korekcja nasycenia/kontrastu i winieta.
  * [[api/renderer/ImGuiLayer|ImGuiLayer]] — integracja Dear ImGui z Vulkan 1.3 Dynamic Rendering.
* **Warstwa RHI (`voxl::rhi`):**
  * [[rhi/01_Architektura_RHI_i_Typy_Bazowe|01. Architektura RHI i Typy Bazowe]] — `Result<T>`, `ResourceHandle`, `ResourcePool`, `IRHI`, `IDevice`, `ICommandList`.
  * [[rhi/02_Pamiec_i_MemoryHeap|02. Pamięć i MemoryHeap]] — dedykowane sterty VMA, `VmaVirtualBlock`, Placed Resources i [VmaUsage.cpp](../../src/renderer/VmaUsage.cpp).
  * [[rhi/03_RenderGraph_i_Aliasing|03. RenderGraph i Aliasing]] — kompilacja grafu, sortowanie topologiczne Kahna, dead-pass culling, aliasing zasobów tymczasowych i Sync2.
  * [[rhi/04_Asynchroniczna_Kompilacja_Potokow|04. Asynchroniczna Kompilacja Potoków]] — pula `std::jthread`, `FuturePipelineHandle` i trwały plik `pipeline_cache.bin`.
* **Backend Vulkan 1.3 (`voxl::rhi::Vulkan*`):**
  * [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|01. Inicjalizacja i Urządzenie]] — `VulkanRHI`, `VulkanDevice`, warstwy walidacji, wykrywanie rozszerzeń RT i Bindless, `DeletionQueue[2]`.
  * [[rhi/vulkan/02_Swapchain_i_WSI|02. Swapchain i WSI]] — `VulkanSwapchain`, format `B8G8R8A8_SRGB`, obsługa stanu `Occluded` i zmiany rozmiaru.
  * [[rhi/vulkan/03_Synchronizacja_i_Transfery|03. Synchronizacja i Transfery]] — `VulkanTimelineSemaphore`, `vkQueueSubmit2`, `VulkanQueueTransfer`, `VulkanStagingTransfer`.
  * [[rhi/vulkan/04_Komendy_i_Bindless|04. Komendy i Bindless]] — `VulkanCommandList` i `VulkanBindless` (`UPDATE_AFTER_BIND`).
  * [[rhi/vulkan/05_Ray_Tracing_i_SBT|05. Ray Tracing i SBT]] — `VulkanAccelerationStructureBuilder` oraz `ShaderBindingTable`.

---

## 🔄 2. Przepływ Klatki w `RenderGraph`

W każdej klatce (`Renderer::drawFrame()` → `recordCommandBuffer()`) silnik resetuje [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]], rejestruje zasoby importowane (`SwapchainBackbuffer`, `DepthBuffer`, bufory cullingu, opcjonalny `VoxelGIOutput`) oraz tymczasowy bufor HDR `SceneHDRColor` (`VK_FORMAT_R16G16B16A16_SFLOAT`), a następnie kompiluje i wykonuje poniższy graf passów:

```mermaid
flowchart LR
    Start["Begin Frame (Timeline Sync + QueryPool Start)"] --> GI["1. VoxelGI_RayTracing (opcjonalny RT)"]
    GI --> Clear["2a. ClearDrawCount (vkCmdFillBuffer = 0)"]
    Clear --> Cull["2b. GPUFrustumCulling (culling.comp, 64 watki)"]
    Cull --> Scene["3. SceneHDRPass (Sky HDR + Voxels MDI)"]
    Scene --> Post["4. HDRPostProcessAndImGui (Bloom + ACES + ImGui)"]
    Post --> Readback["5. Readback DrawCount + QueryPool End"]
    Readback --> Present["Submit (vkQueueSubmit2) i Present"]
```

### Szczegóły Poszczególnych Etapów Klatki

1. **Odczyt metryk z poprzedniej klatki w slocie (`frameIndex`):**
   * Jeżeli slot `frameIndex` (`MAX_FRAMES_IN_FLIGHT = 2`) był już wcześniej użyty, [[api/renderer/Renderer|Renderer]] pobiera parę timestampów z `VkQueryPool` (`VK_QUERY_RESULT_64_BIT`), wylicza `m_gpuFrameTime` (w ms) przy użyciu `timestampPeriod`, a [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] odczytuje zmapowany bufor readback z liczbą widocznych chunków (`m_drawnChunksCount`).
2. **Pass `VoxelGI_RayTracing` (opcjonalny — [[api/renderer/passes/VoxelGIPass|VoxelGIPass]]):**
   * Aktywny, gdy urządzenie wspiera sprzętowy RT i użytkownik włączył `RenderSettings::enableRayTracingGI`.
   * Buduje przyrostowo brakujące lub zmodyfikowane per-chunk **Triangle BLAS** bezpośrednio na adresach BDA buforów [[api/renderer/MegaBuffer|MegaBuffer]] (limit `32` BLAS-y/klatkę, priorytet dla chunków edytowanych) i przebudowuje **TLAS** wyłącznie przy zmianach sceny.
   * Zapisuje pełnoekranową teksturę `VoxelGIOutput` (`R16G16B16A16_SFLOAT`): `RGB` = 1-odbiciowe pośrednie oświetlenie / AO (2 deterministyczne promienie bez szumu), `A` = widoczność cienia słońca/księżyca.
3. **Passy `ClearDrawCount` i `GPUFrustumCulling` ([[api/renderer/passes/GpuCullingPass|GpuCullingPass]]):**
   * CPU zapisuje dane AABB (`ChunkCullData`, 32 B) oraz pełną listę komend (`VkDrawIndexedIndirectCommand`, 20 B) dla wszystkich aktywnych [[api/world/Chunk|chunków]] (do `65 536` komend na klatkę).
   * `ClearDrawCount` zeruje licznik `DrawCountBuffer` (`vkCmdFillBuffer`).
   * `GPUFrustumCulling` uruchamia shader [culling.comp](../../shaders/culling.comp) (`local_size_x = 64`), który wykonuje test 6 płaszczyzn [[api/core/Frustum|Frustum]] oraz opcjonalny distance culling, kompaktyzując widoczne komendy do `IndirectOutputBuffer` za pomocą `atomicAdd`.
   * Jeśli GPU nie wspiera `drawIndirectCount` lub potok compute wciąż się kompiluje, pass przełącza się automatycznie na **fallback CPU** z `Frustum::intersectsAABB()` i `vkCmdDrawIndexedIndirect`.
4. **Pass `SceneHDRPass` (Dynamic Rendering → `SceneHDRColor` + `DepthBuffer`):**
   * Renderuje do tymczasowej tekstury HDR `SceneHDRColor` (`VK_FORMAT_R16G16B16A16_SFLOAT`) z buforem głębokości `DepthBuffer` (preferowany `VK_FORMAT_D32_SFLOAT`).
   * **Krok 4a — Proceduralne Niebo HDR:** pełnoekranowy trójkąt (`sky.vert` + `sky.frag`, depth test wyłączony) rysujący gradient zenit-horyzont, tarczę słońca z poświatą Mie i koroną, zmierzch oraz nocny księżyc i migoczące gwiazdy.
   * **Krok 4b — Geometria Wokseli:** potok `shader.vert` + `shader.frag` (back-face culling, `VK_FRONT_FACE_COUNTER_CLOCKWISE`, `VK_COMPARE_OP_LESS`). Przekazuje 128-bajtowe `GraphicsPushConstants` (`mvp` i `model` ze skalą `0.05f`), wiąże globalny `MegaVertexBuffer` i `MegaIndexBuffer` oraz wywołuje pojedyncze `vkCmdDrawIndexedIndirectCount` (lub `vkCmdDrawIndexedIndirect` w fallbacku).
   * **Cieniowanie bez wektorów normalnych w wierzchołkach:** 24-bajtowy `Vertex` ([Vertex.h](../../src/renderer/Vertex.h)) przechowuje wyłącznie pozycję i kolor (`2 × glm::vec3`). Ostre płaskie normalne ścian wokseli są rekonstruowane na żywo w [shader.frag](../../shaders/shader.frag) z pochodnych ekranowych `dFdxFine(fragWorldPos)` i `dFdyFine(fragWorldPos)`.
   * **Oświetlenie i atmosfera:** opisane w `SceneLightingUBO` (`208 B`, `set = 0, binding = 1`) oraz próbkowana tekstura `voxelGIImage` (`set = 0, binding = 0`, lub 1×1 fallback przy wyłączonym RT).
5. **Pass `HDRPostProcessAndImGui` (Dynamic Rendering → `SwapchainBackbuffer`):**
   * Oznaczony `setSideEffect(true)`, aby nie został usunięty przez dead-pass culling w [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]].
   * [[api/renderer/passes/PostProcessPass|PostProcessPass]] czyta `SceneHDRColor` jako `SHADER_READ_ONLY_OPTIMAL`, wykonuje 17-próbkowy bloom, ekspozycję, ACES Filmic Tone Mapping, korekcję nasycenia/kontrastu i winietę.
   * Następnie [[api/renderer/ImGuiLayer|ImGuiLayer]] renderuje wszystkie panele diagnostyczne i celownik bezpośrednio na obraz swapchaina.
   * Po zakończeniu passa `RenderGraph` automatycznie wstawia barierę Sync2 przechodzącą `SwapchainBackbuffer` do `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR`.
6. **Readback i Zamknięcie Pomiaru:**
   * `GpuCullingPass::recordReadbackCopy()` kopiuje 4-bajtowy `DrawCount` do bufora `HostReadback` z barierami Sync2 (`COMPUTE → TRANSFER → HOST`).
   * `vkCmdWriteTimestamp` na etapie `VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT` zamyka pomiar czasu klatki GPU.

---

## 🔗 3. Synchronizacja, Pamięć i Dynamic Rendering

* **Dynamic Rendering (Vulkan 1.3):** Silnik nie używa klasycznych obiektów `VkRenderPass` ani `VkFramebuffer`. Wszystkie passy graficzne (`SceneHDRPass`, `HDRPostProcessAndImGui`, a także `ImGuiLayer` z flagą `UseDynamicRendering = true`) korzystają z `vkCmdBeginRendering` / `vkCmdEndRendering`.
* **Synchronizacja CPU–GPU i Kolejek:**
  * Zamiast klasycznych płotków (`VkFence`), cykl podwójnego buforowania (`MAX_FRAMES_IN_FLIGHT = 2`) opiera się na **Timeline Semaphores** (`VulkanTimelineSemaphore`) oraz `vkQueueSubmit2` (Synchronization2).
  * Prezentacja WSI korzysta z binarnych semaforów `imageAvailable` (per slot klatki) oraz `renderFinished` (per obraz swapchaina).
  * Wszystkie bariery pamięci i przejścia layoutów między passami są wyliczane automatycznie przez [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] za pomocą `vkCmdPipelineBarrier2`.
* **Zarządzanie Pamięcią GPU:**
  * Alokacje realizowane są przez **Vulkan Memory Allocator (VMA)** (skompilowany w [VmaUsage.cpp](../../src/renderer/VmaUsage.cpp) z włączonym `VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT`).
  * Geometria świata mieszka w dwóch globalnych buforach [[api/renderer/MegaBuffer|MegaBuffer]] (512 MB na wierzchołki, 256 MB na indeksy), a zasoby tymczasowe `RenderGraph` (takie jak `SceneHDRColor`) są aliasowane w pulach [[rhi/02_Pamiec_i_MemoryHeap|MemoryHeap]].
  * `VulkanBindless` rejestruje bufory [[api/renderer/MegaBuffer|MegaBuffer]], bufory cullingu oraz tekstury `VoxelGIOutput` po stronie CPU (obecne potoki nadal wiążą dedykowane descriptor sety `set = 0` — pełne użycie bindless w shaderach znajduje się w [[planning/Roadmap|Roadmapie]]).

---

> [!NOTE]
> Gdy okno zostanie zminimalizowane (`extent = 0×0` lub `SwapchainStatus::Occluded`), [[api/renderer/Renderer|Renderer]] bezpiecznie wstrzymuje rysowanie (`isOccluded() == true`), a [[api/core/VoxelEngine|VoxelEngine]] usypia pętlę przez `glfwWaitEvents()` i po przywróceniu okna odbudowuje swapchain, `DepthBuffer` oraz obrazy `VoxelGIPass` przez `Renderer::onResize()`.
