#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include "GPUCullingTypes.h"
#include "renderer/RHI/AsyncPipelineManager.h"
#include "renderer/RHI/RenderGraph.h"
#include "renderer/RHI/ResourceHandle.h"
#include "renderer/RHI/Vulkan/VulkanBindless.h"
#include "renderer/RHI/Vulkan/VulkanDevice.h"

namespace voxl
{
    class Chunk;
    class Frustum;

    class GpuCullingPass
    {
    public:
        static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;

        struct FrameOutput
        {
            bool dispatchGpuCulling           = false;
            uint32_t drawCmdCount             = 0u;
            rhi::RGBufferHandle rgIndirectOut = rhi::INVALID_RG_HANDLE;
            rhi::RGBufferHandle rgDrawCount   = rhi::INVALID_RG_HANDLE;
        };

        GpuCullingPass();
        ~GpuCullingPass() = default;

        GpuCullingPass(const GpuCullingPass&)            = delete;
        GpuCullingPass& operator=(const GpuCullingPass&) = delete;

        void init(rhi::VulkanDevice* device, rhi::AsyncPipelineManager* pipelineManager);
        void cleanup();

        void onResize();
        void resetFrameSlot(uint32_t frameIndex);
        void readbackDrawCount(uint32_t frameIndex);

        [[nodiscard]] FrameOutput prepareAndAddPasses(rhi::RenderGraph& renderGraph,
                                                      uint32_t frameIndex,
                                                      const Frustum& frustum,
                                                      const glm::vec3& cameraPos,
                                                      const std::vector<Chunk*>& chunks);

        void recordDraw(rhi::VulkanCommandList& cmd, uint32_t frameIndex, const FrameOutput& frameOutput) const;
        void recordReadbackCopy(rhi::IGraphicsCommandList* cmdList, uint32_t frameIndex, const FrameOutput& frameOutput) const;

        [[nodiscard]] uint32_t getDrawnChunksCount() const { return m_drawnChunksCount; }

        void setDistanceCulling(bool enabled, float maxDistance);
        [[nodiscard]] bool isDistanceCullingEnabled() const { return m_distanceCullingEnabled; }
        [[nodiscard]] float getMaxDrawDistance() const { return m_maxDrawDistance; }

    private:
        [[nodiscard]] static bool isWithinMaxDistanceAABB(const glm::vec3& aabbMin,
                                                          const glm::vec3& aabbMax,
                                                          const glm::vec3& cameraPos,
                                                          float maxDistance);

        rhi::VulkanDevice* m_device                  = nullptr;
        rhi::AsyncPipelineManager* m_pipelineManager = nullptr;

        VkDescriptorSetLayout m_descriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool m_descriptorPool           = VK_NULL_HANDLE;
        VkPipelineLayout m_pipelineLayout           = VK_NULL_HANDLE;
        rhi::FuturePipelineHandle m_pipelineHandle{};
        VkPipeline m_resolvedPipeline = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, MAX_FRAMES_IN_FLIGHT> m_descriptorSets{};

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

        std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> m_cullDataBindlessIndices{};
        std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> m_indirectOutBindlessIndices{};

        uint32_t m_drawnChunksCount   = 0u;
        bool m_distanceCullingEnabled = false;
        float m_maxDrawDistance       = 100.0f;
    };
} // namespace voxl
