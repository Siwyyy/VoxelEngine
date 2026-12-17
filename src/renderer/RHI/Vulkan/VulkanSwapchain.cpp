#include "VulkanSwapchain.h"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

#include <GLFW/glfw3.h>

#include "VulkanDevice.h"

namespace voxl
{
    namespace rhi
    {
        VulkanSwapchain::~VulkanSwapchain()
        {
            destroy();
        }

        VulkanSwapchain::VulkanSwapchain(VulkanSwapchain&& other) noexcept
            : m_rhiDevice(std::exchange(other.m_rhiDevice, nullptr)), m_instance(std::exchange(other.m_instance, VK_NULL_HANDLE)), m_physicalDevice(std::exchange(other.m_physicalDevice, VK_NULL_HANDLE)), m_device(std::exchange(other.m_device, VK_NULL_HANDLE)), m_presentQueue(std::exchange(other.m_presentQueue, VK_NULL_HANDLE)), m_graphicsQueueFamily(std::exchange(other.m_graphicsQueueFamily, 0u)), m_presentQueueFamily(std::exchange(other.m_presentQueueFamily, 0u)), m_window(std::exchange(other.m_window, nullptr)), m_surface(std::exchange(other.m_surface, VK_NULL_HANDLE)), m_ownsSurface(std::exchange(other.m_ownsSurface, false)), m_swapchain(std::exchange(other.m_swapchain, VK_NULL_HANDLE)), m_format(std::exchange(other.m_format, VK_FORMAT_UNDEFINED)), m_extent(std::exchange(other.m_extent, VkExtent2D{})), m_images(std::move(other.m_images)), m_imageViews(std::move(other.m_imageViews)), m_textureHandles(std::move(other.m_textureHandles)), m_imageAvailableSemaphores(std::move(other.m_imageAvailableSemaphores)), m_renderFinishedSemaphores(std::move(other.m_renderFinishedSemaphores)), m_isOccluded(std::exchange(other.m_isOccluded, false))
        {
        }

        VulkanSwapchain& VulkanSwapchain::operator=(VulkanSwapchain&& other) noexcept
        {
            if (this != &other)
            {
                destroy();

                m_rhiDevice                = std::exchange(other.m_rhiDevice, nullptr);
                m_instance                 = std::exchange(other.m_instance, VK_NULL_HANDLE);
                m_physicalDevice           = std::exchange(other.m_physicalDevice, VK_NULL_HANDLE);
                m_device                   = std::exchange(other.m_device, VK_NULL_HANDLE);
                m_presentQueue             = std::exchange(other.m_presentQueue, VK_NULL_HANDLE);
                m_graphicsQueueFamily      = std::exchange(other.m_graphicsQueueFamily, 0u);
                m_presentQueueFamily       = std::exchange(other.m_presentQueueFamily, 0u);
                m_window                   = std::exchange(other.m_window, nullptr);
                m_surface                  = std::exchange(other.m_surface, VK_NULL_HANDLE);
                m_ownsSurface              = std::exchange(other.m_ownsSurface, false);
                m_swapchain                = std::exchange(other.m_swapchain, VK_NULL_HANDLE);
                m_format                   = std::exchange(other.m_format, VK_FORMAT_UNDEFINED);
                m_extent                   = std::exchange(other.m_extent, VkExtent2D{});
                m_images                   = std::move(other.m_images);
                m_imageViews               = std::move(other.m_imageViews);
                m_textureHandles           = std::move(other.m_textureHandles);
                m_imageAvailableSemaphores = std::move(other.m_imageAvailableSemaphores);
                m_renderFinishedSemaphores = std::move(other.m_renderFinishedSemaphores);
                m_isOccluded               = std::exchange(other.m_isOccluded, false);
            }
            return *this;
        }

