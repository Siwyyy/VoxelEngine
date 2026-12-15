# Faza 5: GPU-Driven Rendering & Bindless Architecture

## 1. Wstęp
Faza 5 przenosi ciężar renderowania z CPU na GPU. Wykorzystamy `vkCmdDrawIndexedIndirectCount`, Compute Shaders do culling'u (odrzucania niewidocznych obiektów), Descriptor Indexing dla Bindless Textures (Global Descriptor Heap) i Push Constants dla najszybszego przesyłania małych danych per-draw (lub per-compute). Ten przewodnik to gotowy do użycia zestaw kodów implementacyjnych dla silnika opartego o Vulkan 1.2+.

---

## 2. Compute Culling (Shader GLSL)
**Plik:** `assets/shaders/culling.comp`

Compute shader służy do przefiltrowania tablicy wszystkich poleceń renderowania (indirect draws). Używa testu przecinania sfer z płaszczyznami frustum. Widoczne instancje są dodawane za pomocą `atomicAdd` do wynikowego bufora komend, a licznik rysowań zlicza ile ich faktycznie jest.

```glsl
#version 460
#extension GL_EXT_shader_16bit_storage : require
#extension GL_EXT_shader_8bit_storage : require

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

struct DrawCommand {
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int  vertexOffset;
    uint firstInstance;
};

struct ObjectData {
    vec4 boundingSphere; // xyz = pos, w = radius
    // inne potrzebne dane obiektu...
};

// SSBO 0: Lista wszystkich obiektów sceny (Read-Only)
layout(set = 0, binding = 0, std430) readonly buffer ObjectBuffer {
    ObjectData objects[];
};

// SSBO 1: Lista wszystkich surowych komend draw dla obiektów (Read-Only)
layout(set = 0, binding = 1, std430) readonly buffer IndirectDrawsIn {
    DrawCommand incomingDraws[];
};

// SSBO 2: Bufor z wyjściowymi, odfiltrowanymi komendami draw (Write-Only)
layout(set = 0, binding = 2, std430) writeonly buffer IndirectDrawsOut {
    DrawCommand outgoingDraws[];
};

// SSBO 3: Count Buffer (do użycia przez vkCmdDrawIndexedIndirectCount)
layout(set = 0, binding = 3, std430) buffer DrawCount {
    uint count;
};

// Push Constants dla ultra-szybkiego przesyłania danych co ramkę
layout(push_constant) uniform PushConstants {
    mat4 viewProj;
    vec4 frustumPlanes[6];
    uint objectCount;
} pc;

bool isVisible(vec4 sphere) {
    for (int i = 0; i < 6; ++i) {
        // Jeśli dystans środka od płaszczyzny jest mniejszy niż ujemny promień, to sfera jest w całości poza widokiem.
        if (dot(pc.frustumPlanes[i], vec4(sphere.xyz, 1.0)) < -sphere.w) {
            return false;
        }
    }
    return true;
}

void main() {
    uint gID = gl_GlobalInvocationID.x;
    if (gID >= pc.objectCount) return;

    ObjectData obj = objects[gID];
    
    if (isVisible(obj.boundingSphere)) {
        // Atomowe zwiększenie licznika komend rysowania
        // Pamiętaj, żeby zresetować `count` do 0 na CPU lub innym Compute przed uruchomieniem culling'u!
        uint drawIndex = atomicAdd(count, 1);
        
        // Zapisz komendę dla widocznego obiektu na pozycję wyznaczoną przez index
        outgoingDraws[drawIndex] = incomingDraws[gID];
    }
}
```

---

## 3. Kod C++ - `vkCmdDrawIndexedIndirectCount`

Funkcja ta znajduje się w rdzeniu od Vulkana 1.2 (lub w rozszerzeniu `VK_KHR_draw_indirect_count`). Poniżej pełny setup ładujący i wykorzystujący tę procedurę.

**Plik:** `src/rhi/VulkanCommandBuffer.cpp`

