# Algorytm Greedy Meshing

Algorytm **Greedy Meshing** jest jedną z najważniejszych optymalizacji geometrii w silniku [[api/core/VoxelEngine|VoxelEngine]]. Odpowiada za scalanie sąsiadujących, widocznych ścian wokseli tego samego typu w maksymalne prostokąty (quady), co drastycznie redukuje liczbę wierzchołków i indeksów przechowywanych w [[api/renderer/MegaBuffer|MegaBuffer]] oraz przetwarzanych przez GPU (zarówno podczas rasteryzacji, jak i budowy struktur akceleracji Ray Tracingu w [[api/renderer/passes/VoxelGIPass|VoxelGIPass]]).

Implementacja znajduje się w pliku [Chunk.cpp](../../src/world/Chunk.cpp) w metodzie [[api/world/Chunk|Chunk]]::buildMesh().

---

## 💡 Koncepcja i Problematyka

W naiwnym rendererze wokselowym każdy stały blok ma 6 ścian (12 trójkątów, 24 wierzchołki, 36 indeksów). Przy rozmiarze [[api/world/Chunk|chunku]] $32 \times 32 \times 32 = 32\ 768$ wokseli naiwna geometria generowałaby setki tysięcy zbędnych trójkątów (w tym całkowicie niewidocznych ścian wewnętrznych).

**Greedy Meshing** rozwiązuje ten problem w dwóch krokach:
1. **Face Culling (w tym międzychunkowy)**: Ściany stykające się z innymi blokami stałymi są pomijane. Dzięki referencjom `m_neighbors` (6 wskaźników `std::weak_ptr<Chunk>`) wywołanie `getBlock()` płynnie odpytuje sąsiednie chunki na granicach, eliminując ukryte ściany pomiędzy chunkami.
2. **Scalanie (Merging)**: Widoczne ściany w tym samym plasterku, o tym samym typie bloku (`Block`) i tej samej orientacji (`backFace`), są łączone zachłannie w jeden większy prostokąt.

---

## 🛠️ Przebieg Algorytmu Krok po Kroku

Algorytm przetwarza przestrzeń $32 \times 32 \times 32$ osobno wzdłuż każdej z trzech osi głównych $d \in \{0, 1, 2\}$ ($X, Y, Z$).

### Krok 1: Osie pomocnicze i struktura maski
Dla głównej osi $d$ wyznaczane są dwie osie prostopadłe $u = (d + 1) \bmod 3$ oraz $v = (d + 2) \bmod 3$, a także wektor kroku $q$ (`q[d] = 1`). Maska plasterka to statyczna tablica $32 \times 32$ komórek `MaskCell`:

```cpp
struct MaskCell
{
    Block block;
    bool backFace{};

    bool operator==(const MaskCell& other) const
    {
        return block == other.block && backFace == other.backFace;
    }
};
```

### Krok 2: Budowa maski plasterka (od `x[d] = -1` do `31`)
Pętla zaczyna od `-1`, aby uwzględnić również zewnętrzną granicę chunku (porównanie sąsiada po ujemnej stronie z warstwą `0`). Dla każdej pozycji `(u, v)` porównywane są dwa sąsiednie bloki:

```cpp
Block blockCurrent = getBlock(x[0], x[1], x[2]);
Block blockCompare = getBlock(x[0] + q[0], x[1] + q[1], x[2] + q[2]);

bool currentSolid = blockCurrent != BlockType::Air;
bool compareSolid = blockCompare != BlockType::Air;

if (currentSolid != compareSolid)
{
    bool isBackFace  = !currentSolid;
    mask[x[v]][x[u]] = {
        .block    = currentSolid ? blockCurrent : blockCompare,
        .backFace = isBackFace,
    };
}
else
{
    mask[x[v]][x[u]] = {.block = BlockType::Air, .backFace = false};
}
```

