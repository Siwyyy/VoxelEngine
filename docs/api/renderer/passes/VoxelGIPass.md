# Klasa VoxelGIPass

Klasa **`VoxelGIPass`** implementuje opcjonalny, sprzętowy pass **Ray Tracingu** (Vulkan KHR Ray Tracing), obliczający dokładne cienie kierunkowe od słońca/księżyca oraz 1-odbiciowe globalne oświetlenie i okluzję otoczenia (GI / AO) dla sceny wokselowej. Wykorzystuje bezkopiowe struktury **Triangle BLAS** budowane bezpośrednio na istniejącej geometrii w [[api/renderer/MegaBuffer|MegaBuffer]], leniwą przebudowę **TLAS** oraz deterministyczne próbkowanie pozbawione szumu czasowego.

* **Nagłówek:** [VoxelGIPass.h](../../../../src/renderer/passes/VoxelGIPass.h)
* **Implementacja:** [VoxelGIPass.cpp](../../../../src/renderer/passes/VoxelGIPass.cpp)
* **Shadery:** [voxel_gi.rgen](../../../../shaders/voxel_gi.rgen), [voxel_gi.rmiss](../../../../shaders/voxel_gi.rmiss), [voxel_gi.rchit](../../../../shaders/voxel_gi.rchit)
* **Wsparcie RHI:** [[rhi/vulkan/05_Ray_Tracing_i_SBT|05. Ray Tracing i SBT]]

---

## 🏗️ Interfejs Publiczny i Stałe (`VoxelGIPass.h`)

```cpp
namespace voxl
{
    class VoxelGIPass
    {
    public:
        static constexpr uint32_t MAX_FRAMES_IN_FLIGHT      = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;
        static constexpr uint32_t MAX_RT_INSTANCES          = 32768u;
        static constexpr uint32_t MAX_BLAS_BUILDS_PER_FRAME = 32u;

        VoxelGIPass();
        ~VoxelGIPass() = default;

        VoxelGIPass(const VoxelGIPass&)            = delete;
        VoxelGIPass& operator=(const VoxelGIPass&) = delete;

        void init(rhi::VulkanDevice* device, VkExtent2D extent, VkBuffer megaVertexBuffer, VkBuffer megaIndexBuffer);
        void cleanup();
        void onResize(VkExtent2D extent);

        [[nodiscard]] rhi::RGTextureHandle addPass(rhi::RenderGraph& renderGraph,
                                                   uint32_t frameIndex,
                                                   VkExtent2D extent,
                                                   const glm::mat4& viewMatrix,
                                                   const glm::mat4& projMatrix,
                                                   const AtmosphereParams& atmosphere,
                                                   bool enabledByUser,
                                                   const std::vector<Chunk*>& chunks);

        [[nodiscard]] bool isEnabled() const;
        [[nodiscard]] rhi::TextureHandle getGIImageHandle(uint32_t frameIndex) const;
        [[nodiscard]] VkImageView getGIImageView(uint32_t frameIndex) const;
        [[nodiscard]] VkSampler getGISampler() const;
        [[nodiscard]] uint32_t getGIBindlessIndex(uint32_t frameIndex) const;
    };
} // namespace voxl
```

---

## 📦 Struktury GPU i Układ Deskryptorów (`set = 0`)

### Struktury `std140` / `std430`
* **`RayTracingParamsUBO` (192 B, `static_assert`):** `invView`, `invProj`, `cameraPos`, `sunDirection` (w rzeczywistości otrzymuje `atmosphere.lightDirection` — słońce w dzień lub księżyc w nocy), `skyColor` (średnia z koloru horyzontu i zenitu), `frameIndex` + 3 × padding.
* **`GeometryOffset` (8 B, `static_assert`):** `uint32_t firstVertex`, `uint32_t firstIndex` — indeksowane w [voxel_gi.rchit](../../../../shaders/voxel_gi.rchit) poprzez `gl_InstanceCustomIndexEXT`.

