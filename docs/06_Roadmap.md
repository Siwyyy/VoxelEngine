# 📝 Roadmap

Oto lista potencjalnych funkcjonalności, ulepszeń i optymalizacji, które można zaimplementować w silniku **VoxelEngine** w ramach dalszego rozwoju.

---

## 🎮 1. Fizyka i Poruszanie się
Urealnienie zachowania gracza w świecie voxelowym.
- [ ] **Grawitacja i spadanie**: Dodanie stałego przyspieszenia w dół działającego na gracza, gdy nie jest w trybie niszczenia/budowania.
- [ ] **Kolizje z voxelami**: Wykrywanie kolizji typu AABB (pudełko kolizyjne gracza z blokami) uniemożliwiające przechodzenie przez ściany i ziemię.
- [ ] **Chodzenie i skakanie**: Dodanie obsługi spacji do skoku, gdy gracz dotyka ziemi, oraz ograniczenie lotu kamery (klawisz przełączający tryb latania Spectator vs tryb chodzenia).
- [ ] **Ślizganie i tarcie**: Różne zachowanie w zależności od podłoża (np. lód).

---

## 🎨 2. Ulepszenia Graficzne i Wizualne
Poprawa estetyki renderowania voxelowego świata.
- [ ] **Wokselowe Ambient Occlusion (AO)**: Cieniowanie styków i narożników bloków (przyciemnianie wierzchołków na podstawie obecności sąsiednich voxeli podczas budowania siatki). Nadaje silnikowi głębię 3D.
- [ ] **Dynamiczne oświetlenie**: W pełni dynamiczne źródła światła (np. punktowe/reflektorowe światło przy pochodniach lub graczu) o płynnym zanikaniu intensywności, niezależne od siatki bloków.
- [ ] **Cykl dnia i nocy**: Dynamiczna zmiana koloru tła nieba (clear color) oraz kierunku i barwy światła słonecznego na podstawie czasu systemowego.

---

## 🛠️ 3. Rozgrywka i Edycja Świata
Wzbogacenie interakcji ze światem gry.
- [ ] **Wybór bloków (Hotbar / Pasek wyboru)**:
  - Dodanie paska wyboru bloków w ImGui.
  - Wybór aktywnego bloku za pomocą cyfr `1-4` na klawiaturze.
- [ ] **Dynamiczna fizyka płynów**: W pełni dynamiczny algorytm symulujący naturalne przelewanie i zachowanie płynów (np. modelowanie objętościowe oparte na automatach komórkowych lub uproszczona fizyka cząsteczkowa), pozwalający na realistyczny przepływ wody i wyrównywanie poziomów.
- [ ] **Generator struktur (Drzewa, jaskinie)**:
  - Generowanie jaskiń przy użyciu szumu 3D Perlina/Simplex.
  - Dodawanie prostych struktur, takich jak drzewa (pień z drewna, liście) podczas generowania chunków.

---

## ⚙️ 4. Systemy Podsilnikowe i Optymalizacje
Usprawnienia pod maską.
- [ ] **Zapis ustawień do pliku**: Zapisywanie render distance, czułości myszy i innych opcji do pliku `config.json` lub `.ini`.
- [ ] **Occlusion Culling (GPU)**: Odrzucanie całych chunków, które są całkowicie zasłonięte przez inne chunki znajdujące się bliżej kamery (np. za pomocą Hi-Z lub zapytań o zajętość pikseli).

---

## 🚀 5. Modernizacja Kodu (C++20 / C++23)
Stopniowe wprowadzanie nowoczesnych standardów języka w celu poprawy bezpieczeństwa, czytelności i wydajności.

### 📦 Core, Input i Utils
- [x] **`std::expected` zamiast wyjątków w `FileSystem::readFile`**: Bezpieczniejsza, funkcyjna obsługa błędów odczytu plików bez narzutu wyjątków.
- [x] **Algorytmy `std::ranges` w statystykach i culling'u**: Użycie `std::ranges::fold_left` w `VoxelEngine.cpp` do liczenia średniego czasu klatki oraz `std::ranges::all_of` w `Frustum.cpp` zamiast klasycznych pętli.
- [x] **Mocno typowane klawisze (`std::to_underlying`)**: Zastąpienie makr `LAVA_KEY_...` w `KeyCodes.h` oraz `LAVA_MOUSE_...` w `MouseButtonCodes.h` przez `enum class KeyCode : int32_t` i `enum class MouseButton : int32_t`, z rzutowaniem przez `std::to_underlying`.
- [x] **Wątki z `std::move_only_function`**: Zastąpienie `std::function` w kolejce `ThreadPool::m_tasks` na rzecz `std::move_only_function`, co eliminuje potrzebę alokacji przez `std::make_shared` w `enqueue()`.

