# 📈 Optymalizacje i Wydajność

Silnik [[api/core/VoxelEngine|VoxelEngine]] został zaprojektowany z myślą o płynnym renderowaniu rozległych, mikrowokselowych światów (`VOXEL_SIZE = 0.05 m`) przy dużym zasięgu widzenia (`renderDistance = 24` chunki, do `64` w UI) oraz minimalnym narzucie CPU. Poniżej zebrano kluczowe techniki optymalizacyjne zaimplementowane aktualnie w kodzie źródłowym.

---

## 🪓 1. Optymalizacja Geometrii i Kompaktowy Wierzchołek

W obecnym silniku każdy [[api/world/Chunk|chunk]] ma wymiar **`32 × 32 × 32`** (`32 768` wokseli, 32 KB surowych danych w płaskiej tablicy `std::array<Block, 32768>` z widokiem 3D `std::mdspan`). Naiwne renderowanie każdego pełnego bloku jako 12 trójkątów dawałoby nawet ~393 tys. trójkątów na jeden chunk.

* **Face Culling (również na granicach chunków):** Ściany stykające się z sąsiednimi pełnymi blokami (w tym przez wskaźniki sąsiadów `Chunk::m_neighbors`) są odrzucane przed generowaniem wierzchołków.
* **[[algorithms/Greedy_Meshing|Greedy Meshing]]:** Sąsiadujące, widoczne ściany tego samego typu i cieniowania kierunkowego są scalane w pojedyncze prostokąty (quady), redukując liczbę wierzchołków i indeksów o ponad 90%.
* **24-bajtowy `Vertex` bez normalnych:** Struktura `Vertex` ([Vertex.h](../../src/renderer/Vertex.h)) przechowuje wyłącznie `glm::vec3 pos` (12 B) i `glm::vec3 color` (12 B). Zamiast przechowywać normalne w VRAM i powiększać `MegaVertexBuffer` o 50%, ostre normalne ścian wokseli są rekonstruowane w [shader.frag](../../shaders/shader.frag) przez pochodne ekranowe `dFdxFine(fragWorldPos)` i `dFdyFine(fragWorldPos)`.
* **[[algorithms/Kompresja_RLE|Kompresja RLE]] na dysku:** Zmodyfikowane chunki (`m_isSaveDirty`) zapisywane są strumieniowo w formacie RLE (np. pusty chunk `32³` zajmuje zaledwie 5 bajtów zamiast 32 KB).

---

## 🚀 2. GPU-Driven Culling i Multi-Draw Indirect Count

Zamiast wykonywać test widoczności dla tysięcy chunków na procesorze i wydawać osobne komendy rysowania, [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] przenosi selekcję na GPU:

1. **Compute Shader (`shaders/culling.comp`, `local_size_x = 64`):** Testuje równolegle do **`65 536` chunków** względem 6 płaszczyzn [[api/core/Frustum|Frustum]] oraz opcjonalnego zasięgu **Distance Culling** (`RenderSettings::enableDistanceCulling`, domyślnie `maxDrawDistance = 50.0 m`).
2. **Kompaktyzacja na GPU:** Widoczne komendy `VkDrawIndexedIndirectCommand` są upakowywane do bufora `IndirectOutputBuffer` (`DeviceLocal`) za pomocą atomowego licznika `atomicAdd(drawCount, 1u)` w `DrawCountBuffer`.
3. **Pojedynczy Draw Call (`vkCmdDrawIndexedIndirectCount`):** Cały widoczny świat wokseli jest rysowany jednym wywołaniem w `SceneHDRPass` — CPU nie musi nawet znać dokładnej liczby widocznych chunków przed wysłaniem komend (statystyka `m_drawnChunksCount` wraca asynchronicznie z 1-klatkowym opóźnieniem przez bufor `HostReadback`).
4. **Automatyczny CPU Fallback:** Jeśli urządzenie nie wspiera `drawIndirectCount` lub potok compute jest w trakcie kompilacji, [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] płynnie przełącza się na `Frustum::intersectsAABB()` + `isWithinMaxDistanceAABB()` po stronie CPU i `vkCmdDrawIndexedIndirect`.

---

## 💾 3. Globalna Pamięć GPU ([[api/renderer/MegaBuffer|MegaBuffer]]) i Aliasing w `RenderGraph`

