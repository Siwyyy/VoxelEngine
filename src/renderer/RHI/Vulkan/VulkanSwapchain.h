#pragma once

#include <cstdint>
#include <vector>

#include <vulkan/vulkan.h>

#include "../RHIError.h"
#include "../ResourceHandle.h"
#include "../Result.h"

struct GLFWwindow;

namespace voxl
{
    namespace rhi
    {
        class VulkanDevice;

        class VulkanSwapchain
        {
        public:
            static constexpr uint32_t kMaxFramesInFlight = 2u;

            VulkanSwapchain() = default;
            ~VulkanSwapchain();

            VulkanSwapchain(const VulkanSwapchain&)            = delete;
            VulkanSwapchain& operator=(const VulkanSwapchain&) = delete;

            VulkanSwapchain(VulkanSwapchain&& other) noexcept;
            VulkanSwapchain& operator=(VulkanSwapchain&& other) noexcept;

            [[nodiscard]] Result<void> create(VulkanDevice* device, GLFWwindow* window, VkSurfaceKHR existingSurface = VK_NULL_HANDLE);
            void destroy();

            [[nodiscard]] Result<void> resize(uint32_t width, uint32_t height);
            [[nodiscard]] Result<uint32_t, SwapchainStatus> acquireNextImage(uint32_t frameIndex);
            [[nodiscard]] Result<void, SwapchainStatus> present(uint32_t imageIndex, VkSemaphore waitSemaphore = VK_NULL_HANDLE);

            [[nodiscard]] VkExtent2D getExtent() const { return m_extent; }
            [[nodiscard]] VkFormat getFormat() const { return m_format; }
            [[nodiscard]] VkImage getImage(uint32_t index) const;
            [[nodiscard]] VkImageView getImageView(uint32_t index) const;
            [[nodiscard]] TextureHandle getTextureHandle(uint32_t index) const;
            [[nodiscard]] uint32_t getImageCount() const { return static_cast<uint32_t>(m_images.size()); }
            [[nodiscard]] VkSwapchainKHR getSwapchain() const { return m_swapchain; }
            [[nodiscard]] VkSurfaceKHR getSurface() const { return m_surface; }
            [[nodiscard]] VkSemaphore getCurrentImageAvailableSemaphore(uint32_t frameIndex) const;
            [[nodiscard]] VkSemaphore getRenderFinishedSemaphore(uint32_t imageIndex) const;
            [[nodiscard]] bool isOccluded() const { return m_isOccluded; }

        private:
            struct SwapchainSupportDetails
            {
                VkSurfaceCapabilitiesKHR capabilities{};
                std::vector<VkSurfaceFormatKHR> formats;
                std::vector<VkPresentModeKHR> presentModes;
            };

            [[nodiscard]] SwapchainSupportDetails querySupport() const;
            [[nodiscard]] static VkSurfaceFormatKHR chooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& availableFormats);
            [[nodiscard]] static VkPresentModeKHR choosePresentMode(const std::vector<VkPresentModeKHR>& availablePresentModes);
            [[nodiscard]] VkExtent2D chooseExtent(const VkSurfaceCapabilitiesKHR& capabilities, uint32_t requestedWidth, uint32_t requestedHeight) const;

            [[nodiscard]] Result<void> createSwapchainResources(uint32_t requestedWidth, uint32_t requestedHeight, VkSwapchainKHR oldSwapchain);
            [[nodiscard]] Result<void> createImageViews();
            [[nodiscard]] Result<void> createSyncObjects();
            void destroySwapchainImageResources();
            void destroySyncObjects();

            VulkanDevice* m_rhiDevice         = nullptr;
            VkInstance m_instance             = VK_NULL_HANDLE;
            VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
            VkDevice m_device                 = VK_NULL_HANDLE;
            VkQueue m_presentQueue            = VK_NULL_HANDLE;
            uint32_t m_graphicsQueueFamily    = 0u;
            uint32_t m_presentQueueFamily     = 0u;

            GLFWwindow* m_window       = nullptr;
            VkSurfaceKHR m_surface     = VK_NULL_HANDLE;
            bool m_ownsSurface         = false;
            VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
            VkFormat m_format          = VK_FORMAT_UNDEFINED;
            VkExtent2D m_extent{};

            std::vector<VkImage> m_images;
            std::vector<VkImageView> m_imageViews;
            std::vector<TextureHandle> m_textureHandles;

            std::vector<VkSemaphore> m_imageAvailableSemaphores;
            std::vector<VkSemaphore> m_renderFinishedSemaphores;

            bool m_isOccluded = false;
        };
    } // namespace rhi
} // namespace voxl
