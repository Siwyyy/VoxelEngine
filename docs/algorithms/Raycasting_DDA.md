# Raycasting DDA (Digital Differential Analysis)

W silnikach wokselowych testowanie przecięcia promienia wzroku gracza z trójkątami siatki byłoby zbędnym narzutem. Zamiast tego [[api/core/VoxelEngine|VoxelEngine]] wykorzystuje szybki algorytm **DDA (Digital Differential Analysis)** w 3D, który iteruje dokładnie po kolejnych komórkach regularnej siatki wokseli wzdłuż promienia, bez ryzyka pominięcia żadnego bloku.

Implementacja znajduje się w wydzielonej klasie [[api/world/VoxelRaycaster|VoxelRaycaster]] ([VoxelRaycaster.h](../../src/world/VoxelRaycaster.h), [VoxelRaycaster.cpp](../../src/world/VoxelRaycaster.cpp)) w metodzie `VoxelRaycaster::castRay()`, a jej wynik konsumuje [[api/world/World|World]]::processPlayerInteraction().

---

## 📐 Matematyka i Parametry Algorytmu

Promień opisuje punkt startowy (pozycja [[api/core/Camera|kamery]]) $\vec{o}$ oraz znormalizowany wektor kierunku patrzenia $\vec{d}$. Ponieważ fizyczny rozmiar pojedynczego woksela to `VOXEL_SIZE = 0.05f` metra, punkt startowy jest najpierw przeliczany na współrzędne siatki przez `worldToVoxel(cameraPos)` (z [[api/world/WorldTypes|WorldTypes]]):
$$\vec{o}_{\text{voxel}} = \frac{\vec{o}}{0.05}$$

### Stan poszczególnych osi (`RayAxisState`):
Dla każdej z trzech osi ($0 = X$, $1 = Y$, $2 = Z$) funkcja pomocnicza `initAxisState()` wylicza:

1. **`voxel`**: Całkowite współrzędne startowego woksela (`std::floor(rayStart)`).
2. **`step`**: Kierunek marszu wzdłuż osi (`+1` gdy `dirComponent > 0`, `-1` gdy `dirComponent < 0`, lub `0` dla składowej zerowej).
3. **`tDelta`**: Odległość wzdłuż promienia potrzebna na pokonanie dokładnie 1 woksela w danej osi:
   $$t\Delta = \left|\frac{1}{d_i}\right|$$
4. **`tMax`**: Odległość wzdłuż promienia od punktu startowego do najbliższej granicy komórki siatki:
   ```cpp
   const int32_t step       = (dirComponent > 0.0f) ? 1 : -1;
   const float nextBoundary = static_cast<float>(voxelCoord) + (step > 0 ? 1.0f : 0.0f);
   return {
       .step   = step,
       .tDelta = std::abs(1.0f / dirComponent),
       .tMax   = (nextBoundary - startCoord) / dirComponent,
   };
   ```

Dla składowej równej `0.0f` pola `tDelta` i `tMax` otrzymują wartość `std::numeric_limits<float>::max()`, dzięki czemu oś ta nigdy nie zostanie wybrana jako najbliższa.

---

## 🔄 Pętla Główna Algorytmu

Domyślny zasięg interakcji wynosi **`MAX_INTERACTION_DISTANCE_VOXELS = 60.0f`** (czyli $60 \times 0.05\text{ m} = 3{,}0\text{ m}$), a pętla ograniczona jest twardym limitem **`MAX_RAYCAST_STEPS = 200`** iteracji (obie stałe z [[api/world/WorldTypes|WorldTypes]]). Funkcja zwraca `std::optional<RaycastHit>`.

```mermaid
flowchart TD
    Start["Początek iteracji (i < MAX_RAYCAST_STEPS)"] --> DistCheck{"min(tMaxX, tMaxY, tMaxZ) > maxDistanceVoxels?"}
    DistCheck -- "Tak" --> Miss["Zwróć std::nullopt"]
    DistCheck -- "Nie" --> CheckAir{"Czy blok to Air?"}
    CheckAir -- "Nie (Trafienie!)" --> Hit["Zwróć RaycastHit (hitPos, placePos, block)"]
    CheckAir -- "Tak" --> Compare{"selectNextAxis: najmniejsze tMax"}

    Compare -- "Oś X" --> StepX["voxel.x += stepX; tMaxX += tDeltaX; normalna = X"]
    Compare -- "Oś Y" --> StepY["voxel.y += stepY; tMaxY += tDeltaY; normalna = Y"]
    Compare -- "Oś Z" --> StepZ["voxel.z += stepZ; tMaxZ += tDeltaZ; normalna = Z"]

    StepX --> Next["Kolejna iteracja"]
    StepY --> Next
    StepZ --> Next
    Next --> DistCheck
```

W każdej iteracji funkcja `selectNextAxis()` wybiera oś o najmniejszym `tMax`, przesuwa `voxel` o `step`, zwiększa `tMax` o `tDelta` i zapamiętuje wektor `lastStepNormal` wskazujący ścianę, przez którą promień wszedł do nowego woksela.

---

## ⛏️ Realizacja Interakcji z Wokselami

Gdy `VoxelRaycaster::castRay()` zwróci `std::optional<RaycastHit>` z wartością (`hit.has_value()`), [[api/world/World|World]]::processPlayerInteraction() wykonuje odpowiednią akcję na [[api/world/ChunkManager|ChunkManager]]:

### 1. Niszczenie bloków (Lewy Przycisk Myszy)
Blok na pozycji `hit->hitPos` zostaje zastąpiony przez `BlockType::Air`.

### 2. Budowanie bloków (Prawy Przycisk Myszy)
Struktura `RaycastHit` zawiera gotową pozycję sąsiednią `placePos = voxel - lastStepNormal`. Przed postawieniem bloku `BlockType::Stone` sprawdzane jest zabezpieczenie przed zamurowaniem kamery gracza:

```cpp
const glm::ivec3 cameraVoxel = worldToVoxelCoord(cameraPos);
if (hit->placePos != cameraVoxel)
{
    m_chunkManager.setBlockAt(hit->placePos.x, hit->placePos.y, hit->placePos.z, Block(BlockType::Stone));
}
```

---

## 🔗 Powiązane Dokumenty

* [[api/world/VoxelRaycaster|VoxelRaycaster]] — pełna karta API klasy i struktury `RaycastHit`.
* [[api/world/World|World]] — obsługa interakcji gracza w `processPlayerInteraction()`.
* [[api/world/WorldTypes|WorldTypes]] — stałe `VOXEL_SIZE`, `MAX_INTERACTION_DISTANCE_VOXELS`, `MAX_RAYCAST_STEPS`.
* [[architecture/System_Wejscia|System Wejścia]] — mapowanie przycisków myszy i cooldown kliknięć (`0.05f` s).
