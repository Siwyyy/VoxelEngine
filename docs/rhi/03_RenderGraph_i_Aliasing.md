# RenderGraph i Aliasing Pamięci Tymczasowej

**Powrót do:** [[rhi/01_Architektura_RHI_i_Typy_Bazowe|Architektura RHI]] | [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]]

`voxl::rhi::RenderGraph` to deklaratywny kompilator klatki renderowania zbudowany nad [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanDevice]], [[rhi/02_Pamiec_i_MemoryHeap|MemoryHeap]] i barierami **Vulkan 1.3 Synchronization2** (`vkCmdPipelineBarrier2`). Zamiast ręcznego wpisywania barier obrazów i buforów między passami, [[api/renderer/Renderer|Renderer]] oraz poszczególne passy deklarują wyłącznie zasoby i sposób ich użycia (odczyt/zapis, etap potoku, maska dostępu, layout), a `RenderGraph` automatycznie porządkuje passy, wycina nieużywaną pracę, aliasuje pamięć zasobów tymczasowych i generuje zgrupowane bariery.

**Pliki źródłowe:**
- [RenderGraph.h](../../src/renderer/RHI/RenderGraph.h)
- [RenderGraph.cpp](../../src/renderer/RHI/RenderGraph.cpp)

---

## 1. Model Danych i Deklaracja Passów

### Uchwyty i opis stanu zasobu

- Uchwyty grafu są indeksami typu `uint32_t`: `RGTextureHandle`, `RGBufferHandle`, `RGPassHandle` (wartość nieprawidłowa: `INVALID_RG_HANDLE = ~0u`).
- `ResourceState` opisuje stan zasobu w danym punkcie grafu:
  - `stageMask` (`VkPipelineStageFlags2`),
  - `accessMask` (`VkAccessFlags2`),
  - `layout` (`VkImageLayout`),
  - `queueFamilyIndex` (`uint32_t`, domyślnie `VK_QUEUE_FAMILY_IGNORED`).

### Zasoby zewnętrzne (*External*) vs tymczasowe (*Transient*)

1. **Zasoby zewnętrzne** — istnieją poza grafem (np. backbuffer swapchaina, bufor głębokości, bufory pośrednie [[api/renderer/passes/GpuCullingPass|GpuCullingPass]], tekstura GI z [[api/renderer/passes/VoxelGIPass|VoxelGIPass]]):
   - `importTexture(...)` (przeciążenia dla `TextureHandle` oraz surowego `VkImage` + `VkImageView`),
   - `importBuffer(...)` (przeciążenia dla `BufferHandle` oraz surowego `VkBuffer`),
   - przyjmują `initialState` oraz opcjonalny `std::optional<ResourceState> finalState` (np. przejście backbuffera do `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR` po zakończeniu ostatniego passa).
2. **Zasoby tymczasowe** — żyją wyłącznie przez czas jednej klatki (np. `SceneHDRColor` w formacie `R16G16B16A16_SFLOAT` w [[api/renderer/Renderer|Rendererze]]):
   - `createTransientTexture(name, TextureDesc)` — stan początkowy `STAGE_2_NONE`, `ACCESS_2_NONE`, `VK_IMAGE_LAYOUT_UNDEFINED`,
   - `createTransientBuffer(name, BufferDesc)` — stan początkowy `STAGE_2_NONE`, `ACCESS_2_NONE`.

### Płynny interfejs `RGPass`

`RenderGraph::addPass(const std::string& name)` zwraca referencję do `RGPass`, który wspiera łańcuchowanie wywołań (*fluent API*):
- `readTexture(tex, stage, access, layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED)`
- `writeTexture(tex, stage, access, layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED)`
- `readBuffer(buf, stage, access, queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED)`
- `writeBuffer(buf, stage, access, queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED)`
- `setSideEffect(bool sideEffect = true)` — oznacza pass jako korzeń grafu chroniony przed dead-pass cullingiem,
- `setExecute(std::function<void(VulkanCommandList&)> callback)` — lambda nagrywająca właściwe komendy GPU.

Jeżeli ten sam pass zgłosi jednocześnie odczyt i zapis tego samego zasobu, maski `stageMask` i `accessMask` są łączone bitowo (`|=`), a zapis ustawia `isWritten = true` oraz docelowy `layout`.

---

## 2. Sześć Etapów Kompilacji (`RenderGraph::compile()`)

```mermaid
flowchart TD
    Reset["reset(frameIndex): zwolnienie transientów slotu"] --> Declare["Deklaracja zasobów i addPass()"]
    Declare --> S1["1. validatePassUsages(): weryfikacja indeksów uchwytów"]
    S1 --> S2["2. buildAdjacencyLists(): krawędzie RAW, WAW, WAR"]
    S2 --> S3["3. topologicalSortAndCull(): algorytm Kahna + reverse-BFS"]
    S3 --> S4["4. calculateLifetimes(): przedziały [firstPass, lastPass]"]
    S4 --> S5["5. allocateTransientMemory(): pakowanie i aliasing w MemoryHeap"]
    S5 --> S6["6. generateSync2Barriers(): bariery per-pass, aliasingowe i finalState"]
    S6 --> Exec["execute(): grupowane vkCmdPipelineBarrier2 + callbacki"]
```

