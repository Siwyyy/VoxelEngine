#pragma once

#include <array>
#include <cstdint>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include "renderer/RHI/AsyncPipelineManager.h"
#include "renderer/RHI/Vulkan/VulkanDevice.h"
#include "renderer/RenderSettings.h"

namespace voxl
{
    namespace rhi
    {
        class VulkanCommandList;
    }

    class PostProcessPass
    {
    public:
        static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;

        PostProcessPass()  = default;
        ~PostProcessPass() = default;

        PostProcessPass(const PostProcessPass&)            = delete;
        PostProcessPass& operator=(const PostProcessPass&) = delete;

        void init(rhi::VulkanDevice* device, rhi::AsyncPipelineManager* pipelineManager, VkFormat swapchainFormat);
        void cleanup();

        void record(rhi::VulkanCommandList& cmd,
                    uint32_t frameIndex,
                    VkImageView hdrSceneView,
                    VkExtent2D extent,
                    const RenderSettings& settings);

    private:
        struct alignas(16) PostProcessPushConstants
        {
            glm::vec2 invResolution{0.0f, 0.0f};
            float exposure         = 1.05f;
            float saturation       = 1.08f;
            float contrast         = 1.04f;
            float bloomStrength    = 0.22f;
            float bloomThreshold   = 1.15f;
            float vignetteStrength = 0.12f;
            uint32_t enableToneMap = 1u;
            uint32_t padding0      = 0u;
            uint32_t padding1      = 0u;
            uint32_t padding2      = 0u;
        };
        static_assert(sizeof(PostProcessPushConstants) == 48u, "PostProcessPushConstants must match shader layout");

        rhi::VulkanDevice* m_device                  = nullptr;
        rhi::AsyncPipelineManager* m_pipelineManager = nullptr;

        VkSampler m_hdrSampler                      = VK_NULL_HANDLE;
        VkDescriptorSetLayout m_descriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool m_descriptorPool           = VK_NULL_HANDLE;
        VkPipelineLayout m_pipelineLayout           = VK_NULL_HANDLE;
        rhi::FuturePipelineHandle m_pipelineHandle{};
        VkPipeline m_resolvedPipeline = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, MAX_FRAMES_IN_FLIGHT> m_descriptorSets{};
    };
} // namespace voxl
