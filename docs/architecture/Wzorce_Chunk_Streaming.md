# 🧩 Wzorce Architektoniczne Zarządzania Chunkami i Streamingu

Powrót do: [[00_Home|Strona główna]] | Powiązane: [[architecture/System_Swiata_i_Chunki|System świata i chunki]], [[api/world/ChunkManager|ChunkManager]], [[api/world/Chunk|Chunk]], [[api/renderer/passes/GpuCullingPass|GpuCullingPass]], [[planning/Roadmap|Roadmap]]

Notatka podsumowuje wzorce stosowane w produkcyjnych silnikach wokselowych (Minecraft/Sodium, Vintage Story, Veloren, Godot Voxel Tools, Luanti/Minetest, Voxy), dzięki którym koszt klatki CPU **nie rośnie liniowo wraz z liczbą załadowanych chunków** — również przy mniejszych chunkach (`32³`) i pełnym zasięgu 3D w osi Y.

> [!NOTE]
> Każdy wzorzec poniżej zawiera **zweryfikowany status** w aktualnym kodzie silnika. Elementy jeszcze niewdrożone zostały przeniesione jako konkretne zadania do [[planning/Roadmap|Roadmapy]].

---

## 1. Maszyna stanów i kolejki zdarzeniowe (Dirty / Active Queues) — ✅ Wdrożone

W produkcyjnych silnikach nie iteruje się co klatkę po całej mapie załadowanych chunków. Zamiast tego chunk przechodzi przez jawne kolejki stanów:

```mermaid
flowchart LR
    PendingLoad --> Loaded --> DirtyMesh --> Meshing --> ReadyToUpload --> Renderable
```

- Jeśli chunk nie ma żadnych widocznych ścian (np. 100% `Air` lub lity `Stone` pod ziemią), **nigdy nie trafia** na listę `Renderable`, a pętla główna nie dotyka go ani razu do momentu edycji bloku lub wyładowania.
- **Stan w [ChunkManager.h](../../src/world/ChunkManager.h):**
  - `m_dirtyChunks` — chunki wymagające wygenerowania/odświeżenia siatki,
  - `m_meshingChunks` — chunki aktualnie meshowane w [[api/utils/ThreadPool|ThreadPool]] lub gotowe do `applyNewMesh()`,
  - `m_activeChunkSet` + flaga `m_activeChunksDirty` + `m_lastSortChunk` — przyrostowo utrzymywana lista wyłącznie renderowalnych chunków (sortowana tylko po zmianie listy lub wejściu kamery do nowego chunka).

---

## 2. Kompresja chunków jednorodnych (*Uniform / Paletted Storage*) — ⏳ Planowane

Kluczowy wzorzec przy pełnym 3D zasięgu w osi Y (Cubic Chunks / sekcje `16³` w Minecraft 1.18+ / Godot Voxel):

- W pełnym 3D **85–95% chunków** składa się w całości z jednego typu bloku (`Air` albo `Stone`).
- Taki chunk **nie alokuje tablicy `32³` bloków** — przechowuje wyłącznie 1 bajt `uniformType` (dopiero `setBlock()` wykonuje *copy-on-write* i rozwija pełną tablicę).
- Generator terenu robi szybki *early-out*:
  - jeśli `chunkMaxY < minTerrainHeight` → od razu `Uniform(Stone)`,
  - jeśli `chunkMinY > maxTerrainHeight` → od razu `Uniform(Air)`.
- Efekt: zero wywołań szumu, niemal zero RAM-u i zero zbędnego meshowania dla jednorodnych chunków.
- **Stan obecny:** [Chunk.h](../../src/world/Chunk.h) nadal bezwarunkowo przechowuje `std::array<Block, CHUNK_SIZE * CHUNK_SIZE * CHUNK_SIZE> m_blocks{}` (32 KB na chunk). Zadanie zapisane w [[planning/Roadmap|Roadmapie]].

---

## 3. Push-based Completed Queue zamiast pollingu `std::future` — ⏳ Planowane

Trzymanie tysięcy `std::future` w mapie i odpytywanie ich co klatkę przez `wait_for(0)` generuje koszt $O(\text{oczekujących})$ zamiast $O(\text{gotowych})$ (dodatkowo w MSVC STL każde `wait_for(0)` blokuje wewnętrzny muteks stanu `future`).

