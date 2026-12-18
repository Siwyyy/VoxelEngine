#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>

#include "RHITypes.h"
#include "ResourceHandle.h"
#include "Result.h"

namespace voxl
{
    namespace rhi
    {
        class VulkanCommandList;
        class VulkanDevice;

        using RGTextureHandle = uint32_t;
        using RGBufferHandle  = uint32_t;
        using RGPassHandle    = uint32_t;

        inline constexpr uint32_t INVALID_RG_HANDLE = ~0u;

        struct ResourceState
        {
            VkPipelineStageFlags2 stageMask = VK_PIPELINE_STAGE_2_NONE;
            VkAccessFlags2 accessMask       = VK_ACCESS_2_NONE;
            VkImageLayout layout            = VK_IMAGE_LAYOUT_UNDEFINED;
            uint32_t queueFamilyIndex       = VK_QUEUE_FAMILY_IGNORED;
        };

        struct ResourceUsage
        {
            ResourceState state{};
            bool isWritten = false;
        };

        struct PassDependency
        {
            RGPassHandle srcPass = INVALID_RG_HANDLE;
            RGPassHandle dstPass = INVALID_RG_HANDLE;
            std::vector<VkImageMemoryBarrier2> imageBarriers;
            std::vector<VkBufferMemoryBarrier2> bufferBarriers;
        };

        struct TransientMemoryStats
        {
            uint64_t totalUnaliasedBytes = 0u;
            uint64_t totalAliasedBytes   = 0u;
            uint32_t transientTextures   = 0u;
            uint32_t transientBuffers    = 0u;
            uint32_t heapCount           = 0u;
        };

        class RGPass
        {
        public:
            std::string name;
            RGPassHandle handle = INVALID_RG_HANDLE;

            std::function<void(VulkanCommandList&)> executeCallback;

            std::unordered_map<RGTextureHandle, ResourceUsage> textureUsages;
            std::unordered_map<RGBufferHandle, ResourceUsage> bufferUsages;

            bool hasSideEffects = false;

            RGPass& readTexture(RGTextureHandle texHandle,
                                VkPipelineStageFlags2 stage,
                                VkAccessFlags2 access,
                                VkImageLayout layout      = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                uint32_t queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED);

            RGPass& writeTexture(RGTextureHandle texHandle,
                                 VkPipelineStageFlags2 stage,
                                 VkAccessFlags2 access,
                                 VkImageLayout layout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                 uint32_t queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED);

            RGPass& readBuffer(RGBufferHandle bufHandle,
                               VkPipelineStageFlags2 stage,
                               VkAccessFlags2 access,
                               uint32_t queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED);

            RGPass& writeBuffer(RGBufferHandle bufHandle,
                                VkPipelineStageFlags2 stage,
                                VkAccessFlags2 access,
                                uint32_t queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED);

            RGPass& setSideEffect(bool sideEffect = true);
            RGPass& setExecute(std::function<void(VulkanCommandList&)> callback);
        };

        class RenderGraph
        {
        public:
            static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2u;

            explicit RenderGraph(VulkanDevice* device);
            ~RenderGraph();

            RenderGraph(const RenderGraph&)            = delete;
            RenderGraph& operator=(const RenderGraph&) = delete;

            RGPass& addPass(const std::string& name);

            RGTextureHandle importTexture(const std::string& name,
                                          TextureHandle handle,
                                          const ResourceState& initialState,
                                          std::optional<ResourceState> finalState = std::nullopt,
                                          VkImageAspectFlags aspectMask           = 0u,
                                          uint32_t mipLevels                      = 1u,
                                          uint32_t arrayLayers                    = 1u);

            RGTextureHandle importTexture(const std::string& name,
                                          VkImage image,
                                          VkImageAspectFlags aspectMask,
                                          const ResourceState& initialState,
                                          std::optional<ResourceState> finalState = std::nullopt,
                                          VkImageView imageView                   = VK_NULL_HANDLE,
                                          uint32_t mipLevels                      = 1u,
                                          uint32_t arrayLayers                    = 1u);

            RGBufferHandle importBuffer(const std::string& name,
                                        BufferHandle handle,
                                        const ResourceState& initialState,
                                        std::optional<ResourceState> finalState = std::nullopt,
                                        uint64_t size                           = VK_WHOLE_SIZE);

            RGBufferHandle importBuffer(const std::string& name,
                                        VkBuffer buffer,
                                        const ResourceState& initialState,
                                        std::optional<ResourceState> finalState = std::nullopt,
                                        uint64_t size                           = VK_WHOLE_SIZE);

            RGTextureHandle createTransientTexture(const std::string& name, const TextureDesc& desc);
            RGBufferHandle createTransientBuffer(const std::string& name, const BufferDesc& desc);

            [[nodiscard]] Result<void> compile();

            void execute(VulkanCommandList& cmdList);
            void execute(VkCommandBuffer commandBuffer);