        Result<void> VulkanSwapchain::create(VulkanDevice* device, GLFWwindow* window, VkSurfaceKHR existingSurface)
        {
            if (device == nullptr || window == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            destroy();

            m_rhiDevice           = device;
            m_instance            = device->getVkInstance();
            m_physicalDevice      = device->getVkPhysicalDevice();
            m_device              = device->getVkDevice();
            m_presentQueue        = device->getPresentQueue();
            m_graphicsQueueFamily = device->getGraphicsQueueFamily();
            m_presentQueueFamily  = device->getPresentQueueFamily();
            m_window              = window;

            if (existingSurface != VK_NULL_HANDLE)
            {
                m_surface     = existingSurface;
                m_ownsSurface = true;
            }
            else
            {
                if (glfwCreateWindowSurface(m_instance, m_window, nullptr, &m_surface) != VK_SUCCESS)
                {
                    return std::unexpected(RHIError::InitializationFailed);
                }
                m_ownsSurface = true;
            }

            int32_t fbWidth  = 0;
            int32_t fbHeight = 0;
            glfwGetFramebufferSize(m_window, &fbWidth, &fbHeight);

            if (fbWidth <= 0 || fbHeight <= 0)
            {
                m_isOccluded = true;
                return {};
            }

            if (const auto res = createSwapchainResources(static_cast<uint32_t>(fbWidth), static_cast<uint32_t>(fbHeight), VK_NULL_HANDLE); !res.has_value())
            {
                return std::unexpected(res.error());
            }
            if (const auto res = createSyncObjects(); !res.has_value())
            {
                return std::unexpected(res.error());
            }
            m_isOccluded = false;

            return {};
        }

        void VulkanSwapchain::destroy()
        {
            if (m_device != VK_NULL_HANDLE)
            {
                vkDeviceWaitIdle(m_device);
            }

            destroySyncObjects();
            destroySwapchainImageResources();

            if (m_swapchain != VK_NULL_HANDLE && m_device != VK_NULL_HANDLE)
            {
                vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
                m_swapchain = VK_NULL_HANDLE;
            }

            if (m_ownsSurface && m_surface != VK_NULL_HANDLE && m_instance != VK_NULL_HANDLE)
            {
                vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
                m_surface = VK_NULL_HANDLE;
            }

            m_ownsSurface    = false;
            m_isOccluded     = false;
            m_format         = VK_FORMAT_UNDEFINED;
            m_extent         = {};
            m_window         = nullptr;
            m_rhiDevice      = nullptr;
            m_device         = VK_NULL_HANDLE;
            m_physicalDevice = VK_NULL_HANDLE;
            m_instance       = VK_NULL_HANDLE;
            m_presentQueue   = VK_NULL_HANDLE;
        }

        Result<void> VulkanSwapchain::resize(uint32_t width, uint32_t height)
        {
            if (m_device == VK_NULL_HANDLE || m_surface == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            if (width == 0u || height == 0u)
            {
                m_isOccluded = true;
                return {};
            }

            vkDeviceWaitIdle(m_device);

            const VkSwapchainKHR oldSwapchain = m_swapchain;
            destroySwapchainImageResources();

            const auto result = createSwapchainResources(width, height, oldSwapchain);

            if (oldSwapchain != VK_NULL_HANDLE)
            {
                vkDestroySwapchainKHR(m_device, oldSwapchain, nullptr);
            }

            if (!result.has_value())
            {
                return result;
            }

            destroySyncObjects();
            if (const auto syncRes = createSyncObjects(); !syncRes.has_value())
            {
                return std::unexpected(syncRes.error());
            }

            m_isOccluded = false;
            return {};
        }

        Result<uint32_t, SwapchainStatus> VulkanSwapchain::acquireNextImage(uint32_t frameIndex)
        {
            if (m_isOccluded || m_swapchain == VK_NULL_HANDLE)
            {
                return std::unexpected(SwapchainStatus::Occluded);
            }

            if (m_imageAvailableSemaphores.empty())
            {
                return std::unexpected(SwapchainStatus::Error);
            }

            uint32_t imageIndex          = 0u;
            const VkSemaphore acquireSem = m_imageAvailableSemaphores[frameIndex % m_imageAvailableSemaphores.size()];
            const VkResult acquireResult = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, acquireSem, VK_NULL_HANDLE, &imageIndex);

            if (acquireResult == VK_SUCCESS)
            {
                return imageIndex;
            }
            if (acquireResult == VK_SUBOPTIMAL_KHR)
            {
                return std::unexpected(SwapchainStatus::Suboptimal);
            }
            if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR)
            {
                return std::unexpected(SwapchainStatus::OutOfDate);
            }
            if (acquireResult == VK_ERROR_SURFACE_LOST_KHR)
            {
                return std::unexpected(SwapchainStatus::SurfaceLost);
            }

            return std::unexpected(SwapchainStatus::Error);
        }