```cpp
#include "VulkanCommandBuffer.h"
#include <vulkan/vulkan.h>
#include <iostream>

// Dla wersji z rozszerzeniem KHR, jeśli nie korzystamy z core Vulkan 1.2
static PFN_vkCmdDrawIndexedIndirectCountKHR pfnCmdDrawIndexedIndirectCount = nullptr;

void RHI_CommandBuffer::InitVulkanExtensions(VkDevice device) {
    // Załaduj wskaźnik do funkcji, jeśli używasz rozszerzenia, chociaż w Vulkan 1.2 jest już `vkCmdDrawIndexedIndirectCount`
    pfnCmdDrawIndexedIndirectCount = (PFN_vkCmdDrawIndexedIndirectCountKHR)
        vkGetDeviceProcAddr(device, "vkCmdDrawIndexedIndirectCountKHR");
}

void RHI_CommandBuffer::DrawIndexedIndirectCount(
    VkBuffer indirectBuffer, 
    VkDeviceSize indirectOffset,
    VkBuffer countBuffer, 
    VkDeviceSize countOffset,
    uint32_t maxDrawCount, 
    uint32_t stride) 
{
    // Jeżeli Vulkan >= 1.2, używamy wersji core:
    vkCmdDrawIndexedIndirectCount(
        this->cmdBuffer,
        indirectBuffer,
        indirectOffset,
        countBuffer,
        countOffset,
        maxDrawCount,
        stride
    );
}
```

**Plik:** `src/render/RenderGraph.cpp` - **Egzekucja Cullingu i Rysowania**

To kompletna sekwencja nagrywająca komendy do bufora poleceń (Command Buffer), zawierająca synchronizację barier pamięci między operacjami.

```cpp
void RecordGPUCullingAndDraw(VkCommandBuffer cmd, uint32_t totalObjects) {
    // 1. Zresetowanie Count Buffer na 0 za pomocą komendy z GPU.
    vkCmdFillBuffer(cmd, countBuffer, 0, sizeof(uint32_t), 0);

    // 2. Memory Barrier dla Count Buffera (Transfer Write -> Compute Read/Write)
    VkBufferMemoryBarrier countBarrier{};
    countBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    countBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    countBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    countBarrier.buffer = countBuffer;
    countBarrier.offset = 0;
    countBarrier.size = sizeof(uint32_t);

    vkCmdPipelineBarrier(cmd, 
        VK_PIPELINE_STAGE_TRANSFER_BIT, 
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 
        0, 0, nullptr, 1, &countBarrier, 0, nullptr);

    // 3. Uruchomienie Compute Shader culling'u
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cullingPipeline);
    
    // Zbinduj SSBO z danymi wejściowymi i wyjściowymi
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, computePipelineLayout, 0, 1, &computeDescriptorSet, 0, nullptr);
    
    // Wypchnij Push Constants
    vkCmdPushConstants(cmd, computePipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CullingPC), &pcData);
    
    // Dyspozycja compute shadera - praca ułożona np. po 64 obiekty na grupę
    uint32_t groupCount = (totalObjects + 63) / 64;
    vkCmdDispatch(cmd, groupCount, 1, 1);

    // 4. Memory Barrier (Compute Write -> Draw Indirect Read)
    // Czekamy na koniec zapisu komend (indirectDrawsOutBuffer) i zliczenia (countBuffer) zanim zaczniemy render.
    VkBufferMemoryBarrier drawBarriers[2] = {};
    
    // Bariera dla zaktualizowanych komend
    drawBarriers[0].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    drawBarriers[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    drawBarriers[0].dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    drawBarriers[0].buffer = indirectDrawsOutBuffer;
    drawBarriers[0].offset = 0;
    drawBarriers[0].size = VK_WHOLE_SIZE;

    // Bariera dla licznika zaktualizowanego przez atomicAdd
    drawBarriers[1].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    drawBarriers[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    drawBarriers[1].dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    drawBarriers[1].buffer = countBuffer;
    drawBarriers[1].offset = 0;
    drawBarriers[1].size = sizeof(uint32_t);

    vkCmdPipelineBarrier(cmd, 
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 
        VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 
        0, 0, nullptr, 2, drawBarriers, 0, nullptr);

    // 5. Ostateczny Draw na GPU
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline);
    
    // Nowa i fundamentalna metoda dla tej fazy - rysowanie z dynamicznym count buforem:
    vkCmdDrawIndexedIndirectCount(
        cmd,
        indirectDrawsOutBuffer, 0,   // buffer z komendami dla widocznych siatek
        countBuffer, 0,              // buffer z licznikiem widocznych obiektów (wynik atomicAdd)
        totalObjects,                // maksymalna ilość instancji do narysowania
        sizeof(DrawCommand)          // rozmiar jednej struktury draw
    );
}
```

---

## 4. Bindless: Descriptor Indexing
Kluczowy etap tworzenia jednego, kolosalnego zestawu deskryptorów dla wszystkich tekstur używanych w scenie. Odwołujemy się do nich bezpośrednio po indeksie np. z materiału zapisanego w SSBO.

**Plik:** `src/rhi/VulkanBindless.cpp`

