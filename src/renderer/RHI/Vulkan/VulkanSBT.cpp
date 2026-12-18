#include "VulkanSBT.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include "VulkanDevice.h"

namespace voxl
{
    namespace rhi
    {
        namespace
        {
            [[nodiscard]] constexpr uint64_t alignUp(uint64_t value, uint64_t alignment) noexcept
            {
                if (alignment == 0u)
                {
                    return value;
                }
                return ((value + alignment - 1u) / alignment) * alignment;
            }
        } // namespace

        ShaderBindingTable::~ShaderBindingTable()
        {
            destroy();
        }

        ShaderBindingTable::ShaderBindingTable(ShaderBindingTable&& other) noexcept
            : m_device(other.m_device), m_buffer(other.m_buffer), m_regions(other.m_regions)
        {
            other.m_device  = nullptr;
            other.m_buffer  = {};
            other.m_regions = {};
        }

        ShaderBindingTable& ShaderBindingTable::operator=(ShaderBindingTable&& other) noexcept
        {
            if (this != &other)
            {
                destroy();
                m_device        = other.m_device;
                m_buffer        = other.m_buffer;
                m_regions       = other.m_regions;
                other.m_device  = nullptr;
                other.m_buffer  = {};
                other.m_regions = {};
            }
            return *this;
        }

