#include "VoxelGIPass.h"

#include <algorithm>
#include <cstring>
#include <print>
#include <string>

#include "renderer/RHI/Vulkan/VulkanCommandList.h"
#include "renderer/Vertex.h"
#include "utils/FileSystem.h"
#include "world/Chunk.h"

namespace voxl
{
    VoxelGIPass::VoxelGIPass()
    {
        m_giBindlessIndices.fill(rhi::VulkanBindless::INVALID_BINDLESS_INDEX);
    }

    void VoxelGIPass::init(rhi::VulkanDevice* device, VkExtent2D extent, VkBuffer megaVertexBuffer, VkBuffer megaIndexBuffer)
    {
        m_rtEnabled        = false;
        m_device           = device;
        m_megaVertexBuffer = megaVertexBuffer;
        m_megaIndexBuffer  = megaIndexBuffer;

        if (m_device == nullptr || !m_device->isRayTracingSupported() ||
            m_megaVertexBuffer == VK_NULL_HANDLE || m_megaIndexBuffer == VK_NULL_HANDLE)
        {
            return;
        }

        const VkDevice vkDevice = m_device->getVkDevice();
        if (vkDevice == VK_NULL_HANDLE)
        {
            return;
        }

        m_megaVertexAddr = m_device->getVkBufferDeviceAddress(m_megaVertexBuffer);
        m_megaIndexAddr  = m_device->getVkBufferDeviceAddress(m_megaIndexBuffer);
        if (m_megaVertexAddr == 0u || m_megaIndexAddr == 0u)
        {
            std::println("Warning: Failed to query MegaBuffer device addresses; disabling hardware ray tracing.");
            cleanup();
            return;
        }

        constexpr VkSamplerCreateInfo samplerInfo{
            .sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter    = VK_FILTER_LINEAR,
            .minFilter    = VK_FILTER_LINEAR,
            .mipmapMode   = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .minLod       = 0.0f,
            .maxLod       = 0.0f,
        };

        if (vkCreateSampler(vkDevice, &samplerInfo, nullptr, &m_giSampler) != VK_SUCCESS)
        {
            std::println("Warning: Failed to create Voxel GI sampler; disabling hardware ray tracing.");
            cleanup();
            return;
        }

        m_asBuilder = std::make_unique<rhi::VulkanAccelerationStructureBuilder>(m_device);

        createGIImages(extent);

        constexpr std::array<VkDescriptorSetLayoutBinding, 6u> rtBindings = {
            VkDescriptorSetLayoutBinding{
                .binding         = 0u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 2u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 3u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 4u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 5u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
            },
        };

        const VkDescriptorSetLayoutCreateInfo rtSetLayoutInfo{
            .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = static_cast<uint32_t>(rtBindings.size()),
            .pBindings    = rtBindings.data(),
        };

        if (vkCreateDescriptorSetLayout(vkDevice, &rtSetLayoutInfo, nullptr, &m_descriptorSetLayout) != VK_SUCCESS)
        {
            std::println("Warning: Failed to create RT descriptor set layout; disabling hardware ray tracing.");
            cleanup();
            return;
        }

        const VkPipelineLayoutCreateInfo rtPipelineLayoutInfo{
            .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount         = 1u,
            .pSetLayouts            = &m_descriptorSetLayout,
            .pushConstantRangeCount = 0u,
            .pPushConstantRanges    = nullptr,
        };

        if (vkCreatePipelineLayout(vkDevice, &rtPipelineLayoutInfo, nullptr, &m_pipelineLayout) != VK_SUCCESS)
        {
            std::println("Warning: Failed to create RT pipeline layout; disabling hardware ray tracing.");
            cleanup();
            return;
        }

        auto loadShaderModule = [vkDevice](const std::string& path) -> VkShaderModule
        {
            const auto fileRes = FileSystem::readFile(path);
            if (!fileRes.has_value() || fileRes->empty() || (fileRes->size() % sizeof(uint32_t)) != 0u)
            {
                return VK_NULL_HANDLE;
            }

            const VkShaderModuleCreateInfo createInfo{
                .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                .codeSize = fileRes->size(),
                .pCode    = reinterpret_cast<const uint32_t*>(fileRes->data()),
            };

            VkShaderModule shaderModule = VK_NULL_HANDLE;
            if (vkCreateShaderModule(vkDevice, &createInfo, nullptr, &shaderModule) != VK_SUCCESS)
            {
                return VK_NULL_HANDLE;
            }
            return shaderModule;
        };

        const VkShaderModule rgenModule  = loadShaderModule("shaders/voxel_gi.rgen.spv");
        const VkShaderModule rmissModule = loadShaderModule("shaders/voxel_gi.rmiss.spv");
        const VkShaderModule rchitModule = loadShaderModule("shaders/voxel_gi.rchit.spv");

        auto destroyTempModules = [vkDevice, rgenModule, rmissModule, rchitModule]()
        {
            if (rgenModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rgenModule, nullptr);
            }
            if (rmissModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rmissModule, nullptr);
            }
            if (rchitModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rchitModule, nullptr);
            }
        };

        if (rgenModule == VK_NULL_HANDLE || rmissModule == VK_NULL_HANDLE || rchitModule == VK_NULL_HANDLE)
        {
            std::println("Warning: Failed to load Voxel GI RT shaders; disabling hardware ray tracing.");
            destroyTempModules();
            cleanup();
            return;
        }

        const auto rtPipelineRes = rhi::createVoxelGITriangleRayTracingPipeline(
            m_device,
            m_pipelineLayout,
            rgenModule,
            rmissModule,
            rchitModule,
            2u);
        destroyTempModules();

        if (!rtPipelineRes.has_value())
        {
            std::println("Warning: Failed to create Voxel GI RT triangle pipeline; disabling hardware ray tracing.");
            cleanup();
            return;
        }
        m_pipeline = rtPipelineRes.value();

        if (const auto sbtRes = m_sbt.build(m_device, m_pipeline, 1u, 1u, 1u, 0u); !sbtRes.has_value())
        {
            std::println("Warning: Failed to build Shader Binding Table; disabling hardware ray tracing.");
            cleanup();
            return;
        }

        constexpr std::array<VkDescriptorPoolSize, 4u> rtPoolSizes = {
            VkDescriptorPoolSize{
                .type            = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                .descriptorCount = MAX_FRAMES_IN_FLIGHT,
            },
            VkDescriptorPoolSize{
                .type            = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .descriptorCount = MAX_FRAMES_IN_FLIGHT,
            },
            VkDescriptorPoolSize{
                .type            = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = MAX_FRAMES_IN_FLIGHT,
            },
            VkDescriptorPoolSize{
                .type            = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = MAX_FRAMES_IN_FLIGHT * 3u,
            },
        };

        const VkDescriptorPoolCreateInfo rtPoolInfo{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = MAX_FRAMES_IN_FLIGHT,
            .poolSizeCount = static_cast<uint32_t>(rtPoolSizes.size()),
            .pPoolSizes    = rtPoolSizes.data(),
        };

        if (vkCreateDescriptorPool(vkDevice, &rtPoolInfo, nullptr, &m_descriptorPool) != VK_SUCCESS)
        {
            std::println("Warning: Failed to create RT descriptor pool; disabling hardware ray tracing.");
            cleanup();
            return;
        }

        std::array<VkDescriptorSetLayout, MAX_FRAMES_IN_FLIGHT> rtLayouts{};
        rtLayouts.fill(m_descriptorSetLayout);

        const VkDescriptorSetAllocateInfo rtAllocInfo{
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool     = m_descriptorPool,
            .descriptorSetCount = MAX_FRAMES_IN_FLIGHT,
            .pSetLayouts        = rtLayouts.data(),
        };

        if (vkAllocateDescriptorSets(vkDevice, &rtAllocInfo, m_descriptorSets.data()) != VK_SUCCESS)
        {
            std::println("Warning: Failed to allocate RT descriptor sets; disabling hardware ray tracing.");
            cleanup();
            return;
        }

        for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            const auto paramsRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = sizeof(RayTracingParamsUBO),
                .usage      = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                .memoryType = rhi::MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = "RayTracingParamsUBO",
            });
            if (!paramsRes.has_value())
            {
                std::println("Warning: Failed to create RayTracingParamsUBO buffer; disabling hardware ray tracing.");
                cleanup();
                return;
            }
            m_paramsBuffers[i] = paramsRes.value();
            m_paramsMapped[i]  = m_device->getMappedBufferData(m_paramsBuffers[i]);
            if (m_paramsMapped[i] != nullptr)
            {
                constexpr RayTracingParamsUBO defaultParams{};
                std::memcpy(m_paramsMapped[i], &defaultParams, sizeof(RayTracingParamsUBO));
            }
        }

        m_descriptorDirty.fill(true);
        m_frameCounter = 0u;
        m_rtEnabled    = true;
    }

    void VoxelGIPass::cleanup()
    {
        if (m_asBuilder)
        {
            m_asBuilder->destroyBuildResult(m_tlasResult);
        }

        destroyAllCachedBLAS();
        m_sbt.destroy();

        if (m_device != nullptr)
        {
            if (m_geoOffsetBuffer.isValid())
            {
                m_device->destroyBuffer(m_geoOffsetBuffer);
                m_geoOffsetBuffer = {};
            }

            for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                if (m_paramsBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_paramsBuffers[i]);
                    m_paramsBuffers[i] = {};
                    m_paramsMapped[i]  = nullptr;
                }
            }
        }

        destroyGIImages();

        const VkDevice vkDevice = (m_device != nullptr) ? m_device->getVkDevice() : VK_NULL_HANDLE;
        if (vkDevice != VK_NULL_HANDLE)
        {
            if (m_giSampler != VK_NULL_HANDLE)
            {
                vkDestroySampler(vkDevice, m_giSampler, nullptr);
                m_giSampler = VK_NULL_HANDLE;
            }
            if (m_pipeline != VK_NULL_HANDLE)
            {
                vkDestroyPipeline(vkDevice, m_pipeline, nullptr);
                m_pipeline = VK_NULL_HANDLE;
            }
            if (m_pipelineLayout != VK_NULL_HANDLE)
            {
                vkDestroyPipelineLayout(vkDevice, m_pipelineLayout, nullptr);
                m_pipelineLayout = VK_NULL_HANDLE;
            }
            if (m_descriptorPool != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorPool(vkDevice, m_descriptorPool, nullptr);
                m_descriptorPool = VK_NULL_HANDLE;
            }
            if (m_descriptorSetLayout != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorSetLayout(vkDevice, m_descriptorSetLayout, nullptr);
                m_descriptorSetLayout = VK_NULL_HANDLE;
            }
        }

        m_asBuilder.reset();
        m_descriptorSets.fill(VK_NULL_HANDLE);
        m_descriptorDirty.fill(true);
        m_frameCounter     = 0u;
        m_rtEnabled        = false;
        m_megaVertexBuffer = VK_NULL_HANDLE;
        m_megaIndexBuffer  = VK_NULL_HANDLE;
        m_megaVertexAddr   = 0u;
        m_megaIndexAddr    = 0u;
        m_device           = nullptr;
    }

    void VoxelGIPass::onResize(VkExtent2D extent)
    {
        if (!m_rtEnabled)
        {
            return;
        }

        destroyGIImages();
        createGIImages(extent);
        m_descriptorDirty.fill(true);
    }

    VkImageView VoxelGIPass::getGIImageView(uint32_t frameIndex) const
    {
        const uint32_t slot = frameIndex % MAX_FRAMES_IN_FLIGHT;
        if (m_device == nullptr || !m_giImageHandles[slot].isValid())
        {
            return VK_NULL_HANDLE;
        }
        return m_device->getVkImageView(m_giImageHandles[slot]);
    }

    void VoxelGIPass::createGIImages(VkExtent2D extent)
    {
        if (m_device == nullptr || extent.width == 0u || extent.height == 0u)
        {
            return;
        }

        rhi::VulkanBindless* bindless = m_device->getBindlessHeap();

        for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            const rhi::TextureDesc giDesc{
                .width      = extent.width,
                .height     = extent.height,
                .mipLevels  = 1u,
                .format     = VK_FORMAT_R16G16B16A16_SFLOAT,
                .usage      = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .debugName  = "VoxelGIOutputImage",
            };

            const auto giRes = m_device->createTexture(giDesc);
            if (!giRes.has_value())
            {
                std::println("Warning: Failed to create Voxel GI output image; skipping RT GI pass.");
                destroyGIImages();
                return;
            }
            m_giImageHandles[i] = giRes.value();

            if (bindless != nullptr && m_giSampler != VK_NULL_HANDLE)
            {
                const VkImageView giImageView = m_device->getVkImageView(m_giImageHandles[i]);
                if (giImageView != VK_NULL_HANDLE)
                {
                    m_giBindlessIndices[i] = bindless->registerSampledImage(giImageView, m_giSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                }
            }
        }
    }

    void VoxelGIPass::destroyGIImages()
    {
        if (m_device != nullptr)
        {
            rhi::VulkanBindless* bindless = m_device->getBindlessHeap();

            for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                if (bindless != nullptr && m_giBindlessIndices[i] != rhi::VulkanBindless::INVALID_BINDLESS_INDEX)
                {
                    bindless->unregisterSampledImage(m_giBindlessIndices[i]);
                    m_giBindlessIndices[i] = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
                }

                if (m_giImageHandles[i].isValid())
                {
                    m_device->destroyTexture(m_giImageHandles[i]);
                    m_giImageHandles[i] = {};
                }
            }
        }
    }

    void VoxelGIPass::destroyAllCachedBLAS()
    {
        if (m_device != nullptr)
        {
            for (auto& [chunkPtr, entry] : m_chunkBlasCache)
            {
                if (entry.blas.isValid())
                {
                    m_device->destroyAccelerationStructure(entry.blas);
                }
            }
        }
        m_chunkBlasCache.clear();
    }

    void VoxelGIPass::updateDescriptorSet(uint32_t frameIndex)
    {
        if (m_device == nullptr ||
            m_descriptorSets[frameIndex] == VK_NULL_HANDLE ||
            !m_giImageHandles[frameIndex].isValid() ||
            !m_paramsBuffers[frameIndex].isValid() ||
            !m_geoOffsetBuffer.isValid() ||
            !m_tlasResult.accelerationStructure.isValid() ||
            m_megaVertexBuffer == VK_NULL_HANDLE ||
            m_megaIndexBuffer == VK_NULL_HANDLE)
        {
            return;
        }

        const VkAccelerationStructureKHR vkTlas = m_device->getVkAccelerationStructure(m_tlasResult.accelerationStructure);
        const VkImageView giImageView           = m_device->getVkImageView(m_giImageHandles[frameIndex]);
        const VkBuffer uboBuffer                = m_device->getVkBuffer(m_paramsBuffers[frameIndex]);
        const VkBuffer offsetBuffer             = m_device->getVkBuffer(m_geoOffsetBuffer);

        if (vkTlas == VK_NULL_HANDLE || giImageView == VK_NULL_HANDLE || uboBuffer == VK_NULL_HANDLE || offsetBuffer == VK_NULL_HANDLE)
        {
            return;
        }

        const VkWriteDescriptorSetAccelerationStructureKHR asWrite{
            .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            .accelerationStructureCount = 1u,
            .pAccelerationStructures    = &vkTlas,
        };

        const VkDescriptorImageInfo giImageInfo{
            .imageView   = giImageView,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };

        const VkDescriptorBufferInfo uboInfo{
            .buffer = uboBuffer,
            .offset = 0u,
            .range  = sizeof(RayTracingParamsUBO),
        };

        const VkDescriptorBufferInfo offsetInfo{
            .buffer = offsetBuffer,
            .offset = 0u,
            .range  = VK_WHOLE_SIZE,
        };

        const VkDescriptorBufferInfo megaVbInfo{
            .buffer = m_megaVertexBuffer,
            .offset = 0u,
            .range  = VK_WHOLE_SIZE,
        };

        const VkDescriptorBufferInfo megaIbInfo{
            .buffer = m_megaIndexBuffer,
            .offset = 0u,
            .range  = VK_WHOLE_SIZE,
        };

        const std::array<VkWriteDescriptorSet, 6u> writes = {
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext           = &asWrite,
                .dstSet          = m_descriptorSets[frameIndex],
                .dstBinding      = 0u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
            },
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_descriptorSets[frameIndex],
                .dstBinding      = 1u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .pImageInfo      = &giImageInfo,
            },
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_descriptorSets[frameIndex],
                .dstBinding      = 2u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .pBufferInfo     = &uboInfo,
            },
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_descriptorSets[frameIndex],
                .dstBinding      = 3u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo     = &offsetInfo,
            },
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_descriptorSets[frameIndex],
                .dstBinding      = 4u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo     = &megaVbInfo,
            },
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_descriptorSets[frameIndex],
                .dstBinding      = 5u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo     = &megaIbInfo,
            },
        };

        vkUpdateDescriptorSets(m_device->getVkDevice(), static_cast<uint32_t>(writes.size()), writes.data(), 0u, nullptr);
        m_descriptorDirty[frameIndex] = false;
    }

    rhi::RGTextureHandle VoxelGIPass::addPass(rhi::RenderGraph& renderGraph,
                                              uint32_t frameIndex,
                                              VkExtent2D extent,
                                              const glm::mat4& viewMatrix,
                                              const glm::mat4& projMatrix,
                                              const AtmosphereParams& atmosphere,
                                              bool enabledByUser,
                                              const std::vector<Chunk*>& chunks)
    {
        const bool runRayTracing = enabledByUser &&
                                   m_rtEnabled &&
                                   m_pipeline != VK_NULL_HANDLE &&
                                   m_sbt.isValid() &&
                                   m_asBuilder != nullptr &&
                                   m_giImageHandles[frameIndex].isValid() &&
                                   extent.width > 0u &&
                                   extent.height > 0u;

        if (!runRayTracing)
        {
            return rhi::INVALID_RG_HANDLE;
        }

        const uint64_t currentFrame = ++m_frameCounter;
        const uint32_t maxInstances = static_cast<uint32_t>(std::min<uint64_t>(
            m_device->getASProperties().maxInstanceCount > 0u ? m_device->getASProperties().maxInstanceCount : MAX_RT_INSTANCES,
            MAX_RT_INSTANCES));

        // 1. Scan active chunks (front-to-back from camera) and schedule dirty/new per-chunk BLAS builds within budget
        std::vector<PendingBLASBuild> dirtyBuilds;
        std::vector<PendingBLASBuild> newBuilds;
        uint32_t validChunkCount = 0u;

        auto makePendingBuild = [this](const Chunk* chunk, const ChunkMeshKey& key) -> PendingBLASBuild
        {
            const uint32_t quadCount      = key.indexCount / 6u;
            const uint32_t vertexCount    = quadCount * 4u;
            const uint32_t primitiveCount = key.indexCount / 3u;
            return PendingBLASBuild{
                .chunkPtr = chunk,
                .key      = key,
                .slice    = {
                    .vertexAddress  = m_megaVertexAddr + key.vertexOffset,
                    .indexAddress   = m_megaIndexAddr + key.indexOffset,
                    .vertexStride   = static_cast<uint32_t>(sizeof(Vertex)),
                    .maxVertex      = vertexCount - 1u,
                    .primitiveCount = primitiveCount,
                },
                .firstVertex = static_cast<uint32_t>(key.vertexOffset / sizeof(Vertex)),
                .firstIndex  = static_cast<uint32_t>(key.indexOffset / sizeof(uint32_t)),
            };
        };

        for (const Chunk* chunk : chunks)
        {
            if (validChunkCount >= maxInstances)
            {
                break;
            }
            if (chunk == nullptr || chunk->getIndexCount() < 6u || !chunk->hasValidAllocation())
            {
                continue;
            }
            ++validChunkCount;

            const ChunkMeshKey key{
                .vertexOffset = chunk->getVertexOffset(),
                .indexOffset  = chunk->getIndexOffset(),
                .indexCount   = chunk->getIndexCount(),
            };

            const auto it = m_chunkBlasCache.find(chunk);
            if (it != m_chunkBlasCache.end())
            {
                it->second.lastSeenFrame = currentFrame;
                if (it->second.key != key && dirtyBuilds.size() < MAX_BLAS_BUILDS_PER_FRAME)
                {
                    dirtyBuilds.push_back(makePendingBuild(chunk, key));
                }
            }
            else if (newBuilds.size() < MAX_BLAS_BUILDS_PER_FRAME)
            {
                newBuilds.push_back(makePendingBuild(chunk, key));
            }
        }

        // Prioritize edited/remeshed chunks before newly streamed chunks
        std::vector<PendingBLASBuild> buildsThisFrame;
        buildsThisFrame.reserve(MAX_BLAS_BUILDS_PER_FRAME);
        for (const PendingBLASBuild& b : dirtyBuilds)
        {
            if (buildsThisFrame.size() >= MAX_BLAS_BUILDS_PER_FRAME)
            {
                break;
            }
            buildsThisFrame.push_back(b);
        }
        for (const PendingBLASBuild& b : newBuilds)
        {
            if (buildsThisFrame.size() >= MAX_BLAS_BUILDS_PER_FRAME)
            {
                break;
            }
            buildsThisFrame.push_back(b);
        }

        // Evict unloaded chunks from the BLAS cache (deferred deletion keeps other frame in flight safe)
        bool evictedAny = false;
        for (auto it = m_chunkBlasCache.begin(); it != m_chunkBlasCache.end();)
        {
            if (it->second.lastSeenFrame != currentFrame)
            {
                if (it->second.blas.isValid())
                {
                    m_device->destroyAccelerationStructure(it->second.blas);
                }
                it         = m_chunkBlasCache.erase(it);
                evictedAny = true;
            }
            else
            {
                ++it;
            }
        }

        if (m_chunkBlasCache.empty() && buildsThisFrame.empty())
        {
            if (evictedAny)
            {
                m_asBuilder->destroyBuildResult(m_tlasResult);
                if (m_geoOffsetBuffer.isValid())
                {
                    m_device->destroyBuffer(m_geoOffsetBuffer);
                    m_geoOffsetBuffer = {};
                }
                m_descriptorDirty.fill(true);
            }
            return rhi::INVALID_RG_HANDLE;
        }

        if (m_paramsMapped[frameIndex] != nullptr)
        {
            const glm::mat4 invView = glm::inverse(viewMatrix);
            const glm::vec3 avgSky  = glm::mix(atmosphere.skyHorizonColor, atmosphere.skyZenithColor, 0.5f);
            const RayTracingParamsUBO rtParams{
                .invView      = invView,
                .invProj      = glm::inverse(projMatrix),
                .cameraPos    = invView[3],
                .sunDirection = glm::vec4(atmosphere.lightDirection, 0.0f),
                .skyColor     = glm::vec4(avgSky, 1.0f),
                .frameIndex   = static_cast<uint32_t>(currentFrame),
            };
            std::memcpy(m_paramsMapped[frameIndex], &rtParams, sizeof(RayTracingParamsUBO));
        }

        const bool hasValidTLAS     = m_tlasResult.accelerationStructure.isValid() && m_geoOffsetBuffer.isValid();
        const bool needsTLASRebuild = !hasValidTLAS || !buildsThisFrame.empty() || evictedAny;

        const rhi::RGTextureHandle rgGIOutput = renderGraph.importTexture(
            "VoxelGIOutput",
            m_giImageHandles[frameIndex],
            rhi::ResourceState{
                .stageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                .accessMask = VK_ACCESS_2_NONE,
                .layout     = VK_IMAGE_LAYOUT_UNDEFINED,
            });

        renderGraph.addPass("VoxelGI_RayTracing")
            .writeTexture(rgGIOutput,
                          VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                          VK_IMAGE_LAYOUT_GENERAL)
            .setExecute([this, frameIndex, currentFrame, extent, maxInstances, needsTLASRebuild, buildsThisFrame = std::move(buildsThisFrame)](rhi::VulkanCommandList& cmd)
                        {
                            const VkCommandBuffer nativeCmd = cmd.getVkCommandBuffer();

                            // 1. Build only the small per-chunk BLASes budgeted for this frame
                            bool builtAnyBLAS = false;
                            for (const PendingBLASBuild& pending : buildsThisFrame)
                            {
                                const std::array<rhi::TriangleMeshSlice, 1u> singleSlice = {pending.slice};
                                auto blasRes                                             = m_asBuilder->buildTriangleBLAS(
                                    nativeCmd,
                                    singleSlice,
                                    VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                                    "ChunkTriangleBLAS");
                                if (!blasRes.has_value())
                                {
                                    continue;
                                }

                                // Immediately schedule scratch buffer deferred deletion
                                m_asBuilder->destroyBuildTemporaries(blasRes.value());

                                const auto existingIt = m_chunkBlasCache.find(pending.chunkPtr);
                                if (existingIt != m_chunkBlasCache.end() && existingIt->second.blas.isValid())
                                {
                                    m_device->destroyAccelerationStructure(existingIt->second.blas);
                                }

                                m_chunkBlasCache[pending.chunkPtr] = ChunkBLASEntry{
                                    .key           = pending.key,
                                    .blas          = blasRes->accelerationStructure,
                                    .firstVertex   = pending.firstVertex,
                                    .firstIndex    = pending.firstIndex,
                                    .lastSeenFrame = currentFrame,
                                };
                                builtAnyBLAS = true;
                            }

                            if (builtAnyBLAS)
                            {
                                rhi::VulkanAccelerationStructureBuilder::insertBLAStoTLASBarrier(nativeCmd);
                            }

                            // 2. Fast TLAS rebuild over cached per-chunk BLAS instances (only when scene changed)
                            if (needsTLASRebuild && !m_chunkBlasCache.empty())
                            {
                                std::vector<rhi::ChunkASInstance> instances;
                                std::vector<GeometryOffset> geoOffsets;
                                const size_t count = std::min<size_t>(m_chunkBlasCache.size(), maxInstances);
                                instances.reserve(count);
                                geoOffsets.reserve(count);

                                uint32_t instanceIdx = 0u;
                                for (const auto& [chunkPtr, entry] : m_chunkBlasCache)
                                {
                                    if (instanceIdx >= maxInstances)
                                    {
                                        break;
                                    }
                                    if (!entry.blas.isValid())
                                    {
                                        continue;
                                    }

                                    rhi::ChunkASInstance inst = rhi::ChunkASInstance::fromOffset(
                                        entry.blas,
                                        0.0f,
                                        0.0f,
                                        0.0f,
                                        instanceIdx);
                                    // Match voxel-to-world model scale (0.05f) in Renderer
                                    inst.transform[0][0] = 0.05f;
                                    inst.transform[1][1] = 0.05f;
                                    inst.transform[2][2] = 0.05f;
                                    instances.push_back(inst);

                                    geoOffsets.push_back(GeometryOffset{
                                        .firstVertex = entry.firstVertex,
                                        .firstIndex  = entry.firstIndex,
                                    });
                                    ++instanceIdx;
                                }

                                if (!instances.empty())
                                {
                                    const uint64_t offsetBytes = static_cast<uint64_t>(geoOffsets.size()) * sizeof(GeometryOffset);
                                    auto newOffsetBufRes       = m_device->createBuffer(rhi::BufferDesc{
                                        .size       = offsetBytes,
                                        .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                        .memoryType = rhi::MemoryType::HostVisible,
                                        .mapped     = true,
                                        .debugName  = "RTGeometryOffsetBuffer",
                                    });

                                    if (newOffsetBufRes.has_value())
                                    {
                                        const rhi::BufferHandle newOffsetBuffer = newOffsetBufRes.value();
                                        void* mappedOffsets                     = m_device->getMappedBufferData(newOffsetBuffer);
                                        if (mappedOffsets != nullptr)
                                        {
                                            std::memcpy(mappedOffsets, geoOffsets.data(), static_cast<size_t>(offsetBytes));

                                            auto tlasRes = m_asBuilder->buildTLAS(
                                                nativeCmd,
                                                instances,
                                                VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
                                                "VoxelSceneTLAS");
                                            if (tlasRes.has_value())
                                            {
                                                m_asBuilder->destroyBuildTemporaries(tlasRes.value());
                                                cmd.accelerationStructureBarrier();

                                                // Deferred-delete previous TLAS & offset buffer safely
                                                m_asBuilder->destroyBuildResult(m_tlasResult);
                                                if (m_geoOffsetBuffer.isValid())
                                                {
                                                    m_device->destroyBuffer(m_geoOffsetBuffer);
                                                }

                                                m_tlasResult      = tlasRes.value();
                                                m_geoOffsetBuffer = newOffsetBuffer;
                                                m_descriptorDirty.fill(true);
                                            }
                                            else
                                            {
                                                m_device->destroyBuffer(newOffsetBuffer);
                                            }
                                        }
                                        else
                                        {
                                            m_device->destroyBuffer(newOffsetBuffer);
                                        }
                                    }
                                }
                            }

                            if (m_descriptorDirty[frameIndex])
                            {
                                updateDescriptorSet(frameIndex);
                            }

                            if (!m_tlasResult.accelerationStructure.isValid() || m_descriptorDirty[frameIndex])
                            {
                                return;
                            }

                            rhi::IRayTracingCommandList& rtCmd = cmd;
                            rtCmd.bindRayTracingPipeline(m_pipeline);
                            const std::array<VkDescriptorSet, 1u> rtSets = {m_descriptorSets[frameIndex]};
                            rtCmd.bindRayTracingDescriptorSets(m_pipelineLayout, 0u, rtSets);
                            rtCmd.traceRays(m_sbt.getRegions(), extent.width, extent.height, 1u); });

        return rgGIOutput;
    }
} // namespace voxl