```cpp
#include "VulkanBindless.h"
#include <stdexcept>

void RHI_Bindless::InitGlobalDescriptorHeap(VkDevice device) {
    // 1. Stworzenie Descriptor Pool wspierającego Update-After-Bind dla 100,000 tekstur
    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 100000;

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    // Ważne flagi dla Bindless!
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    poolInfo.maxSets = 1; // Wymagamy tylko jednego ogromnego zestawu

    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &globalDescriptorPool) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create bindless descriptor pool!");
    }

    // 2. Konfiguracja Layoutu - użycie bindingu #0 z rozmiarem tablicy 100k
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 100000; // Limit
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT; // Najczęściej frag shadera (lub wyżej)

    // Flagi specyficzne dla bindingów Bindless:
    // PARTIALLY_BOUND: nie wszystkie 100 000 miejsc musi być wypełnionych.
    // UPDATE_AFTER_BIND: można przypisywać nowe tekstury po zbindowaniu do Command Buffera.
    VkDescriptorBindingFlags bindingFlags = 
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | 
        VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;

    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
    flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flagsInfo.bindingCount = 1;
    flagsInfo.pBindingFlags = &bindingFlags;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    layoutInfo.pNext = &flagsInfo; // podpięcie struktur rozszerzających

    if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &bindlessSetLayout) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create bindless descriptor set layout!");
    }

    // 3. Alokacja finalnego Zestawu (Descriptor Set) z Puli
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = globalDescriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &bindlessSetLayout;

    if (vkAllocateDescriptorSets(device, &allocInfo, &globalBindlessSet) != VK_SUCCESS) {
        throw std::runtime_error("Failed to allocate bindless descriptor set!");
    }
}
```

**Plik:** `assets/shaders/mesh.frag` - **Odczyt na GPU (GLSL)**

Gdy odpytujemy potężną pulę tekstur na podstawie indeksu pochodzącego np. z vertexu, konieczne jest użycie `nonuniformEXT`.

```glsl
#version 460
#extension GL_EXT_nonuniform_qualifier : require

// Nasz gigantyczny, bindless'owy set zbindowany na slocie (np. set 1, binding 0)
// Nawet jeżeli nie ma wymiarów, pod spodem to potężna tablica
layout(set = 1, binding = 0) uniform sampler2D bindlessTextures[];

layout(location = 0) in vec2 inUV;
layout(location = 1) flat in uint inTextureIndex; // Indeks pochodzi z materialu (np. z SSBO)

layout(location = 0) out vec4 outColor;

void main() {
    // Jeżeli inTextureIndex nie jest stały dla wszystkich wątków w fali/warpie,
    // MUSIMY obwinąć go w nonuniformEXT(). W przeciwnym razie grożą na usterki na renderze!
    vec4 texColor = texture(bindlessTextures[nonuniformEXT(inTextureIndex)], inUV);
    
    outColor = texColor;
}
```

---

## 5. Push Constants

Push Constants to najlepszy mechanizm do osadzania krytycznych i minimalnych danych bezpośrednio w Command Bufferze.

**Plik:** `src/rhi/VulkanPipeline.cpp` - **Konfiguracja w Pipeline Layout**

```cpp
void RHI_Pipeline::CreatePipelineLayout(VkDevice device, VkDescriptorSetLayout* layouts, uint32_t layoutCount) {
    // Struktura określająca w jakich stage'ach używamy i ile zajmują bajtów.
    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT; 
    pcRange.offset = 0;
    pcRange.size = 128; // Minimalna gwarantowana wielkość to 128 bajtów (chociaż nowoczesne GPU obsługują zwykle 256).

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = layoutCount;
    pipelineLayoutInfo.pSetLayouts = layouts;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pcRange;

    if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create pipeline layout with Push Constants!");
    }
}
```

**Plik:** `src/render/Renderer.cpp` - **Aktualizacja i Wysyłanie**

```cpp
// To musi pasować DOKŁADNIE do deklaracji w shaderze
struct CullingPushConstants {
    glm::mat4 viewProj;
    glm::vec4 frustumPlanes[6];
    uint32_t objectCount;
    uint32_t padding[3]; // Wyrównanie do 16 bajtów
};

void Renderer::DispatchComputeCulling() {
    CullingPushConstants pcData{};
    pcData.viewProj = camera.GetViewProjectionMatrix();
    camera.GetFrustumPlanes(pcData.frustumPlanes);
    pcData.objectCount = currentScene->GetTotalObjects();

    // Wysłanie danych Push Constants dla compute shadera - ekstremalnie szybka metoda wysyłki
    vkCmdPushConstants(
        commandBuffer,
        computePipelineLayout,
        VK_SHADER_STAGE_COMPUTE_BIT, // Flaga dla Compute shadera (jak w pcRange!)
        0,                           // offset zera
        sizeof(CullingPushConstants),
        &pcData
    );
}
```
