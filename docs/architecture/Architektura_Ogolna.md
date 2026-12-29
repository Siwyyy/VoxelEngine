# 🎮 Architektura Ogólna Silnika

Wszystkie komponenty silnika są zdefiniowane i zaimplementowane w przestrzeni nazw **`voxl`** (warstwa RHI dodatkowo w `voxl::rhi`). Ten dokument opisuje ogólną architekturę silnika **[[api/core/VoxelEngine|VoxelEngine]]**, cykl życia aplikacji, przebieg pętli głównej (Game Loop), dwuetapowe streamowanie świata, serializację stanu gracza oraz klasy pomocnicze (w tym `Log`, [[api/core/Time|Time]], [[api/utils/ThreadPool|ThreadPool]] i [[api/utils/FileSystem|FileSystem]]).

---

## 🏗️ Diagram Architektury (Kluczowe Komponenty)

Silnik jest zaprojektowany z wyraźnym podziałem odpowiedzialności. Główną klasą koordynującą jest [[api/core/VoxelEngine|VoxelEngine]], która łączy warstwę okien i wejścia, kamerę gracza, fasadę świata [[api/world/World|World]] (delegującą streamowanie do [[api/world/ChunkManager|ChunkManager]]) oraz renderer [[api/renderer/Renderer|Renderer]] oparty o Vulkan 1.3 i [[rhi/01_Architektura_RHI_i_Typy_Bazowe|voxl::rhi]].

```mermaid
classDiagram
    class VoxelEngine {
        -unique_ptr~Window~ m_window
        -unique_ptr~Input~ m_input
        -ActionManager m_actionManager
        -unique_ptr~Camera~ m_camera
        -unique_ptr~World~ m_world
        -Renderer m_renderer
        +run()
        -initVulkan()
        -mainLoop()
        -cleanup()
    }
    class Log {
        +init() void
    }
    class Window {
        -uint32_t m_width
        -uint32_t m_height
        -string m_title
        -GLFWwindow* m_window
        +shouldClose() bool
        +pollEvents() void
        +enableCursor(bool) void
        +getGLFWwindow() GLFWwindow*
    }
    class Input {
        +isKeyPressed(KeyCode) bool
        +isMouseButtonPressed(MouseCode) bool
        +getMousePosition() vec2
    }
    class GLFWInput {
        -GLFWwindow* m_window
    }
    class ActionManager {
        -unordered_map m_actionMap
        +bindAction(action, binding) void
        +clearAction(action) void
        +isActionPressed(action) bool
    }
    class Camera {
        -const ActionManager& m_actionManager
        -vec3 m_position
        -vec3 m_front
        -float m_yaw
        -float m_pitch
        +update(deltaTime) void
        +getViewMatrix() mat4
        +resetMouse() void
    }
    class World {
        -string m_worldPath
        -int32_t m_renderDistance
        -float m_memoryLimitGB
        -ChunkManager m_chunkManager
        +update(cameraPos, cameraFront, deltaTime) void
        +processPlayerInteraction(cameraPos, cameraFront, leftClick, rightClick) void
    }
    class ChunkManager {
        -Renderer* m_renderer
        -unordered_map m_chunkMap
        -unique_ptr~ThreadPool~ m_threadPool
        +update(cameraPos, cameraFront, worldPath, renderDistance, memoryLimitGB, shouldStreamChunks) void
        +getActiveChunks() vector~Chunk*~
    }
    class VoxelRaycaster {
        +castRay(chunkManager, cameraPos, cameraFront, maxDistanceVoxels) optional~RaycastHit~
    }
    class Renderer {
        -unique_ptr~VulkanRHI~ m_rhi
        -unique_ptr~RenderGraph~ m_renderGraph
        -unique_ptr~MegaBuffer~ m_megaVertexBuffer
        -unique_ptr~MegaBuffer~ m_megaIndexBuffer
        -GpuCullingPass m_gpuCullingPass
        -VoxelGIPass m_voxelGIPass
        -PostProcessPass m_postProcessPass
        -ImGuiLayer m_imguiLayer
        +init(GLFWwindow*) void
        +drawFrame(viewMatrix, chunks) void
        +onResize(width, height) void
        +cleanup() void
    }
    class Time {
        +init() void
        +tick() void
        +getDeltaTime() float
        +getTime() float
    }
    class ThreadPool {
        -vector~thread~ m_threads
        -priority_queue~TaskWrapper~ m_tasks
        +enqueueWithPriority(priority, f, args) future
        +enqueue(f, args) future
        +clearTasks() void
    }
    class FileSystem {
        +getExecutableDir() path
        +readFile(relativePath) expected
    }

    VoxelEngine --> Window : Zarządza oknem GLFW
    VoxelEngine --> Input : Posiada instancję wejścia
    VoxelEngine --> ActionManager : Konfiguruje mapowanie akcji
    VoxelEngine --> Camera : Posiada pozycję obserwatora
    VoxelEngine --> World : Zarządza stanem świata
    VoxelEngine --> Renderer : Posiada silnik renderujący
    VoxelEngine ..> Time : Steruje zegarem klatek
    GLFWInput ..|> Input : Implementuje
    Camera --> ActionManager : Odpytuje akcje ruchowe
    Camera ..> Input : Odczytuje pozycję myszy
    World *-- ChunkManager : Deleguje streamowanie chunków
    World ..> VoxelRaycaster : Wywołuje raycasting DDA
    ChunkManager --> Renderer : Korzysta z MegaBuffer
    ChunkManager --> ThreadPool : Zleca zadania priorytetowe
    Renderer ..> FileSystem : Wczytuje pliki SPIR-V
```

