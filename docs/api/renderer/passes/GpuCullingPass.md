# Klasa GpuCullingPass

Klasa **`GpuCullingPass`** odpowiada za selekcję widocznych [[api/world/Chunk|chunków]] (Frustum Culling oraz opcjonalny Distance Culling) i przygotowanie pośrednich komend rysowania (**Multi-Draw Indirect**). W trybie domyślnym wykonuje culling równolegle w compute shaderze [culling.comp](../../../../shaders/culling.comp) i rysuje całą scenę jednym wywołaniem `vkCmdDrawIndexedIndirectCount`; jeśli sprzęt nie obsługuje `drawIndirectCount` lub potok compute jest w trakcie kompilacji, automatycznie przełącza się na bezpieczny **fallback CPU**.

* **Nagłówek:** [GpuCullingPass.h](../../../../src/renderer/passes/GpuCullingPass.h)
* **Implementacja:** [GpuCullingPass.cpp](../../../../src/renderer/passes/GpuCullingPass.cpp)
* **Typy GPU/CPU:** [GPUCullingTypes.h](../../../../src/renderer/passes/GPUCullingTypes.h)
* **Shader:** [culling.comp](../../../../shaders/culling.comp)

---

## 📦 Struktury Danych (`GPUCullingTypes.h`)

Wszystkie struktury współdzielone między C++ a GLSL (`std430`) są weryfikowane statycznie przez `static_assert`:

| Struktura / Stała | Rozmiar | Zgodność w `culling.comp` | Pola |
| :--- | :---: | :--- | :--- |
| `ChunkCullData` | **32 B** | `binding = 0` (`readonly SSBO`) | `glm::vec4 aabbMin`, `glm::vec4 aabbMax` (`xyz` w metrach świata, przeskalowane przez `0.05f`) |
| `DrawIndexedIndirectCommand` | **20 B** | `binding = 1, 2` (`SSBO`) | `indexCount`, `instanceCount`, `firstIndex`, `vertexOffset`, `firstInstance` (zgodny z `VkDrawIndexedIndirectCommand`) |
| `CullingPushConstants` | **128 B** | `push_constant` | `std::array<glm::vec4, 6> frustumPlanes`, `glm::vec4 cameraPosAndMaxDist`, `uint32_t objectCount`, `uint32_t flags`, 2 × padding |
| `CullingFlags` | `uint32_t` | maska bitowa `pc.flags` | `None = 0`, `DisableFrustum = 1 << 0`, `EnableDistance = 1 << 1` |
| `CULLING_WORKGROUP_SIZE_X` | `64u` | `local_size_x = 64` | Rozmiar grupy roboczej compute |

---

## 🏗️ Interfejs Publiczny (`GpuCullingPass.h`)

```cpp
namespace voxl
{
    class GpuCullingPass
    {
    public:
        static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;

        struct FrameOutput
        {
            bool dispatchGpuCulling           = false;
            uint32_t drawCmdCount             = 0u;
            rhi::RGBufferHandle rgIndirectOut = rhi::INVALID_RG_HANDLE;
            rhi::RGBufferHandle rgDrawCount   = rhi::INVALID_RG_HANDLE;
        };

        void init(rhi::VulkanDevice* device, rhi::AsyncPipelineManager* pipelineManager);
        void cleanup();

        void onResize();
        void resetFrameSlot(uint32_t frameIndex);
        void readbackDrawCount(uint32_t frameIndex);

        [[nodiscard]] FrameOutput prepareAndAddPasses(rhi::RenderGraph& renderGraph,
                                                      uint32_t frameIndex,
                                                      const Frustum& frustum,
                                                      const glm::vec3& cameraPos,
                                                      const std::vector<Chunk*>& chunks);

        void recordDraw(rhi::VulkanCommandList& cmd, uint32_t frameIndex, const FrameOutput& frameOutput) const;
        void recordReadbackCopy(rhi::IGraphicsCommandList* cmdList, uint32_t frameIndex, const FrameOutput& frameOutput) const;

        [[nodiscard]] uint32_t getDrawnChunksCount() const;

        void setDistanceCulling(bool enabled, float maxDistance);
        [[nodiscard]] bool isDistanceCullingEnabled() const;
        [[nodiscard]] float getMaxDrawDistance() const;
    };
} // namespace voxl
```

---

## 💾 Bufory Per-Frame (`MAX_FRAMES_IN_FLIGHT = 2`, limit `65 536` komend)

Podczas `init()` alokowanych jest 5 zestawów buforów na każdy slot klatki (`m_maxIndirectCommands = 65 536`):

