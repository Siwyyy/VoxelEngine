# 🎨 Shadery i Układ Wierzchołka (`shaders/`)

Wszystkie shadery w **VoxelEngine** są napisane w języku **GLSL** (wersje `#version 450` dla potoków graficznych oraz `#version 460` dla compute i ray tracingu) i kompilowane automatycznie przez CMake do formatu binarnego **SPIR-V** za pomocą narzędzia `glslc` z pakietu Vulkan SDK.

---

## 🛠️ 1. Kompilacja w CMake (`CMakeLists.txt`)

Plik [CMakeLists.txt](../../../CMakeLists.txt) wyszukuje `glslc` w `$ENV{VULKAN_SDK}/Bin` i zbiera wszystkie pliki shaderów o rozszerzeniach `.vert`, `.frag`, `.comp`, `.rgen`, `.rmiss`, `.rint` oraz `.rchit`:

```cmake
COMMAND ${GLSLC_EXECUTABLE} --target-env=vulkan1.3 ${SHADER} -o ${SPV_FILE}
```

* Każdy plik `shaders/<nazwa>` kompilowany jest do `<build>/shaders/<nazwa>.spv` w ramach celu `CompileShaders` (zależność celu `VoxelEngine`).
* Krok `POST_BUILD` kopiuje cały katalog skompilowanych plików `.spv` obok pliku wykonywalnego (`$<TARGET_FILE_DIR:VoxelEngine>/shaders`), skąd ładują je [[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]] oraz [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] (przez [[api/utils/FileSystem|FileSystem]]).

---

## 📦 2. Układ Wierzchołka (`Vertex.h`)

Struktura `Vertex` zdefiniowana w [Vertex.h](../../../src/renderer/Vertex.h) ma ścisły rozmiar **24 bajtów** (6 liczb `float`, `binding = 0`, `VK_VERTEX_INPUT_RATE_VERTEX`):

| Location | Pole C++ | Format Vulkan | Offset (B) | Rozmiar (B) | Opis |
| :---: | :--- | :--- | :---: | :---: | :--- |
| `0` | `glm::vec3 pos` | `VK_FORMAT_R32G32B32_SFLOAT` | `0` | `12` | Pozycja wierzchołka w przestrzeni wokseli (skalowana w shaderze przez `model = 0.05f`) |
| `1` | `glm::vec3 color` | `VK_FORMAT_R32G32B32_SFLOAT` | `12` | `12` | Kolor bloku w przestrzeni sRGB z wbudowanym cieniowaniem kierunkowym z Greedy Meshingu |

> [!IMPORTANT]
> Układ `Vertex` (6 × `float` = 24 B) jest na sztywno sprzężony z shaderem [voxel_gi.rchit](../../../shaders/voxel_gi.rchit), który odczytuje surowy bufor `MegaVertexBuffer` jako `float verts[]` ze krokiem `vertexIndex * 6u` (`+0..2` pozycja, `+3..5` kolor). Każda zmiana pól w `Vertex.h` wymaga jednoczesnej aktualizacji `voxel_gi.rchit`.

---

## 📋 3. Zestawienie Wszystkich Shaderów (10 Aktywnych + 1 Historyczny)

