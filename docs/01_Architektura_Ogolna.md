# 🎮 Architektura Ogólna Silnika

Wszystkie komponenty silnika są zdefiniowane i zaimplementowane w przestrzeni nazw **`voxl`**. W tym artykule opisano architekturę silnika **[[api/VoxelEngine|VoxelEngine]]**, cykl życia aplikacji, przebieg pętli głównej (Game Loop) oraz strukturę wejścia i czasu.

---

## 🏗️ Diagram Architektury (Kluczowe Komponenty)

Silnik jest zaprojektowany z wyraźnym podziałem odpowiedzialności. Główną klasą koordynującą jest [[api/VoxelEngine|VoxelEngine]]. Poniższy diagram przedstawia relacje między komponentami w przestrzeni `voxl`:

```mermaid
classDiagram
    class VoxelEngine {
        -unique_ptr~Window~ m_window
        -unique_ptr~Input~ m_input
        -ActionManager m_actionManager
        -unique_ptr~Camera~ m_camera
        -unique_ptr~World~ m_world
        -VulkanContext m_vulkanContext
        +run()
        -mainLoop()
        -initVulkan()
        -cleanup()
    }
    class Window {
        -GLFWwindow* m_window
        +pollEvents()
        +getGLFWwindow() GLFWwindow*
    }
    class Input {
        <<interface>>
        +isKeyPressed(KeyCode) bool
        +isMouseButtonPressed(MouseCode) bool
    }
    class GLFWInput {
        +isKeyPressed(KeyCode) bool
    }
    class ActionManager {
        -unordered_map~InputAction, vector~InputBinding~ ~ m_actionMap
        +bindAction(action, binding)
        +isActionPressed(action) bool
    }
    class Camera {
        -const ActionManager& m_actionManager
        -vec3 m_position
        -mat4 m_viewMatrix
        +update(deltaTime)
        +getViewMatrix() mat4
    }
    class World {
        -unordered_map~ChunkCoord, unique_ptr~Chunk~ ~ m_chunkMap
        -unique_ptr~ThreadPool~ m_threadPool
        +update(cameraPos, cameraFront, deltaTime)
        +processPlayerInteraction()
    }
    class VulkanContext {
        -VkDevice m_device
        -unique_ptr~MegaBuffer~ m_megaVertexBuffer
        -unique_ptr~MegaBuffer~ m_megaIndexBuffer
        +drawFrame(viewMatrix, chunks)
    }
    class Time {
        <<static>>
        +init()
        +tick()
        +getDeltaTime() float
        +getTime() float
    }
    class ThreadPool {
        -vector~thread~ m_workers
        +enqueue(f)
    }

    VoxelEngine --> Window : Posiada i zarządza cyklem życia
    VoxelEngine --> Input : Korzysta z wejścia
    VoxelEngine --> ActionManager : Inicjalizuje i konfiguruje
    VoxelEngine --> Camera : Posiada (pozycja gracza)
    VoxelEngine --> World : Zarządza stanem wokselowym
    VoxelEngine --> VulkanContext : Posiada kontekst graficzny
    VoxelEngine ..> Time : Inicjalizuje i odpytuje tick
    GLFWInput ..|> Input : Implementuje
    Camera --> ActionManager : Odpytuje stany akcji ruchowych
    World --> VulkanContext : Referencja do alokacji buforów
    World --> Chunk : Zawiera i zarządza
    World --> ThreadPool : Zleca zadania w tle
```
---

## 🔄 Cykl Życia Silnika i Pętla Główna (Game Loop)

Cykl życia silnika jest zarządzany przez metodę `[[api/VoxelEngine|VoxelEngine]]::run()`:
1. **Inicjalizacja**: Inicjalizowane są globalne punkty czasowe za pomocą `[[api/Time|Time]]::init()`, tworzone są obiekty `[[api/Window|Window]]`, `[[api/Input|Input]]` (GLFWInput), `[[api/Camera|Camera]]` oraz ładowany jest poprzedni stan gracza (`loadPlayerState`).
2. **Inicjalizacja Vulkan**: Wywoływana jest metoda `[[api/VulkanContext|VulkanContext]]::init()`, a następnie inicjalizowany jest obiekt `[[api/World|World]]`.
3. **Pętla Główna**: Metoda `[[api/VoxelEngine|VoxelEngine]]::mainLoop()` działa do momentu zażądania zamknięcia okna.
4. **Czyszczenie**: Bezpieczny zapis stanu gracza, czekanie na zakończenie pracy GPU (`deviceWaitIdle`), resetowanie obiektów świata oraz sprzątanie zasobów Vulkan.

