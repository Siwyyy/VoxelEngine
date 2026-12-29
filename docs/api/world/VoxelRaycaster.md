# Klasa VoxelRaycaster

Klasa **`VoxelRaycaster`** to bezstanowe narzędzie realizujące trójwymiarowy raycasting wokselowy metodą [[algorithms/Raycasting_DDA|DDA (Digital Differential Analysis)]] przeciwko załadowanym chunkom w [[api/world/ChunkManager|ChunkManager]]. Wykorzystywana jest przez [[api/world/World|World]]::processPlayerInteraction() do wykrywania trafionego bloku oraz sąsiedniej pozycji stawiania nowego bloku.

Definicja klasy i struktury `RaycastHit` znajduje się w pliku [VoxelRaycaster.h](../../../src/world/VoxelRaycaster.h), a implementacja w [VoxelRaycaster.cpp](../../../src/world/VoxelRaycaster.cpp).

---

## 🏗️ Definicja (`VoxelRaycaster.h`)

```cpp
namespace voxl
{
    class ChunkManager;

    struct RaycastHit
    {
        glm::ivec3 hitPos{};
        glm::ivec3 placePos{};
        Block block{};
    };

    class VoxelRaycaster
    {
    public:
        [[nodiscard]] static std::optional<RaycastHit> castRay(
            const ChunkManager& chunkManager,
            const glm::vec3& cameraPos,
            const glm::vec3& cameraFront,
            float maxDistanceVoxels = MAX_INTERACTION_DISTANCE_VOXELS);
    };
}
```

---

## 📋 Struktura `RaycastHit`

| Pole | Typ | Opis |
| :--- | :--- | :--- |
| `hitPos` | `glm::ivec3` | Globalne współrzędne całkowite trafionego, niepustego woksela. |
| `placePos` | `glm::ivec3` | Współrzędne sąsiedniego woksela po stronie ściany wejścia (`hitPos - lastStepNormal`), przeznaczone do postawienia nowego bloku. |
| `block` | `Block` | Kopia trafionej struktury `Block` (typ bloku różny od `BlockType::Air`). |

---

## 🔑 Metoda `castRay(...)`

* **Walidacja wejścia**: Jeśli długość wektora `cameraFront` jest zerowa (`glm::dot(cameraFront, cameraFront) <= 0.0f`), natychmiast zwraca `std::nullopt`.
* **Konwersja przestrzeni**: Punkt startowy `cameraPos` (w metrach) jest przeliczany na ciągłe współrzędne wokselowe przez `worldToVoxel(cameraPos)`, a kierunek `cameraFront` jest normalizowany.
* **Inicjalizacja osi (`initAxisState`)**: Dla każdej z osi $X, Y, Z$ obliczane są `step` (`+1`/`-1`/`0`), `tDelta = |1 / dir|` oraz `tMax` do granicy `voxelCoord + (step > 0 ? 1.0f : 0.0f)`.
* **Pętla DDA**: Wykonuje maksymalnie `MAX_RAYCAST_STEPS` (`200`) iteracji. Przerywa pętlę i zwraca `std::nullopt`, gdy `std::min({tMaxX, tMaxY, tMaxZ}) > maxDistanceVoxels` (domyślnie `MAX_INTERACTION_DISTANCE_VOXELS = 60.0f`, czyli `3.0 m`).
* **Trafienie**: Pierwszy blok z `chunkManager.getBlockAt(voxel.x, voxel.y, voxel.z)` o typie różnym od `BlockType::Air` kończy przeszukiwanie i zwraca wypełnione `RaycastHit`.

---

## 🔗 Relacje z Innymi Klasami Skarbca

* **[[algorithms/Raycasting_DDA|Raycasting DDA]]** — szczegółowy opis matematyczny i diagram przepływu algorytmu.
* **[[api/world/World|World]]** — jedyny wywołujący `VoxelRaycaster::castRay()` w `processPlayerInteraction()`.
* **[[api/world/ChunkManager|ChunkManager]]** — źródło danych blokowych (`getBlockAt`).
* **[[api/world/WorldTypes|WorldTypes]]** — stałe `VOXEL_SIZE`, `MAX_INTERACTION_DISTANCE_VOXELS`, `MAX_RAYCAST_STEPS` i funkcja `worldToVoxel()`.
