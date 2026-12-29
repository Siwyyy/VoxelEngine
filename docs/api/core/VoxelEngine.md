# Klasa VoxelEngine

Klasa **`voxl::VoxelEngine`** jest głównym koordynatorem cyklu życia aplikacji. Odpowiada za utworzenie i konfigurację [[api/core/Window|okna]], [[api/input/Input|systemu wejścia]] (`GLFWInput` + `ActionManager`), [[api/core/Camera|kamery]], [[api/renderer/Renderer|renderera]] i [[api/world/World|świata]], prowadzenie pętli głównej z zegarem [[api/core/Time|Time]], obsługę 4 paneli diagnostycznych Dear ImGui oraz serializację pozycji gracza.

Definicja klasy znajduje się w pliku [VoxelEngine.h](../../../src/core/VoxelEngine.h), a jej implementacja w [VoxelEngine.cpp](../../../src/core/VoxelEngine.cpp).

---

## 🏗️ Definicja Klasy (`VoxelEngine.h`)

```cpp
namespace voxl
{
    class VoxelEngine
    {
    public:
        VoxelEngine();
        ~VoxelEngine();

        void run();

    private:
        void switchWorld(const std::string& worldName) const;
        void savePlayerState() const;
        void loadPlayerState(const std::string& worldName) const;

        std::unique_ptr<Window> m_window;
        std::unique_ptr<class Input> m_input;
        ActionManager m_actionManager;
        std::unique_ptr<Camera> m_camera;
        std::unique_ptr<World> m_world;
        Renderer m_renderer;

        float m_clickCooldown      = 0.0f;
        bool m_cursorEnabled       = false;
        bool m_tabPressedLastFrame = false;
        std::string m_pendingWorldLoad;

        float m_worldSizeUpdateTimer = 1.0f;
        uintmax_t m_currentWorldSize = 0u;
        std::future<uintmax_t> m_worldSizeFuture;
        std::future<void> m_backgroundTask;

        std::vector<float> m_frameTimes;
        std::vector<float> m_gpuFrameTimes;
        size_t m_frameTimeIndex  = 0u;
        float m_graphUpdateTimer = 0.0f;

        const uint32_t m_width  = 1600u;
        const uint32_t m_height = 900u;

        void initVulkan();
        void mainLoop();
        void cleanup();
    };
}
```

---

## 🔑 Kluczowe Metody i Ich Rola

### 1. `VoxelEngine()`
Konstruktor tworzy okno (`1600×900`, `"Voxel Engine"`), inicjalizuje `GLFWInput`, tworzy [[api/core/Camera|Camera]] (`(1.6, 1.5, 5.0)`, `yaw = -90°`, `pitch = -15°`) i blokuje kursor (`enableCursor(false)`). Następnie rejestruje domyślne powiązania w `m_actionManager`:
- `MoveForward/Backward/Left/Right` → `W / S / A / D`
- `MoveUp / MoveDown` → `Space / LeftShift`
- `Exit / ToggleCursor` → `Escape / Tab`
- `Interact / SecondaryInteract` → `MouseCode::Left / MouseCode::Right`

Alokuje także wektory historii czasów klatek (`300` próbek dla CPU i GPU) i wczytuje zapisany stan gracza dla domyślnego świata `"world1"`.

### 2. `void run()`
Główny punkt uruchomienia silnika wywoływany w `main()` ([main.cpp](../../../src/main.cpp)). Wywołuje kolejno:
1. `initVulkan()` — inicjalizuje `m_renderer.init(m_window->getGLFWwindow())` oraz tworzy `m_world = std::make_unique<World>(&m_renderer)`.
2. `mainLoop()` — uruchamia pętlę główną gry.
3. `cleanup()` — zapisuje stan gracza, czeka na GPU (`m_renderer.deviceWaitIdle()`), niszczy świat (`m_world.reset()`) i sprząta zasoby renderera (`m_renderer.cleanup()`).

