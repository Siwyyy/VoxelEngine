# 📝 Roadmap

Powrót do: [[00_Home|Strona główna]] | Powiązane: [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]], [[architecture/Optymalizacje_i_Wydajnosc|Optymalizacje i wydajność]], [[planning/Koncepcja_Silnika_Hybrydowego|Koncepcja silnika hybrydowego]]

> [!NOTE]
> **Punkt wyjścia (aktualny stan kodu):** Silnik **VoxelEngine** działa w standardzie **C++23** na **Vulkan 1.3** z modularną warstwą `voxl::rhi`, grafem renderowania [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] (aliasing zasobów tymczasowych + Sync2), asynchroniczną kompilacją potoków ([[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]]), sprzętowym cullingiem GPU ([[api/renderer/passes/GpuCullingPass|GpuCullingPass]]), sprzętowym Ray Tracing Voxel GI ([[api/renderer/passes/VoxelGIPass|VoxelGIPass]]), post-processingiem HDR + ACES ([[api/renderer/passes/PostProcessPass|PostProcessPass]]) oraz mikrowokselowym światem `32×32×32` (`VOXEL_SIZE = 0.05 m`) zarządzanym przez [[api/world/ChunkManager|ChunkManager]].

---

## 🔧 1. Domknięcie RHI i Renderera

Realne luki i usprawnienia warstwy renderującej zidentyfikowane w bieżącej implementacji `voxl::rhi` i [[api/renderer/Renderer|Renderer]].

