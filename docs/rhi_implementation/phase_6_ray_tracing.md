# Faza 6: Hardware Ray Tracing (Voxel GI) - Ekstremalnie Szczegółowy Plan Implementacji

Witaj, Inżynierze. Przed Tobą kompletny i ekstremalnie szczegółowy przewodnik implementacji Fazy 6 naszej nowej architektury RHI. Skupimy się na sprzętowym Ray Tracingu dla globalnego oświetlenia wokseli (Voxel GI). Zbudujemy strukturę klas, zainicjujemy rozszerzenia Vulkan, zbudujemy struktury akceleracyjne dla geometrii AABB (Bottom-Level AS dla wokseli i Top-Level AS dla chunków), skonfigurujemy Shader Binding Table (SBT) i wywołamy `traceRays`.

Poniżej znajdziesz gotowe fragmenty kodu, które należy wkleić do odpowiednich plików w naszym silniku.

## 1. Inicjalizacja Rozszerzeń (Vulkan Device)

Aby korzystać z Ray Tracingu w Vulkanie, musimy włączyć odpowiednie rozszerzenia podczas tworzenia `VkDevice`. Zmiany te należy wprowadzić w module inicjalizacji urządzenia (np. w pliku `VulkanDevice.cpp`).

**Co musisz wpisać na klawiaturze:**
Znajdź kod tworzący `VkDeviceCreateInfo`. Upewnij się, że tablica rozszerzeń zawiera poniższe rozszerzenia.

```cpp
// W pliku: VulkanDevice.cpp (lub podobnym odpowiedzialnym za inicjalizację)

std::vector<const char*> deviceExtensions = {
    VK_KHR_SWAPCHAIN_EXTENSION_NAME,
    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
    VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
    VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
    VK_KHR_SPIRV_1_4_EXTENSION_NAME,
    VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME
};

// Struktury features dla Ray Tracingu (muszą być połączone w łańcuch pNext)
VkPhysicalDeviceBufferDeviceAddressFeatures bufferDeviceAddressFeatures{};
bufferDeviceAddressFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
bufferDeviceAddressFeatures.bufferDeviceAddress = VK_TRUE;

VkPhysicalDeviceRayTracingPipelineFeaturesKHR rayTracingPipelineFeatures{};
rayTracingPipelineFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
rayTracingPipelineFeatures.rayTracingPipeline = VK_TRUE;
rayTracingPipelineFeatures.pNext = &bufferDeviceAddressFeatures;

VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationStructureFeatures{};
accelerationStructureFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
accelerationStructureFeatures.accelerationStructure = VK_TRUE;
accelerationStructureFeatures.pNext = &rayTracingPipelineFeatures;

// Podłącz features do VkDeviceCreateInfo
VkDeviceCreateInfo createInfo{};
createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
// ...
createInfo.pNext = &accelerationStructureFeatures;
// ...
```

Pamiętaj o pobraniu wskaźników na funkcje Ray Tracingu:
```cpp
// Pobrane wskaźniki na funkcje:
PFN_vkCreateAccelerationStructureKHR vkCreateAccelerationStructureKHR = 
    (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR");
PFN_vkGetAccelerationStructureBuildSizesKHR vkGetAccelerationStructureBuildSizesKHR = 
    (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR");
PFN_vkCmdBuildAccelerationStructuresKHR vkCmdBuildAccelerationStructuresKHR = 
    (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR");
PFN_vkCreateRayTracingPipelinesKHR vkCreateRayTracingPipelinesKHR = 
    (PFN_vkCreateRayTracingPipelinesKHR)vkGetDeviceProcAddr(device, "vkCreateRayTracingPipelinesKHR");
PFN_vkCmdTraceRaysKHR vkCmdTraceRaysKHR = 
    (PFN_vkCmdTraceRaysKHR)vkGetDeviceProcAddr(device, "vkCmdTraceRaysKHR");
PFN_vkGetRayTracingShaderGroupHandlesKHR vkGetRayTracingShaderGroupHandlesKHR = 
    (PFN_vkGetRayTracingShaderGroupHandlesKHR)vkGetDeviceProcAddr(device, "vkGetRayTracingShaderGroupHandlesKHR");
```

## 2. Budowanie BLAS z Geometrii AABB (Woksele)

W przypadku wokseli używamy niestandardowych przecięć, definiując je jako Axis-Aligned Bounding Boxes (AABB).

**Co musisz wpisać na klawiaturze:**
Utwórz strukturę bufora trzymającego dane AABB.

