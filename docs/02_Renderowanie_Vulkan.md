# ⚡ Renderowanie Vulkan

Silnik graficzny **VoxelEngine** wykorzystuje interfejs API **Vulkan 1.3**. Został zaprojektowany z myślą o maksymalnej wydajności renderowania przy jednoczesnym ograniczeniu narzutu sterownika (overhead) na procesor. 

Głównym punktem wejścia silnika graficznego jest klasa [[api/VulkanContext|VulkanContext]].

---

## 🎨 1. Dynamic Rendering (Vulkan 1.3)

Silnik rezygnuje z tradycyjnych mechanizmów Vulkan, takich jak *Render Passes* i *Framebuffers*, na rzecz rozszerzenia **Dynamic Rendering** (`VK_KHR_dynamic_rendering`). 

### Korzyści:
* **Uproszczona inicjalizacja**: Potok graficzny ([[api/GraphicsPipeline|GraphicsPipeline]]) nie musi być powiązany z konkretnym Render Passem podczas tworzenia.
* **Mniejszy narzut pamięciowy**: Brak konieczności tworzenia obiektów typu framebuffer dla każdego obrazu swapchaina.
* **Elastyczność**: W metodzie `recordCommandBuffer` rysowanie rozpoczyna się od bezpośredniego wywołania struktury `VkRenderingInfo` za pomocą funkcji `vkCmdBeginRendering`:

```cpp
VkRenderingInfo renderingInfo{
    .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
    .renderArea = {
        .offset = {.x = 0, .y = 0},
        .extent = m_swapchainExtent
    },
    .layerCount = 1,
    .colorAttachmentCount = 1,
    .pColorAttachments = &colorAttachmentInfo,
    .pDepthAttachment = &depthAttachmentInfo
};

vkCmdBeginRendering(commandBuffer, &renderingInfo);
```

---

## 🚀 2. Technika Multi-Draw Indirect (MDI)

Najważniejszą optymalizacją w VoxelEngine jest zastosowanie **Multi-Draw Indirect** (`multiDrawIndirect` w funkcjach urządzenia). Umożliwia to narysowanie wszystkich aktywnych chunków za pomocą **dokładnie jednego wywołania draw call na GPU**.

### Jak to działa?
1. **Bufor komend pośrednich (`m_indirectBuffer`)**: W pamięci karty graficznej prealokowany jest bufor o rozmiarze `m_maxIndirectCommands` (domyślnie 30 000 komend) typu `VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT`. Bufor ten jest stale zmapowany (`m_indirectMappedData`).
2. **Generowanie listy poleceń na CPU**: Dla każdego [[api/Chunk|chunku]], który przeszedł [[algorithms/Frustum_Culling|test bryły widoku (frustum culling)]], CPU zapisuje strukturę `VkDrawIndexedIndirectCommand`:
    ```cpp
    VkDrawIndexedIndirectCommand cmd{
        .indexCount    = chunk->getIndexCount(), // Liczba indeksów siatki chunku
        .instanceCount = 1,
        .firstIndex    = static_cast<uint32_t>(chunk->getIndexOffset() / sizeof(uint32_t)),
        .vertexOffset  = static_cast<int32_t>(chunk->getVertexOffset() / sizeof(Vertex)),
        .firstInstance = 0
    };
    ```
3. **Kopiowanie**: Wszystkie polecenia są kopiowane za pomocą `std::memcpy` bezpośrednio do pamięci zmapowanej.
4. **Wywołanie na GPU**: Następuje jedno wywołanie systemowe rysujące:
   ```cpp
   vkCmdDrawIndexedIndirect(commandBuffer, m_indirectBuffer, 0, 
                            static_cast<uint32_t>(indirectCommands.size()), 
                            sizeof(VkDrawIndexedIndirectCommand));
   ```

Dzięki temu narzut sterownika graficznego na procesor jest niezmienny bez względu na to, czy na ekranie znajduje się 10 czy 10 000 [[api/Chunk|chunków]].

---

## 💾 3. System Alokacji Pamięci: [[api/MegaBuffer|MegaBuffer]]

Tradycyjne tworzenie osobnych buforów wierzchołków (Vertex Buffer) i indeksów (Index Buffer) dla każdego [[api/Chunk|chunku]] prowadziłoby do tysięcy alokacji pamięci na GPU, co drastycznie spowolniłoby aplikację i doprowadziło do fragmentacji VRAM.

