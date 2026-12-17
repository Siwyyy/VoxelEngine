#include "VulkanRHI.h"

#include <array>
#include <cstring>
#include <print>

#include <GLFW/glfw3.h>

namespace voxl
{
    namespace rhi
    {
        namespace
        {
            constexpr std::array<const char*, 1> kValidationLayers = {"VK_LAYER_KHRONOS_validation"};

#ifdef ENABLE_VULKAN_VALIDATION
            constexpr bool kEnableValidationLayers = true;
#else
            constexpr bool kEnableValidationLayers = false;
#endif

            VkResult createDebugUtilsMessengerEXT(VkInstance instance,
                                                  const VkDebugUtilsMessengerCreateInfoEXT* pCreateInfo,
                                                  const VkAllocationCallbacks* pAllocator,
                                                  VkDebugUtilsMessengerEXT* pDebugMessenger)
            {
                if (const auto func = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                        vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT")))
                {
                    return func(instance, pCreateInfo, pAllocator, pDebugMessenger);
                }
                return VK_ERROR_EXTENSION_NOT_PRESENT;
            }

            void destroyDebugUtilsMessengerEXT(VkInstance instance,
                                               VkDebugUtilsMessengerEXT debugMessenger,
                                               const VkAllocationCallbacks* pAllocator)
            {
                if (const auto func = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                        vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT")))
                {
                    func(instance, debugMessenger, pAllocator);
                }
            }

            AdapterType toAdapterType(VkPhysicalDeviceType type)
            {
                switch (type)
                {
                    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
                    {
                        return AdapterType::Discrete;
                    }
                    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
                    {
                        return AdapterType::Integrated;
                    }
                    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
                    {
                        return AdapterType::Virtual;
                    }
                    case VK_PHYSICAL_DEVICE_TYPE_CPU:
                    {
                        return AdapterType::Cpu;
                    }
                    default:
                    {
                        return AdapterType::Unknown;
                    }
                }
            }
        } // namespace

        VulkanRHI::~VulkanRHI()
        {
            shutdown();
        }

        Result<void> VulkanRHI::init(GLFWwindow* window)
        {
            shutdown();

            m_initialWindow = window;

            if (const auto res = createInstance(); !res.has_value())
            {
                return std::unexpected(res.error());
            }
            if (const auto res = setupDebugMessenger(); !res.has_value())
            {
                return std::unexpected(res.error());
            }

            if (m_initialWindow != nullptr)
            {
                if (glfwCreateWindowSurface(m_instance, m_initialWindow, nullptr, &m_initialSurface) != VK_SUCCESS)
                {
                    shutdown();
                    return std::unexpected(RHIError::InitializationFailed);
                }
            }

            if (const auto res = enumeratePhysicalDevices(); !res.has_value())
            {
                return std::unexpected(res.error());
            }
            return {};
        }

        void VulkanRHI::shutdown()
        {
            waitIdle();

            m_swapchains.clear();

            if (m_device)
            {
                if (m_frameTimelineSemaphore.isValid())
                {
                    m_device->destroyTimelineSemaphore(m_frameTimelineSemaphore);
                    m_frameTimelineSemaphore = {};
                }
                m_device->destroy();
                m_device.reset();
            }

            if (m_initialSurface != VK_NULL_HANDLE && m_instance != VK_NULL_HANDLE)
            {
                vkDestroySurfaceKHR(m_instance, m_initialSurface, nullptr);
                m_initialSurface = VK_NULL_HANDLE;
            }

            if (m_debugMessenger != VK_NULL_HANDLE && m_instance != VK_NULL_HANDLE)
            {
                destroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
                m_debugMessenger = VK_NULL_HANDLE;
            }

            if (m_instance != VK_NULL_HANDLE)
            {
                vkDestroyInstance(m_instance, nullptr);
                m_instance = VK_NULL_HANDLE;
            }

            m_physicalDevices.clear();
            m_adapters.clear();
            m_initialWindow      = nullptr;
            m_currentFrameIndex  = 0u;
            m_frameTimelineValue = 0u;
            m_frameValues.fill(0u);
        }

        void VulkanRHI::waitIdle()
        {
            if (m_device)
            {
                m_device->waitIdle();
            }
        }

        const std::vector<PhysicalAdapterInfo>& VulkanRHI::enumerateAdapters() const
        {
            return m_adapters;
        }

        Result<IDevice*> VulkanRHI::createDevice(std::span<const PhysicalAdapterInfo> adapters)
        {
            if (m_physicalDevices.empty())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            VkPhysicalDevice selectedDevice = VK_NULL_HANDLE;
            if (!adapters.empty())
            {
                for (const auto& info : adapters)
                {
                    if (info.adapterIndex < m_physicalDevices.size())
                    {
                        selectedDevice = m_physicalDevices[info.adapterIndex];
                        break;
                    }
                }
            }
            else
            {
                // Default selection: prefer discrete GPU, else first adapter
                for (const auto& info : m_adapters)
                {
                    if (info.type == AdapterType::Discrete && info.adapterIndex < m_physicalDevices.size())
                    {
                        selectedDevice = m_physicalDevices[info.adapterIndex];
                        break;
                    }
                }
                if (selectedDevice == VK_NULL_HANDLE)
                {
                    selectedDevice = m_physicalDevices[0];
                }
            }

            if (selectedDevice == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            auto device = std::make_unique<VulkanDevice>();
            if (const auto res = device->initialize(m_instance, selectedDevice, m_initialSurface); !res.has_value())
            {
                return std::unexpected(res.error());
            }

            const auto frameSemRes = device->createTimelineSemaphore(0u);
            if (!frameSemRes.has_value())
            {
                return std::unexpected(frameSemRes.error());
            }
            const TimelineSemaphoreHandle frameSem = frameSemRes.value();

            m_device                 = std::move(device);
            m_frameTimelineSemaphore = frameSem;
            m_currentFrameIndex      = 0u;
            m_frameTimelineValue     = 0u;
            m_frameValues.fill(0u);

            return m_device.get();
        }

        IDevice* VulkanRHI::getDevice() const
        {
            return m_device.get();
        }

        Result<SwapchainHandle> VulkanRHI::createSwapchain(GLFWwindow* window)
        {
            if (!m_device || window == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            VkSurfaceKHR surfaceToTransfer = VK_NULL_HANDLE;
            if (window == m_initialWindow && m_initialSurface != VK_NULL_HANDLE)
            {
                surfaceToTransfer = m_initialSurface;
                m_initialSurface  = VK_NULL_HANDLE;
            }

            VulkanSwapchain swapchain;
            const auto createRes = swapchain.create(m_device.get(), window, surfaceToTransfer);
            if (!createRes.has_value())
            {
                return std::unexpected(createRes.error());
            }

            return m_swapchains.insert(std::move(swapchain));
        }

        Result<void> VulkanRHI::resizeSwapchain(SwapchainHandle swapchain, uint32_t width, uint32_t height)
        {
            VulkanSwapchain* sc = m_swapchains.get(swapchain);
            if (sc == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            return sc->resize(width, height);
        }

        void VulkanRHI::destroySwapchain(SwapchainHandle swapchain)
        {
            auto removed = m_swapchains.remove(swapchain);
            if (removed.has_value())
            {
                removed->destroy();
            }
        }

        Result<FrameSyncInfo> VulkanRHI::beginFrame()
        {
            if (!m_device || !m_frameTimelineSemaphore.isValid())
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            const uint64_t waitValue = m_frameValues[m_currentFrameIndex];
            if (waitValue > 0u)
            {
                if (const auto res = m_device->waitTimelineSemaphore(m_frameTimelineSemaphore, waitValue, UINT64_MAX); !res.has_value())
                {
                    return std::unexpected(res.error());
                }
            }

            m_device->flushDeletionQueue(m_currentFrameIndex);
            m_device->beginFrame(m_currentFrameIndex);

            ++m_frameTimelineValue;
            m_frameValues[m_currentFrameIndex] = m_frameTimelineValue;

            return FrameSyncInfo{
                .frameIndex         = m_currentFrameIndex,
                .frameTimelineValue = m_frameTimelineValue,
                .frameSemaphore     = m_frameTimelineSemaphore,
            };
        }

        Result<TextureHandle, SwapchainStatus> VulkanRHI::acquireNextImage(SwapchainHandle swapchain, uint32_t& outImageIndex)
        {
            VulkanSwapchain* sc = m_swapchains.get(swapchain);
            if (sc == nullptr)
            {
                return std::unexpected(SwapchainStatus::Error);
            }

            const auto acquireRes = sc->acquireNextImage(m_currentFrameIndex);
            if (!acquireRes.has_value())
            {
                return std::unexpected(acquireRes.error());
            }

            outImageIndex = acquireRes.value();
            return sc->getTextureHandle(outImageIndex);
        }

        void VulkanRHI::endFrame()
        {
            m_currentFrameIndex = (m_currentFrameIndex + 1u) % VulkanDevice::MAX_FRAMES_IN_FLIGHT;
        }

        Result<void, SwapchainStatus> VulkanRHI::present(SwapchainHandle swapchain, TimelineSemaphoreHandle /*waitSem*/, uint64_t /*waitVal*/, uint32_t imageIndex)
        {
            VulkanSwapchain* sc = m_swapchains.get(swapchain);
            if (sc == nullptr)
            {
                return std::unexpected(SwapchainStatus::Error);
            }

            return sc->present(imageIndex);
        }

        VulkanSwapchain* VulkanRHI::getVulkanSwapchain(SwapchainHandle handle)
        {
            return m_swapchains.get(handle);
        }

        Result<void> VulkanRHI::createInstance()
        {
            const bool enableValidation = kEnableValidationLayers && checkValidationLayerSupport();

            constexpr VkApplicationInfo appInfo{
                .sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                .pApplicationName   = "Voxel Engine",
                .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
                .pEngineName        = "Voxel Engine",
                .engineVersion      = VK_MAKE_VERSION(1, 0, 0),
                .apiVersion         = VK_API_VERSION_1_3,
            };

            const std::vector<const char*> extensions = getRequiredExtensions();

            VkInstanceCreateInfo createInfo{
                .sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                .pApplicationInfo        = &appInfo,
                .enabledExtensionCount   = static_cast<uint32_t>(extensions.size()),
                .ppEnabledExtensionNames = extensions.data(),
            };

            VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
            if (enableValidation)
            {
                createInfo.enabledLayerCount   = static_cast<uint32_t>(kValidationLayers.size());
                createInfo.ppEnabledLayerNames = kValidationLayers.data();

                populateDebugMessengerCreateInfo(debugCreateInfo);
                createInfo.pNext = &debugCreateInfo;
            }

            if (vkCreateInstance(&createInfo, nullptr, &m_instance) != VK_SUCCESS)
            {
                return std::unexpected(RHIError::InitializationFailed);
            }

            return {};
        }

        Result<void> VulkanRHI::setupDebugMessenger()
        {
            if constexpr (!kEnableValidationLayers)
            {
                return {};
            }

            if (!checkValidationLayerSupport())
            {
                return {};
            }

            VkDebugUtilsMessengerCreateInfoEXT createInfo{};
            populateDebugMessengerCreateInfo(createInfo);

            if (createDebugUtilsMessengerEXT(m_instance, &createInfo, nullptr, &m_debugMessenger) != VK_SUCCESS)
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            return {};
        }

        Result<void> VulkanRHI::enumeratePhysicalDevices()
        {
            uint32_t deviceCount = 0u;
            vkEnumeratePhysicalDevices(m_instance, &deviceCount, nullptr);
            if (deviceCount == 0u)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            m_physicalDevices.resize(deviceCount);
            vkEnumeratePhysicalDevices(m_instance, &deviceCount, m_physicalDevices.data());

            m_adapters.clear();
            m_adapters.reserve(deviceCount);

            for (uint32_t i = 0u; i < deviceCount; ++i)
            {
                const VkPhysicalDevice physDev = m_physicalDevices[i];

                VkPhysicalDeviceProperties props{};
                vkGetPhysicalDeviceProperties(physDev, &props);

                VkPhysicalDeviceMemoryProperties memProps{};
                vkGetPhysicalDeviceMemoryProperties(physDev, &memProps);

                uint64_t dedicatedVram = 0u;
                for (uint32_t h = 0u; h < memProps.memoryHeapCount; ++h)
                {
                    if ((memProps.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u)
                    {
                        dedicatedVram += memProps.memoryHeaps[h].size;
                    }
                }

                m_adapters.push_back(PhysicalAdapterInfo{
                    .name                 = props.deviceName,
                    .vendorId             = props.vendorID,
                    .deviceId             = props.deviceID,
                    .deviceMask           = (i < 32u) ? (1u << i) : 0u,
                    .type                 = toAdapterType(props.deviceType),
                    .dedicatedVideoMemory = dedicatedVram,
                    .adapterIndex         = i,
                });
            }

            return {};
        }

        bool VulkanRHI::checkValidationLayerSupport()
        {
            uint32_t layerCount = 0u;
            vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

            std::vector<VkLayerProperties> availableLayers(layerCount);
            vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());

            for (const char* layerName : kValidationLayers)
            {
                bool found = false;
                for (const auto& layerProperties : availableLayers)
                {
                    if (std::strcmp(layerName, layerProperties.layerName) == 0)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    return false;
                }
            }

            return true;
        }

        std::vector<const char*> VulkanRHI::getRequiredExtensions()
        {
            std::vector<const char*> extensions;

            uint32_t glfwExtensionCount = 0u;
            const char** glfwExtensions = glfwGetRequiredInstanceExtensions(&glfwExtensionCount);
            if (glfwExtensions != nullptr && glfwExtensionCount > 0u)
            {
                extensions.assign(glfwExtensions, glfwExtensions + glfwExtensionCount);
            }

            if constexpr (kEnableValidationLayers)
            {
                if (checkValidationLayerSupport())
                {
                    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                }
            }

            return extensions;
        }

        void VulkanRHI::populateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT& createInfo)
        {
            createInfo = VkDebugUtilsMessengerCreateInfoEXT{
                .sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
                .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
                .messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
                .pfnUserCallback = debugCallback,
            };
        }

        VKAPI_ATTR VkBool32 VKAPI_CALL VulkanRHI::debugCallback(
            VkDebugUtilsMessageSeverityFlagBitsEXT /*messageSeverity*/,
            VkDebugUtilsMessageTypeFlagsEXT /*messageType*/,
            const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
            void* /*pUserData*/)
        {
            if (pCallbackData != nullptr && pCallbackData->pMessage != nullptr)
            {
                std::println(stderr, "RHI Validation: {}", pCallbackData->pMessage);
            }
            return VK_FALSE;
        }
    } // namespace rhi
} // namespace voxl