| Plik źródłowy | Etap Vulkan | Wersja GLSL | Właściciel / Pass | Stan | Przeznaczenie |
| :--- | :--- | :---: | :--- | :---: | :--- |
| [culling.comp](../../../shaders/culling.comp) | Compute | `460` | [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] | Aktywny | Test 6 płaszczyzn Frustum + Distance Culling AABB; kompaktyzacja komend MDI przez `atomicAdd`. |
| [shader.vert](../../../shaders/shader.vert) | Vertex | `450` | [[api/renderer/Renderer|Renderer]] (`SceneHDRPass`) | Aktywny | Transformacja `mvp * inPosition` i wyliczenie `fragWorldPos = model * inPosition` (128 B push constants). |
| [shader.frag](../../../shaders/shader.frag) | Fragment | `450` | [[api/renderer/Renderer|Renderer]] (`SceneHDRPass`) | Aktywny | Rekonstrukcja normalnych (`dFdxFine`/`dFdyFine`), oświetlenie słońca/księżyca, półsfera nieba, heurystyki `isWater`/`isSnow`, integracja RT GI/cieni i mgła z rozpraszaniem słonecznym. |
| [sky.vert](../../../shaders/sky.vert) | Vertex | `450` | [[api/renderer/Renderer|Renderer]] (`SceneHDRPass`) | Aktywny | Bezbuforowy pełnoekranowy trójkąt z `gl_VertexIndex` (przekazuje `outNdc` na głębokości `z = 1.0`). |
| [sky.frag](../../../shaders/sky.frag) | Fragment | `450` | [[api/renderer/Renderer|Renderer]] (`SceneHDRPass`) | Aktywny | Proceduralne niebo HDR: gradient zenit–horyzont–ziemia, poświata Mie, korona, tarcza słońca, księżyc i migoczące gwiazdy. |
| [postprocess.vert](../../../shaders/postprocess.vert) | Vertex | `450` | [[api/renderer/passes/PostProcessPass|PostProcessPass]] | Aktywny | Bezbuforowy pełnoekranowy trójkąt generujący `outUV` w `[0, 2]`. |
| [postprocess.frag](../../../shaders/postprocess.frag) | Fragment | `450` | [[api/renderer/passes/PostProcessPass|PostProcessPass]] | Aktywny | 17-próbkowy soft-knee bloom, ekspozycja, ACES Filmic Tone Mapping, nasycenie Rec.709, kontrast wokół `0.18` i winieta. |
| [voxel_gi.rgen](../../../shaders/voxel_gi.rgen) | Ray Generation | `460` (`GL_EXT_ray_tracing`) | [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] | Aktywny | Promień pierwotny, twardy promień cienia słońca/księżyca oraz 2 deterministyczne promienie 1-bounce GI/AO zapisywane do `rgba16f`. |
| [voxel_gi.rmiss](../../../shaders/voxel_gi.rmiss) | Ray Miss | `460` (`GL_EXT_ray_tracing`) | [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] | Aktywny | Ustawia `payload.albedo = ubo.skyColor.rgb` i `payload.hitDistance = -1.0` przy pudle w niebo. |
| [voxel_gi.rchit](../../../shaders/voxel_gi.rchit) | Closest Hit | `460` (`GL_EXT_ray_tracing`) | [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] | Aktywny | Odczytuje wierzchołki trójkąta bezpośrednio z `MegaBuffer` przez `GeometryOffsetBuffer`, liczy normalną z iloczynu wektorowego i konwertuje kolor do liniowego albedo (`pow(..., 2.2)`). |
| [voxel_gi.rint](../../../shaders/voxel_gi.rint) | Intersection | `460` (`GL_EXT_ray_tracing`) | *(nieużywany)* | **Historyczny / nieużywany** | Pozostałość po starszym, proceduralnym wariancie RT opartym na AABB (`VoxelAABB`, test slab). Aktywny potok używa wyłącznie sprzętowego Triangle BLAS. |

---

## 🔍 4. Szczegóły Interfejsów i Kontraktów Zasobów

### A. Compute Culling (`culling.comp`)
* **Grupa robocza:** `local_size_x = 64, local_size_y = 1, local_size_z = 1`.
* **Descriptor Set (`set = 0`):**
  * `binding = 0` (`readonly SSBO`): `ChunkCullData chunks[]` (`aabbMin`, `aabbMax`, 32 B/element).
  * `binding = 1` (`readonly SSBO`): `DrawCommand incomingDraws[]` (20 B/element — zgodny z `VkDrawIndexedIndirectCommand`).
  * `binding = 2` (`writeonly SSBO`): `DrawCommand outgoingDraws[]` (skompaktowane widoczne komendy).
  * `binding = 3` (`read/write SSBO`): `uint drawCount` (zerowany wcześniej w passie `ClearDrawCount`).
