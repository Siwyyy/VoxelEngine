# 🧪 Koncepcja Hybrydowego Silnika Wokselowego z Fizyką

Powrót do: [[00_Home|Strona główna]] | Powiązane: [[architecture/Architektura_Ogolna|Architektura ogólna]], [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]], [[architecture/System_Swiata_i_Chunki|System świata i chunki]], [[planning/Roadmap|Roadmap]]

Ta notatka przedstawia architekturę rozszerzenia **[[api/core/VoxelEngine|VoxelEngine]]** do postaci **silnika hybrydowego**, dopasowaną do obecnego stosu: **[[api/renderer/Renderer|Renderer]] + [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] + [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] + [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] + [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]]** oraz mikrowokselowego świata **[[api/world/ChunkManager|ChunkManager]] + [[api/world/Chunk|Chunk]]** (`32×32×32` na `std::mdspan`, `VOXEL_SIZE = 0.05f`, czyli `1 chunk = 1.6 m`).

Silnik hybrydowy łączy w pełni modyfikowalny teren mikrowokselowy z wydajnym renderowaniem wolnostojących modeli 3D (flory, budynków, rekwizytów), fizyką ciał sztywnych oraz symulacją sypkich materiałów (piasek, ziemia, odłamki) osiadających z powrotem w siatce wokseli.

> [!NOTE]
> **Status dokumentu (Projekt docelowy):** Komponenty `AssetManager`, `EntityRegistry` (SoA/ECS), `PhysicsSystem` oraz `VoxelParticleSystem` stanowią projekt przyszłego rozszerzenia opartego na istniejących fundamentach silnika (`Renderer`, `RenderGraph`, `GpuCullingPass`, `VoxelGIPass`, `VulkanBindless`, `MegaBuffer`, `ChunkManager`).

---

## 🏗️ Architektura Hybrydowa na Bazie Obecnego Silnika

Poniższy diagram klas pokazuje integrację projektowanych modułów hybrydowych z istniejącymi klasami w `src/core/`, `src/world/` i `src/renderer/`:

