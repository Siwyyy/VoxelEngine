#include "PostProcessPass.h"

#include <stdexcept>

#include "renderer/RHI/Vulkan/VulkanCommandList.h"

namespace voxl
{
    void PostProcessPass::init(rhi::VulkanDevice* device, rhi::AsyncPipelineManager* pipelineManager, VkFormat swapchainFormat)
    {
        if (device == nullptr || pipelineManager == nullptr)
        {
            throw std::runtime_error("PostProcessPass::init requires valid device and pipelineManager!");
        }

        m_device          = device;
        m_pipelineManager = pipelineManager;

        const VkDevice vkDevice = m_device->getVkDevice();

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

        if (vkCreateSampler(vkDevice, &samplerInfo, nullptr, &m_hdrSampler) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create PostProcess HDR sampler!");
        }

        constexpr VkDescriptorSetLayoutBinding hdrBinding{
            .binding         = 0u,
            .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1u,
            .stageFlags      = VK_SHADER_STAGE_FRAGMENT_BIT,
        };

        const VkDescriptorSetLayoutCreateInfo setLayoutInfo{
            .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1u,
            .pBindings    = &hdrBinding,
        };

        if (vkCreateDescriptorSetLayout(vkDevice, &setLayoutInfo, nullptr, &m_descriptorSetLayout) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create PostProcess descriptor set layout!");
        }

        constexpr VkDescriptorPoolSize poolSize{
            .type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = MAX_FRAMES_IN_FLIGHT,
        };

        const VkDescriptorPoolCreateInfo poolInfo{
            .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets       = MAX_FRAMES_IN_FLIGHT,
            .poolSizeCount = 1u,
            .pPoolSizes    = &poolSize,
        };

        if (vkCreateDescriptorPool(vkDevice, &poolInfo, nullptr, &m_descriptorPool) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create PostProcess descriptor pool!");
        }

        std::array<VkDescriptorSetLayout, MAX_FRAMES_IN_FLIGHT> layouts{};
        layouts.fill(m_descriptorSetLayout);

        const VkDescriptorSetAllocateInfo allocInfo{
            .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool     = m_descriptorPool,
            .descriptorSetCount = MAX_FRAMES_IN_FLIGHT,
            .pSetLayouts        = layouts.data(),
        };

        if (vkAllocateDescriptorSets(vkDevice, &allocInfo, m_descriptorSets.data()) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to allocate PostProcess descriptor sets!");
        }

        constexpr VkPushConstantRange pushRange{
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            .offset     = 0u,
            .size       = sizeof(PostProcessPushConstants),
        };

        const VkPipelineLayoutCreateInfo pipelineLayoutInfo{
            .sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount         = 1u,
            .pSetLayouts            = &m_descriptorSetLayout,
            .pushConstantRangeCount = 1u,
            .pPushConstantRanges    = &pushRange,
        };

        if (vkCreatePipelineLayout(vkDevice, &pipelineLayoutInfo, nullptr, &m_pipelineLayout) != VK_SUCCESS)
        {
            throw std::runtime_error("Failed to create PostProcess pipeline layout!");
        }

        rhi::GraphicsPipelineDesc desc{};
        desc.stages = {
            rhi::ShaderStageDesc{
                .stage      = VK_SHADER_STAGE_VERTEX_BIT,
                .spirvPath  = "shaders/postprocess.vert.spv",
                .entryPoint = "main",
            },
            rhi::ShaderStageDesc{
                .stage      = VK_SHADER_STAGE_FRAGMENT_BIT,
                .spirvPath  = "shaders/postprocess.frag.spv",
                .entryPoint = "main",
            },
        };
        desc.topology              = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        desc.cullMode              = VK_CULL_MODE_NONE;
        desc.frontFace             = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        desc.depthTestEnable       = VK_FALSE;
        desc.depthWriteEnable      = VK_FALSE;
        desc.colorBlendAttachments = {
            VkPipelineColorBlendAttachmentState{
                .blendEnable    = VK_FALSE,
                .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
            },
        };
        desc.dynamicStates          = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        desc.layout                 = m_pipelineLayout;
        desc.colorAttachmentFormats = {swapchainFormat};
        desc.depthAttachmentFormat  = VK_FORMAT_UNDEFINED;
        desc.debugName              = "HDRPostProcessPipeline";

        m_pipelineHandle = m_pipelineManager->compileGraphicsPipelineAsync(std::move(desc));
    }