* **Push Constants (128 B):** `vec4 frustumPlanes[6]`, `vec4 cameraPosAndMaxDist`, `uint objectCount`, `uint flags` (`bit 0`: `DisableFrustum`, `bit 1`: `EnableDistance`), 2 × padding.

### B. Główna Scena HDR (`shader.vert`, `shader.frag`, `sky.vert`, `sky.frag`)
* **Descriptor Set (`set = 0`):**
  * `binding = 0` (`sampler2D`, fragment): `voxelGIImage` — wynik z [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] (lub 1×1 tekstura fallback).
  * `binding = 1` (`UBO`, fragment): `SceneLightingUBO` (`208 B`, `std140` — patrz [[api/renderer/RenderSettings|RenderSettings]]).
* **Push Constants (`shader.vert`, 128 B):** `mat4 mvp`, `mat4 model`.
* **Najważniejsze detale [shader.frag](../../../shaders/shader.frag):**
  * Subtelny gradient wysokości na blokach trawy (`fragColor.g > fragColor.r + 0.1 && fragColor.g > fragColor.b + 0.1`, zakres wysokości woksela `y ∈ [15, 45]`).
  * Konwersja koloru sRGB → liniowe albedo: `pow(max(baseColor, 0.0), vec3(2.2))`.
  * Rekonstrukcja normalnej: `cross(dFdyFine(fragWorldPos), dFdxFine(fragWorldPos))` z odwróceniem, gdy `dot(normal, viewDir) < 0`.
  * Heurystyczny połysk (Blinn-Phong + Fresnel) aktywowany wyłącznie dla wody (`isWater`) i śniegu (`isSnow`); matowe bloki (trawa, ziemia, kamień) mają `specular = 0`.
  * Gdy `scene.giParams.z > 0.5`: próbkuje `voxelGIImage` po `gl_FragCoord.xy * scene.giParams.xy`; kanał `a` moduluje `directLight` i `specular`, a `rgb` zastępuje do `75%` oświetlenia półsferycznego (`giWeight * 0.75`).
  * Wykładnicza mgła atmosferyczna (`1 - exp(-pow(fogDist * fogDensity, 1.65))`) z rozpraszaniem słonecznym `pow(max(dot(-viewDir, sunDir), 0.0), 6.0)`.
* **Najważniejsze detale [sky.frag](../../../shaders/sky.frag):**
  * Odtwarza kierunek promienia kamery z `scene.invViewProj * vec4(inNdc, 1.0, 1.0)`.
  * Rysuje gradient horyzont–zenit/ziemia, mgiełkę horyzontalną (`exp(-abs(rayDir.y) * 9.0)`), poświatę Mie (`pow(sunDot, 10)`), koronę (`pow(sunDot, 180)`), tarczę słońca HDR (`* 9.0`), a w nocy tarczę księżyca i proceduralne gwiazdy (`hash31(floor(rayDir * 240.0))`).

### C. Post-Processing HDR (`postprocess.vert`, `postprocess.frag`)
* **Descriptor Set (`set = 0`):** `binding = 0` (`sampler2D`) — tymczasowa tekstura `SceneHDRColor` (`R16G16B16A16_SFLOAT`).
* **Push Constants (`48 B`, fragment):** `invResolution`, `exposure`, `saturation`, `contrast`, `bloomStrength`, `bloomThreshold`, `vignetteStrength`, `enableToneMap` + padding.
* **Kolejność operacji w [postprocess.frag](../../../shaders/postprocess.frag):**
  1. 17-próbkowy bloom (próbka centralna `0.20` + 8 kierunków na promieniu `3.0 px` z wagą `0.06` + 8 kierunków na promieniu `7.5 px` z wagą `0.04`) z krzywą soft-knee (`softKnee = 0.25`) powyżej `bloomThreshold`.
  2. Mnożenie przez `exposure`.
  3. Mapowanie tonalne **ACES Filmic** (krzywa Narkowicza: `a=2.51, b=0.03, c=2.43, d=0.59, e=0.14`) lub proste przycięcie `clamp(..., 0, 1)`.
  4. Korekcja nasycenia względem luminancji Rec.709 (`0.2126, 0.7152, 0.0722`).
  5. Kontrast filmowy wokół średniej szarości `0.18`: `pow(color / 0.18, vec3(contrast)) * 0.18`.
  6. Radialna winieta: `1.0 - dot(centered, centered) * vignetteStrength`.