### 🌍 World (Świat)
- [x] **Płaskie tablice z widokiem `std::mdspan`**: Zastąpienie zagnieżdżonych tablic C-style w klasie `Chunk` (`Block m_blocks[32][32][32]`) spłaszczonym `std::array<Block, CHUNK_SIZE * CHUNK_SIZE * CHUNK_SIZE>` z widokiem `std::mdspan` i wielowymiarowym operatorem `[]` z C++23.
- [x] **Eliminacja zagnieżdżonych pętli (`std::views::cartesian_product`)**: Skrócenie generowania chunków w `Chunk::generateTerrain()` przy użyciu potoków ranges.
- [x] **Formatowanie ścieżek i logów (`std::format` / `std::print`)**: Zastąpienie wolnego `std::stringstream` oraz klasycznego `std::cout`/`std::cerr` przez `std::format` i C++23-standardowe `std::print`/`std::println`.

### 🎨 Renderer & Vulkan
- [x] **Zastąpienie par wskaźnik + rozmiar przez `std::span`**: Zabezpieczenie operacji kopiowania buforów w `MegaBuffer` poprzez templatyzowane `upload` przyjmujące `std::span<const T>`.
- [x] **Potoki `std::ranges` w generowaniu komend rysowania**: Zastąpienie tradycyjnej pętli generującej komendy pośrednie rysowania (`VkDrawIndexedIndirectCommand`) w `VulkanContext::drawFrame` potokiem z `std::views::filter` i `std::views::transform`, kopiującym dane bezpośrednio do zmapowanej pamięci za pomocą `std::ranges::copy`.
- [x] **Monadyczny `std::optional` w alokacji**: Zmiana typu zwracanego przez `MegaBuffer::allocate` na `std::optional<BlockAllocation>` i wykorzystanie operacji łańcuchowych takich jak `and_then` lub `or_else`.
- [x] **Optymalizacja `std::vector` na `std::array` w Vertex**: Zmiana typu zwracanego z `Vertex::getAttributeDescriptions()` na `std::array<VkVertexInputAttributeDescription, 2>`, eliminująca dynamiczną alokację wektora.

## 🏗️ 6. Architektura RHI (Render Hardware Interface)
Przebudowa obecnego, monolitycznego renderera (`VulkanContext`) na nowoczesną, w pełni modularną warstwę abstrakcji GPU (RHI). Architektura projektowana jest pod ekstremalne wymagania silników wokselowych (Bindless, GPU-Driven Culling, wielowątkowość).

