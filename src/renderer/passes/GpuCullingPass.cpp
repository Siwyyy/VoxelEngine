#include "GpuCullingPass.h"

#include <stdexcept>

#include "GPUCullingTypes.h"
#include "core/Frustum.h"
#include "renderer/RHI/Vulkan/VulkanCommandList.h"
#include "renderer/Vertex.h"
#include "world/Chunk.h"

namespace voxl
{
    GpuCullingPass::GpuCullingPass()
    {
        m_cullDataBindlessIndices.fill(rhi::VulkanBindless::INVALID_BINDLESS_INDEX);
        m_indirectOutBindlessIndices.fill(rhi::VulkanBindless::INVALID_BINDLESS_INDEX);
    }

    void GpuCullingPass::init(rhi::VulkanDevice* device, rhi::AsyncPipelineManager* pipelineManager)
    {
        if (device == nullptr || pipelineManager == nullptr)
        {
            throw std::runtime_error("GpuCullingPass::init requires valid device and pipelineManager!");
        }

        m_device          = device;
        m_pipelineManager = pipelineManager;

        const VkDevice vkDevice = m_device->getVkDevice();

        // 1. Descriptor Set Layout, Pipeline Layout & Async Compute Pipeline
        constexpr std::array<VkDescriptorSetLayoutBinding, 4u> cullingBindings = {
            VkDescriptorSetLayoutBinding{
                .binding         = 0u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 2u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 3u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT,
            },
        };

        const VkDescriptorSetLayoutCreateInfo setLayoutInfo{
            .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = static_cast<uint32_t>(cullingBindings.size()),
            .pBindings    = cullingBindings.data(),
        };

        if (vkCreateDescriptorSetLayout(vkDevice, &setLayoutInfo, nullptr, &m_descriptorSetLayout) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create GPU culling descriptor set layout!");
        }

        constexpr VkPushConstantRange cullPushConstant{
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .offset     = 0u,
            .size       = sizeof(CullingPushConstants),
        };

        const VkPipelineLayoutCreateInfo cullLayoutInfo{
            .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount         = 1u,
            .pSetLayouts            = &m_descriptorSetLayout,
            .pushConstantRangeCount = 1u,
            .pPushConstantRanges    = &cullPushConstant,
        };

        if (vkCreatePipelineLayout(vkDevice, &cullLayoutInfo, nullptr, &m_pipelineLayout) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create GPU culling pipeline layout!");
        }

        rhi::ComputePipelineDesc compDesc{
            .stage = {
                .stage      = VK_SHADER_STAGE_COMPUTE_BIT,
                .spirvPath  = "shaders/culling.comp.spv",
                .entryPoint = "main",
            },
            .layout    = m_pipelineLayout,
            .debugName = "GPUFrustumCullingPipeline",
        };

        m_pipelineHandle = m_pipelineManager->compileComputePipelineAsync(std::move(compDesc));

        // 2. Descriptor Pool, Descriptor Sets & Per-Frame GPU Culling Buffers
        rhi::VulkanBindless* bindless = m_device->getBindlessHeap();
        const uint64_t cullDataBytes  = sizeof(ChunkCullData) * m_maxIndirectCommands;
        const uint64_t indirectBytes  = sizeof(VkDrawIndexedIndirectCommand) * m_maxIndirectCommands;
        constexpr uint64_t countBytes = sizeof(uint32_t);

        constexpr VkDescriptorPoolSize poolSize{
            .type            = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = MAX_FRAMES_IN_FLIGHT * 4u,
        };

        const VkDescriptorPoolCreateInfo poolInfo{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = MAX_FRAMES_IN_FLIGHT,
            .poolSizeCount = 1u,
            .pPoolSizes    = &poolSize,
        };

        if (vkCreateDescriptorPool(vkDevice, &poolInfo, nullptr, &m_descriptorPool) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create GPU culling descriptor pool!");
        }

        std::array<VkDescriptorSetLayout, MAX_FRAMES_IN_FLIGHT> layouts{};
        layouts.fill(m_descriptorSetLayout);

        const VkDescriptorSetAllocateInfo allocInfo{
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool     = m_descriptorPool,
            .descriptorSetCount = MAX_FRAMES_IN_FLIGHT,
            .pSetLayouts        = layouts.data(),
        };

        if (vkAllocateDescriptorSets(vkDevice, &allocInfo, m_descriptorSets.data()) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to allocate GPU culling descriptor sets!");
        }

        for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            const auto cullDataRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = cullDataBytes,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                .memoryType = rhi::MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = "ChunkCullDataBuffer",
            });
            if (!cullDataRes.has_value())
            {
                throw std::runtime_error("Failed to create ChunkCullData buffer!");
            }
            m_cullDataBuffers[i] = cullDataRes.value();
            m_cullDataMapped[i]  = m_device->getMappedBufferData(m_cullDataBuffers[i]);

            const auto indirectInRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = indirectBytes,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                .memoryType = rhi::MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = "IndirectInputBuffer",
            });
            if (!indirectInRes.has_value())
            {
                throw std::runtime_error("Failed to create incoming indirect draw buffer!");
            }
            m_indirectInputBuffers[i] = indirectInRes.value();
            m_indirectInputMapped[i]  = m_device->getMappedBufferData(m_indirectInputBuffers[i]);

            const auto indirectOutRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = indirectBytes,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                .memoryType = rhi::MemoryType::DeviceLocal,
                .mapped     = false,
                .debugName  = "IndirectOutputBuffer",
            });
            if (!indirectOutRes.has_value())
            {
                throw std::runtime_error("Failed to create compacted indirect draw buffer!");
            }
            m_indirectOutputBuffers[i] = indirectOutRes.value();

            const auto drawCountRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = countBytes,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                .memoryType = rhi::MemoryType::DeviceLocal,
                .mapped     = false,
                .debugName  = "DrawCountBuffer",
            });
            if (!drawCountRes.has_value())
            {
                throw std::runtime_error("Failed to create GPU draw count buffer!");
            }
            m_drawCountBuffers[i] = drawCountRes.value();

            const auto readbackRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = countBytes,
                .usage      = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                .memoryType = rhi::MemoryType::HostReadback,
                .mapped     = true,
                .debugName  = "DrawCountReadbackBuffer",
            });
            if (!readbackRes.has_value())
            {
                throw std::runtime_error("Failed to create draw count readback buffer!");
            }
            m_drawCountReadbackBuffers[i] = readbackRes.value();
            m_drawCountReadbackMapped[i]  = m_device->getMappedBufferData(m_drawCountReadbackBuffers[i]);

            if (m_drawCountReadbackMapped[i] != nullptr)
            {
                *static_cast<uint32_t*>(m_drawCountReadbackMapped[i]) = 0u;
            }

            const VkBuffer vkCullData    = m_device->getVkBuffer(m_cullDataBuffers[i]);
            const VkBuffer vkIndirectIn  = m_device->getVkBuffer(m_indirectInputBuffers[i]);
            const VkBuffer vkIndirectOut = m_device->getVkBuffer(m_indirectOutputBuffers[i]);
            const VkBuffer vkDrawCount   = m_device->getVkBuffer(m_drawCountBuffers[i]);

            if (bindless != nullptr)
            {
                m_cullDataBindlessIndices[i]    = bindless->registerStorageBuffer(vkCullData);
                m_indirectOutBindlessIndices[i] = bindless->registerStorageBuffer(vkIndirectOut);
            }

            const std::array<VkDescriptorBufferInfo, 4u> bufferInfos = {
                VkDescriptorBufferInfo{.buffer = vkCullData, .offset = 0u, .range = cullDataBytes},
                VkDescriptorBufferInfo{.buffer = vkIndirectIn, .offset = 0u, .range = indirectBytes},
                VkDescriptorBufferInfo{.buffer = vkIndirectOut, .offset = 0u, .range = indirectBytes},
                VkDescriptorBufferInfo{.buffer = vkDrawCount, .offset = 0u, .range = countBytes},
            };

            std::array<VkWriteDescriptorSet, 4u> writes{};
            for (uint32_t binding = 0u; binding < 4u; ++binding)
            {
                writes[binding] = VkWriteDescriptorSet{
                    .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet          = m_descriptorSets[i],
                    .dstBinding      = binding,
                    .dstArrayElement = 0u,
                    .descriptorCount = 1u,
                    .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    .pBufferInfo     = &bufferInfos[binding],
                };
            }

            vkUpdateDescriptorSets(vkDevice, writes.size(), writes.data(), 0u, nullptr);
        }
    }

    void GpuCullingPass::cleanup()
    {
        const VkDevice vkDevice = (m_device != nullptr) ? m_device->getVkDevice() : VK_NULL_HANDLE;

        m_pipelineHandle   = {};
        m_resolvedPipeline = VK_NULL_HANDLE;

        if (m_device != nullptr)
        {
            rhi::VulkanBindless* bindless = m_device->getBindlessHeap();

            for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                if (bindless != nullptr)
                {
                    if (m_cullDataBindlessIndices[i] != rhi::VulkanBindless::INVALID_BINDLESS_INDEX)
                    {
                        bindless->unregisterStorageBuffer(m_cullDataBindlessIndices[i]);
                        m_cullDataBindlessIndices[i] = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
                    }
                    if (m_indirectOutBindlessIndices[i] != rhi::VulkanBindless::INVALID_BINDLESS_INDEX)
                    {
                        bindless->unregisterStorageBuffer(m_indirectOutBindlessIndices[i]);
                        m_indirectOutBindlessIndices[i] = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
                    }
                }

                if (m_cullDataBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_cullDataBuffers[i]);
                    m_cullDataBuffers[i] = {};
                    m_cullDataMapped[i]  = nullptr;
                }
                if (m_indirectInputBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_indirectInputBuffers[i]);
                    m_indirectInputBuffers[i] = {};
                    m_indirectInputMapped[i]  = nullptr;
                }
                if (m_indirectOutputBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_indirectOutputBuffers[i]);
                    m_indirectOutputBuffers[i] = {};
                }
                if (m_drawCountBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_drawCountBuffers[i]);
                    m_drawCountBuffers[i] = {};
                }
                if (m_drawCountReadbackBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_drawCountReadbackBuffers[i]);
                    m_drawCountReadbackBuffers[i] = {};
                    m_drawCountReadbackMapped[i]  = nullptr;
                }
            }
        }

        if (vkDevice != VK_NULL_HANDLE)
        {
            if (m_pipelineLayout != VK_NULL_HANDLE)
            {
                vkDestroyPipelineLayout(vkDevice, m_pipelineLayout, nullptr);
                m_pipelineLayout = VK_NULL_HANDLE;
            }
            if (m_descriptorPool != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorPool(vkDevice, m_descriptorPool, nullptr);
                m_descriptorPool = VK_NULL_HANDLE;
                m_descriptorSets.fill(VK_NULL_HANDLE);
            }
            if (m_descriptorSetLayout != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorSetLayout(vkDevice, m_descriptorSetLayout, nullptr);
                m_descriptorSetLayout = VK_NULL_HANDLE;
            }
        }

        m_gpuCullingUsedLastFrame.fill(false);
        m_drawnChunksCount = 0u;
        m_pipelineManager  = nullptr;
        m_device           = nullptr;
    }

    void GpuCullingPass::onResize()
    {
        m_gpuCullingUsedLastFrame.fill(false);
    }

    void GpuCullingPass::resetFrameSlot(uint32_t frameIndex)
    {
        m_gpuCullingUsedLastFrame[frameIndex] = false;
    }

    GpuCullingPass::FrameOutput GpuCullingPass::prepareAndAddPasses(rhi::RenderGraph& renderGraph,
                                                                    uint32_t frameIndex,
                                                                    const Frustum& frustum,
                                                                    const glm::vec3& cameraPos,
                                                                    const std::vector<Chunk*>& chunks)
    {
        FrameOutput output{};

        if (m_device == nullptr)
        {
            return output;
        }

        if (m_resolvedPipeline == VK_NULL_HANDLE && m_pipelineManager != nullptr && m_pipelineHandle.isValid())
        {
            m_resolvedPipeline = m_pipelineManager->tryGetPipeline(m_pipelineHandle);
        }

        const bool useGpuCulling = m_device->isDrawIndirectCountSupported() &&
                                   m_resolvedPipeline != VK_NULL_HANDLE &&
                                   m_descriptorSets[frameIndex] != VK_NULL_HANDLE;

        auto* cullDataOut     = static_cast<ChunkCullData*>(m_cullDataMapped[frameIndex]);
        auto* indirectInOut   = static_cast<VkDrawIndexedIndirectCommand*>(m_indirectInputMapped[frameIndex]);
        uint32_t drawCmdCount = 0u;

        if (useGpuCulling)
        {
            for (const Chunk* chunk : chunks)
            {
                if (drawCmdCount >= m_maxIndirectCommands)
                {
                    break;
                }
                if (chunk == nullptr || chunk->getIndexCount() == 0u || !chunk->hasValidAllocation())
                {
                    continue;
                }

                const glm::vec3 minAABB = (chunk->getPosition() - glm::vec3(0.5f)) * 0.05f;
                const glm::vec3 maxAABB = (chunk->getPosition() + glm::vec3(Chunk::CHUNK_SIZE - 0.5f)) * 0.05f;

                cullDataOut[drawCmdCount] = ChunkCullData{
                    .aabbMin = glm::vec4(minAABB, 0.0f),
                    .aabbMax = glm::vec4(maxAABB, 0.0f),
                };

                indirectInOut[drawCmdCount] = VkDrawIndexedIndirectCommand{
                    .indexCount    = chunk->getIndexCount(),
                    .instanceCount = 1u,
                    .firstIndex    = static_cast<uint32_t>(chunk->getIndexOffset() / sizeof(uint32_t)),
                    .vertexOffset  = static_cast<int32_t>(chunk->getVertexOffset() / sizeof(Vertex)),
                    .firstInstance = 0u,
                };

                ++drawCmdCount;
            }

            if (drawCmdCount == 0u)
            {
                m_drawnChunksCount                    = 0u;
                m_gpuCullingUsedLastFrame[frameIndex] = false;
            }
            else
            {
                m_gpuCullingUsedLastFrame[frameIndex] = true;
            }
        }
        else
        {
            for (const Chunk* chunk : chunks)
            {
                if (drawCmdCount >= m_maxIndirectCommands)
                {
                    break;
                }
                if (chunk == nullptr || chunk->getIndexCount() == 0u || !chunk->hasValidAllocation())
                {
                    continue;
                }

                const glm::vec3 minAABB = (chunk->getPosition() - glm::vec3(0.5f)) * 0.05f;
                const glm::vec3 maxAABB = (chunk->getPosition() + glm::vec3(Chunk::CHUNK_SIZE - 0.5f)) * 0.05f;
                if (!frustum.intersectsAABB(minAABB, maxAABB))
                {
                    continue;
                }
                if (m_distanceCullingEnabled && !isWithinMaxDistanceAABB(minAABB, maxAABB, cameraPos, m_maxDrawDistance))
                {
                    continue;
                }

                indirectInOut[drawCmdCount] = VkDrawIndexedIndirectCommand{
                    .indexCount    = chunk->getIndexCount(),
                    .instanceCount = 1u,
                    .firstIndex    = static_cast<uint32_t>(chunk->getIndexOffset() / sizeof(uint32_t)),
                    .vertexOffset  = static_cast<int32_t>(chunk->getVertexOffset() / sizeof(Vertex)),
                    .firstInstance = 0u,
                };

                ++drawCmdCount;
            }

            m_drawnChunksCount                    = drawCmdCount;
            m_gpuCullingUsedLastFrame[frameIndex] = false;
        }

        output.drawCmdCount       = drawCmdCount;
        output.dispatchGpuCulling = useGpuCulling && drawCmdCount > 0u;

        if (!output.dispatchGpuCulling)
        {
            return output;
        }

        CullingPushConstants cullPushConstants{};
        const auto& frustumPlanes = frustum.getPlanes();
        for (uint32_t i = 0u; i < 6u; ++i)
        {
            cullPushConstants.frustumPlanes[i] = glm::vec4(frustumPlanes[i].normal, frustumPlanes[i].distance);
        }
        cullPushConstants.cameraPosAndMaxDist = glm::vec4(cameraPos, m_maxDrawDistance);
        cullPushConstants.objectCount         = drawCmdCount;
        cullPushConstants.flags               = m_distanceCullingEnabled ? CullingFlags::EnableDistance : CullingFlags::None;

        const rhi::RGBufferHandle rgCullData = renderGraph.importBuffer(
            "ChunkCullData",
            m_cullDataBuffers[frameIndex],
            rhi::ResourceState{
                .stageMask  = VK_PIPELINE_STAGE_2_HOST_BIT,
                .accessMask = VK_ACCESS_2_HOST_WRITE_BIT,
            });

        const rhi::RGBufferHandle rgIndirectIn = renderGraph.importBuffer(
            "IndirectDrawsIn",
            m_indirectInputBuffers[frameIndex],
            rhi::ResourceState{
                .stageMask  = VK_PIPELINE_STAGE_2_HOST_BIT,
                .accessMask = VK_ACCESS_2_HOST_WRITE_BIT,
            });

        output.rgIndirectOut = renderGraph.importBuffer(
            "IndirectDrawsOut",
            m_indirectOutputBuffers[frameIndex],
            rhi::ResourceState{
                .stageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                .accessMask = VK_ACCESS_2_NONE,
            });

        output.rgDrawCount = renderGraph.importBuffer(
            "DrawCount",
            m_drawCountBuffers[frameIndex],
            rhi::ResourceState{
                .stageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                .accessMask = VK_ACCESS_2_NONE,
            });

        renderGraph.addPass("ClearDrawCount")
            .writeBuffer(output.rgDrawCount, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)
            .setExecute([this, frameIndex](rhi::VulkanCommandList& cmd)
                        { cmd.fillBuffer(m_drawCountBuffers[frameIndex], 0u, sizeof(uint32_t), 0u); });

        renderGraph.addPass("GPUFrustumCulling")
            .readBuffer(rgCullData, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT)
            .readBuffer(rgIndirectIn, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT)
            .writeBuffer(output.rgIndirectOut, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT)
            .writeBuffer(output.rgDrawCount, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT)
            .setExecute([this, frameIndex, cullPushConstants, drawCmdCount](rhi::VulkanCommandList& cmd)
                        {
                            const VkCommandBuffer nativeCmd = cmd.getVkCommandBuffer();
                            vkCmdBindPipeline(nativeCmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_resolvedPipeline);
                            vkCmdBindDescriptorSets(nativeCmd,
                                                    VK_PIPELINE_BIND_POINT_COMPUTE,
                                                    m_pipelineLayout,
                                                    0u,
                                                    1u,
                                                    &m_descriptorSets[frameIndex],
                                                    0u,
                                                    nullptr);
                            cmd.pushConstants(m_pipelineLayout,
                                              VK_SHADER_STAGE_COMPUTE_BIT,
                                              0u,
                                              sizeof(CullingPushConstants),
                                              &cullPushConstants);

                            const uint32_t groupCountX = (drawCmdCount + CULLING_WORKGROUP_SIZE_X - 1u) / CULLING_WORKGROUP_SIZE_X;
                            cmd.dispatchCompute(groupCountX, 1u, 1u); });

        return output;
    }

    bool GpuCullingPass::isWithinMaxDistanceAABB(const glm::vec3& aabbMin,
                                                 const glm::vec3& aabbMax,
                                                 const glm::vec3& cameraPos,
                                                 float maxDistance)
    {
        if (maxDistance <= 0.0f)
        {
            return true;
        }
        const glm::vec3 closestPoint = glm::clamp(cameraPos, aabbMin, aabbMax);
        const glm::vec3 delta        = closestPoint - cameraPos;
        return glm::dot(delta, delta) <= (maxDistance * maxDistance);
    }

    void GpuCullingPass::recordDraw(rhi::VulkanCommandList& cmd, uint32_t frameIndex, const FrameOutput& frameOutput) const
    {
        if (frameOutput.drawCmdCount == 0u)
        {
            return;
        }

        if (frameOutput.dispatchGpuCulling)
        {
            cmd.drawIndexedIndirectCount(m_indirectOutputBuffers[frameIndex],
                                         0u,
                                         m_drawCountBuffers[frameIndex],
                                         0u,
                                         frameOutput.drawCmdCount,
                                         sizeof(VkDrawIndexedIndirectCommand));
        }
        else
        {
            cmd.drawIndexedIndirect(m_indirectInputBuffers[frameIndex],
                                    0u,
                                    frameOutput.drawCmdCount,
                                    sizeof(VkDrawIndexedIndirectCommand));
        }
    }

    void GpuCullingPass::recordReadbackCopy(rhi::IGraphicsCommandList* cmdList, uint32_t frameIndex, const FrameOutput& frameOutput) const
    {
        if (!frameOutput.dispatchGpuCulling || m_device == nullptr || cmdList == nullptr)
        {
            return;
        }

        const auto* vkCmdList       = static_cast<const rhi::VulkanCommandList*>(cmdList);
        const VkCommandBuffer vkCmd = vkCmdList->getVkCommandBuffer();

        const VkBufferMemoryBarrier2 preCopyBarrier{
            .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask        = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .srcAccessMask       = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            .dstStageMask        = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            .dstAccessMask       = VK_ACCESS_2_TRANSFER_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer              = m_device->getVkBuffer(m_drawCountBuffers[frameIndex]),
            .offset              = 0u,
            .size                = sizeof(uint32_t),
        };
        const VkDependencyInfo preCopyDep{
            .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .bufferMemoryBarrierCount = 1u,
            .pBufferMemoryBarriers    = &preCopyBarrier,
        };
        vkCmdPipelineBarrier2(vkCmd, &preCopyDep);

        cmdList->copyBuffer(m_drawCountBuffers[frameIndex], m_drawCountReadbackBuffers[frameIndex], 0u, 0u, sizeof(uint32_t));

        const VkBufferMemoryBarrier2 postCopyBarrier{
            .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask        = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            .srcAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask        = VK_PIPELINE_STAGE_2_HOST_BIT,
            .dstAccessMask       = VK_ACCESS_2_HOST_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer              = m_device->getVkBuffer(m_drawCountReadbackBuffers[frameIndex]),
            .offset              = 0u,
            .size                = sizeof(uint32_t),
        };
        const VkDependencyInfo postCopyDep{
            .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .bufferMemoryBarrierCount = 1u,
            .pBufferMemoryBarriers    = &postCopyBarrier,
        };
        vkCmdPipelineBarrier2(vkCmd, &postCopyDep);
    }

    void GpuCullingPass::readbackDrawCount(uint32_t frameIndex)
    {
        if (m_gpuCullingUsedLastFrame[frameIndex] && m_drawCountReadbackMapped[frameIndex] != nullptr)
        {
            m_drawnChunksCount = *static_cast<const uint32_t*>(m_drawCountReadbackMapped[frameIndex]);
        }
    }

    void GpuCullingPass::setDistanceCulling(bool enabled, float maxDistance)
    {
        m_distanceCullingEnabled = enabled;
        m_maxDrawDistance        = maxDistance;
    }
} // namespace voxl
