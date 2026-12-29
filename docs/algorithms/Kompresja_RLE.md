# Kompresja RLE (Run-Length Encoding)

W celu zminimalizowania rozmiaru zapisanych światów na dysku oraz przyspieszenia operacji wejścia-wyjścia (I/O) podczas streamowania terenu, silnik [[api/core/VoxelEngine|VoxelEngine]] stosuje bezstratną kompresję **RLE (Run-Length Encoding)** dla binarnych plików [[api/world/Chunk|chunków]] (np. `saves/world1/chunk_x_y_z.bin`, ścieżka budowana przez `makeChunkFilePath()` w [[api/world/WorldTypes|WorldTypes]]).

Implementacja znajduje się w pliku [Chunk.cpp](../../src/world/Chunk.cpp) w metodach [[api/world/Chunk|Chunk]]::save() oraz [[api/world/Chunk|Chunk]]::load().

---

## 💡 Zasada Działania i Format Pliku

W świecie wokselowym bloki tego samego typu występują w długich, ciągłych seriach:
* Ponad powierzchnią terenu dominują rozległe połacie powietrza (`BlockType::Air`).
* Pod powierzchnią przeważa lity kamień (`BlockType::Stone`).

Algorytm **RLE** zastępuje każdą nieprzerwaną sekwencję identycznych typów bloków jedną parą binarną: **[BlockType][count]**.

### Format binarny pojedynczej serii (5 bajtów):
1. **Typ bloku (`BlockType`)** — 1 bajt (`enum class BlockType : uint8_t`).
2. **Licznik serii (`count`)** — 4 bajty (`uint32_t`).

---

## 💾 1. Zapis Chunku (`Chunk::save`)

Zapis jest zabezpieczony flagą brudności zapisu `!m_isSaveDirty` — niemodyfikowane chunki wczytane z dysku są natychmiast pomijane bez generowania zbędnych operacji I/O. Gdy zapis jest wymagany, pętla iteruje liniowo po jednowymiarowej, płaskiej tablicy `std::array<Block, CHUNK_SIZE * CHUNK_SIZE * CHUNK_SIZE> m_blocks`:

```cpp
bool Chunk::save(const std::string& filepath)
{
    if (!m_isSaveDirty)
        return true;
    m_isSaveDirty = false;

    std::ofstream out(filepath, std::ios::binary);
    if (!out)
        return false;

    BlockType currentType = m_blocks[0].type;
    uint32_t count        = 0;

    for (const auto& block : m_blocks)
    {
        if (block.type == currentType)
        {
            count++;
        }
        else
        {
            out.write(reinterpret_cast<const char*>(&currentType), sizeof(BlockType));
            out.write(reinterpret_cast<const char*>(&count), sizeof(uint32_t));
            currentType = block.type;
            count       = 1;
        }
    }
    out.write(reinterpret_cast<const char*>(&currentType), sizeof(BlockType));
    out.write(reinterpret_cast<const char*>(&count), sizeof(uint32_t));

    m_isDirty = false;
    return true;
}
```

---

## 📂 2. Odczyt Chunku (`Chunk::load`)

Deserializacja odtwarza liniowo płaską tablicę `m_blocks` z kolejnych 5-bajtowych par, z ochroną przed wyjściem poza rozmiar `m_blocks.size()` ($32\ 768$):

```cpp
bool Chunk::load(const std::string& filepath)
{
    std::ifstream in(filepath, std::ios::binary);
    if (!in)
        return false;

    size_t index = 0;
    while (in && index < m_blocks.size())
    {
        BlockType type;
        uint32_t count;
        in.read(reinterpret_cast<char*>(&type), sizeof(BlockType));
        if (in.eof())
            break;
        in.read(reinterpret_cast<char*>(&count), sizeof(uint32_t));

        for (uint32_t i = 0; i < count && index < m_blocks.size(); ++i)
        {
            m_blocks[index++] = type;
        }
    }
    m_isDirty = false;
    return true;
}
```

> [!NOTE]
> Ponieważ `Chunk::load()` nie ustawia `m_isSaveDirty = true`, wczytany z dysku chunk, którego gracz nie zmodyfikował, nie zostanie niepotrzebnie zapisany ponownie przy wyładowaniu z pamięci.

---

## 📈 Analiza Zysku Pamięciowego (`32×32×32`)

Pojedynczy [[api/world/Chunk|chunk]] przechowuje:
$$32 \times 32 \times 32 = 32\ 768 \text{ wokseli}$$

Przy rozmiarze `sizeof(Block) == 1 B`, surowy rozmiar danych blokowych wynosi dokładnie:
$$\text{Rozmiar surowy} = 32\ 768 \text{ B} = 32 \text{ KB}$$

Dzięki kompresji RLE:
* **Chunk całkowicie w powietrzu** (same bloki `BlockType::Air`):
  * Zapisywany jako jedna para: `[Air][32768]`.
  * Rozmiar pliku: **5 bajtów** (redukcja o **99,985%**).
* **Chunk w głębi ziemi** (same bloki `BlockType::Stone`):
  * Zapisywany jako jedna para: `[Stone][32768]`.
  * Rozmiar pliku: **5 bajtów** (redukcja o **99,985%**).
* **Chunk powierzchniowy** (mieszany: powietrze, trawa, ziemia, kamień):
  * Zazwyczaj kilkadziesiąt do kilkuset serii, czyli ok. **0,5 KB – 3 KB** (redukcja o **90% – 98%**).

Niewielki rozmiar plików minimalizuje obciążenie dysku w asynchronicznych zadaniach wyładowywania i ładowania realizowanych przez [[api/world/ChunkManager|ChunkManager]].

---

## 🔗 Powiązane Dokumenty

* [[api/world/Chunk|Chunk]] — dokumentacja metod `save()` i `load()`.
* [[api/world/WorldTypes|WorldTypes]] — funkcja `makeChunkFilePath()` generująca nazwy plików `.bin`.
* [[architecture/System_Swiata_i_Chunki|System Świata i Chunki]] — cykl życia chunków i ich zapisywanie.