        Result<void, SwapchainStatus> VulkanSwapchain::present(uint32_t imageIndex, VkSemaphore waitSemaphore)
        {
            if (m_isOccluded || m_swapchain == VK_NULL_HANDLE)
            {
                return std::unexpected(SwapchainStatus::Occluded);
            }

            if (imageIndex >= m_images.size())
            {
                return std::unexpected(SwapchainStatus::Error);
            }

            const VkSemaphore signalSem = (waitSemaphore != VK_NULL_HANDLE)
                                              ? waitSemaphore
                                              : getRenderFinishedSemaphore(imageIndex);

            VkPresentInfoKHR presentInfo{
                .sType          = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                .swapchainCount = 1u,
                .pSwapchains    = &m_swapchain,
                .pImageIndices  = &imageIndex,
            };

            if (signalSem != VK_NULL_HANDLE)
            {
                presentInfo.waitSemaphoreCount = 1u;
                presentInfo.pWaitSemaphores    = &signalSem;
            }

            const VkResult presentResult = vkQueuePresentKHR(m_presentQueue, &presentInfo);
            if (presentResult == VK_SUCCESS)
            {
                return {};
            }
            if (presentResult == VK_SUBOPTIMAL_KHR)
            {
                return std::unexpected(SwapchainStatus::Suboptimal);
            }
            if (presentResult == VK_ERROR_OUT_OF_DATE_KHR)
            {
                return std::unexpected(SwapchainStatus::OutOfDate);
            }
            if (presentResult == VK_ERROR_SURFACE_LOST_KHR)
            {
                return std::unexpected(SwapchainStatus::SurfaceLost);
            }

            return std::unexpected(SwapchainStatus::Error);
        }

        VkImage VulkanSwapchain::getImage(uint32_t index) const
        {
            if (index >= m_images.size())
            {
                return VK_NULL_HANDLE;
            }
            return m_images[index];
        }

        VkImageView VulkanSwapchain::getImageView(uint32_t index) const
        {
            if (index >= m_imageViews.size())
            {
                return VK_NULL_HANDLE;
            }
            return m_imageViews[index];
        }

        TextureHandle VulkanSwapchain::getTextureHandle(uint32_t index) const
        {
            if (index >= m_textureHandles.size())
            {
                return TextureHandle{};
            }
            return m_textureHandles[index];
        }

        VkSemaphore VulkanSwapchain::getCurrentImageAvailableSemaphore(uint32_t frameIndex) const
        {
            if (m_imageAvailableSemaphores.empty())
            {
                return VK_NULL_HANDLE;
            }
            return m_imageAvailableSemaphores[frameIndex % m_imageAvailableSemaphores.size()];
        }

        VkSemaphore VulkanSwapchain::getRenderFinishedSemaphore(uint32_t imageIndex) const
        {
            if (imageIndex >= m_renderFinishedSemaphores.size())
            {
                return VK_NULL_HANDLE;
            }
            return m_renderFinishedSemaphores[imageIndex];
        }

        VulkanSwapchain::SwapchainSupportDetails VulkanSwapchain::querySupport() const
        {
            SwapchainSupportDetails details;

            vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, m_surface, &details.capabilities);