Silnik wprowadza koncepcję **[[api/MegaBuffer|MegaBuffer]]** – globalnej puli pamięci:

```mermaid
gantt
    title Wizualizacja Pamięci w MegaBuffer
    dateFormat  HH:mm
    axisFormat %H:%M
    section MegaVertexBuffer
    Chunk 1 (Offset 0 - Rozmiar 12KB) :active, c1, 00:00, 00:10
    Wolna przestrzeń : c2, 00:10, 00:15
    Chunk 2 (Offset 18KB - Rozmiar 24KB) :active, c3, 00:15, 00:35
    Chunk 3 (Offset 42KB - Rozmiar 8KB) :active, c4, 00:35, 00:45
    Wolna przestrzeń : c5, 00:45, 01:00
```

### Specyfikacja techniczna [[api/MegaBuffer|MegaBuffer]]:
* **Prealokacja**: W [[api/VulkanContext|VulkanContext]] inicjalizowane są dwa duże mega-bufory przy użyciu biblioteki **Vulkan Memory Allocator (VMA)**:
  * `m_megaVertexBuffer` (`VK_BUFFER_USAGE_VERTEX_BUFFER_BIT`)
  * `m_megaIndexBuffer` (`VK_BUFFER_USAGE_INDEX_BUFFER_BIT`)
* **Custom Allocator**: Klasa [[api/MegaBuffer|MegaBuffer]] zarządza wolną przestrzenią za pomocą listy struktur `BlockAllocation` (przechowujących offset i rozmiar).
* **Alokacja**: Gdy [[api/Chunk|chunk]] przebudowuje swoją siatkę (mesh), prosi o przydzielenie wolnego obszaru:
  ```cpp
  std::optional<BlockAllocation> allocate(uint32_t size);
  ```
  Zwracany jest obiekt `std::optional<BlockAllocation>` posiadający przesunięcie (`offset`) oraz rozmiar alokacji (lub `std::nullopt` w przypadku braku pamięci).
* **Uwalnianie pamięci**: Gdy [[api/Chunk|chunk]] jest usuwany lub regenerowany, wywoływana jest funkcja `free(BlockAllocation)`.
* **Przesyłanie danych**: Funkcja szablonowa `upload()` przyjmuje bezpieczny obiekt typu `std::span<const T>` i wykonuje bezpośrednią operację kopiowania danych wierzchołków do pamięci host-visible zmapowanego bufora.

---

### Cykl Życia MegaBuffera i Chunków

Poniższy diagram przedstawia szczegółowy proces żądania pamięci, przesyłu danych do karty graficznej (VRAM) oraz zjawisko defragmentacji pamięci (Coalescing), które zachodzi podczas niszczenia chunka.

```mermaid
sequenceDiagram
    autonumber
    
    actor Silnik
    participant C as Chunk (CPU)
    participant MB as MegaBuffer (CPU)
    participant RAM as m_freeBlocks (Lista w RAM)
    participant VRAM as GPU (m_mappedData)

    Note over Silnik,VRAM: FAZA 1: INICJALIZACJA CHUNKA
    Silnik->>C: buildMesh()
    C->>C: Wygenerowanie wektorów (vertices, indices)

    Note over Silnik,VRAM: FAZA 2: ALOKACJA (Szukanie dziury)
    C->>MB: allocate(size)
    MB->>RAM: Lock Mutex
    MB->>RAM: Szukaj iteratorem luki (First-Fit)
    
    alt Rozmiar Luki > Żądany Rozmiar
        RAM-->>MB: Zwraca większy blok
        MB->>RAM: Odgryza kawałek, przesuwa offset (Zmniejsza Lukę)
    else Rozmiar Luki == Żądany Rozmiar
        RAM-->>MB: Zwraca idealny blok
        MB->>RAM: Usuwa całkowicie Lukę z listy (erase)
    else Brak Miejsca (Out of Memory)
        RAM-->>MB: Brak odpowiedniego bloku
        MB-->>C: Zwraca pusty std::nullopt
    end
    
    MB-->>C: Zwraca std::optional<BlockAllocation>
    
    Note over Silnik,VRAM: FAZA 3: PRZESYŁ DANYCH (Upload)
    C->>C: Sprawdza z .and_then(), czy alokacja udana
    C->>MB: upload(alloc, std::span<const Vertex>)
    MB->>VRAM: std::memcpy(m_mappedData + offset, span.data())
    Note right of VRAM: Surowe bajty lecą szyną PCIe<br/>do pamięci karty graficznej!
    
    Note over Silnik,VRAM: FAZA 4: PREZENTACJA
    Silnik->>VRAM: Rysuj wierzchołki! (vkCmdDrawIndexedIndirect)
    Note right of VRAM: GPU rysuje prosto ze swojej pamięci
    
    Note over Silnik,VRAM: FAZA 5: ŚMIERĆ CHUNKA (Dealokacja)
    Silnik->>C: ~Chunk() (Destruktor)
    C->>MB: free(BlockAllocation)
    
    Note over MB,RAM: FAZA 6: SCALANIE W CZASIE STAŁYM (Coalescing)
    MB->>RAM: Wyszukaj pozycję (std::ranges::find_if) (O(N))
    MB->>RAM: Wstaw na pozycję (insert) (O(1))
    MB->>RAM: Sprawdź i scal z następnym sąsiadem (std::next) (O(1))
    MB->>RAM: Sprawdź i scal z poprzednim sąsiadem (std::prev) (O(1))
```