```mermaid
classDiagram
    class VoxelEngine {
        -unique_ptr~Window~ m_window
        -unique_ptr~Input~ m_input
        -ActionManager m_actionManager
        -unique_ptr~Camera~ m_camera
        -unique_ptr~World~ m_world
        -Renderer m_renderer
        -unique_ptr~AssetManager~ m_assetManager
        -unique_ptr~PhysicsSystem~ m_physicsSystem
        +run() void
    }

    class World {
        -ChunkManager m_chunkManager
        -EntityRegistry m_entities
        -VoxelParticleSystem m_particles
        +update(cameraPos, cameraFront, deltaTime) void
        +processPlayerInteraction(camPos, camFront, lmb, rmb) void
    }

    class ChunkManager {
        -unordered_map m_chunkMap
        -vector~Chunk*~ m_activeChunks
        -unique_ptr~ThreadPool~ m_threadPool
        +getBlockAt(x, y, z) Block
        +setBlockAt(x, y, z, block) void
    }

    class Chunk {
        +size_t CHUNK_SIZE
        -array~Block, 32768~ m_blocks
        +buildMesh() void
        +applyNewMesh() void
    }

    class AssetManager {
        <<planned>>
        -ResourcePool m_meshPool
        -MegaBuffer* m_assetVertexBuffer
        -MegaBuffer* m_assetIndexBuffer
        -VulkanBindless* m_bindless
        +loadVoxAsset(path) ResourceHandle
        +loadGltfAsset(path) ResourceHandle
        +getCachedBLAS(handle) AccelerationStructureHandle
    }

    class EntityRegistry {
        <<planned>>
        +vector~TransformComponent~ transforms
        +vector~MeshComponent~ meshes
        +vector~BoundsComponent~ bounds
        +vector~PhysicsBodyComponent~ bodies
        +uploadInstanceSSBO(dst) void
        +appendTLASInstances(outInstances) void
    }

    class PhysicsSystem {
        <<planned>>
        +stepVoxelAABB(dt, chunkMgr, registry, particles) void
        +stepRigidBodiesJolt(dt, registry) void
        +registerChunkMeshCollider(chunk) void
    }

    class VoxelParticleSystem {
        <<planned>>
        -array~vec3, 65536~ m_positions
        -array~vec3, 65536~ m_velocities
        -array~BlockType, 65536~ m_blockTypes
        -uint32_t m_writeHead
        +spawnDebris(worldPos, vel, type) void
        +updateAndSettle(dt, chunkMgr) void
    }

    class Renderer {
        -unique_ptr~RenderGraph~ m_renderGraph
        -GpuCullingPass m_gpuCullingPass
        -VoxelGIPass m_voxelGIPass
        -PostProcessPass m_postProcessPass
        -unique_ptr~MegaBuffer~ m_megaVertexBuffer
        -unique_ptr~MegaBuffer~ m_megaIndexBuffer
        +drawFrame(viewMatrix, chunks) void
    }

    class GpuCullingPass {
        +prepareAndAddPasses(rg, frameIdx, frustum, camPos, chunks) FrameOutput
        +recordDraw(cmd, frameIdx, output) void
    }

    class VoxelGIPass {
        -unique_ptr~VulkanAccelerationStructureBuilder~ m_asBuilder
        +addPass(rg, frameIdx, extent, view, proj, atmo, enabled, chunks) RGTextureHandle
    }

    VoxelEngine *-- World
    VoxelEngine *-- Renderer
    VoxelEngine *-- AssetManager
    VoxelEngine *-- PhysicsSystem

    World *-- ChunkManager
    World *-- EntityRegistry
    World *-- VoxelParticleSystem
    ChunkManager *-- Chunk

    EntityRegistry --> AssetManager : uchwyty ResourceHandle
    PhysicsSystem --> ChunkManager : getBlockAt i siatki trójkątów
    VoxelParticleSystem --> ChunkManager : setBlockAt z priorytetem 0
    VoxelParticleSystem --> PhysicsSystem : kolizje AABB-vs-voxel

    Renderer *-- GpuCullingPass
    Renderer *-- VoxelGIPass
    GpuCullingPass ..> EntityRegistry : culling instancji GPU
    VoxelGIPass ..> AssetManager : współdzielony Triangle BLAS
    VoxelGIPass ..> EntityRegistry : instancje TLAS 3x4
```

---

## 🛠️ Kluczowe Moduły Hybrydowe

### 1. `AssetManager` (`.vox` / `.gltf`, `MegaBuffer`, `VulkanBindless` i Cache Triangle BLAS)

Odpowiada za jednorazowe ładowanie, optymalizację i udostępnianie geometrii wolnostojących modeli (drzewa, głazy, elementy architektury, pojazdy):

* **Formaty źródłowe (`.vox` i `.gltf`)**:
  * Modele wokselowe MagicaVoxel (`.vox`) przechodzą przez ten sam algorytm [[algorithms/Greedy_Meshing|Greedy Meshing]] co chunki terenu, redukując liczbę trójkątów o rząd wielkości i zachowując jednolitą estetykę mikrowokseli `0.05 m`.
  * Modele `.gltf` obsługują bardziej złożoną geometrię (np. rekwizyty, narzędzia, pojazdy) przy zachowaniu wspólnego potoku cieniowania HDR.