---

## 🔄 Cykl Życia Silnika i Pętla Główna (Game Loop)

Punkt wejścia znajduje się w [main.cpp](../../src/main.cpp): najpierw wywoływane jest `voxl::Log::init()` (konfiguracja konsoli UTF-8), a następnie tworzona jest instancja [[api/core/VoxelEngine|VoxelEngine]] i uruchamiana metoda `run()`:

1. **Konstrukcja (`VoxelEngine::VoxelEngine()`)**:
   - Tworzy obiekty [[api/core/Window|Window]] (`1600×900`, tytuł `"Voxel Engine"`), [[api/input/Input|GLFWInput]] oraz [[api/core/Camera|Camera]] (pozycja startowa `(1.6, 1.5, 5.0)`, `yaw = -90°`, `pitch = -15°`).
   - Ukrywa i przechwytuje kursor myszy (`enableCursor(false)`), rejestruje domyślne powiązania klawiszy i myszy w `ActionManager`.
   - Alokuje bufory pierścieniowe profilera (`m_frameTimes` i `m_gpuFrameTimes` po `300` próbek) i wczytuje zapisany stan gracza z `saves/world1/player.dat` (`loadPlayerState("world1")`).
2. **Inicjalizacja Renderera i Świata (`initVulkan()`)**:
   - Wywołuje `m_renderer.init(m_window->getGLFWwindow())` (inicjalizacja [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanRHI / VulkanDevice]], [[rhi/vulkan/02_Swapchain_i_WSI|Swapchain]], [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]], [[api/renderer/MegaBuffer|MegaBuffer]] i passów renderujących).
   - Tworzy obiekt [[api/world/World|World]] z referencją do `&m_renderer`.
3. **Pętla Główna (`mainLoop()`)**:
   - Wywołuje `Time::init()` na starcie pętli (a także ponownie po powrocie z minimalizacji/okluzji oraz po zmianie świata, aby uniknąć skoku `deltaTime`).
   - Obsługuje bezpieczne zamykanie z ekranem `"Saving World, please wait..."`, pauzowanie podczas minimalizacji lub okluzji swapchaina (`m_renderer.isOccluded()`), ekran `"Loading World..."` przy zmianie świata, budowanie 4 okien ImGui oraz celownika, a następnie logikę kamery/interakcji, aktualizację świata i renderowanie klatki.
4. **Zamykanie (`cleanup()`)**:
   - Zapisuje stan gracza (`savePlayerState()`), czeka na zakończenie pracy GPU (`m_renderer.deviceWaitIdle()`), niszczy [[api/world/World|World]] (`m_world.reset()`, co zapisuje zmienione chunki i zatrzymuje [[api/utils/ThreadPool|ThreadPool]]) oraz zwalnia zasoby [[api/renderer/Renderer|Renderer]] (`m_renderer.cleanup()`).

### Przebieg Klatki (Frame Loop)

Warto zwrócić uwagę na dokładną kolejność w `VoxelEngine::mainLoop()`: przygotowanie i finalizacja klatki ImGui (`ImGui::Render()`) odbywa się **przed** aktualizacją kamery, interakcją gracza i `World::update()`, a na samym końcu wywoływane jest `m_renderer.drawFrame(...)`.

