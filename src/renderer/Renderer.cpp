#include "Renderer.h"

#include <algorithm>
#include <array>
#include <print>
#include <stdexcept>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "RHI/Vulkan/VulkanCommandList.h"
#include "Vertex.h"
#include "core/Frustum.h"

namespace voxl
{
    Renderer::Renderer()  = default;
    Renderer::~Renderer() = default;

    void Renderer::init(GLFWwindow* window)
    {
        m_window = window;

        m_rhi = std::make_unique<rhi::VulkanRHI>();
        if (const auto initRes = m_rhi->init(window); !initRes.has_value())
        {
            throw std::runtime_error("Failed to initialize VulkanRHI!");
        }

        const auto deviceRes = m_rhi->createDevice({});
        if (!deviceRes.has_value())
        {
            throw std::runtime_error("Failed to create RHI VulkanDevice!");
        }
        m_device = m_rhi->getVulkanDevice();

        if (const auto bindlessRes = m_device->initGlobalBindlessHeap(); !bindlessRes.has_value())
        {
            std::println("Warning: Global Bindless Descriptor Heap unavailable; continuing without bindless.");
        }

        const auto swapchainRes = m_rhi->createSwapchain(window);
        if (!swapchainRes.has_value())
        {
            throw std::runtime_error("Failed to create RHI VulkanSwapchain!");
        }
        m_swapchainHandle = swapchainRes.value();

        const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
        if (swapchain == nullptr)
        {
            throw std::runtime_error("Failed to retrieve VulkanSwapchain!");
        }

        m_depthFormat = findDepthFormat();
        if (!swapchain->isOccluded())
        {
            createDepthResources();
        }

        m_renderGraph = std::make_unique<rhi::RenderGraph>(m_device);

        m_pipelineManager = std::make_unique<rhi::AsyncPipelineManager>();
        if (const auto initRes = m_pipelineManager->initialize(getDevice(), "pipeline_cache.bin"); !initRes.has_value())
        {
            throw std::runtime_error("Failed to initialize AsyncPipelineManager!");
        }

        createFallbackGIResources();
        createGraphicsPipeline(swapchain->getFormat());
        createQueryPool();

        constexpr VkDeviceSize vertexMegaSize = 512ULL * 1024u * 1024u; // 512 MB
        constexpr VkDeviceSize indexMegaSize  = 256ULL * 1024u * 1024u; // 256 MB
        m_megaVertexBuffer                    = std::make_unique<MegaBuffer>(
            getAllocator(),
            vertexMegaSize,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        m_megaIndexBuffer = std::make_unique<MegaBuffer>(
            getAllocator(),
            indexMegaSize,
            VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

        if (rhi::VulkanBindless* bindless = m_device->getBindlessHeap(); bindless != nullptr)
        {
            m_megaVertexBindlessIndex = bindless->registerStorageBuffer(m_megaVertexBuffer->getBuffer());
            m_megaIndexBindlessIndex  = bindless->registerStorageBuffer(m_megaIndexBuffer->getBuffer());
        }

        m_gpuCullingPass.init(m_device, m_pipelineManager.get());

        const VkExtent2D initialExtent = swapchain->isOccluded() ? VkExtent2D{0u, 0u} : swapchain->getExtent();
        m_voxelGIPass.init(m_device, initialExtent);
        updateGraphicsDescriptorSet();

        const VkFormat colorFormat = swapchain->getFormat();
        const uint32_t imageCount  = std::max(MAX_FRAMES_IN_FLIGHT, swapchain->getImageCount());
        m_imguiLayer.init(ImGuiInitInfo{
            .window              = window,
            .instance            = m_rhi->getVkInstance(),
            .physDevice          = getPhysicalDevice(),
            .device              = getDevice(),
            .graphicsQueueFamily = m_device->getGraphicsQueueFamily(),
            .graphicsQueue       = m_device->getGraphicsQueue(),
            .minImageCount       = MAX_FRAMES_IN_FLIGHT,
            .imageCount          = imageCount,
            .colorFormat         = colorFormat,
            .depthFormat         = m_depthFormat,
        });

        std::println("Success: VulkanRHI, RenderGraph, AsyncPipelineManager, Bindless, GPU Culling, and Ray Tracing ({}) initialized!",
                     m_voxelGIPass.isEnabled() ? "Enabled" : "Unavailable/Fallback");
    }

    void Renderer::cleanup()
    {
        m_imguiLayer.cleanup();

        deviceWaitIdle();

        if (m_queryPool != VK_NULL_HANDLE && m_device != nullptr)
        {
            vkDestroyQueryPool(getDevice(), m_queryPool, nullptr);
            m_queryPool = VK_NULL_HANDLE;
        }

        if (m_renderGraph)
        {
            m_renderGraph->releaseTransientHeaps();
            m_renderGraph.reset();
        }

        m_voxelGIPass.cleanup();

        // Shut down pipeline manager before destroying pipeline layouts owned by Renderer and passes
        if (m_pipelineManager)
        {
            m_pipelineManager->shutdown();
            m_pipelineManager.reset();
        }

        destroyGraphicsPipeline();
        destroyFallbackGIResources();
        m_gpuCullingPass.cleanup();

        if (m_device != nullptr)
        {
            if (rhi::VulkanBindless* bindless = m_device->getBindlessHeap(); bindless != nullptr)
            {
                if (m_megaVertexBindlessIndex != rhi::VulkanBindless::INVALID_BINDLESS_INDEX)
                {
                    bindless->unregisterStorageBuffer(m_megaVertexBindlessIndex);
                    m_megaVertexBindlessIndex = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
                }
                if (m_megaIndexBindlessIndex != rhi::VulkanBindless::INVALID_BINDLESS_INDEX)
                {
                    bindless->unregisterStorageBuffer(m_megaIndexBindlessIndex);
                    m_megaIndexBindlessIndex = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
                }
            }
        }

        m_megaVertexBuffer.reset();
        m_megaIndexBuffer.reset();

        destroyDepthResources();

        if (m_rhi)
        {
            if (m_swapchainHandle.isValid())
            {
                m_rhi->destroySwapchain(m_swapchainHandle);
                m_swapchainHandle = {};
            }
            m_rhi->shutdown();
            m_rhi.reset();
        }

        m_device = nullptr;
        m_window = nullptr;
    }

    void Renderer::deviceWaitIdle() const
    {
        if (m_rhi)
        {
            m_rhi->waitIdle();
        }
    }

    bool Renderer::isOccluded() const
    {
        if (!m_rhi || !m_swapchainHandle.isValid())
        {
            return true;
        }
        const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
        return swapchain == nullptr || swapchain->isOccluded();
    }

    void Renderer::onResize(uint32_t width, uint32_t height)
    {
        if (!m_rhi || !m_swapchainHandle.isValid())
        {
            return;
        }

        if (const auto res = m_rhi->resizeSwapchain(m_swapchainHandle, width, height); !res.has_value())
        {
            return;
        }

        if (!isOccluded())
        {
            destroyDepthResources();
            createDepthResources();

            const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
            if (swapchain != nullptr)
            {
                m_voxelGIPass.onResize(swapchain->getExtent());
                updateGraphicsDescriptorSet();
            }

            m_firstFrame.fill(true);
            m_gpuCullingPass.onResize();
        }
    }

    void Renderer::drawFrame(const glm::mat4& viewMatrix, const std::vector<Chunk*>& chunks)
    {
        if (!m_rhi || m_device == nullptr || !m_swapchainHandle.isValid() || isOccluded())
        {
            return;
        }

        const auto frameSyncRes = m_rhi->beginFrame();
        if (!frameSyncRes.has_value())
        {
            return;
        }
        const rhi::FrameSyncInfo frameSync = frameSyncRes.value();
        const uint32_t frameIndex          = frameSync.frameIndex;

        if (!m_firstFrame[frameIndex])
        {
            std::array<uint64_t, 2> timestamps{};
            if (vkGetQueryPoolResults(getDevice(), m_queryPool, frameIndex * 2u, 2u,
                                      timestamps.size() * sizeof(uint64_t),
                                      timestamps.data(),
                                      sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            {
                m_gpuFrameTime = static_cast<float>(timestamps[1] - timestamps[0]) * m_timestampPeriod * 1e-6f;
            }

            m_gpuCullingPass.readbackDrawCount(frameIndex);
        }
        m_firstFrame[frameIndex] = false;

        uint32_t imageIndex   = 0u;
        const auto acquireRes = m_rhi->acquireNextImage(m_swapchainHandle, imageIndex);
        if (!acquireRes.has_value())
        {
            // No GPU work will be submitted for this frame slot; signal the timeline on host to prevent deadlock.
            (void)m_device->signalTimelineSemaphore(frameSync.frameSemaphore, frameSync.frameTimelineValue);
            m_firstFrame[frameIndex] = true;
            m_gpuCullingPass.resetFrameSlot(frameIndex);

            const rhi::SwapchainStatus status = acquireRes.error();
            if (status == rhi::SwapchainStatus::OutOfDate || status == rhi::SwapchainStatus::Suboptimal)
            {
                int32_t fbWidth  = 0;
                int32_t fbHeight = 0;
                glfwGetFramebufferSize(m_window, &fbWidth, &fbHeight);
                onResize(static_cast<uint32_t>(std::max(fbWidth, 0)), static_cast<uint32_t>(std::max(fbHeight, 0)));
            }
            return;
        }

        rhi::IGraphicsCommandList* cmdList = m_device->getGraphicsCommandList();
        if (cmdList == nullptr)
        {
            (void)m_device->signalTimelineSemaphore(frameSync.frameSemaphore, frameSync.frameTimelineValue);
            m_firstFrame[frameIndex] = true;
            m_gpuCullingPass.resetFrameSlot(frameIndex);
            return;
        }

        recordCommandBuffer(cmdList, frameIndex, imageIndex, viewMatrix, chunks);

        const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
        const VkSemaphore imageAvailableSem   = swapchain->getCurrentImageAvailableSemaphore(frameIndex);
        const VkSemaphore renderFinishedSem   = swapchain->getRenderFinishedSemaphore(imageIndex);

        const std::array<rhi::ICommandList* const, 1> cmdLists = {cmdList};
        const auto submitRes                                   = m_device->submitCommandLists(rhi::SubmitDesc{
            .queueType       = rhi::QueueType::Graphics,
            .cmdLists        = cmdLists,
            .signalSem       = frameSync.frameSemaphore,
            .signalVal       = frameSync.frameTimelineValue,
            .binaryWaitSem   = imageAvailableSem,
            .binarySignalSem = renderFinishedSem,
        });

        if (!submitRes.has_value())
        {
            throw std::runtime_error("Failed to submit draw command buffer!");
        }

        const auto presentRes = m_rhi->present(m_swapchainHandle, frameSync.frameSemaphore, frameSync.frameTimelineValue, imageIndex);
        m_rhi->endFrame();

        if (!presentRes.has_value())
        {
            const rhi::SwapchainStatus status = presentRes.error();
            if (status == rhi::SwapchainStatus::OutOfDate || status == rhi::SwapchainStatus::Suboptimal)
            {
                int32_t fbWidth  = 0;
                int32_t fbHeight = 0;
                glfwGetFramebufferSize(m_window, &fbWidth, &fbHeight);
                onResize(static_cast<uint32_t>(std::max(fbWidth, 0)), static_cast<uint32_t>(std::max(fbHeight, 0)));
            }
        }
    }

    void Renderer::createDepthResources()
    {
        const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
        if (swapchain == nullptr || swapchain->isOccluded())
        {
            return;
        }

        const VkExtent2D extent = swapchain->getExtent();
        if (extent.width == 0u || extent.height == 0u)
        {
            return;
        }

        const rhi::TextureDesc depthDesc{
            .width      = extent.width,
            .height     = extent.height,
            .mipLevels  = 1u,
            .format     = m_depthFormat,
            .usage      = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
            .debugName  = "DepthBuffer",
        };

        const auto depthRes = m_device->createTexture(depthDesc);
        if (!depthRes.has_value())
        {
            throw std::runtime_error("Failed to create depth resources!");
        }
        m_depthTextureHandle = depthRes.value();
    }

    void Renderer::destroyDepthResources()
    {
        if (m_device != nullptr && m_depthTextureHandle.isValid())
        {
            m_device->destroyTexture(m_depthTextureHandle);
            m_depthTextureHandle = {};
        }
    }

    void Renderer::createQueryPool()
    {
        constexpr VkQueryPoolCreateInfo queryPoolInfo{
            .sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType  = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = MAX_FRAMES_IN_FLIGHT * 2u,
        };

        if (vkCreateQueryPool(getDevice(), &queryPoolInfo, nullptr, &m_queryPool) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create query pool!");
        }

        m_timestampPeriod = m_device->getDeviceLimits().timestampPeriod;
    }

    void Renderer::createFallbackGIResources()
    {
        constexpr rhi::TextureDesc fallbackDesc{
            .width      = 1u,
            .height     = 1u,
            .mipLevels  = 1u,
            .format     = VK_FORMAT_R8G8B8A8_UNORM,
            .usage      = VK_IMAGE_USAGE_SAMPLED_BIT,
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .debugName  = "FallbackVoxelGIImage",
        };

        const auto texRes = m_device->createTexture(fallbackDesc);
        if (!texRes.has_value())
        {
            throw std::runtime_error("Failed to create fallback GI texture!");
        }
        m_fallbackGITextureHandle = texRes.value();
        m_fallbackGITransitioned  = false;

        constexpr VkSamplerCreateInfo samplerInfo{
            .sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter    = VK_FILTER_LINEAR,
            .minFilter    = VK_FILTER_LINEAR,
            .mipmapMode   = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .minLod       = 0.0f,
            .maxLod       = 0.0f,
        };

        if (vkCreateSampler(getDevice(), &samplerInfo, nullptr, &m_fallbackGISampler) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create fallback GI sampler!");
        }
    }

    void Renderer::destroyFallbackGIResources()
    {
        const VkDevice vkDevice = getDevice();
        if (vkDevice != VK_NULL_HANDLE && m_fallbackGISampler != VK_NULL_HANDLE)
        {
            vkDestroySampler(vkDevice, m_fallbackGISampler, nullptr);
            m_fallbackGISampler = VK_NULL_HANDLE;
        }

        if (m_device != nullptr && m_fallbackGITextureHandle.isValid())
        {
            m_device->destroyTexture(m_fallbackGITextureHandle);
            m_fallbackGITextureHandle = {};
        }

        m_fallbackGITransitioned = false;
    }

    void Renderer::createGraphicsPipeline(VkFormat swapchainFormat)
    {
        const VkDevice vkDevice = getDevice();

        constexpr VkDescriptorSetLayoutBinding giBinding{
            .binding         = 0u,
            .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
            .stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT,
        };

        const VkDescriptorSetLayoutCreateInfo setLayoutInfo{
            .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1u,
            .pBindings    = &giBinding,
        };

        if (vkCreateDescriptorSetLayout(vkDevice, &setLayoutInfo, nullptr, &m_graphicsDescriptorSetLayout) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create graphics descriptor set layout!");
        }

        constexpr VkDescriptorPoolSize poolSize{
            .type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
        };

        const VkDescriptorPoolCreateInfo poolInfo{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = 1u,
            .poolSizeCount = 1u,
            .pPoolSizes    = &poolSize,
        };

        if (vkCreateDescriptorPool(vkDevice, &poolInfo, nullptr, &m_graphicsDescriptorPool) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create graphics descriptor pool!");
        }

        const VkDescriptorSetAllocateInfo allocInfo{
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool     = m_graphicsDescriptorPool,
            .descriptorSetCount = 1u,
            .pSetLayouts        = &m_graphicsDescriptorSetLayout,
        };

        if (vkAllocateDescriptorSets(vkDevice, &allocInfo, &m_graphicsDescriptorSet) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to allocate graphics descriptor set!");
        }

        constexpr VkPushConstantRange gfxPushConstant{
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            .offset     = 0u,
            .size       = sizeof(GraphicsPushConstants),
        };

        const VkPipelineLayoutCreateInfo gfxLayoutInfo{
            .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount         = 1u,
            .pSetLayouts            = &m_graphicsDescriptorSetLayout,
            .pushConstantRangeCount = 1u,
            .pPushConstantRanges    = &gfxPushConstant,
        };

        if (vkCreatePipelineLayout(vkDevice, &gfxLayoutInfo, nullptr, &m_graphicsPipelineLayout) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create graphics pipeline layout!");
        }

        const auto vertexBinding    = Vertex::getBindingDescription();
        const auto vertexAttributes = Vertex::getAttributeDescriptions();

        rhi::GraphicsPipelineDesc gfxDesc{};
        gfxDesc.stages = {
            rhi::ShaderStageDesc{
                .stage      = VK_SHADER_STAGE_VERTEX_BIT,
                .spirvPath  = "shaders/shader.vert.spv",
                .entryPoint = "main",
            },
            rhi::ShaderStageDesc{
                .stage      = VK_SHADER_STAGE_FRAGMENT_BIT,
                .spirvPath  = "shaders/shader.frag.spv",
                .entryPoint = "main",
            },
        };
        gfxDesc.vertexBindings        = {vertexBinding};
        gfxDesc.vertexAttributes      = std::vector<VkVertexInputAttributeDescription>(vertexAttributes.begin(), vertexAttributes.end());
        gfxDesc.topology              = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        gfxDesc.cullMode              = VK_CULL_MODE_BACK_BIT;
        gfxDesc.frontFace             = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        gfxDesc.depthTestEnable       = VK_TRUE;
        gfxDesc.depthWriteEnable      = VK_TRUE;
        gfxDesc.depthCompareOp        = VK_COMPARE_OP_LESS;
        gfxDesc.colorBlendAttachments = {
            VkPipelineColorBlendAttachmentState{
                .blendEnable    = VK_FALSE,
                .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
            },
        };
        gfxDesc.dynamicStates          = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        gfxDesc.layout                 = m_graphicsPipelineLayout;
        gfxDesc.colorAttachmentFormats = {swapchainFormat};
        gfxDesc.depthAttachmentFormat  = m_depthFormat;
        gfxDesc.debugName              = "VoxelMainGraphicsPipeline";

        m_graphicsPipelineHandle = m_pipelineManager->compileGraphicsPipelineAsync(std::move(gfxDesc));
    }

    void Renderer::destroyGraphicsPipeline()
    {
        m_graphicsPipelineHandle   = {};
        m_resolvedGraphicsPipeline = VK_NULL_HANDLE;

        const VkDevice vkDevice = getDevice();
        if (vkDevice != VK_NULL_HANDLE)
        {
            if (m_graphicsPipelineLayout != VK_NULL_HANDLE)
            {
                vkDestroyPipelineLayout(vkDevice, m_graphicsPipelineLayout, nullptr);
                m_graphicsPipelineLayout = VK_NULL_HANDLE;
            }
            if (m_graphicsDescriptorPool != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorPool(vkDevice, m_graphicsDescriptorPool, nullptr);
                m_graphicsDescriptorPool = VK_NULL_HANDLE;
                m_graphicsDescriptorSet  = VK_NULL_HANDLE;
            }
            if (m_graphicsDescriptorSetLayout != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorSetLayout(vkDevice, m_graphicsDescriptorSetLayout, nullptr);
                m_graphicsDescriptorSetLayout = VK_NULL_HANDLE;
            }
        }
    }

    void Renderer::updateGraphicsDescriptorSet()
    {
        if (m_device == nullptr || m_graphicsDescriptorSet == VK_NULL_HANDLE)
        {
            return;
        }

        VkImageView imageView = VK_NULL_HANDLE;
        VkSampler sampler     = VK_NULL_HANDLE;

        if (m_voxelGIPass.isEnabled() &&
            m_voxelGIPass.getGIImageView() != VK_NULL_HANDLE &&
            m_voxelGIPass.getGISampler() != VK_NULL_HANDLE)
        {
            imageView = m_voxelGIPass.getGIImageView();
            sampler   = m_voxelGIPass.getGISampler();
        }
        else if (m_fallbackGITextureHandle.isValid() && m_fallbackGISampler != VK_NULL_HANDLE)
        {
            imageView = m_device->getVkImageView(m_fallbackGITextureHandle);
            sampler   = m_fallbackGISampler;
        }

        if (imageView == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE)
        {
            return;
        }

        const VkDescriptorImageInfo imageInfo{
            .sampler     = sampler,
            .imageView   = imageView,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };

        const VkWriteDescriptorSet write{
            .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet          = m_graphicsDescriptorSet,
            .dstBinding      = 0u,
            .dstArrayElement = 0u,
            .descriptorCount = 1u,
            .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo      = &imageInfo,
        };

        vkUpdateDescriptorSets(getDevice(), 1u, &write, 0u, nullptr);
    }

    void Renderer::recordCommandBuffer(rhi::IGraphicsCommandList* cmdList,
                                       uint32_t frameIndex,
                                       uint32_t imageIndex,
                                       const glm::mat4& viewMatrix,
                                       const std::vector<Chunk*>& chunks)
    {
        auto* vkCmdList             = static_cast<rhi::VulkanCommandList*>(cmdList);
        const VkCommandBuffer vkCmd = vkCmdList->getVkCommandBuffer();

        const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
        const VkExtent2D swapchainExtent      = swapchain->getExtent();
        const VkImage swapchainImage          = swapchain->getImage(imageIndex);
        const VkImageView swapchainImageView  = swapchain->getImageView(imageIndex);
        const VkImageView depthImageView      = m_device->getVkImageView(m_depthTextureHandle);

        // Resolve main graphics pipeline (blocking only once if still compiling asynchronously)
        if (m_resolvedGraphicsPipeline == VK_NULL_HANDLE && m_pipelineManager && m_graphicsPipelineHandle.isValid())
        {
            m_resolvedGraphicsPipeline = m_pipelineManager->tryGetPipeline(m_graphicsPipelineHandle);
            if (m_resolvedGraphicsPipeline == VK_NULL_HANDLE)
            {
                if (const auto resolved = m_pipelineManager->resolvePipeline(m_graphicsPipelineHandle); resolved.has_value())
                {
                    m_resolvedGraphicsPipeline = resolved.value();
                }
            }
        }

        const glm::mat4 projOriginal = glm::perspective(glm::radians(45.0f),
                                                        static_cast<float>(swapchainExtent.width) / static_cast<float>(swapchainExtent.height),
                                                        0.1f, 100.0f);

        glm::mat4 proj = projOriginal;
        proj[1][1] *= -1.0f;

        const glm::mat4 vpOriginal = projOriginal * viewMatrix;
        const Frustum frustum(vpOriginal);
        const glm::vec3 cameraPos = glm::vec3(glm::inverse(viewMatrix)[3]);

        const glm::mat4 vp    = proj * viewMatrix;
        const glm::mat4 model = glm::scale(glm::mat4(1.0f), glm::vec3(0.05f));
        const glm::mat4 mvp   = vp * model;

        cmdList->begin();

        vkCmdResetQueryPool(vkCmd, m_queryPool, frameIndex * 2u, 2u);
        vkCmdWriteTimestamp(vkCmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queryPool, frameIndex * 2u);

        if (!m_fallbackGITransitioned && m_fallbackGITextureHandle.isValid())
        {
            const VkImage fallbackImage = m_device->getVkImage(m_fallbackGITextureHandle);
            if (fallbackImage != VK_NULL_HANDLE)
            {
                const VkImageMemoryBarrier2 barrier{
                    .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                    .srcStageMask        = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                    .srcAccessMask       = VK_ACCESS_2_NONE,
                    .dstStageMask        = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    .dstAccessMask       = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
                    .newLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image               = fallbackImage,
                    .subresourceRange    = {
                        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                        .baseMipLevel   = 0u,
                        .levelCount     = 1u,
                        .baseArrayLayer = 0u,
                        .layerCount     = 1u,
                    },
                };
                const VkDependencyInfo depInfo{
                    .sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                    .imageMemoryBarrierCount = 1u,
                    .pImageMemoryBarriers    = &barrier,
                };
                vkCmdPipelineBarrier2(vkCmd, &depInfo);
                m_fallbackGITransitioned = true;
            }
        }

        m_renderGraph->reset(frameIndex);

        const rhi::RGTextureHandle rgSwapchain = m_renderGraph->importTexture(
            "SwapchainBackbuffer",
            swapchainImage,
            VK_IMAGE_ASPECT_COLOR_BIT,
            rhi::ResourceState{
                .stageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                .accessMask = VK_ACCESS_2_NONE,
                .layout     = VK_IMAGE_LAYOUT_UNDEFINED,
            },
            rhi::ResourceState{
                .stageMask  = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                .accessMask = VK_ACCESS_2_NONE,
                .layout     = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            },
            swapchainImageView);

        const rhi::RGTextureHandle rgDepth = m_renderGraph->importTexture(
            "DepthBuffer",
            m_depthTextureHandle,
            rhi::ResourceState{
                .stageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                .accessMask = VK_ACCESS_2_NONE,
                .layout     = VK_IMAGE_LAYOUT_UNDEFINED,
            });

        const rhi::RGTextureHandle rgGIOutput = m_voxelGIPass.addPass(
            *m_renderGraph,
            frameIndex,
            swapchainExtent,
            viewMatrix,
            proj,
            chunks);

        const GpuCullingPass::FrameOutput cullOutput = m_gpuCullingPass.prepareAndAddPasses(
            *m_renderGraph,
            frameIndex,
            frustum,
            cameraPos,
            chunks);

        rhi::RGPass& geometryPass = m_renderGraph->addPass("MainGeometryAndImGui")
                                        .setSideEffect(true)
                                        .writeTexture(rgSwapchain,
                                                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
                                        .writeTexture(rgDepth,
                                                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                                                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                                      VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);

        if (cullOutput.dispatchGpuCulling)
        {
            geometryPass
                .readBuffer(cullOutput.rgIndirectOut, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT)
                .readBuffer(cullOutput.rgDrawCount, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
        }

        if (rgGIOutput != rhi::INVALID_RG_HANDLE)
        {
            geometryPass.readTexture(rgGIOutput,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }

        const GraphicsPushConstants pushConstants{
            .mvp             = mvp,
            .invViewportSize = {
                1.0f / static_cast<float>(swapchainExtent.width),
                1.0f / static_cast<float>(swapchainExtent.height),
            },
            .rtEnabled     = (rgGIOutput != rhi::INVALID_RG_HANDLE) ? 1u : 0u,
            .giBlendFactor = 0.45f,
        };

        geometryPass.setExecute([this, frameIndex, swapchainExtent, swapchainImageView, depthImageView, pushConstants, cullOutput](rhi::VulkanCommandList& cmd)
                                {
                                    const VkCommandBuffer nativeCmd = cmd.getVkCommandBuffer();

                                    const VkRenderingAttachmentInfo colorAttachmentInfo{
                                        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                        .imageView   = swapchainImageView,
                                        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                        .storeOp     = VK_ATTACHMENT_STORE_OP_STORE,
                                        .clearValue  = {
                                            .color = {{0.0f, 0.0f, 0.0f, 1.0f}},
                                        },
                                    };

                                    const VkRenderingAttachmentInfo depthAttachmentInfo{
                                        .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                        .imageView   = depthImageView,
                                        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                        .loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                        .storeOp     = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                        .clearValue  = {
                                            .depthStencil = {.depth = 1.0f, .stencil = 0u},
                                        },
                                    };

                                    const VkRenderingInfo renderingInfo{
                                        .sType      = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                        .renderArea = {
                                            .offset = {.x = 0, .y = 0},
                                            .extent = swapchainExtent,
                                        },
                                        .layerCount           = 1u,
                                        .colorAttachmentCount = 1u,
                                        .pColorAttachments    = &colorAttachmentInfo,
                                        .pDepthAttachment     = &depthAttachmentInfo,
                                    };

                                    cmd.beginRendering(renderingInfo);

                                    if (m_resolvedGraphicsPipeline != VK_NULL_HANDLE && cullOutput.drawCmdCount > 0u)
                                    {
                                        vkCmdBindPipeline(nativeCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_resolvedGraphicsPipeline);

                                        if (m_graphicsDescriptorSet != VK_NULL_HANDLE)
                                        {
                                            vkCmdBindDescriptorSets(nativeCmd,
                                                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                                                    m_graphicsPipelineLayout,
                                                                    0u,
                                                                    1u,
                                                                    &m_graphicsDescriptorSet,
                                                                    0u,
                                                                    nullptr);
                                        }

                                        cmd.setViewport(0.0f, 0.0f,
                                                        static_cast<float>(swapchainExtent.width),
                                                        static_cast<float>(swapchainExtent.height),
                                                        0.0f, 1.0f);
                                        cmd.setScissor(0, 0, swapchainExtent.width, swapchainExtent.height);

                                        cmd.pushConstants(m_graphicsPipelineLayout,
                                                          VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                                          0u,
                                                          sizeof(GraphicsPushConstants),
                                                          &pushConstants);

                                        const std::array vertexBuffers            = {m_megaVertexBuffer->getBuffer()};
                                        const std::array<VkDeviceSize, 1> offsets = {0u};
                                        vkCmdBindVertexBuffers(nativeCmd, 0u, 1u, vertexBuffers.data(), offsets.data());
                                        vkCmdBindIndexBuffer(nativeCmd, m_megaIndexBuffer->getBuffer(), 0u, VK_INDEX_TYPE_UINT32);

                                        m_gpuCullingPass.recordDraw(cmd, frameIndex, cullOutput);
                                    }

                                    m_imguiLayer.render(nativeCmd);

                                    cmd.endRendering(); });

        if (const auto compileRes = m_renderGraph->compile(); !compileRes.has_value())
        {
            throw std::runtime_error("Failed to compile RenderGraph!");
        }

        m_renderGraph->execute(*vkCmdList);

        m_gpuCullingPass.recordReadbackCopy(cmdList, frameIndex, cullOutput);

        vkCmdWriteTimestamp(vkCmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queryPool, frameIndex * 2u + 1u);

        cmdList->end();
    }

    VkFormat Renderer::findSupportedFormat(const std::vector<VkFormat>& candidates,
                                           VkImageTiling tiling,
                                           VkFormatFeatureFlags features) const
    {
        for (const VkFormat format : candidates)
        {
            VkFormatProperties props{};
            vkGetPhysicalDeviceFormatProperties(getPhysicalDevice(), format, &props);

            if ((tiling == VK_IMAGE_TILING_LINEAR && (props.linearTilingFeatures & features) == features) ||
                (tiling == VK_IMAGE_TILING_OPTIMAL && (props.optimalTilingFeatures & features) == features))
            {
                return format;
            }
        }
        throw std::runtime_error("Failed to find supported format!");
    }

    VkFormat Renderer::findDepthFormat() const
    {
        return findSupportedFormat(
            {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT},
            VK_IMAGE_TILING_OPTIMAL,
            VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
    }
} // namespace voxl
