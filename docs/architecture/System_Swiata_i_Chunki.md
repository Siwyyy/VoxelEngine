# 🌍 System Świata i Zarządzanie Chunkami

W silniku wokselowym cały trójwymiarowy świat jest podzielony na mniejsze, sześcienne fragmenty zwane [[api/world/Chunk|chunkami]]. Pozwala to na wydajne renderowanie, asynchroniczne ładowanie danych w locie (streaming), wielowątkowe budowanie siatek oraz natychmiastową modyfikację terenu przez gracza.

Architektura modułu świata (`src/world/`) została podzielona na 5 wyspecjalizowanych komponentów o jasno rozgraniczonych odpowiedzialnościach:

* **[[api/world/World|World]]** ([World.h](../../src/world/World.h), [World.cpp](../../src/world/World.cpp)) — wysokopoziomowa fasada koordynująca cykl życia świata, konfigurację zasięgu renderowania (`m_renderDistance = 24`), limit pamięci RAM (`m_memoryLimitGB = 8.0f`), taktowanie streamingu (`CHUNK_UPDATE_INTERVAL = 0.1f`) oraz interakcję gracza z blokami.
* **[[api/world/ChunkManager|ChunkManager]]** ([ChunkManager.h](../../src/world/ChunkManager.h), [ChunkManager.cpp](../../src/world/ChunkManager.cpp)) — serce zarządzania chunkami: przechowuje je jako `std::shared_ptr<Chunk>`, zarządza dwuetapowym potokiem priorytetowym w [[api/utils/ThreadPool|ThreadPool]], kolejkuje brakujące chunki (`m_pendingSpawnQueue`), wiąże sąsiadów (`linkNeighbors()`), sortuje aktywne chunki front-to-back i realizuje 3-klatkowe opóźnione zwalnianie zasobów GPU (GC).
* **[[api/world/Chunk|Chunk]]** ([Chunk.h](../../src/world/Chunk.h), [Chunk.cpp](../../src/world/Chunk.cpp)) — kontener $32 \times 32 \times 32$ wokseli na płaskiej tablicy `std::array` z widokiem 3D `std::mdspan`, generator terenu (`FastNoiseLite`), algorytm [[algorithms/Greedy_Meshing|Greedy Meshing]] z podwójnym buforowaniem alokacji w [[api/renderer/MegaBuffer|MegaBuffer]] oraz serializacja [[algorithms/Kompresja_RLE|RLE]].
* **[[api/world/VoxelRaycaster|VoxelRaycaster]]** ([VoxelRaycaster.h](../../src/world/VoxelRaycaster.h), [VoxelRaycaster.cpp](../../src/world/VoxelRaycaster.cpp)) — bezstanowy rzutnik promieni 3D oparty o algorytm [[algorithms/Raycasting_DDA|DDA]], zwracający `std::optional<RaycastHit>`.
* **[[api/world/WorldTypes|WorldTypes]]** ([WorldTypes.h](../../src/world/WorldTypes.h)) — stałe fizyczne świata (`VOXEL_SIZE`, `CHUNK_PHYSICAL_SIZE`), struktury `ChunkCoord` / `ChunkCoordHash` / `NeighborDirection` oraz pomocnicze funkcje konwersji współrzędnych i testu zasięgu cylindrycznego `isChunkInRange()`.

```mermaid
flowchart TD
    Engine["VoxelEngine"] --> World["World (fasada)"]
    World --> CM["ChunkManager"]
    World --> Ray["VoxelRaycaster (DDA)"]
    Ray --> CM
    CM --> Pool["ThreadPool (priorytety 0 / 50 / 100)"]
    CM --> Chunks["Chunk (32x32x32, std::mdspan)"]
    Chunks --> Mega["MegaBuffer (VBO / IBO)"]
    CM --> Rend["Renderer / GpuCullingPass"]
```

---

## 📐 1. Reprezentacja Przestrzenna i Koordynaty

