#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include <vulkan/vulkan.h>

#include "RHITypes.h"
#include "ResourceHandle.h"

namespace voxl
{
    namespace rhi
    {
        class ICommandList
        {
        public:
            virtual ~ICommandList() = default;

            virtual void begin()                                                                        = 0;
            virtual void end()                                                                          = 0;
            virtual void queueOwnershipTransfer(ResourceVariant resource, QueueType src, QueueType dst) = 0;
            virtual void insertBreadcrumb(std::string_view markerName)                                  = 0;
        };

        class ITransferCommandList : public ICommandList
        {
        public:
            virtual void copyBuffer(BufferHandle src, BufferHandle dst, uint64_t srcOffset, uint64_t dstOffset, uint64_t size) = 0;
            virtual void fillBuffer(BufferHandle dst, uint64_t offset, uint64_t size, uint32_t data)                           = 0;
        };

        class IComputeCommandList : public ITransferCommandList
        {
        public:
            virtual void bindGlobalDescriptorHeap()                                                                                              = 0;
            virtual void bindGlobalDescriptorHeap(VkPipelineBindPoint bindPoint, VkPipelineLayout layout, uint32_t setIndex)                     = 0;
            virtual void pushConstants(VkPipelineLayout layout, VkShaderStageFlags stageFlags, uint32_t offset, uint32_t size, const void* data) = 0;
            virtual void dispatchCompute(uint32_t groupX, uint32_t groupY, uint32_t groupZ)                                                      = 0;
            virtual void dispatchComputeIndirect(BufferHandle argsBuffer, uint64_t offset)                                                       = 0;
        };

        class IGraphicsCommandList : virtual public IComputeCommandList
        {
        public:
            virtual void beginRendering(const VkRenderingInfo& renderingInfo)                                                                                                           = 0;
            virtual void endRendering()                                                                                                                                                 = 0;
            virtual void setViewport(float x, float y, float width, float height, float minDepth, float maxDepth)                                                                       = 0;
            virtual void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height)                                                                                              = 0;
            virtual void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)                                                               = 0;
            virtual void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance)                                    = 0;
            virtual void drawIndexedIndirect(BufferHandle indirectBuffer, uint64_t offset, uint32_t drawCount, uint32_t stride)                                                         = 0;
            virtual void drawIndexedIndirectCount(BufferHandle indirectBuffer, uint64_t offset, BufferHandle countBuffer, uint64_t countOffset, uint32_t maxDrawCount, uint32_t stride) = 0;
        };

        struct ShaderBindingTableRegions
        {
            VkStridedDeviceAddressRegionKHR raygen{};
            VkStridedDeviceAddressRegionKHR miss{};
            VkStridedDeviceAddressRegionKHR hit{};
            VkStridedDeviceAddressRegionKHR callable{};
        };

        struct AccelerationStructureBuildParams
        {
            VkAccelerationStructureBuildGeometryInfoKHR geometryInfo{};
            VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
        };

        class IRayTracingCommandList : virtual public IComputeCommandList
        {
        public:
            virtual void bindRayTracingPipeline(VkPipeline pipeline)                                                                               = 0;
            virtual void bindRayTracingDescriptorSets(VkPipelineLayout layout, uint32_t firstSet, std::span<const VkDescriptorSet> descriptorSets) = 0;
            virtual void buildAccelerationStructure(AccelerationStructureHandle accelerationStructure, BufferHandle scratchBuffer)                 = 0;
            virtual void buildAccelerationStructure(const AccelerationStructureBuildParams& buildParams,
                                                    AccelerationStructureHandle destinationAS,
                                                    BufferHandle scratchBuffer)                                                                    = 0;
            virtual void accelerationStructureBarrier()                                                                                            = 0;
            virtual void traceRays(const ShaderBindingTableRegions& sbtRegions, uint32_t width, uint32_t height, uint32_t depth)                   = 0;
            virtual void traceRays(uint32_t width, uint32_t height, uint32_t depth)                                                                = 0;
        };
    } // namespace rhi
} // namespace voxl