    void PostProcessPass::cleanup()
    {
        m_pipelineHandle   = {};
        m_resolvedPipeline = VK_NULL_HANDLE;

        const VkDevice vkDevice = (m_device != nullptr) ? m_device->getVkDevice() : VK_NULL_HANDLE;
        if (vkDevice != VK_NULL_HANDLE)
        {
            if (m_pipelineLayout != VK_NULL_HANDLE)
            {
                vkDestroyPipelineLayout(vkDevice, m_pipelineLayout, nullptr);
                m_pipelineLayout = VK_NULL_HANDLE;
            }
            if (m_descriptorPool != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorPool(vkDevice, m_descriptorPool, nullptr);
                m_descriptorPool = VK_NULL_HANDLE;
                m_descriptorSets.fill(VK_NULL_HANDLE);
            }
            if (m_descriptorSetLayout != VK_NULL_HANDLE)
            {
                vkDestroyDescriptorSetLayout(vkDevice, m_descriptorSetLayout, nullptr);
                m_descriptorSetLayout = VK_NULL_HANDLE;
            }
            if (m_hdrSampler != VK_NULL_HANDLE)
            {
                vkDestroySampler(vkDevice, m_hdrSampler, nullptr);
                m_hdrSampler = VK_NULL_HANDLE;
            }
        }

        m_pipelineManager = nullptr;
        m_device          = nullptr;
    }

    void PostProcessPass::record(rhi::VulkanCommandList& cmd,
                                 uint32_t frameIndex,
                                 VkImageView hdrSceneView,
                                 VkExtent2D extent,
                                 const RenderSettings& settings)
    {
        if (m_device == nullptr || hdrSceneView == VK_NULL_HANDLE || extent.width == 0u || extent.height == 0u)
        {
            return;
        }

        if (m_resolvedPipeline == VK_NULL_HANDLE && m_pipelineManager != nullptr && m_pipelineHandle.isValid())
        {
            m_resolvedPipeline = m_pipelineManager->tryGetPipeline(m_pipelineHandle);
            if (m_resolvedPipeline == VK_NULL_HANDLE)
            {
                if (const auto resolved = m_pipelineManager->resolvePipeline(m_pipelineHandle); resolved.has_value())
                {
                    m_resolvedPipeline = resolved.value();
                }
            }
        }

        if (m_resolvedPipeline == VK_NULL_HANDLE || m_descriptorSets[frameIndex] == VK_NULL_HANDLE)
        {
            return;
        }

        const VkDescriptorImageInfo imageInfo{
            .sampler     = m_hdrSampler,
            .imageView   = hdrSceneView,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };

        const VkWriteDescriptorSet write{
            .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet          = m_descriptorSets[frameIndex],
            .dstBinding      = 0u,
            .dstArrayElement = 0u,
            .descriptorCount = 1u,
            .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo      = &imageInfo,
        };

        vkUpdateDescriptorSets(m_device->getVkDevice(), 1u, &write, 0u, nullptr);

        const VkCommandBuffer nativeCmd = cmd.getVkCommandBuffer();
        vkCmdBindPipeline(nativeCmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_resolvedPipeline);
        vkCmdBindDescriptorSets(nativeCmd,
                                VK_PIPELINE_BIND_POINT_GRAPHICS,
                                m_pipelineLayout,
                                0u,
                                1u,
                                &m_descriptorSets[frameIndex],
                                0u,
                                nullptr);

        cmd.setViewport(0.0f, 0.0f,
                        static_cast<float>(extent.width),
                        static_cast<float>(extent.height),
                        0.0f, 1.0f);
        cmd.setScissor(0, 0, extent.width, extent.height);

        const PostProcessPushConstants pushConstants{
            .invResolution = {
                1.0f / static_cast<float>(extent.width),
                1.0f / static_cast<float>(extent.height),
            },
            .exposure         = settings.exposure,
            .saturation       = settings.saturation,
            .contrast         = settings.contrast,
            .bloomStrength    = settings.bloomStrength,
            .bloomThreshold   = settings.bloomThreshold,
            .vignetteStrength = settings.vignetteStrength,
            .enableToneMap    = settings.enableToneMapping ? 1u : 0u,
        };

        cmd.pushConstants(m_pipelineLayout,
                          VK_SHADER_STAGE_FRAGMENT_BIT,
                          0u,
                          sizeof(PostProcessPushConstants),
                          &pushConstants);

        cmd.draw(3u, 1u, 0u, 0u);
    }
} // namespace voxl