### Krok 3: Zachłanne rozszerzanie prostokątów (`w × h`)
Algorytm skanuje maskę wiersz po wierszu (`j` wzdłuż `v`, `i` wzdłuż `u`):
1. Dla niepustej komórki `c = mask[j][i]` wyznacza maksymalną szerokość `w` identycznych komórek w prawo.
2. Następnie wyznacza maksymalną wysokość `h`, sprawdzając, czy cały pasek o szerokości `w` w kolejnym wierszu `j + h` jest równy `c`.
3. Oblicza 4 wierzchołki `v1, v2, v3, v4` (przesunięte o `m_position` chunku) i wyznacza kierunek ściany `faceIndex`.
4. Nakłada bazowy kolor typu bloku oraz **kierunkowe cieniowanie ścian** (proste pseudo-oświetlenie wzmacniające czytelność geometrii):
   * Ściany `Front` / `Back` (`faceIndex == 0 || 1`): mnożnik **`0.8f`**
   * Ściany `Left` / `Right` (`faceIndex == 2 || 3`): mnożnik **`0.6f`**
   * Ściana dolna `Bottom` (`faceIndex == 5`): mnożnik **`0.4f`**
   * Ściana górna `Top` (`faceIndex == 4`): mnożnik **`1.0f`** (bez przyciemnienia)
5. **Kolejność wierzchołków (Winding Order)**: Dla zachowania spójnego kierunku normalnych i poprawnego Back-Face Cullingu, kolejność wierzchołków jest odwracana dla ścian `backFace`:
   * `!c.backFace`: `v1, v2, v3, v4`
   * `c.backFace`: `v1, v4, v3, v2`
   Indeksy dwóch trójkątów to zawsze `{0, 1, 2, 2, 3, 0}` względem `startIndex`.
6. Czyści przetworzony prostokąt `w × h` w masce (ustawia `BlockType::Air`) i przesuwa `i += w`.

---

## 🔄 Podwójne Buforowanie Alokacji (`buildMesh` → `applyNewMesh`)

Ponieważ `buildMesh()` wykonuje się asynchronicznie na wątkach [[api/utils/ThreadPool|ThreadPool]], nie może zwalniać aktualnie renderowanych bloków pamięci w [[api/renderer/MegaBuffer|MegaBuffer]]. Zamiast tego:
1. `buildMesh()` alokuje **nowe** obszary w `m_newVertexAllocation` i `m_newIndexAllocation` (używając C++23 `std::optional::and_then` i `std::span`), kopiuje dane na GPU i ustawia atomową flagę `m_meshReady = true`.
2. W wątku głównym [[api/world/ChunkManager|ChunkManager]]::processMeshingAndReadyChunks() wykrywa gotowość i wywołuje `Chunk::applyNewMesh()`, które zwalnia stare alokacje, podmienia wskaźniki na nowe oraz zeruje `m_meshReady` i `m_isMeshing`.

> [!NOTE]
> Struktura `Vertex` zajmuje jedynie **24 bajty** (`pos` + `color`, bez przechowywania normalnych w buforze wierzchołków — normalne powierzchniowe są rekonstruowane w fragment shaderze przez `dFdxFine`/`dFdyFine`).

---

## 📈 Zysk Wydajnościowy

Dla typowego chunku powierzchniowego $32 \times 32 \times 32$:
* Liczba wierzchołków i trójkątów spada zazwyczaj o **85% – 95%** względem naiwnego face cullingu (dla płaskich połaci trawy czy kamienia setki bloków redukują się do pojedynczego quada).
* Mniejsza liczba trójkątów przyspiesza nie tylko rasteryzację w `SceneHDRPass`, ale także budowanie sprzętowych struktur Triangle BLAS w [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] oraz zmniejsza zużycie pamięci [[api/renderer/MegaBuffer|MegaBuffer]].

---

## 🔗 Powiązane Dokumenty

* [[api/world/Chunk|Chunk]] — pełna dokumentacja klasy zawierającej implementację `buildMesh()`.
* [[api/world/ChunkManager|ChunkManager]] — kolejkowanie i priorytetyzacja przebudowy siatek (`0` vs `50`).
* [[api/renderer/MegaBuffer|MegaBuffer]] — współdzielony bufor wierzchołków i indeksów GPU.
* [[architecture/System_Swiata_i_Chunki|System Świata i Chunki]] — przegląd architektury świata.