* **Składowanie w [[api/renderer/MegaBuffer|MegaBuffer]] i silnie typowane uchwyty**: Wierzchołki i indeksy zasobów trafiają do dedykowanego lub współdzielonego `MegaBuffer` (spójnego z 24-bajtowym [Vertex.h](../../src/renderer/Vertex.h) dla modeli kolorowanych wierzchołkowo), a logika gry posługuje się wyłącznie 64-bitowym uchwytem `ResourceHandle<MeshTag>` (ten sam wzorzec generacyjny co w [[rhi/01_Architektura_RHI_i_Typy_Bazowe|ResourceHandle]]).
* **Materiały w [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]]**: Tekstury i tablice materiałów rejestrowane są w globalnej stercie deskryptorów (binding `1` dla tekstur, binding `0` dla SSBO z parametrami materiałów), eliminując przełączanie descriptor setów per obiekt (zależne od domknięcia bindless z [[planning/Roadmap|Roadmapy]]).
* **Jeden cache'owany Triangle BLAS per zasób**: Dla każdego załadowanego modelu `AssetManager` buduje jednorazowo sprzętową strukturę **Triangle BLAS** przez `VulkanAccelerationStructureBuilder::buildTriangleBLAS()` ([[rhi/vulkan/05_Ray_Tracing_i_SBT|Ray Tracing i SBT]]). Tysiące drzew tego samego gatunku współdzielą jeden BLAS w VRAM, automatycznie uczestnicząc w cieniach i odbiciach GI w [[api/renderer/passes/VoxelGIPass|VoxelGIPass]].

### 2. Rejestr Encji SoA / ECS (`EntityRegistry`)

Zamiast klasycznego podejścia obiektowego (`std::vector<std::unique_ptr<Entity>>`), które rozprasza dane w pamięci i wymusza kosztowne kopiowanie przed każdą klatką GPU, silnik stosuje układ **Structure of Arrays (SoA) / lekki ECS**:

* **Ciągłe bufory komponentów**:
  * `TransformComponent` — pozycja, rotacja, skala i macierz świata `glm::mat4` / `3×4`.
  * `MeshComponent` — `ResourceHandle<MeshTag>`, zakres alokacji w `MegaBuffer` oraz `AccelerationStructureHandle` do cache'owanego BLAS.
  * `BoundsComponent` — lokalne AABB (min/max) do szybkiego wyznaczenia bryły otaczającej w przestrzeni świata.
  * `PhysicsBodyComponent` *(opcjonalny)* — prędkość, masa, tryb ciała (statyczne / kinematyczne / dynamiczne).
* **Bezpośrednia ścieżka na GPU**:
  * Tablice `TransformComponent` i `BoundsComponent` są przesyłane bezpośrednio do per-frame SSBO dla [[api/renderer/passes/GpuCullingPass|GpuCullingPass]].
  * Dla [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] aktywne encje są zapisywane wprost jako rekordy `ChunkASInstance` ([VulkanAccelerationStructure.h](../../src/renderer/RHI/Vulkan/VulkanAccelerationStructure.h)) — struktura ta już obsługuje dowolną macierz afiniczną `3×4`, maskę widoczności i `customIndex`, więc dynamiczne obiekty wchodzą do wspólnego TLAS obok chunków terenu bez przebudowywania ich BLAS.

### 3. Dwuetapowy `PhysicsSystem`

Skala mikrowokseli (`VOXEL_SIZE = 0.05 m`) faworyzuje podział fizyki na dwa komplementarne etapy:

1. **Etap 1 — lekki własny solver AABB-vs-voxel (priorytet wdrożeniowy)**:
   * Działa bezpośrednio na siatce świata poprzez `ChunkManager::getBlockAt()` ([[api/world/ChunkManager|ChunkManager]]) i funkcje konwersji z [[api/world/WorldTypes|WorldTypes]] (`worldToVoxelCoord()`, `VOXEL_SIZE = 0.05f`).
   * Obsługuje bez narzutu zewnętrznych bibliotek zarówno gracza (`PlayerController` z auto-stepem 4–8 wokseli = `20–40 cm`), jak i dziesiątki tysięcy cząsteczek z `VoxelParticleSystem`.
   * Zero dodatkowych struktur kolizyjnych w RAM — źródłem prawdy pozostaje 1-bajtowa tablica `std::array<Block, 32768>` w [[api/world/Chunk|Chunk]].
