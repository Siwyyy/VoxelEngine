# Backend Vulkan 1.3: Sprzętowy Ray Tracing i SBT (`VulkanAccelerationStructure`, `VulkanSBT`)

**Powrót do:** [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Inicjalizacja i Urządzenie]] | [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]]

Moduły `VulkanAccelerationStructure` oraz `VulkanSBT` realizują niskopoziomową obsługę **Vulkan Hardware Ray Tracing** (`VK_KHR_acceleration_structure` + `VK_KHR_ray_tracing_pipeline`). Są wykorzystywane przez [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] do budowania dwupoziomowych struktur akceleracji (**BLAS** + **TLAS**) bezpośrednio na geometrii w [[api/renderer/MegaBuffer|MegaBufferze]] oraz do uruchamiania śledzenia promieni globalnego oświetlenia przez `vkCmdTraceRaysKHR`.

**Pliki źródłowe:**
- [VulkanAccelerationStructure.h](../../../src/renderer/RHI/Vulkan/VulkanAccelerationStructure.h), [VulkanAccelerationStructure.cpp](../../../src/renderer/RHI/Vulkan/VulkanAccelerationStructure.cpp)
- [VulkanSBT.h](../../../src/renderer/RHI/Vulkan/VulkanSBT.h), [VulkanSBT.cpp](../../../src/renderer/RHI/Vulkan/VulkanSBT.cpp)

---

## 1. Budowanie Struktur Akceleracji (`VulkanAccelerationStructureBuilder`)

```mermaid
flowchart LR
    MB["MegaBuffer (VBO + IBO, 64-bit BDA)"] --> Slices["TriangleMeshSlice (zero-copy BDA)"]
    Slices --> BLAS["buildTriangleBLAS() -> BLAS per chunk"]
    BLAS --> Barrier1["insertBLAStoTLASBarrier() (Sync2)"]
    Barrier1 --> Inst["ChunkASInstance (macierz 3x4 + customIndex)"]
    Inst --> TLAS["buildTLAS() -> TLAS świata"]
    TLAS --> Barrier2["insertTLAStoRayTracingBarrier() (Sync2)"]
    Barrier2 --> Trace["IRayTracingCommandList::traceRays(SBT)"]
```

### Aktywna ścieżka: Zero-Copy Triangle BLAS (`buildTriangleBLAS`)
Główna i aktywnie używana ścieżka w [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] buduje struktury **BLAS z trójkątów** bezpośrednio na adresach **Buffer Device Address** (`VkDeviceAddress`) istniejących buforów wierzchołków i indeksów z [[api/renderer/MegaBuffer|MegaBuffera]], bez żadnego kopiowania wierzchołków:
- Wejściem jest `std::span<const TriangleMeshSlice>` (`vertexAddress`, `indexAddress`, `vertexStride`, `maxVertex`, `primitiveCount`),
- Każdy wycinek tworzy geometrię `VK_GEOMETRY_TYPE_TRIANGLES_KHR` (`VK_FORMAT_R32G32B32_SFLOAT`, `VK_INDEX_TYPE_UINT32`, flaga `VK_GEOMETRY_OPAQUE_BIT_KHR`),
- `vkGetAccelerationStructureBuildSizesKHR` wyznacza dokładny rozmiar docelowy BLAS oraz `buildScratchSize`,
- `m_device->createAccelerationStructure()` alokuje bufor zapleczowy `DeviceLocal` z flagami `ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | SHADER_DEVICE_ADDRESS_BIT` i pobiera jego adres BDA,
- `createScratchBuffer()` alokuje bufor scratch z naddatkiem pod sprzętowe wyrównanie `minAccelerationStructureScratchOffsetAlignment` (fallback `256` B), a `getAlignedScratchAddress()` wyrównuje adres w górę przez `alignUp()`,
- `vkCmdBuildAccelerationStructuresKHR()` nagrywa budowę do bufora komend i zwraca `Result<ASBuildResult>` (`accelerationStructure`, `scratchBuffer`, `inputBuffer`).

