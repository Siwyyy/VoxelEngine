# 🌲 VoxelEngine — Skarbiec Wiedzy (Obsidian Vault)

Witaj w dokumentacji **VoxelEngine**! Jest to wysokowydajny silnik wokselowy napisany w **C++23** z wykorzystaniem interfejsu **Vulkan 1.3** za pośrednictwem modularnej warstwy abstrakcji **RHI (`voxl::rhi`)** oraz deklaratywnego **RenderGraph**.

Dokumentacja odzwierciedla aktualną architekturę kodu źródłowego ([src/](../src/main.cpp) oraz [shaders/](../shaders/shader.frag)): GPU-Driven Culling (`vkCmdDrawIndexedIndirectCount`), sprzętowy Ray Tracing Voxel GI (Triangle BLAS bezpośrednio na `MegaBuffer`), proceduralne niebo HDR, post-processing ACES/Bloom oraz wielowątkowy system chunków `32×32×32`.

---

## 🗺️ Mapa Zawartości (Map of Content)

### 🎮 1. Architektura Ogólna i Cykl Życia
* **[[01_Architektura_Ogolna]]** — Pętla silnika, klasy bazowe, cykl życia okna, inicjalizacja logów (`Log::init`), obsługa minimalizacji/okluzji, 4 panele ImGui oraz dwuetapowy potok ładowania chunków.
* Karty API: [[api/VoxelEngine|VoxelEngine]] · [[api/Window|Window]] · [[api/Camera|Camera]] · [[api/Frustum|Frustum]] · [[api/Time|Time]] · [[api/ThreadPool|ThreadPool]] · [[api/FileSystem|FileSystem]]

### ⚡ 2. Renderowanie, Passy i Shadery
* **[[02_Renderowanie_i_RHI]]** — Główny przegląd potoku graficznego HDR (`VoxelGI_RayTracing` → `GPUFrustumCulling` → `SceneHDRPass` [niebo + woksele] → `HDRPostProcessAndImGui`), zarządzania `MegaBuffer` i synchronizacji Timeline Semaphores.
* **[[renderer/Shaders|Shadery i Format Wierzchołka]]** — Kompletne zestawienie wszystkich 10 aktywnych shaderów GLSL (`glslc --target-env=vulkan1.3`), układu 24-bajtowego `Vertex` oraz uwaga o historycznym `voxel_gi.rint`.
* Karty API: [[api/Renderer|Renderer]] · [[api/MegaBuffer|MegaBuffer]] · [[api/GpuCullingPass|GpuCullingPass]] · [[api/VoxelGIPass|VoxelGIPass]] · [[api/PostProcessPass|PostProcessPass]] · [[api/RenderSettings|RenderSettings]] · [[api/ImGuiLayer|ImGuiLayer]]

### 🧩 3. Warstwa RHI i Backend Vulkan 1.3
* **Rdzeń RHI (`voxl::rhi`):**
  * **[[rhi/01_Architektura_RHI_i_Typy_Bazowe|01. Architektura RHI i Typy Bazowe]]** — `Result<T>`, `RHIError`, `SwapchainStatus`, 64-bitowe `ResourceHandle`, `ResourcePool`, `IRHI`, `IDevice` i hierarchia `ICommandList`.
  * **[[rhi/02_Pamiec_i_MemoryHeap|02. Pamięć i MemoryHeap]]** — Dedykowane sterty VMA, `VmaVirtualBlock` i Placed Resources pod aliasing.
  * **[[rhi/03_RenderGraph_i_Aliasing|03. RenderGraph i Aliasing Pamięci]]** — 6 etapów `compile()`, algorytm Kahna, dead-pass culling, pakowanie pamięci tymczasowej i automatyczne bariery Sync2.
  * **[[rhi/04_Asynchroniczna_Kompilacja_Potokow|04. Asynchroniczna Kompilacja Potoków]]** — `AsyncPipelineManager`, pula `std::jthread`, per-worker `VkPipelineCache` i zapis `pipeline_cache.bin`.
* **Backend Vulkan 1.3 (`src/renderer/RHI/Vulkan/`):**
  * **[[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|01. Inicjalizacja i Urządzenie]]** — `VulkanRHI`, `VulkanDevice`, 4 rodziny kolejek, próbkowanie funkcji 1.2/1.3/RT, VMA BDA, `DeletionQueue` i thread-local command pools.
  * **[[rhi/vulkan/02_Swapchain_i_WSI|02. Swapchain i WSI]]** — `VulkanSwapchain`, format `B8G8R8A8_SRGB`, `MAILBOX`/`FIFO`, obsługa `Occluded` i resize z `oldSwapchain`.
  * **[[rhi/vulkan/03_Synchronizacja_i_Transfery|03. Synchronizacja i Transfery]]** — `VulkanTimelineSemaphore`, `vkQueueSubmit2`, `VulkanQueueTransfer` i `VulkanStagingTransfer`.
  * **[[rhi/vulkan/04_Komendy_i_Bindless|04. Komendy i Bindless]]** — `VulkanCommandList` (Dynamic Rendering, `drawIndexedIndirectCount`) oraz 3-bindingowa sterta `VulkanBindless`.
  * **[[rhi/vulkan/05_Ray_Tracing_i_SBT|05. Ray Tracing i SBT]]** — `VulkanAccelerationStructureBuilder` (Triangle BLAS / TLAS) i `ShaderBindingTable`.