- [ ] **Podpięcie Global Bindless do potoków i shaderów** *(częściowo gotowe)*: [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]] działa i rejestruje bufory (`MegaBuffer`, bufory cullingu) oraz obrazy GI po stronie CPU, ale żaden `VkPipelineLayout` nie podpina jeszcze jego descriptor set layoutu (np. jako `set = 1`) i żaden shader nie używa `GL_EXT_nonuniform_qualifier`. Należy spiąć descriptor set bindless z potokami w [[api/renderer/Renderer|Renderer]] oraz usunąć pusty stub `bindGlobalDescriptorHeap()` bez argumentów z [VulkanCommandList.h](../../src/renderer/RHI/Vulkan/VulkanCommandList.h).
- [ ] **Two-Phase GPU Hi-Z Occlusion Culling** *(wysoki priorytet)*: Zamiast klasycznych zapytań occlusion queries — dodanie passa `HiZPyramidPass` jako **transient texture** w [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] (co wykorzysta istniejący aliasing pamięci VRAM), rejestracja piramidy głębokości w [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]] (binding `1`: `SAMPLED_IMAGE_BINDING`) oraz rozszerzenie [culling.comp](../../shaders/culling.comp) o test Hi-Z dla AABB chunków `32³`.
- [ ] **Persistent GPU Scene Buffer w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]]**: Utrzymywanie buforów `ChunkCullData` (AABB) i `VkDrawIndexedIndirectCommand` trwale w slotach na GPU — przy załadowaniu, remeshu lub wyładowaniu chunka CPU aktualizuje wyłącznie **jeden slot**, zamiast co klatkę przepisywać całą listę aktywnych chunków do mapowanych buforów `m_cullDataMapped` / `m_indirectInputMapped`. Szczegóły: [[architecture/Wzorce_Chunk_Streaming|Wzorce architektoniczne chunk streamingu]].
- [ ] **Async Transfer Queue dla `MegaBuffer` (VRAM `DeviceLocal` + staging ring)**: Przeniesienie [[api/renderer/MegaBuffer|MegaBuffer]] z pamięci `CPU_TO_GPU` na dedykowaną pamięć `DeviceLocal` (`GPU_ONLY` VRAM) z kopiowaniem po kolejce `QueueType::Transfer` przy użyciu już istniejących narzędzi `VulkanQueueTransfer` i `VulkanStagingTransfer` ([[rhi/vulkan/03_Synchronizacja_i_Transfery|Synchronizacja i transfery]]). Eliminuje to narzut odczytów przez magistralę PCIe podczas rasteryzacji i trawersacji BLAS. W dalszym kroku opcjonalne uruchomienie **Async Compute** w `RenderGraph` dla [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] oraz generowania piramidy Hi-Z.
- [ ] **Asynchroniczna kompilacja potoku Ray Tracing + rozwój Voxel GI**: Dodanie `compileRayTracingPipelineAsync()` do [[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]] (obecnie `VoxelGIPass::init()` kompiluje potok RT synchronicznie bez `VkPipelineCache`) oraz posprzątanie martwego kodu po proceduralnym wariancie AABB ([voxel_gi.rint](../../shaders/voxel_gi.rint) i `buildBLAS(AABB)`). Opcjonalny kierunek rozwoju oświetlenia globalnego: filtr czasowo-przestrzenny **SVGF denoising** (z wektorami ruchu) lub **DDGI / 3D probe volume** dla wieloodbiciowego GI.
- [ ] **Przezroczysta woda i materiały (Water / Snow)** *(częściowo gotowe)*: [shader.frag](../../shaders/shader.frag) posiada już obsługę refleksów Fresnela i połysku dla heurystyk `isWater` i `isSnow`, a `BlockType::Water = 6` jest zdefiniowany w [Chunk.h](../../src/world/Chunk.h), lecz generator terenu nie stawia jeszcze wody ani śniegu, a [[api/renderer/Renderer|Renderer]] nie posiada osobnego passa dla geometrii przezroczystej. Planowane rozwiązanie: osobny sub-bufor i przebieg `TransparentWaterPass` wewnątrz `SceneHDRPass` (odczyt bufora głębi bez zapisu `depthWriteEnable = VK_FALSE`, włączony alpha blending) oraz generacja poziomu wody i biomów śnieżnych.
- [ ] **Włączenie interaktywnego resize okna (WSI)** *(prawie gotowe)*: `Renderer::onResize()` i `VulkanSwapchain::resize()` ([[rhi/vulkan/02_Swapchain_i_WSI|Swapchain i WSI]]) są już zaimplementowane — wystarczy zmienić `GLFW_RESIZABLE` z `GLFW_FALSE` na `GLFW_TRUE` w [Window.cpp](../../src/core/Window.cpp) i podpiąć `glfwSetFramebufferSizeCallback` w [[api/core/Window|Window]].
- [ ] **Drobne domknięcia warstwy RHI**:
  - Implementacja `ITransferCommandList::copyBufferToTexture()` pod ładowanie tekstur bloków i materiałów modeli 3D.
  - Zastąpienie domyślnego `UINT64_MAX` skończonym limitem czasu (np. `5–10 s`) w `VulkanTimelineSemaphore::wait()` ([VulkanSync.h](../../src/renderer/RHI/Vulkan/VulkanSync.h)) w celu deterministycznego wykrywania TDR / `RHIError::DeviceLost`.
  - Spięcie `insertBreadcrumb()` ze znacznikami debugowymi `vkCmdBeginDebugUtilsLabelEXT` / `vkCmdEndDebugUtilsLabelEXT` wokół każdego passa [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] pod profilowanie w RenderDoc i Nsight Graphics.
  - *(Opcjonalnie)* Ujednolicenie alokatora pamięci tymczasowej w `RenderGraph::allocateTransientMemory()` ([RenderGraph.cpp](../../src/renderer/RHI/RenderGraph.cpp)) z `MemoryHeap::allocateVirtualSpace()` (`VmaVirtualBlock`) — obecny zachłanny alokator przedziałowy `ByteInterval` działa poprawnie i pozwala jawnie wykrywać `hasAliasedOverlap` pod bariery Sync2.
  - *(Opcjonalnie)* Uproszczenie sygnatury `IRHI::createDevice(std::span<const PhysicalAdapterInfo>)` do pojedynczego adaptera, ponieważ [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanRHI::createDevice()]] świadomie działa w trybie single-GPU.

> [!NOTE]
> **Zweryfikowane pozycje z wcześniejszego audytu RHI (już wdrożone w kodzie):**
> - Próbkowanie `voxelGIImage` w głównym shaderze [shader.frag](../../shaders/shader.frag) (mieszanie cieni RT i pośredniego GI przy `scene.giParams.z > 0.5`).
> - Culling dystansowy `CullingFlags::EnableDistance` (`withinMaxDistanceAABB`) w [culling.comp](../../shaders/culling.comp).
> - Usunięcie pustych przeciążeń kompatybilności `buildAccelerationStructure()` i `traceRays()` z [ICommandList.h](../../src/renderer/RHI/ICommandList.h) i [VulkanCommandList.h](../../src/renderer/RHI/Vulkan/VulkanCommandList.h).