### Etap 1: Walidacja (`validatePassUsages`)
Sprawdza, czy wszystkie zadeklarowane uchwyty tekstur i buforów w `textureUsages` i `bufferUsages` każdego passa mieszczą się w tablicach `m_textures` i `m_buffers`. W przeciwnym razie zwraca `RHIError::InvalidHandle`.

### Etap 2: Graf Zależności (`buildAdjacencyLists`)
Dla każdej tekstury i bufora zbiera listy pisarzy (`writers`, rozpoznawane po `isWritten` lub masce zapisu w `isWriteAccess()`) i czytelników (`readers`), a następnie tworzy unikalne krawędzie skierowane:
- **WAW (Write-After-Write):** między kolejnymi pisarzami w kolejności deklaracji (`writers[i-1] -> writers[i]`),
- **RAW (Read-After-Write):** między ostatnim pisarzem przed czytelnikiem a czytelnikiem (`prevWriter -> reader`),
- **WAR (Write-After-Read):** między czytelnikiem a kolejnym pisarzem (`reader -> nextWriter`),
- **Przypadek brzegowy braku wcześniejszego pisarza:** dla zasobu zewnętrznego powstaje krawędź WAR (`reader -> nextWriter`, bo zasób ma ważne dane początkowe); dla zasobu tymczasowego — krawędź RAW (`nextWriter -> reader`, bo zasób musi zostać najpierw zapisany).

### Etap 3: Sortowanie Topologiczne i Dead-Pass Culling (`topologicalSortAndCull`)
1. **Algorytm Kahna z kopcem minimalnym** (`std::priority_queue<..., std::greater<>>`): zapewnia deterministyczne rozstrzyganie remisów w kolejności deklaracji passów. Jeśli liczba posortowanych passów jest mniejsza niż `m_passes.size()`, wykryto cykl w grafie DAG i `compile()` zwraca `RHIError::ValidationFailed`.
2. **Usuwanie martwych passów (reverse-BFS):** za korzenie (`alive = true`) uznawane są passy spełniające jeden z warunków:
   - `pass.hasSideEffects == true`,
   - pass zapisuje do zasobu **zewnętrznego** (`isExternal`).
   
   Następnie przejście BFS po odwróconych krawędziach `reverseAdj` oznacza wszystkich przechodnich producentów jako żywych. Finalna lista `m_sortedPasses` zachowuje porządek topologiczny, ale zawiera wyłącznie żywe passy.

### Etap 4: Czasy Życia Zasobów (`calculateLifetimes`)
Iteruje po `m_sortedPasses` (indeksy wykonania `execIdx = 0 .. N-1`) i dla każdego używanego zasobu wyznacza domknięty przedział aktywności `[firstPass, lastPass]` oraz flagę `isReferenced = true`. Nieużywane (lub wycięte) zasoby tymczasowe mają `isReferenced = false` i w ogóle nie otrzymują alokacji pamięci!

### Etap 5: Aliasing Pamięci Tymczasowej (`allocateTransientMemory`)
1. Dla każdego aktywnego zasobu tymczasowego tworzony jest chwilowy obiekt `VkImage` lub `VkBuffer`, aby odpytać sterownik przez `vkGetImageMemoryRequirements` / `vkGetBufferMemoryRequirements` o dokładny `size`, `alignment` i `memoryTypeBits`, po czym tymczasowy uchwyt jest od razu niszczony.
2. Zasoby są grupowane według klucza `HeapPoolKey { memoryType, isImage, memoryTypeBits }` (obrazy i bufory nigdy nie współdzielą tej samej sterty, zgodnie z wymogiem `bufferImageGranularity` Vulkana).
3. Wewnątrz każdej grupy zasoby są sortowane zachłannie: malejąco po `size`, potem malejąco po `alignment`, potem rosnąco po `firstPass`.
4. Dla każdego zasobu wyszukiwane są wszystkie już rozmieszczone zasoby o **nakładających się czasach życia** (`lifetimesOverlap`), ich zakresy bajtów `[start, end]` są sortowane, a nowy zasób otrzymuje najniższy możliwy, wyrównany `assignedOffset`, który nie koliduje z żadnym z nich.
5. Wymagany rozmiar sterty jest zaokrąglany w górę do `kHeapSizeGranularity = 65536u` (64 KiB). Sterta jest pobierana z per-frame cache'u `m_frameHeapPools[m_currentFrameSlot]` (albo realokowana przez `m_device->allocateMemoryHeap()`, jeśli potrzebny jest większy rozmiar).
6. Zasoby są tworzone jako **Placed Resources** (`createPlacedTexture` / `createPlacedBuffer` pod `entry.assignedOffset`), z bezpiecznym fallbackiem do dedykowanej alokacji `createTexture` / `createBuffer` w razie niepowodzenia bindowania.
7. Jeśli pod danym zakresem bajtów istniał wcześniej inny zasób (`other.lastPass < current.firstPass` i nakładające się zakresy bajtów), zasób otrzymuje flagę `hasAliasedOverlap = true`.

