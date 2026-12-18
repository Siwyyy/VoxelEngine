#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <vma/vk_mem_alloc.h>

#include "ImGuiLayer.h"
#include "MegaBuffer.h"
#include "RHI/AsyncPipelineManager.h"
#include "RHI/RenderGraph.h"
#include "RHI/ResourceHandle.h"
#include "RHI/Vulkan/VulkanBindless.h"
#include "RHI/Vulkan/VulkanRHI.h"
#include "RenderSettings.h"
#include "passes/GpuCullingPass.h"
#include "passes/PostProcessPass.h"
#include "passes/VoxelGIPass.h"
#include "world/Chunk.h"

namespace voxl
{
    constexpr uint32_t MAX_FRAMES_IN_FLIGHT = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;

    class Renderer
    {
    public:
        static constexpr VkFormat HDR_COLOR_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;

        Renderer();
        ~Renderer();

        Renderer(const Renderer&)            = delete;
        Renderer& operator=(const Renderer&) = delete;

        void init(GLFWwindow* window);
        void cleanup();
        void deviceWaitIdle() const;
        void drawFrame(const glm::mat4& viewMatrix, const std::vector<Chunk*>& chunks);

        void onResize(uint32_t width, uint32_t height);
        [[nodiscard]] bool isOccluded() const;

        [[nodiscard]] VkDevice getDevice() const { return m_device != nullptr ? m_device->getVkDevice() : VK_NULL_HANDLE; }
        [[nodiscard]] VkPhysicalDevice getPhysicalDevice() const { return m_device != nullptr ? m_device->getVkPhysicalDevice() : VK_NULL_HANDLE; }
        [[nodiscard]] VmaAllocator getAllocator() const { return m_device != nullptr ? m_device->getVmaAllocator() : VK_NULL_HANDLE; }

        [[nodiscard]] uint32_t getDrawnChunksCount() const { return m_gpuCullingPass.getDrawnChunksCount(); }
        [[nodiscard]] float getGpuFrameTime() const { return m_gpuFrameTime; }
        [[nodiscard]] bool isRayTracingEnabled() const { return m_voxelGIPass.isEnabled(); }

        [[nodiscard]] const RenderSettings& getSettings() const { return m_settings; }
        [[nodiscard]] RenderSettings& getSettingsMutable() { return m_settings; }

        [[nodiscard]] MegaBuffer* getMegaVertexBuffer() const { return m_megaVertexBuffer.get(); }
        [[nodiscard]] MegaBuffer* getMegaIndexBuffer() const { return m_megaIndexBuffer.get(); }

    private:
        struct alignas(16) GraphicsPushConstants
        {
            glm::mat4 mvp{1.0f};
            glm::mat4 model{1.0f};
        };
        static_assert(sizeof(GraphicsPushConstants) == 128u, "GraphicsPushConstants must fit in Vulkan 128-byte minimum push constant limit");

        void createDepthResources();
        void destroyDepthResources();
        void createQueryPool();
        void createGraphicsPipelines();
        void destroyGraphicsPipelines();
        void createFallbackGIResources();
        void destroyFallbackGIResources();
        void updateGraphicsDescriptorSets();

        void recordCommandBuffer(rhi::IGraphicsCommandList* cmdList,
                                 uint32_t frameIndex,
                                 uint32_t imageIndex,
                                 const glm::mat4& viewMatrix,
                                 const std::vector<Chunk*>& chunks);

        [[nodiscard]] VkFormat findSupportedFormat(const std::vector<VkFormat>& candidates,
                                                   VkImageTiling tiling,
                                                   VkFormatFeatureFlags features) const;
        [[nodiscard]] VkFormat findDepthFormat() const;

        GLFWwindow* m_window = nullptr;

        std::unique_ptr<rhi::VulkanRHI> m_rhi;
        rhi::VulkanDevice* m_device = nullptr;
        rhi::SwapchainHandle m_swapchainHandle{};

        std::array<rhi::TextureHandle, MAX_FRAMES_IN_FLIGHT> m_depthTextureHandles{};
        VkFormat m_depthFormat = VK_FORMAT_UNDEFINED;

        std::unique_ptr<rhi::RenderGraph> m_renderGraph;
        std::unique_ptr<rhi::AsyncPipelineManager> m_pipelineManager;

        VkDescriptorSetLayout m_graphicsDescriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool m_graphicsDescriptorPool           = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, MAX_FRAMES_IN_FLIGHT> m_graphicsDescriptorSets{};
        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_sceneLightingBuffers{};
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_sceneLightingMapped{};

        VkPipelineLayout m_graphicsPipelineLayout = VK_NULL_HANDLE;
        rhi::FuturePipelineHandle m_graphicsPipelineHandle{};
        VkPipeline m_resolvedGraphicsPipeline = VK_NULL_HANDLE;
        rhi::FuturePipelineHandle m_skyPipelineHandle{};
        VkPipeline m_resolvedSkyPipeline = VK_NULL_HANDLE;

        rhi::TextureHandle m_fallbackGITextureHandle{};
        VkSampler m_fallbackGISampler = VK_NULL_HANDLE;
        bool m_fallbackGITransitioned = false;

        VkQueryPool m_queryPool                             = VK_NULL_HANDLE;
        float m_timestampPeriod                             = 1.0f;
        float m_gpuFrameTime                                = 0.0f;
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_firstFrame = {true, true};

        std::unique_ptr<MegaBuffer> m_megaVertexBuffer;
        std::unique_ptr<MegaBuffer> m_megaIndexBuffer;
        uint32_t m_megaVertexBindlessIndex = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
        uint32_t m_megaIndexBindlessIndex  = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;

        RenderSettings m_settings{};

        GpuCullingPass m_gpuCullingPass;
        VoxelGIPass m_voxelGIPass;
        PostProcessPass m_postProcessPass;
        ImGuiLayer m_imguiLayer;
    };
} // namespace voxl