### 🌍 4. System Świata, Chunki i Algorytmy
* **[[03_System_Swiata_i_Chunki]]** — Reprezentacja chunków `32×32×32` (`std::array` + `std::mdspan`), podział `World` / `ChunkManager`, dwuetapowe streamowanie priorytetowe, limit RAM i 3-klatkowe GC.
* **Algorytmy:**
  * [[algorithms/Greedy_Meshing|Greedy Meshing]] — Scalanie ścian i międzychunkowy Face Culling.
  * [[algorithms/Frustum_Culling|Frustum Culling (GPU)]] — Ekstrakcja 6 płaszczyzn i kompakcja AABB w `culling.comp`.
  * [[algorithms/Kompresja_RLE|Kompresja RLE]] — Binarny zapis i odczyt chunków (`chunk_x_y_z.bin`).
  * [[algorithms/Raycasting_DDA|Raycasting DDA]] — Przechodzenie siatki 3D w `VoxelRaycaster` (zasięg 60 wokseli / 200 kroków).
* Karty API: [[api/World|World]] · [[api/ChunkManager|ChunkManager]] · [[api/Chunk|Chunk]] · [[api/VoxelRaycaster|VoxelRaycaster]] · [[api/WorldTypes|WorldTypes]]

### ⌨️ 5. System Wejścia i Interakcja
* **[[04_System_Wejscia]]** — `InputCodes` (`KeyCode` / `MouseCode`), `InputAction`, `GLFWInput` (`std::to_underlying`), mapowanie w `ActionManager` i interakcja z terenem (cooldown 50 ms).
* Karta API: [[api/Input|Input i ActionManager]]

### 📈 6. Optymalizacje i Wydajność
* **[[05_Optymalizacje_i_Wydajnosc]]** — GPU-Driven Culling, aliasing w `RenderGraph`, `MegaBuffer`, `AsyncPipelineManager`, zero-copy Triangle BLAS (budżet 32/klatkę), 24-bajtowy `Vertex`, Early-Z front-to-back oraz 4 panele profilowania w ImGui.

### 📋 7. Dalszy Rozwój i Koncepcje
* **[[06_Roadmap]]** — Zweryfikowana lista prac (odhaczony cykl dnia/nocy, C++23 i rdzeń RHI; sekcja domknięcia RHI/Renderera, Hi-Z, fizyka gracza, oświetlenie dynamiczne, struktury i płyny).
* **[[07_Koncepcja_Silnika_Hybrydowego]]** — Zaadaptowana pod `Renderer`/`RenderGraph`/`ChunkManager` koncepcja integracji modeli `.vox`/`.gltf` (`AssetManager`), systemu SoA/ECS encji, fizyki (`PhysicsSystem`) i sypkich cząsteczek (`VoxelParticleSystem`) z GPU Instancingiem i Ray Tracingiem.

---

## 🛠️ Szybki Start (Sterowanie w Grze)

* `W, A, S, D` — Ruch kamery w płaszczyźnie poziomej XZ (`MoveForward`, `MoveBackward`, `MoveLeft`, `MoveRight`).
* `Spacja / Lewy Shift` — Lot w górę / w dół (`MoveUp`, `MoveDown`).
* `TAB` — Przełączanie kursora myszy (`ToggleCursor` — włącza/wyłącza interakcję z panelami ImGui).
* `Lewy Przycisk Myszy` — Niszczenie wokseli (`Interact`, ustawia `BlockType::Air`).
* `Prawy Przycisk Myszy` — Stawianie wokseli (`SecondaryInteract`, obecnie ustawia `BlockType::Stone`).
* `ESC` — Bezpieczne wyjście z aplikacji (`Exit` — wyświetla ekran zapisu i zapisuje świat oraz stan gracza).

---

> [!TIP]
> **Wskazówka Obsidian:** Otwórz widok grafu (`Ctrl + G`), aby zobaczyć pełną sieć 42 powiązanych notatek dokumentacji — wszystkie moduły (`api/`, `algorithms/`, `renderer/`, `rhi/`, `rhi/vulkan/`) są bezpośrednio osiągalne z tej mapy treści.
