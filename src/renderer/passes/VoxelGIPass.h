#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include "renderer/RHI/RenderGraph.h"
#include "renderer/RHI/ResourceHandle.h"
#include "renderer/RHI/Vulkan/VulkanAccelerationStructure.h"
#include "renderer/RHI/Vulkan/VulkanBindless.h"
#include "renderer/RHI/Vulkan/VulkanDevice.h"
#include "renderer/RHI/Vulkan/VulkanSBT.h"

namespace voxl
{
    class Chunk;

    class VoxelGIPass
    {
    public:
        static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;

        VoxelGIPass()  = default;
        ~VoxelGIPass() = default;

        VoxelGIPass(const VoxelGIPass&)            = delete;
        VoxelGIPass& operator=(const VoxelGIPass&) = delete;

        void init(rhi::VulkanDevice* device, VkExtent2D extent);
        void cleanup();
        void onResize(VkExtent2D extent);

        [[nodiscard]] rhi::RGTextureHandle addPass(rhi::RenderGraph& renderGraph,
                                                   uint32_t frameIndex,
                                                   VkExtent2D extent,
                                                   const glm::mat4& viewMatrix,
                                                   const glm::mat4& projMatrix,
                                                   const std::vector<Chunk*>& chunks);

        [[nodiscard]] bool isEnabled() const { return m_rtEnabled; }
        [[nodiscard]] rhi::TextureHandle getGIImageHandle() const { return m_giImageHandle; }
        [[nodiscard]] VkImageView getGIImageView() const;
        [[nodiscard]] VkSampler getGISampler() const { return m_giSampler; }
        [[nodiscard]] uint32_t getGIBindlessIndex() const { return m_giBindlessIndex; }

    private:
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

        void createGIImage(VkExtent2D extent);
        void destroyGIImage();
        void updateDescriptorSet(uint32_t frameIndex);

        rhi::VulkanDevice* m_device = nullptr;
        bool m_rtEnabled            = false;

        std::unique_ptr<rhi::VulkanAccelerationStructureBuilder> m_asBuilder;
        rhi::TextureHandle m_giImageHandle{};
        VkSampler m_giSampler      = VK_NULL_HANDLE;
        uint32_t m_giBindlessIndex = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;

        VkDescriptorSetLayout m_descriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool m_descriptorPool           = VK_NULL_HANDLE;
        VkPipelineLayout m_pipelineLayout           = VK_NULL_HANDLE;
        VkPipeline m_pipeline                       = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, MAX_FRAMES_IN_FLIGHT> m_descriptorSets{};
        rhi::ShaderBindingTable m_sbt;

        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_paramsBuffers{};
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_paramsMapped{};
        std::array<rhi::ASBuildResult, MAX_FRAMES_IN_FLIGHT> m_blasResults{};
        std::array<rhi::ASBuildResult, MAX_FRAMES_IN_FLIGHT> m_tlasResults{};
        std::array<uint64_t, MAX_FRAMES_IN_FLIGHT> m_sceneHashes{};
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_descriptorDirty = {true, true};
        uint32_t m_frameCounter                                  = 0u;
    };
} // namespace voxl
