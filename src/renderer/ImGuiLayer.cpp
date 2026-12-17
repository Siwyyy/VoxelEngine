#include "ImGuiLayer.h"

#include <imgui/backends/imgui_impl_glfw.h>
#include <imgui/backends/imgui_impl_vulkan.h>
#include <imgui/imgui.h>

namespace voxl
{
    ImGuiLayer::~ImGuiLayer()
    {
        cleanup();
    }

    void ImGuiLayer::init(const ImGuiInitInfo& info)
    {
        if (m_initialized)
        {
            return;
        }

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        const ImGuiIO& io = ImGui::GetIO();
        (void)io;
        ImGui::StyleColorsDark();

        ImGui_ImplGlfw_InitForVulkan(info.window, true);

        const VkFormat colorFormat = info.colorFormat;

        ImGui_ImplVulkan_InitInfo initInfo{
            .Instance           = info.instance,
            .PhysicalDevice     = info.physDevice,
            .Device             = info.device,
            .QueueFamily        = info.graphicsQueueFamily,
            .Queue              = info.graphicsQueue,
            .DescriptorPoolSize = 1000u,
            .MinImageCount      = info.minImageCount,
            .ImageCount         = info.imageCount,
            .PipelineInfoMain   = ImGui_ImplVulkan_PipelineInfo{
                .MSAASamples                 = VK_SAMPLE_COUNT_1_BIT,
                .PipelineRenderingCreateInfo = VkPipelineRenderingCreateInfo{
                    .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                    .colorAttachmentCount    = 1u,
                    .pColorAttachmentFormats = &colorFormat,
                    .depthAttachmentFormat   = info.depthFormat,
                },
            },
            .UseDynamicRendering = true,
        };

        ImGui_ImplVulkan_Init(&initInfo);
        m_initialized = true;
    }

    void ImGuiLayer::render(VkCommandBuffer commandBuffer) const
    {
        if (!m_initialized)
        {
            return;
        }

        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer);
    }

    void ImGuiLayer::cleanup()
    {
        if (!m_initialized)
        {
            return;
        }

        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        m_initialized = false;
    }
} // namespace voxl
