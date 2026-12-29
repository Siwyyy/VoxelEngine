# Klasa ImGuiLayer

Klasa **`ImGuiLayer`** enkapsuluje inicjalizację, renderowanie i zamykanie biblioteki **Dear ImGui** w trybie **Vulkan 1.3 Dynamic Rendering** (bez klasycznego `VkRenderPass`). Pozwala [[api/renderer/Renderer|Rendererowi]] nakładać okna diagnostyczne, ekrany ładowania/zapisu oraz celownik bezpośrednio na obraz swapchaina wewnątrz passa `HDRPostProcessAndImGui`.

* **Nagłówek:** [ImGuiLayer.h](../../../src/renderer/ImGuiLayer.h)
* **Implementacja:** [ImGuiLayer.cpp](../../../src/renderer/ImGuiLayer.cpp)
* **Definicja paneli UI:** [VoxelEngine.cpp](../../../src/core/VoxelEngine.cpp)

---

## 🏗️ Definicja Klasy i Struktury Konfiguracyjnej (`ImGuiLayer.h`)

```cpp
namespace voxl
{
    struct ImGuiInitInfo
    {
        GLFWwindow* window           = nullptr;
        VkInstance instance          = VK_NULL_HANDLE;
        VkPhysicalDevice physDevice  = VK_NULL_HANDLE;
        VkDevice device              = VK_NULL_HANDLE;
        uint32_t graphicsQueueFamily = 0u;
        VkQueue graphicsQueue        = VK_NULL_HANDLE;
        uint32_t minImageCount       = 2u;
        uint32_t imageCount          = 2u;
        VkFormat colorFormat         = VK_FORMAT_B8G8R8A8_SRGB;
        VkFormat depthFormat         = VK_FORMAT_UNDEFINED;
    };

    class ImGuiLayer
    {
    public:
        ImGuiLayer() = default;
        ~ImGuiLayer();

        ImGuiLayer(const ImGuiLayer&)            = delete;
        ImGuiLayer& operator=(const ImGuiLayer&) = delete;

        void init(const ImGuiInitInfo& info);
        void render(VkCommandBuffer commandBuffer) const;
        void cleanup();

        [[nodiscard]] bool isInitialized() const { return m_initialized; }

    private:
        bool m_initialized = false;
    };
} // namespace voxl
```

---

## ⚙️ Szczegóły Implementacji (`ImGuiLayer.cpp`)

* **`init(const ImGuiInitInfo& info)`:**
  * Chroniona przed podwójną inicjalizacją (`if (m_initialized) return;`).
  * Wywołuje `IMGUI_CHECKVERSION()`, `ImGui::CreateContext()`, ustawia ciemny motyw `ImGui::StyleColorsDark()` oraz podpina backend GLFW (`ImGui_ImplGlfw_InitForVulkan(info.window, true)` z instalacją callbacków).
  * Konfiguruje `ImGui_ImplVulkan_InitInfo` z:
    * `DescriptorPoolSize = 1000u` (pula deskryptorów zarządzana automatycznie przez backend ImGui),
    * `UseDynamicRendering = true`,
    * `PipelineInfoMain` z `MSAASamples = VK_SAMPLE_COUNT_1_BIT` i strukturą `VkPipelineRenderingCreateInfo` dopasowaną do formatu swapchaina (`colorFormat`, `depthFormat = VK_FORMAT_UNDEFINED`).
* **`render(VkCommandBuffer commandBuffer) const`:**
  * Wywołuje `ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer)` wewnątrz aktywnego bloku `vkCmdBeginRendering` w passie `HDRPostProcessAndImGui` (natychmiast po [[api/renderer/passes/PostProcessPass|PostProcessPass]]).
* **`cleanup()` i `~ImGuiLayer()`:**
  * Zamyka kolejno `ImGui_ImplVulkan_Shutdown()`, `ImGui_ImplGlfw_Shutdown()` oraz `ImGui::DestroyContext()`. Wywoływane jawnie na początku `Renderer::cleanup()` przed `deviceWaitIdle()`, a także zabezpieczone destruktorem (idempotentne dzięki `m_initialized`).

---

## 🖼️ Panele Interfejsu Budowane w `VoxelEngine`

`ImGuiLayer` odpowiada wyłącznie za backend Vulkan/GLFW — logika budowania okien (`ImGui::NewFrame()` ... `ImGui::Render()`) znajduje się w [VoxelEngine.cpp](../../../src/core/VoxelEngine.cpp). Przełączanie kursora klawiszem `Tab` modyfikuje flagę `ImGuiConfigFlags_NoMouse`, aby ruch myszy w trybie kamery FPS nie wchodził w interakcję z oknami UI.

Renderowane elementy UI:
1. **`Debug Info`** — statystyki świata (nazwa, rozmiar na dysku w MB), współrzędne kamery, FPS, suwaki `Render Distance` i `RAM Limit (GB)`, liczniki chunków (`Active`, `Drawn`, `Queued`, `Pending Deletion`) oraz geometrii (`Total Quads`, `Vertices`, `Indices`).
2. **`World Selection`** — przyciski wczytywania istniejących światów z katalogu `saves/` oraz pole tekstowe tworzenia/ładowania nowego świata.
3. **`Performance Profiler`** — uśrednione czasy klatki CPU i GPU (`VkQueryPool`) oraz 300-próbkowe wykresy `PlotLines`.
4. **`Lighting & Atmosphere`** — edycja wszystkich parametrów [[api/renderer/RenderSettings|RenderSettings]] (czas doby + presety Dawn/Noon/Sunset/Night, atmosfera, mgła, HDR/ACES, RT Voxel GI, GPU Distance Culling, przycisk `Reset Defaults`).
5. **Celownik (Crosshair)** — rysowany na `ImGui::GetBackgroundDrawList()` w centrum ekranu (dwie białe linie o długości `16 px` i grubości `2 px`).
6. **Ekrany pełnoekranowe** — `Loading Screen` (`"Loading World..."`) przy zmianie świata oraz `Saving Screen` (`"Saving World, please wait..."`) podczas zamykania aplikacji.

---

## 🔗 Powiązania w Skarbcu

* [[api/renderer/Renderer|Renderer]] — właściciel instancji `m_imguiLayer`; wywołuje `init()`, `render()` w `HDRPostProcessAndImGui` oraz `cleanup()`.
* [[api/renderer/passes/PostProcessPass|PostProcessPass]] — poprzedza `ImGuiLayer::render()` w tym samym passie Dynamic Rendering.
* [[api/core/VoxelEngine|VoxelEngine]] — definiuje zawartość okien ImGui i synchronizuje tryb kursora (`Tab`).
* [[api/renderer/RenderSettings|RenderSettings]] — struktura podpięta pod suwaki w panelu *Lighting & Atmosphere*.
* [[architecture/Optymalizacje_i_Wydajnosc|Optymalizacje i Wydajność]]