```cpp
// W pliku: VoxelBLASBuilder.cpp

#include <vulkan/vulkan.h>
#include <vector>

// Struktura opisująca AABB
struct VoxelAABB {
    float minX, minY, minZ;
    float maxX, maxY, maxZ;
};

// Przygotowanie danych geometrii
void BuildVoxelBLAS(VkDevice device, VkCommandBuffer cmdBuffer, VkBuffer aabbBuffer, VkDeviceAddress aabbBufferAddress, uint32_t aabbCount) {
    // 1. Zdefiniuj strukturę geometrii AABB
    VkAccelerationStructureGeometryAabbsDataKHR aabbsData{};
    aabbsData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
    aabbsData.data.deviceAddress = aabbBufferAddress;
    aabbsData.stride = sizeof(VoxelAABB);

    VkAccelerationStructureGeometryKHR geometry{};
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
    geometry.geometry.aabbs = aabbsData;
    geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;

    // 2. Skonfiguruj informacje o budowie
    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries = &geometry;

    // 3. Pobierz wymagane rozmiary
    uint32_t maxPrimitiveCount = aabbCount;
    VkAccelerationStructureBuildSizesInfoKHR buildSizesInfo{};
    buildSizesInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    
    vkGetAccelerationStructureBuildSizesKHR(
        device, 
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, 
        &buildInfo, 
        &maxPrimitiveCount, 
        &buildSizesInfo
    );

    // 4. Utwórz bufor dla BLAS i Scratch Buffer
    // (Pomiń implementację alokacji dla uproszczenia tutoriala - stwórz bufory o rozmiarach buildSizesInfo.accelerationStructureSize i buildSizesInfo.buildScratchSize)
    VkBuffer blasBuffer = VK_NULL_HANDLE; 
    VkBuffer scratchBuffer = VK_NULL_HANDLE; 
    
    // 5. Utwórz obiekt BLAS
    VkAccelerationStructureCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = blasBuffer;
    createInfo.size = buildSizesInfo.accelerationStructureSize;
    createInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    
    VkAccelerationStructureKHR blas;
    vkCreateAccelerationStructureKHR(device, &createInfo, nullptr, &blas);

    // 6. Wydaj polecenie budowy
    buildInfo.dstAccelerationStructure = blas;
    buildInfo.scratchData.deviceAddress = 0; // Przekaż GetBufferDeviceAddress(device, scratchBuffer)

    VkAccelerationStructureBuildRangeInfoKHR buildRangeInfo{};
    buildRangeInfo.primitiveCount = aabbCount;
    buildRangeInfo.primitiveOffset = 0;
    buildRangeInfo.firstVertex = 0;
    buildRangeInfo.transformOffset = 0;

    const VkAccelerationStructureBuildRangeInfoKHR* pBuildRangeInfos = &buildRangeInfo;

    vkCmdBuildAccelerationStructuresKHR(cmdBuffer, 1, &buildInfo, &pBuildRangeInfos);
    
    // Pamiętaj o ustawieniu bariery pamięciowej, by BLAS był gotowy przed budową TLAS!
}
```

## 3. Kod C++ budujący Shader Binding Table (SBT)

Aby uruchomić Ray Tracing, potrzebujemy Shader Binding Table przechowującej powiązania między instancjami uderzeń, a shaderami.

**Co musisz wpisać na klawiaturze:**
Dodaj klasę `ShaderBindingTableBuilder` lub umieść logikę w odpowiednim etapie potoku.

```cpp
// W pliku: ShaderBindingTable.cpp

void BuildSBT(VkDevice device, VkPipeline rtPipeline, VkPhysicalDeviceRayTracingPipelinePropertiesKHR& rtProps) {
    uint32_t handleSize = rtProps.shaderGroupHandleSize;
    uint32_t handleAlignment = rtProps.shaderGroupHandleAlignment;
    uint32_t handleSizeAligned = (handleSize + handleAlignment - 1) & ~(handleAlignment - 1); // Wyrównanie w górę
    
    // U nas mamy 3 grupy shaderów: RayGen(0), Miss(1), HitGroup(2 - custom intersection + any/closest hit)
    uint32_t groupCount = 3;
    uint32_t sbtSize = groupCount * handleSizeAligned;

    std::vector<uint8_t> shaderHandleStorage(sbtSize);
    vkGetRayTracingShaderGroupHandlesKHR(device, rtPipeline, 0, groupCount, sbtSize, shaderHandleStorage.data());

    // Utwórz bufor GPU dla SBT z flagą VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR
    VkBuffer sbtBuffer = /* Twój kod tworzenia bufora o rozmiarze sbtSize */;
    
    // Skopiuj dane z shaderHandleStorage do sbtBuffer
    // UploadToBuffer(sbtBuffer, shaderHandleStorage.data(), sbtSize);

    // Zdefiniuj regiony SBT (zwróć uwagę na wymiary z wyrównaniem)
    VkDeviceAddress sbtAddress = 0; // GetBufferDeviceAddress(device, sbtBuffer);

    VkStridedDeviceAddressRegionKHR raygenRegion{};
    raygenRegion.deviceAddress = sbtAddress;
    raygenRegion.stride = handleSizeAligned;
    raygenRegion.size = handleSizeAligned;

    VkStridedDeviceAddressRegionKHR missRegion{};
    missRegion.deviceAddress = sbtAddress + handleSizeAligned;
    missRegion.stride = handleSizeAligned;
    missRegion.size = handleSizeAligned;

    VkStridedDeviceAddressRegionKHR hitRegion{};
    hitRegion.deviceAddress = sbtAddress + 2 * handleSizeAligned;
    hitRegion.stride = handleSizeAligned;
    hitRegion.size = handleSizeAligned;

    VkStridedDeviceAddressRegionKHR callableRegion{}; // Nieużywane w tym tutorialu
    
    // Obiekty te przekazuje się do vkCmdTraceRaysKHR
}
```

