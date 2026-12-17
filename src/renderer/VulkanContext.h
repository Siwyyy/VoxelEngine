#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <vma/vk_mem_alloc.h>

#include "../world/Chunk.h"
#include "MegaBuffer.h"
#include "RHI/AsyncPipelineManager.h"
#include "RHI/GPUCullingTypes.h"
#include "RHI/RenderGraph.h"
#include "RHI/ResourceHandle.h"
#include "RHI/Vulkan/VulkanAccelerationStructure.h"
#include "RHI/Vulkan/VulkanRHI.h"
#include "RHI/Vulkan/VulkanSBT.h"

namespace voxl
{
    constexpr uint32_t MAX_FRAMES_IN_FLIGHT = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;

    class VulkanContext
    {
    public:
        VulkanContext();
        ~VulkanContext();

        void init(GLFWwindow* window);
        void cleanup();
        void deviceWaitIdle() const;
        void drawFrame(const glm::mat4& viewMatrix, const std::vector<Chunk*>& chunks);

        void onResize(uint32_t width, uint32_t height);
        [[nodiscard]] bool isOccluded() const;

        void initImGui(GLFWwindow* window) const;
        static void cleanupImGui();
        static void renderImGui(VkCommandBuffer commandBuffer);

        [[nodiscard]] VkDevice getDevice() const { return m_device != nullptr ? m_device->getVkDevice() : VK_NULL_HANDLE; }
        [[nodiscard]] VkPhysicalDevice getPhysicalDevice() const { return m_device != nullptr ? m_device->getVkPhysicalDevice() : VK_NULL_HANDLE; }
        [[nodiscard]] VmaAllocator getAllocator() const { return m_device != nullptr ? m_device->getVmaAllocator() : VK_NULL_HANDLE; }

        [[nodiscard]] uint32_t getDrawnChunksCount() const { return m_drawnChunksCount; }
        [[nodiscard]] float getGpuFrameTime() const { return m_gpuFrameTime; }
        [[nodiscard]] bool isRayTracingEnabled() const { return m_rtEnabled; }

        [[nodiscard]] MegaBuffer* getMegaVertexBuffer() const { return m_megaVertexBuffer.get(); }
        [[nodiscard]] MegaBuffer* getMegaIndexBuffer() const { return m_megaIndexBuffer.get(); }

    private:
        GLFWwindow* m_window = nullptr;

        std::unique_ptr<rhi::VulkanRHI> m_rhi;
        rhi::VulkanDevice* m_device = nullptr;
        rhi::SwapchainHandle m_swapchainHandle{};

        rhi::TextureHandle m_depthTextureHandle{};
        VkFormat m_depthFormat = VK_FORMAT_UNDEFINED;

        // Phase 4a: Render Graph
        std::unique_ptr<rhi::RenderGraph> m_renderGraph;

        // Phase 4b: Async Pipeline Manager & Layouts
        std::unique_ptr<rhi::AsyncPipelineManager> m_pipelineManager;
        VkPipelineLayout m_graphicsPipelineLayout = VK_NULL_HANDLE;
        rhi::FuturePipelineHandle m_graphicsPipelineHandle{};
        VkPipeline m_resolvedGraphicsPipeline = VK_NULL_HANDLE;

        VkDescriptorSetLayout m_cullingDescriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool m_cullingDescriptorPool           = VK_NULL_HANDLE;
        VkPipelineLayout m_cullingPipelineLayout           = VK_NULL_HANDLE;
        rhi::FuturePipelineHandle m_cullingPipelineHandle{};
        VkPipeline m_resolvedCullingPipeline = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, MAX_FRAMES_IN_FLIGHT> m_cullingDescriptorSets{};

        VkQueryPool m_queryPool                             = VK_NULL_HANDLE;
        float m_timestampPeriod                             = 1.0f;
        float m_gpuFrameTime                                = 0.0f;
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_firstFrame = {true, true};