            void reset();
            void reset(uint32_t frameIndex);
            void releaseTransientHeaps();

            [[nodiscard]] TextureHandle getTextureHandle(RGTextureHandle handle) const;
            [[nodiscard]] BufferHandle getBufferHandle(RGBufferHandle handle) const;
            [[nodiscard]] VkImage getVkImage(RGTextureHandle handle) const;
            [[nodiscard]] VkImageView getVkImageView(RGTextureHandle handle) const;
            [[nodiscard]] VkBuffer getVkBuffer(RGBufferHandle handle) const;

            [[nodiscard]] const std::vector<RGPassHandle>& getSortedPasses() const { return m_sortedPasses; }
            [[nodiscard]] const std::vector<PassDependency>& getDependencies() const { return m_dependencies; }
            [[nodiscard]] const TransientMemoryStats& getTransientMemoryStats() const { return m_transientStats; }

        private:
            struct TextureNode
            {
                std::string name;
                TextureDesc desc{};
                bool isExternal               = false;
                VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                uint32_t mipLevels            = 1u;
                uint32_t arrayLayers          = 1u;

                TextureHandle rhiHandle{};
                VkImage vkImage         = VK_NULL_HANDLE;
                VkImageView vkImageView = VK_NULL_HANDLE;

                ResourceState initialState{};
                std::optional<ResourceState> finalState;

                uint32_t firstPass     = INVALID_RG_HANDLE;
                uint32_t lastPass      = 0u;
                bool isReferenced      = false;
                bool hasAliasedOverlap = false;
                uint64_t aliasedOffset = 0u;
                uint64_t memorySize    = 0u;
            };

            struct BufferNode
            {
                std::string name;
                BufferDesc desc{};
                bool isExternal = false;
                uint64_t size   = VK_WHOLE_SIZE;

                BufferHandle rhiHandle{};
                VkBuffer vkBuffer = VK_NULL_HANDLE;

                ResourceState initialState{};
                std::optional<ResourceState> finalState;

                uint32_t firstPass     = INVALID_RG_HANDLE;
                uint32_t lastPass      = 0u;
                bool isReferenced      = false;
                bool hasAliasedOverlap = false;
                uint64_t aliasedOffset = 0u;
                uint64_t memorySize    = 0u;
            };

            struct HeapPoolKey
            {
                MemoryType memoryType   = MemoryType::DeviceLocal;
                bool isImage            = false;
                uint32_t memoryTypeBits = 0u;

                bool operator==(const HeapPoolKey& other) const = default;
            };

            struct HeapPoolKeyHash
            {
                size_t operator()(const HeapPoolKey& key) const noexcept;
            };

            struct CachedHeap
            {
                MemoryHeapHandle handle{};
                uint64_t size = 0u;
            };

            void destroyTransientResourcesForSlot(uint32_t frameSlot);
            void destroyAllTransientResources();
            [[nodiscard]] Result<void> validatePassUsages() const;
            void buildAdjacencyLists(std::vector<std::vector<RGPassHandle>>& adj,
                                     std::vector<std::vector<RGPassHandle>>& reverseAdj,
                                     std::vector<uint32_t>& inDegree) const;
            [[nodiscard]] Result<void> topologicalSortAndCull(const std::vector<std::vector<RGPassHandle>>& adj,
                                                              const std::vector<std::vector<RGPassHandle>>& reverseAdj,
                                                              std::vector<uint32_t>& inDegree);
            void calculateLifetimes();
            [[nodiscard]] Result<void> allocateTransientMemory();
            void generateSync2Barriers();

            VulkanDevice* m_device = nullptr;

            std::vector<std::unique_ptr<RGPass>> m_passes;
            std::vector<RGPassHandle> m_sortedPasses;
            std::vector<PassDependency> m_dependencies;

            std::vector<TextureNode> m_textures;
            std::vector<BufferNode> m_buffers;

            std::unordered_map<RGPassHandle, std::vector<VkImageMemoryBarrier2>> m_imageBarriersPerPass;
            std::unordered_map<RGPassHandle, std::vector<VkBufferMemoryBarrier2>> m_bufferBarriersPerPass;
            std::vector<VkImageMemoryBarrier2> m_finalImageBarriers;
            std::vector<VkBufferMemoryBarrier2> m_finalBufferBarriers;

            std::array<std::vector<TextureHandle>, MAX_FRAMES_IN_FLIGHT> m_transientTextureHandles;
            std::array<std::vector<BufferHandle>, MAX_FRAMES_IN_FLIGHT> m_transientBufferHandles;

            std::array<std::unordered_map<HeapPoolKey, CachedHeap, HeapPoolKeyHash>, MAX_FRAMES_IN_FLIGHT> m_frameHeapPools;
            uint32_t m_currentFrameSlot = 0u;

            TransientMemoryStats m_transientStats{};
            bool m_compiled = false;
        };
    } // namespace rhi
} // namespace voxl
