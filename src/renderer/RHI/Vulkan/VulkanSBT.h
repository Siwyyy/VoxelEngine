#pragma once

#include <cstdint>

#include <vulkan/vulkan.h>

#include "../ICommandList.h"
#include "../ResourceHandle.h"
#include "../Result.h"

namespace voxl
{
    namespace rhi
    {
        class VulkanDevice;

        class ShaderBindingTable final
        {
        public:
            ShaderBindingTable() = default;
            ~ShaderBindingTable();

            ShaderBindingTable(const ShaderBindingTable&)            = delete;
            ShaderBindingTable& operator=(const ShaderBindingTable&) = delete;

            ShaderBindingTable(ShaderBindingTable&& other) noexcept;
            ShaderBindingTable& operator=(ShaderBindingTable&& other) noexcept;

            [[nodiscard]] Result<void> build(VulkanDevice* device,
                                             VkPipeline rtPipeline,
                                             uint32_t raygenCount,
                                             uint32_t missCount,
                                             uint32_t hitCount,
                                             uint32_t callableCount = 0u);
            void destroy();

            [[nodiscard]] const ShaderBindingTableRegions& getRegions() const { return m_regions; }
            [[nodiscard]] bool isValid() const { return m_buffer.isValid() && m_regions.raygen.deviceAddress != 0u; }

        private:
            VulkanDevice* m_device = nullptr;
            BufferHandle m_buffer{};
            ShaderBindingTableRegions m_regions{};
        };

        [[nodiscard]] Result<VkPipeline> createVoxelGIRayTracingPipeline(VulkanDevice* device,
                                                                         VkPipelineLayout layout,
                                                                         VkShaderModule raygenModule,
                                                                         VkShaderModule missModule,
                                                                         VkShaderModule intersectionModule,
                                                                         VkShaderModule closestHitModule,
                                                                         uint32_t maxRecursionDepth = 2u);

        [[nodiscard]] Result<VkPipeline> createVoxelGITriangleRayTracingPipeline(VulkanDevice* device,
                                                                                 VkPipelineLayout layout,
                                                                                 VkShaderModule raygenModule,
                                                                                 VkShaderModule missModule,
                                                                                 VkShaderModule closestHitModule,
                                                                                 uint32_t maxRecursionDepth = 2u);
    } // namespace rhi
} // namespace voxl