* **[[api/renderer/MegaBuffer|MegaBuffer]] (Zero-Fragmentation Sub-Allocator):** [[api/renderer/Renderer|Renderer]] prealokuje dwa globalne bufory przez VMA: `m_megaVertexBuffer` (**512 MB**) oraz `m_megaIndexBuffer` (**256 MB**), stale zmapowane (`VMA_ALLOCATION_CREATE_MAPPED_BIT`). [[api/world/Chunk|Chunki]] alokują pod-zakresy metodą **First-Fit**, a przy zwalnianiu (`free()`) sąsiadujące bloki są natychmiastowo scalane (**koalescencja w czasie O(1)** wokół pozycji wstawienia).
* **Aliasing zasobów tymczasowych w [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]]:** Tekstury tymczasowe (np. `SceneHDRColor` w formacie `R16G16B16A16_SFLOAT`) nie wymagają osobnych dedykowanych alokacji `vkAllocateMemory` w każdej klatce — są umieszczane (Placed Resources) na współdzielonych stertach [[rhi/02_Pamiec_i_MemoryHeap|MemoryHeap]] (`VmaVirtualBlock`) z zachłannym ponownym użyciem pamięci między zasobami o rozłącznych czasach życia.
* **Globalny stos `VulkanBindless`:** Bufory [[api/renderer/MegaBuffer|MegaBuffer]], bufory cullingu i wyjścia GI są rejestrowane w puli [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]] (`UPDATE_AFTER_BIND`) z zarządzaniem slotami O(1) (`SlotPool`), co eliminuje potrzebę częstego przełączania descriptor setów w docelowym modelu bindless.

---

## ⚡ 4. Asynchroniczna Kompilacja Potoków i Cache

Tworzenie potoków Vulkan potrafi powodować wielomilisekundowe zacięcia (stutter) przy starcie aplikacji. [[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]] rozwiązuje ten problem:

* Wszystkie potoki graficzne (`shader`, `sky`, `postprocess`) oraz obliczeniowy (`culling.comp`) są zlecane asynchronicznie do dedykowanej puli wątków `std::jthread`.
* Każdy wątek roboczy posiada własny `VkPipelineCache`, a przy zamykaniu silnika bufory cache są scalane (`vkMergePipelineCaches`) i zapisywane do pliku **`pipeline_cache.bin`**, znacząco przyspieszając kolejne uruchomienia.

---

## ☀️ 5. Optymalizacje Sprzętowego Ray Tracingu ([[api/renderer/passes/VoxelGIPass|VoxelGIPass]])

Aby sprzętowy Ray Tracing (cienie + 1-odbiciowe GI) działał w czasie rzeczywistym na ogromnych światach wokseli bez spadków płynności:

* **Zero-Copy Triangle BLAS na `MegaBuffer`:** Struktury BLAS nie duplikują geometrii — wskazują bezpośrednio adresy GPU (`VkDeviceAddress`) wewnątrz `m_megaVertexBuffer` i `m_megaIndexBuffer` dla zmeshowanych trójkątów chunka.
* **Budżet przebudowy (`MAX_BLAS_BUILDS_PER_FRAME = 32`):** W jednej klatce budowanych jest maksymalnie 32 per-chunk BLAS-y, z priorytetem dla chunków zmodyfikowanych przez gracza przed nowo załadowanymi. Limit instancji TLAS wynosi `MAX_RT_INSTANCES = 32 768`.
* **Leniwa przebudowa TLAS:** Struktura TLAS (`PREFER_FAST_BUILD`) i tabela offsetów `RTGeometryOffsetBuffer` są odbudowywane **wyłącznie** wtedy, gdy zbudowano nowy BLAS lub usunięto chunk z cache (`needsTLASRebuild`). W statycznej scenie koszt aktualizacji AS wynosi 0.
* **Deterministyczny 2-promieniowy GI bez szumu:** Zamiast losowego Monte Carlo wymagającego ciężkiego denoiser'a, [voxel_gi.rgen](../../shaders/voxel_gi.rgen) strzela 1 promień pierwotny, 1 szybki promień cienia (`gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT`) i 2 deterministyczne promienie półsferyczne (maks. zasięg `4.0 m`).

---

## 🧵 6. Wielowątkowy Streaming, Early-Z i Bezpieczny GC

Wszelkie operacje I/O, generowanie szumu terenu (`FastNoiseLite`) oraz [[algorithms/Greedy_Meshing|Greedy Meshing]] są zarządzane przez [[api/world/ChunkManager|ChunkManager]] i priorytetową pulę wątków [[api/utils/ThreadPool|ThreadPool]]:

