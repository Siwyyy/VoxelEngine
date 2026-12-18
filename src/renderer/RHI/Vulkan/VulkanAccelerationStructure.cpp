#include "VulkanAccelerationStructure.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace voxl
{
    namespace rhi
    {
        VulkanAccelerationStructureBuilder::VulkanAccelerationStructureBuilder(VulkanDevice* device)
            : m_device(device)
        {
        }

        uint64_t VulkanAccelerationStructureBuilder::alignUp(uint64_t value, uint64_t alignment)
        {
            if (alignment <= 1u)
            {
                return value;
            }
            return (value + alignment - 1u) & ~(alignment - 1u);
        }

        uint64_t VulkanAccelerationStructureBuilder::getScratchAlignment() const
        {
            if (m_device == nullptr)
            {
                return 256u;
            }
            const uint32_t hwAlignment = m_device->getASProperties().minAccelerationStructureScratchOffsetAlignment;
            return hwAlignment > 0u ? static_cast<uint64_t>(hwAlignment) : 256u;
        }

        Result<BufferHandle> VulkanAccelerationStructureBuilder::uploadAABBBuffer(std::span<const VoxelAABB> aabbs,
                                                                                  const char* debugName) const
        {
            if (m_device == nullptr || aabbs.empty())
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const uint64_t byteSize = static_cast<uint64_t>(aabbs.size()) * sizeof(VoxelAABB);
            const BufferDesc desc{
                .size       = byteSize,
                .usage      = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                .memoryType = MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = debugName,
            };

            RHI_TRY_ASSIGN(const BufferHandle aabbBuffer, m_device->createBuffer(desc));

            void* mapped = m_device->getMappedBufferData(aabbBuffer);
            if (mapped == nullptr)
            {
                m_device->destroyBuffer(aabbBuffer);
                return std::unexpected(RHIError::InitializationFailed);
            }

            std::memcpy(mapped, aabbs.data(), static_cast<size_t>(byteSize));
            return aabbBuffer;
        }

        Result<BufferHandle> VulkanAccelerationStructureBuilder::uploadInstanceBuffer(std::span<const ChunkASInstance> instances,
                                                                                      const char* debugName) const
        {
            if (m_device == nullptr || instances.empty())
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            std::vector<VkAccelerationStructureInstanceKHR> vkInstances;
            vkInstances.reserve(instances.size());

            for (const ChunkASInstance& inst : instances)
            {
                const VkDeviceAddress blasAddress = m_device->getAccelerationStructureDeviceAddress(inst.blasHandle);
                if (blasAddress == 0u)
                {
                    return std::unexpected(RHIError::InvalidHandle);
                }

                VkAccelerationStructureInstanceKHR vkInst{};
                for (uint32_t row = 0u; row < 3u; ++row)
                {
                    for (uint32_t col = 0u; col < 4u; ++col)
                    {
                        vkInst.transform.matrix[row][col] = inst.transform[row][col];
                    }
                }
                vkInst.instanceCustomIndex                    = inst.customIndex & 0x00FFFFFFu;
                vkInst.mask                                   = inst.mask;
                vkInst.instanceShaderBindingTableRecordOffset = inst.shaderBindingTableRecordOffset & 0x00FFFFFFu;
                vkInst.flags                                  = static_cast<uint32_t>(inst.flags) & 0xFFu;
                vkInst.accelerationStructureReference         = blasAddress;
                vkInstances.push_back(vkInst);
            }

            const uint64_t byteSize = static_cast<uint64_t>(vkInstances.size()) * sizeof(VkAccelerationStructureInstanceKHR);
            const BufferDesc desc{
                .size       = byteSize,
                .usage      = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                .memoryType = MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = debugName,
            };

            RHI_TRY_ASSIGN(const BufferHandle instanceBuffer, m_device->createBuffer(desc));

            void* mapped = m_device->getMappedBufferData(instanceBuffer);
            if (mapped == nullptr)
            {
                m_device->destroyBuffer(instanceBuffer);
                return std::unexpected(RHIError::InitializationFailed);
            }

            std::memcpy(mapped, vkInstances.data(), static_cast<size_t>(byteSize));
            return instanceBuffer;
        }

        Result<BufferHandle> VulkanAccelerationStructureBuilder::createScratchBuffer(uint64_t size,
                                                                                     const char* debugName) const
        {
            if (m_device == nullptr || size == 0u)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const uint64_t alignment  = getScratchAlignment();
            const uint64_t paddedSize = size + (alignment > 1u ? (alignment - 1u) : 0u);
            const BufferDesc desc{
                .size       = paddedSize,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                .memoryType = MemoryType::DeviceLocal,
                .mapped     = false,
                .debugName  = debugName,
            };

            return m_device->createBuffer(desc);
        }

        VkDeviceAddress VulkanAccelerationStructureBuilder::getAlignedScratchAddress(BufferHandle scratchBuffer) const
        {
            if (m_device == nullptr || !scratchBuffer.isValid())
            {
                return 0u;
            }
            const VkDeviceAddress rawAddress = m_device->getBufferDeviceAddress(scratchBuffer);
            if (rawAddress == 0u)
            {
                return 0u;
            }
            return alignUp(rawAddress, getScratchAlignment());
        }

        Result<VkAccelerationStructureBuildSizesInfoKHR> VulkanAccelerationStructureBuilder::queryBLASBuildSizes(
            uint32_t aabbCount,
            VkBuildAccelerationStructureFlagsKHR buildFlags) const
        {
            if (m_device == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const auto& rtFuncs = m_device->getRTFunctions();
            if (rtFuncs.vkGetAccelerationStructureBuildSizesKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            VkAccelerationStructureGeometryAabbsDataKHR aabbsData{
                .sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR,
                .stride = sizeof(VoxelAABB),
            };

            VkAccelerationStructureGeometryKHR geometry{
                .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                .geometryType = VK_GEOMETRY_TYPE_AABBS_KHR,
                .flags        = VK_GEOMETRY_OPAQUE_BIT_KHR,
            };
            geometry.geometry.aabbs = aabbsData;

            const VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
                .sType         = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
                .type          = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                .flags         = buildFlags,
                .mode          = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
                .geometryCount = 1u,
                .pGeometries   = &geometry,
            };

            VkAccelerationStructureBuildSizesInfoKHR buildSizes{
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
            };
            rtFuncs.vkGetAccelerationStructureBuildSizesKHR(
                m_device->getVkDevice(),
                VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                &buildInfo,
                &aabbCount,
                &buildSizes);

            return buildSizes;
        }

        Result<VkAccelerationStructureBuildSizesInfoKHR> VulkanAccelerationStructureBuilder::queryTLASBuildSizes(
            uint32_t instanceCount,
            VkBuildAccelerationStructureFlagsKHR buildFlags) const
        {
            if (m_device == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const auto& rtFuncs = m_device->getRTFunctions();
            if (rtFuncs.vkGetAccelerationStructureBuildSizesKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            VkAccelerationStructureGeometryInstancesDataKHR instancesData{
                .sType           = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
                .arrayOfPointers = VK_FALSE,
            };

            VkAccelerationStructureGeometryKHR geometry{
                .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
                .flags        = VK_GEOMETRY_OPAQUE_BIT_KHR,
            };
            geometry.geometry.instances = instancesData;

            const VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
                .sType         = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
                .type          = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                .flags         = buildFlags,
                .mode          = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
                .geometryCount = 1u,
                .pGeometries   = &geometry,
            };

            VkAccelerationStructureBuildSizesInfoKHR buildSizes{
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
            };
            rtFuncs.vkGetAccelerationStructureBuildSizesKHR(
                m_device->getVkDevice(),
                VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                &buildInfo,
                &instanceCount,
                &buildSizes);

            return buildSizes;
        }

        Result<ASBuildResult> VulkanAccelerationStructureBuilder::buildBLAS(
            VkCommandBuffer cmdBuffer,
            std::span<const VoxelAABB> aabbs,
            VkBuildAccelerationStructureFlagsKHR buildFlags,
            const char* debugName) const
        {
            if (m_device == nullptr || cmdBuffer == VK_NULL_HANDLE || aabbs.empty())
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const auto& rtFuncs = m_device->getRTFunctions();
            if (rtFuncs.vkCmdBuildAccelerationStructuresKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const uint32_t primitiveCount = static_cast<uint32_t>(aabbs.size());
            RHI_TRY_ASSIGN(const VkAccelerationStructureBuildSizesInfoKHR buildSizes,
                           queryBLASBuildSizes(primitiveCount, buildFlags));

            ASBuildResult result{};
            auto aabbBufferRes = uploadAABBBuffer(aabbs, debugName);
            if (!aabbBufferRes.has_value())
            {
                return std::unexpected(aabbBufferRes.error());
            }
            result.inputBuffer = aabbBufferRes.value();

            auto blasRes = m_device->createAccelerationStructure(AccelerationStructureDesc{
                .type      = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                .size      = buildSizes.accelerationStructureSize,
                .debugName = debugName,
            });
            if (!blasRes.has_value())
            {
                destroyBuildResult(result);
                return std::unexpected(blasRes.error());
            }
            result.accelerationStructure = blasRes.value();

            const uint64_t scratchSize = std::max<uint64_t>(buildSizes.buildScratchSize, 1u);
            auto scratchRes            = createScratchBuffer(scratchSize, "BLAS_Scratch");
            if (!scratchRes.has_value())
            {
                destroyBuildResult(result);
                return std::unexpected(scratchRes.error());
            }
            result.scratchBuffer = scratchRes.value();

            const VkDeviceAddress aabbAddress     = m_device->getBufferDeviceAddress(result.inputBuffer);
            const VkDeviceAddress scratchAddress  = getAlignedScratchAddress(result.scratchBuffer);
            const VkAccelerationStructureKHR blas = m_device->getVkAccelerationStructure(result.accelerationStructure);
            if (aabbAddress == 0u || scratchAddress == 0u || blas == VK_NULL_HANDLE)
            {
                destroyBuildResult(result);
                return std::unexpected(RHIError::InvalidHandle);
            }

            VkAccelerationStructureGeometryAabbsDataKHR aabbsData{
                .sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR,
                .stride = sizeof(VoxelAABB),
            };
            aabbsData.data.deviceAddress = aabbAddress;

            VkAccelerationStructureGeometryKHR geometry{
                .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                .geometryType = VK_GEOMETRY_TYPE_AABBS_KHR,
                .flags        = VK_GEOMETRY_OPAQUE_BIT_KHR,
            };
            geometry.geometry.aabbs = aabbsData;

            VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
                .sType                    = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
                .type                     = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                .flags                    = buildFlags,
                .mode                     = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
                .dstAccelerationStructure = blas,
                .geometryCount            = 1u,
                .pGeometries              = &geometry,
            };
            buildInfo.scratchData.deviceAddress = scratchAddress;

            const VkAccelerationStructureBuildRangeInfoKHR rangeInfo{
                .primitiveCount  = primitiveCount,
                .primitiveOffset = 0u,
                .firstVertex     = 0u,
                .transformOffset = 0u,
            };
            const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &rangeInfo;

            rtFuncs.vkCmdBuildAccelerationStructuresKHR(cmdBuffer, 1u, &buildInfo, &pRangeInfo);
            return result;
        }

        Result<ASBuildResult> VulkanAccelerationStructureBuilder::buildTriangleBLAS(
            VkCommandBuffer cmdBuffer,
            std::span<const TriangleMeshSlice> slices,
            VkBuildAccelerationStructureFlagsKHR buildFlags,
            const char* debugName) const
        {
            if (m_device == nullptr || cmdBuffer == VK_NULL_HANDLE || slices.empty())
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const auto& rtFuncs = m_device->getRTFunctions();
            if (rtFuncs.vkGetAccelerationStructureBuildSizesKHR == nullptr ||
                rtFuncs.vkCmdBuildAccelerationStructuresKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            std::vector<VkAccelerationStructureGeometryKHR> geometries;
            std::vector<uint32_t> maxPrimitiveCounts;
            std::vector<VkAccelerationStructureBuildRangeInfoKHR> rangeInfos;
            geometries.reserve(slices.size());
            maxPrimitiveCounts.reserve(slices.size());
            rangeInfos.reserve(slices.size());

            for (const TriangleMeshSlice& slice : slices)
            {
                if (slice.vertexAddress == 0u || slice.indexAddress == 0u || slice.vertexStride == 0u || slice.primitiveCount == 0u)
                {
                    continue;
                }

                VkAccelerationStructureGeometryTrianglesDataKHR trianglesData{
                    .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
                    .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
                    .vertexStride = slice.vertexStride,
                    .maxVertex    = slice.maxVertex,
                    .indexType    = VK_INDEX_TYPE_UINT32,
                };
                trianglesData.vertexData.deviceAddress = slice.vertexAddress;
                trianglesData.indexData.deviceAddress  = slice.indexAddress;

                VkAccelerationStructureGeometryKHR geometry{
                    .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                    .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
                    .flags        = VK_GEOMETRY_OPAQUE_BIT_KHR,
                };
                geometry.geometry.triangles = trianglesData;

                geometries.push_back(geometry);
                maxPrimitiveCounts.push_back(slice.primitiveCount);
                rangeInfos.push_back(VkAccelerationStructureBuildRangeInfoKHR{
                    .primitiveCount  = slice.primitiveCount,
                    .primitiveOffset = 0u,
                    .firstVertex     = 0u,
                    .transformOffset = 0u,
                });
            }

            if (geometries.empty())
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
                .sType         = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
                .type          = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                .flags         = buildFlags,
                .mode          = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
                .geometryCount = static_cast<uint32_t>(geometries.size()),
                .pGeometries   = geometries.data(),
            };

            VkAccelerationStructureBuildSizesInfoKHR buildSizes{
                .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR,
            };
            rtFuncs.vkGetAccelerationStructureBuildSizesKHR(
                m_device->getVkDevice(),
                VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                &buildInfo,
                maxPrimitiveCounts.data(),
                &buildSizes);

            ASBuildResult result{};
            auto blasRes = m_device->createAccelerationStructure(AccelerationStructureDesc{
                .type      = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                .size      = buildSizes.accelerationStructureSize,
                .debugName = debugName,
            });
            if (!blasRes.has_value())
            {
                return std::unexpected(blasRes.error());
            }
            result.accelerationStructure = blasRes.value();

            const uint64_t scratchSize = std::max<uint64_t>(buildSizes.buildScratchSize, 1u);
            auto scratchRes            = createScratchBuffer(scratchSize, "TriangleBLAS_Scratch");
            if (!scratchRes.has_value())
            {
                destroyBuildResult(result);
                return std::unexpected(scratchRes.error());
            }
            result.scratchBuffer = scratchRes.value();

            const VkDeviceAddress scratchAddress  = getAlignedScratchAddress(result.scratchBuffer);
            const VkAccelerationStructureKHR blas = m_device->getVkAccelerationStructure(result.accelerationStructure);
            if (scratchAddress == 0u || blas == VK_NULL_HANDLE)
            {
                destroyBuildResult(result);
                return std::unexpected(RHIError::InvalidHandle);
            }

            buildInfo.dstAccelerationStructure  = blas;
            buildInfo.scratchData.deviceAddress = scratchAddress;

            const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfos = rangeInfos.data();
            rtFuncs.vkCmdBuildAccelerationStructuresKHR(cmdBuffer, 1u, &buildInfo, &pRangeInfos);
            return result;
        }

        Result<ASBuildResult> VulkanAccelerationStructureBuilder::buildTLAS(
            VkCommandBuffer cmdBuffer,
            std::span<const ChunkASInstance> instances,
            VkBuildAccelerationStructureFlagsKHR buildFlags,
            const char* debugName) const
        {
            if (m_device == nullptr || cmdBuffer == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const auto& rtFuncs = m_device->getRTFunctions();
            if (rtFuncs.vkCmdBuildAccelerationStructuresKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const uint32_t instanceCount = static_cast<uint32_t>(instances.size());
            RHI_TRY_ASSIGN(const VkAccelerationStructureBuildSizesInfoKHR buildSizes,
                           queryTLASBuildSizes(instanceCount, buildFlags));

            ASBuildResult result{};
            VkDeviceAddress instancesAddress = 0u;
            if (!instances.empty())
            {
                auto instanceBufferRes = uploadInstanceBuffer(instances, debugName);
                if (!instanceBufferRes.has_value())
                {
                    return std::unexpected(instanceBufferRes.error());
                }
                result.inputBuffer = instanceBufferRes.value();
                instancesAddress   = m_device->getBufferDeviceAddress(result.inputBuffer);
                if (instancesAddress == 0u)
                {
                    destroyBuildResult(result);
                    return std::unexpected(RHIError::InvalidHandle);
                }
            }

            auto tlasRes = m_device->createAccelerationStructure(AccelerationStructureDesc{
                .type      = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                .size      = buildSizes.accelerationStructureSize,
                .debugName = debugName,
            });
            if (!tlasRes.has_value())
            {
                destroyBuildResult(result);
                return std::unexpected(tlasRes.error());
            }
            result.accelerationStructure = tlasRes.value();

            const uint64_t scratchSize = std::max<uint64_t>(buildSizes.buildScratchSize, 1u);
            auto scratchRes            = createScratchBuffer(scratchSize, "TLAS_Scratch");
            if (!scratchRes.has_value())
            {
                destroyBuildResult(result);
                return std::unexpected(scratchRes.error());
            }
            result.scratchBuffer = scratchRes.value();

            const VkDeviceAddress scratchAddress  = getAlignedScratchAddress(result.scratchBuffer);
            const VkAccelerationStructureKHR tlas = m_device->getVkAccelerationStructure(result.accelerationStructure);
            if (scratchAddress == 0u || tlas == VK_NULL_HANDLE)
            {
                destroyBuildResult(result);
                return std::unexpected(RHIError::InvalidHandle);
            }

            VkAccelerationStructureGeometryInstancesDataKHR instancesData{
                .sType           = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
                .arrayOfPointers = VK_FALSE,
            };
            instancesData.data.deviceAddress = instancesAddress;

            VkAccelerationStructureGeometryKHR geometry{
                .sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
                .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR,
                .flags        = VK_GEOMETRY_OPAQUE_BIT_KHR,
            };
            geometry.geometry.instances = instancesData;

            VkAccelerationStructureBuildGeometryInfoKHR buildInfo{
                .sType                    = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
                .type                     = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                .flags                    = buildFlags,
                .mode                     = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
                .dstAccelerationStructure = tlas,
                .geometryCount            = 1u,
                .pGeometries              = &geometry,
            };
            buildInfo.scratchData.deviceAddress = scratchAddress;

            const VkAccelerationStructureBuildRangeInfoKHR rangeInfo{
                .primitiveCount  = instanceCount,
                .primitiveOffset = 0u,
                .firstVertex     = 0u,
                .transformOffset = 0u,
            };
            const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &rangeInfo;

            rtFuncs.vkCmdBuildAccelerationStructuresKHR(cmdBuffer, 1u, &buildInfo, &pRangeInfo);
            return result;
        }

        void VulkanAccelerationStructureBuilder::insertBLAStoTLASBarrier(VkCommandBuffer cmdBuffer)
        {
            if (cmdBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            const VkMemoryBarrier2 barrier{
                .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                .srcStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                .dstStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
            };

            const VkDependencyInfo depInfo{
                .sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                .memoryBarrierCount = 1u,
                .pMemoryBarriers    = &barrier,
            };

            vkCmdPipelineBarrier2(cmdBuffer, &depInfo);
        }

        void VulkanAccelerationStructureBuilder::insertTLAStoRayTracingBarrier(VkCommandBuffer cmdBuffer)
        {
            if (cmdBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            const VkMemoryBarrier2 barrier{
                .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                .srcStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                .srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                .dstStageMask  = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                .dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR,
            };

            const VkDependencyInfo depInfo{
                .sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                .memoryBarrierCount = 1u,
                .pMemoryBarriers    = &barrier,
            };

            vkCmdPipelineBarrier2(cmdBuffer, &depInfo);
        }

        void VulkanAccelerationStructureBuilder::destroyBuildTemporaries(ASBuildResult& result) const
        {
            if (m_device == nullptr)
            {
                return;
            }

            if (result.scratchBuffer.isValid())
            {
                m_device->destroyBuffer(result.scratchBuffer);
                result.scratchBuffer = {};
            }
            if (result.inputBuffer.isValid())
            {
                m_device->destroyBuffer(result.inputBuffer);
                result.inputBuffer = {};
            }
        }

        void VulkanAccelerationStructureBuilder::destroyBuildResult(ASBuildResult& result) const
        {
            if (m_device == nullptr)
            {
                return;
            }

            if (result.accelerationStructure.isValid())
            {
                m_device->destroyAccelerationStructure(result.accelerationStructure);
                result.accelerationStructure = {};
            }
            destroyBuildTemporaries(result);
        }
    } // namespace rhi
} // namespace voxl