### Bindingi Descriptor Setu RT
| Binding | Typ deskryptora | Etapy shaderów | Zasób |
| :---: | :--- | :--- | :--- |
| `0` | `ACCELERATION_STRUCTURE_KHR` | `RAYGEN` | `m_tlasResult.accelerationStructure` (`VoxelSceneTLAS`) |
| `1` | `STORAGE_IMAGE` | `RAYGEN` | `m_giImageHandles[frameIndex]` (`R16G16B16A16_SFLOAT`, `GENERAL`) |
| `2` | `UNIFORM_BUFFER` | `RAYGEN \| MISS \| CLOSEST_HIT` | `m_paramsBuffers[frameIndex]` (`RayTracingParamsUBO`, `192 B`) |
| `3` | `STORAGE_BUFFER` | `CLOSEST_HIT` | `m_geoOffsetBuffer` (`RTGeometryOffsetBuffer`) |
| `4` | `STORAGE_BUFFER` | `CLOSEST_HIT` | `m_megaVertexBuffer` (`VK_WHOLE_SIZE`) |
| `5` | `STORAGE_BUFFER` | `CLOSEST_HIT` | `m_megaIndexBuffer` (`VK_WHOLE_SIZE`) |

---

## ⚙️ Inicjalizacja (`init`) i Degradacja bez RT

Jeśli `m_device->isRayTracingSupported()` zwraca `false` lub jakikolwiek etap inicjalizacji zawiedzie (np. brak adresów BDA `MegaBuffer`, brak plików `.spv`, błąd budowy SBT), metoda bezpiecznie wywołuje `cleanup()`, pozostawia `m_rtEnabled = false` i loguje ostrzeżenie. [[api/renderer/Renderer|Renderer]] automatycznie używa wtedy 1×1 tekstury fallback i pomija pass RT bez przerywania działania silnika.

Przy dostępnym wsparciu sprzętowym `init()`:
1. Pobiera adresy GPU (`getVkBufferDeviceAddress`) dla `m_megaVertexBuffer` i `m_megaIndexBuffer`.
2. Tworzy liniowy sampler `m_giSampler`, builder `rhi::VulkanAccelerationStructureBuilder` oraz po jednym obrazie `VoxelGIOutputImage` (`VK_FORMAT_R16G16B16A16_SFLOAT`, `STORAGE | SAMPLED | TRANSFER_SRC`) na slot klatki (rejestrowane też w [[rhi/vulkan/04_Komendy_i_Bindless|VulkanBindless]]).
3. Ładuje 3 skompilowane moduły SPIR-V (`voxel_gi.rgen.spv`, `voxel_gi.rmiss.spv`, `voxel_gi.rchit.spv`) za pomocą [[api/utils/FileSystem|FileSystem]] i tworzy potok RT przez `rhi::createVoxelGITriangleRayTracingPipeline(..., maxRecursionDepth = 2u)`.
4. Buduje **Shader Binding Table** (`m_sbt.build(m_device, m_pipeline, 1, 1, 1, 0)` — 1 raygen, 1 miss, 1 triangle hit group, 0 callable).
5. Alokuje pule deskryptorów oraz zmapowane bufory `RayTracingParamsUBO`.

---

## 🔄 Strategia Cache BLAS, Budżetowania i Leniwego TLAS (`addPass`)

```mermaid
flowchart TD
    Scan["Skan aktywnych chunkow (front-to-back)"] --> Diff{"Zmiana ChunkMeshKey lub nowy chunk?"}
    Diff -- "Edytowany chunk" --> Dirty["Kolejka dirtyBuilds (wyzszy priorytet)"]
    Diff -- "Nowy chunk" --> New["Kolejka newBuilds"]
    Dirty --> Budget["Budzet MAX_BLAS_BUILDS_PER_FRAME = 32"]
    New --> Budget
    Budget --> Evict["Usuniecie nieobecnych chunkow z m_chunkBlasCache"]
    Evict --> Pass["RenderGraph: VoxelGI_RayTracing"]
    Pass --> BuildBLAS["buildTriangleBLAS() dla wybranych chunkow + BLAS->TLAS barrier"]
    BuildBLAS --> CheckTLAS{"needsTLASRebuild?"}
    CheckTLAS -- "Tak" --> BuildTLAS["Nowy RTGeometryOffsetBuffer + buildTLAS() (skala 0.05) + AS barrier"]
    CheckTLAS -- "Nie" --> Trace["traceRays(width, height, 1) -> VoxelGIOutput"]
    BuildTLAS --> Trace
```

