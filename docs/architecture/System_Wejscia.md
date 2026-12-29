# ⌨️ System Wejścia i Interakcja

System wejścia w [[api/core/VoxelEngine|VoxelEngine]] odpowiada za odpytywanie stanu klawiatury i myszy, mapowanie fizycznych przycisków na logiczne akcje gry oraz przekładanie ich na ruch [[api/core/Camera|kamery]] i interakcję z wokselami w [[api/world/World|świecie gry]].

Pełna referencja API i sygnatury wszystkich klas znajdują się w karcie **[[api/input/Input|System Obsługi Wejścia (API)]]**.

---

## 🏛️ 1. Architektura Systemu Wejścia

System wejścia jest podzielony na trzy wyraźne warstwy (wszystkie w katalogu `src/input/`):

1. **Silnie typowane kody i akcje**:
   - [InputCodes.h](../../src/input/InputCodes.h) — typy wyliczeniowe `KeyCode : uint16_t` (kody klawiszy zgodne z GLFW) oraz `MouseCode : uint8_t` (`Button1..Button8`, aliasy `Left = 0`, `Right = 1`, `Middle = 2`).
   - [InputAction.h](../../src/input/InputAction.h) — typ wyliczeniowy `InputAction : uint8_t` definiujący logiczne akcje gry niezależne od sprzętu.
2. **Niskopoziomowa abstrakcja sprzętowa ([[api/input/Input|Input]] / [[api/input/Input|GLFWInput]])**:
   - Klasa bazowa `Input` ([Input.h](../../src/input/Input.h)) udostępnia statyczne metody `isKeyPressed(KeyCode)`, `isMouseButtonPressed(MouseCode)` oraz `getMousePosition()` delegujące do wskaźnika `s_instance`.
   - Klasa `GLFWInput final` ([GLFWInput.h](../../src/input/GLFWInput.h), [GLFWInput.cpp](../../src/input/GLFWInput.cpp)) implementuje interfejs z użyciem C++23 `std::to_underlying(...)` i funkcji `glfwGetKey`, `glfwGetMouseButton` oraz `glfwGetCursorPos`.
3. **Wysokopoziomowy menedżer akcji ([[api/input/Input|ActionManager]])**:
   - Klasa `ActionManager` ([ActionManager.h](../../src/input/ActionManager.h), [ActionManager.cpp](../../src/input/ActionManager.cpp)) mapuje każdą wartość `InputAction` na listę powiązań `InputBinding = std::variant<KeyCode, MouseCode>`.
   - Pozwala przypisać wiele klawiszy lub przycisków myszy do tej samej akcji bez modyfikowania kodu kamery czy pętli głównej.

```mermaid
flowchart LR
    GLFW["GLFW (glfwGetKey / glfwGetMouseButton / glfwGetCursorPos)"] --> GLFWIn["GLFWInput (final)"]
    GLFWIn --> InputBase["Input (interfejs statyczny)"]
    InputBase --> AM["ActionManager (InputAction -> variant KeyCode/MouseCode)"]
    InputBase --> CamMouse["Camera (getMousePosition)"]
    AM --> CamMove["Camera (ruch WSAD / Space / Shift)"]
    AM --> EngineLoop["VoxelEngine (Exit / ToggleCursor / Interact)"]
```

---

## 🎮 2. Klawiszologia i Domyślne Powiązania Akcji

Domyślne mapowanie akcji jest rejestrowane w konstruktorze [[api/core/VoxelEngine|VoxelEngine]] ([VoxelEngine.cpp](../../src/core/VoxelEngine.cpp)) za pomocą `m_actionManager.bindAction(...)`:

| Klawisz / Przycisk | Kod (`InputCodes.h`) | Akcja (`InputAction`) | Opis działania |
| :--- | :--- | :--- | :--- |
| **W / S** | `KeyCode::W` / `KeyCode::S` | `MoveForward` / `MoveBackward` | Przesuwa kamerę w przód / w tył po poziomej płaszczyźnie XZ (`flatFront`). |
| **A / D** | `KeyCode::A` / `KeyCode::D` | `MoveLeft` / `MoveRight` | Przesuwa kamerę na boki wzdłuż lokalnego wektora `m_right` (strafe). |
| **Space** | `KeyCode::Space` | `MoveUp` | Podnosi kamerę pionowo wzdłuż `m_worldUp`. |
| **Left Shift** | `KeyCode::LeftShift` | `MoveDown` | Obniża kamerę pionowo wzdłuż `m_worldUp`. |
| **LPM (Lewe)** | `MouseCode::Left` (`0`) | `Interact` | Niszczy trafiony woksel (`BlockType::Air`) przy zablokowanym kursorze. |
| **PPM (Prawe)** | `MouseCode::Right` (`1`) | `SecondaryInteract` | Stawia nowy woksel (`BlockType::Stone`) na sąsiedniej ściance trafionego bloku. |
| **TAB** | `KeyCode::Tab` | `ToggleCursor` | Przełącza tryb kursora (detekcja zbocza `tabPressed && !m_tabPressedLastFrame`): uwalnia kursor pod GUI ImGui lub blokuje go w trybie gry. |
| **ESC** | `KeyCode::Escape` | `Exit` | Ustawia flagę zamknięcia okna (`glfwSetWindowShouldClose`), uruchamiając ekran zapisu i czyszczenie zasobów. |

