# Klasa PostProcessPass

Klasa **`PostProcessPass`** realizuje pełnoekranowy etap przetwarzania końcowego (**HDR → SDR**), wykonywany w passie `HDRPostProcessAndImGui` tuż przed nałożeniem interfejsu [[api/renderer/ImGuiLayer|ImGuiLayer]]. Próbkuje tymczasową teksturę HDR `SceneHDRColor` (`VK_FORMAT_R16G16B16A16_SFLOAT`), nakłada miękki bloom, ekspozycję, filmowe mapowanie tonalne **ACES Filmic**, korekcję koloru (nasycenie i kontrast) oraz winietę.

* **Nagłówek:** [PostProcessPass.h](../../../../src/renderer/passes/PostProcessPass.h)
* **Implementacja:** [PostProcessPass.cpp](../../../../src/renderer/passes/PostProcessPass.cpp)
* **Shadery:** [postprocess.vert](../../../../shaders/postprocess.vert), [postprocess.frag](../../../../shaders/postprocess.frag)

---

## 🏗️ Interfejs Publiczny (`PostProcessPass.h`)

```cpp
namespace voxl
{
    class PostProcessPass
    {
    public:
        static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;

        PostProcessPass()  = default;
        ~PostProcessPass() = default;

        PostProcessPass(const PostProcessPass&)            = delete;
        PostProcessPass& operator=(const PostProcessPass&) = delete;

        void init(rhi::VulkanDevice* device, rhi::AsyncPipelineManager* pipelineManager, VkFormat swapchainFormat);
        void cleanup();

        void record(rhi::VulkanCommandList& cmd,
                    uint32_t frameIndex,
                    VkImageView hdrSceneView,
                    VkExtent2D extent,
                    const RenderSettings& settings);
    };
} // namespace voxl
```

---

## 📦 Push Constants (`PostProcessPushConstants`, 48 B)

Wszystkie parametry z [[api/renderer/RenderSettings|RenderSettings]] trafiają do [postprocess.frag](../../../../shaders/postprocess.frag) w jednym 48-bajtowym bloku `PushConstants` (`VK_SHADER_STAGE_FRAGMENT_BIT`):

| Pole | Typ | Opis |
| :--- | :--- | :--- |
| `invResolution` | `glm::vec2` | `1.0f / width`, `1.0f / height` (rozmiar teksela dla próbkowania bloomu) |
| `exposure` | `float` | Mnożnik ekspozycji liniowej przed tone mappingiem |
| `saturation` | `float` | Nasycenie wokół luminancji Rec.709 |
| `contrast` | `float` | Kontrast wokół liniowej szarości `0.18` |
| `bloomStrength` | `float` | Siła mieszania poświaty HDR (pomijana przy `<= 0.001`) |
| `bloomThreshold` | `float` | Próg luminancji ekstrakcji bloomu (z krzywą `softKnee = 0.25`) |
| `vignetteStrength` | `float` | Siła przyciemnienia narożników ekranu (pomijana przy `<= 0.001`) |
| `enableToneMap` | `uint32_t` | `1` = ACES Filmic Tone Mapping, `0` = proste przycięcie `clamp(0, 1)` |
| `padding0..2` | `3 × uint32_t` | Wyrównanie do 16 bajtów (`sizeof == 48`) |

---

## ⚙️ Konfiguracja Potoku i Przebieg Wykonania

### Inicjalizacja (`init`)
1. Tworzy liniowy sampler `m_hdrSampler` (`VK_FILTER_LINEAR`, `CLAMP_TO_EDGE`, `minLod = maxLod = 0`).
2. Tworzy `DescriptorSetLayout` z pojedynczym bindingiem (`binding = 0`, `VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER`, `FRAGMENT_BIT`) oraz pulę i zestawy deskryptorów dla `MAX_FRAMES_IN_FLIGHT = 2`.
3. Zleca asynchroniczną kompilację `HDRPostProcessPipeline` przez [[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]]:
   * Shadery: `shaders/postprocess.vert.spv` + `shaders/postprocess.frag.spv`.
   * Brak wejścia wierzchołkowego (bezbuforowy pełnoekranowy trójkąt `cmd.draw(3, 1, 0, 0)`).
   * `cullMode = VK_CULL_MODE_NONE`, test i zapis głębokości wyłączone (`depthAttachmentFormat = VK_FORMAT_UNDEFINED`), blend wyłączony.
   * Format wyjściowy: `swapchainFormat` (zwykle `VK_FORMAT_B8G8R8A8_SRGB`, sprzętowa konwersja linear → sRGB przy zapisie).

### Nagrywanie Klatki (`record`)
1. Rozwiązuje uchwyt `m_pipelineHandle` z `AsyncPipelineManager` (`tryGetPipeline()` z jednorazowym fallbackiem do `resolvePipeline()`).
2. Aktualizuje descriptor set dla `frameIndex`, podpinając bieżący `hdrSceneView` (pobrany z [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] dla tymczasowego zasobu `SceneHDRColor` w layoutcie `VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL`).
3. Wiąże potok i descriptor set, ustawia dynamiczny viewport/scissor, przekazuje `PostProcessPushConstants` i wywołuje `cmd.draw(3u, 1u, 0u, 0u)`.

```mermaid
flowchart LR
    HDR["SceneHDRColor (R16G16B16A16_SFLOAT)"] --> Bloom["17-probkowy Soft-Knee Bloom"]
    Bloom --> Exp["Ekspozycja (hdrColor * exposure)"]
    Exp --> ACES["ACES Filmic Tone Mapping"]
    ACES --> Grade["Nasycenie (Rec.709) + Kontrast (0.18)"]
    Grade --> Vig["Radialna Winieta"]
    Vig --> SDR["SwapchainBackbuffer (B8G8R8A8_SRGB)"]
```

---

## 🔗 Powiązania w Skarbcu

* [[api/renderer/Renderer|Renderer]] — wywołuje `init()`, `record()` (wewnątrz passa `HDRPostProcessAndImGui`) oraz `cleanup()`.
* [[api/renderer/RenderSettings|RenderSettings]] — dostarcza parametry ekspozycji, bloomu, nasycenia, kontrastu, winiety i przełącznik ACES.
* [[api/renderer/ImGuiLayer|ImGuiLayer]] — rysuje interfejs użytkownika bezpośrednio po `PostProcessPass::record()` w tym samym bloku `vkCmdBeginRendering`.
* [[api/renderer/Shaders|Shadery i Układ Wierzchołka]] — szczegóły matematyczne [postprocess.frag](../../../../shaders/postprocess.frag).
* [[rhi/03_RenderGraph_i_Aliasing|03. RenderGraph i Aliasing]] — zarządza przejściem layoutu `SceneHDRColor` (`COLOR_ATTACHMENT_OPTIMAL` → `SHADER_READ_ONLY_OPTIMAL`).