- **Standard w silnikach:** worker po zakończeniu zadania **sam wrzuca wynik** do kolejki `m_completedChunks` / `m_completedMeshes` (np. `std::vector` za krótkim muteksem lub kolejka MPSC lock-free).
- Główny wątek raz na klatkę wykonuje jedno `std::swap` na lokalny wektor i przetwarza wyłącznie faktycznie ukończone zadania — opcjonalnie z budżetem czasowym (*time-slicing*, np. max `1–2 ms` na klatkę).
- **Stan obecny:** [ChunkManager.h](../../src/world/ChunkManager.h) nadal wykorzystuje `std::unordered_map<ChunkCoord, std::future<std::shared_ptr<Chunk>>, ChunkCoordHash> m_chunkFutures`. Zadanie zapisane w [[planning/Roadmap|Roadmapie]].

---

## 4. Toroidalna tablica 3D (*Ring Buffer*) albo *Flat Hash Map* + *Window Diff* — 🟡 Częściowo wdrożone

`std::unordered_map` wiąże się z alokacjami per węzeł (pointer chasing = cache missy) i hashowaniem przy każdym odczycie sąsiada.

- **Wdrożone:** kolejka `m_pendingSpawnQueue` w [[api/world/ChunkManager|ChunkManager]] przebudowywana przez `rebuildSpawnQueue()` wyłącznie po zmianie `m_lastStreamChunk` lub `m_lastRenderDistance`.
- **Planowane ([[planning/Roadmap|Roadmap]]):**
  - **Toroidalna tablica 3D (Ring Buffer):** dla stałego okna wokół gracza `chunks[x & mask][y & mask][z & mask]` daje lookup sąsiada w $O(1)$ jedną operacją bitową i świetną lokalność w cache.
  - **Window Diff:** przy przesunięciu gracza o 1 chunk w osi X nie skanuje się całej kostki $N \times N \times N$, tylko aktualizuje jedną „ścianę” $1 \times N \times N$ (stara ściana z tyłu → unload, nowa z przodu → load).
  - **Wariant dla większych/rzadszych światów (np. z LOD):** płaska hash-mapa typu *open addressing* (np. `ankerl::unordered_dense`) zamiast `std::unordered_map`.

---

## 5. Persistent GPU Scene Buffer (rozwinięcie [[api/renderer/passes/GpuCullingPass|GpuCullingPass]]) — ⏳ Planowane

Silnik ma już mocną bazę pod *GPU-driven rendering*: [[api/renderer/MegaBuffer|MegaBuffer]] + [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] (`vkCmdDrawIndexedIndirectCount`).

- W zaawansowanych silnikach (np. Voxy) bufory `ChunkCullData` (AABB) i `VkDrawIndexedIndirectCommand` są **utrzymywane trwale w slotach na GPU**.
- Przy załadowaniu, remeshu lub wyładowaniu chunka CPU aktualizuje wyłącznie **jeden slot**, zamiast co klatkę kopiować wszystkie rekordy do mapowanego bufora.
- **Stan obecny:** [GpuCullingPass.h](../../src/renderer/passes/GpuCullingPass.h) przepisuje co klatkę mapowane bufory `m_cullDataMapped` i `m_indirectInputMapped`. Zadanie zapisane w [[planning/Roadmap|Roadmapie]].

---

## Podsumowanie kolejności dalszych prac

1. **Kompresja jednorodnych chunków** (*Uniform Storage* + *early-out* generatora) — wzorzec #2.
2. **Push-based Completed Queue** (`m_completedChunks` zamiast `m_chunkFutures`) — wzorzec #3.
3. **Binary Greedy Meshing** (maski bitowe w `Chunk::buildMesh()` zamiast klasycznego [[algorithms/Greedy_Meshing|Greedy Meshing]]).
4. **Ring Buffer / Flat Hash Map (`ankerl::unordered_dense`) + Window Diff** w [[api/world/ChunkManager|ChunkManager]] — brakująca część wzorca #4.
5. **Trwałe sloty chunków (Persistent GPU Scene Buffer)** w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] — wzorzec #5.

---

## 🔗 Powiązane Dokumenty

* [[architecture/System_Swiata_i_Chunki|System Świata i Chunki]] — bieżąca architektura `World` i `ChunkManager`.
* [[api/world/ChunkManager|ChunkManager]] — aktualne pola i kolejki stanów.
* [[api/world/Chunk|Chunk]] — struktura pamięci chunku `32×32×32`.
* [[algorithms/Greedy_Meshing|Greedy Meshing]] — obecna implementacja scalania ścian.
* [[planning/Roadmap|Roadmap]] — harmonogram wdrożenia brakujących wzorców.