```mermaid
flowchart TD
    Start(["Początek Klatki"]) --> CloseCheck{"glfwWindowShouldClose?"}
    CloseCheck -- Tak --> SaveScreen["Narysuj ekran Saving World i przerwij pętlę"]
    CloseCheck -- Nie --> OccludedCheck{"fbWidth == 0 lub fbHeight == 0 lub isOccluded?"}

    OccludedCheck -- Tak --> WaitResize["glfwWaitEvents, onResize i Time::init"]
    WaitResize --> Start

    OccludedCheck -- Nie --> Tick["Time::tick i aktualizacja bufora profilera (60 Hz)"]
    Tick --> Poll["Window::pollEvents"]
    Poll --> WorldLoad{"m_pendingWorldLoad niepuste?"}

    WorldLoad -- Tak --> LoadScreen["Ekran Loading World, switchWorld i Time::init"]
    LoadScreen --> Start

    WorldLoad -- Nie --> ExitTab["Obsługa akcji Exit (ESC) i ToggleCursor (TAB)"]
    ExitTab --> ImGuiBuild["ImGui NewFrame: 4 okna UI + celownik + ImGui::Render"]
    ImGuiBuild --> CursorCheck{"Kursor zablokowany (!m_cursorEnabled)?"}

    CursorCheck -- Tak --> CamInteract["Camera::update i World::processPlayerInteraction (cooldown 0.05 s)"]
    CamInteract --> WorldUpd["World::update (zawsze w każdej klatce)"]
    CursorCheck -- Nie --> WorldUpd

    WorldUpd --> Draw["Renderer::drawFrame (RenderGraph + GPU Culling + RT GI + ACES + ImGui)"]
    Draw --> Start
```

W każdej aktywnej klatce budowane są **4 okna diagnostyczne Dear ImGui** oraz celownik (crosshair) rysowany na `ImGui::GetBackgroundDrawList()`:
1. **Debug Info** — nazwa i asynchronicznie liczony rozmiar świata na dysku (`m_worldSizeFuture`), współrzędne kamery, FPS, suwaki `Render Distance` (`2–64`) i `RAM Limit (GB)` (`1–64 GB`), zużycie RAM oraz statystyki chunków i geometrii.
2. **World Selection** — lista folderów z `saves/` oraz pole tekstowe do tworzenia/wczytywania nowego świata.
3. **Performance Profiler** — średnie czasy i wykresy liniowe CPU Frame Time oraz GPU Frame Time (`300` próbek).
4. **Lighting & Atmosphere** — kontrola [[api/renderer/RenderSettings|RenderSettings]]: cykl dnia/nocy (presety *Dawn / Noon / Sunset / Night*), mgła atmosferyczna, HDR/ACES/Bloom, przełącznik sprzętowego RT Voxel GI oraz GPU Distance Culling.

---

### 🔄 Przepływ Asynchroniczny (Dwuetapowe Streamowanie Chunków)

Współczesny potok streamowania w [[api/world/ChunkManager|ChunkManager]] jest **dwuetapowy** i wykorzystuje priorytetową pulę wątków [[api/utils/ThreadPool|ThreadPool]]: najpierw ładowane/generowane są dane wokseli (priorytet `100`), a po podpięciu sąsiadów (`linkNeighbors()`) osobno budowana jest siatka Greedy Meshing (priorytet `50` lub `0` dla edycji gracza).

```mermaid
sequenceDiagram
    autonumber

    participant W as Wątek Główny (World / ChunkManager)
    participant TP as Wątki Robocze (ThreadPool)
    participant C as Chunk
    participant MB as Renderer / MegaBuffer
    participant GPU as Karta Graficzna (GPU)

    Note over W,GPU: ETAP 1: ŁADOWANIE LUB GENEROWANIE DANYCH WOKSELI (priorytet 100)
    W->>W: World::update -> ChunkManager::update
    W->>W: rebuildSpawnQueue + queueMissingChunks (limit MAX_IN_FLIGHT_CHUNKS = 1024)
    W->>TP: m_threadPool->enqueue(lambda) [priority = 100]
    TP->>C: chunk->load(filepath) lub chunk->generateTerrain()
    TP-->>W: future gotowe -> collectReadyFutures()
    W->>W: Zapis shared_ptr (Chunk) do m_chunkMap + linkNeighbors(coord)

    Note over W,GPU: ETAP 2: BUDOWANIE SIATKI I UPLOAD (priorytet 50 lub 0)
    W->>W: processMeshingAndReadyChunks()
    W->>TP: enqueueWithPriority(0 lub 50, chunk->buildMesh)
    TP->>C: Greedy Meshing z uwzględnieniem sąsiadów (m_neighbors)
    C->>MB: MegaBuffer::allocate + upload(std::span)
    Note right of GPU: Zapis do staging/zmapowanego MegaBuffer
    TP-->>W: Flaga m_meshReady ustawiona (isMeshReady)
    W->>C: chunk->applyNewMesh() (podwójne buforowanie)
    W->>W: rebuildActiveChunks() (sortowanie front-to-back)

    Note over W,GPU: ETAP 3: RENDEROWANIE GPU-DRIVEN
    W->>MB: Renderer::drawFrame(viewMatrix, activeChunks)
    MB->>GPU: GpuCullingPass (culling.comp + drawIndexedIndirectCount)
    MB->>GPU: SceneHDRPass + PostProcessPass + ImGuiLayer

    Note over W,GPU: ETAP 4: OPÓŹNIONE ZWALNIANIE (GC po 3 klatkach)
    W->>W: unloadOutOfRangeChunks() -> zapis zmienionych + m_chunksToDelete
    W->>W: collectGarbage() po 3 klatkach -> ~Chunk()
    C->>MB: MegaBuffer::free(vertexAlloc, indexAlloc)
```

