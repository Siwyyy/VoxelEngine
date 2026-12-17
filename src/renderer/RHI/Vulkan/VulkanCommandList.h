#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include <vulkan/vulkan.h>

#include "../ICommandList.h"

namespace voxl
{
    namespace rhi
    {
        class VulkanDevice;

        class VulkanCommandList final : public IGraphicsCommandList, public IRayTracingCommandList
        {
        public:
            VulkanCommandList() = default;
            VulkanCommandList(VulkanDevice* device, VkCommandBuffer commandBuffer, QueueType queueType);
            ~VulkanCommandList() override = default;

            void reset(VkCommandBuffer commandBuffer, QueueType queueType);

            // ICommandList
            void begin() override;
            void end() override;
            void queueOwnershipTransfer(ResourceVariant resource, QueueType src, QueueType dst) override;
            void insertBreadcrumb(std::string_view markerName) override;

            // ITransferCommandList
            void copyBuffer(BufferHandle src, BufferHandle dst, uint64_t srcOffset, uint64_t dstOffset, uint64_t size) override;
            void fillBuffer(BufferHandle dst, uint64_t offset, uint64_t size, uint32_t data) override;

            // IComputeCommandList
            void bindGlobalDescriptorHeap() override;
            void bindGlobalDescriptorHeap(VkPipelineBindPoint bindPoint, VkPipelineLayout layout, uint32_t setIndex) override;
            void pushConstants(VkPipelineLayout layout, VkShaderStageFlags stageFlags, uint32_t offset, uint32_t size, const void* data) override;
            void dispatchCompute(uint32_t groupX, uint32_t groupY, uint32_t groupZ) override;
            void dispatchComputeIndirect(BufferHandle argsBuffer, uint64_t offset) override;

            // IGraphicsCommandList
            void beginRendering(const VkRenderingInfo& renderingInfo) override;
            void endRendering() override;
            void setViewport(float x, float y, float width, float height, float minDepth, float maxDepth) override;
            void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) override;
            void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) override;
            void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) override;
            void drawIndexedIndirect(BufferHandle indirectBuffer, uint64_t offset, uint32_t drawCount, uint32_t stride) override;
            void drawIndexedIndirectCount(BufferHandle indirectBuffer, uint64_t offset, BufferHandle countBuffer, uint64_t countOffset, uint32_t maxDrawCount, uint32_t stride) override;

            // IRayTracingCommandList
            void bindRayTracingPipeline(VkPipeline pipeline) override;
            void bindRayTracingDescriptorSets(VkPipelineLayout layout, uint32_t firstSet, std::span<const VkDescriptorSet> descriptorSets) override;
            void buildAccelerationStructure(AccelerationStructureHandle accelerationStructure, BufferHandle scratchBuffer) override;
            void buildAccelerationStructure(const AccelerationStructureBuildParams& buildParams,
                                            AccelerationStructureHandle destinationAS,
                                            BufferHandle scratchBuffer) override;
            void accelerationStructureBarrier() override;
            void traceRays(const ShaderBindingTableRegions& sbtRegions, uint32_t width, uint32_t height, uint32_t depth) override;
            void traceRays(uint32_t width, uint32_t height, uint32_t depth) override;

            [[nodiscard]] VkCommandBuffer getVkCommandBuffer() const { return m_commandBuffer; }
            [[nodiscard]] QueueType getQueueType() const { return m_queueType; }

        private:
            VulkanDevice* m_device          = nullptr;
            VkCommandBuffer m_commandBuffer = VK_NULL_HANDLE;
            QueueType m_queueType           = QueueType::Graphics;
        };
    } // namespace rhi
} // namespace voxl