| Bufor | Pamięć RHI | Zmapowany | Flagi użycia | Rola |
| :--- | :--- | :---: | :--- | :--- |
| `m_cullDataBuffers` | `HostVisible` | Tak | `STORAGE_BUFFER` | Wejściowe AABB chunków zapisywane przez CPU (`binding = 0`; zarejestrowany również w `VulkanBindless`) |
| `m_indirectInputBuffers` | `HostVisible` | Tak | `STORAGE_BUFFER \| INDIRECT_BUFFER` | Pełna lista komend chunków przed cullingiem (`binding = 1`) lub przefiltrowana lista w fallbacku CPU |
| `m_indirectOutputBuffers` | `DeviceLocal` | Nie | `STORAGE_BUFFER \| INDIRECT_BUFFER` | Skompaktowana lista widocznych komend zapisywana przez GPU (`binding = 2`; zarejestrowany również w `VulkanBindless`) |
| `m_drawCountBuffers` | `DeviceLocal` | Nie | `STORAGE \| INDIRECT \| TRANSFER_DST \| TRANSFER_SRC` | 4-bajtowy atomowy licznik widocznych komend (`binding = 3`) |
| `m_drawCountReadbackBuffers` | `HostReadback` | Tak | `TRANSFER_DST` | Kopia 4-bajtowego licznika odczytywana na CPU w następnym obrocie slotu `frameIndex` |

Potok compute `GPUFrustumCullingPipeline` (`shaders/culling.comp.spv`) jest kompilowany asynchronicznie przez [[rhi/04_Asynchroniczna_Kompilacja_Potokow|AsyncPipelineManager]].

---

## 🔄 Przepływ w Klatce (Ścieżka GPU vs Fallback CPU)

```mermaid
flowchart TD
    Prep["prepareAndAddPasses()"] --> Check{"drawIndirectCount + gotowy PSO?"}
    Check -- "Tak (sciezka GPU)" --> Upload["CPU zapisuje ChunkCullData i IndirectDrawsIn"]
    Upload --> Pass1["RenderGraph: ClearDrawCount (fillBuffer = 0)"]
    Pass1 --> Pass2["RenderGraph: GPUFrustumCulling (culling.comp)"]
    Pass2 --> DrawGPU["SceneHDRPass: drawIndexedIndirectCount()"]
    DrawGPU --> Copy["recordReadbackCopy() (Sync2 -> copyBuffer -> Host)"]

    Check -- "Nie (fallback CPU)" --> Filter["CPU: Frustum::intersectsAABB + isWithinMaxDistanceAABB"]
    Filter --> DrawCPU["SceneHDRPass: drawIndexedIndirect()"]
```

### Detale Obliczeń
* **Wyznaczanie AABB chunka w metrach:**
  ```cpp
  const glm::vec3 minAABB = (chunk->getPosition() - glm::vec3(0.5f)) * 0.05f;
  const glm::vec3 maxAABB = (chunk->getPosition() + glm::vec3(Chunk::CHUNK_SIZE - 0.5f)) * 0.05f;
  ```
* **Wyznaczanie offsetów w [[api/renderer/MegaBuffer|MegaBuffer]]:** `firstIndex = chunk->getIndexOffset() / sizeof(uint32_t)` oraz `vertexOffset = chunk->getVertexOffset() / sizeof(Vertex)`.
* **Distance Culling:** Testuje kwadrat odległości od kamery do najbliższego punktu AABB (`glm::clamp(cameraPos, aabbMin, aabbMax)`), identycznie w C++ (`isWithinMaxDistanceAABB`) oraz w GLSL (`withinMaxDistanceAABB`).
* **Dispatch Compute:** `groupCountX = (drawCmdCount + 63) / 64`, `Y = 1`, `Z = 1`.
* **Synchronizacja Readbacku:** `recordReadbackCopy()` wstawia jawną barierę Sync2 (`COMPUTE_SHADER / STORAGE_WRITE` → `TRANSFER / TRANSFER_READ`), kopiuje 4 B z `m_drawCountBuffers` do `m_drawCountReadbackBuffers` i wstawia barierę `TRANSFER_WRITE` → `HOST_READ`. Wartość odczytuje `readbackDrawCount(frameIndex)` na początku kolejnej klatki korzystającej z tego samego slotu.

---

## 🔗 Powiązania w Skarbcu

* [[api/renderer/Renderer|Renderer]] — konfiguruje distance culling z [[api/renderer/RenderSettings|RenderSettings]], wywołuje `prepareAndAddPasses()`, `recordDraw()`, `recordReadbackCopy()` i `readbackDrawCount()`.
* [[algorithms/Frustum_Culling|Frustum Culling]] — opis matematyczny testu 6 płaszczyzn i ekstrakcji [[api/core/Frustum|Frustum]].
* [[api/renderer/Shaders|Shadery i Układ Wierzchołka]] — specyfikacja [culling.comp](../../../../shaders/culling.comp).
* [[rhi/03_RenderGraph_i_Aliasing|03. RenderGraph i Aliasing]] — rejestracja passów `ClearDrawCount` i `GPUFrustumCulling` oraz automatyczne bariery przed `SceneHDRPass`.
* [[architecture/Optymalizacje_i_Wydajnosc|Optymalizacje i Wydajność]]