---

## 🎮 2. Fizyka i Poruszanie się

Urealnienie poruszania się gracza w świecie mikrowokselowym (`VOXEL_SIZE = 0.05 m`, czyli 20 wokseli na 1 metr).

- [ ] **Kontroler gracza (`PlayerController`) oddzielony od [[api/core/Camera|Camera]]**: Kamera pozostaje czystą matematyką widoku i orientacji, natomiast `PlayerController` realizuje fizykę w stałym kroku czasowym (`fixed timestep`) z grawitacją w metrach (`-9.81 m/s²`) dopasowaną do stałej `VOXEL_SIZE = 0.05f` w [[api/world/WorldTypes|WorldTypes]].
- [ ] **Kolizje AABB-vs-voxel i micro-voxel auto-step**: Rozwiązywanie kolizji pudełka AABB gracza bezpośrednio na siatce chunków przez `ChunkManager::getBlockAt()` ([[api/world/ChunkManager|ChunkManager]]) z obowiązkowym **auto-stepem 4–8 wokseli (`20–40 cm`)**, niezbędnym przy mikrowokselowej skali terenu.
- [ ] **Chodzenie, skakanie i tryb lotu**: Dodanie akcji `InputAction::Jump` oraz `InputAction::ToggleFlyMode` (przełączanie trybu Spectator vs chodzenie) w [InputAction.h](../../src/input/InputAction.h) i [[api/input/Input|ActionManager]].
- [ ] **Właściwości podłoża (`BlockProperties`)**: Statyczna tabela właściwości per `BlockType` (tarcie/ślizganie np. dla lodu, przezroczystość, emisyjność, kolizyjność) — bez powiększania 1-bajtowej struktury `Block`.

---

## 🎨 3. Ulepszenia Graficzne i Wizualne

- [x] **Cykl dnia i nocy oraz atmosfera HDR**: Zaimplementowany kompletny system w [[api/renderer/RenderSettings|RenderSettings]] (`computeAtmosphereParams()`, `SceneLightingUBO`), proceduralne niebo HDR z tarczą słońca, poświatą Mie, zmierzchem, księżycem i gwiazdami ([sky.frag](../../shaders/sky.frag)), mgła atmosferyczna z in-scatteringiem ([shader.frag](../../shaders/shader.frag)) oraz panel ImGui *Lighting & Atmosphere* z presetami Dawn / Noon / Sunset / Night ([[api/renderer/ImGuiLayer|ImGuiLayer]]).
- [ ] **Wokselowe Ambient Occlusion (baked per-vertex)**: Szybki fallback wizualny bez sprzętowego RT oraz wyostrzenie styków wokseli. Wymaga włączenia 2-bitowego AO narożników do `MaskCell` w [[algorithms/Greedy_Meshing|Greedy Meshing]], obracania przekątnej quada (`ao0 + ao2 > ao1 + ao3`), zsynchronizowania układu [Vertex.h](../../src/renderer/Vertex.h) z odczytem wierzchołków w [voxel_gi.rchit](../../shaders/voxel_gi.rchit) (`vertexIndex * stride`) oraz tłumienia baked AO przy włączonym RT GI (`scene.giParams.z > 0.5`).
- [ ] **Dynamiczne oświetlenie (Point / Spot Lights + Emissive)**: Per-frame SSBO źródeł dynamicznych (w [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]] lub `set = 0, binding = 2`), a przy większej liczbie świateł (pochodnie, lampy) dedykowany compute pass **Clustered Forward+** w [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] przed `SceneHDRPass`, z opcjonalną emisją bloków uwzględnianą w [voxel_gi.rchit](../../shaders/voxel_gi.rchit).

---

## 🛠️ 4. Rozgrywka, Generacja Świata i Optymalizacja Streamingu

