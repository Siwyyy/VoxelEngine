#include "RenderGraph.h"

#include <algorithm>
#include <functional>
#include <queue>
#include <unordered_set>
#include <utility>

#include "Vulkan/VulkanCommandList.h"
#include "Vulkan/VulkanDevice.h"

namespace voxl
{
    namespace rhi
    {
        static_assert(RenderGraph::MAX_FRAMES_IN_FLIGHT == VulkanDevice::MAX_FRAMES_IN_FLIGHT,
                      "RenderGraph::MAX_FRAMES_IN_FLIGHT must match VulkanDevice::MAX_FRAMES_IN_FLIGHT");

        namespace
        {
            constexpr uint64_t kHeapSizeGranularity = 65536u;

            [[nodiscard]] uint64_t alignUp(uint64_t value, uint64_t alignment)
            {
                if (alignment <= 1u)
                {
                    return value;
                }
                const uint64_t remainder = value % alignment;
                return remainder == 0u ? value : value + (alignment - remainder);
            }

            [[nodiscard]] bool isWriteAccess(VkAccessFlags2 access)
            {
                constexpr VkAccessFlags2 kWriteAccessMask =
                    VK_ACCESS_2_SHADER_WRITE_BIT |
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_2_TRANSFER_WRITE_BIT |
                    VK_ACCESS_2_HOST_WRITE_BIT |
                    VK_ACCESS_2_MEMORY_WRITE_BIT |
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                return (access & kWriteAccessMask) != 0u;
            }

            [[nodiscard]] bool rangesOverlap(uint64_t aStart, uint64_t aEnd, uint64_t bStart, uint64_t bEnd)
            {
                return aStart < bEnd && bStart < aEnd;
            }

            [[nodiscard]] bool lifetimesOverlap(uint32_t aFirst, uint32_t aLast, uint32_t bFirst, uint32_t bLast)
            {
                return !(aLast < bFirst || aFirst > bLast);
            }

            [[nodiscard]] uint64_t packEdgeKey(RGPassHandle src, RGPassHandle dst)
            {
                return (static_cast<uint64_t>(src) << 32u) | static_cast<uint64_t>(dst);
            }

            struct TransientResourceEntry
            {
                uint32_t resourceIndex  = INVALID_RG_HANDLE;
                bool isImage            = false;
                uint64_t size           = 0u;
                uint64_t alignment      = 1u;
                uint32_t firstPass      = INVALID_RG_HANDLE;
                uint32_t lastPass       = 0u;
                uint64_t assignedOffset = 0u;
            };

            struct ByteInterval
            {
                uint64_t start = 0u;
                uint64_t end   = 0u;
            };
        } // namespace

        RGPass& RGPass::readTexture(RGTextureHandle texHandle,
                                    VkPipelineStageFlags2 stage,
                                    VkAccessFlags2 access,
                                    VkImageLayout layout,
                                    uint32_t queueFamilyIndex)
        {
            auto it = textureUsages.find(texHandle);
            if (it == textureUsages.end())
            {
                textureUsages.emplace(texHandle, ResourceUsage{
                                                     .state = {
                                                         .stageMask        = stage,
                                                         .accessMask       = access,
                                                         .layout           = layout,
                                                         .queueFamilyIndex = queueFamilyIndex,
                                                     },
                                                     .isWritten = false,
                                                 });
            }
            else
            {
                it->second.state.stageMask |= stage;
                it->second.state.accessMask |= access;
                if (!it->second.isWritten)
                {
                    it->second.state.layout = layout;
                }
                if (queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED)
                {
                    it->second.state.queueFamilyIndex = queueFamilyIndex;
                }
            }
            return *this;
        }

        RGPass& RGPass::writeTexture(RGTextureHandle texHandle,
                                     VkPipelineStageFlags2 stage,
                                     VkAccessFlags2 access,
                                     VkImageLayout layout,
                                     uint32_t queueFamilyIndex)
        {
            auto it = textureUsages.find(texHandle);
            if (it == textureUsages.end())
            {
                textureUsages.emplace(texHandle, ResourceUsage{
                                                     .state = {
                                                         .stageMask        = stage,
                                                         .accessMask       = access,
                                                         .layout           = layout,
                                                         .queueFamilyIndex = queueFamilyIndex,
                                                     },
                                                     .isWritten = true,
                                                 });
            }
            else
            {
                it->second.state.stageMask |= stage;
                it->second.state.accessMask |= access;
                it->second.state.layout = layout;
                it->second.isWritten    = true;
                if (queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED)
                {
                    it->second.state.queueFamilyIndex = queueFamilyIndex;
                }
            }
            return *this;
        }

        RGPass& RGPass::readBuffer(RGBufferHandle bufHandle,
                                   VkPipelineStageFlags2 stage,
                                   VkAccessFlags2 access,
                                   uint32_t queueFamilyIndex)
        {
            auto it = bufferUsages.find(bufHandle);
            if (it == bufferUsages.end())
            {
                bufferUsages.emplace(bufHandle, ResourceUsage{
                                                    .state = {
                                                        .stageMask        = stage,
                                                        .accessMask       = access,
                                                        .layout           = VK_IMAGE_LAYOUT_UNDEFINED,
                                                        .queueFamilyIndex = queueFamilyIndex,
                                                    },
                                                    .isWritten = false,
                                                });
            }
            else
            {
                it->second.state.stageMask |= stage;
                it->second.state.accessMask |= access;
                if (queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED)
                {
                    it->second.state.queueFamilyIndex = queueFamilyIndex;
                }
            }
            return *this;
        }

        RGPass& RGPass::writeBuffer(RGBufferHandle bufHandle,
                                    VkPipelineStageFlags2 stage,
                                    VkAccessFlags2 access,
                                    uint32_t queueFamilyIndex)
        {
            auto it = bufferUsages.find(bufHandle);
            if (it == bufferUsages.end())
            {
                bufferUsages.emplace(bufHandle, ResourceUsage{
                                                    .state = {
                                                        .stageMask        = stage,
                                                        .accessMask       = access,
                                                        .layout           = VK_IMAGE_LAYOUT_UNDEFINED,
                                                        .queueFamilyIndex = queueFamilyIndex,
                                                    },
                                                    .isWritten = true,
                                                });
            }
            else
            {
                it->second.state.stageMask |= stage;
                it->second.state.accessMask |= access;
                it->second.isWritten = true;
                if (queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED)
                {
                    it->second.state.queueFamilyIndex = queueFamilyIndex;
                }
            }
            return *this;
        }

        RGPass& RGPass::setSideEffect(bool sideEffect)
        {
            hasSideEffects = sideEffect;
            return *this;
        }