### Kluczowe Mechanizmy Wydajnościowe
* **Identyfikacja geometrii (`ChunkMeshKey`):** Para `(vertexOffset, indexOffset, indexCount)` jednoznacznie wykrywa, czy chunk został przebudowany (remeshing po edycji bloków).
* **Priorytet edycji gracza:** Najpierw budowane są BLAS-y z `dirtyBuilds` (zmodyfikowane chunki), a pozostałą część budżetu (`32` na klatkę) wypełniają `newBuilds` (nowo strumieniowane chunki, posortowane od najbliższych kamerze).
* **Zero-Copy Triangle Slice:** `rhi::TriangleMeshSlice` przekazuje wprost adres `m_megaVertexAddr + key.vertexOffset` i `m_megaIndexAddr + key.indexOffset` ze krokiem `sizeof(Vertex)` (`24 B`).
* **Skalowanie w TLAS:** Każda instancja `rhi::ChunkASInstance` ma diagonalę transformacji `3×4` ustawioną na `0.05f`, dopasowując geometrię wokseli w `MegaBuffer` do skali świata w [[api/renderer/Renderer|Renderer]].
* **Bezpieczne zwalnianie pamięci:** Usunięte BLAS-y, scratch bufory (`destroyBuildTemporaries`), poprzedni TLAS oraz poprzedni `m_geoOffsetBuffer` trafiają do opóźnionej kolejki zwalniania w [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanDevice]] (`DeletionQueue`), więc druga klatka w locie może bezpiecznie z nich korzystać.
* **Format wyjścia `VoxelGIOutput`:**
  * `RGB` — 1-odbiciowe światło pośrednie i okluzja otoczenia (uśrednione z 2 deterministycznych promieni o zasięgu `4.0 m`).
  * `A` — widoczność światła bezpośredniego (`1.0` = oświetlony, `0.0` = w cieniu).
  * Zwracany uchwyt `rhi::RGTextureHandle` jest konsumowany przez `SceneHDRPass` w [shader.frag](../../../../shaders/shader.frag). Gdy pass jest nieaktywny (wyłączony przez użytkownika, brak wsparcia lub brak zbudowanych chunków), `addPass()` zwraca `rhi::INVALID_RG_HANDLE`.

> [!NOTE]
> Obecnie `VoxelGIPass::init()` kompiluje potok Ray Tracingu synchronicznie bez cache. Przeniesienie kompilacji RT PSO do `AsyncPipelineManager` znajduje się w [[planning/Roadmap|Roadmapie]].

---

## 🔗 Powiązania w Skarbcu

* [[api/renderer/Renderer|Renderer]] — integruje `VoxelGIPass` w `RenderGraph` i wiąże jego teksturę wyjściową w `SceneHDRPass`.
* [[api/renderer/MegaBuffer|MegaBuffer]] — źródło wierzchołków i indeksów dla Triangle BLAS i `voxel_gi.rchit`.
* [[api/renderer/RenderSettings|RenderSettings]] — flagi `enableRayTracingGI` i `giBlendFactor` oraz `AtmosphereParams`.
* [[api/renderer/Shaders|Shadery i Układ Wierzchołka]] — szczegóły `voxel_gi.rgen`, `voxel_gi.rmiss`, `voxel_gi.rchit` (oraz historycznego `voxel_gi.rint`).
* [[rhi/vulkan/05_Ray_Tracing_i_SBT|05. Ray Tracing i SBT]] — niskopoziomowy builder AS i tabela SBT.
* [[architecture/Optymalizacje_i_Wydajnosc|Optymalizacje i Wydajność]]