Jednostką podstawową w silniku jest pojedynczy woksel (blok) reprezentowany przez strukturę `Block` (1 bajt — zawiera wyłącznie pole `BlockType type`, bez dodatkowych metadanych). Fizyczny rozmiar pojedynczego woksela wynosi **`VOXEL_SIZE = 0.05f`** metra (5 cm), co klasyfikuje silnik jako **mikrowokselowy**.

### Rozmiar i Definicja Chunku ([[api/world/Chunk|Chunk]])
* **Rozmiar chunku**: `Chunk::CHUNK_SIZE = 32`. Pojedynczy [[api/world/Chunk|chunk]] zawiera $32 \times 32 \times 32 = 32\ 768$ wokseli, zajmując dokładnie **32 KB** surowej pamięci bloków w płaskiej tablicy `std::array<Block, CHUNK_SIZE * CHUNK_SIZE * CHUNK_SIZE>` indeksowanej w C++23 przez trójwymiarowy widok `std::mdspan`.
* **Rozmiar fizyczny**: `CHUNK_PHYSICAL_SIZE = 32 * 0.05f = 1.6f` metra.
* **Koordynaty chunku (`ChunkCoord`)**:
  Struktura zdefiniowana w [[api/world/WorldTypes|WorldTypes.h]], identyfikująca chunk w trójwymiarowej siatce za pomocą trzech liczb całkowitych `int32_t` (`x`, `y`, `z`). Posiada dedykowany funktor haszujący `ChunkCoordHash`, umożliwiający przechowywanie chunków w tablicy mieszającej `std::unordered_map` wewnątrz [[api/world/ChunkManager|ChunkManager]]:
  ```cpp
  std::unordered_map<ChunkCoord, std::shared_ptr<Chunk>, ChunkCoordHash> m_chunkMap;
  ```

> [!NOTE]
> Wszystkie konwersje między przestrzenią świata (metry), przestrzenią wokseli i koordynatami chunków (`worldToVoxel`, `worldToVoxelCoord`, `voxelToChunkCoord`, `worldToChunkCoord`, `voxelToLocalCoord`, `chunkToWorldCenter`) są scentralizowane w [[api/world/WorldTypes|WorldTypes.h]] i wykorzystują dzielenie podłogowe `floorDiv` gwarantujące poprawność dla ujemnych współrzędnych.

---

## 🧵 2. Asynchroniczny Potok Streamingowy i Pula Wątków

Generowanie terenu oraz budowanie siatek wierzchołków (meshing) są operacjami obciążającymi CPU. Aby pętla główna [[api/core/VoxelEngine|VoxelEngine]] pozostała płynna, [[api/world/ChunkManager|ChunkManager]] deleguje prace do priorytetowej puli wątków [[api/utils/ThreadPool|ThreadPool]] (liczba wątków roboczych to `hardware_concurrency - 2`, minimum `2`).