### Budowa Top-Level AS (`buildTLAS` i `ChunkASInstance`)
Struktura `ChunkASInstance` reprezentuje instancję BLAS w przestrzeni świata:
- `blasHandle` (`AccelerationStructureHandle`),
- `transform` (`std::array<std::array<float, 4>, 3>` — macierz afiniczna 3×4, domyślnie jednostkowa; pomocniczy konstruktor `ChunkASInstance::fromOffset(blas, x, y, z, customIndex, mask)`),
- `customIndex` (24-bitowy `instanceCustomIndex`, używany w [[api/renderer/Shaders|voxel_gi.rchit]] do indeksowania metadanych chunka),
- `mask` (domyślnie `0xFF`), `shaderBindingTableRecordOffset` (`0`), `flags` (domyślnie `VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR`).

`uploadInstanceBuffer()` przelicza `ChunkASInstance` na tablicę `VkAccelerationStructureInstanceKHR` z 64-bitowym `accelerationStructureReference` (`getAccelerationStructureDeviceAddress`) w zmapowanym buforze `HostVisible`, po czym `buildTLAS()` buduje `VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR`.

### Bariery Synchronization2 i sprzątanie buforów tymczasowych
- `insertBLAStoTLASBarrier(cmdBuffer)` — bariera `VkMemoryBarrier2`: `ACCELERATION_STRUCTURE_BUILD` (`AS_WRITE`) → `ACCELERATION_STRUCTURE_BUILD` (`AS_READ`).
- `insertTLAStoRayTracingBarrier(cmdBuffer)` — bariera `VkMemoryBarrier2`: `ACCELERATION_STRUCTURE_BUILD` (`AS_WRITE`) → `RAY_TRACING_SHADER` (`AS_READ`).
- `destroyBuildTemporaries(ASBuildResult&)` — zwalnia wyłącznie `scratchBuffer` i `inputBuffer` (przez opóźnioną kolejkę `VulkanDevice`, więc bezpiecznie można je wywołać po zakolejkowaniu klatki), zachowując gotowy BLAS/TLAS.
- `destroyBuildResult(ASBuildResult&)` — niszczy zarówno strukturę akceleracji, jak i bufory tymczasowe.

> [!NOTE] Historyczny wariant proceduralny AABB (`VoxelAABB`, `buildBLAS`, `queryBLASBuildSizes`)
> W [VulkanAccelerationStructure.h](../../../src/renderer/RHI/Vulkan/VulkanAccelerationStructure.h) oraz [VulkanSBT.h](../../../src/renderer/RHI/Vulkan/VulkanSBT.h) nadal znajdują się starsze funkcje dla proceduralnego Ray Tracingu na boksach AABB (`VoxelAABB` ze `static_assert(sizeof == sizeof(VkAabbPositionsKHR))`, `uploadAABBBuffer()`, `queryBLASBuildSizes()`, `buildBLAS()` oraz `createVoxelGIRayTracingPipeline()` wymagające `intersectionModule`). Aktywny [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] **nie używa** ścieżki AABB — zastąpił ją szybszym, bezkopiowym **Triangle BLAS** (`buildTriangleBLAS()` + `createVoxelGITriangleRayTracingPipeline()`). Pozostałością po tamtym wariancie jest również nieużywany shader `voxel_gi.rint` opisany w [[api/renderer/Shaders|dokumentacji shaderów]].

---

## 2. Tablica Wiązań Shaderów (`ShaderBindingTable`)

`voxl::rhi::ShaderBindingTable` buduje bufor SBT w pamięci `HostVisible` z flagami `VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT` i wypełnia strukturę `ShaderBindingTableRegions` (cztery `VkStridedDeviceAddressRegionKHR`: `raygen`, `miss`, `hit`, `callable`).

### Zasady wyrównań pamięci SBT (zgodnie ze specyfikacją Vulkan RT)

