# Klasa Window

Klasa **`voxl::Window`** to lekkie opakowanie RAII wokół biblioteki GLFW. Odpowiada za inicjalizację GLFW, utworzenie okna bez kontekstu OpenGL (pod API Vulkan), przetwarzanie zdarzeń systemowych, przełączanie trybu kursora oraz poprawne zwolnienie zasobów w destruktorze.

Definicja klasy znajduje się w pliku [Window.h](../../../src/core/Window.h), a jej implementacja w [Window.cpp](../../../src/core/Window.cpp).

---

## 🏗️ Definicja Klasy (`Window.h`)

```cpp
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

namespace voxl
{
    class Window
    {
    public:
        Window(uint32_t width, uint32_t height, std::string title);
        ~Window();

        Window(const Window&)            = delete;
        Window& operator=(const Window&) = delete;

        [[nodiscard]] bool shouldClose() const;
        static void pollEvents() { glfwPollEvents(); }

        [[nodiscard]] GLFWwindow* getGLFWwindow() const { return m_window; }

        void enableCursor(bool enable) const;

    private:
        void initWindow();

        uint32_t m_width;
        uint32_t m_height;
        std::string m_title;
        GLFWwindow* m_window{nullptr};
    };
}
```

---

## 🔑 Kluczowe Metody i Ich Rola

### 1. `Window(uint32_t width, uint32_t height, std::string title)`
Konstruktor przyjmuje wymiary okna oraz tytuł przez wartość (`std::move(title)`), a następnie wywołuje `initWindow()`. Kopiowanie klasy jest jawnie usunięte (`= delete`), ponieważ klasa zarządza unikalnym uchwytem `GLFWwindow*`.

### 2. `void initWindow()`
Inicjalizuje GLFW i tworzy okno skonfigurowane pod Vulkan:
```cpp
if (!glfwInit())
{
    throw std::runtime_error("Failed to initialize GLFW!");
}

glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);

m_window = glfwCreateWindow(static_cast<int>(m_width), static_cast<int>(m_height), m_title.c_str(), nullptr, nullptr);
```
> [!NOTE]
> Obecnie ustawiona jest wskazówka `GLFW_RESIZABLE = GLFW_FALSE`, więc użytkownik nie może ręcznie rozciągać okna, mimo że warstwa [[api/renderer/Renderer|Renderer]] oraz [[rhi/vulkan/02_Swapchain_i_WSI|VulkanSwapchain]] obsługują już `onResize()` (np. przy minimalizacji/przywracaniu okna). Włączenie interaktywnego resize jest ujęte w [[planning/Roadmap|Roadmapie]].

### 3. `~Window()`
Niszczy okno (`glfwDestroyWindow(m_window)` jeśli uchwyt nie jest `nullptr`) i wywołuje `glfwTerminate()`.

### 4. `bool shouldClose() const`
Zwraca wynik `glfwWindowShouldClose(m_window)`, informujący o żądaniu zamknięcia aplikacji.

### 5. `static void pollEvents()`
Statyczna metoda inline wywołująca `glfwPollEvents()`, przetwarzająca bieżącą kolejkę zdarzeń okna, klawiatury i myszy.

### 6. `void enableCursor(bool enable) const`
Przełącza tryb kursora myszy dla okna GLFW:
- `enable == true` → `GLFW_CURSOR_NORMAL` (widoczny kursor do obsługi interfejsu ImGui),
- `enable == false` → `GLFW_CURSOR_DISABLED` (ukryty i przechwycony kursor do rozglądania się kamerą).

---

## 🔗 Relacje z innymi klasami skarbca

- **[[api/core/VoxelEngine|VoxelEngine]]** — tworzy instancję `Window` (`1600×900`), wywołuje `Window::pollEvents()` w pętli głównej i przełącza kursor metodą `enableCursor()`.
- **[[api/input/Input|Input]]** — klasa `GLFWInput` przechowuje uchwyt `GLFWwindow*` do odpytywania stanu klawiatury i myszy.
- **[[api/renderer/Renderer|Renderer]]** — pobiera `GLFWwindow*` przy inicjalizacji powierzchni WSI ([[rhi/vulkan/02_Swapchain_i_WSI|VulkanSwapchain]]) oraz [[api/renderer/ImGuiLayer|ImGuiLayer]].