        std::unique_ptr<MegaBuffer> m_megaVertexBuffer;
        std::unique_ptr<MegaBuffer> m_megaIndexBuffer;

        // Phase 5: GPU-Driven Culling & Indirect Draw Buffers (per frame in flight)
        uint32_t m_maxIndirectCommands = 30000u;
        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_cullDataBuffers{};
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_cullDataMapped{};
        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_indirectInputBuffers{};
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_indirectInputMapped{};
        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_indirectOutputBuffers{};
        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_drawCountBuffers{};
        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_drawCountReadbackBuffers{};
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_drawCountReadbackMapped{};
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_gpuCullingUsedLastFrame = {false, false};

        // Phase 5: Global Bindless Descriptor Heap Indices
        uint32_t m_megaVertexBindlessIndex = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
        uint32_t m_megaIndexBindlessIndex  = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
        std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> m_cullDataBindlessIndices{};
        std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> m_indirectOutBindlessIndices{};

        // Phase 6: Optional Hardware Ray Tracing / Voxel Global Illumination
        struct RayTracingParamsUBO
        {
            glm::mat4 invView{1.0f};
            glm::mat4 invProj{1.0f};
            glm::vec4 cameraPos{0.0f, 0.0f, 0.0f, 1.0f};
            glm::vec4 sunDirection{0.45f, 0.80f, 0.38f, 0.0f};
            glm::vec4 skyColor{0.42f, 0.68f, 0.96f, 1.0f};
            uint32_t frameIndex = 0u;
            uint32_t padding0   = 0u;
            uint32_t padding1   = 0u;
            uint32_t padding2   = 0u;
        };
        static_assert(sizeof(RayTracingParamsUBO) == 192u, "RayTracingParamsUBO must match std140 shader layout");

        bool m_rtEnabled = false;
        std::unique_ptr<rhi::VulkanAccelerationStructureBuilder> m_asBuilder;
        rhi::TextureHandle m_rtGIImageHandle{};
        VkDescriptorSetLayout m_rtDescriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool m_rtDescriptorPool           = VK_NULL_HANDLE;
        VkPipelineLayout m_rtPipelineLayout           = VK_NULL_HANDLE;
        VkPipeline m_rtPipeline                       = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, MAX_FRAMES_IN_FLIGHT> m_rtDescriptorSets{};
        rhi::ShaderBindingTable m_rtSBT;
        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_rtParamsBuffers{};
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_rtParamsMapped{};
        std::array<rhi::ASBuildResult, MAX_FRAMES_IN_FLIGHT> m_rtBlasResults{};
        std::array<rhi::ASBuildResult, MAX_FRAMES_IN_FLIGHT> m_rtTlasResults{};
        std::array<uint64_t, MAX_FRAMES_IN_FLIGHT> m_rtSceneHashes{};
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_rtDescriptorDirty = {true, true};
        uint32_t m_rtFrameCounter                                  = 0u;

        uint32_t m_drawnChunksCount = 0u;
        bool m_imguiInitialized     = false;

        void createDepthResources();
        void destroyDepthResources();
        void createQueryPool();
        void createPipelines(VkFormat swapchainFormat);
        void destroyPipelines();
        void createCullingResources();
        void destroyCullingResources();
        void createRayTracingResources();
        void destroyRayTracingResources();
        void createRayTracingGIImage();
        void destroyRayTracingGIImage();
        void updateRayTracingDescriptorSet(uint32_t frameIndex);
        void recordCommandBuffer(rhi::IGraphicsCommandList* cmdList,
                                 uint32_t frameIndex,
                                 uint32_t imageIndex,
                                 const glm::mat4& viewMatrix,
                                 const std::vector<Chunk*>& chunks);

        [[nodiscard]] VkFormat findSupportedFormat(const std::vector<VkFormat>& candidates,
                                                   VkImageTiling tiling,
                                                   VkFormatFeatureFlags features) const;
        [[nodiscard]] VkFormat findDepthFormat() const;
    };
} // namespace voxl
