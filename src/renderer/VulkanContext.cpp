#include "VulkanContext.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <print>
#include <stdexcept>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <imgui/backends/imgui_impl_glfw.h>
#include <imgui/backends/imgui_impl_vulkan.h>
#include <imgui/imgui.h>

#include "RHI/Vulkan/VulkanCommandList.h"
#include "Vertex.h"
#include "core/Frustum.h"
#include "utils/FileSystem.h"
#include "world/Chunk.h"

namespace voxl
{
    VulkanContext::VulkanContext()
    {
        m_cullDataBindlessIndices.fill(rhi::VulkanBindless::INVALID_BINDLESS_INDEX);
        m_indirectOutBindlessIndices.fill(rhi::VulkanBindless::INVALID_BINDLESS_INDEX);
    }

    VulkanContext::~VulkanContext() = default;

    void VulkanContext::init(GLFWwindow* window)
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

        createPipelines(swapchain->getFormat());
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

        createCullingResources();
        createRayTracingResources();

        initImGui(window);
        m_imguiInitialized = true;

        std::println("Success: VulkanRHI, RenderGraph, AsyncPipelineManager, Bindless, GPU Culling, and Ray Tracing ({}) initialized!",
                     m_rtEnabled ? "Enabled" : "Unavailable/Fallback");
    }

    void VulkanContext::cleanup()
    {
        if (m_imguiInitialized)
        {
            cleanupImGui();
            m_imguiInitialized = false;
        }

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

        destroyRayTracingResources();
        destroyPipelines();
        destroyCullingResources();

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

    void VulkanContext::deviceWaitIdle() const
    {
        if (m_rhi)
        {
            m_rhi->waitIdle();
        }
    }

    bool VulkanContext::isOccluded() const
    {
        if (!m_rhi || !m_swapchainHandle.isValid())
        {
            return true;
        }
        const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
        return swapchain == nullptr || swapchain->isOccluded();
    }

    void VulkanContext::onResize(uint32_t width, uint32_t height)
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
            if (m_rtEnabled)
            {
                destroyRayTracingGIImage();
                createRayTracingGIImage();
                m_rtDescriptorDirty.fill(true);
            }
            m_firstFrame.fill(true);
            m_gpuCullingUsedLastFrame.fill(false);
        }
    }

    void VulkanContext::drawFrame(const glm::mat4& viewMatrix, const std::vector<Chunk*>& chunks)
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

            if (m_gpuCullingUsedLastFrame[frameIndex] && m_drawCountReadbackMapped[frameIndex] != nullptr)
            {
                m_drawnChunksCount = *static_cast<const uint32_t*>(m_drawCountReadbackMapped[frameIndex]);
            }
        }
        m_firstFrame[frameIndex] = false;

        uint32_t imageIndex   = 0u;
        const auto acquireRes = m_rhi->acquireNextImage(m_swapchainHandle, imageIndex);
        if (!acquireRes.has_value())
        {
            // No GPU work will be submitted for this frame slot; signal the timeline on host to prevent deadlock.
            (void)m_device->signalTimelineSemaphore(frameSync.frameSemaphore, frameSync.frameTimelineValue);
            m_firstFrame[frameIndex]              = true;
            m_gpuCullingUsedLastFrame[frameIndex] = false;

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
            m_firstFrame[frameIndex]              = true;
            m_gpuCullingUsedLastFrame[frameIndex] = false;
            return;
        }

        recordCommandBuffer(cmdList, frameIndex, imageIndex, viewMatrix, chunks);

        const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
        const VkSemaphore imageAvailableSem   = swapchain->getCurrentImageAvailableSemaphore(frameIndex);
        const VkSemaphore renderFinishedSem   = swapchain->getRenderFinishedSemaphore(imageIndex);

        const std::array<rhi::ICommandList* const, 1> cmdLists = {cmdList};
        const auto submitRes                                   = m_device->submitCommandLists(
            rhi::QueueType::Graphics,
            cmdLists,
            {},
            0u,
            frameSync.frameSemaphore,
            frameSync.frameTimelineValue,
            imageAvailableSem,
            renderFinishedSem);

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

    void VulkanContext::initImGui(GLFWwindow* window) const
    {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        const ImGuiIO& io = ImGui::GetIO();
        (void)io;
        ImGui::StyleColorsDark();

        ImGui_ImplGlfw_InitForVulkan(window, true);

        const rhi::VulkanSwapchain* swapchain = m_rhi->getVulkanSwapchain(m_swapchainHandle);
        const VkFormat colorFormat            = swapchain != nullptr ? swapchain->getFormat() : VK_FORMAT_B8G8R8A8_SRGB;
        const uint32_t imageCount             = swapchain != nullptr ? std::max(MAX_FRAMES_IN_FLIGHT, swapchain->getImageCount()) : MAX_FRAMES_IN_FLIGHT;

        ImGui_ImplVulkan_InitInfo initInfo{
            .Instance           = m_rhi->getVkInstance(),
            .PhysicalDevice     = getPhysicalDevice(),
            .Device             = getDevice(),
            .QueueFamily        = m_device->getGraphicsQueueFamily(),
            .Queue              = m_device->getGraphicsQueue(),
            .DescriptorPoolSize = 1000u,
            .MinImageCount      = MAX_FRAMES_IN_FLIGHT,
            .ImageCount         = imageCount,
            .PipelineInfoMain   = ImGui_ImplVulkan_PipelineInfo{
                .MSAASamples                 = VK_SAMPLE_COUNT_1_BIT,
                .PipelineRenderingCreateInfo = VkPipelineRenderingCreateInfo{
                    .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                    .colorAttachmentCount    = 1u,
                    .pColorAttachmentFormats = &colorFormat,
                    .depthAttachmentFormat   = m_depthFormat,
                },
            },
            .UseDynamicRendering = true,
        };

        ImGui_ImplVulkan_Init(&initInfo);
    }

    void VulkanContext::cleanupImGui()
    {
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
    }

    void VulkanContext::renderImGui(VkCommandBuffer commandBuffer)
    {
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer);
    }

    void VulkanContext::createDepthResources()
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

    void VulkanContext::destroyDepthResources()
    {
        if (m_device != nullptr && m_depthTextureHandle.isValid())
        {
            m_device->destroyTexture(m_depthTextureHandle);
            m_depthTextureHandle = {};
        }
    }

    void VulkanContext::createQueryPool()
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

    void VulkanContext::createPipelines(VkFormat swapchainFormat)
    {
        const VkDevice vkDevice = getDevice();

        m_pipelineManager = std::make_unique<rhi::AsyncPipelineManager>();
        if (const auto initRes = m_pipelineManager->initialize(vkDevice, "pipeline_cache.bin"); !initRes.has_value())
        {
            throw std::runtime_error("Failed to initialize AsyncPipelineManager!");
        }

        // 1. Graphics Pipeline Layout & Async Compilation
        constexpr VkPushConstantRange gfxPushConstant{
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .offset     = 0u,
            .size       = sizeof(glm::mat4),
        };

        const VkPipelineLayoutCreateInfo gfxLayoutInfo{
            .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount         = 0u,
            .pSetLayouts            = nullptr,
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

        // 2. GPU Culling Compute Descriptor Set Layout, Pipeline Layout & Async Compilation
        constexpr std::array<VkDescriptorSetLayoutBinding, 4u> cullingBindings = {
            VkDescriptorSetLayoutBinding{
                .binding         = 0u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 2u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 3u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT,
            },
        };

        const VkDescriptorSetLayoutCreateInfo setLayoutInfo{
            .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = static_cast<uint32_t>(cullingBindings.size()),
            .pBindings    = cullingBindings.data(),
        };

        if (vkCreateDescriptorSetLayout(vkDevice, &setLayoutInfo, nullptr, &m_cullingDescriptorSetLayout) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create GPU culling descriptor set layout!");
        }

        constexpr VkPushConstantRange cullPushConstant{
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .offset     = 0u,
            .size       = sizeof(rhi::CullingPushConstants),
        };

        const VkPipelineLayoutCreateInfo cullLayoutInfo{
            .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount         = 1u,
            .pSetLayouts            = &m_cullingDescriptorSetLayout,
            .pushConstantRangeCount = 1u,
            .pPushConstantRanges    = &cullPushConstant,
        };

        if (vkCreatePipelineLayout(vkDevice, &cullLayoutInfo, nullptr, &m_cullingPipelineLayout) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create GPU culling pipeline layout!");
        }

        rhi::ComputePipelineDesc compDesc{
            .stage = {
                .stage      = VK_SHADER_STAGE_COMPUTE_BIT,
                .spirvPath  = "shaders/culling.comp.spv",
                .entryPoint = "main",
            },
            .layout    = m_cullingPipelineLayout,
            .debugName = "GPUFrustumCullingPipeline",
        };

        m_cullingPipelineHandle = m_pipelineManager->compileComputePipelineAsync(std::move(compDesc));
    }

    void VulkanContext::destroyPipelines()
    {
        if (m_pipelineManager)
        {
            m_pipelineManager->shutdown();
            m_pipelineManager.reset();
        }

        m_graphicsPipelineHandle   = {};
        m_cullingPipelineHandle    = {};
        m_resolvedGraphicsPipeline = VK_NULL_HANDLE;
        m_resolvedCullingPipeline  = VK_NULL_HANDLE;

        const VkDevice vkDevice = getDevice();
        if (vkDevice != VK_NULL_HANDLE)
        {
            if (m_cullingPipelineLayout != VK_NULL_HANDLE)
            {
                vkDestroyPipelineLayout(vkDevice, m_cullingPipelineLayout, nullptr);
                m_cullingPipelineLayout = VK_NULL_HANDLE;
            }
            if (m_graphicsPipelineLayout != VK_NULL_HANDLE)
            {
                vkDestroyPipelineLayout(vkDevice, m_graphicsPipelineLayout, nullptr);
                m_graphicsPipelineLayout = VK_NULL_HANDLE;
            }
        }
    }

    void VulkanContext::createCullingResources()
    {
        const VkDevice vkDevice       = getDevice();
        rhi::VulkanBindless* bindless = m_device->getBindlessHeap();
        const uint64_t cullDataBytes  = sizeof(rhi::ChunkCullData) * m_maxIndirectCommands;
        const uint64_t indirectBytes  = sizeof(VkDrawIndexedIndirectCommand) * m_maxIndirectCommands;
        constexpr uint64_t countBytes = sizeof(uint32_t);

        const VkDescriptorPoolSize poolSize{
            .type            = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = MAX_FRAMES_IN_FLIGHT * 4u,
        };

        const VkDescriptorPoolCreateInfo poolInfo{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = MAX_FRAMES_IN_FLIGHT,
            .poolSizeCount = 1u,
            .pPoolSizes    = &poolSize,
        };

        if (vkCreateDescriptorPool(vkDevice, &poolInfo, nullptr, &m_cullingDescriptorPool) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create GPU culling descriptor pool!");
        }

        std::array<VkDescriptorSetLayout, MAX_FRAMES_IN_FLIGHT> layouts{};
        layouts.fill(m_cullingDescriptorSetLayout);

        const VkDescriptorSetAllocateInfo allocInfo{
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool     = m_cullingDescriptorPool,
            .descriptorSetCount = MAX_FRAMES_IN_FLIGHT,
            .pSetLayouts        = layouts.data(),
        };

        if (vkAllocateDescriptorSets(vkDevice, &allocInfo, m_cullingDescriptorSets.data()) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to allocate GPU culling descriptor sets!");
        }

        for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            const auto cullDataRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = cullDataBytes,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                .memoryType = rhi::MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = "ChunkCullDataBuffer",
            });
            if (!cullDataRes.has_value())
            {
                throw std::runtime_error("Failed to create ChunkCullData buffer!");
            }
            m_cullDataBuffers[i] = cullDataRes.value();
            m_cullDataMapped[i]  = m_device->getMappedBufferData(m_cullDataBuffers[i]);

            const auto indirectInRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = indirectBytes,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                .memoryType = rhi::MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = "IndirectInputBuffer",
            });
            if (!indirectInRes.has_value())
            {
                throw std::runtime_error("Failed to create incoming indirect draw buffer!");
            }
            m_indirectInputBuffers[i] = indirectInRes.value();
            m_indirectInputMapped[i]  = m_device->getMappedBufferData(m_indirectInputBuffers[i]);

            const auto indirectOutRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = indirectBytes,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                .memoryType = rhi::MemoryType::DeviceLocal,
                .mapped     = false,
                .debugName  = "IndirectOutputBuffer",
            });
            if (!indirectOutRes.has_value())
            {
                throw std::runtime_error("Failed to create compacted indirect draw buffer!");
            }
            m_indirectOutputBuffers[i] = indirectOutRes.value();

            const auto drawCountRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = countBytes,
                .usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                .memoryType = rhi::MemoryType::DeviceLocal,
                .mapped     = false,
                .debugName  = "DrawCountBuffer",
            });
            if (!drawCountRes.has_value())
            {
                throw std::runtime_error("Failed to create GPU draw count buffer!");
            }
            m_drawCountBuffers[i] = drawCountRes.value();

            const auto readbackRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = countBytes,
                .usage      = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                .memoryType = rhi::MemoryType::HostReadback,
                .mapped     = true,
                .debugName  = "DrawCountReadbackBuffer",
            });
            if (!readbackRes.has_value())
            {
                throw std::runtime_error("Failed to create draw count readback buffer!");
            }
            m_drawCountReadbackBuffers[i] = readbackRes.value();
            m_drawCountReadbackMapped[i]  = m_device->getMappedBufferData(m_drawCountReadbackBuffers[i]);

            if (m_drawCountReadbackMapped[i] != nullptr)
            {
                *static_cast<uint32_t*>(m_drawCountReadbackMapped[i]) = 0u;
            }

            const VkBuffer vkCullData    = m_device->getVkBuffer(m_cullDataBuffers[i]);
            const VkBuffer vkIndirectIn  = m_device->getVkBuffer(m_indirectInputBuffers[i]);
            const VkBuffer vkIndirectOut = m_device->getVkBuffer(m_indirectOutputBuffers[i]);
            const VkBuffer vkDrawCount   = m_device->getVkBuffer(m_drawCountBuffers[i]);

            if (bindless != nullptr)
            {
                m_cullDataBindlessIndices[i]    = bindless->registerStorageBuffer(vkCullData);
                m_indirectOutBindlessIndices[i] = bindless->registerStorageBuffer(vkIndirectOut);
            }

            const std::array<VkDescriptorBufferInfo, 4u> bufferInfos = {
                VkDescriptorBufferInfo{.buffer = vkCullData, .offset = 0u, .range = cullDataBytes},
                VkDescriptorBufferInfo{.buffer = vkIndirectIn, .offset = 0u, .range = indirectBytes},
                VkDescriptorBufferInfo{.buffer = vkIndirectOut, .offset = 0u, .range = indirectBytes},
                VkDescriptorBufferInfo{.buffer = vkDrawCount, .offset = 0u, .range = countBytes},
            };

            std::array<VkWriteDescriptorSet, 4u> writes{};
            for (uint32_t binding = 0u; binding < 4u; ++binding)
            {
                writes[binding] = VkWriteDescriptorSet{
                    .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet          = m_cullingDescriptorSets[i],
                    .dstBinding      = binding,
                    .dstArrayElement = 0u,
                    .descriptorCount = 1u,
                    .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    .pBufferInfo     = &bufferInfos[binding],
                };
            }

            vkUpdateDescriptorSets(vkDevice, static_cast<uint32_t>(writes.size()), writes.data(), 0u, nullptr);
        }
    }

    void VulkanContext::destroyCullingResources()
    {
        const VkDevice vkDevice = getDevice();

        if (m_device != nullptr)
        {
            rhi::VulkanBindless* bindless = m_device->getBindlessHeap();

            for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                if (bindless != nullptr)
                {
                    if (m_cullDataBindlessIndices[i] != rhi::VulkanBindless::INVALID_BINDLESS_INDEX)
                    {
                        bindless->unregisterStorageBuffer(m_cullDataBindlessIndices[i]);
                        m_cullDataBindlessIndices[i] = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
                    }
                    if (m_indirectOutBindlessIndices[i] != rhi::VulkanBindless::INVALID_BINDLESS_INDEX)
                    {
                        bindless->unregisterStorageBuffer(m_indirectOutBindlessIndices[i]);
                        m_indirectOutBindlessIndices[i] = rhi::VulkanBindless::INVALID_BINDLESS_INDEX;
                    }
                }

                if (m_cullDataBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_cullDataBuffers[i]);
                    m_cullDataBuffers[i] = {};
                    m_cullDataMapped[i]  = nullptr;
                }
                if (m_indirectInputBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_indirectInputBuffers[i]);
                    m_indirectInputBuffers[i] = {};
                    m_indirectInputMapped[i]  = nullptr;
                }
                if (m_indirectOutputBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_indirectOutputBuffers[i]);
                    m_indirectOutputBuffers[i] = {};
                }
                if (m_drawCountBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_drawCountBuffers[i]);
                    m_drawCountBuffers[i] = {};
                }
                if (m_drawCountReadbackBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_drawCountReadbackBuffers[i]);
                    m_drawCountReadbackBuffers[i] = {};
                    m_drawCountReadbackMapped[i]  = nullptr;
                }
            }
        }

        if (vkDevice != VK_NULL_HANDLE)
        {
            if (m_cullingDescriptorPool != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorPool(vkDevice, m_cullingDescriptorPool, nullptr);
                m_cullingDescriptorPool = VK_NULL_HANDLE;
                m_cullingDescriptorSets.fill(VK_NULL_HANDLE);
            }
            if (m_cullingDescriptorSetLayout != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorSetLayout(vkDevice, m_cullingDescriptorSetLayout, nullptr);
                m_cullingDescriptorSetLayout = VK_NULL_HANDLE;
            }
        }
    }

    void VulkanContext::createRayTracingGIImage()
    {
        if (m_device == nullptr || !m_rhi || !m_swapchainHandle.isValid())
        {
            return;
        }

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

        const rhi::TextureDesc giDesc{
            .width      = extent.width,
            .height     = extent.height,
            .mipLevels  = 1u,
            .format     = VK_FORMAT_R16G16B16A16_SFLOAT,
            .usage      = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .debugName  = "VoxelGIOutputImage",
        };

        const auto giRes = m_device->createTexture(giDesc);
        if (!giRes.has_value())
        {
            std::println("Warning: Failed to create Voxel GI output image; skipping RT GI pass.");
            return;
        }
        m_rtGIImageHandle = giRes.value();
    }

    void VulkanContext::destroyRayTracingGIImage()
    {
        if (m_device != nullptr && m_rtGIImageHandle.isValid())
        {
            m_device->destroyTexture(m_rtGIImageHandle);
            m_rtGIImageHandle = {};
        }
    }

    void VulkanContext::createRayTracingResources()
    {
        m_rtEnabled = false;
        if (m_device == nullptr || !m_device->isRayTracingSupported())
        {
            return;
        }

        const VkDevice vkDevice = getDevice();
        if (vkDevice == VK_NULL_HANDLE)
        {
            return;
        }

        m_asBuilder = std::make_unique<rhi::VulkanAccelerationStructureBuilder>(m_device);

        createRayTracingGIImage();

        constexpr std::array<VkDescriptorSetLayoutBinding, 4u> rtBindings = {
            VkDescriptorSetLayoutBinding{
                .binding         = 0u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_RAYGEN_BIT_KHR,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 2u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_MISS_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
            },
            VkDescriptorSetLayoutBinding{
                .binding         = 3u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1u,
                .stageFlags      = VK_SHADER_STAGE_INTERSECTION_BIT_KHR,
            },
        };

        const VkDescriptorSetLayoutCreateInfo rtSetLayoutInfo{
            .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = static_cast<uint32_t>(rtBindings.size()),
            .pBindings    = rtBindings.data(),
        };

        if (vkCreateDescriptorSetLayout(vkDevice, &rtSetLayoutInfo, nullptr, &m_rtDescriptorSetLayout) != VK_SUCCESS)
        {
            std::println("Warning: Failed to create RT descriptor set layout; disabling hardware ray tracing.");
            destroyRayTracingResources();
            return;
        }

        const VkPipelineLayoutCreateInfo rtPipelineLayoutInfo{
            .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount         = 1u,
            .pSetLayouts            = &m_rtDescriptorSetLayout,
            .pushConstantRangeCount = 0u,
            .pPushConstantRanges    = nullptr,
        };

        if (vkCreatePipelineLayout(vkDevice, &rtPipelineLayoutInfo, nullptr, &m_rtPipelineLayout) != VK_SUCCESS)
        {
            std::println("Warning: Failed to create RT pipeline layout; disabling hardware ray tracing.");
            destroyRayTracingResources();
            return;
        }

        auto loadShaderModule = [vkDevice](const std::string& path) -> VkShaderModule
        {
            const auto fileRes = FileSystem::readFile(path);
            if (!fileRes.has_value() || fileRes->empty() || (fileRes->size() % sizeof(uint32_t)) != 0u)
            {
                return VK_NULL_HANDLE;
            }

            const VkShaderModuleCreateInfo createInfo{
                .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                .codeSize = fileRes->size(),
                .pCode    = reinterpret_cast<const uint32_t*>(fileRes->data()),
            };

            VkShaderModule shaderModule = VK_NULL_HANDLE;
            if (vkCreateShaderModule(vkDevice, &createInfo, nullptr, &shaderModule) != VK_SUCCESS)
            {
                return VK_NULL_HANDLE;
            }
            return shaderModule;
        };

        const VkShaderModule rgenModule  = loadShaderModule("shaders/voxel_gi.rgen.spv");
        const VkShaderModule rmissModule = loadShaderModule("shaders/voxel_gi.rmiss.spv");
        const VkShaderModule rintModule  = loadShaderModule("shaders/voxel_gi.rint.spv");
        const VkShaderModule rchitModule = loadShaderModule("shaders/voxel_gi.rchit.spv");

        auto destroyTempModules = [vkDevice, rgenModule, rmissModule, rintModule, rchitModule]()
        {
            if (rgenModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rgenModule, nullptr);
            }
            if (rmissModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rmissModule, nullptr);
            }
            if (rintModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rintModule, nullptr);
            }
            if (rchitModule != VK_NULL_HANDLE)
            {
                vkDestroyShaderModule(vkDevice, rchitModule, nullptr);
            }
        };

        if (rgenModule == VK_NULL_HANDLE || rmissModule == VK_NULL_HANDLE || rintModule == VK_NULL_HANDLE || rchitModule == VK_NULL_HANDLE)
        {
            std::println("Warning: Failed to load Voxel GI RT shaders; disabling hardware ray tracing.");
            destroyTempModules();
            destroyRayTracingResources();
            return;
        }

        const auto rtPipelineRes = rhi::createVoxelGIRayTracingPipeline(
            m_device,
            m_rtPipelineLayout,
            rgenModule,
            rmissModule,
            rintModule,
            rchitModule,
            2u);
        destroyTempModules();

        if (!rtPipelineRes.has_value())
        {
            std::println("Warning: Failed to create Voxel GI RT pipeline; disabling hardware ray tracing.");
            destroyRayTracingResources();
            return;
        }
        m_rtPipeline = rtPipelineRes.value();

        if (const auto sbtRes = m_rtSBT.build(m_device, m_rtPipeline, 1u, 1u, 1u, 0u); !sbtRes.has_value())
        {
            std::println("Warning: Failed to build Shader Binding Table; disabling hardware ray tracing.");
            destroyRayTracingResources();
            return;
        }

        constexpr std::array<VkDescriptorPoolSize, 4u> rtPoolSizes = {
            VkDescriptorPoolSize{
                .type            = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
                .descriptorCount = MAX_FRAMES_IN_FLIGHT,
            },
            VkDescriptorPoolSize{
                .type            = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .descriptorCount = MAX_FRAMES_IN_FLIGHT,
            },
            VkDescriptorPoolSize{
                .type            = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = MAX_FRAMES_IN_FLIGHT,
            },
            VkDescriptorPoolSize{
                .type            = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = MAX_FRAMES_IN_FLIGHT,
            },
        };

        const VkDescriptorPoolCreateInfo rtPoolInfo{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = MAX_FRAMES_IN_FLIGHT,
            .poolSizeCount = static_cast<uint32_t>(rtPoolSizes.size()),
            .pPoolSizes    = rtPoolSizes.data(),
        };

        if (vkCreateDescriptorPool(vkDevice, &rtPoolInfo, nullptr, &m_rtDescriptorPool) != VK_SUCCESS)
        {
            std::println("Warning: Failed to create RT descriptor pool; disabling hardware ray tracing.");
            destroyRayTracingResources();
            return;
        }

        std::array<VkDescriptorSetLayout, MAX_FRAMES_IN_FLIGHT> rtLayouts{};
        rtLayouts.fill(m_rtDescriptorSetLayout);

        const VkDescriptorSetAllocateInfo rtAllocInfo{
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool     = m_rtDescriptorPool,
            .descriptorSetCount = MAX_FRAMES_IN_FLIGHT,
            .pSetLayouts        = rtLayouts.data(),
        };

        if (vkAllocateDescriptorSets(vkDevice, &rtAllocInfo, m_rtDescriptorSets.data()) != VK_SUCCESS)
        {
            std::println("Warning: Failed to allocate RT descriptor sets; disabling hardware ray tracing.");
            destroyRayTracingResources();
            return;
        }

        for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
        {
            const auto paramsRes = m_device->createBuffer(rhi::BufferDesc{
                .size       = sizeof(RayTracingParamsUBO),
                .usage      = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                .memoryType = rhi::MemoryType::HostVisible,
                .mapped     = true,
                .debugName  = "RayTracingParamsUBO",
            });
            if (!paramsRes.has_value())
            {
                std::println("Warning: Failed to create RayTracingParamsUBO buffer; disabling hardware ray tracing.");
                destroyRayTracingResources();
                return;
            }
            m_rtParamsBuffers[i] = paramsRes.value();
            m_rtParamsMapped[i]  = m_device->getMappedBufferData(m_rtParamsBuffers[i]);
            if (m_rtParamsMapped[i] != nullptr)
            {
                constexpr RayTracingParamsUBO defaultParams{};
                std::memcpy(m_rtParamsMapped[i], &defaultParams, sizeof(RayTracingParamsUBO));
            }
        }

        m_rtSceneHashes.fill(0u);
        m_rtDescriptorDirty.fill(true);
        m_rtFrameCounter = 0u;
        m_rtEnabled      = true;
    }

    void VulkanContext::destroyRayTracingResources()
    {
        if (m_asBuilder)
        {
            for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                m_asBuilder->destroyBuildResult(m_rtTlasResults[i]);
                m_asBuilder->destroyBuildResult(m_rtBlasResults[i]);
            }
        }

        m_rtSBT.destroy();

        if (m_device != nullptr)
        {
            for (uint32_t i = 0u; i < MAX_FRAMES_IN_FLIGHT; ++i)
            {
                if (m_rtParamsBuffers[i].isValid())
                {
                    m_device->destroyBuffer(m_rtParamsBuffers[i]);
                    m_rtParamsBuffers[i] = {};
                    m_rtParamsMapped[i]  = nullptr;
                }
            }
        }

        destroyRayTracingGIImage();

        const VkDevice vkDevice = getDevice();
        if (vkDevice != VK_NULL_HANDLE)
        {
            if (m_rtPipeline != VK_NULL_HANDLE)
            {
                vkDestroyPipeline(vkDevice, m_rtPipeline, nullptr);
                m_rtPipeline = VK_NULL_HANDLE;
            }
            if (m_rtPipelineLayout != VK_NULL_HANDLE)
            {
                vkDestroyPipelineLayout(vkDevice, m_rtPipelineLayout, nullptr);
                m_rtPipelineLayout = VK_NULL_HANDLE;
            }
            if (m_rtDescriptorPool != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorPool(vkDevice, m_rtDescriptorPool, nullptr);
                m_rtDescriptorPool = VK_NULL_HANDLE;
            }
            if (m_rtDescriptorSetLayout != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorSetLayout(vkDevice, m_rtDescriptorSetLayout, nullptr);
                m_rtDescriptorSetLayout = VK_NULL_HANDLE;
            }
        }

        m_asBuilder.reset();
        m_rtDescriptorSets.fill(VK_NULL_HANDLE);
        m_rtSceneHashes.fill(0u);
        m_rtDescriptorDirty.fill(true);
        m_rtEnabled = false;
    }

    void VulkanContext::updateRayTracingDescriptorSet(uint32_t frameIndex)
    {
        if (m_device == nullptr ||
            m_rtDescriptorSets[frameIndex] == VK_NULL_HANDLE ||
            !m_rtGIImageHandle.isValid() ||
            !m_rtParamsBuffers[frameIndex].isValid() ||
            !m_rtTlasResults[frameIndex].accelerationStructure.isValid() ||
            !m_rtBlasResults[frameIndex].inputBuffer.isValid())
        {
            return;
        }

        const VkAccelerationStructureKHR vkTlas = m_device->getVkAccelerationStructure(m_rtTlasResults[frameIndex].accelerationStructure);
        const VkImageView giImageView           = m_device->getVkImageView(m_rtGIImageHandle);
        const VkBuffer uboBuffer                = m_device->getVkBuffer(m_rtParamsBuffers[frameIndex]);
        const VkBuffer aabbBuffer               = m_device->getVkBuffer(m_rtBlasResults[frameIndex].inputBuffer);

        if (vkTlas == VK_NULL_HANDLE || giImageView == VK_NULL_HANDLE || uboBuffer == VK_NULL_HANDLE || aabbBuffer == VK_NULL_HANDLE)
        {
            return;
        }

        const VkWriteDescriptorSetAccelerationStructureKHR asWrite{
            .sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
            .accelerationStructureCount = 1u,
            .pAccelerationStructures    = &vkTlas,
        };

        const VkDescriptorImageInfo giImageInfo{
            .imageView   = giImageView,
            .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
        };

        const VkDescriptorBufferInfo uboInfo{
            .buffer = uboBuffer,
            .offset = 0u,
            .range  = sizeof(RayTracingParamsUBO),
        };

        const VkDescriptorBufferInfo aabbInfo{
            .buffer = aabbBuffer,
            .offset = 0u,
            .range  = VK_WHOLE_SIZE,
        };

        const std::array<VkWriteDescriptorSet, 4u> writes = {
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext           = &asWrite,
                .dstSet          = m_rtDescriptorSets[frameIndex],
                .dstBinding      = 0u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,
            },
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_rtDescriptorSets[frameIndex],
                .dstBinding      = 1u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .pImageInfo      = &giImageInfo,
            },
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_rtDescriptorSets[frameIndex],
                .dstBinding      = 2u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .pBufferInfo     = &uboInfo,
            },
            VkWriteDescriptorSet{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_rtDescriptorSets[frameIndex],
                .dstBinding      = 3u,
                .dstArrayElement = 0u,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo     = &aabbInfo,
            },
        };

        vkUpdateDescriptorSets(getDevice(), static_cast<uint32_t>(writes.size()), writes.data(), 0u, nullptr);
        m_rtDescriptorDirty[frameIndex] = false;
    }

    void VulkanContext::recordCommandBuffer(rhi::IGraphicsCommandList* cmdList,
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

        // Resolve async pipelines (blocking only once for main graphics if still compiling; non-blocking for compute culling)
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

        if (m_resolvedCullingPipeline == VK_NULL_HANDLE && m_pipelineManager && m_cullingPipelineHandle.isValid())
        {
            m_resolvedCullingPipeline = m_pipelineManager->tryGetPipeline(m_cullingPipelineHandle);
        }

        const bool useGpuCulling = m_device->isDrawIndirectCountSupported() &&
                                   m_resolvedCullingPipeline != VK_NULL_HANDLE &&
                                   m_cullingDescriptorSets[frameIndex] != VK_NULL_HANDLE;

        const glm::mat4 projOriginal = glm::perspective(glm::radians(45.0f),
                                                        static_cast<float>(swapchainExtent.width) / static_cast<float>(swapchainExtent.height),
                                                        0.1f, 100.0f);

        glm::mat4 proj = projOriginal;
        proj[1][1] *= -1.0f;

        const glm::mat4 vpOriginal = projOriginal * viewMatrix;
        const Frustum frustum(vpOriginal);

        const glm::mat4 vp    = proj * viewMatrix;
        const glm::mat4 model = glm::scale(glm::mat4(1.0f), glm::vec3(0.05f));
        const glm::mat4 mvp   = vp * model;

        auto* cullDataOut     = static_cast<rhi::ChunkCullData*>(m_cullDataMapped[frameIndex]);
        auto* indirectInOut   = static_cast<VkDrawIndexedIndirectCommand*>(m_indirectInputMapped[frameIndex]);
        uint32_t drawCmdCount = 0u;

        if (useGpuCulling)
        {
            for (const Chunk* chunk : chunks)
            {
                if (drawCmdCount >= m_maxIndirectCommands)
                {
                    break;
                }
                if (chunk == nullptr || chunk->getIndexCount() == 0u || !chunk->hasValidAllocation())
                {
                    continue;
                }

                const glm::vec3 minAABB = (chunk->getPosition() - glm::vec3(0.5f)) * 0.05f;
                const glm::vec3 maxAABB = (chunk->getPosition() + glm::vec3(Chunk::CHUNK_SIZE - 0.5f)) * 0.05f;

                cullDataOut[drawCmdCount] = rhi::ChunkCullData{
                    .aabbMin = glm::vec4(minAABB, 0.0f),
                    .aabbMax = glm::vec4(maxAABB, 0.0f),
                };

                indirectInOut[drawCmdCount] = VkDrawIndexedIndirectCommand{
                    .indexCount    = chunk->getIndexCount(),
                    .instanceCount = 1u,
                    .firstIndex    = static_cast<uint32_t>(chunk->getIndexOffset() / sizeof(uint32_t)),
                    .vertexOffset  = static_cast<int32_t>(chunk->getVertexOffset() / sizeof(Vertex)),
                    .firstInstance = 0u,
                };

                ++drawCmdCount;
            }

            if (drawCmdCount == 0u)
            {
                m_drawnChunksCount                    = 0u;
                m_gpuCullingUsedLastFrame[frameIndex] = false;
            }
            else
            {
                m_gpuCullingUsedLastFrame[frameIndex] = true;
            }
        }
        else
        {
            for (const Chunk* chunk : chunks)
            {
                if (drawCmdCount >= m_maxIndirectCommands)
                {
                    break;
                }
                if (chunk == nullptr || chunk->getIndexCount() == 0u || !chunk->hasValidAllocation())
                {
                    continue;
                }

                const glm::vec3 minAABB = (chunk->getPosition() - glm::vec3(0.5f)) * 0.05f;
                const glm::vec3 maxAABB = (chunk->getPosition() + glm::vec3(Chunk::CHUNK_SIZE - 0.5f)) * 0.05f;
                if (!frustum.intersectsAABB(minAABB, maxAABB))
                {
                    continue;
                }

                indirectInOut[drawCmdCount] = VkDrawIndexedIndirectCommand{
                    .indexCount    = chunk->getIndexCount(),
                    .instanceCount = 1u,
                    .firstIndex    = static_cast<uint32_t>(chunk->getIndexOffset() / sizeof(uint32_t)),
                    .vertexOffset  = static_cast<int32_t>(chunk->getVertexOffset() / sizeof(Vertex)),
                    .firstInstance = 0u,
                };

                ++drawCmdCount;
            }

            m_drawnChunksCount                    = drawCmdCount;
            m_gpuCullingUsedLastFrame[frameIndex] = false;
        }

        rhi::CullingPushConstants cullPushConstants{};
        const auto& frustumPlanes = frustum.getPlanes();
        for (uint32_t i = 0u; i < 6u; ++i)
        {
            cullPushConstants.frustumPlanes[i] = glm::vec4(frustumPlanes[i].normal, frustumPlanes[i].distance);
        }
        cullPushConstants.objectCount = drawCmdCount;
        cullPushConstants.flags       = rhi::CullingFlags::None;

        cmdList->begin();

        vkCmdResetQueryPool(vkCmd, m_queryPool, frameIndex * 2u, 2u);
        vkCmdWriteTimestamp(vkCmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queryPool, frameIndex * 2u);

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

        const bool dispatchGpuCulling     = useGpuCulling && drawCmdCount > 0u;
        rhi::RGBufferHandle rgIndirectOut = rhi::INVALID_RG_HANDLE;
        rhi::RGBufferHandle rgDrawCount   = rhi::INVALID_RG_HANDLE;
        rhi::RGTextureHandle rgGIOutput   = rhi::INVALID_RG_HANDLE;

        const bool runRayTracing = m_rtEnabled &&
                                   m_rtPipeline != VK_NULL_HANDLE &&
                                   m_rtSBT.isValid() &&
                                   m_asBuilder != nullptr &&
                                   m_rtGIImageHandle.isValid() &&
                                   swapchainExtent.width > 0u &&
                                   swapchainExtent.height > 0u;

        if (runRayTracing)
        {
            if (m_rtParamsMapped[frameIndex] != nullptr)
            {
                const glm::mat4 invView = glm::inverse(viewMatrix);
                const RayTracingParamsUBO rtParams{
                    .invView      = invView,
                    .invProj      = glm::inverse(proj),
                    .cameraPos    = invView[3],
                    .sunDirection = glm::vec4(glm::normalize(glm::vec3(0.45f, 0.80f, 0.38f)), 0.0f),
                    .skyColor     = glm::vec4(0.42f, 0.68f, 0.96f, 1.0f),
                    .frameIndex   = m_rtFrameCounter++,
                };
                std::memcpy(m_rtParamsMapped[frameIndex], &rtParams, sizeof(RayTracingParamsUBO));
            }

            uint64_t rtSceneHash   = 14695981039346656037ULL;
            uint32_t activeRTCount = 0u;
            for (const Chunk* chunk : chunks)
            {
                if (chunk == nullptr || chunk->getIndexCount() == 0u || !chunk->hasValidAllocation())
                {
                    continue;
                }
                const glm::vec3 pos = chunk->getPosition();
                uint32_t px         = 0u;
                uint32_t py         = 0u;
                uint32_t pz         = 0u;
                std::memcpy(&px, &pos.x, sizeof(uint32_t));
                std::memcpy(&py, &pos.y, sizeof(uint32_t));
                std::memcpy(&pz, &pos.z, sizeof(uint32_t));
                rtSceneHash = (rtSceneHash ^ px) * 1099511628211ULL;
                rtSceneHash = (rtSceneHash ^ py) * 1099511628211ULL;
                rtSceneHash = (rtSceneHash ^ pz) * 1099511628211ULL;
                ++activeRTCount;
            }
            rtSceneHash = (rtSceneHash ^ activeRTCount) * 1099511628211ULL;

            const bool needsASRebuild = !m_rtTlasResults[frameIndex].accelerationStructure.isValid() ||
                                        m_rtSceneHashes[frameIndex] != rtSceneHash;

            std::vector<rhi::VoxelAABB> rtAABBs;
            if (needsASRebuild)
            {
                rtAABBs.reserve(std::max<size_t>(activeRTCount, 1u));
                for (const Chunk* chunk : chunks)
                {
                    if (chunk == nullptr || chunk->getIndexCount() == 0u || !chunk->hasValidAllocation())
                    {
                        continue;
                    }
                    const glm::vec3 minAABB = (chunk->getPosition() - glm::vec3(0.5f)) * 0.05f;
                    const glm::vec3 maxAABB = (chunk->getPosition() + glm::vec3(Chunk::CHUNK_SIZE - 0.5f)) * 0.05f;
                    rtAABBs.push_back(rhi::VoxelAABB{
                        .minX = minAABB.x,
                        .minY = minAABB.y,
                        .minZ = minAABB.z,
                        .maxX = maxAABB.x,
                        .maxY = maxAABB.y,
                        .maxZ = maxAABB.z,
                    });
                }

                if (rtAABBs.empty())
                {
                    rtAABBs.push_back(rhi::VoxelAABB{
                        .minX = -16.0f,
                        .minY = -0.5f,
                        .minZ = -16.0f,
                        .maxX = 16.0f,
                        .maxY = 0.0f,
                        .maxZ = 16.0f,
                    });
                }
            }

            rgGIOutput = m_renderGraph->importTexture(
                "VoxelGIOutput",
                m_rtGIImageHandle,
                rhi::ResourceState{
                    .stageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                    .accessMask = VK_ACCESS_2_NONE,
                    .layout     = VK_IMAGE_LAYOUT_UNDEFINED,
                });

            m_renderGraph->addPass("VoxelGI_RayTracing")
                .writeTexture(rgGIOutput,
                              VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR,
                              VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                              VK_IMAGE_LAYOUT_GENERAL)
                .setExecute([this, frameIndex, swapchainExtent, needsASRebuild, rtSceneHash, rtAABBs = std::move(rtAABBs)](rhi::VulkanCommandList& cmd)
                            {
                                const VkCommandBuffer nativeCmd = cmd.getVkCommandBuffer();

                                if (needsASRebuild && !rtAABBs.empty())
                                {
                                    m_asBuilder->destroyBuildResult(m_rtTlasResults[frameIndex]);
                                    m_asBuilder->destroyBuildResult(m_rtBlasResults[frameIndex]);

                                    auto blasRes = m_asBuilder->buildBLAS(
                                        nativeCmd,
                                        rtAABBs,
                                        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                                        "VoxelSceneBLAS");
                                    if (!blasRes.has_value())
                                    {
                                        return;
                                    }

                                    rhi::VulkanAccelerationStructureBuilder::insertBLAStoTLASBarrier(nativeCmd);

                                    const std::array<rhi::ChunkASInstance, 1u> instances = {
                                        rhi::ChunkASInstance::fromOffset(blasRes->accelerationStructure, 0.0f, 0.0f, 0.0f),
                                    };
                                    auto tlasRes = m_asBuilder->buildTLAS(
                                        nativeCmd,
                                        instances,
                                        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,
                                        "VoxelSceneTLAS");
                                    if (!tlasRes.has_value())
                                    {
                                        m_asBuilder->destroyBuildResult(blasRes.value());
                                        return;
                                    }

                                    cmd.accelerationStructureBarrier();

                                    m_rtBlasResults[frameIndex]     = blasRes.value();
                                    m_rtTlasResults[frameIndex]     = tlasRes.value();
                                    m_rtSceneHashes[frameIndex]     = rtSceneHash;
                                    m_rtDescriptorDirty[frameIndex] = true;
                                }

                                if (m_rtDescriptorDirty[frameIndex])
                                {
                                    updateRayTracingDescriptorSet(frameIndex);
                                }

                                if (!m_rtTlasResults[frameIndex].accelerationStructure.isValid() || m_rtDescriptorDirty[frameIndex])
                                {
                                    return;
                                }

                                rhi::IRayTracingCommandList& rtCmd = cmd;
                                rtCmd.bindRayTracingPipeline(m_rtPipeline);
                                const std::array<VkDescriptorSet, 1u> rtSets = {m_rtDescriptorSets[frameIndex]};
                                rtCmd.bindRayTracingDescriptorSets(m_rtPipelineLayout, 0u, rtSets);
                                rtCmd.traceRays(m_rtSBT.getRegions(), swapchainExtent.width, swapchainExtent.height, 1u); });
        }

        if (dispatchGpuCulling)
        {
            const rhi::RGBufferHandle rgCullData = m_renderGraph->importBuffer(
                "ChunkCullData",
                m_cullDataBuffers[frameIndex],
                rhi::ResourceState{
                    .stageMask  = VK_PIPELINE_STAGE_2_HOST_BIT,
                    .accessMask = VK_ACCESS_2_HOST_WRITE_BIT,
                });

            const rhi::RGBufferHandle rgIndirectIn = m_renderGraph->importBuffer(
                "IndirectDrawsIn",
                m_indirectInputBuffers[frameIndex],
                rhi::ResourceState{
                    .stageMask  = VK_PIPELINE_STAGE_2_HOST_BIT,
                    .accessMask = VK_ACCESS_2_HOST_WRITE_BIT,
                });

            rgIndirectOut = m_renderGraph->importBuffer(
                "IndirectDrawsOut",
                m_indirectOutputBuffers[frameIndex],
                rhi::ResourceState{
                    .stageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                    .accessMask = VK_ACCESS_2_NONE,
                });

            rgDrawCount = m_renderGraph->importBuffer(
                "DrawCount",
                m_drawCountBuffers[frameIndex],
                rhi::ResourceState{
                    .stageMask  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                    .accessMask = VK_ACCESS_2_NONE,
                });

            m_renderGraph->addPass("ClearDrawCount")
                .writeBuffer(rgDrawCount, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)
                .setExecute([this, frameIndex](rhi::VulkanCommandList& cmd)
                            { cmd.fillBuffer(m_drawCountBuffers[frameIndex], 0u, sizeof(uint32_t), 0u); });

            m_renderGraph->addPass("GPUFrustumCulling")
                .readBuffer(rgCullData, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT)
                .readBuffer(rgIndirectIn, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT)
                .writeBuffer(rgIndirectOut, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT)
                .writeBuffer(rgDrawCount, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT)
                .setExecute([this, frameIndex, cullPushConstants, drawCmdCount](rhi::VulkanCommandList& cmd)
                            {
                                const VkCommandBuffer nativeCmd = cmd.getVkCommandBuffer();
                                vkCmdBindPipeline(nativeCmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_resolvedCullingPipeline);
                                vkCmdBindDescriptorSets(nativeCmd,
                                                        VK_PIPELINE_BIND_POINT_COMPUTE,
                                                        m_cullingPipelineLayout,
                                                        0u,
                                                        1u,
                                                        &m_cullingDescriptorSets[frameIndex],
                                                        0u,
                                                        nullptr);
                                cmd.pushConstants(m_cullingPipelineLayout,
                                                  VK_SHADER_STAGE_COMPUTE_BIT,
                                                  0u,
                                                  sizeof(rhi::CullingPushConstants),
                                                  &cullPushConstants);

                                const uint32_t groupCountX = (drawCmdCount + rhi::CULLING_WORKGROUP_SIZE_X - 1u) / rhi::CULLING_WORKGROUP_SIZE_X;
                                cmd.dispatchCompute(groupCountX, 1u, 1u); });
        }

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

        if (dispatchGpuCulling)
        {
            geometryPass
                .readBuffer(rgIndirectOut, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT)
                .readBuffer(rgDrawCount, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
        }

        if (rgGIOutput != rhi::INVALID_RG_HANDLE)
        {
            geometryPass.readTexture(rgGIOutput,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                     VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }

        geometryPass.setExecute([this, frameIndex, swapchainExtent, swapchainImageView, depthImageView, mvp, dispatchGpuCulling, drawCmdCount](rhi::VulkanCommandList& cmd)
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

                                    if (m_resolvedGraphicsPipeline != VK_NULL_HANDLE && drawCmdCount > 0u)
                                    {
                                        vkCmdBindPipeline(nativeCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_resolvedGraphicsPipeline);

                                        cmd.setViewport(0.0f, 0.0f,
                                                        static_cast<float>(swapchainExtent.width),
                                                        static_cast<float>(swapchainExtent.height),
                                                        0.0f, 1.0f);
                                        cmd.setScissor(0, 0, swapchainExtent.width, swapchainExtent.height);

                                        cmd.pushConstants(m_graphicsPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0u, sizeof(glm::mat4), &mvp);

                                        const std::array vertexBuffers            = {m_megaVertexBuffer->getBuffer()};
                                        const std::array<VkDeviceSize, 1> offsets = {0u};
                                        vkCmdBindVertexBuffers(nativeCmd, 0u, 1u, vertexBuffers.data(), offsets.data());
                                        vkCmdBindIndexBuffer(nativeCmd, m_megaIndexBuffer->getBuffer(), 0u, VK_INDEX_TYPE_UINT32);

                                        if (dispatchGpuCulling)
                                        {
                                            cmd.drawIndexedIndirectCount(m_indirectOutputBuffers[frameIndex],
                                                                         0u,
                                                                         m_drawCountBuffers[frameIndex],
                                                                         0u,
                                                                         drawCmdCount,
                                                                         sizeof(VkDrawIndexedIndirectCommand));
                                        }
                                        else
                                        {
                                            cmd.drawIndexedIndirect(m_indirectInputBuffers[frameIndex],
                                                                    0u,
                                                                    drawCmdCount,
                                                                    sizeof(VkDrawIndexedIndirectCommand));
                                        }
                                    }

                                    renderImGui(nativeCmd);

                                    cmd.endRendering(); });

        if (const auto compileRes = m_renderGraph->compile(); !compileRes.has_value())
        {
            throw std::runtime_error("Failed to compile RenderGraph!");
        }

        m_renderGraph->execute(*vkCmdList);

        if (dispatchGpuCulling)
        {
            const VkBufferMemoryBarrier2 preCopyBarrier{
                .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
                .srcStageMask        = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .srcAccessMask       = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                .dstStageMask        = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                .dstAccessMask       = VK_ACCESS_2_TRANSFER_READ_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .buffer              = m_device->getVkBuffer(m_drawCountBuffers[frameIndex]),
                .offset              = 0u,
                .size                = sizeof(uint32_t),
            };
            const VkDependencyInfo preCopyDep{
                .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                .bufferMemoryBarrierCount = 1u,
                .pBufferMemoryBarriers    = &preCopyBarrier,
            };
            vkCmdPipelineBarrier2(vkCmd, &preCopyDep);

            cmdList->copyBuffer(m_drawCountBuffers[frameIndex], m_drawCountReadbackBuffers[frameIndex], 0u, 0u, sizeof(uint32_t));

            const VkBufferMemoryBarrier2 postCopyBarrier{
                .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
                .srcStageMask        = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                .srcAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                .dstStageMask        = VK_PIPELINE_STAGE_2_HOST_BIT,
                .dstAccessMask       = VK_ACCESS_2_HOST_READ_BIT,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .buffer              = m_device->getVkBuffer(m_drawCountReadbackBuffers[frameIndex]),
                .offset              = 0u,
                .size                = sizeof(uint32_t),
            };
            const VkDependencyInfo postCopyDep{
                .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                .bufferMemoryBarrierCount = 1u,
                .pBufferMemoryBarriers    = &postCopyBarrier,
            };
            vkCmdPipelineBarrier2(vkCmd, &postCopyDep);
        }

        vkCmdWriteTimestamp(vkCmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queryPool, frameIndex * 2u + 1u);

        cmdList->end();
    }

    VkFormat VulkanContext::findSupportedFormat(const std::vector<VkFormat>& candidates,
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

    VkFormat VulkanContext::findDepthFormat() const
    {
        return findSupportedFormat(
            {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT},
            VK_IMAGE_TILING_OPTIMAL,
            VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
    }
} // namespace voxl
