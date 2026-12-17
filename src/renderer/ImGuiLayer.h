#pragma once

#include <cstdint>

#include <vulkan/vulkan.h>

struct GLFWwindow;

namespace voxl
{
    struct ImGuiInitInfo
    {
        GLFWwindow* window           = nullptr;
        VkInstance instance          = VK_NULL_HANDLE;
        VkPhysicalDevice physDevice  = VK_NULL_HANDLE;
        VkDevice device              = VK_NULL_HANDLE;
        uint32_t graphicsQueueFamily = 0u;
        VkQueue graphicsQueue        = VK_NULL_HANDLE;
        uint32_t minImageCount       = 2u;
        uint32_t imageCount          = 2u;
        VkFormat colorFormat         = VK_FORMAT_B8G8R8A8_SRGB;
        VkFormat depthFormat         = VK_FORMAT_UNDEFINED;
    };

    class ImGuiLayer
    {
    public:
        ImGuiLayer() = default;
        ~ImGuiLayer();

        ImGuiLayer(const ImGuiLayer&)            = delete;
        ImGuiLayer& operator=(const ImGuiLayer&) = delete;

        void init(const ImGuiInitInfo& info);
        void render(VkCommandBuffer commandBuffer) const;
        void cleanup();

        [[nodiscard]] bool isInitialized() const { return m_initialized; }

    private:
        bool m_initialized = false;
    };
} // namespace voxl