2. **Etap 2 — opcjonalna integracja Jolt Physics (ciała sztywne, pojazdy, gruz wieloblokowy)**:
   * Zamiast budować osobne kształty kolizyjne woksel po wokselu, Jolt otrzymuje gotową, już uproszczoną siatkę trójkątów generowaną przez `Chunk::buildMesh()` (po [[algorithms/Greedy_Meshing|Greedy Meshing]]).
   * Tworzenie i zwalnianie colliderów `MeshShape` odbywa się asynchronicznie w tym samym [[api/utils/ThreadPool|ThreadPool]], ale tylko dla wąskiego promienia fizyki wokół aktywnych ciał sztywnych (nie dla całego `renderDistance = 24`).

### 4. `VoxelParticleSystem` (Sypki piasek, ziemia i odłamki `0.05 m`)

Obsługuje dynamiczne cząsteczki fizyczne powstające podczas kopania, niszczenia struktur lub obsypywania niestabilnego gruntu:

* **Stały bufor pierścieniowy SoA**: Z góry zaalokowana pula `16 384 – 65 536` cząsteczek o rozmiarze `0.05 m` w oddzielnych tablicach (`positions`, `velocities`, `blockTypes`, `lifetimes`) — zero alokacji dynamicznych w trakcie rozgrywki i pełna wektoryzacja pętli aktualizacji.
* **Osiadanie w siatce terenu**: Gdy cząsteczka materiału sypkiego (`Sand`, `Dirt`) zatrzyma się po kolizji AABB-vs-voxel, system wyznacza najbliższą wolną komórkę siatki i wywołuje `ChunkManager::setBlockAt()`. W aktualnym kodzie [[api/world/ChunkManager|ChunkManager]] automatycznie wyzwala to remeshing z **priorytetem `0`** (najwyższym) i powiadamia chunki sąsiednie przy krawędziach.
* **Renderowanie jednym draw callem**: Aktywne cząsteczki trafiają do per-frame SSBO instancji i są rysowane jednym wywołaniem `drawIndexed` z GPU instancingiem wewnątrz `SceneHDRPass` (wspólna siatka jednostkowego sześcianu `0.05 m`).

---

## 🔄 Przepływ Fizyki Sypkich Materiałów

Poniższy schemat przedstawia cykl życia sypkiego woksela (`0.05 m`) od interakcji gracza przez symulację w buforze pierścieniowym SoA aż po ponowne osadzenie w siatce [[api/world/ChunkManager|ChunkManager]]:

```mermaid
flowchart TD
    Start["Gracz kopie teren (LPM / narzędzie)"] --> Ray["VoxelRaycaster::castRay (DDA, maks. 60 wokseli)"]
    Ray --> Hit{"Trafiono blok sypki (Sand / Dirt)?"}

    Hit -- "Nie (np. Stone)" --> Solid["ChunkManager::setBlockAt(Air) + odłamki dekoracyjne"]
    Hit -- "Tak" --> Dig["1. ChunkManager::setBlockAt(Air) - priorytet 0\n2. VoxelParticleSystem::spawnDebris() w buforze SoA"]

    Dig --> Step["PhysicsSystem Etap 1: ruch + grawitacja (-9.81 m/s2)"]
    Step --> Collide{"Kolizja AABB-vs-voxel (ChunkManager::getBlockAt)?"}

    Collide -- "Nie (w locie)" --> Step
    Collide -- "Tak i prędkość poniżej progu" --> Settle["Wyznacz wolną komórkę (worldToVoxelCoord)"]

    Settle --> Place["1. Zwolnij slot w buforze pierścieniowym\n2. ChunkManager::setBlockAt(x, y, z, block)"]
    Place --> Remesh["Priorytetowy remeshing (priorytet 0) w ThreadPool"]
    Remesh --> GpuSync["MegaBuffer::upload + aktualizacja Triangle BLAS w VoxelGIPass"]
    GpuSync --> Done(["Koniec cyklu"])
```

---

## 🖥️ Integracja z Potokiem Renderującym (`Renderer` + `RenderGraph`)