### 📋 Etapy wdrożenia nowej architektury
- [x] **Faza 1: Typy bazowe i wirtualizacja zasobów**: Wprowadzenie struktury błędów `Result`, bezpiecznych uchwytów (Strongly Typed Handles z problemem ABA) oraz wirtualnych stert pamięci (Memory Heaps). 🔗 **[C++ Tutorial](file:///c:/dev/repos/VoxelEngine/docs/rhi_implementation/phase_1_base_types.md)**
- [x] **Faza 2: Hierarchia Command List i WSI**: Wdrożenie bezpiecznych kolejek sprzętowych (`ITransfer`, `ICompute`, `IGraphics`) oraz obsługi cyklu życia Swapchaina z uwzględnieniem statusów błędów (`Occluded`, `OutOfDate`). 🔗 **[C++ Tutorial](file:///c:/dev/repos/VoxelEngine/docs/rhi_implementation/phase_2_command_lists_wsi.md)**
- [x] **Faza 3: Hardware Synchronization**: Zastąpienie starych semaforów binarnych nowoczesnymi `Timeline Semaphores` oraz wdrożenie przesyłania pamięci między kolejkami (Queue Ownership Transfers). 🔗 **[C++ Tutorial](file:///c:/dev/repos/VoxelEngine/docs/rhi_implementation/phase_3_sync.md)**
- [x] **Faza 4: Render Graph i PSOs**: Implementacja kompilacji asynchronicznych potoków (`FuturePipelineHandle`) oraz wdrożenie zautomatyzowanego Grafu Renderowania (`compile` & `execute`). 🔗 **[C++ Tutorial](file:///c:/dev/repos/VoxelEngine/docs/rhi_implementation/phase_4_render_graph.md)**
- [x] **Faza 5: GPU-Driven Rendering i Bindless**: Przejście na `drawIndexedIndirectCount` pod Compute Culling na GPU oraz wdrożenie globalnej sterty deskryptorów (Bindless). 🔗 **[C++ Tutorial](file:///c:/dev/repos/VoxelEngine/docs/rhi_implementation/phase_5_gpu_driven.md)**
- [x] **Faza 6: Voxel Global Illumination (Ray Tracing)**: Implementacja `IRayTracingCommandList` do budowy struktur akceleracyjnych i strzelania promieniami dla fotorealistycznego oświetlenia wokseli. 🔗 **[C++ Tutorial](file:///c:/dev/repos/VoxelEngine/docs/rhi_implementation/phase_6_ray_tracing.md)**

### 📐 Ostateczny Schemat Architektoniczny
Poniższy diagram prezentuje docelowy układ klas (Master Plan), do którego dążymy w ramach wyżej wymienionych faz refaktoryzacji.

🔗 **[Pełny i szczegółowy plan wdrożenia (Implementation Plan)](file:///C:/Users/mikos/.gemini/antigravity/brain/bbb72c3a-947e-4d71-9549-92662d1af333/implementation_plan.md)**

```mermaid
classDiagram
    %% --- Podstawy Typów i Swapchain Status ---
    class Result~T~ {
        <<struct>>
        +T value
        +RHIError error
    }
    
    class SwapchainStatus {
        <<enum>>
        Optimal
        Suboptimal
        OutOfDate
        Occluded
    }

    class PhysicalAdapterInfo {
        <<struct>>
        +string name
        +uint32_t deviceMask
    }

    class DeviceLimits {
        <<struct>>
        +uint32_t minUniformBufferOffsetAlignment
        +uint32_t minStorageBufferOffsetAlignment
    }

    %% --- Silnie typowane uchwyty ---
    class StronglyTypedHandles {
        <<struct>>
        +BufferHandle
        +TextureHandle
        +MemoryHeapHandle
        +SwapchainHandle
        +FuturePipelineHandle
        +TimelineSemaphoreHandle
        +AccelerationStructureHandle
    }

    %% --- Główne Interfejsy RHI ---
    class IRHI {
        <<interface>>
        +init() void
        +shutdown() void
        +waitIdle() void
        
        %% Explicit Multi-GPU (mGPU)
        +enumerateAdapters() PhysicalAdapterInfo[]
        +createDevice(PhysicalAdapterInfo[]) IDevice*
        
        %% Swapchain & WSI
        +createSwapchain(windowHandle) Result~SwapchainHandle~
        +resizeSwapchain(SwapchainHandle, width, height) void
        
        %% Ramka i Bezpieczne Przerywanie (Occlusion/Minimization)
        +beginFrame() FrameSyncInfo
        +getBackbuffer(SwapchainHandle) Result~TextureHandle, SwapchainStatus~
        +endFrame() void
        +present(SwapchainHandle, TimelineSemaphoreHandle wait, uint64_t waitVal, uint32_t imageIndex) Result~void, SwapchainStatus~
        
        +loadPipelineCache(void* data, size) void
    }

    class IDevice {
        <<interface>>
        +getDeviceLimits() DeviceLimits
        
        %% Memory & Aliasing (NodeMask dla mGPU)
        +allocateMemoryHeap(size, memoryType, nodeMask) Result~MemoryHeapHandle~
        +mapHeap(MemoryHeapHandle) void*
        +unmapHeap(MemoryHeapHandle) void
        +createPlacedBuffer(BufferDesc, MemoryHeapHandle, offset) Result~BufferHandle~
        +createPlacedTexture(TextureDesc, MemoryHeapHandle, offset) Result~TextureHandle~
        
        %% Ray Tracing (Voxel Global Illumination)
        +createAccelerationStructure(ASDesc) Result~AccelerationStructureHandle~
        
        %% Async Pipelines
        +createGraphicsPipelineAsync(GraphicsDesc) FuturePipelineHandle
        +createRayTracingPipelineAsync(RTDesc) FuturePipelineHandle
        +resolvePipeline(FuturePipelineHandle) Result~PipelineHandle~
        
        %% Global Bindless
        +initGlobalBindlessHeap(maxDescriptors) void
        
        %% Synchronizacja (Timeline)
        +createTimelineSemaphore(initialValue) TimelineSemaphoreHandle
        +waitTimelineSemaphore(TimelineSemaphoreHandle, value, timeout) void
        +signalTimelineSemaphore(TimelineSemaphoreHandle, value) void
        
        %% Commands
        +getGraphicsCommandList() IGraphicsCommandList*
        +getComputeCommandList() IComputeCommandList*
        +getTransferCommandList() ITransferCommandList*
        +getRayTracingCommandList() IRayTracingCommandList*
        +submitCommandLists(QueueType, ICommandList**, count, waitSem, waitVal, signalSem, signalVal) void
    }

    %% --- Render Graph ---
    class RenderGraph {
        +createTransientTexture(TextureDesc) TextureHandle
        +addPass(PassName, callback)
        +compile() void
        +execute(IDevice*, FrameContext) void
    }

    %% --- Command Lists ---
    class ICommandList {
        <<interface>>
        +begin() void
        +end() void
        +queueOwnershipTransfer(ResourceHandle, QueueType src, QueueType dst) void
        
        %% Diagnostyka Crashy (Aftermath / Radeon GPU Detective)
        +insertBreadcrumb(string markerName) void
    }
    
    class ITransferCommandList {
        <<interface>>
        +copyBuffer(BufferHandle src, dst, size) void
    }
    
    class IComputeCommandList {
        <<interface>>
        +bindGlobalDescriptorHeap() void
        +pushConstants(...) void
        +dispatchCompute(groupX, groupY, groupZ) void
        +dispatchComputeIndirect(BufferHandle argsBuffer, offset) void
    }

    class IRayTracingCommandList {
        <<interface>>
        %% Dedykowana podklasa pod budowe struktur i strzelanie promieniami
        +buildAccelerationStructure(ASDesc, ScratchBufferHandle) void
        +traceRays(width, height, depth, ShaderBindingTable) void
    }
    
    class IGraphicsCommandList {
        <<interface>>
        +beginRendering(...) void
        +endRendering() void
        +setViewport(...) void
        +setScissor(...) void
        +drawIndexedIndirectCount(...) void
    }

    %% --- Implementacja Vulkan (Ukryta wewnątrz modułu RHI) ---

    class VulkanDevice {
        -VkDevice m_device
        -VmaAllocator m_allocator
        -DeletionQueue m_deletionQueues[MAX_FRAMES]
        -ThreadLocalPools m_threadPools
        +getGraphicsCommandList() IGraphicsCommandList*
    }

    class VulkanRHI {
        -VkInstance m_instance
        -vector~PhysicalAdapterInfo~ m_adapters
        +getDevice() IDevice*
        +beginFrame() FrameSyncInfo
    }

    class VulkanCommandList {
        -VkCommandBuffer m_cmd
        +begin() void
        +end() void
        +drawIndexedIndirectCount(...) void
        +dispatchCompute(...) void
    }

    %% --- Kod Wysokiego Poziomu (Logika Silnika) ---

    class WorldRenderer {
        -IDevice* m_device
        -BufferHandle m_megaVertexBuffer
        -BufferHandle m_indirectDrawBuffer
        -BufferHandle m_lightDataDynamic
        -PipelineHandle m_cullingComputePipeline
        +init(IDevice* device)
        +dispatchGPUCulling(IComputeCommandList* cmd)
        +render(IGraphicsCommandList* cmd)
    }

    %% --- Relacje ---
    ICommandList <|-- ITransferCommandList
    ITransferCommandList <|-- IComputeCommandList
    IComputeCommandList <|-- IGraphicsCommandList
    IComputeCommandList <|-- IRayTracingCommandList

    IRHI <|-- VulkanRHI : implementuje
    IDevice <|-- VulkanDevice : implementuje
    IGraphicsCommandList <|-- VulkanCommandList : implementuje
    IRayTracingCommandList <|-- VulkanCommandList : implementuje

    IRHI --> IDevice : weryfikuje mGPU
    IDevice --> ICommandList : tworzy specjalizowane listy
    RenderGraph --> IDevice : odpytuje limity i bariery
    
    WorldRenderer --> IDevice : alokuje VRAM
    WorldRenderer --> RenderGraph : dodaje passy renderowania
```
