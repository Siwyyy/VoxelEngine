#include "VulkanCommandList.h"

#include <string>
#include <variant>

#include "VulkanDevice.h"
#include "VulkanSync.h"

namespace voxl
{
    namespace rhi
    {
        VulkanCommandList::VulkanCommandList(VulkanDevice* device, VkCommandBuffer commandBuffer, QueueType queueType)
            : m_device(device), m_commandBuffer(commandBuffer), m_queueType(queueType)
        {
        }

        void VulkanCommandList::reset(VkCommandBuffer commandBuffer, QueueType queueType)
        {
            m_commandBuffer = commandBuffer;
            m_queueType     = queueType;
        }

        void VulkanCommandList::begin()
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            const VkCommandBufferBeginInfo beginInfo{
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            };
            vkBeginCommandBuffer(m_commandBuffer, &beginInfo);
        }

        void VulkanCommandList::end()
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            vkEndCommandBuffer(m_commandBuffer);
        }

        void VulkanCommandList::queueOwnershipTransfer(ResourceVariant resource, QueueType src, QueueType dst)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr)
            {
                return;
            }

            const uint32_t srcQueueFamily = m_device->getQueueFamilyIndex(src);
            const uint32_t dstQueueFamily = m_device->getQueueFamilyIndex(dst);
            if (srcQueueFamily == dstQueueFamily)
            {
                return;
            }

            const bool isRelease = (m_queueType == src);

            std::visit(
                [this, srcQueueFamily, dstQueueFamily, isRelease](const auto& handle)
                {
                    using HandleT = std::decay_t<decltype(handle)>;
                    if constexpr (std::is_same_v<HandleT, BufferHandle>)
                    {
                        const VkBuffer vkBuffer = m_device->getVkBuffer(handle);
                        if (vkBuffer == VK_NULL_HANDLE)
                        {
                            return;
                        }

                        const BufferQueueTransferDesc desc{
                            .buffer         = vkBuffer,
                            .offset         = 0u,
                            .size           = VK_WHOLE_SIZE,
                            .srcQueueFamily = srcQueueFamily,
                            .dstQueueFamily = dstQueueFamily,
                            .srcStage       = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            .srcAccess      = VK_ACCESS_2_MEMORY_WRITE_BIT,
                            .dstStage       = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            .dstAccess      = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                        };

                        if (isRelease)
                        {
                            VulkanQueueTransfer::recordBufferRelease(m_commandBuffer, desc);
                        }
                        else
                        {
                            VulkanQueueTransfer::recordBufferAcquire(m_commandBuffer, desc);
                        }
                    }
                    else if constexpr (std::is_same_v<HandleT, TextureHandle>)
                    {
                        const VkImage vkImage = m_device->getVkImage(handle);
                        if (vkImage == VK_NULL_HANDLE)
                        {
                            return;
                        }

                        const ImageQueueTransferDesc desc{
                            .image            = vkImage,
                            .subresourceRange = {
                                .aspectMask     = m_device->getTextureAspectMask(handle),
                                .baseMipLevel   = 0u,
                                .levelCount     = VK_REMAINING_MIP_LEVELS,
                                .baseArrayLayer = 0u,
                                .layerCount     = VK_REMAINING_ARRAY_LAYERS,
                            },
                            .oldLayout      = VK_IMAGE_LAYOUT_GENERAL,
                            .newLayout      = VK_IMAGE_LAYOUT_GENERAL,
                            .srcQueueFamily = srcQueueFamily,
                            .dstQueueFamily = dstQueueFamily,
                            .srcStage       = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            .srcAccess      = VK_ACCESS_2_MEMORY_WRITE_BIT,
                            .dstStage       = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            .dstAccess      = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                        };

                        if (isRelease)
                        {
                            VulkanQueueTransfer::recordImageRelease(m_commandBuffer, desc);
                        }
                        else
                        {
                            VulkanQueueTransfer::recordImageAcquire(m_commandBuffer, desc);
                        }
                    }
                },
                resource);
        }

        void VulkanCommandList::insertBreadcrumb(std::string_view markerName)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr)
            {
                return;
            }

            const VkInstance instance = m_device->getVkInstance();
            if (instance == VK_NULL_HANDLE)
            {
                return;
            }

            const auto func = reinterpret_cast<PFN_vkCmdInsertDebugUtilsLabelEXT>(
                vkGetInstanceProcAddr(instance, "vkCmdInsertDebugUtilsLabelEXT"));
            if (func == nullptr)
            {
                return;
            }

            const std::string labelText(markerName);
            const VkDebugUtilsLabelEXT label{
                .sType      = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
                .pLabelName = labelText.c_str(),
                .color      = {0.2f, 0.7f, 1.0f, 1.0f},
            };
            func(m_commandBuffer, &label);
        }

        void VulkanCommandList::copyBuffer(BufferHandle src, BufferHandle dst, uint64_t srcOffset, uint64_t dstOffset, uint64_t size)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || size == 0u)
            {
                return;
            }

            const VkBuffer vkSrc = m_device->getVkBuffer(src);
            const VkBuffer vkDst = m_device->getVkBuffer(dst);
            if (vkSrc == VK_NULL_HANDLE || vkDst == VK_NULL_HANDLE)
            {
                return;
            }

            const VkBufferCopy copyRegion{
                .srcOffset = srcOffset,
                .dstOffset = dstOffset,
                .size      = size,
            };
            vkCmdCopyBuffer(m_commandBuffer, vkSrc, vkDst, 1u, &copyRegion);
        }

        void VulkanCommandList::fillBuffer(BufferHandle dst, uint64_t offset, uint64_t size, uint32_t data)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || size == 0u)
            {
                return;
            }

            const VkBuffer vkDst = m_device->getVkBuffer(dst);
            if (vkDst == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdFillBuffer(m_commandBuffer, vkDst, offset, size, data);
        }

        void VulkanCommandList::bindGlobalDescriptorHeap()
        {
            // Vulkan requires a VkPipelineBindPoint, VkPipelineLayout, and set index to bind a descriptor set.
            // Use bindGlobalDescriptorHeap(VkPipelineBindPoint, VkPipelineLayout, uint32_t) when binding in Vulkan.
        }

        void VulkanCommandList::bindGlobalDescriptorHeap(VkPipelineBindPoint bindPoint, VkPipelineLayout layout, uint32_t setIndex)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || layout == VK_NULL_HANDLE)
            {
                return;
            }

            if (bindPoint == VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR && !m_device->isRayTracingSupported())
            {
                return;
            }

            const VulkanBindless* bindless = m_device->getBindlessHeap();
            if (bindless == nullptr || !bindless->isInitialized())
            {
                return;
            }

            const VkDescriptorSet descriptorSet = bindless->getDescriptorSet();
            vkCmdBindDescriptorSets(m_commandBuffer, bindPoint, layout, setIndex, 1u, &descriptorSet, 0u, nullptr);
        }

        void VulkanCommandList::pushConstants(VkPipelineLayout layout, VkShaderStageFlags stageFlags, uint32_t offset, uint32_t size, const void* data)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || layout == VK_NULL_HANDLE || data == nullptr || size == 0u)
            {
                return;
            }

            vkCmdPushConstants(m_commandBuffer, layout, stageFlags, offset, size, data);
        }

        void VulkanCommandList::dispatchCompute(uint32_t groupX, uint32_t groupY, uint32_t groupZ)
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdDispatch(m_commandBuffer, groupX, groupY, groupZ);
        }

        void VulkanCommandList::dispatchComputeIndirect(BufferHandle argsBuffer, uint64_t offset)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr)
            {
                return;
            }

            const VkBuffer vkArgs = m_device->getVkBuffer(argsBuffer);
            if (vkArgs == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdDispatchIndirect(m_commandBuffer, vkArgs, offset);
        }

        void VulkanCommandList::beginRendering(const VkRenderingInfo& renderingInfo)
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdBeginRendering(m_commandBuffer, &renderingInfo);
        }

        void VulkanCommandList::endRendering()
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdEndRendering(m_commandBuffer);
        }

        void VulkanCommandList::setViewport(float x, float y, float width, float height, float minDepth, float maxDepth)
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            const VkViewport viewport{
                .x        = x,
                .y        = y,
                .width    = width,
                .height   = height,
                .minDepth = minDepth,
                .maxDepth = maxDepth,
            };
            vkCmdSetViewport(m_commandBuffer, 0u, 1u, &viewport);
        }

        void VulkanCommandList::setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height)
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            const VkRect2D scissor{
                .offset = {.x = x, .y = y},
                .extent = {.width = width, .height = height},
            };
            vkCmdSetScissor(m_commandBuffer, 0u, 1u, &scissor);
        }

        void VulkanCommandList::draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdDraw(m_commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
        }

        void VulkanCommandList::drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance)
        {
            if (m_commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdDrawIndexed(m_commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
        }

        void VulkanCommandList::drawIndexedIndirect(BufferHandle indirectBuffer, uint64_t offset, uint32_t drawCount, uint32_t stride)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || drawCount == 0u)
            {
                return;
            }

            const VkBuffer vkIndirect = m_device->getVkBuffer(indirectBuffer);
            if (vkIndirect == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdDrawIndexedIndirect(m_commandBuffer, vkIndirect, offset, drawCount, stride);
        }

        void VulkanCommandList::drawIndexedIndirectCount(BufferHandle indirectBuffer, uint64_t offset, BufferHandle countBuffer, uint64_t countOffset, uint32_t maxDrawCount, uint32_t stride)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || maxDrawCount == 0u || !m_device->isDrawIndirectCountSupported())
            {
                return;
            }

            const VkBuffer vkIndirect = m_device->getVkBuffer(indirectBuffer);
            const VkBuffer vkCount    = m_device->getVkBuffer(countBuffer);
            if (vkIndirect == VK_NULL_HANDLE || vkCount == VK_NULL_HANDLE)
            {
                return;
            }

            vkCmdDrawIndexedIndirectCount(m_commandBuffer, vkIndirect, offset, vkCount, countOffset, maxDrawCount, stride);
        }

        void VulkanCommandList::bindRayTracingPipeline(VkPipeline pipeline)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || pipeline == VK_NULL_HANDLE || !m_device->isRayTracingSupported())
            {
                return;
            }

            vkCmdBindPipeline(m_commandBuffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
        }

        void VulkanCommandList::bindRayTracingDescriptorSets(VkPipelineLayout layout, uint32_t firstSet, std::span<const VkDescriptorSet> descriptorSets)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || layout == VK_NULL_HANDLE || descriptorSets.empty() || !m_device->isRayTracingSupported())
            {
                return;
            }

            vkCmdBindDescriptorSets(
                m_commandBuffer,
                VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,
                layout,
                firstSet,
                static_cast<uint32_t>(descriptorSets.size()),
                descriptorSets.data(),
                0u,
                nullptr);
        }

        void VulkanCommandList::buildAccelerationStructure(AccelerationStructureHandle /*accelerationStructure*/, BufferHandle /*scratchBuffer*/)
        {
            // Compatibility overload; use buildAccelerationStructure(buildParams, destinationAS, scratchBuffer) for Phase 6 builds.
        }

        void VulkanCommandList::buildAccelerationStructure(const AccelerationStructureBuildParams& buildParams,
                                                           AccelerationStructureHandle destinationAS,
                                                           BufferHandle scratchBuffer)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || !m_device->isRayTracingSupported())
            {
                return;
            }

            const VulkanRTFunctions& rtFuncs = m_device->getRTFunctions();
            if (rtFuncs.vkCmdBuildAccelerationStructuresKHR == nullptr)
            {
                return;
            }

            const VkAccelerationStructureKHR vkDestinationAS = m_device->getVkAccelerationStructure(destinationAS);
            const VkDeviceAddress scratchAddress             = m_device->getBufferDeviceAddress(scratchBuffer);
            if (vkDestinationAS == VK_NULL_HANDLE || scratchAddress == 0u)
            {
                return;
            }

            VkAccelerationStructureBuildGeometryInfoKHR geometryInfo = buildParams.geometryInfo;
            geometryInfo.sType                                       = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
            geometryInfo.dstAccelerationStructure                    = vkDestinationAS;
            geometryInfo.scratchData.deviceAddress                   = scratchAddress;

            const VkAccelerationStructureBuildRangeInfoKHR* rangeInfoPtr = &buildParams.rangeInfo;
            rtFuncs.vkCmdBuildAccelerationStructuresKHR(m_commandBuffer, 1u, &geometryInfo, &rangeInfoPtr);
        }

        void VulkanCommandList::accelerationStructureBarrier()
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || !m_device->isRayTracingSupported())
            {
                return;
            }

            const VkMemoryBarrier2 barrier{
                .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                .srcStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                .dstStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            };

            const VkDependencyInfo dependencyInfo{
                .sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                .memoryBarrierCount = 1u,
                .pMemoryBarriers    = &barrier,
            };

            vkCmdPipelineBarrier2(m_commandBuffer, &dependencyInfo);
        }

        void VulkanCommandList::traceRays(const ShaderBindingTableRegions& sbtRegions, uint32_t width, uint32_t height, uint32_t depth)
        {
            if (m_commandBuffer == VK_NULL_HANDLE || m_device == nullptr || !m_device->isRayTracingSupported() || width == 0u || height == 0u || depth == 0u)
            {
                return;
            }

            const VulkanRTFunctions& rtFuncs = m_device->getRTFunctions();
            if (rtFuncs.vkCmdTraceRaysKHR == nullptr)
            {
                return;
            }

            rtFuncs.vkCmdTraceRaysKHR(
                m_commandBuffer,
                &sbtRegions.raygen,
                &sbtRegions.miss,
                &sbtRegions.hit,
                &sbtRegions.callable,
                width,
                height,
                depth);
        }

        void VulkanCommandList::traceRays(uint32_t /*width*/, uint32_t /*height*/, uint32_t /*depth*/)
        {
            // Compatibility overload; use traceRays(sbtRegions, width, height, depth) for Phase 6 ray tracing dispatch.
        }
    } // namespace rhi
} // namespace voxl
