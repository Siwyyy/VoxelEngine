#include "VoxelGIPass.h"

#include <algorithm>
#include <cstring>
#include <print>
#include <string>

#include "renderer/RHI/Vulkan/VulkanCommandList.h"
#include "utils/FileSystem.h"
#include "world/Chunk.h"

namespace voxl
{
    void VoxelGIPass::init(rhi::VulkanDevice* device, VkExtent2D extent)
    {
        m_rtEnabled = false;
        m_device    = device;

        if (m_device == nullptr || !m_device->isRayTracingSupported())
        {
            return;
        }

        const VkDevice vkDevice = m_device->getVkDevice();
        if (vkDevice == VK_NULL_HANDLE)
        {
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

        createGIImage(extent);

        constexpr std::array<VkDescriptorSetLayoutBinding, 4u> rtBindings = {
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
                .stageFlags      = VK_SHADER_STAGE_INTERSECTION_BIT_KHR,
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
        const VkShaderModule rintModule  = loadShaderModule("shaders/voxel_gi.rint.spv");
        const VkShaderModule rchitModule = loadShaderModule("shaders/voxel_gi.rchit.spv");

        auto destroyTempModules = [vkDevice, rgenModule, rmissModule, rintModule, rchitModule]()
        {
            if (rgenModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rgenModule, nullptr);
            }
            if (rmissModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rmissModule, nullptr);
            }
            if (rintModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rintModule, nullptr);
            }
            if (rchitModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rchitModule, nullptr);
            }
        };

        if (rgenModule == VK_NULL_HANDLE || rmissModule == VK_NULL_HANDLE || rintModule == VK_NULL_HANDLE || rchitModule == VK_NULL_HANDLE)
        {
            std::println("Warning: Failed to load Voxel GI RT shaders; disabling hardware ray tracing.");
            destroyTempModules();
            cleanup();
            return;
        }

        const auto rtPipelineRes = rhi::createVoxelGIRayTracingPipeline(
            m_device,
            m_pipelineLayout,
            rgenModule,
            rmissModule,
            rintModule,
            rchitModule,
            2u);
        destroyTempModules();

        if (!rtPipelineRes.has_value())
        {
            std::println("Warning: Failed to create Voxel GI RT pipeline; disabling hardware ray tracing.");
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
                .descriptorCount = MAX_FRAMES_IN_FLIGHT,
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

        m_sceneHashes.fill(0u);
        m_descriptorDirty.fill(true);
        m_frameCounter = 0u;
        m_rtEnabled    = true;
    }

    void VoxelGIPass::cleanup()
    {
        if (m_asBuilder)
        {
            for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                m_asBuilder->destroyBuildResult(m_tlasResults[i]);
                m_asBuilder->destroyBuildResult(m_blasResults[i]);
            }
        }

        m_sbt.destroy();

        if (m_device != nullptr)
        {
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

        destroyGIImage();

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
        m_sceneHashes.fill(0u);
        m_descriptorDirty.fill(true);
        m_frameCounter = 0u;
        m_rtEnabled    = false;
        m_device       = nullptr;
    }

    void VoxelGIPass::onResize(VkExtent2D extent)
    {
        if (!m_rtEnabled)
        {
            return;
        }

        destroyGIImage();
        createGIImage(extent);
        m_descriptorDirty.fill(true);
    }

    VkImageView VoxelGIPass::getGIImageView() const
    {
        if (m_device == nullptr || !m_giImageHandle.isValid())
        {
            return VK_NULL_HANDLE;
        }
        return m_device->getVkImageView(m_giImageHandle);
    }

    void VoxelGIPass::createGIImage(VkExtent2D extent)
    {
        if (m_device == nullptr || extent.width == 0u || extent.height == 0u)
        {
            return;
        }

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
            return;
        }
        m_giImageHandle = giRes.value();

        if (rhi::VulkanBindless* bindless = m_device->getBindlessHeap(); bindless != nullptr && m_giSampler != VK_NULL_HANDLE)
        {
            const VkImageView giImageView = m_device->getVkImageView(m_giImageHandle);
            if (giImageView != VK_NULL_HANDLE)
            {
                m_giBindlessIndex = bindless->registerSampledImage(giImageView, m_giSampler, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
        }
    }

    void VoxelGIPass::destroyGIImage()
    {
        if (m_device != nullptr)
        {
            if (rhi::VulkanBindless* bindless = m_device->getBindlessHeap(); bindless != nullptr && m_giBindlessIndex != rhi::VulkanBindless::INVALID_BINDLESS_INDEX)
            {
                bindless->unregisterSampledImage(m_giBindlessIndex);
                m_giBindlessIndex = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
            }

            if (m_giImageHandle.isValid())
            {
                m_device->destroyTexture(m_giImageHandle);
                m_giImageHandle = {};
            }
        }
    }

    void VoxelGIPass::updateDescriptorSet(uint32_t frameIndex)
    {
        if (m_device == nullptr ||
            m_descriptorSets[frameIndex] == VK_NULL_HANDLE ||
            !m_giImageHandle.isValid() ||
            !m_paramsBuffers[frameIndex].isValid() ||
            !m_tlasResults[frameIndex].accelerationStructure.isValid() ||
            !m_blasResults[frameIndex].inputBuffer.isValid())
        {
            return;
        }

        const VkAccelerationStructureKHR vkTlas = m_device->getVkAccelerationStructure(m_tlasResults[frameIndex].accelerationStructure);
        const VkImageView giImageView           = m_device->getVkImageView(m_giImageHandle);
        const VkBuffer uboBuffer                = m_device->getVkBuffer(m_paramsBuffers[frameIndex]);
        const VkBuffer aabbBuffer               = m_device->getVkBuffer(m_blasResults[frameIndex].inputBuffer);

        if (vkTlas == VK_NULL_HANDLE || giImageView == VK_NULL_HANDLE || uboBuffer == VK_NULL_HANDLE || aabbBuffer == VK_NULL_HANDLE)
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

        const VkDescriptorBufferInfo aabbInfo{
            .buffer = aabbBuffer,
            .offset = 0u,
            .range  = VK_WHOLE_SIZE,
        };

        const std::array<VkWriteDescriptorSet, 4u> writes = {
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
                .pBufferInfo     = &aabbInfo,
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
                                              const std::vector<Chunk*>& chunks)
    {
        const bool runRayTracing = m_rtEnabled &&
                                   m_pipeline != VK_NULL_HANDLE &&
                                   m_sbt.isValid() &&
                                   m_asBuilder != nullptr &&
                                   m_giImageHandle.isValid() &&
                                   extent.width > 0u &&
                                   extent.height > 0u;

        if (!runRayTracing)
        {
            return rhi::INVALID_RG_HANDLE;
        }

        if (m_paramsMapped[frameIndex] != nullptr)
        {
            const glm::mat4 invView = glm::inverse(viewMatrix);
            const RayTracingParamsUBO rtParams{
                .invView      = invView,
                .invProj      = glm::inverse(projMatrix),
                .cameraPos    = invView[3],
                .sunDirection = glm::vec4(glm::normalize(glm::vec3(0.45f, 0.80f, 0.38f)), 0.0f),
                .skyColor     = glm::vec4(0.42f, 0.68f, 0.96f, 1.0f),
                .frameIndex   = m_frameCounter++,
            };
            std::memcpy(m_paramsMapped[frameIndex], &rtParams, sizeof(RayTracingParamsUBO));
        }

        uint64_t rtSceneHash   = 14695981039346656037ULL;
        uint32_t activeRTCount = 0u;
        for (const Chunk* chunk : chunks)
        {
            if (chunk == nullptr || chunk->getIndexCount() == 0u || !chunk->hasValidAllocation())
            {
                continue;
            }
            const glm::vec3 pos = chunk->getPosition();
            uint32_t px         = 0u;
            uint32_t py         = 0u;
            uint32_t pz         = 0u;
            std::memcpy(&px, &pos.x, sizeof(uint32_t));
            std::memcpy(&py, &pos.y, sizeof(uint32_t));
            std::memcpy(&pz, &pos.z, sizeof(uint32_t));
            rtSceneHash = (rtSceneHash ^ px) * 1099511628211ULL;
            rtSceneHash = (rtSceneHash ^ py) * 1099511628211ULL;
            rtSceneHash = (rtSceneHash ^ pz) * 1099511628211ULL;
            ++activeRTCount;
        }
        rtSceneHash = (rtSceneHash ^ activeRTCount) * 1099511628211ULL;

        const bool needsASRebuild = !m_tlasResults[frameIndex].accelerationStructure.isValid() ||
                                    m_sceneHashes[frameIndex] != rtSceneHash;

        std::vector<rhi::VoxelAABB> rtAABBs;
        if (needsASRebuild)
        {
            rtAABBs.reserve(std::max<size_t>(activeRTCount, 1u));
            for (const Chunk* chunk : chunks)
            {
                if (chunk == nullptr || chunk->getIndexCount() == 0u || !chunk->hasValidAllocation())
                {
                    continue;
                }
                const glm::vec3 minAABB = (chunk->getPosition() - glm::vec3(0.5f)) * 0.05f;
                const glm::vec3 maxAABB = (chunk->getPosition() + glm::vec3(Chunk::CHUNK_SIZE - 0.5f)) * 0.05f;
                rtAABBs.push_back(rhi::VoxelAABB{
                    .minX = minAABB.x,
                    .minY = minAABB.y,
                    .minZ = minAABB.z,
                    .maxX = maxAABB.x,
                    .maxY = maxAABB.y,
                    .maxZ = maxAABB.z,
                });
            }

            if (rtAABBs.empty())
            {
                rtAABBs.push_back(rhi::VoxelAABB{
                    .minX = -16.0f,
                    .minY = -0.5f,
                    .minZ = -16.0f,
                    .maxX = 16.0f,
                    .maxY = 0.0f,
                    .maxZ = 16.0f,
                });
            }
        }

        const rhi::RGTextureHandle rgGIOutput = renderGraph.importTexture(
            "VoxelGIOutput",
            m_giImageHandle,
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
            .setExecute([this, frameIndex, extent, needsASRebuild, rtSceneHash, rtAABBs = std::move(rtAABBs)](rhi::VulkanCommandList& cmd)
                        {
                            const VkCommandBuffer nativeCmd = cmd.getVkCommandBuffer();

                            if (needsASRebuild && !rtAABBs.empty())
                            {
                                m_asBuilder->destroyBuildResult(m_tlasResults[frameIndex]);
                                m_asBuilder->destroyBuildResult(m_blasResults[frameIndex]);

                                auto blasRes = m_asBuilder->buildBLAS(
                                    nativeCmd,
                                    rtAABBs,
                                    VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                                    "VoxelSceneBLAS");
                                if (!blasRes.has_value())
                                {
                                    return;
                                }

                                rhi::VulkanAccelerationStructureBuilder::insertBLAStoTLASBarrier(nativeCmd);

                                const std::array<rhi::ChunkASInstance, 1u> instances = {
                                    rhi::ChunkASInstance::fromOffset(blasRes->accelerationStructure, 0.0f, 0.0f, 0.0f),
                                };
                                auto tlasRes = m_asBuilder->buildTLAS(
                                    nativeCmd,
                                    instances,
                                    VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                                    "VoxelSceneTLAS");
                                if (!tlasRes.has_value())
                                {
                                    m_asBuilder->destroyBuildResult(blasRes.value());
                                    return;
                                }

                                cmd.accelerationStructureBarrier();

                                m_blasResults[frameIndex]     = blasRes.value();
                                m_tlasResults[frameIndex]     = tlasRes.value();
                                m_sceneHashes[frameIndex]     = rtSceneHash;
                                m_descriptorDirty[frameIndex] = true;
                            }

                            if (m_descriptorDirty[frameIndex])
                            {
                                updateDescriptorSet(frameIndex);
                            }

                            if (!m_tlasResults[frameIndex].accelerationStructure.isValid() || m_descriptorDirty[frameIndex])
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
