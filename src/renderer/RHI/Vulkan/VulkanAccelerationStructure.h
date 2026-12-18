#pragma once

#include <array>
#include <cstdint>
#include <span>

#include <vulkan/vulkan.h>

#include "../ResourceHandle.h"
#include "../Result.h"
#include "VulkanDevice.h"

namespace voxl
{
    namespace rhi
    {
        struct VoxelAABB
        {
            float minX = 0.0f;
            float minY = 0.0f;
            float minZ = 0.0f;
            float maxX = 0.0f;
            float maxY = 0.0f;
            float maxZ = 0.0f;
        };

        static_assert(sizeof(VoxelAABB) == sizeof(VkAabbPositionsKHR), "VoxelAABB must match VkAabbPositionsKHR size");

        struct TriangleMeshSlice
        {
            VkDeviceAddress vertexAddress = 0u;
            VkDeviceAddress indexAddress  = 0u;
            uint32_t vertexStride         = 0u;
            uint32_t maxVertex            = 0u;
            uint32_t primitiveCount       = 0u;
        };

        struct ChunkASInstance
        {
            AccelerationStructureHandle blasHandle{};
            std::array<std::array<float, 4u>, 3u> transform = {
                std::array<float, 4u>{1.0f, 0.0f, 0.0f, 0.0f},
                std::array<float, 4u>{0.0f, 1.0f, 0.0f, 0.0f},
                std::array<float, 4u>{0.0f, 0.0f, 1.0f, 0.0f},
            };
            uint32_t customIndex                    = 0u;
            uint8_t mask                            = 0xFFu;
            uint32_t shaderBindingTableRecordOffset = 0u;
            VkGeometryInstanceFlagsKHR flags        = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;

            [[nodiscard]] static ChunkASInstance fromOffset(AccelerationStructureHandle blas,
                                                            float offsetX,
                                                            float offsetY,
                                                            float offsetZ,
                                                            uint32_t instanceCustomIndex = 0u,
                                                            uint8_t instanceMask         = 0xFFu)
            {
                ChunkASInstance instance{};
                instance.blasHandle      = blas;
                instance.transform[0][3] = offsetX;
                instance.transform[1][3] = offsetY;
                instance.transform[2][3] = offsetZ;
                instance.customIndex     = instanceCustomIndex;
                instance.mask            = instanceMask;
                return instance;
            }
        };

        struct ASBuildResult
        {
            AccelerationStructureHandle accelerationStructure{};
            BufferHandle scratchBuffer{};
            BufferHandle inputBuffer{};
        };

        class VulkanAccelerationStructureBuilder
        {
        public:
            explicit VulkanAccelerationStructureBuilder(VulkanDevice* device = nullptr);
            ~VulkanAccelerationStructureBuilder() = default;

            VulkanAccelerationStructureBuilder(const VulkanAccelerationStructureBuilder&)            = delete;
            VulkanAccelerationStructureBuilder& operator=(const VulkanAccelerationStructureBuilder&) = delete;

            void setDevice(VulkanDevice* device) { m_device = device; }
            [[nodiscard]] VulkanDevice* getDevice() const { return m_device; }

            [[nodiscard]] static uint64_t alignUp(uint64_t value, uint64_t alignment);

            [[nodiscard]] Result<BufferHandle> uploadAABBBuffer(std::span<const VoxelAABB> aabbs,
                                                                const char* debugName = nullptr) const;
            [[nodiscard]] Result<BufferHandle> uploadInstanceBuffer(std::span<const ChunkASInstance> instances,
                                                                    const char* debugName = nullptr) const;
            [[nodiscard]] Result<BufferHandle> createScratchBuffer(uint64_t size,
                                                                   const char* debugName = nullptr) const;
            [[nodiscard]] VkDeviceAddress getAlignedScratchAddress(BufferHandle scratchBuffer) const;

            [[nodiscard]] Result<VkAccelerationStructureBuildSizesInfoKHR> queryBLASBuildSizes(
                uint32_t aabbCount,
                VkBuildAccelerationStructureFlagsKHR buildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR) const;
            [[nodiscard]] Result<VkAccelerationStructureBuildSizesInfoKHR> queryTLASBuildSizes(
                uint32_t instanceCount,
                VkBuildAccelerationStructureFlagsKHR buildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR) const;

            [[nodiscard]] Result<ASBuildResult> buildBLAS(
                VkCommandBuffer cmdBuffer,
                std::span<const VoxelAABB> aabbs,
                VkBuildAccelerationStructureFlagsKHR buildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                const char* debugName                           = nullptr) const;
            [[nodiscard]] Result<ASBuildResult> buildTriangleBLAS(
                VkCommandBuffer cmdBuffer,
                std::span<const TriangleMeshSlice> slices,
                VkBuildAccelerationStructureFlagsKHR buildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                const char* debugName                           = nullptr) const;
            [[nodiscard]] Result<ASBuildResult> buildTLAS(
                VkCommandBuffer cmdBuffer,
                std::span<const ChunkASInstance> instances,
                VkBuildAccelerationStructureFlagsKHR buildFlags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                const char* debugName                           = nullptr) const;

            static void insertBLAStoTLASBarrier(VkCommandBuffer cmdBuffer);
            static void insertTLAStoRayTracingBarrier(VkCommandBuffer cmdBuffer);

            void destroyBuildTemporaries(ASBuildResult& result) const;
            void destroyBuildResult(ASBuildResult& result) const;

        private:
            [[nodiscard]] uint64_t getScratchAlignment() const;

            VulkanDevice* m_device = nullptr;
        };
    } // namespace rhi
} // namespace voxl