        Result<void> ShaderBindingTable::build(VulkanDevice* device,
                                               VkPipeline rtPipeline,
                                               uint32_t raygenCount,
                                               uint32_t missCount,
                                               uint32_t hitCount,
                                               uint32_t callableCount)
        {
            destroy();

            if (device == nullptr || !device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            if (rtPipeline == VK_NULL_HANDLE || raygenCount == 0u)
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            const VulkanRTFunctions& rtFuncs = device->getRTFunctions();
            if (rtFuncs.vkGetRayTracingShaderGroupHandlesKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const VkPhysicalDeviceRayTracingPipelinePropertiesKHR& rtProps = device->getRTProperties();
            const uint32_t handleSize                                      = rtProps.shaderGroupHandleSize;
            const uint32_t handleAlignment                                 = rtProps.shaderGroupHandleAlignment;
            const uint32_t baseAlignment                                   = rtProps.shaderGroupBaseAlignment;
            if (handleSize == 0u || handleAlignment == 0u || baseAlignment == 0u)
            {
                return std::unexpected(RHIError::InitializationFailed);
            }

            const uint64_t handleSizeAligned = alignUp(static_cast<uint64_t>(handleSize), static_cast<uint64_t>(handleAlignment));
            const uint64_t baseAlign64       = static_cast<uint64_t>(baseAlignment);

            // Per Vulkan spec, pRaygenShaderBindingTable->size MUST equal pRaygenShaderBindingTable->stride,
            // and each region's base deviceAddress MUST be a multiple of shaderGroupBaseAlignment.
            const uint64_t raygenStride      = alignUp(handleSizeAligned, baseAlign64);
            const uint64_t raygenSectionSize = static_cast<uint64_t>(raygenCount) * raygenStride;
            const uint64_t missSize          = (missCount > 0u) ? alignUp(static_cast<uint64_t>(missCount) * handleSizeAligned, baseAlign64) : 0u;
            const uint64_t hitSize           = (hitCount > 0u) ? alignUp(static_cast<uint64_t>(hitCount) * handleSizeAligned, baseAlign64) : 0u;
            const uint64_t callableSize      = (callableCount > 0u) ? alignUp(static_cast<uint64_t>(callableCount) * handleSizeAligned, baseAlign64) : 0u;

            const uint32_t totalGroupCount = raygenCount + missCount + hitCount + callableCount;
            const size_t handleStorageSize = static_cast<size_t>(totalGroupCount) * static_cast<size_t>(handleSize);

            std::vector<uint8_t> shaderHandleStorage(handleStorageSize, 0u);
            const VkResult handleResult = rtFuncs.vkGetRayTracingShaderGroupHandlesKHR(
                device->getVkDevice(),
                rtPipeline,
                0u,
                totalGroupCount,
                handleStorageSize,
                shaderHandleStorage.data());
            if (handleResult != VK_SUCCESS)
            {
                return std::unexpected(RHIError::InitializationFailed);
            }

            const uint64_t sbtDataSize    = raygenSectionSize + missSize + hitSize + callableSize;
            const uint64_t totalAllocSize = sbtDataSize + baseAlign64;

            const BufferDesc bufferDesc{
                .size       = totalAllocSize,
                .usage      = VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                .memoryType = MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = "RayTracingSBT",
            };

            auto bufferResult = device->createBuffer(bufferDesc);
            if (!bufferResult.has_value())
            {
                return std::unexpected(bufferResult.error());
            }

            const BufferHandle sbtBuffer  = bufferResult.value();
            void* mappedPtr               = device->getMappedBufferData(sbtBuffer);
            const VkDeviceAddress rawAddr = device->getBufferDeviceAddress(sbtBuffer);
            if (mappedPtr == nullptr || rawAddr == 0u)
            {
                device->destroyBuffer(sbtBuffer);
                return std::unexpected(RHIError::InitializationFailed);
            }

            const VkDeviceAddress alignedBaseAddr = alignUp(rawAddr, baseAlign64);
            const uint64_t basePadding            = alignedBaseAddr - rawAddr;

            auto* dstBytes = static_cast<uint8_t*>(mappedPtr);
            std::memset(dstBytes, 0, static_cast<size_t>(totalAllocSize));

            uint8_t* sbtBasePtr   = dstBytes + basePadding;
            uint32_t groupIndex   = 0u;
            uint64_t regionOffset = 0u;

            ShaderBindingTableRegions regions{};

            // Raygen region
            regions.raygen.deviceAddress = alignedBaseAddr + regionOffset;
            regions.raygen.stride        = raygenStride;
            regions.raygen.size          = raygenStride;
            for (uint32_t i = 0u; i < raygenCount; ++i)
            {
                std::memcpy(
                    sbtBasePtr + regionOffset + static_cast<uint64_t>(i) * raygenStride,
                    shaderHandleStorage.data() + static_cast<size_t>(groupIndex) * static_cast<size_t>(handleSize),
                    handleSize);
                ++groupIndex;
            }
            regionOffset += raygenSectionSize;

            // Miss region
            if (missCount > 0u)
            {
                regions.miss.deviceAddress = alignedBaseAddr + regionOffset;
                regions.miss.stride        = handleSizeAligned;
                regions.miss.size          = missSize;
                for (uint32_t i = 0u; i < missCount; ++i)
                {
                    std::memcpy(
                        sbtBasePtr + regionOffset + static_cast<uint64_t>(i) * handleSizeAligned,
                        shaderHandleStorage.data() + static_cast<size_t>(groupIndex) * static_cast<size_t>(handleSize),
                        handleSize);
                    ++groupIndex;
                }
                regionOffset += missSize;
            }

            // Hit region
            if (hitCount > 0u)
            {
                regions.hit.deviceAddress = alignedBaseAddr + regionOffset;
                regions.hit.stride        = handleSizeAligned;
                regions.hit.size          = hitSize;
                for (uint32_t i = 0u; i < hitCount; ++i)
                {
                    std::memcpy(
                        sbtBasePtr + regionOffset + static_cast<uint64_t>(i) * handleSizeAligned,
                        shaderHandleStorage.data() + static_cast<size_t>(groupIndex) * static_cast<size_t>(handleSize),
                        handleSize);
                    ++groupIndex;
                }
                regionOffset += hitSize;
            }

            // Callable region
            if (callableCount > 0u)
            {
                regions.callable.deviceAddress = alignedBaseAddr + regionOffset;
                regions.callable.stride        = handleSizeAligned;
                regions.callable.size          = callableSize;
                for (uint32_t i = 0u; i < callableCount; ++i)
                {
                    std::memcpy(
                        sbtBasePtr + regionOffset + static_cast<uint64_t>(i) * handleSizeAligned,
                        shaderHandleStorage.data() + static_cast<size_t>(groupIndex) * static_cast<size_t>(handleSize),
                        handleSize);
                    ++groupIndex;
                }
            }

            m_device  = device;
            m_buffer  = sbtBuffer;
            m_regions = regions;
            return {};
        }

        void ShaderBindingTable::destroy()
        {
            if (m_device != nullptr && m_buffer.isValid())
            {
                m_device->destroyBuffer(m_buffer);
            }

            m_device  = nullptr;
            m_buffer  = {};
            m_regions = {};
        }

        Result<VkPipeline> createVoxelGIRayTracingPipeline(VulkanDevice* device,
                                                           VkPipelineLayout layout,
                                                           VkShaderModule raygenModule,
                                                           VkShaderModule missModule,
                                                           VkShaderModule intersectionModule,
                                                           VkShaderModule closestHitModule,
                                                           uint32_t maxRecursionDepth)
        {
            if (device == nullptr || !device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            if (layout == VK_NULL_HANDLE || raygenModule == VK_NULL_HANDLE || missModule == VK_NULL_HANDLE || intersectionModule == VK_NULL_HANDLE || closestHitModule == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            const VulkanRTFunctions& rtFuncs = device->getRTFunctions();
            if (rtFuncs.vkCreateRayTracingPipelinesKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const VkPhysicalDeviceRayTracingPipelinePropertiesKHR& rtProps = device->getRTProperties();
            const uint32_t maxSupportedDepth                               = std::max(1u, rtProps.maxRayRecursionDepth);
            const uint32_t clampedRecursionDepth                           = std::clamp(maxRecursionDepth, 1u, maxSupportedDepth);

            const std::array<VkPipelineShaderStageCreateInfo, 4u> stages{{
                {
                    .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage  = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                    .module = raygenModule,
                    .pName  = "main",
                },
                {
                    .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage  = VK_SHADER_STAGE_MISS_BIT_KHR,
                    .module = missModule,
                    .pName  = "main",
                },
                {
                    .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage  = VK_SHADER_STAGE_INTERSECTION_BIT_KHR,
                    .module = intersectionModule,
                    .pName  = "main",
                },
                {
                    .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage  = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                    .module = closestHitModule,
                    .pName  = "main",
                },
            }};

            // Group 0: RayGen (general)
            // Group 1: Miss (general)
            // Group 2: Procedural HitGroup (intersection + closestHit for AABB voxels)
            const std::array<VkRayTracingShaderGroupCreateInfoKHR, 3u> groups{{
                {
                    .sType              = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
                    .type               = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
                    .generalShader      = 0u,
                    .closestHitShader   = VK_SHADER_UNUSED_KHR,
                    .anyHitShader       = VK_SHADER_UNUSED_KHR,
                    .intersectionShader = VK_SHADER_UNUSED_KHR,
                },
                {
                    .sType              = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
                    .type               = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
                    .generalShader      = 1u,
                    .closestHitShader   = VK_SHADER_UNUSED_KHR,
                    .anyHitShader       = VK_SHADER_UNUSED_KHR,
                    .intersectionShader = VK_SHADER_UNUSED_KHR,
                },
                {
                    .sType              = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
                    .type               = VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR,
                    .generalShader      = VK_SHADER_UNUSED_KHR,
                    .closestHitShader   = 3u,
                    .anyHitShader       = VK_SHADER_UNUSED_KHR,
                    .intersectionShader = 2u,
                },
            }};

            const VkRayTracingPipelineCreateInfoKHR pipelineInfo{
                .sType                        = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR,
                .stageCount                   = static_cast<uint32_t>(stages.size()),
                .pStages                      = stages.data(),
                .groupCount                   = static_cast<uint32_t>(groups.size()),
                .pGroups                      = groups.data(),
                .maxPipelineRayRecursionDepth = clampedRecursionDepth,
                .layout                       = layout,
            };

            VkPipeline pipeline   = VK_NULL_HANDLE;
            const VkResult result = rtFuncs.vkCreateRayTracingPipelinesKHR(
                device->getVkDevice(),
                VK_NULL_HANDLE,
                VK_NULL_HANDLE,
                1u,
                &pipelineInfo,
                nullptr,
                &pipeline);
            if (result != VK_SUCCESS || pipeline == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InitializationFailed);
            }

            return pipeline;
        }

        Result<VkPipeline> createVoxelGITriangleRayTracingPipeline(VulkanDevice* device,
                                                                   VkPipelineLayout layout,
                                                                   VkShaderModule raygenModule,
                                                                   VkShaderModule missModule,
                                                                   VkShaderModule closestHitModule,
                                                                   uint32_t maxRecursionDepth)
        {
            if (device == nullptr || !device->isRayTracingSupported())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            if (layout == VK_NULL_HANDLE || raygenModule == VK_NULL_HANDLE || missModule == VK_NULL_HANDLE || closestHitModule == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            const VulkanRTFunctions& rtFuncs = device->getRTFunctions();
            if (rtFuncs.vkCreateRayTracingPipelinesKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            const VkPhysicalDeviceRayTracingPipelinePropertiesKHR& rtProps = device->getRTProperties();
            const uint32_t maxSupportedDepth                               = std::max(1u, rtProps.maxRayRecursionDepth);
            const uint32_t clampedRecursionDepth                           = std::clamp(maxRecursionDepth, 1u, maxSupportedDepth);

            const std::array<VkPipelineShaderStageCreateInfo, 3u> stages{{
                {
                    .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage  = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                    .module = raygenModule,
                    .pName  = "main",
                },
                {
                    .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage  = VK_SHADER_STAGE_MISS_BIT_KHR,
                    .module = missModule,
                    .pName  = "main",
                },
                {
                    .sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage  = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                    .module = closestHitModule,
                    .pName  = "main",
                },
            }};

            // Group 0: RayGen (general)
            // Group 1: Miss (general)
            // Group 2: Triangles HitGroup (closestHit on MegaBuffer voxel triangles)
            const std::array<VkRayTracingShaderGroupCreateInfoKHR, 3u> groups{{
                {
                    .sType              = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
                    .type               = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
                    .generalShader      = 0u,
                    .closestHitShader   = VK_SHADER_UNUSED_KHR,
                    .anyHitShader       = VK_SHADER_UNUSED_KHR,
                    .intersectionShader = VK_SHADER_UNUSED_KHR,
                },
                {
                    .sType              = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
                    .type               = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
                    .generalShader      = 1u,
                    .closestHitShader   = VK_SHADER_UNUSED_KHR,
                    .anyHitShader       = VK_SHADER_UNUSED_KHR,
                    .intersectionShader = VK_SHADER_UNUSED_KHR,
                },
                {
                    .sType              = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
                    .type               = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR,
                    .generalShader      = VK_SHADER_UNUSED_KHR,
                    .closestHitShader   = 2u,
                    .anyHitShader       = VK_SHADER_UNUSED_KHR,
                    .intersectionShader = VK_SHADER_UNUSED_KHR,
                },
            }};

            const VkRayTracingPipelineCreateInfoKHR pipelineInfo{
                .sType                        = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR,
                .stageCount                   = static_cast<uint32_t>(stages.size()),
                .pStages                      = stages.data(),
                .groupCount                   = static_cast<uint32_t>(groups.size()),
                .pGroups                      = groups.data(),
                .maxPipelineRayRecursionDepth = clampedRecursionDepth,
                .layout                       = layout,
            };

            VkPipeline pipeline   = VK_NULL_HANDLE;
            const VkResult result = rtFuncs.vkCreateRayTracingPipelinesKHR(
                device->getVkDevice(),
                VK_NULL_HANDLE,
                VK_NULL_HANDLE,
                1u,
                &pipelineInfo,
                nullptr,
                &pipeline);
            if (result != VK_SUCCESS || pipeline == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InitializationFailed);
            }

            return pipeline;
        }
    } // namespace rhi
} // namespace voxl