#### Szczegółowa Analiza Scenariuszy (Faza 2 i 6)

> [!NOTE]
> Zauważ, że w Fazie 2 szukamy luki na zasadzie **First-Fit**. Oznacza to, że silnik bierze *pierwszą* z brzegu lukę, która jest wystarczająco duża, i zadowala się nią. Gwarantuje to najszybszy możliwy czas znalezienia wolnego miejsca (aby zminimalizować spadki klatek podczas lotu w świecie gry).

> [!TIP]
> Z kolei faza 6 (Defragmentacja w locie) to tzw. **Coalescing** wykonywany w zoptymalizowany sposób. Wyobraź sobie, że miałeś ogromną lukę, do której weszły 3 chunki. Teraz te 3 chunki gracz niszczy.
> 1. Blok A jest zwolniony.
> 2. Blok C jest zwolniony.
> Mamy dwie dziury. Gdy zniszczony zostaje Blok B (pomiędzy nimi), metoda `free()` najpierw wstawia go w odpowiednie miejsce w posortowanej liście ($O(N)$), po czym natychmiastowo w czasie stałym $O(1)$ skleja A, B i C w jedną ogromną, zintegrowaną i ciągłą wolną przestrzeń. Dzięki temu Twój MegaBuffer nigdy nie przypomina szwajcarskiego sera, którego dziury są zbyt małe, by pomieścić nowy, duży chunk.


---

## ⚙️ 4. Potok Renderowania ([[api/GraphicsPipeline|GraphicsPipeline]])

Klasa [[api/GraphicsPipeline|GraphicsPipeline]] konfiguruje stan potoku graficznego:
* **Shadery**: Kompilowane z kodu GLSL do formatu binarnego SPIR-V za pomocą kompilatora `glslc`.
  * Shader wierzchołków (`shaders/shader.vert`): przetwarza wierzchołki, nakłada transformacje widoku-projekcji (MVP) przekazywane przez obiekt `Push Constants`.
  * Shader fragmentów (`shaders/shader.frag`): oblicza kolor na podstawie atrybutów wierzchołków oraz nakłada proste oświetlenie kierunkowe oparte na normalnych.
* **Format Wierzchołka (`Vertex`)**:
  * Pozycja: `glm::vec3` (powiązana z `location = 0` w shaderze).
  * Kolor: `glm::vec3` (powiązana z `location = 1` w shaderze).
* **Push Constants**: Do przekazywania macierzy MVP bezpośrednio z CPU do GPU w czasie rzeczywistym bez narzutu na tworzenie Descriptor Setów (macierz pobiera dane z klasy [[api/Time|Time]]).
* **Multisampling & Depth Stencil**: Włączony bufor głębokości (Depth Buffer) o formacie `VK_FORMAT_D32_SFLOAT`, zapobiegający błędnemu nakładaniu się ścian voxelowych.

---

> [!NOTE]
> Synchronizacja klatek realizowana jest za pomocą technologii podwójnego buforowania (`MAX_FRAMES_IN_FLIGHT = 2`). Używane są dwa zestawy płotków (Fences) oraz semaforów, co pozwala procesorowi na przygotowywanie klatki `N+1`, podczas gdy procesor graficzny kończy rysowanie klatki `N`.