> [!TIP]
> Podczas gdy kursor jest zablokowany (`!m_cursorEnabled`), pętla główna ustawia flagę `ImGuiConfigFlags_NoMouse` w `ImGui::GetIO()`, dzięki czemu ruchy myszą i kliknięcia w trakcie gry nie aktywują przypadkowo kontrolek ImGui. Po naciśnięciu **TAB** flaga jest zdejmowana, a `Camera::resetMouse()` zapobiega skokowi obrotu kamery po powrocie do trybu gry.

---

## 👁️ 3. Obsługa Myszy i Ruch Kamery (Look-Around)

Gdy kursor jest przechwycony przez okno (`GLFW_CURSOR_DISABLED` ustawiane przez `Window::enableCursor(false)`), ruch myszy steruje orientacją [[api/core/Camera|kamery]]:

1. **Pobieranie pozycji**: `Camera::update(float deltaTime)` odczytuje bieżące współrzędne kursora poprzez `Input::getMousePosition()`.
2. **Ochrona przed skokiem (`m_firstMouse`)**: Pierwsza klatka po starcie lub po wywołaniu `Camera::resetMouse()` inicjalizuje `m_lastX` i `m_lastY` bez generowania skoku obrotu.
3. **Obliczanie przesunięcia i kątów**:
   - `xOffset = (xPos - m_lastX) * m_mouseSensitivity` (domyślnie `m_mouseSensitivity = 0.1f`).
   - `yOffset = (m_lastY - yPos) * m_mouseSensitivity` (odwrócona oś Y okna).
   - Kąt `m_pitch` jest ograniczany funkcją `std::clamp(m_pitch, -89.0f, 89.0f)`, co eliminuje ryzyko obrotu przez zenit/nadir (gimbal lock).
4. **Aktualizacja bazy wektorów**: Metoda `updateCameraVectors()` przelicza znormalizowane wektory `m_front`, `m_right` i `m_up`:
   $$\text{Front.x} = \cos(\text{Yaw}) \cdot \cos(\text{Pitch})$$
   $$\text{Front.y} = \sin(\text{Pitch})$$
   $$\text{Front.z} = \sin(\text{Yaw}) \cdot \cos(\text{Pitch})$$

---

## ⛏️ 4. Interakcja z Wokselami (Budowanie i Niszczenie)

Obsługa kliknięć myszy odbywa się w `VoxelEngine::mainLoop()` ([VoxelEngine.cpp](../../src/core/VoxelEngine.cpp)) wyłącznie wtedy, gdy kursor jest zablokowany (`!m_cursorEnabled`):

```cpp
if (m_clickCooldown > 0.0f)
{
    m_clickCooldown -= deltaTime;
}
else
{
    const bool leftClick  = m_actionManager.isActionPressed(InputAction::Interact);
    const bool rightClick = m_actionManager.isActionPressed(InputAction::SecondaryInteract);

    if (leftClick || rightClick)
    {
        m_world->processPlayerInteraction(m_camera->getPosition(), m_camera->getFront(), leftClick, rightClick);
        m_clickCooldown = 0.05f;
    }
}
```

- **Cooldown (`0.05f` = 50 ms)**: Ogranicza częstotliwość edycji do maksymalnie 20 operacji na sekundę przy przytrzymanym przycisku myszy, dając responsywne rzeźbienie w skali mikrowokseli (`0.05 m`) bez niekontrolowanego usuwania całych ścian w jednej klatce.
- **LPM (`InputAction::Interact`)**: [[api/world/VoxelRaycaster|VoxelRaycaster]] (algorytm [[algorithms/Raycasting_DDA|Raycasting DDA]]) wyznacza trafiony woksel w zasięgu do `60` wokseli (`3.0 m`), a [[api/world/World|World]] ustawia go na `BlockType::Air`.
- **PPM (`InputAction::SecondaryInteract`)**: Na podstawie sąsiedniej pozycji `placePos` zwróconej przez `VoxelRaycaster::castRay()` stawiany jest blok `BlockType::Stone`.

Więcej szczegółów o samym algorytmie śledzenia promienia oraz odświeżaniu siatki z priorytetem `0` znajdziesz w artykułach **[[algorithms/Raycasting_DDA|Raycasting DDA]]** oraz **[[architecture/System_Swiata_i_Chunki|System Świata i Chunki]]**.
