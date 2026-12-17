#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <vulkan/vulkan.h>

#include "../IRHI.h"
#include "../ResourcePool.h"
#include "VulkanDevice.h"
#include "VulkanSwapchain.h"

namespace voxl
{
    namespace rhi
    {
        class VulkanRHI final : public IRHI
        {
        public:
            VulkanRHI() = default;
            ~VulkanRHI() override;

            VulkanRHI(const VulkanRHI&)            = delete;
            VulkanRHI& operator=(const VulkanRHI&) = delete;

            [[nodiscard]] Result<void> init(GLFWwindow* window = nullptr) override;
            void shutdown() override;
            void waitIdle() override;

            // Explicit mGPU
            [[nodiscard]] const std::vector<PhysicalAdapterInfo>& enumerateAdapters() const override;
            [[nodiscard]] Result<IDevice*> createDevice(std::span<const PhysicalAdapterInfo> adapters) override;
            [[nodiscard]] IDevice* getDevice() const override;

            // Swapchain & WSI
            [[nodiscard]] Result<SwapchainHandle> createSwapchain(GLFWwindow* window) override;
            [[nodiscard]] Result<void> resizeSwapchain(SwapchainHandle swapchain, uint32_t width, uint32_t height) override;
            void destroySwapchain(SwapchainHandle swapchain) override;

            // Frame loop
            [[nodiscard]] Result<FrameSyncInfo> beginFrame() override;
            [[nodiscard]] Result<TextureHandle, SwapchainStatus> acquireNextImage(SwapchainHandle swapchain, uint32_t& outImageIndex) override;
            void endFrame() override;
            [[nodiscard]] Result<void, SwapchainStatus> present(SwapchainHandle swapchain, TimelineSemaphoreHandle waitSem, uint64_t waitVal, uint32_t imageIndex) override;

            // Native Vulkan getters for interoperability
            [[nodiscard]] VkInstance getVkInstance() const { return m_instance; }
            [[nodiscard]] VulkanDevice* getVulkanDevice() const { return m_device.get(); }
            [[nodiscard]] VulkanSwapchain* getVulkanSwapchain(SwapchainHandle handle);

        private:
            [[nodiscard]] Result<void> createInstance();
            [[nodiscard]] Result<void> setupDebugMessenger();
            [[nodiscard]] Result<void> enumeratePhysicalDevices();

            [[nodiscard]] static bool checkValidationLayerSupport();
            [[nodiscard]] static std::vector<const char*> getRequiredExtensions();
            static void populateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT& createInfo);

            static VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
                VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
                VkDebugUtilsMessageTypeFlagsEXT messageType,
                const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
                void* pUserData);

            VkInstance m_instance                     = VK_NULL_HANDLE;
            VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
            VkSurfaceKHR m_initialSurface             = VK_NULL_HANDLE;
            GLFWwindow* m_initialWindow               = nullptr;

            std::vector<VkPhysicalDevice> m_physicalDevices;
            std::vector<PhysicalAdapterInfo> m_adapters;

            std::unique_ptr<VulkanDevice> m_device;
            ResourcePool<SwapchainHandle, VulkanSwapchain> m_swapchains;

            uint32_t m_currentFrameIndex                                           = 0u;
            uint64_t m_frameTimelineValue                                          = 0u;
            std::array<uint64_t, VulkanDevice::MAX_FRAMES_IN_FLIGHT> m_frameValues = {0u, 0u};
            TimelineSemaphoreHandle m_frameTimelineSemaphore{};
        };
    } // namespace rhi
} // namespace voxl