        RGPass& RGPass::setExecute(std::function<void(VulkanCommandList&)> callback)
        {
            executeCallback = std::move(callback);
            return *this;
        }

        size_t RenderGraph::HeapPoolKeyHash::operator()(const HeapPoolKey& key) const noexcept
        {
            size_t hash = std::hash<uint32_t>{}(static_cast<uint32_t>(key.memoryType));
            hash ^= std::hash<bool>{}(key.isImage) + 0x9E3779B9u + (hash << 6u) + (hash >> 2u);
            hash ^= std::hash<uint32_t>{}(key.memoryTypeBits) + 0x9E3779B9u + (hash << 6u) + (hash >> 2u);
            return hash;
        }

        RenderGraph::RenderGraph(VulkanDevice* device)
            : m_device(device)
        {
        }

        RenderGraph::~RenderGraph()
        {
            releaseTransientHeaps();
        }

        RGPass& RenderGraph::addPass(const std::string& name)
        {
            auto pass    = std::make_unique<RGPass>();
            pass->name   = name;
            pass->handle = static_cast<RGPassHandle>(m_passes.size());
            RGPass& ref  = *pass;
            m_passes.push_back(std::move(pass));
            m_compiled = false;
            return ref;
        }

        RGTextureHandle RenderGraph::importTexture(const std::string& name,
                                                   TextureHandle handle,
                                                   const ResourceState& initialState,
                                                   std::optional<ResourceState> finalState,
                                                   VkImageAspectFlags aspectMask,
                                                   uint32_t mipLevels,
                                                   uint32_t arrayLayers)
        {
            VkImage vkImage                 = VK_NULL_HANDLE;
            VkImageView vkImageView         = VK_NULL_HANDLE;
            VkImageAspectFlags resolvedMask = aspectMask;

            if (m_device != nullptr && handle.isValid())
            {
                vkImage     = m_device->getVkImage(handle);
                vkImageView = m_device->getVkImageView(handle);
                if (resolvedMask == 0u)
                {
                    resolvedMask = m_device->getTextureAspectMask(handle);
                }
            }

            if (resolvedMask == 0u)
            {
                resolvedMask = VK_IMAGE_ASPECT_COLOR_BIT;
            }

            const RGTextureHandle rgHandle = static_cast<RGTextureHandle>(m_textures.size());
            m_textures.push_back(TextureNode{
                .name         = name,
                .isExternal   = true,
                .aspectMask   = resolvedMask,
                .mipLevels    = mipLevels > 0u ? mipLevels : 1u,
                .arrayLayers  = arrayLayers > 0u ? arrayLayers : 1u,
                .rhiHandle    = handle,
                .vkImage      = vkImage,
                .vkImageView  = vkImageView,
                .initialState = initialState,
                .finalState   = finalState,
            });
            m_compiled = false;
            return rgHandle;
        }

        RGTextureHandle RenderGraph::importTexture(const std::string& name,
                                                   VkImage image,
                                                   VkImageAspectFlags aspectMask,
                                                   const ResourceState& initialState,
                                                   std::optional<ResourceState> finalState,
                                                   VkImageView imageView,
                                                   uint32_t mipLevels,
                                                   uint32_t arrayLayers)
        {
            const RGTextureHandle rgHandle = static_cast<RGTextureHandle>(m_textures.size());
            m_textures.push_back(TextureNode{
                .name         = name,
                .isExternal   = true,
                .aspectMask   = aspectMask != 0u ? aspectMask : VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevels    = mipLevels > 0u ? mipLevels : 1u,
                .arrayLayers  = arrayLayers > 0u ? arrayLayers : 1u,
                .rhiHandle    = {},
                .vkImage      = image,
                .vkImageView  = imageView,
                .initialState = initialState,
                .finalState   = finalState,
            });
            m_compiled = false;
            return rgHandle;
        }

        RGBufferHandle RenderGraph::importBuffer(const std::string& name,
                                                 BufferHandle handle,
                                                 const ResourceState& initialState,
                                                 std::optional<ResourceState> finalState,
                                                 uint64_t size)
        {
            VkBuffer vkBuffer = VK_NULL_HANDLE;
            if (m_device != nullptr && handle.isValid())
            {
                vkBuffer = m_device->getVkBuffer(handle);
            }

            const RGBufferHandle rgHandle = static_cast<RGBufferHandle>(m_buffers.size());
            m_buffers.push_back(BufferNode{
                .name         = name,
                .isExternal   = true,
                .size         = size,
                .rhiHandle    = handle,
                .vkBuffer     = vkBuffer,
                .initialState = initialState,
                .finalState   = finalState,
            });
            m_compiled = false;
            return rgHandle;
        }

        RGBufferHandle RenderGraph::importBuffer(const std::string& name,
                                                 VkBuffer buffer,
                                                 const ResourceState& initialState,
                                                 std::optional<ResourceState> finalState,
                                                 uint64_t size)
        {
            const RGBufferHandle rgHandle = static_cast<RGBufferHandle>(m_buffers.size());
            m_buffers.push_back(BufferNode{
                .name         = name,
                .isExternal   = true,
                .size         = size,
                .rhiHandle    = {},
                .vkBuffer     = buffer,
                .initialState = initialState,
                .finalState   = finalState,
            });
            m_compiled = false;
            return rgHandle;
        }

        RGTextureHandle RenderGraph::createTransientTexture(const std::string& name, const TextureDesc& desc)
        {
            const RGTextureHandle rgHandle = static_cast<RGTextureHandle>(m_textures.size());
            m_textures.push_back(TextureNode{
                .name         = name,
                .desc         = desc,
                .isExternal   = false,
                .aspectMask   = desc.aspectMask != 0u ? desc.aspectMask : VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevels    = desc.mipLevels > 0u ? desc.mipLevels : 1u,
                .arrayLayers  = 1u,
                .initialState = {
                    .stageMask        = VK_PIPELINE_STAGE_2_NONE,
                    .accessMask       = VK_ACCESS_2_NONE,
                    .layout           = VK_IMAGE_LAYOUT_UNDEFINED,
                    .queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                },
            });
            m_compiled = false;
            return rgHandle;
        }

        RGBufferHandle RenderGraph::createTransientBuffer(const std::string& name, const BufferDesc& desc)
        {
            const RGBufferHandle rgHandle = static_cast<RGBufferHandle>(m_buffers.size());
            m_buffers.push_back(BufferNode{
                .name         = name,
                .desc         = desc,
                .isExternal   = false,
                .size         = desc.size,
                .initialState = {
                    .stageMask        = VK_PIPELINE_STAGE_2_NONE,
                    .accessMask       = VK_ACCESS_2_NONE,
                    .layout           = VK_IMAGE_LAYOUT_UNDEFINED,
                    .queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                },
            });
            m_compiled = false;
            return rgHandle;
        }