### Dwuetapowy Potok Priorytetowy:
1. **Taktowanie i wykrywanie zmiany okna streamingu**: Co `CHUNK_UPDATE_INTERVAL = 0.1f` sekundy [[api/world/World|World]] wywołuje streaming w [[api/world/ChunkManager|ChunkManager]]. Gdy zmieni się chunk gracza lub `m_renderDistance`, wyładowywane są chunki poza zasięgiem (`isChunkInRange` — przecięcie dwóch cylindrów z marginesem `CHUNK_LOAD_RADIUS_PADDING = 2`), a kolejka `m_pendingSpawnQueue` jest odbudowywana i sortowana według funkcji kosztu `score = dist * (2.0f - dot)` (priorytet dla chunków blisko i przed kamerą).
2. **Etap 1 — Ładowanie / Generowanie (priorytet `100` — domyślny)**: `queueMissingChunks()` zdejmuje chunki z końca `m_pendingSpawnQueue` w $O(1)$, respektując limity `MAX_IN_FLIGHT_CHUNKS = 1024` oraz `m_memoryLimitGB` (`8.0f` GB). Wątek roboczy próbuje wczytać plik `chunk_x_y_z.bin` ([[algorithms/Kompresja_RLE|RLE]]), a jeśli nie istnieje — wywołuje `generateTerrain()`. Przed i po pracy sprawdza atomowo `isChunkOutOfRangeAsync()`, aby natychmiast porzucić nieaktualne zadania.
3. **Wiązanie sąsiadów (`linkNeighbors()`)**: Gdy `std::future` z etapu 1 jest gotowe (`collectReadyFutures()`), chunk trafia do `m_chunkMap`, łączy się przez `std::weak_ptr<Chunk>` z maksymalnie 6 sąsiadami (`NEIGHBOR_DIRECTIONS`) i oznacza siebie oraz istniejących sąsiadów jako brudnych (`m_dirtyChunks`).
4. **Etap 2 — Budowanie siatki (priorytet `50` lub `0`)**: `processMeshingAndReadyChunks()` zleca `Chunk::buildMesh()` z priorytetem **`50`** dla zwykłego streamingu lub **`0`** (najwyższy priorytet) dla modyfikacji dokonanych przez gracza (`m_highPriorityMesh`). Nowa geometria zapisywana jest do pomocniczych alokacji (`m_newVertexAllocation`, `m_newIndexAllocation`), a po zakończeniu podmieniana atomowo w głównym wątku przez `applyNewMesh()`.
5. **Sortowanie i Garbage Collection**: Aktywne chunki z niepustą siatką (`m_activeChunks`) są sortowane **front-to-back** pod sprzętowy Early-Z i przekazywane do [[api/renderer/Renderer|Renderer]] oraz [[api/renderer/passes/GpuCullingPass|GpuCullingPass]]. Wyładowane chunki są asynchronicznie zapisywane na dysk, a ich zwolnienie z [[api/renderer/MegaBuffer|MegaBuffer]] jest opóźniane o **`GARBAGE_COLLECTION_DELAY_FRAMES = 3`** klatki w kolejce `m_chunksToDelete`, co chroni GPU przed odczytem zwolnionej pamięci.

---

## 🪚 3. Algorytm [[algorithms/Greedy_Meshing|Greedy Meshing]]

Tradycyjne renderowanie (gdzie każdy sześcian ma 6 osobnych ścian po 2 trójkąty) generowałoby miliony zbędnych wierzchołków. Silnik łączy dwie techniki optymalizacji geometrii w metodzie `Chunk::buildMesh()`:

### A. Face Culling (również na granicach chunków)
Generowane są wyłącznie ściany na granicy między blokiem stałym a powietrzem (`BlockType::Air`). Dzięki tablicy 6 sąsiadów `m_neighbors` w [[api/world/Chunk|Chunk]], culling działa bezszwowo także na krawędziach sąsiadujących chunków, eliminując ukryte ściany między nimi.

### B. [[algorithms/Greedy_Meshing|Greedy Meshing (Scalanie Ścian)]]
Algorytm skanuje 32 plasterki w każdej z trzech osi ($X, Y, Z$) i łączy sąsiadujące, identyczne komórki maski (ten sam typ bloku i orientacja ściany `backFace`) w maksymalne prostokąty (quady), nakładając kierunkowe cieniowanie ścian (`0.8`, `0.6`, `0.4`).

#### Wizualizacja procesu scalania (siatka 4×3 bloków):
```
  [Naive Culling]              [Greedy Meshing]
  ┌───┬───┬───┬───┐            ┌───────────────┐
  │ G │ G │ G │ G │            │               │
  ├───┼───┼───┼───┤            │     Grass     │
  │ G │ G │ G │ G │    ───>    │    (1 Quad)   │
  ├───┼───┼───┼───┤            │               │
  │ G │ G │ G │ G │            │               │
  └───┴───┴───┴───┘            └───────────────┘
  48 wierzchołków, 12 quadów   4 wierzchołki, 1 quad
```