### Przebieg Klatki (Frame Loop)

Każde przejście pętli głównej (`mainLoop()`) wykonuje następujące operacje:

```mermaid
flowchart TD
    Start([Początek Klatki]) --> Time[Zaktualizuj czas gry za pomocą Time::tick]
    Time --> Poll[Window::pollEvents - przetwórz zdarzenia systemu operacyjnego]
    Poll --> WorldLoad{Czy zażądało zmiany świata?}
    
    WorldLoad -- Tak --> SaveCur[Zapisz stary świat i gracza]
    SaveCur --> LoadNew[Załaduj nowy świat i gracza]
    LoadNew --> LoopNext([Przejdź do następnej klatki])
    
    WorldLoad -- Nie --> InputCheck{Czy kursor myszy jest zablokowany?}
    
    InputCheck -- Tak (Gracz steruje) --> UpdateCam[Zaktualizuj pozycję kamery z Delta Time]
    UpdateCam --> PlayerInteract[Przetwórz interakcję gracza - niszczenie/stawianie voxelów]
    PlayerInteract --> UpdateWorld[World::update - asynchroniczne ładowanie/usuwanie chunków]
    
    InputCheck -- Nie (Tryb Menu) --> UpdateWorld
    
    UpdateWorld --> RecordUI[Przygotuj GUI - ImGui: profilery, wybór świata, odległość rysowania]
    RecordUI --> Draw[VulkanContext::drawFrame - narysuj chunki i ImGui]
    Draw --> LoopNext
```

### 🔄 Przepływ Asynchroniczny (Cykl Życia Świata i Chunków)

Poniższy diagram sekwencyjny przedstawia dokładny przepływ sterowania w kodzie źródłowym, operując na rzeczywistych sygnaturach i wywołaniach metod z klas silnika:

```mermaid
sequenceDiagram
    autonumber
    
    participant M as Wątek Główny (World)
    participant TP as Wątki Poboczne (ThreadPool)
    participant C as Chunk
    participant VC as VulkanContext / MegaBuffer
    participant GPU as Karta Graficzna (VRAM)
    
    Note over M,GPU: FAZA 1: DETEKCJA NOWEGO TERENU
    M->>M: World::update(cameraPos, cameraFront, deltaTime)
    M->>M: Iteracja po x,y,z (Render Distance)
    opt !m_chunkMap.contains(coord) && !m_chunkFutures.contains(coord)
        M->>TP: m_threadPool->enqueue(lambda)
        M->>M: Zapis do m_chunkFutures[coord]
    end
    
    Note over TP,GPU: FAZA 2: OBLICZENIA W TLE (Asynchronicznie)
    TP->>C: auto chunk = std::make_unique<Chunk>(...)
    TP->>C: chunk->load(filepath)
    opt Jeśli load() zwróci false
        TP->>C: chunk->generateTerrain()
    end
    TP->>C: chunk->buildMesh()
    
    Note over TP,GPU: FAZA 3: KONTAKT Z MEGA-BUFOREM
    C->>VC: m_megaVertexBuffer->allocate(size)
    VC-->>C: std::optional<BlockAllocation>
    C->>VC: m_megaIndexBuffer->allocate(size)
    VC-->>C: std::optional<BlockAllocation>
    C->>GPU: MegaBuffer::upload(alloc, std::span)
    Note right of GPU: GPU: Kopiowanie zmapowanej<br/>pamięci (std::memcpy)
    TP-->>M: Zakończenie lambdy (std::future = ready)
    
    Note over M,GPU: FAZA 4: INTEGRACJA I RYSOWANIE
    M->>M: World::update() (w kolejnej klatce)
    M->>M: Przenosi std::move z m_chunkFutures do m_chunkMap
    M->>M: m_activeChunks.push_back(chunk.get())
    
    M->>VC: VulkanContext::drawFrame(camera)
    VC->>VC: Frustum Culling na liście aktywnych chunków
    VC->>VC: std::ranges::copy(komendy pośrednie)
    VC->>GPU: vkCmdDrawIndexedIndirect(commandBuffer, ...)
    
    Note over M,GPU: FAZA 5: NISZCZENIE (Garbage Collection)
    M->>M: World::update()
    opt Chunk poza m_renderDistance
        M->>M: m_chunksToDelete.push_back({chunk, m_frameCount})
    end
    
    loop Oczyszczanie starych chunków
        opt m_frameCount - it->frameRemoved > 3
            M->>C: it = m_chunksToDelete.erase(it) (Wywołuje ~Chunk())
            C->>VC: m_megaVertexBuffer->free(m_vertexAllocation)
            C->>VC: m_megaIndexBuffer->free(m_indexAllocation)
        end
    end
```