### 3. `void mainLoop()`
Wywołuje `Time::init()` przed wejściem w pętlę `while (true)` i w każdej iteracji realizuje:
- **Obsługę zamykania**: po sygnale `glfwWindowShouldClose` wyświetla pełnoekranowy komunikat `"Saving World, please wait..."` (o ile okno nie jest zminimalizowane ani zasłonięte) i wychodzi z pętli do `cleanup()`.
- **Obsługę minimalizacji i okluzji**: gdy `fbWidth == 0 || fbHeight == 0 || m_renderer.isOccluded()`, wstrzymuje renderowanie (`glfwWaitEvents()`), wywołuje `m_renderer.onResize(...)` po przywróceniu rozmiaru i resetuje zegar przez `Time::init()`.
- **Czas i profilowanie**: wywołuje `Time::tick()`, co `1/60 s` zapisuje bieżący czas CPU (`deltaTime * 1000.0f`) oraz czas GPU (`m_renderer.getGpuFrameTime()`) do bufora pierścieniowego.
- **Zdarzenia i przełączanie świata**: wywołuje `Window::pollEvents()`; jeśli `m_pendingWorldLoad` jest niepuste, renderuje ekran `"Loading World..."`, wywołuje `switchWorld(...)` i resetuje `Time::init()`.
- **Sterowanie trybem kursora i UI**: obsługuje akcje `Exit` (`Escape`) oraz `ToggleCursor` (`Tab` z detekcją zbocza), ustawia `ImGuiConfigFlags_NoMouse` przy zablokowanym kursorze i buduje 4 okna ImGui (**Debug Info**, **World Selection**, **Performance Profiler**, **Lighting & Atmosphere**) oraz celownik, kończąc `ImGui::Render()`.
- **Kamera i interakcja**: gdy `!m_cursorEnabled`, aktualizuje `m_camera->update(deltaTime)` i obsługuje kliknięcia myszy (`Interact` / `SecondaryInteract`) z cooldownem **`m_clickCooldown = 0.05f`** (50 ms).
- **Bezwarunkowa aktualizacja świata i renderowanie**: w każdej klatce (również w trybie menu) wywołuje `m_world->update(m_camera->getPosition(), m_camera->getFront(), deltaTime)` oraz `m_renderer.drawFrame(m_camera->getViewMatrix(), m_world->getActiveChunks())`.

### 4. `void switchWorld(const std::string& worldName) const`
1. Zapisuje stan gracza dla bieżącego świata (`savePlayerState()`).
2. Wywołuje `m_world->changeWorld("saves/" + worldName + "/")`.
3. Wczytuje pozycję i obrót gracza dla nowego świata (`loadPlayerState(worldName)`).

### 5. `void savePlayerState() const` / `void loadPlayerState(const std::string& worldName) const`
Zapisuje i odczytuje binarnie (`player.dat`) pozycję `glm::vec3`, `yaw` (`float`) oraz `pitch` (`float`). Brak pliku przy wczytywaniu przywraca domyślny spawn `(1.6f, 1.5f, 5.0f)`, `yaw = -90.0f`, `pitch = -15.0f`.

---

## 🔗 Relacje z innymi klasami skarbca

- **[[api/core/Window|Window]]** — tworzenie okna GLFW, odpytywanie zdarzeń i przełączanie trybu kursora.
- **[[api/input/Input|Input]] / [[api/input/Input|ActionManager]]** — inicjalizacja `GLFWInput` i rejestracja domyślnych powiązań akcji.
- **[[api/core/Camera|Camera]]** — pozycja i orientacja gracza w świecie oraz źródło macierzy widoku.
- **[[api/world/World|World]]** — aktualizacja streamowania chunków, edycja wokseli i zmiana aktywnego świata.
- **[[api/renderer/Renderer|Renderer]]** — inicjalizacja stosu Vulkan 1.3 / RHI, renderowanie klatek, obsługa okluzji/resize oraz edycja [[api/renderer/RenderSettings|RenderSettings]].
- **[[api/core/Time|Time]]** — pomiar `deltaTime` i reset zegara po pauzach (minimalizacja, ładowanie świata).