## 4. Interfejs `IRayTracingCommandList`

Definiujemy abstrakcję w RHI (C++), która ukrywa detale Vulkana.

**Co musisz wpisać na klawiaturze:**
Otwórz plik `IRayTracingCommandList.h` i wpisz poniższy kod interfejsu. Następnie stwórz plik `VulkanRayTracingCommandList.cpp`, w którym zaimplementujesz te metody.

```cpp
// W pliku: IRayTracingCommandList.h
#pragma once

#include <vector>
#include <cstdint>
// #include "RHICommon.h" // Załącz własne struktury

// Forward declarations Twoich zasobów:
class IPipeline;
class IDescriptorSet;
class IBottomLevelAS;
class ITopLevelAS;
class IScratchBuffer;

struct ShaderBindingTableRegions {
    // Te struktury powinny abstractować VkStridedDeviceAddressRegionKHR
    void* raygen; 
    void* miss;
    void* hit;
    void* callable;
};

class IRayTracingCommandList {
public:
    virtual ~IRayTracingCommandList() = default;

    // Podłączenie potoku Ray Tracingowego
    virtual void BindPipeline(IPipeline* pipeline) = 0;

    // Przekazywanie zasobów (Top-Level AS, tekstury wyjściowe UAV itp.)
    virtual void BindDescriptorSets(uint32_t firstSet, const std::vector<IDescriptorSet*>& descriptorSets) = 0;

    // Wywołanie Ray Tracingu!
    // baseWidth, baseHeight, baseDepth to z reguły wymiary ekranu lub bufora docelowego (np. 3D Texture)
    virtual void DispatchRays(
        const ShaderBindingTableRegions& sbtRegions,
        uint32_t width,
        uint32_t height,
        uint32_t depth
    ) = 0;

    // Budowanie struktur akceleracyjnych
    virtual void BuildBottomLevelAS(
        /* Parametry geometrii AABB */,
        IBottomLevelAS* destinationAS,
        IScratchBuffer* scratchBuffer
    ) = 0;

    virtual void BuildTopLevelAS(
        /* Wektory instancji poszczególnych chunków */,
        ITopLevelAS* destinationAS,
        IScratchBuffer* scratchBuffer
    ) = 0;
};
```

**Implementacja metody DispatchRays w Vulkana:**

```cpp
// W pliku: VulkanRayTracingCommandList.cpp

#include "IRayTracingCommandList.h"
#include <vulkan/vulkan.h>

// Zakładamy, że masz dostęp do vkCmdTraceRaysKHR jako zmiennej globalnej/członka klasy i VkCommandBuffer
// extern PFN_vkCmdTraceRaysKHR vkCmdTraceRaysKHR;

class VulkanRayTracingCommandList : public IRayTracingCommandList {
private:
    VkCommandBuffer m_vkCommandBuffer;

public:
    void DispatchRays(
        const ShaderBindingTableRegions& sbtRegions,
        uint32_t width,
        uint32_t height,
        uint32_t depth) override 
    {
        // Konwersja Twoich struktur (sbtRegions) na te rozumiane przez Vulkana.
        // Poniższe należy rzutować z wew. klas. Przykładowo rzutujemy void* na VkStridedDeviceAddressRegionKHR*
        
        const auto* raygenRegion = static_cast<const VkStridedDeviceAddressRegionKHR*>(sbtRegions.raygen);
        const auto* missRegion   = static_cast<const VkStridedDeviceAddressRegionKHR*>(sbtRegions.miss);
        const auto* hitRegion    = static_cast<const VkStridedDeviceAddressRegionKHR*>(sbtRegions.hit);
        const auto* callableRegion = static_cast<const VkStridedDeviceAddressRegionKHR*>(sbtRegions.callable);

        vkCmdTraceRaysKHR(
            m_vkCommandBuffer,
            raygenRegion,
            missRegion,
            hitRegion,
            callableRegion,
            width,
            height,
            depth
        );
    }
    
    // Zaimplementuj resztę metod...
};
```

## Podsumowanie Fazy 6

1. Inicjalizacja żąda specyficznych rozszerzeń dla `VkDevice` (np. `VK_KHR_acceleration_structure`).
2. Voxel GI bazuje na niestandardowych przecięciach i uderzeniach w prostopadłościany, więc użyto `VK_GEOMETRY_TYPE_AABBS_KHR`.
3. Wyliczanie rozmiarów AS (Acceleration Structures) przed ich budową jest krytyczne dla bezpiecznej rezerwacji pamięci w Scratch Bufferach.
4. Struktura `IRayTracingCommandList` stanowi czystą granicę architektoniczną między Twoim silnikiem a RHI.
