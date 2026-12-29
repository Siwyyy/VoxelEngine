# Frustum Culling (Odrzucanie Bryły Widoku)

**Frustum Culling** jest kluczową optymalizacją w potoku renderowania 3D silnika [[api/core/VoxelEngine|VoxelEngine]]. Zapobiega rasteryzacji [[api/world/Chunk|chunków]] znajdujących się poza polem widzenia kamery oraz (opcjonalnie) poza zadanym maksymalnym dystansem rysowania.

Ekstrakcja płaszczyzn i test CPU znajdują się w [Frustum.h](../../src/core/Frustum.h) / [Frustum.cpp](../../src/core/Frustum.cpp) (klasa [[api/core/Frustum|Frustum]]), natomiast główny potok GPU-Driven Culling realizują [GpuCullingPass.h](../../src/renderer/passes/GpuCullingPass.h), [GpuCullingPass.cpp](../../src/renderer/passes/GpuCullingPass.cpp) oraz compute shader [culling.comp](../../shaders/culling.comp).

---

## 📐 1. Matematyka Ekstrakcji Płaszczyzn (Metoda Gribba-Hartmanna)

Bryła widoku kamery ([[api/core/Frustum|Frustum]]) definiowana jest przez 6 płaszczyzn: lewą, prawą, dolną, górną, bliską (Near) oraz daleką (Far). Każda płaszczyzna jest opisana równaniem:
$$A \cdot x + B \cdot y + C \cdot z + D = 0$$
gdzie $\vec{n} = (A, B, C)$ jest znormalizowanym wektorem normalnym skierowanym do wnętrza bryły, a $D$ odległością od początku układu współrzędnych.

W metodzie `Frustum::extractPlanes(const glm::mat4& vpMatrix)` płaszczyzny są wyliczane z macierzy widoku-projekcji `vpOriginal` (przed odwróceniem osi Y dla Vulkana) przez transpozycję i kombinację jej wierszy:

```cpp
glm::mat4 M = glm::transpose(vpMatrix);
m_planes[0] = Plane(M[3] + M[0]); // Left
m_planes[1] = Plane(M[3] - M[0]); // Right
m_planes[2] = Plane(M[3] + M[1]); // Bottom
m_planes[3] = Plane(M[3] - M[1]); // Top
m_planes[4] = Plane(M[3] + M[2]); // Near
m_planes[5] = Plane(M[3] - M[2]); // Far
```

Konstruktor `explicit Plane(const glm::vec4& p)` automatycznie normalizuje wektor $\vec{n}$ (dzieląc zarówno normalną, jak i składową `w` przez długość `glm::length(normal)`), dzięki czemu dystans punktu od płaszczyzny to prosty iloczyn skalarny $d = \vec{n} \cdot \vec{p} + D$.

---

## 📦 2. Test Przecięcia Bryły z AABB (P-Vertex)

Dla każdego [[api/world/Chunk|chunku]] wyznaczany jest prostopadłościan otaczający AABB w przestrzeni świata (metry, skala `VOXEL_SIZE = 0.05f`):

```cpp
const glm::vec3 minAABB = (chunk->getPosition() - glm::vec3(0.5f)) * 0.05f;
const glm::vec3 maxAABB = (chunk->getPosition() + glm::vec3(Chunk::CHUNK_SIZE - 0.5f)) * 0.05f;
```

Zamiast testować wszystkie 8 narożników AABB, algorytm dla każdej z 6 płaszczyzn wyznacza wyłącznie **wierzchołek pozytywny (p-vertex)** — narożnik wysunięty najdalej w kierunku wektora normalnego $\vec{n}$:

* Jeśli nawet ten najbardziej wysunięty do wnętrza narożnik leży po ujemnej stronie płaszczyzny ($\vec{n} \cdot \vec{p} + D < 0$), cały AABB znajduje się poza bryłą widoku i jest odrzucany.
* Jeśli dla wszystkich 6 płaszczyzn zachodzi $\vec{n} \cdot \vec{p} + D \ge 0$, chunk przechodzi test frustum.

