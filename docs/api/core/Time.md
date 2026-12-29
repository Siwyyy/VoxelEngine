# Klasa Time

Klasa **`voxl::Time`** to w pełni statyczna, **nagłówkowa (header-only)** klasa użytkowa odpowiedzialna za precyzyjny pomiar czasu rzeczywistego w silniku. Wykorzystuje `std::chrono::high_resolution_clock` do obliczania czasu trwania ostatniej klatki (`deltaTime`) oraz czasu całkowitego działania od ostatniego wywołania `init()`.

Pełna definicja i implementacja inline klasy znajdują się w pliku [Time.h](../../../src/core/Time.h).

---

## 🏗️ Definicja Klasy (`Time.h`)

```cpp
namespace voxl
{
    class Time
    {
    public:
        static void init()
        {
            s_startTime = std::chrono::high_resolution_clock::now();
            s_lastTime  = s_startTime;
        }

        static void tick()
        {
            const auto currentTime = std::chrono::high_resolution_clock::now();

            s_deltaTime = std::chrono::duration<float>(currentTime - s_lastTime).count();
            s_lastTime  = currentTime;

            s_time = std::chrono::duration<float>(currentTime - s_startTime).count();
        }

        [[nodiscard]] static float getDeltaTime() { return s_deltaTime; }
        [[nodiscard]] static float getTime() { return s_time; }

    private:
        inline static std::chrono::time_point<std::chrono::high_resolution_clock> s_startTime;
        inline static std::chrono::time_point<std::chrono::high_resolution_clock> s_lastTime;
        inline static float s_deltaTime = 0.0f;
        inline static float s_time      = 0.0f;
    };
}
```

---

## 🔑 Kluczowe Metody i Ich Rola

### 1. `static void init()`
Ustawia oba znaczniki czasowe (`s_startTime` oraz `s_lastTime`) na bieżący moment z zegara wysokiej rozdzielczości. W [[api/core/VoxelEngine|VoxelEngine]]::mainLoop() jest wywoływana **w trzech sytuacjach**:
1. Na starcie pętli głównej `mainLoop()`.
2. Po powrocie z minimalizacji okna lub okluzji swapchaina (po `glfwWaitEvents()` i `onResize()`), aby uniknąć gigantycznego skoku `deltaTime` po wielosekundowej pauzie.
3. Bezpośrednio po zmianie świata (`switchWorld()`), aby czas ładowania zapisu nie zakłócił ruchu kamery i timerów w pierwszej klatce nowego świata.

### 2. `static void tick()`
Wywoływana na początku każdej aktywnej klatki w `VoxelEngine::mainLoop()`. Aktualizuje `s_deltaTime` (różnica od `s_lastTime` w sekundach) oraz `s_time` (czas od `s_startTime` w sekundach).

### 3. `static float getDeltaTime()`
Zwraca czas trwania poprzedniej klatki w sekundach (`float`). Napędza ruch [[api/core/Camera|kamery]], cykl dnia/nocy w [[api/renderer/RenderSettings|RenderSettings]], licznik `m_clickCooldown`, timer aktualizacji chunków w [[api/world/World|World]] oraz wykres CPU Frame Time.

### 4. `static float getTime()`
Zwraca całkowity czas w sekundach od ostatniego wywołania `Time::init()`.

---

## 🔗 Relacje z innymi klasami skarbca

- **[[api/core/VoxelEngine|VoxelEngine]]** — wywołuje `Time::init()` oraz `Time::tick()` i przekazuje `Time::getDeltaTime()` do pozostałych podsystemów.
- **[[api/core/Camera|Camera]]** — wykorzystuje `deltaTime` do niezależnego od FPS skalowania prędkości ruchu (`m_movementSpeed * deltaTime`).
- **[[api/world/World|World]]** — używa `deltaTime` do interwału streamowania chunków (`CHUNK_UPDATE_INTERVAL`).