- [ ] **Wybór bloków (Hotbar `1–4` + ImGui)**: Dodanie akcji `SelectSlot1..4` i obsługi kółka myszy w [[api/input/Input|ActionManager]], usunięcie wpisanego na stałe `BlockType::Stone` w [World.cpp](../../src/world/World.cpp) oraz wyświetlenie paska wyboru bloków w [[api/renderer/ImGuiLayer|ImGuiLayer]].
- [ ] **Generator struktur (jaskinie 3D + drzewa międzychunkowe)**:
  - Bezstanowy szum 3D `FastNoiseLite` dla jaskiń wewnątrz `Chunk::generateTerrain()` ([[api/world/Chunk|Chunk]]).
  - Generowanie drzew zaprojektowane pod chunki `32³` (`1.6 m`, gdzie korony i pnie przekraczają granice sąsiednich chunków): deterministyczne kotwice pobierane z sąsiedztwa `±1` chunka (bez wyścigów danych w [[api/utils/ThreadPool|ThreadPool]]) lub 2-fazowa dekoracja w [[api/world/ChunkManager|ChunkManager]], wraz z nowymi typami bloków `Wood`, `Leaves`, `Sand`, `Snow`.
- [ ] **Optymalizacje zarządzania chunkami i streamingu** *(analiza w [[architecture/Wzorce_Chunk_Streaming|Wzorce architektoniczne chunk streamingu]])*:
  - **Kompresja chunków jednorodnych (*Uniform / Paletted Storage*) + *early-out* generatora**: chunki w całości z `Air` lub `Stone` przechowują 1 bajt `uniformType` zamiast alokować pełne 32 KB `std::array<Block, 32³>` w [Chunk.h](../../src/world/Chunk.h) (*copy-on-write* dopiero w `setBlock()`).
  - **Push-based Completed Queue zamiast `std::future`**: zastąpienie mapy `m_chunkFutures` i pollingu `wait_for(0)` kolejką `m_completedChunks` (jednorazowy `std::swap` na klatkę + opcjonalny budżet czasowy *time-slicing* `1–2 ms`).
  - **Binary Greedy Meshing**: przyspieszenie `Chunk::buildMesh()` za pomocą masek bitowych względem obecnego [[algorithms/Greedy_Meshing|Greedy Meshing]].
  - **Toroidalna tablica 3D (*Ring Buffer*) / Flat Hash Map (`ankerl::unordered_dense`) + Window Diff**: zastąpienie `std::unordered_map` (`m_chunkMap`) w [[api/world/ChunkManager|ChunkManager]] dla lokalności w cache i aktualizacji wyłącznie przesuwanej „ściany” okna przy zmianie chunka gracza (`m_pendingSpawnQueue` oraz kolejki `m_dirtyChunks`/`m_meshingChunks`/`m_activeChunkSet` są już wdrożone).
- [ ] **Dynamiczna fizyka płynów**: Rzadka kolejka aktywnych komórek (`std::unordered_map<ChunkCoord, FluidChunkData>`) zamiast zwiększania rozmiaru `Block` do 2 bajtów; symulacja o stałym kroku `10–20 Hz` z limitem operacji na klatkę i priorytetowym remeshingiem. Zależna od passa przezroczystej wody z sekcji 1.
- [ ] **Zapis ustawień (`ConfigManager` — `config.json` / `.ini`)**: Trwały zapis [[api/renderer/RenderSettings|RenderSettings]] (ekspozycja, mgła, cykl dnia/nocy, RT GI, distance culling), `renderDistance`, `memoryLimitGB`, czułości myszy oraz mapowania klawiszy w [[api/input/Input|ActionManager]].

---

## 🚀 5. Modernizacja Kodu (C++20 / C++23)

Przejście na nowoczesny standard C++23 w kluczowych podsystemach silnika zostało zrealizowane.

### 📦 Core, Input i Utils
- [x] **`std::expected` zamiast wyjątków w [[api/utils/FileSystem|FileSystem]] (`readFile`) oraz `Result<T, E>` w `voxl::rhi`**: Funkcyjna obsługa błędów I/O i RHI bez narzutu wyjątków.
- [x] **Algorytmy `std::ranges` w statystykach i cullingu**: `std::ranges::fold_left` w [[api/core/VoxelEngine|VoxelEngine]] (średni czas klatki) oraz `std::ranges::all_of` w [[api/core/Frustum|Frustum]].
- [x] **Silnie typowane wejście (`std::to_underlying`)**: `enum class KeyCode : uint16_t`, `enum class MouseCode : uint8_t` i `enum class InputAction : uint8_t` w [InputCodes.h](../../src/input/InputCodes.h) i [InputAction.h](../../src/input/InputAction.h), rzutowane przez `std::to_underlying` w [[api/input/Input|GLFWInput]] i spinane w `ActionManager`.
- [x] **Kolejka zadań z `std::move_only_function`**: Zastąpienie `std::function` w `ThreadPool::m_tasks` ([[api/utils/ThreadPool|ThreadPool]]), co eliminuje zbędne alokacje `std::make_shared` w `enqueue()`.