Statystyki efektywności aliasingu są udostępniane w czasie rzeczywistym przez `getTransientMemoryStats()` (`TransientMemoryStats`):
- `totalUnaliasedBytes` — suma surowych rozmiarów wszystkich aktywnych zasobów tymczasowych,
- `totalAliasedBytes` — faktycznie wymagana pamięć po aliasingu,
- `transientTextures`, `transientBuffers`, `heapCount`.

### Etap 6: Generowanie Barier Synchronization2 (`generateSync2Barriers`)
- **Stan początkowy zasobu:**
  - zasób zewnętrzny startuje z `initialState`,
  - zasób tymczasowy z `hasAliasedOverlap == true` startuje ze stanem **bariery aliasingowej**: `VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT`, `VK_ACCESS_2_MEMORY_WRITE_BIT`, `VK_IMAGE_LAYOUT_UNDEFINED`, aby zagwarantować widoczność zakończenia zapisów poprzedniego zasobu z tego samego obszaru pamięci,
  - zwykły zasób tymczasowy startuje ze stanem `STAGE_2_NONE` / `ACCESS_2_NONE`.
- **Optymalizacja kolejnych odczytów:** jeśli zasób jest czytany kolejno przez kilka passów w tym samym layoucie i tej samej rodzinie kolejki bez zapisu pomiędzy nimi, barierę pomija się, a flagi `stageMask`/`accessMask` są jedynie akumulowane.
- **Zapisywanie barier:** bariery trafiają do map `m_imageBarriersPerPass[passHandle]` oraz `m_bufferBarriersPerPass[passHandle]`, a dla zasobów zewnętrznych posiadających `finalState` generowane są bariery końcowe `m_finalImageBarriers` / `m_finalBufferBarriers`.

---

## 3. Wykonanie Grafu i Cykl Życia Klatek

Podczas `RenderGraph::execute(VulkanCommandList& cmdList)` (lub przeciążenia na surowym `VkCommandBuffer`):
1. Dla każdego passa w `m_sortedPasses`:
   - jeśli pass posiada bariery obrazów lub buforów, wszystkie są łączone w **jedno wywołanie** `vkCmdPipelineBarrier2(vkCmd, &depInfo)`,
   - wywoływany jest `pass.executeCallback(cmdList)`.
2. Po ostatnim passie — jeśli niepuste są `m_finalImageBarriers` lub `m_finalBufferBarriers` — emitowane jest końcowe `vkCmdPipelineBarrier2` (np. przejście backbuffera do `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR`).

### Podwójne buforowanie klatek (`MAX_FRAMES_IN_FLIGHT = 2`)

Stała `RenderGraph::MAX_FRAMES_IN_FLIGHT` jest sprawdzana przez `static_assert` względem `VulkanDevice::MAX_FRAMES_IN_FLIGHT` (`2u`).
- `reset(uint32_t frameIndex)` przełącza `m_currentFrameSlot = frameIndex % MAX_FRAMES_IN_FLIGHT` i wywołuje `destroyTransientResourcesForSlot(m_currentFrameSlot)` (niszczy uchwyty zasobów z tego slotu, gdy GPU już zakończyło poprzednią klatkę o tym samym indeksie, ale **zachowuje** zaalokowane sterty `MemoryHeap` w `m_frameHeapPools` do bezalokacyjnego ponownego użycia).
- `releaseTransientHeaps()` zwalnia wszystkie zasoby tymczasowe oraz wszystkie sterty ze wszystkich slotów (wywoływane np. przy zamykaniu [[api/renderer/Renderer|Renderera]] lub zmianie rozmiaru okna).

> [!NOTE] Uwaga o znacznikach profilowania
> Obecna implementacja `RenderGraph::execute()` nie otacza jeszcze automatycznie wywołań `pass.executeCallback` etykietami `vkCmdBeginDebugUtilsLabelEXT` / `vkCmdEndDebugUtilsLabelEXT` — to planowane usprawnienie opisane w [[planning/Roadmap|Roadmapie]].

---

## Zobacz również

- [[rhi/02_Pamiec_i_MemoryHeap|Pamięć GPU i MemoryHeap]]
- [[rhi/vulkan/03_Synchronizacja_i_Transfery|Backend Vulkan: Synchronizacja i Transfery]]
- [[architecture/Renderowanie_i_RHI|Renderowanie i RHI (przepływ passów w klatce)]]
- [[api/renderer/Renderer|API: Renderer]]