### D. Sprzętowy Ray Tracing Voxel GI (`voxel_gi.rgen`, `voxel_gi.rmiss`, `voxel_gi.rchit`)
* **Descriptor Set (`set = 0`):**
  * `binding = 0` (`accelerationStructureEXT`, `rgen`): `topLevelAS`.
  * `binding = 1` (`image2D rgba16f`, `rgen`): `giOutputImage` (`RGB` = indirect GI, `A` = shadow visibility).
  * `binding = 2` (`UBO`, `rgen | rmiss | rchit`): `RayTracingParamsUBO` (`192 B`).
  * `binding = 3` (`readonly SSBO`, `rchit`): `GeoOffset offsets[]` (`firstVertex`, `firstIndex` per instancja TLAS).
  * `binding = 4` (`readonly SSBO`, `rchit`): `float verts[]` (bezpośrednio `m_megaVertexBuffer`).
  * `binding = 5` (`readonly SSBO`, `rchit`): `uint indices[]` (bezpośrednio `m_megaIndexBuffer`).
* **Ładunek promienia (`RayPayload`):** `vec3 albedo`, `vec3 normal`, `float hitDistance` (`-1.0` oznacza brak trafienia).
* **Algorytm [voxel_gi.rgen](../../../shaders/voxel_gi.rgen):**
  1. **Promień pierwotny** (`tMin = 0.001`, `tMax = 250.0`): w razie pudła zapisuje `vec4(ubo.skyColor.rgb, 1.0)`.
  2. **Promień cienia** (jeśli `dot(hitNormal, sunDir) > 0.001`): startuje z `hitPos + hitNormal * 0.0025`, używa flag `gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT` (`tMax = 150.0`).
  3. **2 deterministyczne promienie 1-bounce GI/AO** (`tMax = 4.0`): obliczane w bazie ortonormalnej (`buildOrthonormalBasis`), z tłumieniem bliskiego kontaktu (`aoFade = clamp(hitDistance / 1.5, 0.20, 1.0)`) lub wkładem nieba (`ubo.skyColor.rgb * 0.85`).

> [!WARNING]
> **Historyczny shader `shaders/voxel_gi.rint` (nieużywany):**
> Plik [voxel_gi.rint](../../../shaders/voxel_gi.rint) jest nadal kompilowany przez `CMakeLists.txt` (wzorzec `shaders/*.rint`), lecz **nie jest ładowany ani używany** przez żaden aktywny potok silnika. Stanowi pozostałość po wcześniejszym, proceduralnym wariancie Ray Tracingu opartym na AABB (`VoxelAABB` + algorytm slab intersection). Aktywny [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] wywołuje `createVoxelGITriangleRayTracingPipeline()` korzystający wyłącznie z 3 etapów (`voxel_gi.rgen`, `voxel_gi.rmiss`, `voxel_gi.rchit`) na sprzętowych strukturach **Triangle BLAS** (zobacz również [[rhi/vulkan/05_Ray_Tracing_i_SBT|05. Ray Tracing i SBT]]).

---

## 🔗 Powiązania w Skarbcu

* [[architecture/Renderowanie_i_RHI|Renderowanie i Warstwa RHI]]
* [[api/renderer/Renderer|Renderer]]
* [[api/renderer/passes/GpuCullingPass|GpuCullingPass]]
* [[api/renderer/passes/VoxelGIPass|VoxelGIPass]]
* [[api/renderer/passes/PostProcessPass|PostProcessPass]]
* [[api/renderer/RenderSettings|RenderSettings]]
* [[rhi/04_Asynchroniczna_Kompilacja_Potokow|04. Asynchroniczna Kompilacja Potoków]]
* [[rhi/vulkan/05_Ray_Tracing_i_SBT|05. Ray Tracing i SBT]]