### 🌍 World (Świat)
- [x] **Płaskie tablice z widokiem `std::mdspan`**: Spłaszczona tablica `std::array<Block, CHUNK_SIZE * CHUNK_SIZE * CHUNK_SIZE>` (`32³ = 32 768` wokseli) z 3D widokiem `std::mdspan` i wielowymiarowym operatorem `[]` w [[api/world/Chunk|Chunk]].
- [x] **Eliminacja zagnieżdżonych pętli (`std::views::cartesian_product`)**: Generowanie terenu w `Chunk::generateTerrain()` oparte na widokach ranges.
- [x] **Nowoczesne formatowanie i logowanie (`std::format` / `std::print` / `std::println`)**: Zastąpienie strumieni `std::stringstream` i `std::cout` w [[api/world/WorldTypes|WorldTypes]] oraz pozostałych modułach silnika.

### 🎨 Renderer i RHI
- [x] **Zastąpienie par wskaźnik + rozmiar przez `std::span`**: Szablonowe `MegaBuffer::upload(const BlockAllocation&, std::span<const T>)` w [[api/renderer/MegaBuffer|MegaBuffer]].
- [x] **Monadyczny `std::optional` w alokacji**: `MegaBuffer::allocate()` zwraca `std::optional<BlockAllocation>`.
- [x] **Statyczny `std::array` w `Vertex`**: `Vertex::getAttributeDescriptions()` w [Vertex.h](../../src/renderer/Vertex.h) zwraca `std::array<VkVertexInputAttributeDescription, 2>` bez dynamicznej alokacji.

> [!TIP]
> Planowany pierwotnie potok `std::ranges` dla CPU Multi-Draw Indirect został zastąpiony znacznie wydajniejszym **GPU Compute Cullingiem** w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] ([culling.comp](../../shaders/culling.comp) + `vkCmdDrawIndexedIndirectCount`).

---

## 🏗️ 6. Architektura RHI (Render Hardware Interface) — Wdrożony Rdzeń

> [!IMPORTANT]
> **Zakres warstwy `voxl::rhi`:** RHI jest zaprojektowane jako **modularna warstwa abstrakcji dla Vulkan 1.3 + `RenderGraph`** (nagłówki RHI używają bezpośrednio typów Vulkan, takich jak `VkFormat`, `VkRenderingInfo` czy `VkDeviceAddress`). Silnik świadomie nie utrzymuje wielobackendowych portów DX12/Metal ani architektury Explicit Multi-GPU (`enumerateAdapters()` służy do wyboru pojedynczego, optymalnego adaptera GPU).

### 📋 Zrealizowane etapy wdrożenia RHI (Fazy 1–6)