        Result<void> RenderGraph::compile()
        {
            if (m_device == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            destroyTransientResourcesForSlot(m_currentFrameSlot);
            m_sortedPasses.clear();
            m_dependencies.clear();
            m_imageBarriersPerPass.clear();
            m_bufferBarriersPerPass.clear();
            m_finalImageBarriers.clear();
            m_finalBufferBarriers.clear();
            m_transientStats = {};
            m_compiled       = false;

            RHI_TRY_VOID(validatePassUsages());

            if (!m_passes.empty())
            {
                std::vector<std::vector<RGPassHandle>> adj(m_passes.size());
                std::vector<std::vector<RGPassHandle>> reverseAdj(m_passes.size());
                std::vector<uint32_t> inDegree(m_passes.size(), 0u);

                buildAdjacencyLists(adj, reverseAdj, inDegree);
                RHI_TRY_VOID(topologicalSortAndCull(adj, reverseAdj, inDegree));
            }

            calculateLifetimes();
            RHI_TRY_VOID(allocateTransientMemory());
            generateSync2Barriers();

            m_compiled = true;
            return {};
        }

        void RenderGraph::execute(VulkanCommandList& cmdList)
        {
            if (!m_compiled)
            {
                return;
            }

            const VkCommandBuffer vkCmd = cmdList.getVkCommandBuffer();
            if (vkCmd == VK_NULL_HANDLE)
            {
                return;
            }

            for (const RGPassHandle passHandle : m_sortedPasses)
            {
                const auto imgIt = m_imageBarriersPerPass.find(passHandle);
                const auto bufIt = m_bufferBarriersPerPass.find(passHandle);

                const bool hasImgBarriers = imgIt != m_imageBarriersPerPass.end() && !imgIt->second.empty();
                const bool hasBufBarriers = bufIt != m_bufferBarriersPerPass.end() && !bufIt->second.empty();

                if (hasImgBarriers || hasBufBarriers)
                {
                    VkDependencyInfo depInfo{
                        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                    };

                    if (hasImgBarriers)
                    {
                        depInfo.imageMemoryBarrierCount = static_cast<uint32_t>(imgIt->second.size());
                        depInfo.pImageMemoryBarriers    = imgIt->second.data();
                    }

                    if (hasBufBarriers)
                    {
                        depInfo.bufferMemoryBarrierCount = static_cast<uint32_t>(bufIt->second.size());
                        depInfo.pBufferMemoryBarriers    = bufIt->second.data();
                    }

                    vkCmdPipelineBarrier2(vkCmd, &depInfo);
                }

                const RGPass& pass = *m_passes[passHandle];
                if (pass.executeCallback)
                {
                    pass.executeCallback(cmdList);
                }
            }

            if (!m_finalImageBarriers.empty() || !m_finalBufferBarriers.empty())
            {
                const VkDependencyInfo finalDepInfo{
                    .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                    .bufferMemoryBarrierCount = static_cast<uint32_t>(m_finalBufferBarriers.size()),
                    .pBufferMemoryBarriers    = m_finalBufferBarriers.empty() ? nullptr : m_finalBufferBarriers.data(),
                    .imageMemoryBarrierCount  = static_cast<uint32_t>(m_finalImageBarriers.size()),
                    .pImageMemoryBarriers     = m_finalImageBarriers.empty() ? nullptr : m_finalImageBarriers.data(),
                };
                vkCmdPipelineBarrier2(vkCmd, &finalDepInfo);
            }
        }

        void RenderGraph::execute(VkCommandBuffer commandBuffer)
        {
            if (commandBuffer == VK_NULL_HANDLE)
            {
                return;
            }

            VulkanCommandList tempCmdList(m_device, commandBuffer, QueueType::Graphics);
            execute(tempCmdList);
        }

        void RenderGraph::reset()
        {
            reset((m_currentFrameSlot + 1u) % MAX_FRAMES_IN_FLIGHT);
        }

        void RenderGraph::reset(uint32_t frameIndex)
        {
            m_currentFrameSlot = frameIndex % MAX_FRAMES_IN_FLIGHT;
            destroyTransientResourcesForSlot(m_currentFrameSlot);

            m_passes.clear();
            m_sortedPasses.clear();
            m_dependencies.clear();
            m_textures.clear();
            m_buffers.clear();
            m_imageBarriersPerPass.clear();
            m_bufferBarriersPerPass.clear();
            m_finalImageBarriers.clear();
            m_finalBufferBarriers.clear();
            m_transientStats = {};
            m_compiled       = false;
        }

        void RenderGraph::releaseTransientHeaps()
        {
            destroyAllTransientResources();

            if (m_device != nullptr)
            {
                for (auto& framePool : m_frameHeapPools)
                {
                    for (auto& [key, cachedHeap] : framePool)
                    {
                        if (cachedHeap.handle.isValid())
                        {
                            m_device->freeMemoryHeap(cachedHeap.handle);
                        }
                    }
                    framePool.clear();
                }
            }
            else
            {
                for (auto& framePool : m_frameHeapPools)
                {
                    framePool.clear();
                }
            }

            m_passes.clear();
            m_sortedPasses.clear();
            m_dependencies.clear();
            m_textures.clear();
            m_buffers.clear();
            m_imageBarriersPerPass.clear();
            m_bufferBarriersPerPass.clear();
            m_finalImageBarriers.clear();
            m_finalBufferBarriers.clear();
            m_transientStats = {};
            m_compiled       = false;
        }

        TextureHandle RenderGraph::getTextureHandle(RGTextureHandle handle) const
        {
            if (handle >= m_textures.size())
            {
                return {};
            }
            return m_textures[handle].rhiHandle;
        }

        BufferHandle RenderGraph::getBufferHandle(RGBufferHandle handle) const
        {
            if (handle >= m_buffers.size())
            {
                return {};
            }
            return m_buffers[handle].rhiHandle;
        }

        VkImage RenderGraph::getVkImage(RGTextureHandle handle) const
        {
            if (handle >= m_textures.size())
            {
                return VK_NULL_HANDLE;
            }
            return m_textures[handle].vkImage;
        }

        VkImageView RenderGraph::getVkImageView(RGTextureHandle handle) const
        {
            if (handle >= m_textures.size())
            {
                return VK_NULL_HANDLE;
            }
            return m_textures[handle].vkImageView;
        }

        VkBuffer RenderGraph::getVkBuffer(RGBufferHandle handle) const
        {
            if (handle >= m_buffers.size())
            {
                return VK_NULL_HANDLE;
            }
            return m_buffers[handle].vkBuffer;
        }

        void RenderGraph::destroyTransientResourcesForSlot(uint32_t frameSlot)
        {
            const uint32_t slot = frameSlot % MAX_FRAMES_IN_FLIGHT;
            if (m_device != nullptr)
            {
                for (const TextureHandle handle : m_transientTextureHandles[slot])
                {
                    if (handle.isValid())
                    {
                        m_device->destroyTexture(handle);
                    }
                }

                for (const BufferHandle handle : m_transientBufferHandles[slot])
                {
                    if (handle.isValid())
                    {
                        m_device->destroyBuffer(handle);
                    }
                }
            }

            m_transientTextureHandles[slot].clear();
            m_transientBufferHandles[slot].clear();

            for (auto& tex : m_textures)
            {
                if (!tex.isExternal)
                {
                    tex.rhiHandle         = {};
                    tex.vkImage           = VK_NULL_HANDLE;
                    tex.vkImageView       = VK_NULL_HANDLE;
                    tex.hasAliasedOverlap = false;
                    tex.aliasedOffset     = 0u;
                    tex.memorySize        = 0u;
                }
            }

            for (auto& buf : m_buffers)
            {
                if (!buf.isExternal)
                {
                    buf.rhiHandle         = {};
                    buf.vkBuffer          = VK_NULL_HANDLE;
                    buf.hasAliasedOverlap = false;
                    buf.aliasedOffset     = 0u;
                    buf.memorySize        = 0u;
                }
            }
        }

        void RenderGraph::destroyAllTransientResources()
        {
            for (uint32_t slot = 0u; slot < MAX_FRAMES_IN_FLIGHT; ++slot)
            {
                destroyTransientResourcesForSlot(slot);
            }
        }

        Result<void> RenderGraph::validatePassUsages() const
        {
            for (const auto& pass : m_passes)
            {
                for (const auto& [texHandle, usage] : pass->textureUsages)
                {
                    if (texHandle >= m_textures.size())
                    {
                        return std::unexpected(RHIError::InvalidHandle);
                    }
                }

                for (const auto& [bufHandle, usage] : pass->bufferUsages)
                {
                    if (bufHandle >= m_buffers.size())
                    {
                        return std::unexpected(RHIError::InvalidHandle);
                    }
                }
            }
            return {};
        }

        void RenderGraph::buildAdjacencyLists(std::vector<std::vector<RGPassHandle>>& adj,
                                              std::vector<std::vector<RGPassHandle>>& reverseAdj,
                                              std::vector<uint32_t>& inDegree) const
        {
            std::unordered_set<uint64_t> uniqueEdges;

            auto addEdge = [&](RGPassHandle src, RGPassHandle dst)
            {
                if (src == dst)
                {
                    return;
                }
                const uint64_t key = packEdgeKey(src, dst);
                if (uniqueEdges.insert(key).second)
                {
                    adj[src].push_back(dst);
                    reverseAdj[dst].push_back(src);
                    ++inDegree[dst];
                }
            };

            auto buildEdgesForResource = [&](bool isExternal,
                                             const std::vector<RGPassHandle>& writers,
                                             const std::vector<RGPassHandle>& readers)
            {
                if (writers.empty())
                {
                    return;
                }

                // WAW edges between consecutive writers in declaration order
                for (size_t i = 1u; i < writers.size(); ++i)
                {
                    addEdge(writers[i - 1u], writers[i]);
                }

                // RAW and WAR edges for each reader
                for (const RGPassHandle reader : readers)
                {
                    // Find the last writer declared before this reader
                    RGPassHandle prevWriter = INVALID_RG_HANDLE;
                    RGPassHandle nextWriter = INVALID_RG_HANDLE;

                    for (const RGPassHandle writer : writers)
                    {
                        if (writer < reader)
                        {
                            prevWriter = writer;
                        }
                        else if (writer > reader && nextWriter == INVALID_RG_HANDLE)
                        {
                            nextWriter = writer;
                        }
                    }

                    if (prevWriter != INVALID_RG_HANDLE)
                    {
                        // RAW: reader consumes output of prevWriter
                        addEdge(prevWriter, reader);
                        if (nextWriter != INVALID_RG_HANDLE)
                        {
                            // WAR: reader must finish before nextWriter overwrites
                            addEdge(reader, nextWriter);
                        }
                    }
                    else if (nextWriter != INVALID_RG_HANDLE)
                    {
                        if (isExternal)
                        {
                            // External resource has valid initial data: WAR
                            addEdge(reader, nextWriter);
                        }
                        else
                        {
                            // Transient resource has no initial data: writer must run first (RAW)
                            addEdge(nextWriter, reader);
                        }
                    }
                }
            };

            // Build texture dependencies
            for (RGTextureHandle texIdx = 0u; texIdx < static_cast<RGTextureHandle>(m_textures.size()); ++texIdx)
            {
                std::vector<RGPassHandle> writers;
                std::vector<RGPassHandle> readers;

                for (RGPassHandle passIdx = 0u; passIdx < static_cast<RGPassHandle>(m_passes.size()); ++passIdx)
                {
                    const auto it = m_passes[passIdx]->textureUsages.find(texIdx);
                    if (it == m_passes[passIdx]->textureUsages.end())
                    {
                        continue;
                    }

                    if (it->second.isWritten || isWriteAccess(it->second.state.accessMask))
                    {
                        writers.push_back(passIdx);
                    }
                    else
                    {
                        readers.push_back(passIdx);
                    }
                }

                buildEdgesForResource(m_textures[texIdx].isExternal, writers, readers);
            }

            // Build buffer dependencies
            for (RGBufferHandle bufIdx = 0u; bufIdx < static_cast<RGBufferHandle>(m_buffers.size()); ++bufIdx)
            {
                std::vector<RGPassHandle> writers;
                std::vector<RGPassHandle> readers;

                for (RGPassHandle passIdx = 0u; passIdx < static_cast<RGPassHandle>(m_passes.size()); ++passIdx)
                {
                    const auto it = m_passes[passIdx]->bufferUsages.find(bufIdx);
                    if (it == m_passes[passIdx]->bufferUsages.end())
                    {
                        continue;
                    }

                    if (it->second.isWritten || isWriteAccess(it->second.state.accessMask))
                    {
                        writers.push_back(passIdx);
                    }
                    else
                    {
                        readers.push_back(passIdx);
                    }
                }

                buildEdgesForResource(m_buffers[bufIdx].isExternal, writers, readers);
            }
        }

        Result<void> RenderGraph::topologicalSortAndCull(const std::vector<std::vector<RGPassHandle>>& adj,
                                                         const std::vector<std::vector<RGPassHandle>>& reverseAdj,
                                                         std::vector<uint32_t>& inDegree)
        {
            const size_t passCount = m_passes.size();

            // 1. Kahn's algorithm with min-heap for deterministic declaration-order tie-breaking
            std::priority_queue<RGPassHandle, std::vector<RGPassHandle>, std::greater<RGPassHandle>> readyQueue;
            for (RGPassHandle i = 0u; i < static_cast<RGPassHandle>(passCount); ++i)
            {
                if (inDegree[i] == 0u)
                {
                    readyQueue.push(i);
                }
            }

            std::vector<RGPassHandle> fullSortedOrder;
            fullSortedOrder.reserve(passCount);

            while (!readyQueue.empty())
            {
                const RGPassHandle current = readyQueue.top();
                readyQueue.pop();
                fullSortedOrder.push_back(current);

                for (const RGPassHandle next : adj[current])
                {
                    if (--inDegree[next] == 0u)
                    {
                        readyQueue.push(next);
                    }
                }
            }

            if (fullSortedOrder.size() != passCount)
            {
                // Cycle detected in render graph DAG
                return std::unexpected(RHIError::ValidationFailed);
            }

            // 2. Pass culling: keep passes with side effects or writes to external resources,
            //    plus all transitive producers reached via reverse edges.
            std::vector<bool> alive(passCount, false);
            std::queue<RGPassHandle> cullQueue;

            for (RGPassHandle passIdx = 0u; passIdx < static_cast<RGPassHandle>(passCount); ++passIdx)
            {
                const RGPass& pass = *m_passes[passIdx];
                bool isRoot        = pass.hasSideEffects;

                if (!isRoot)
                {
                    for (const auto& [texHandle, usage] : pass.textureUsages)
                    {
                        if (m_textures[texHandle].isExternal && (usage.isWritten || isWriteAccess(usage.state.accessMask)))
                        {
                            isRoot = true;
                            break;
                        }
                    }
                }

                if (!isRoot)
                {
                    for (const auto& [bufHandle, usage] : pass.bufferUsages)
                    {
                        if (m_buffers[bufHandle].isExternal && (usage.isWritten || isWriteAccess(usage.state.accessMask)))
                        {
                            isRoot = true;
                            break;
                        }
                    }
                }

                if (isRoot)
                {
                    alive[passIdx] = true;
                    cullQueue.push(passIdx);
                }
            }

            while (!cullQueue.empty())
            {
                const RGPassHandle current = cullQueue.front();
                cullQueue.pop();

                for (const RGPassHandle producer : reverseAdj[current])
                {
                    if (!alive[producer])
                    {
                        alive[producer] = true;
                        cullQueue.push(producer);
                    }
                }
            }

            m_sortedPasses.clear();
            m_sortedPasses.reserve(fullSortedOrder.size());
            for (const RGPassHandle passHandle : fullSortedOrder)
            {
                if (alive[passHandle])
                {
                    m_sortedPasses.push_back(passHandle);
                }
            }

            return {};
        }

        void RenderGraph::calculateLifetimes()
        {
            for (auto& tex : m_textures)
            {
                tex.firstPass    = INVALID_RG_HANDLE;
                tex.lastPass     = 0u;
                tex.isReferenced = false;
            }

            for (auto& buf : m_buffers)
            {
                buf.firstPass    = INVALID_RG_HANDLE;
                buf.lastPass     = 0u;
                buf.isReferenced = false;
            }

            for (uint32_t execIdx = 0u; execIdx < static_cast<uint32_t>(m_sortedPasses.size()); ++execIdx)
            {
                const RGPass& pass = *m_passes[m_sortedPasses[execIdx]];

                for (const auto& [texHandle, usage] : pass.textureUsages)
                {
                    TextureNode& tex = m_textures[texHandle];
                    tex.firstPass    = std::min(tex.firstPass, execIdx);
                    tex.lastPass     = std::max(tex.lastPass, execIdx);
                    tex.isReferenced = true;
                }

                for (const auto& [bufHandle, usage] : pass.bufferUsages)
                {
                    BufferNode& buf  = m_buffers[bufHandle];
                    buf.firstPass    = std::min(buf.firstPass, execIdx);
                    buf.lastPass     = std::max(buf.lastPass, execIdx);
                    buf.isReferenced = true;
                }
            }
        }

        Result<void> RenderGraph::allocateTransientMemory()
        {
            const VkDevice vkDevice = m_device->getVkDevice();
            if (vkDevice == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            std::unordered_map<HeapPoolKey, std::vector<TransientResourceEntry>, HeapPoolKeyHash> groupedResources;

            // 1. Query VkMemoryRequirements for all referenced transient textures
            for (uint32_t i = 0u; i < static_cast<uint32_t>(m_textures.size()); ++i)
            {
                const TextureNode& tex = m_textures[i];
                if (tex.isExternal || !tex.isReferenced)
                {
                    continue;
                }

                const VkImageCreateInfo imageInfo{
                    .sType     = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                    .imageType = VK_IMAGE_TYPE_2D,
                    .format    = tex.desc.format,
                    .extent    = {
                        .width  = tex.desc.width,
                        .height = tex.desc.height,
                        .depth  = 1u,
                    },
                    .mipLevels     = tex.desc.mipLevels > 0u ? tex.desc.mipLevels : 1u,
                    .arrayLayers   = 1u,
                    .samples       = VK_SAMPLE_COUNT_1_BIT,
                    .tiling        = VK_IMAGE_TILING_OPTIMAL,
                    .usage         = tex.desc.usage,
                    .sharingMode   = VK_SHARING_MODE_EXCLUSIVE,
                    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                };

                VkImage tempImage = VK_NULL_HANDLE;
                if (vkCreateImage(vkDevice, &imageInfo, nullptr, &tempImage) != VK_SUCCESS)
                {
                    return std::unexpected(RHIError::OutOfMemory);
                }

                VkMemoryRequirements memReqs{};
                vkGetImageMemoryRequirements(vkDevice, tempImage, &memReqs);
                vkDestroyImage(vkDevice, tempImage, nullptr);

                const HeapPoolKey key{
                    .memoryType     = MemoryType::DeviceLocal,
                    .isImage        = true,
                    .memoryTypeBits = memReqs.memoryTypeBits,
                };

                groupedResources[key].push_back(TransientResourceEntry{
                    .resourceIndex = i,
                    .isImage       = true,
                    .size          = static_cast<uint64_t>(memReqs.size),
                    .alignment     = std::max<uint64_t>(static_cast<uint64_t>(memReqs.alignment), 1u),
                    .firstPass     = tex.firstPass,
                    .lastPass      = tex.lastPass,
                });

                m_transientStats.totalUnaliasedBytes += static_cast<uint64_t>(memReqs.size);
                ++m_transientStats.transientTextures;
            }

            // 2. Query VkMemoryRequirements for all referenced transient buffers
            for (uint32_t i = 0u; i < static_cast<uint32_t>(m_buffers.size()); ++i)
            {
                const BufferNode& buf = m_buffers[i];
                if (buf.isExternal || !buf.isReferenced)
                {
                    continue;
                }

                const VkBufferCreateInfo bufferInfo{
                    .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                    .size        = buf.desc.size,
                    .usage       = buf.desc.usage,
                    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                };

                VkBuffer tempBuffer = VK_NULL_HANDLE;
                if (vkCreateBuffer(vkDevice, &bufferInfo, nullptr, &tempBuffer) != VK_SUCCESS)
                {
                    return std::unexpected(RHIError::OutOfMemory);
                }

                VkMemoryRequirements memReqs{};
                vkGetBufferMemoryRequirements(vkDevice, tempBuffer, &memReqs);
                vkDestroyBuffer(vkDevice, tempBuffer, nullptr);

                const HeapPoolKey key{
                    .memoryType     = buf.desc.memoryType,
                    .isImage        = false,
                    .memoryTypeBits = memReqs.memoryTypeBits,
                };

                groupedResources[key].push_back(TransientResourceEntry{
                    .resourceIndex = i,
                    .isImage       = false,
                    .size          = static_cast<uint64_t>(memReqs.size),
                    .alignment     = std::max<uint64_t>(static_cast<uint64_t>(memReqs.alignment), 1u),
                    .firstPass     = buf.firstPass,
                    .lastPass      = buf.lastPass,
                });

                m_transientStats.totalUnaliasedBytes += static_cast<uint64_t>(memReqs.size);
                ++m_transientStats.transientBuffers;
            }

            if (groupedResources.empty())
            {
                return {};
            }

            auto& frameHeaps = m_frameHeapPools[m_currentFrameSlot];

            // 3. For each compatible group, pack non-overlapping lifetimes into aliased offsets
            for (auto& [key, entries] : groupedResources)
            {
                // Greedy descending by size, then alignment, then earliest pass
                std::sort(entries.begin(), entries.end(), [](const TransientResourceEntry& a, const TransientResourceEntry& b)
                          {
                    if (a.size != b.size)
                    {
                        return a.size > b.size;
                    }
                    if (a.alignment != b.alignment)
                    {
                        return a.alignment > b.alignment;
                    }
                    return a.firstPass < b.firstPass; });

                std::vector<const TransientResourceEntry*> placedEntries;
                placedEntries.reserve(entries.size());

                uint64_t requiredHeapSize = 0u;

                for (auto& entry : entries)
                {
                    std::vector<ByteInterval> occupied;
                    for (const auto* placed : placedEntries)
                    {
                        if (lifetimesOverlap(entry.firstPass, entry.lastPass, placed->firstPass, placed->lastPass))
                        {
                            occupied.push_back(ByteInterval{
                                .start = placed->assignedOffset,
                                .end   = placed->assignedOffset + placed->size,
                            });
                        }
                    }

                    std::sort(occupied.begin(), occupied.end(), [](const ByteInterval& a, const ByteInterval& b)
                              { return a.start < b.start; });

                    uint64_t candidateOffset = 0u;
                    for (const ByteInterval& interval : occupied)
                    {
                        candidateOffset = alignUp(candidateOffset, entry.alignment);
                        if (candidateOffset + entry.size <= interval.start)
                        {
                            break;
                        }
                        if (candidateOffset < interval.end)
                        {
                            candidateOffset = alignUp(interval.end, entry.alignment);
                        }
                    }

                    entry.assignedOffset = alignUp(candidateOffset, entry.alignment);
                    requiredHeapSize     = std::max(requiredHeapSize, entry.assignedOffset + entry.size);
                    placedEntries.push_back(&entry);
                }

                if (requiredHeapSize == 0u)
                {
                    continue;
                }

                const uint64_t allocHeapSize = alignUp(requiredHeapSize, kHeapSizeGranularity);

                // Reuse cached heap in current frame slot if large enough; otherwise reallocate
                MemoryHeapHandle heapHandle{};
                const auto cacheIt = frameHeaps.find(key);
                if (cacheIt != frameHeaps.end() && cacheIt->second.handle.isValid() && cacheIt->second.size >= allocHeapSize)
                {
                    heapHandle = cacheIt->second.handle;
                }
                else
                {
                    if (cacheIt != frameHeaps.end() && cacheIt->second.handle.isValid())
                    {
                        m_device->freeMemoryHeap(cacheIt->second.handle);
                    }

                    const MemoryHeapDesc heapDesc{
                        .sizeInBytes    = allocHeapSize,
                        .memoryType     = key.memoryType,
                        .memoryTypeBits = key.memoryTypeBits,
                        .debugName      = key.isImage ? "RenderGraph_TransientImageHeap" : "RenderGraph_TransientBufferHeap",
                    };

                    RHI_TRY_ASSIGN(const MemoryHeapHandle newHeap, m_device->allocateMemoryHeap(heapDesc));
                    heapHandle      = newHeap;
                    frameHeaps[key] = CachedHeap{
                        .handle = heapHandle,
                        .size   = allocHeapSize,
                    };
                }

                m_transientStats.totalAliasedBytes += requiredHeapSize;
                ++m_transientStats.heapCount;

                // Detect whether any entry aliases memory previously used by an earlier resource
                auto hasEarlierAlias = [&](const TransientResourceEntry& current) -> bool
                {
                    for (const auto& other : entries)
                    {
                        if (&other == &current)
                        {
                            continue;
                        }
                        if (other.lastPass < current.firstPass &&
                            rangesOverlap(current.assignedOffset, current.assignedOffset + current.size,
                                          other.assignedOffset, other.assignedOffset + other.size))
                        {
                            return true;
                        }
                    }
                    return false;
                };

                // 4. Create placed resources bound at their aliased offsets
                for (const auto& entry : entries)
                {
                    const bool aliased = hasEarlierAlias(entry);

                    if (entry.isImage)
                    {
                        TextureNode& tex = m_textures[entry.resourceIndex];
                        auto placedRes   = m_device->createPlacedTexture(tex.desc, heapHandle, entry.assignedOffset);
                        if (!placedRes.has_value())
                        {
                            // Fallback to dedicated VMA allocation if placement fails (e.g. memoryTypeBits constraint)
                            placedRes = m_device->createTexture(tex.desc);
                            if (!placedRes.has_value())
                            {
                                return std::unexpected(placedRes.error());
                            }
                        }

                        tex.rhiHandle         = placedRes.value();
                        tex.vkImage           = m_device->getVkImage(tex.rhiHandle);
                        tex.vkImageView       = m_device->getVkImageView(tex.rhiHandle);
                        tex.hasAliasedOverlap = aliased;
                        tex.aliasedOffset     = entry.assignedOffset;
                        tex.memorySize        = entry.size;
                        m_transientTextureHandles[m_currentFrameSlot].push_back(tex.rhiHandle);
                    }
                    else
                    {
                        BufferNode& buf = m_buffers[entry.resourceIndex];
                        auto placedRes  = m_device->createPlacedBuffer(buf.desc, heapHandle, entry.assignedOffset);
                        if (!placedRes.has_value())
                        {
                            placedRes = m_device->createBuffer(buf.desc);
                            if (!placedRes.has_value())
                            {
                                return std::unexpected(placedRes.error());
                            }
                        }

                        buf.rhiHandle         = placedRes.value();
                        buf.vkBuffer          = m_device->getVkBuffer(buf.rhiHandle);
                        buf.hasAliasedOverlap = aliased;
                        buf.aliasedOffset     = entry.assignedOffset;
                        buf.memorySize        = entry.size;
                        m_transientBufferHandles[m_currentFrameSlot].push_back(buf.rhiHandle);
                    }
                }
            }

            return {};
        }

        void RenderGraph::generateSync2Barriers()
        {
            struct TrackedState
            {
                ResourceState state{};
                RGPassHandle lastPassHandle = INVALID_RG_HANDLE;
                bool hasPriorUse            = false;
                bool lastWasWrite           = false;
            };

            std::vector<TrackedState> textureStates(m_textures.size());
            for (size_t i = 0u; i < m_textures.size(); ++i)
            {
                const TextureNode& tex = m_textures[i];
                if (tex.isExternal)
                {
                    textureStates[i] = TrackedState{
                        .state        = tex.initialState,
                        .hasPriorUse  = true,
                        .lastWasWrite = isWriteAccess(tex.initialState.accessMask),
                    };
                }
                else if (tex.hasAliasedOverlap)
                {
                    textureStates[i] = TrackedState{
                        .state = {
                            .stageMask        = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            .accessMask       = VK_ACCESS_2_MEMORY_WRITE_BIT,
                            .layout           = VK_IMAGE_LAYOUT_UNDEFINED,
                            .queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                        },
                        .hasPriorUse  = true,
                        .lastWasWrite = true,
                    };
                }
                else
                {
                    textureStates[i] = TrackedState{
                        .state = {
                            .stageMask        = VK_PIPELINE_STAGE_2_NONE,
                            .accessMask       = VK_ACCESS_2_NONE,
                            .layout           = VK_IMAGE_LAYOUT_UNDEFINED,
                            .queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                        },
                        .hasPriorUse  = false,
                        .lastWasWrite = false,
                    };
                }
            }

            std::vector<TrackedState> bufferStates(m_buffers.size());
            for (size_t i = 0u; i < m_buffers.size(); ++i)
            {
                const BufferNode& buf = m_buffers[i];
                if (buf.isExternal)
                {
                    bufferStates[i] = TrackedState{
                        .state        = buf.initialState,
                        .hasPriorUse  = true,
                        .lastWasWrite = isWriteAccess(buf.initialState.accessMask),
                    };
                }
                else if (buf.hasAliasedOverlap)
                {
                    bufferStates[i] = TrackedState{
                        .state = {
                            .stageMask        = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            .accessMask       = VK_ACCESS_2_MEMORY_WRITE_BIT,
                            .layout           = VK_IMAGE_LAYOUT_UNDEFINED,
                            .queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                        },
                        .hasPriorUse  = true,
                        .lastWasWrite = true,
                    };
                }
                else
                {
                    bufferStates[i] = TrackedState{
                        .state = {
                            .stageMask        = VK_PIPELINE_STAGE_2_NONE,
                            .accessMask       = VK_ACCESS_2_NONE,
                            .layout           = VK_IMAGE_LAYOUT_UNDEFINED,
                            .queueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                        },
                        .hasPriorUse  = false,
                        .lastWasWrite = false,
                    };
                }
            }

            std::unordered_map<uint64_t, size_t> dependencyIndexMap;
            auto getOrCreateDependency = [&](RGPassHandle srcPass, RGPassHandle dstPass) -> PassDependency&
            {
                const uint64_t key = packEdgeKey(srcPass, dstPass);
                const auto it      = dependencyIndexMap.find(key);
                if (it != dependencyIndexMap.end())
                {
                    return m_dependencies[it->second];
                }
                const size_t newIndex = m_dependencies.size();
                dependencyIndexMap.emplace(key, newIndex);
                m_dependencies.push_back(PassDependency{
                    .srcPass = srcPass,
                    .dstPass = dstPass,
                });
                return m_dependencies[newIndex];
            };

            auto makeImageBarrier = [](const TextureNode& tex,
                                       const ResourceState& src,
                                       const ResourceState& dst,
                                       bool srcWasWrite) -> VkImageMemoryBarrier2
            {
                const VkPipelineStageFlags2 srcStage = src.stageMask;
                const VkAccessFlags2 srcAccess =
                    (srcStage == VK_PIPELINE_STAGE_2_NONE || !srcWasWrite) ? VK_ACCESS_2_NONE : src.accessMask;

                const bool queueTransfer =
                    src.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                    dst.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                    src.queueFamilyIndex != dst.queueFamilyIndex;

                return VkImageMemoryBarrier2{
                    .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                    .srcStageMask        = srcStage,
                    .srcAccessMask       = srcAccess,
                    .dstStageMask        = dst.stageMask,
                    .dstAccessMask       = dst.accessMask,
                    .oldLayout           = src.layout,
                    .newLayout           = dst.layout,
                    .srcQueueFamilyIndex = queueTransfer ? src.queueFamilyIndex : VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = queueTransfer ? dst.queueFamilyIndex : VK_QUEUE_FAMILY_IGNORED,
                    .image               = tex.vkImage,
                    .subresourceRange    = {
                        .aspectMask     = tex.aspectMask,
                        .baseMipLevel   = 0u,
                        .levelCount     = tex.mipLevels,
                        .baseArrayLayer = 0u,
                        .layerCount     = tex.arrayLayers,
                    },
                };
            };

            auto makeBufferBarrier = [](const BufferNode& buf,
                                        const ResourceState& src,
                                        const ResourceState& dst,
                                        bool srcWasWrite) -> VkBufferMemoryBarrier2
            {
                const VkPipelineStageFlags2 srcStage = src.stageMask;
                const VkAccessFlags2 srcAccess =
                    (srcStage == VK_PIPELINE_STAGE_2_NONE || !srcWasWrite) ? VK_ACCESS_2_NONE : src.accessMask;

                const bool queueTransfer =
                    src.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                    dst.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                    src.queueFamilyIndex != dst.queueFamilyIndex;

                return VkBufferMemoryBarrier2{
                    .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
                    .srcStageMask        = srcStage,
                    .srcAccessMask       = srcAccess,
                    .dstStageMask        = dst.stageMask,
                    .dstAccessMask       = dst.accessMask,
                    .srcQueueFamilyIndex = queueTransfer ? src.queueFamilyIndex : VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = queueTransfer ? dst.queueFamilyIndex : VK_QUEUE_FAMILY_IGNORED,
                    .buffer              = buf.vkBuffer,
                    .offset              = 0u,
                    .size                = buf.size,
                };
            };

            // 1. Per-pass barriers in sorted execution order
            for (const RGPassHandle passHandle : m_sortedPasses)
            {
                const RGPass& pass = *m_passes[passHandle];

                for (const auto& [texHandle, usage] : pass.textureUsages)
                {
                    const TextureNode& tex = m_textures[texHandle];
                    TrackedState& tracked  = textureStates[texHandle];

                    const bool currentIsWrite = usage.isWritten || isWriteAccess(usage.state.accessMask);
                    const bool layoutChanged  = tracked.state.layout != usage.state.layout;
                    const bool queueChanged =
                        tracked.state.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                        usage.state.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                        tracked.state.queueFamilyIndex != usage.state.queueFamilyIndex;

                    const bool needsBarrier =
                        layoutChanged ||
                        queueChanged ||
                        tracked.lastWasWrite ||
                        (currentIsWrite && tracked.hasPriorUse);

                    if (needsBarrier && tex.vkImage != VK_NULL_HANDLE)
                    {
                        const VkImageMemoryBarrier2 barrier = makeImageBarrier(tex, tracked.state, usage.state, tracked.lastWasWrite);
                        m_imageBarriersPerPass[passHandle].push_back(barrier);

                        if (tracked.lastPassHandle != INVALID_RG_HANDLE)
                        {
                            getOrCreateDependency(tracked.lastPassHandle, passHandle).imageBarriers.push_back(barrier);
                        }

                        tracked.state        = usage.state;
                        tracked.lastWasWrite = currentIsWrite;
                    }
                    else
                    {
                        // Consecutive read-only uses in the same layout: accumulate stages/accesses
                        tracked.state.stageMask |= usage.state.stageMask;
                        tracked.state.accessMask |= usage.state.accessMask;
                        if (usage.state.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED)
                        {
                            tracked.state.queueFamilyIndex = usage.state.queueFamilyIndex;
                        }
                    }

                    tracked.hasPriorUse    = true;
                    tracked.lastPassHandle = passHandle;
                }

                for (const auto& [bufHandle, usage] : pass.bufferUsages)
                {
                    const BufferNode& buf = m_buffers[bufHandle];
                    TrackedState& tracked = bufferStates[bufHandle];

                    const bool currentIsWrite = usage.isWritten || isWriteAccess(usage.state.accessMask);
                    const bool queueChanged =
                        tracked.state.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                        usage.state.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                        tracked.state.queueFamilyIndex != usage.state.queueFamilyIndex;

                    const bool needsBarrier =
                        queueChanged ||
                        tracked.lastWasWrite ||
                        (currentIsWrite && tracked.hasPriorUse);

                    if (needsBarrier && buf.vkBuffer != VK_NULL_HANDLE)
                    {
                        const VkBufferMemoryBarrier2 barrier = makeBufferBarrier(buf, tracked.state, usage.state, tracked.lastWasWrite);
                        m_bufferBarriersPerPass[passHandle].push_back(barrier);

                        if (tracked.lastPassHandle != INVALID_RG_HANDLE)
                        {
                            getOrCreateDependency(tracked.lastPassHandle, passHandle).bufferBarriers.push_back(barrier);
                        }

                        tracked.state        = usage.state;
                        tracked.lastWasWrite = currentIsWrite;
                    }
                    else
                    {
                        tracked.state.stageMask |= usage.state.stageMask;
                        tracked.state.accessMask |= usage.state.accessMask;
                        if (usage.state.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED)
                        {
                            tracked.state.queueFamilyIndex = usage.state.queueFamilyIndex;
                        }
                    }

                    tracked.hasPriorUse    = true;
                    tracked.lastPassHandle = passHandle;
                }
            }

            // 2. Final end-of-graph transition barriers for external resources (e.g. PRESENT_SRC_KHR)
            for (size_t i = 0u; i < m_textures.size(); ++i)
            {
                const TextureNode& tex = m_textures[i];
                if (!tex.isExternal || !tex.finalState.has_value() || tex.vkImage == VK_NULL_HANDLE)
                {
                    continue;
                }

                const TrackedState& tracked  = textureStates[i];
                const ResourceState& finalSt = tex.finalState.value();
                const bool layoutChanged     = tracked.state.layout != finalSt.layout;
                const bool finalIsWrite      = isWriteAccess(finalSt.accessMask);
                const bool queueChanged =
                    tracked.state.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                    finalSt.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                    tracked.state.queueFamilyIndex != finalSt.queueFamilyIndex;

                if (layoutChanged || queueChanged || tracked.lastWasWrite || finalIsWrite)
                {
                    m_finalImageBarriers.push_back(makeImageBarrier(tex, tracked.state, finalSt, tracked.lastWasWrite));
                }
            }

            for (size_t i = 0u; i < m_buffers.size(); ++i)
            {
                const BufferNode& buf = m_buffers[i];
                if (!buf.isExternal || !buf.finalState.has_value() || buf.vkBuffer == VK_NULL_HANDLE)
                {
                    continue;
                }

                const TrackedState& tracked  = bufferStates[i];
                const ResourceState& finalSt = buf.finalState.value();
                const bool finalIsWrite      = isWriteAccess(finalSt.accessMask);
                const bool queueChanged =
                    tracked.state.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                    finalSt.queueFamilyIndex != VK_QUEUE_FAMILY_IGNORED &&
                    tracked.state.queueFamilyIndex != finalSt.queueFamilyIndex;

                if (queueChanged || tracked.lastWasWrite || finalIsWrite)
                {
                    m_finalBufferBarriers.push_back(makeBufferBarrier(buf, tracked.state, finalSt, tracked.lastWasWrite));
                }
            }
        }
    } // namespace rhi
} // namespace voxl