Dodatkowo opcjonalny **Distance Culling** sprawdza odległość kamery od najbliższego punktu na AABB (`clamp(cameraPos, aabbMin, aabbMax)`) względem `maxDrawDistance`.

---

## ⚡ 3. Potok GPU-Driven Culling (`culling.comp` + `RenderGraph`)

Domyślną ścieżką w [[api/renderer/Renderer|Renderer]] (gdy urządzenie wspiera `drawIndirectCount` i compute pipeline jest skompilowany) jest **GPU Frustum Culling** wykonywany w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]]:

```mermaid
flowchart LR
    Rend["Renderer::drawFrame"] --> Frust["Frustum(vpOriginal)"]
    Frust --> Prep["GpuCullingPass::prepareAndAddPasses"]
    Prep --> Clear["Pass: ClearDrawCount (fillBuffer = 0)"]
    Clear --> Comp["Pass: GPUFrustumCulling (culling.comp, 64 watki/grupe)"]
    Comp --> Draw["SceneHDRPass: drawIndexedIndirectCount"]
    Comp --> Readback["Readback licznika DrawCount na CPU"]
```

### Przebieg w compute shaderze [culling.comp](../../shaders/culling.comp):
1. **Dane wejściowe (128 B push constants + 4 SSBO)**:
   * `CullingPushConstants` (128 B): 6 płaszczyzn `frustumPlanes[6]`, `cameraPosAndMaxDist`, `objectCount` oraz `flags` (`CULL_FLAG_DISABLE_FRUSTUM`, `CULL_FLAG_ENABLE_DISTANCE`).
   * `binding 0`: `ChunkCullData[]` (AABB wszystkich aktywnych chunków, maks. `65 536`).
   * `binding 1`: `IndirectDrawsIn` — wejściowe komendy `VkDrawIndexedIndirectCommand`.
   * `binding 2`: `IndirectDrawsOut` — skompresowana lista widocznych komend w `DeviceLocal` VRAM.
   * `binding 3`: `DrawCountBuffer` — atomowy licznik widocznych chunków (zerowany wcześniej w passie `ClearDrawCount`).
2. **Wykonanie równoległe (`local_size_x = 64`)**: Każdy wątek `gID` pobiera AABB chunku i wykonuje bezgałęziowy test p-vertex (`mix(aabbMin, aabbMax, greaterThanEqual(plane.xyz, vec3(0.0)))`) oraz opcjonalny test dystansu:
   ```glsl
   if (visible) {
       uint drawIndex = atomicAdd(drawCount, 1u);
       outgoingDraws[drawIndex] = cmd;
   }
   ```
3. **Rysowanie jednym poleceniem**: W `SceneHDRPass` [[api/renderer/passes/GpuCullingPass|GpuCullingPass]]::recordDraw() wywołuje `vkCmdDrawIndexedIndirectCount`, przekazując bezpośrednio `IndirectDrawsOut` i `DrawCountBuffer`.

> [!TIP]
> **Ścieżka awaryjna CPU (Fallback):** Jeśli GPU nie wspiera `drawIndirectCount` lub compute pipeline jest w trakcie asynchronicznej kompilacji w [[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]], [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] automatycznie wykonuje test po stronie CPU z użyciem `frustum.intersectsAABB(minAABB, maxAABB)` (`std::ranges::all_of`) oraz `isWithinMaxDistanceAABB()`, a następnie rysuje widoczne chunki przez `drawIndexedIndirect`.

---

## 🔗 Powiązane Dokumenty

* [[api/core/Frustum|Frustum]] — karta API klasy płaszczyzn i testu AABB.
* [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] — karta API passa GPU Culling i buforów indirect.
* [[api/renderer/Shaders|Shadery]] — zestawienie wszystkich shaderów, w tym `culling.comp`.
* [[rhi/03_RenderGraph_i_Aliasing|RenderGraph i Aliasing]] — harmonogramowanie passów `ClearDrawCount` i `GPUFrustumCulling`.
* [[architecture/Optymalizacje_i_Wydajnosc|Optymalizacje i Wydajność]] — szerszy kontekst wydajnościowy.