- [x] **Faza 1: Typy bazowe i wirtualizacja zasobów**: `Result<T, E>` na `std::expected`, 64-bitowe generacyjne uchwyty `ResourceHandle<Tag>`, `ResourcePool` oraz wirtualne sterty pamięci `MemoryHeap` — [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI i typy bazowe]], [[rhi/02_Pamiec_i_MemoryHeap|Pamięć i MemoryHeap]].
- [x] **Faza 2: Urządzenie, hierarchia Command List i WSI**: `IRHI`, `IDevice`, dziedziczenie wirtualne `ICommandList` (`ITransfer`, `ICompute`, `IGraphics`, `IRayTracing`) oraz `VulkanSwapchain` z obsługą statusów `Optimal`, `Suboptimal`, `OutOfDate`, `Occluded` — [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Inicjalizacja i urządzenie]], [[rhi/vulkan/02_Swapchain_i_WSI|Swapchain i WSI]].
- [x] **Faza 3: Synchronizacja sprzętowa i transfery**: `VulkanTimelineSemaphore`, `vkQueueSubmit2`, mechanizmy `VulkanQueueTransfer` (Release/Acquire) i `VulkanStagingTransfer` — [[rhi/vulkan/03_Synchronizacja_i_Transfery|Synchronizacja i transfery]].
- [x] **Faza 4: RenderGraph i asynchroniczne potoki**: `RenderGraph` (walidacja, zależności RAW/WAW/WAR, sortowanie Kahna + dead-pass culling, zachłanny aliasing zasobów tymczasowych w `HeapPoolKey`, bariery Sync2) oraz `AsyncPipelineManager` z pulą `std::jthread` i trwałym `pipeline_cache.bin` — [[rhi/03_RenderGraph_i_Aliasing|RenderGraph i aliasing]], [[rhi/04_Asynchroniczna_Kompilacja_Potokow|Asynchroniczna kompilacja potoków]].
- [x] **Faza 5: GPU-Driven Rendering i Global Bindless**: `GpuCullingPass` (`shaders/culling.comp` + `drawIndexedIndirectCount` + CPU fallback), zunifikowany `VulkanCommandList` oraz descriptor heap `VulkanBindless` — [[rhi/vulkan/04_Komendy_i_Bindless|Komendy i Bindless]], [[api/renderer/passes/GpuCullingPass|GpuCullingPass]].
- [x] **Faza 6: Sprzętowy Ray Tracing Voxel GI**: Zero-copy **Triangle BLAS** budowany bezpośrednio na `MegaBuffer` (budżet `32/klatkę`), leniwie przebudowywany TLAS (`ChunkASInstance`), `ShaderBindingTable` oraz 3-etapowy potok `rgen`/`rmiss`/`rchit` — [[rhi/vulkan/05_Ray_Tracing_i_SBT|Ray Tracing i SBT]], [[api/renderer/passes/VoxelGIPass|VoxelGIPass]].

### 📐 Aktualny Schemat Architektury (`voxl::rhi` + `Renderer` + Passy)

Diagram przedstawia faktyczny układ klas zaimplementowanych w kodzie (`src/renderer/` oraz `src/renderer/RHI/`):