Dzięki temu liczba wierzchołków i indeksów przesyłanych do [[api/renderer/MegaBuffer|MegaBuffer]] spada zazwyczaj o **ponad 90%**. Szczegółowy opis znajduje się w notatce [[algorithms/Greedy_Meshing|Greedy Meshing]].

---

## 💾 4. Zapis Świata: Algorytm [[algorithms/Kompresja_RLE|RLE (Run-Length Encoding)]]

Pliki binarne chunków (`saves/world1/chunk_x_y_z.bin`) są zapisywane wyłącznie wtedy, gdy chunk ma ustawioną flagę `m_isSaveDirty == true`, z użyciem bezstratnej kompresji **RLE**.

* **Zapis**: Pętla przechodzi liniowo po płaskiej tablicy `std::array<Block, 32768> m_blocks` i zapisuje pary `[BlockType (1 B)][count (4 B)]` (5 bajtów na serię).
* **Odczyt**: Dekoder odtwarza kolejne serie do płaskiej tablicy `m_blocks` aż do wypełnienia 32 768 bloków.

Więcej szczegółów i analiza stopnia kompresji w notatce [[algorithms/Kompresja_RLE|Kompresja RLE]].

---

## 🏹 5. Interakcja z Wokselami ([[algorithms/Raycasting_DDA|Raycasting DDA]])

Gdy gracz kliknie lewy lub prawy przycisk myszy (obsługiwany przez [[architecture/System_Wejscia|System Wejścia]] z cooldownem `0.05f` s), [[api/world/World|World]]::processPlayerInteraction() deleguje wykrycie trafienia do [[api/world/VoxelRaycaster|VoxelRaycaster]]::castRay():

1. **Transformacja współrzędnych**: Pozycja [[api/core/Camera|kamery]] konwertowana jest na przestrzeń wokseli przez `worldToVoxel(cameraPos)` (dzielenie przez `0.05f`).
2. **Przejście DDA**: Algorytm iteruje po kolejnych ścianach siatki 3D w promieniu **`MAX_INTERACTION_DISTANCE_VOXELS = 60.0f`** (3,0 m) i z limitem **`MAX_RAYCAST_STEPS = 200`** kroków, zwracając `std::optional<RaycastHit>` zawierający `hitPos`, `placePos` i `block`.
3. **Modyfikacja**:
   * **Lewy przycisk (LPM)**: Ustawia blok w `hitPos` na `BlockType::Air` (niszczenie).
   * **Prawy przycisk (PPM)**: Jeśli `placePos != worldToVoxelCoord(cameraPos)`, stawia blok `BlockType::Stone` w `placePos` (budowanie).
4. **Priorytetowa przebudowa**: `ChunkManager::setBlockAt()` oznacza zmodyfikowany [[api/world/Chunk|chunk]] oraz (w przypadku edycji na współrzędnej `0` lub `31`) przyległych sąsiadów flagami `m_isDirty`, `m_isSaveDirty` i `m_highPriorityMesh = true`, zlecając ich remeshing z priorytetem **`0`**.

---

## 🔗 Powiązane Dokumenty

* **Karty API modułu świata**: [[api/world/World|World]], [[api/world/ChunkManager|ChunkManager]], [[api/world/Chunk|Chunk]], [[api/world/VoxelRaycaster|VoxelRaycaster]], [[api/world/WorldTypes|WorldTypes]]
* **Wzorce i dalszy rozwój**: [[architecture/Wzorce_Chunk_Streaming|Wzorce architektoniczne chunk streamingu]], [[planning/Roadmap|Roadmap]]
* **Algorytmy**: [[algorithms/Greedy_Meshing|Greedy Meshing]], [[algorithms/Kompresja_RLE|Kompresja RLE]], [[algorithms/Raycasting_DDA|Raycasting DDA]], [[algorithms/Frustum_Culling|Frustum Culling]]
* **Renderowanie i wydajność**: [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]], [[architecture/Optymalizacje_i_Wydajnosc|Optymalizacje i Wydajność]], [[api/renderer/MegaBuffer|MegaBuffer]]