            uint32_t formatCount = 0u;
            vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &formatCount, nullptr);
            if (formatCount > 0u)
            {
                details.formats.resize(formatCount);
                vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &formatCount, details.formats.data());
            }

            uint32_t presentModeCount = 0u;
            vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &presentModeCount, nullptr);
            if (presentModeCount > 0u)
            {
                details.presentModes.resize(presentModeCount);
                vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &presentModeCount, details.presentModes.data());
            }

            return details;
        }

        VkSurfaceFormatKHR VulkanSwapchain::chooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& availableFormats)
        {
            for (const auto& format : availableFormats)
            {
                if (format.format == VK_FORMAT_B8G8R8A8_SRGB && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                {
                    return format;
                }
            }
            return availableFormats[0];
        }

        VkPresentModeKHR VulkanSwapchain::choosePresentMode(const std::vector<VkPresentModeKHR>& availablePresentModes)
        {
            for (const auto& presentMode : availablePresentModes)
            {
                if (presentMode == VK_PRESENT_MODE_MAILBOX_KHR)
                {
                    return presentMode;
                }
            }
            return VK_PRESENT_MODE_FIFO_KHR;
        }

        VkExtent2D VulkanSwapchain::chooseExtent(const VkSurfaceCapabilitiesKHR& capabilities, uint32_t requestedWidth, uint32_t requestedHeight) const
        {
            if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max())
            {
                return capabilities.currentExtent;
            }

            uint32_t width  = requestedWidth;
            uint32_t height = requestedHeight;
            if ((width == 0u || height == 0u) && m_window != nullptr)
            {
                int32_t fbWidth  = 0;
                int32_t fbHeight = 0;
                glfwGetFramebufferSize(m_window, &fbWidth, &fbHeight);
                width  = static_cast<uint32_t>(std::max(fbWidth, 0));
                height = static_cast<uint32_t>(std::max(fbHeight, 0));
            }

            return VkExtent2D{
                .width  = std::clamp(width, capabilities.minImageExtent.width, capabilities.maxImageExtent.width),
                .height = std::clamp(height, capabilities.minImageExtent.height, capabilities.maxImageExtent.height),
            };
        }

        Result<void> VulkanSwapchain::createSwapchainResources(uint32_t requestedWidth, uint32_t requestedHeight, VkSwapchainKHR oldSwapchain)
        {
            const SwapchainSupportDetails support = querySupport();
            if (support.formats.empty() || support.presentModes.empty())
            {
                return std::unexpected(RHIError::FormatNotSupported);
            }

            const VkSurfaceFormatKHR surfaceFormat = chooseSurfaceFormat(support.formats);
            const VkPresentModeKHR presentMode     = choosePresentMode(support.presentModes);
            const VkExtent2D extent                = chooseExtent(support.capabilities, requestedWidth, requestedHeight);

            if (extent.width == 0u || extent.height == 0u)
            {
                m_isOccluded = true;
                return {};
            }

            uint32_t imageCount = support.capabilities.minImageCount + 1u;
            if (support.capabilities.maxImageCount > 0u && imageCount > support.capabilities.maxImageCount)
            {
                imageCount = support.capabilities.maxImageCount;
            }

            const std::array<uint32_t, 2> queueFamilyIndices = {m_graphicsQueueFamily, m_presentQueueFamily};
            const bool concurrentSharing                     = (m_graphicsQueueFamily != m_presentQueueFamily);

            const VkSwapchainCreateInfoKHR createInfo{
                .sType                 = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                .surface               = m_surface,
                .minImageCount         = imageCount,
                .imageFormat           = surfaceFormat.format,
                .imageColorSpace       = surfaceFormat.colorSpace,
                .imageExtent           = extent,
                .imageArrayLayers      = 1u,
                .imageUsage            = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                .imageSharingMode      = concurrentSharing ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
                .queueFamilyIndexCount = concurrentSharing ? static_cast<uint32_t>(queueFamilyIndices.size()) : 0u,
                .pQueueFamilyIndices   = concurrentSharing ? queueFamilyIndices.data() : nullptr,
                .preTransform          = support.capabilities.currentTransform,
                .compositeAlpha        = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                .presentMode           = presentMode,
                .clipped               = VK_TRUE,
                .oldSwapchain          = oldSwapchain,
            };

            VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
            const VkResult vkRes        = vkCreateSwapchainKHR(m_device, &createInfo, nullptr, &newSwapchain);
            if (vkRes != VK_SUCCESS)
            {
                if (vkRes == VK_ERROR_SURFACE_LOST_KHR)
                {
                    return std::unexpected(RHIError::SurfaceLost);
                }
                return std::unexpected(RHIError::InitializationFailed);
            }

            m_swapchain = newSwapchain;
            m_format    = surfaceFormat.format;
            m_extent    = extent;

            uint32_t actualImageCount = 0u;
            vkGetSwapchainImagesKHR(m_device, m_swapchain, &actualImageCount, nullptr);
            m_images.resize(actualImageCount);
            vkGetSwapchainImagesKHR(m_device, m_swapchain, &actualImageCount, m_images.data());

            return createImageViews();
        }

        Result<void> VulkanSwapchain::createImageViews()
        {
            m_imageViews.resize(m_images.size(), VK_NULL_HANDLE);
            m_textureHandles.resize(m_images.size());

            for (size_t i = 0u; i < m_images.size(); ++i)
            {
                const VkImageViewCreateInfo createInfo{
                    .sType      = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                    .image      = m_images[i],
                    .viewType   = VK_IMAGE_VIEW_TYPE_2D,
                    .format     = m_format,
                    .components = {
                        .r = VK_COMPONENT_SWIZZLE_IDENTITY,
                        .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                        .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                        .a = VK_COMPONENT_SWIZZLE_IDENTITY,
                    },
                    .subresourceRange = {
                        .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                        .baseMipLevel   = 0u,
                        .levelCount     = 1u,
                        .baseArrayLayer = 0u,
                        .layerCount     = 1u,
                    },
                };

                if (vkCreateImageView(m_device, &createInfo, nullptr, &m_imageViews[i]) != VK_SUCCESS)
                {
                    return std::unexpected(RHIError::InitializationFailed);
                }

                if (m_rhiDevice != nullptr)
                {
                    m_textureHandles[i] = m_rhiDevice->registerExternalTexture(
                        m_images[i], m_imageViews[i], m_format, m_extent.width, m_extent.height);
                }
            }

            return {};
        }

        Result<void> VulkanSwapchain::createSyncObjects()
        {
            m_imageAvailableSemaphores.resize(kMaxFramesInFlight, VK_NULL_HANDLE);
            m_renderFinishedSemaphores.resize(m_images.size(), VK_NULL_HANDLE);

            constexpr VkSemaphoreCreateInfo semaphoreInfo{
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            };

            for (auto& sem : m_imageAvailableSemaphores)
            {
                if (vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &sem) != VK_SUCCESS)
                {
                    return std::unexpected(RHIError::InitializationFailed);
                }
            }

            for (auto& sem : m_renderFinishedSemaphores)
            {
                if (vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &sem) != VK_SUCCESS)
                {
                    return std::unexpected(RHIError::InitializationFailed);
                }
            }

            return {};
        }

        void VulkanSwapchain::destroySwapchainImageResources()
        {
            if (m_rhiDevice != nullptr)
            {
                for (const TextureHandle handle : m_textureHandles)
                {
                    if (handle.isValid())
                    {
                        m_rhiDevice->unregisterExternalTexture(handle);
                    }
                }
            }
            m_textureHandles.clear();

            if (m_device != VK_NULL_HANDLE)
            {
                for (const VkImageView view : m_imageViews)
                {
                    if (view != VK_NULL_HANDLE)
                    {
                        vkDestroyImageView(m_device, view, nullptr);
                    }
                }
            }
            m_imageViews.clear();
            m_images.clear();
        }

        void VulkanSwapchain::destroySyncObjects()
        {
            if (m_device != VK_NULL_HANDLE)
            {
                for (const VkSemaphore sem : m_imageAvailableSemaphores)
                {
                    if (sem != VK_NULL_HANDLE)
                    {
                        vkDestroySemaphore(m_device, sem, nullptr);
                    }
                }
                for (const VkSemaphore sem : m_renderFinishedSemaphores)
                {
                    if (sem != VK_NULL_HANDLE)
                    {
                        vkDestroySemaphore(m_device, sem, nullptr);
                    }
                }
            }
            m_imageAvailableSemaphores.clear();
            m_renderFinishedSemaphores.clear();
        }
    } // namespace rhi
} // namespace voxl
