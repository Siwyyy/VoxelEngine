# System Obsługi Wejścia (`voxl::Input`, `voxl::ActionManager`)

System obsługi wejścia odpowiada za niskopoziomowe odpytywanie stanu klawiatury i myszy (`Input` / `GLFWInput`), definiowanie silnie typowanych kodów sprzętowych (`KeyCode`, `MouseCode`) oraz mapowanie ich na logiczne akcje gry (`InputAction`, `ActionManager`).

Pliki źródłowe w katalogu `src/input/`:
- [InputCodes.h](../../../src/input/InputCodes.h) — silnie typowane kody klawiszy i przycisków myszy.
- [InputAction.h](../../../src/input/InputAction.h) — wyliczenie logicznych akcji gry.
- [Input.h](../../../src/input/Input.h) — abstrakcyjny interfejs statyczny.
- [GLFWInput.h](../../../src/input/GLFWInput.h) / [GLFWInput.cpp](../../../src/input/GLFWInput.cpp) — konkretna implementacja `final` oparta na GLFW.
- [ActionManager.h](../../../src/input/ActionManager.h) / [ActionManager.cpp](../../../src/input/ActionManager.cpp) — mapowanie `InputAction` na `std::variant<KeyCode, MouseCode>`.

---

## ⌨️ Kody Wejścia (`InputCodes.h`)

Wszystkie kody wejścia są zdefiniowane jako silnie typowane `enum class` o jawnie dobranym typie bazowym:

```cpp
namespace voxl
{
    enum class MouseCode : uint8_t
    {
        Button1 = 0u,
        Button2 = 1u,
        Button3 = 2u,
        Button4 = 3u,
        Button5 = 4u,
        Button6 = 5u,
        Button7 = 6u,
        Button8 = 7u,
        Last    = Button8,
        Left    = Button1, // 0
        Right   = Button2, // 1
        Middle  = Button3  // 2
    };

    enum class KeyCode : uint16_t
    {
        Space        = 32u,
        A            = 65u,
        // ... (pełny zestaw klawiszy zgodny z glfw3.h: D0..D9, A..Z, F1..F25, KP_0..KP_Equal)
        Escape       = 256u,
        Enter        = 257u,
        Tab          = 258u,
        LeftShift    = 340u,
        LeftControl  = 341u,
        LeftAlt      = 342u,
        Menu         = 348u
    };
}
```

---

## 🏗️ Abstrakcja Sprzętowa (`Input`, `GLFWInput`)

### Klasa bazowa `Input` (`Input.h`)
Klasa `Input` nie pozwala na kopiowanie ani przenoszenie i udostępnia statyczny interfejs delegujący wywołania do globalnej instancji `s_instance`:

```cpp
namespace voxl
{
    class Input
    {
    public:
        Input()                        = default;
        Input(const Input&)            = delete;
        Input& operator=(const Input&) = delete;
        Input(Input&&)                 = delete;
        Input& operator=(Input&&)      = delete;
        virtual ~Input()               = default;

        static bool isKeyPressed(KeyCode keyCode) { return s_instance->isKeyPressedImpl(keyCode); }
        static bool isMouseButtonPressed(MouseCode mouseCode) { return s_instance->isMouseButtonPressedImpl(mouseCode); }
        static glm::vec2 getMousePosition() { return s_instance->getMousePositionImpl(); }

    protected:
        [[nodiscard]] virtual bool isKeyPressedImpl(KeyCode keycode) const          = 0;
        [[nodiscard]] virtual bool isMouseButtonPressedImpl(MouseCode button) const = 0;
        [[nodiscard]] virtual glm::vec2 getMousePositionImpl() const                = 0;

    public:
        static Input* s_instance;
    };
}
```

### Implementacja `GLFWInput final` (`GLFWInput.h` / `GLFWInput.cpp`)
Konstruktor `explicit GLFWInput(GLFWwindow* window)` przypisuje `s_instance = this`. Konwersja `enum class` na `int` wymagany przez API GLFW korzysta z funkcji C++23 **`std::to_underlying`**:

```cpp
bool GLFWInput::isKeyPressedImpl(KeyCode keyCode) const
{
    const auto state = glfwGetKey(m_window, std::to_underlying(keyCode));
    return state == GLFW_PRESS || state == GLFW_REPEAT;
}

bool GLFWInput::isMouseButtonPressedImpl(MouseCode mouseCode) const
{
    const auto state = glfwGetMouseButton(m_window, std::to_underlying(mouseCode));
    return state == GLFW_PRESS;
}

glm::vec2 GLFWInput::getMousePositionImpl() const
{
    double x_pos, y_pos;
    glfwGetCursorPos(m_window, &x_pos, &y_pos);
    return {static_cast<float>(x_pos), static_cast<float>(y_pos)};
}
```

---

## 🎯 System Akcji (`InputAction`, `ActionManager`)

### Wyliczenie akcji (`InputAction.h`)
```cpp
namespace voxl
{
    enum class InputAction : uint8_t
    {
        MoveForward,
        MoveBackward,
        MoveLeft,
        MoveRight,
        MoveUp,
        MoveDown,
        Interact,
        SecondaryInteract,
        ToggleCursor,
        Exit
    };
}
```

### Menedżer Akcji (`ActionManager.h` / `ActionManager.cpp`)
Każda akcja może mieć przypisaną dowolną liczbę powiązań `InputBinding = std::variant<KeyCode, MouseCode>`. Klasa nie pozwala na kopiowanie, ale wspiera przenoszenie (`= default`):

```cpp
namespace voxl
{
    using InputBinding = std::variant<KeyCode, MouseCode>;

    class ActionManager
    {
    public:
        ActionManager()  = default;
        ~ActionManager() = default;

        ActionManager(const ActionManager&)                = delete;
        ActionManager& operator=(const ActionManager&)     = delete;
        ActionManager(ActionManager&&) noexcept            = default;
        ActionManager& operator=(ActionManager&&) noexcept = default;

        void bindAction(InputAction action, InputBinding binding);
        void clearAction(InputAction action);

        [[nodiscard]] bool isActionPressed(InputAction action) const;

    private:
        std::unordered_map<InputAction, std::vector<InputBinding>> m_actionMap;
    };
}
```

- `bindAction(action, binding)` — dopisuje nowe powiązanie do wektora `m_actionMap[action]`.
- `clearAction(action)` — usuwa wszystkie powiązania przypisane do danej akcji.
- `isActionPressed(action)` — używa `std::ranges::any_of`, sprawdzając wariant za pomocą `std::holds_alternative` i `std::get` oraz delegując do `Input::isKeyPressed()` lub `Input::isMouseButtonPressed()`.

---

## 🔗 Relacje z innymi klasami skarbca

- **[[architecture/System_Wejscia|System Wejścia i Interakcja]]** — opis architektury, tabeli sterowania i obsługi cooldownu interakcji.
- **[[api/core/VoxelEngine|VoxelEngine]]** — tworzy `GLFWInput`, rejestruje domyślne powiązania w `ActionManager` i obsługuje akcje `Exit`, `ToggleCursor`, `Interact` oraz `SecondaryInteract`.
- **[[api/core/Camera|Camera]]** — odpytuje `ActionManager` o akcje ruchowe oraz `Input::getMousePosition()` do obrotu myszą.
- **[[api/core/Window|Window]]** — dostarcza uchwyt `GLFWwindow*` wymagany przez `GLFWInput`.