Wszystkie trzy klasy geometrii — teren wokselowy, instancjonowane modele z `AssetManager` oraz cząsteczki `0.05 m` z `VoxelParticleSystem` — współdzielą ten sam [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]], bufor głębi `DepthBuffer`, oświetlenie `SceneLightingUBO`, mapę `VoxelGIOutput` oraz post-processing HDR + ACES:

```mermaid
flowchart LR
    Chunks["ChunkManager\n(teren 32x32x32)"] --> GI["VoxelGIPass\n(TLAS: chunki + encje 3x4)"]
    Entities["EntityRegistry SoA\n(transformy + bounds)"] --> GI
    Entities --> Cull["GpuCullingPass\n(culling.comp + drawIndexedIndirectCount)"]
    Chunks --> Cull

    GI --> SceneHDR["SceneHDRPass\n(R16G16B16A16_SFLOAT + DepthBuffer)"]
    Cull --> SceneHDR
    Particles["VoxelParticleSystem\n(1x drawIndexed instanced)"] --> SceneHDR

    SceneHDR --> Post["PostProcessPass + ImGuiLayer\n(17-tap Bloom + ACES Filmic)"]
    Post --> Swap["SwapchainBackbuffer"]
```

### Jak poszczególne passy obsługują świat hybrydowy

1. **[[api/renderer/passes/VoxelGIPass|VoxelGIPass]] (Wspólny TLAS dla terenu i obiektów)**:
   * Chunki terenu korzystają z cache'owanych per-chunk Triangle BLAS (`MAX_BLAS_BUILDS_PER_FRAME = 32`).
   * Wolnostojące modele z `EntityRegistry` dopisują do tego samego bufora TLAS swoje rekordy `ChunkASInstance` z macierzą transformacji `3×4` i uchwytem do współdzielonego BLAS z `AssetManager`.
   * Dzięki temu drzewa, budynki i pojazdy automatycznie rzucają sprzętowe cienie RT i wpływają na odbite światło GI bez dodatkowych passów shadow-mapowych.
2. **[[api/renderer/passes/GpuCullingPass|GpuCullingPass]] (Wspólny GPU-Driven Culling)**:
   * Compute shader [culling.comp](../../shaders/culling.comp) testuje nie tylko AABB chunków `32³`, ale również instancje z `EntityRegistry` (frustum z [[api/core/Frustum|Frustum]], distance culling, a po wdrożeniu z [[planning/Roadmap|Roadmapy]] również piramida Hi-Z).
   * Widoczne instancje trafiają do pośredniego bufora rysowania wykonywanego przez `drawIndexedIndirectCount`, co pozwala renderować tysiące powtarzalnych modeli przy minimalnym narzucie CPU.
3. **`SceneHDRPass` (Wspólna rasteryzacja HDR + Early-Z)**:
   * W jednym dynamicznym render passie (`VK_FORMAT_R16G16B16A16_SFLOAT` + `DepthBuffer`) renderowane są kolejno: proceduralne niebo HDR, nieprzezroczysty teren wokselowy, instancjonowane modele z `EntityRegistry` (GPU Instancing) oraz chmura cząsteczek `0.05 m` z `VoxelParticleSystem` (jedno wywołanie `drawIndexed` z instancingiem).
   * Wszystkie obiekty korzystają z jednego `SceneLightingUBO` (208 B) oraz tekstury `VoxelGIOutput`, zapewniając w pełni spójne oświetlenie cyklu dnia i nocy, mgłę atmosferyczną i cienie RT.
4. **[[api/renderer/passes/PostProcessPass|PostProcessPass]] + [[api/renderer/ImGuiLayer|ImGuiLayer]]**:
   * Końcowy pass bloom (17-tap) i tonemappingu ACES Filmic operuje na gotowym `SceneHDRColor` — cały świat hybrydowy zyskuje spójną ekspozycję, kontrast i poświatę HDR bez dodatkowych kosztów.