---

## 💾 System Zapisywania Stanu Gracza (Serialization)

Gracz posiada swoją pozycję oraz kąty obrotu kamery (Yaw i Pitch). Stan ten jest utrwalany w pliku binarnym `player.dat` wewnątrz katalogu aktywnego świata (np. `saves/world1/player.dat`):

- `VoxelEngine::savePlayerState()` — zapisuje binarnie (`std::ofstream`) pozycję `glm::vec3`, `yaw` (`float`) i `pitch` (`float`). Wywoływane przy zmianie świata oraz w `cleanup()`.
- `VoxelEngine::loadPlayerState(worldName)` — odczytuje `saves/<worldName>/player.dat` i ustawia pozycję/rotację w [[api/core/Camera|Camera]]. Jeśli plik nie istnieje, przywraca domyślny punkt startowy: `glm::vec3(1.6f, 1.5f, 5.0f)`, `yaw = -90.0f`, `pitch = -15.0f`.

---

## 🛠️ Klasa `Log` i Konfiguracja Konsoli

Minimalna klasa **`voxl::Log`** ([Log.h](../../src/core/Log.h), [Log.cpp](../../src/core/Log.cpp)) odpowiada obecnie za przygotowanie standardowego wyjścia konsoli przed uruchomieniem silnika:

```cpp
namespace voxl
{
    class Log
    {
    public:
        static void init();
    };
}
```

- Wywoływana jako pierwsza instrukcja w `main()` ([main.cpp](../../src/main.cpp)).
- Na systemie Windows (`#ifdef _WIN32`) ustawia stronę kodową konsoli na UTF-8 poprzez `SetConsoleOutputCP(CP_UTF8)`, dzięki czemu komunikaty diagnostyczne wypisywane przez `std::println` wyświetlają poprawnie znaki Unicode.
- Na pozostałych platformach metoda jest bezpiecznym no-op.

---

## 📁 Zestawienie Klas Modułu Core i Utils

- **[[api/core/VoxelEngine|VoxelEngine]]** — główny koordynator cyklu życia aplikacji, pętli głównej, interfejsu ImGui i serializacji stanu gracza.
- **[[api/core/Window|Window]]** — opakowanie RAII wokół `GLFWwindow*` bez kontekstu OpenGL (`GLFW_NO_API`), ze statycznym `pollEvents()` i kontrolą kursora `enableCursor(bool)`.
- **[[api/core/Camera|Camera]]** — kamera pierwszoosobowa oparta na kątach Eulera (`Yaw`/`Pitch`), ruchem po poziomej płaszczyźnie XZ (`flatFront`) i integracją z `ActionManager`.
- **[[api/core/Frustum|Frustum]]** — ekstrakcja 6 płaszczyzn bryły widoku metodą Gribba-Hartmanna; dostarcza płaszczyzny do [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] oraz oferuje CPU fallback `intersectsAABB()`.
- **[[api/core/Time|Time]]** — w pełni statyczna, nagłówkowa klasa zegara wysokiej rozdzielczości (`deltaTime` i czas całkowity).
- **[[api/utils/ThreadPool|ThreadPool]]** — priorytetowa pula wątków (min-heap z kolejkowaniem FIFO w ramach priorytetu) oparta o `std::move_only_function<void()>`.
- **[[api/utils/FileSystem|FileSystem]]** — wieloplatformowy odczyt plików względem katalogu pliku wykonywalnego zwracający `std::expected<std::vector<char>, std::string>`.
- **`Log`** — konfiguracja kodowania UTF-8 konsoli Windows (`Log::init()`).

> [!NOTE]
> Wszystkie nieprzechwycone wyjątki `std::exception` w trakcie cyklu życia silnika są przechwytywane w funkcji `main()` ([main.cpp](../../src/main.cpp)), wypisywane na `stderr` za pomocą `std::println(stderr, "Fatal Error: {}", e.what())` i kończą proces kodem `EXIT_FAILURE`.
