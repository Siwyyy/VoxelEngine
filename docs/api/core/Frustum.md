# Klasa Frustum

Klasa **`voxl::Frustum`** reprezentuje bryłę ostrosłupa ściętego widoku kamery (6 znormalizowanych płaszczyzn). Służy jako źródło płaszczyzn widoczności przekazywanych do GPU Compute Cullingu w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]], a także udostępnia test kolizji AABB po stronie CPU (używany jako fallback).

Definicja klasy znajduje się w pliku [Frustum.h](../../../src/core/Frustum.h), a jej implementacja w [Frustum.cpp](../../../src/core/Frustum.cpp).

---

## 🏗️ Definicja Klasy (`Frustum.h`)

```cpp
namespace voxl
{
    struct Plane
    {
        glm::vec3 normal = {0.0f, 1.0f, 0.0f};
        float distance   = 0.0f;

        Plane() = default;

        explicit Plane(const glm::vec4& p)
        {
            normal        = glm::vec3(p);
            const float l = glm::length(normal);
            normal /= l;
            distance = p.w / l;
        }
    };

    class Frustum
    {
    public:
        Frustum() = default;
        explicit Frustum(const glm::mat4& vpMatrix);

        void extractPlanes(const glm::mat4& vpMatrix);
        [[nodiscard]] bool intersectsAABB(const glm::vec3& minAABB, const glm::vec3& maxAABB) const;
        [[nodiscard]] const std::array<Plane, 6>& getPlanes() const { return m_planes; }

    private:
        std::array<Plane, 6> m_planes;
    };
}
```

---

## 🔑 Kluczowe Metody i Ich Rola

### 1. `explicit Plane(const glm::vec4& p)`
Konstruktor jawny struktury płaszczyzny. Przyjmuje współczynniki równania płaszczyzny $(A, B, C, D)$, oblicza długość wektora normalnego $l = \sqrt{A^2 + B^2 + C^2}$, a następnie normalizuje `normal` oraz `distance = p.w / l`. Normalizacja gwarantuje, że iloczyn skalarny `dot(normal, point) + distance` odpowiada bezpośrednio podpisanej odległości punktu od płaszczyzny.

### 2. `void extractPlanes(const glm::mat4& vpMatrix)`
Wyodrębnia 6 płaszczyzn bryły widoku (**Left, Right, Bottom, Top, Near, Far**) z macierzy widoku-projekcji metodą **Gribba-Hartmanna** na transponowanej macierzy `M = glm::transpose(vpMatrix)`:
- `m_planes[0] = Plane(M[3] + M[0])` — Left
- `m_planes[1] = Plane(M[3] - M[0])` — Right
- `m_planes[2] = Plane(M[3] + M[1])` — Bottom
- `m_planes[3] = Plane(M[3] - M[1])` — Top
- `m_planes[4] = Plane(M[3] + M[2])` — Near
- `m_planes[5] = Plane(M[3] - M[2])` — Far

### 3. `const std::array<Plane, 6>& getPlanes() const`
Udostępnia wyodrębnione płaszczyzny w trybie tylko do odczytu. Jest używana w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] do spakowania 6 wektorów `glm::vec4(plane.normal, plane.distance)` do push constants shadera obliczeniowego `culling.comp`.

### 4. `bool intersectsAABB(const glm::vec3& minAABB, const glm::vec3& maxAABB) const`
Wykonuje test kolizji bryły widoku z prostopadłościanem AABB przy użyciu `std::ranges::all_of` i wyznaczania wierzchołka pozytywnego (*p-vertex*) dla każdej z 6 płaszczyzn. Jeśli dla którejkolwiek płaszczyzny `dot(plane.normal, pVertex) + plane.distance < 0.0f`, zwraca `false`. Wykorzystywane w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] w ścieżce CPU fallback.

---

## 🔗 Relacje z innymi klasami skarbca

- **[[api/renderer/Renderer|Renderer]]** — tworzy obiekt `const Frustum frustum(vpOriginal)` w każdej klatce (przed odwróceniem osi Y dla macierzy projekcji Vulkana) i przekazuje go do [[api/renderer/passes/GpuCullingPass|GpuCullingPass]].
- **[[api/renderer/passes/GpuCullingPass|GpuCullingPass]]** — pobiera płaszczyzny przez `getPlanes()` dla compute shadera `culling.comp` oraz używa `intersectsAABB()` jako CPU fallback.
- **[[api/core/Camera|Camera]]** — dostarcza macierz widoku wchodzącą w skład macierzy `VP`.
- **[[algorithms/Frustum_Culling|Frustum Culling]]** — pełny opis matematyczny metody Gribba-Hartmanna i przepływu GPU/CPU cullingu.