* **Ograniczenie liczby wątków (`Thread Bounding`):** `ChunkManager::initializeThreadPool()` tworzy `max(2, hardware_concurrency - 2)` wątków roboczych, zostawiając rdzenie dla wątku głównego i sterownika GPU.
* **Priorytetyzacja zadań (`ThreadPool::enqueueWithPriority`):**
  * Priorytet **`0`** — natychmiastowy remeshing chunków edytowanych przez gracza (LPM/PPM).
  * Priorytet **`50`** — standardowe budowanie siatek nowo załadowanych chunków po podpięciu sąsiadów (`linkNeighbors()`).
  * Priorytet **`100`** — ładowanie z dysku lub proceduralne generowanie terenu (`MAX_IN_FLIGHT_CHUNKS = 1024`).
* **Podwójne buforowanie siatki (`buildMesh()` → `applyNewMesh()`):** Nowe wierzchołki i indeksy są wgrywane do [[api/renderer/MegaBuffer|MegaBuffer]] w tle bez dotykania aktywnej alokacji renderowanej przez GPU; podmiana następuje atomowo na głównym wątku.
* **Opóźniony Garbage Collection GPU (`GARBAGE_COLLECTION_DELAY_FRAMES = 3`):** Usuwane chunki trafiają do kolejki `ChunkManager::m_chunksToDelete` na **3 klatki**, zanim ich destruktory zwolnią pamięć w [[api/renderer/MegaBuffer|MegaBuffer]]. Równolegle zasoby Vulkan w [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanDevice]] i stare struktury AS w [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] korzystają z 2-slotowego `DeletionQueue`.
* **Limit RAM (`m_memoryLimitGB = 8.0f`) i Early-Z Sorting:** [[api/world/ChunkManager|ChunkManager]] kontroluje szacowane zużycie pamięci RAM i sortuje aktywne chunki od najbliższego do najdalszego (`rebuildActiveChunks()`), maksymalizując skuteczność sprzętowego testu **Early-Z** (`VK_COMPARE_OP_LESS`) i ograniczając overdraw.

---

## 📊 7. Narzędzia Diagnostyczne i Profilowanie w GUI

Silnik udostępnia cztery wbudowane panele **Dear ImGui** (tworzone w [VoxelEngine.cpp](../../src/core/VoxelEngine.cpp) i renderowane przez [[api/renderer/ImGuiLayer|ImGuiLayer]]):

| Panel ImGui | Prezentowane metryki i kontrolki |
| :--- | :--- |
| **`Debug Info`** | Nazwa i rozmiar świata (skanowany asynchronicznie co 1 s przez `std::async`), pozycja kamery, FPS, suwaki `Render Distance` (`2–64`) i `RAM Limit (GB)` (`1–64`), bieżące zużycie RAM, liczba aktywnych, narysowanych (`Drawn Chunks`), kolejkowanych i usuwanych chunków, całkowita liczba quadów, wierzchołków i indeksów. |
| **`World Selection`** | Lista istniejących katalogów w `saves/` z przełączaniem w locie oraz tworzeniem nowych światów (z ekranem `Loading World...`). |
| **`Performance Profiler`** | Średni czas klatki CPU i GPU (z 300-próbkowego bufora pierścieniowego aktualizowanego z częstotliwością 60 Hz) oraz dwa wykresy `PlotLines` w skali `0–30 ms`. Czas GPU pochodzi ze sprzętowych znaczników `VkQueryPool` (`TOP_OF_PIPE` → `BOTTOM_OF_PIPE`) przeliczonych przez `timestampPeriod`. |
| **`Lighting & Atmosphere`** | Czas doby z presetami (`Dawn`, `Noon`, `Sunset`, `Night`), parametry cyklu dnia/nocy, azymutu i intensywności słońca, mgły atmosferycznej, potoku HDR/ACES (ekspozycja, bloom, nasycenie, kontrast, winieta), przełącznik i waga **RT Voxel Shadows & GI** oraz kontrolki **GPU Distance Culling** (`enableDistanceCulling`, `maxDrawDistance`). |

> [!TIP]
> Porównywanie wykresów `CPU Frame Time` i `GPU Frame Time` w panelu **Performance Profiler** pozwala natychmiast rozróżnić ograniczenie po stronie procesora (np. masowy streaming chunków) od ograniczenia po stronie GPU (np. wysoki koszt RT GI przy wysokiej rozdzielczości).