#### Podsumowanie Mechanizmu Asynchronicznego
Zastąpienie języka opisowego realnymi funkcjami ukazuje architekturę wielowątkową silnika:
1. `World::update()` deleguje ciężką paczkę roboczą jako wyrażenie `lambda` do kolejki `m_threadPool->enqueue()`.
2. Lambda działa w tle, wywołując kolejno: `make_unique<Chunk>`, `load()`, (opcjonalnie `generateTerrain()`), a na koniec `buildMesh()`, które prosi `MegaBuffer` o pamięć.
3. Wątek główny nigdy nie czeka na dysk ani obliczenia generowania terenu. Płynnie odbiera gotowe pakiety z `m_chunkFutures`, wrzuca do `m_activeChunks` i podaje je jako argument do odfiltrowania (Frustum Culling) przed rysowaniem (`vkCmdDrawIndexedIndirect`).
4. Zwolnienie pamięci to operacja celowo opóźniona w czasie: przeniesienie do `m_chunksToDelete` i kasowanie za pomocą `erase(it)` dopiero po 3 klatkach zapobiega usunięciu buforów, które GPU może wciąż przetwarzać w bieżącej ramce.

---


## 💾 System Zapisywania Stanu Gracza (Serialization)

Gracz posiada swoją pozycję oraz kąty obrotu kamery (Yaw i Pitch). Stan ten jest utrwalany w pliku binarnym `player.dat` w folderze zapisu konkretnego świata (np. `saves/world1/player.dat`).

### Metody zapisu i odczytu:

* **[[api/VoxelEngine|VoxelEngine]]`::savePlayerState()`**:
  * Zapisuje do pliku pozycję `glm::vec3`, yaw `float`, pitch `float`.
  * Plik jest zapisywany binarnie przy użyciu `std::ofstream`.
* **`[[api/VoxelEngine|VoxelEngine]]::loadPlayerState(worldName)`**:
  * Próbuje wczytać plik `saves/<worldName>/player.dat`.
  * Jeśli plik istnieje, aktualizuje pozycję kamery.
  * Jeśli plik nie istnieje (np. nowy świat), ustawia domyślne współrzędne spawnu: `glm::vec3(1.6f, 1.5f, 5.0f)` oraz obrót `-90.0f` (Yaw) i `-15.0f` (Pitch).

---

## 📁 Struktura Klas Pomocniczych
* **[[api/Window|Window]]**: Opakowanie wokół GLFW. Zarządza szerokością, wysokością, tworzeniem obiektu typu `GLFWwindow*` i niszczeniem okna w destruktorze.
* **[[api/Camera|Camera]]**: Implementuje kamerę typu Euler (Pitch, Yaw, Roll). Oblicza wektory `Front`, `Up` i `Right` na podstawie trygonometrii. Odpowiada za obliczanie macierzy widoku (View Matrix) za pomocą `glm::lookAt` oraz skalowanie ruchu przy użyciu [[api/Time|Time::getDeltaTime()]].
* **[[api/Frustum|Frustum]]**: Klasa wyodrębniająca 6 płaszczyzn bryły widoku ([[api/Frustum|frustum]]) na podstawie macierzy widoku-projekcji. Używana do testowania kolizji z AABB [[api/Chunk|chunków]] (Bounding Box) w celu eliminacji niewidocznych obiektów przed wysłaniem ich do karty graficznej ([[algorithms/Frustum_Culling|culling]]). Więcej informacji znajdziesz w sekcji **[[05_Optymalizacje_i_Wydajnosc]]**.
* **[[api/Time|Time]]**: Statyczna klasa użytkowa, która mierzy Delta Time oraz czas całkowity silnika.
* **ThreadPool**: (Opisana w [[api/World|World]]) Pula wątków roboczych typu MPMC (Multi-Producer Multi-Consumer) zarządzająca asynchronicznymi zadaniami generowania terenu i budowania siatek.

---

> [!NOTE]
> Wszystkie krytyczne błędy podczas cyklu życia silnika są przechwytywane w funkcji `main` ([main.cpp](../../src/main.cpp)), a informacja o nich wypisywana jest na standardowy strumień błędów. Zapewnia to bezpieczne wyjście bez pozostawiania "wiszących" procesów w tle.