Podczas `ShaderBindingTable::build(device, rtPipeline, raygenCount, missCount, hitCount, callableCount)` pobierane są 3 parametry sprzętowe z `VkPhysicalDeviceRayTracingPipelinePropertiesKHR`:
- `handleSize = rtProps.shaderGroupHandleSize`,
- `handleAlignment = rtProps.shaderGroupHandleAlignment`,
- `baseAlignment = rtProps.shaderGroupBaseAlignment`.

Na ich podstawie obliczane są wyrównania:
1. `handleSizeAligned = alignUp(handleSize, handleAlignment)` — krok pojedynczego wpisu dla `miss`, `hit` i `callable`.
2. `raygenStride = alignUp(handleSizeAligned, baseAlignment)` — specyfikacja Vulkana wymaga, aby `raygen.size == raygen.stride`, a adres bazowy każdej z 4 sekcji był wielokrotnością `baseAlignment`.
3. Rozmiary sekcji `missSize`, `hitSize`, `callableSize` są zaokrąglane w górę do `baseAlignment`, a całkowity bufor otrzymuje zapas `+ baseAlignment` bajtów, aby po pobraniu surowego adresu `rawAddr = getBufferDeviceAddress()` można było przesunąć początek danych do `alignedBaseAddr = alignUp(rawAddr, baseAlignment)`.
4. Uchwyty grup shaderów są pobierane przez `vkGetRayTracingShaderGroupHandlesKHR()` i kopiowane kolejno w porządku: **RayGen → Miss → Hit → Callable**.

```mermaid
flowchart LR
    Pad["Padding bazowy (alignUp do baseAlignment)"] --> RG["Sekcja RayGen (stride == size == alignUp(handleAligned, baseAlign))"]
    RG --> MS["Sekcja Miss (stride = handleAligned, size = alignUp(N * stride, baseAlign))"]
    MS --> HT["Sekcja Hit (stride = handleAligned, size = alignUp(N * stride, baseAlign))"]
    HT --> CB["Sekcja Callable (opcjonalna, w VoxelGIPass = 0)"]
```

---

## 3. Fabryki Potoków Ray Tracing (`VulkanSBT.cpp`)

W pliku [VulkanSBT.cpp](../../../src/renderer/RHI/Vulkan/VulkanSBT.cpp) zdefiniowano dwie funkcje tworzące `VkPipeline` przez `vkCreateRayTracingPipelinesKHR` (obie przycinają `maxRecursionDepth` do przedziału `[1, rtProps.maxRayRecursionDepth]`):

| Funkcja | Status w silniku | Etapy i Grupy Shaderów |
| :--- | :---: | :--- |
| **`createVoxelGITriangleRayTracingPipeline(...)`** | **Aktywna** (używana przez [[api/renderer/passes/VoxelGIPass|VoxelGIPass]]) | 3 etapy (`raygen`, `miss`, `closestHit`), 3 grupy: Grupa 0 `GENERAL` (`raygen`), Grupa 1 `GENERAL` (`miss`), Grupa 2 `TRIANGLES_HIT_GROUP` (`closestHit`), wywoływana z `SBT::build(dev, pipe, 1, 1, 1, 0)`. |
| **`createVoxelGIRayTracingPipeline(...)`** | Nieaktywna (wariant historyczny AABB) | 4 etapy (`raygen`, `miss`, `intersection`, `closestHit`), 3 grupy: Grupa 0 `GENERAL`, Grupa 1 `GENERAL`, Grupa 2 `PROCEDURAL_HIT_GROUP` (`intersection` + `closestHit`). |

---

## Zobacz również

- [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Backend Vulkan: Inicjalizacja i Urządzenie]]
- [[rhi/vulkan/04_Komendy_i_Bindless|Backend Vulkan: Komendy i Bindless]]
- [[api/renderer/passes/VoxelGIPass|API: VoxelGIPass]]
- [[api/renderer/MegaBuffer|API: MegaBuffer]]
- [[api/renderer/Shaders|Shadery (voxel_gi.rgen / rmiss / rchit)]]
