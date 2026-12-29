# Klasa Camera

Klasa **`voxl::Camera`** reprezentuje obserwatora pierwszoosobowego w trójwymiarowej przestrzeni świata gry. Zarządza ruchem na podstawie akcji z [[api/input/Input|ActionManager]], obrotem na podstawie pozycji myszy z [[api/input/Input|Input]] oraz generuje macierz widoku (`glm::mat4`) dla [[api/renderer/Renderer|Renderer]].

Definicja klasy znajduje się w pliku [Camera.h](../../../src/core/Camera.h), a jej implementacja w [Camera.cpp](../../../src/core/Camera.cpp).

---

## 🏗️ Definicja Klasy (`Camera.h`)

```cpp
namespace voxl
{
    class Camera
    {
    public:
        Camera(glm::vec3 startPosition, glm::vec3 startUp, float startYaw, float startPitch, const ActionManager& actionManager);

        void update(float deltaTime);

        [[nodiscard]] glm::mat4 getViewMatrix() const;
        [[nodiscard]] glm::vec3 getPosition() const { return m_position; }
        [[nodiscard]] glm::vec3 getFront() const { return m_front; }
        [[nodiscard]] float getYaw() const { return m_yaw; }
        [[nodiscard]] float getPitch() const { return m_pitch; }

        void setPosition(const glm::vec3& pos) { m_position = pos; }

        void setRotation(const float yaw, const float pitch)
        {
            m_yaw   = yaw;
            m_pitch = pitch;
            updateCameraVectors();
        }

        void resetMouse()
        {
            m_firstMouse = true;
        }

    private:
        void updateCameraVectors();

        const ActionManager& m_actionManager;

        glm::vec3 m_position;
        glm::vec3 m_front{};
        glm::vec3 m_up{};
        glm::vec3 m_right{};
        glm::vec3 m_worldUp;

        float m_yaw;
        float m_pitch;

        float m_movementSpeed    = 4.0f;
        float m_mouseSensitivity = 0.1f;

        bool m_firstMouse = true;
        float m_lastX     = 0.0f;
        float m_lastY     = 0.0f;
    };
}
```

---

## 🔑 Kluczowe Metody i Ich Rola

### 1. `void update(float deltaTime)`
Aktualizuje pozycję i orientację kamery w bieżącej klatce:
- **Ruch poziomy i pionowy** (`velocity = m_movementSpeed * deltaTime`, domyślnie `m_movementSpeed = 4.0f` m/s):
  - `MoveForward` / `MoveBackward` poruszają kamerę wyłącznie po **poziomej płaszczyźnie XZ** z użyciem płaskiego wektora `flatFront = glm::vec3(cos(yawRad), 0.0f, sin(yawRad))` — patrzenie w górę lub w dół nie zmienia wysokości lotu przy wciskaniu W/S.
  - `MoveLeft` / `MoveRight` przesuwają kamerę wzdłuż lokalnego wektora `m_right` (strafe).
  - `MoveUp` / `MoveDown` przesuwają kamerę pionowo wzdłuż wektora `m_worldUp`.
- **Obrót myszką**:
  - Odczytuje pozycję kursora z `Input::getMousePosition()`.
  - Przy `m_firstMouse == true` inicjalizuje `m_lastX` / `m_lastY` bez zmiany kątów.
  - Skaluje przesunięcie przez `m_mouseSensitivity = 0.1f` (z odwróconą osią Y okna), aktualizuje `m_yaw` i `m_pitch`, ogranicza `m_pitch` za pomocą `std::clamp(m_pitch, -89.0f, 89.0f)` i przelicza wektory w `updateCameraVectors()`.

### 2. `void updateCameraVectors()`
Przelicza znormalizowaną ortonormalną bazę kierunków kamery na podstawie `m_yaw` i `m_pitch`:
$$Front_x = \cos(\text{Yaw}) \cdot \cos(\text{Pitch}), \quad Front_y = \sin(\text{Pitch}), \quad Front_z = \sin(\text{Yaw}) \cdot \cos(\text{Pitch})$$
$$\vec{Right} = \text{normalize}(\vec{Front} \times \vec{WorldUp}), \quad \vec{Up} = \text{normalize}(\vec{Right} \times \vec{Front})$$

### 3. `glm::mat4 getViewMatrix() const`
Wylicza na bieżąco macierz widoku bez jej cache'owania w polu klasy:
```cpp
glm::mat4 Camera::getViewMatrix() const
{
    return glm::lookAt(m_position, m_position + m_front, m_up);
}
```

### 4. `void resetMouse()`
Ustawia `m_firstMouse = true`. Wywoływane przez [[api/core/VoxelEngine|VoxelEngine]] przy przełączaniu trybu kursora klawiszem `Tab`, aby powrót z menu ImGui do trybu gry nie powodował gwałtownego obrotu kamery.

---

## 🔗 Relacje z innymi klasami skarbca

- **[[api/input/Input|Input]] / [[api/input/Input|ActionManager]]** — kamera pobiera pozycję kursora z `Input::getMousePosition()` oraz stany akcji ruchowych z `ActionManager`.
- **[[api/core/VoxelEngine|VoxelEngine]]** — aktualizuje kamerę gdy kursor jest zablokowany, serializuje jej stan w `player.dat` i przekazuje `getViewMatrix()` do [[api/renderer/Renderer|Renderer]].
- **[[api/core/Frustum|Frustum]]** — macierz widoku kamery współtworzy macierz `VP`, z której wyodrębniane są płaszczyzny bryły widoku.
- **[[api/world/VoxelRaycaster|VoxelRaycaster]]** — `getPosition()` i `getFront()` definiują promień w algorytmie [[algorithms/Raycasting_DDA|Raycasting DDA]].
