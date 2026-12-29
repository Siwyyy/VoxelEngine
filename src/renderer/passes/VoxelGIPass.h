#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include "renderer/RHI/RenderGraph.h"
#include "renderer/RHI/ResourceHandle.h"
#include "renderer/RHI/Vulkan/VulkanAccelerationStructure.h"
#include "renderer/RHI/Vulkan/VulkanDevice.h"
#include "renderer/RHI/Vulkan/VulkanSBT.h"
#include "renderer/RenderSettings.h"

namespace voxl
{
    class Chunk;

    class VoxelGIPass
    {
    public:
        static constexpr uint32_t MAX_FRAMES_IN_FLIGHT      = rhi::VulkanDevice::MAX_FRAMES_IN_FLIGHT;
        static constexpr uint32_t MAX_RT_INSTANCES          = 32768u;
        static constexpr uint32_t MAX_BLAS_BUILDS_PER_FRAME = 32u;

        VoxelGIPass();
        ~VoxelGIPass() = default;

        VoxelGIPass(const VoxelGIPass&)            = delete;
        VoxelGIPass& operator=(const VoxelGIPass&) = delete;

        // Lifecycle & Pass Registration
        void init(rhi::VulkanDevice* device, VkExtent2D extent, VkBuffer megaVertexBuffer, VkBuffer megaIndexBuffer);
        void cleanup();
        void onResize(VkExtent2D extent);

        [[nodiscard]] rhi::RGTextureHandle addPass(rhi::RenderGraph& renderGraph,
                                                   uint32_t frameIndex,
                                                   VkExtent2D extent,
                                                   const glm::mat4& viewMatrix,
                                                   const glm::mat4& projMatrix,
                                                   const AtmosphereParams& atmosphere,
                                                   bool enabledByUser,
                                                   const std::vector<Chunk*>& chunks);

        // Queries & GI Outputs
        [[nodiscard]] bool isEnabled() const { return m_rtEnabled; }
        [[nodiscard]] rhi::TextureHandle getGIImageHandle(uint32_t frameIndex) const { return m_giImageHandles[frameIndex % MAX_FRAMES_IN_FLIGHT]; }
        [[nodiscard]] VkImageView getGIImageView(uint32_t frameIndex) const;
        [[nodiscard]] VkSampler getGISampler() const { return m_giSampler; }
        [[nodiscard]] uint32_t getGIBindlessIndex(uint32_t frameIndex) const { return m_giBindlessIndices[frameIndex % MAX_FRAMES_IN_FLIGHT]; }

    private:
        // GPU Shader Layouts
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

        struct GeometryOffset
        {
            uint32_t firstVertex = 0u;
            uint32_t firstIndex  = 0u;
        };
        static_assert(sizeof(GeometryOffset) == 8u, "GeometryOffset must match std430 shader layout");

        // BLAS Cache & Build Types
        struct ChunkMeshKey
        {
            uint32_t vertexOffset = 0u;
            uint32_t indexOffset  = 0u;
            uint32_t indexCount   = 0u;

            bool operator==(const ChunkMeshKey& other) const = default;
        };

        struct ChunkBLASEntry
        {
            ChunkMeshKey key{};
            rhi::AccelerationStructureHandle blas{};
            uint32_t firstVertex   = 0u;
            uint32_t firstIndex    = 0u;
            uint64_t lastSeenFrame = 0u;
        };

        struct PendingBLASBuild
        {
            const Chunk* chunkPtr = nullptr;
            ChunkMeshKey key{};
            rhi::TriangleMeshSlice slice{};
            uint32_t firstVertex = 0u;
            uint32_t firstIndex  = 0u;
        };

        // Internal Helpers
        void createGIImages(VkExtent2D extent);
        void destroyGIImages();
        void destroyAllCachedBLAS();
        void updateDescriptorSet(uint32_t frameIndex);

        // Core & Geometry References
        rhi::VulkanDevice* m_device = nullptr;
        bool m_rtEnabled            = false;

        VkBuffer m_megaVertexBuffer      = VK_NULL_HANDLE;
        VkBuffer m_megaIndexBuffer       = VK_NULL_HANDLE;
        VkDeviceAddress m_megaVertexAddr = 0u;
        VkDeviceAddress m_megaIndexAddr  = 0u;

        // Acceleration Structure Builder & GI Outputs
        std::unique_ptr<rhi::VulkanAccelerationStructureBuilder> m_asBuilder;
        std::array<rhi::TextureHandle, MAX_FRAMES_IN_FLIGHT> m_giImageHandles{};
        std::array<uint32_t, MAX_FRAMES_IN_FLIGHT> m_giBindlessIndices{};
        VkSampler m_giSampler = VK_NULL_HANDLE;

        // Ray Tracing Pipeline & Descriptors
        VkDescriptorSetLayout m_descriptorSetLayout = VK_NULL_HANDLE;
        VkDescriptorPool m_descriptorPool           = VK_NULL_HANDLE;
        VkPipelineLayout m_pipelineLayout           = VK_NULL_HANDLE;
        VkPipeline m_pipeline                       = VK_NULL_HANDLE;
        std::array<VkDescriptorSet, MAX_FRAMES_IN_FLIGHT> m_descriptorSets{};
        rhi::ShaderBindingTable m_sbt;

        // Per-Frame Parameters
        std::array<rhi::BufferHandle, MAX_FRAMES_IN_FLIGHT> m_paramsBuffers{};
        std::array<void*, MAX_FRAMES_IN_FLIGHT> m_paramsMapped{};

        // Per-chunk cached BLASes + shared read-only TLAS & geometry offset table
        std::unordered_map<const Chunk*, ChunkBLASEntry> m_chunkBlasCache;
        rhi::ASBuildResult m_tlasResult{};
        rhi::BufferHandle m_geoOffsetBuffer{};
        std::array<bool, MAX_FRAMES_IN_FLIGHT> m_descriptorDirty = {true, true};
        uint64_t m_frameCounter                                  = 0u;
    };
} // namespace voxl
