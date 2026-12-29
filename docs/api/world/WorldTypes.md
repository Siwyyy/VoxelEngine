# WorldTypes (Typy i Konwersje Świata)

Plik nagłówkowy [WorldTypes.h](../../../src/world/WorldTypes.h) (header-only) centralizuje wszystkie stałe fizyczne świata wokselowego, struktury koordynatów chunków, deskryptory kierunków sąsiedztwa oraz funkcje `constexpr`/`inline` do bezbłędnej konwersji współrzędnych i sprawdzania zasięgu ładowania.

---

## 📏 Stałe Globalne (`namespace voxl`)

| Stała | Typ | Wartość | Zastosowanie |
| :--- | :--- | :---: | :--- |
| `VOXEL_SIZE` | `float` | `0.05f` | Fizyczny rozmiar jednego woksela w metrach (5 cm). |
| `CHUNK_PHYSICAL_SIZE` | `float` | `1.6f` | Fizyczny rozmiar boku chunku (`Chunk::CHUNK_SIZE * VOXEL_SIZE`). |
| `MAX_INTERACTION_DISTANCE_VOXELS` | `float` | `60.0f` | Domyślny zasięg raycastingu DDA w wokselach (3,0 m). |
| `MAX_RAYCAST_STEPS` | `int32_t` | `200` | Maksymalna liczba kroków pętli DDA w [[api/world/VoxelRaycaster|VoxelRaycaster]]. |
| `GARBAGE_COLLECTION_DELAY_FRAMES` | `uint64_t` | `3u` | Liczba klatek opóźnienia przed zwolnieniem wyładowanych chunków z GPU. |
| `CHUNK_UPDATE_INTERVAL` | `float` | `0.1f` | Interwał (w sekundach) wyzwalania streamingu chunków w [[api/world/World|World]]. |
| `CHUNK_LOAD_RADIUS_PADDING` | `int32_t` | `2` | Dodatkowy margines w chunkach doliczany do `renderDistance` w teście zasięgu. |

---

## 🧱 Struktury Danych

### `ChunkCoord` i `ChunkCoordHash`
* **`ChunkCoord`**: Trójka `int32_t x, y, z` z domyślnym `operator==` oraz `constexpr operator+`.
* **`ChunkCoordHash`**: Funktor haszujący dla `std::unordered_map` / `std::unordered_set` łączący hasze `x`, `y`, `z` ze stałą mieszającą `0x9e3779b9u` (schemat `hash_combine`).

### `NeighborDirection` i `NEIGHBOR_DIRECTIONS`
Stała tablica `std::array<NeighborDirection, 6>` mapująca 6 sąsiednich offsetów chunków na indeksy tablicy `Chunk::m_neighbors` (`thisSide` / `oppositeSide`):

| Indeks | Kierunek | `offset` | `oppositeSide` |
| :---: | :---: | :---: | :---: |
| `0` | `X-` | `{-1, 0, 0}` | `1` (`X+`) |
| `1` | `X+` | `{+1, 0, 0}` | `0` (`X-`) |
| `2` | `Y-` | `{0, -1, 0}` | `3` (`Y+`) |
| `3` | `Y+` | `{0, +1, 0}` | `2` (`Y-`) |
| `4` | `Z-` | `{0, 0, -1}` | `5` (`Z+`) |
| `5` | `Z+` | `{0, 0, +1}` | `4` (`Z-`) |

---

## 🧮 Funkcje Pomocnicze i Konwersje Współrzędnych

| Funkcja | Opis |
| :--- | :--- |
| `floorDiv(value, divisor)` | `constexpr` dzielenie całkowite z zaokrągleniem w dół ku $-\infty$ (kluczowe dla ujemnych współrzędnych wokseli). |
| `worldToVoxel(worldPos)` | Konwertuje współrzędne świata (metry) na ciągłe współrzędne wokselowe (`worldPos / VOXEL_SIZE`). |
| `worldToVoxelCoord(worldPos)` | Konwertuje współrzędne świata na całkowite współrzędne woksela (`std::floor`). |
| `voxelToChunkCoord(x, y, z)` | `constexpr` mapowanie całkowitych współrzędnych woksela na `ChunkCoord` za pomocą `floorDiv`. |
| `voxelToChunkCoord(voxelPos)` | Mapowanie ciągłych współrzędnych wokselowych na `ChunkCoord`. |
| `worldToChunkCoord(worldPos)` | Bezpośrednia konwersja pozycji w metrach na `ChunkCoord`. |
| `voxelToLocalCoord(x, y, z, chunkCoord)` | `constexpr` wyliczenie lokalnych współrzędnych w zakresie `[0, 31]` wewnątrz danego chunku. |
| `chunkToWorldCenter(coord)` / `chunkToWorldCenter(chunk)` | Zwraca środek chunku w przestrzeni świata (metry) — używane przy sortowaniu kolejki spawnu i sortowaniu front-to-back. |
| `makeChunkFilePath(worldPath, coord)` | Buduje kanoniczną ścieżkę pliku binarnego `chunk_x_y_z.bin` za pomocą C++23 `std::format`. |
| `isChunkInRange(coord, center, renderDistance)` | `constexpr` test zasięgu ładowania: sprawdza, czy chunk leży w przecięciu dwóch cylindrów ($dy^2 + dz^2 \le r^2$ oraz $dx^2 + dy^2 \le r^2$) o promieniu `renderDistance + CHUNK_LOAD_RADIUS_PADDING`. |

---

## 🔗 Relacje z Innymi Klasami Skarbca

* **[[api/world/ChunkManager|ChunkManager]]** — główny użytkownik wszystkich konwersji, `NEIGHBOR_DIRECTIONS`, `isChunkInRange()` i `makeChunkFilePath()`.
* **[[api/world/World|World]]** — używa `CHUNK_UPDATE_INTERVAL` oraz `worldToVoxelCoord()`.
* **[[api/world/VoxelRaycaster|VoxelRaycaster]]** — używa `MAX_INTERACTION_DISTANCE_VOXELS`, `MAX_RAYCAST_STEPS` i `worldToVoxel()`.
* **[[api/world/Chunk|Chunk]]** — dostarcza `Chunk::CHUNK_SIZE` (`32`).
* **[[architecture/System_Swiata_i_Chunki|System Świata i Chunki]]** — kontekst użycia typów w architekturze świata.