```mermaid
classDiagram
    class IRHI {
        <<interface>>
        +init(window) Result
        +shutdown() void
        +waitIdle() void
        +enumerateAdapters() vector
        +createDevice(adapters) Result
        +createSwapchain(window) Result
        +resizeSwapchain(handle, w, h) Result
        +beginFrame() Result
        +acquireNextImage(handle, outIdx) Result
        +endFrame() void
        +present(handle, waitSem, waitVal, imgIdx) Result
    }

    class IDevice {
        <<interface>>
        +getDeviceLimits() DeviceLimits
        +allocateMemoryHeap(desc) Result
        +createPlacedBuffer(desc, heap, offset) Result
        +createPlacedTexture(desc, heap, offset) Result
        +createBuffer(desc) Result
        +createTexture(desc) Result
        +createTimelineSemaphore(initialValue) Result
        +waitTimelineSemaphore(handle, val, timeoutNs) Result
        +getGraphicsCommandList() IGraphicsCommandList*
        +getComputeCommandList() IComputeCommandList*
        +getTransferCommandList() ITransferCommandList*
        +getRayTracingCommandList() IRayTracingCommandList*
        +submitCommandLists(desc) Result
        +initGlobalBindlessHeap() Result
        +createAccelerationStructure(desc) Result
    }

    class ICommandList {
        <<interface>>
        +begin() void
        +end() void
        +queueOwnershipTransfer(res, src, dst) void
        +insertBreadcrumb(markerName) void
    }

    class ITransferCommandList {
        <<interface>>
        +copyBuffer(src, dst, srcOff, dstOff, size) void
        +fillBuffer(dst, offset, size, data) void
    }

    class IComputeCommandList {
        <<interface>>
        +bindGlobalDescriptorHeap(bindPoint, layout, setIdx) void
        +pushConstants(layout, stages, offset, size, data) void
        +dispatchCompute(x, y, z) void
        +dispatchComputeIndirect(argsBuffer, offset) void
    }

    class IGraphicsCommandList {
        <<interface>>
        +beginRendering(renderingInfo) void
        +endRendering() void
        +setViewport(x, y, w, h, minD, maxD) void
        +setScissor(x, y, w, h) void
        +drawIndexed(idxCount, instCount, firstIdx, vtxOff, firstInst) void
        +drawIndexedIndirectCount(buf, off, cntBuf, cntOff, maxCnt, stride) void
    }

    class IRayTracingCommandList {
        <<interface>>
        +bindRayTracingPipeline(pipeline) void
        +bindRayTracingDescriptorSets(layout, firstSet, sets) void
        +buildAccelerationStructure(params, dstAS, scratch) void
        +accelerationStructureBarrier() void
        +traceRays(sbtRegions, w, h, d) void
    }

    class VulkanRHI {
        -VkInstance m_instance
        -unique_ptr~VulkanDevice~ m_device
        -ResourcePool m_swapchains
        -TimelineSemaphoreHandle m_frameTimelineSemaphore
    }

    class VulkanDevice {
        -VkDevice m_device
        -VmaAllocator m_allocator
        -VulkanBindless m_bindlessHeap
        -array~DeletionQueue, 2~ m_deletionQueues
        -unordered_map m_threadPools
    }

    class VulkanCommandList {
        -VulkanDevice* m_device
        -VkCommandBuffer m_commandBuffer
        -QueueType m_queueType
    }

    class VulkanBindless {
        +registerStorageBuffer(buf, off, range) uint32_t
        +registerSampledImage(view, sampler, layout) uint32_t
        +registerStorageImage(view, layout) uint32_t
    }

    class RenderGraph {
        +addPass(name) RGPass
        +importTexture(name, handle, initState, finalState) RGTextureHandle
        +importBuffer(name, handle, initState, finalState) RGBufferHandle
        +createTransientTexture(name, desc) RGTextureHandle
        +createTransientBuffer(name, desc) RGBufferHandle
        +compile() Result
        +execute(cmdList) void
    }

    class AsyncPipelineManager {
        +initialize(device, cacheFilePath, workerThreads) Result
        +compileGraphicsPipelineAsync(desc) FuturePipelineHandle
        +compileComputePipelineAsync(desc) FuturePipelineHandle
        +tryGetPipeline(handle, fallback) VkPipeline
        +resolvePipeline(handle) Result
    }

    class Renderer {
        -unique_ptr~VulkanRHI~ m_rhi
        -VulkanDevice* m_device
        -unique_ptr~RenderGraph~ m_renderGraph
        -unique_ptr~AsyncPipelineManager~ m_pipelineManager
        -unique_ptr~MegaBuffer~ m_megaVertexBuffer
        -unique_ptr~MegaBuffer~ m_megaIndexBuffer
        -RenderSettings m_settings
        -GpuCullingPass m_gpuCullingPass
        -VoxelGIPass m_voxelGIPass
        -PostProcessPass m_postProcessPass
        -ImGuiLayer m_imguiLayer
        +drawFrame(viewMatrix, chunks) void
        +onResize(width, height) void
    }

    class GpuCullingPass {
        +prepareAndAddPasses(rg, frameIdx, frustum, camPos, chunks) FrameOutput
        +recordDraw(cmd, frameIdx, output) void
    }

    class VoxelGIPass {
        -unique_ptr~VulkanAccelerationStructureBuilder~ m_asBuilder
        -ShaderBindingTable m_sbt
        +addPass(rg, frameIdx, extent, view, proj, atmo, enabled, chunks) RGTextureHandle
    }

    class PostProcessPass {
        +record(cmd, frameIdx, hdrView, extent, settings) void
    }

    class ImGuiLayer {
        +render(commandBuffer) void
    }

    ICommandList <|-- ITransferCommandList
    ITransferCommandList <|-- IComputeCommandList
    IComputeCommandList <|-- IGraphicsCommandList
    IComputeCommandList <|-- IRayTracingCommandList

    IRHI <|-- VulkanRHI
    IDevice <|-- VulkanDevice
    IGraphicsCommandList <|-- VulkanCommandList
    IRayTracingCommandList <|-- VulkanCommandList

    VulkanRHI *-- VulkanDevice
    VulkanDevice *-- VulkanBindless
    VulkanDevice ..> VulkanCommandList : tworzy per wątek/klatka

    Renderer *-- VulkanRHI
    Renderer *-- RenderGraph
    Renderer *-- AsyncPipelineManager
    Renderer *-- GpuCullingPass
    Renderer *-- VoxelGIPass
    Renderer *-- PostProcessPass
    Renderer *-- ImGuiLayer
    RenderGraph --> VulkanDevice : zarządza stertami i Sync2
```
