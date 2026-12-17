#include "VulkanDevice.h"

#include <array>
#include <cstring>
#include <optional>
#include <print>
#include <set>
#include <vector>

namespace voxl
{
    namespace rhi
    {
        namespace
        {
            VmaMemoryUsage toVmaMemoryUsage(MemoryType type)
            {
                switch (type)
                {
                    case MemoryType::DeviceLocal:
                    {
                        return VMA_MEMORY_USAGE_GPU_ONLY;
                    }
                    case MemoryType::HostVisible:
                    {
                        return VMA_MEMORY_USAGE_CPU_TO_GPU;
                    }
                    case MemoryType::HostReadback:
                    {
                        return VMA_MEMORY_USAGE_GPU_TO_CPU;
                    }
                }
                return VMA_MEMORY_USAGE_GPU_ONLY;
            }

            std::vector<VkExtensionProperties> enumerateDeviceExtensions(VkPhysicalDevice physicalDevice)
            {
                uint32_t count = 0u;
                vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &count, nullptr);
                std::vector<VkExtensionProperties> extensions(count);
                if (count > 0u)
                {
                    vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &count, extensions.data());
                }
                return extensions;
            }

            bool hasDeviceExtension(const std::vector<VkExtensionProperties>& extensions, const char* extensionName)
            {
                for (const auto& ext : extensions)
                {
                    if (std::strcmp(ext.extensionName, extensionName) == 0)
                    {
                        return true;
                    }
                }
                return false;
            }
        } // namespace

        VulkanDevice::~VulkanDevice()
        {
            destroy();
        }

        Result<void> VulkanDevice::initialize(VkInstance instance, VkPhysicalDevice physicalDevice, VkSurfaceKHR surface)
        {
            if (instance == VK_NULL_HANDLE || physicalDevice == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            destroy();

            m_instance       = instance;
            m_physicalDevice = physicalDevice;

            // Query physical device properties & limits
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(m_physicalDevice, &props);
            m_limits.minUniformBufferOffsetAlignment = static_cast<uint32_t>(props.limits.minUniformBufferOffsetAlignment);
            m_limits.minStorageBufferOffsetAlignment = static_cast<uint32_t>(props.limits.minStorageBufferOffsetAlignment);
            m_limits.timestampPeriod                 = props.limits.timestampPeriod;

            // Discover queue families
            uint32_t queueFamilyCount = 0u;
            vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &queueFamilyCount, nullptr);
            std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &queueFamilyCount, queueFamilies.data());

            std::optional<uint32_t> graphicsFamily;
            std::optional<uint32_t> presentFamily;
            std::optional<uint32_t> computeFamily;
            std::optional<uint32_t> transferFamily;

            for (uint32_t i = 0u; i < queueFamilyCount; ++i)
            {
                const VkQueueFlags flags = queueFamilies[i].queueFlags;

                if (!graphicsFamily.has_value() && (flags & VK_QUEUE_GRAPHICS_BIT) != 0u)
                {
                    graphicsFamily = i;
                }

                if (surface != VK_NULL_HANDLE && !presentFamily.has_value())
                {
                    VkBool32 presentSupport = VK_FALSE;
                    vkGetPhysicalDeviceSurfaceSupportKHR(m_physicalDevice, i, surface, &presentSupport);
                    if (presentSupport == VK_TRUE)
                    {
                        presentFamily = i;
                    }
                }

                // Prefer dedicated compute queue
                if (!computeFamily.has_value() && (flags & VK_QUEUE_COMPUTE_BIT) != 0u && (flags & VK_QUEUE_GRAPHICS_BIT) == 0u)
                {
                    computeFamily = i;
                }

                // Prefer dedicated transfer queue
                if (!transferFamily.has_value() && (flags & VK_QUEUE_TRANSFER_BIT) != 0u && (flags & VK_QUEUE_GRAPHICS_BIT) == 0u && (flags & VK_QUEUE_COMPUTE_BIT) == 0u)
                {
                    transferFamily = i;
                }
            }

            if (!graphicsFamily.has_value())
            {
                return std::unexpected(RHIError::NotSupported);
            }

            m_graphicsQueueFamily = graphicsFamily.value();
            m_presentQueueFamily  = presentFamily.value_or(m_graphicsQueueFamily);
            m_computeQueueFamily  = computeFamily.value_or(m_graphicsQueueFamily);
            m_transferQueueFamily = transferFamily.value_or(m_graphicsQueueFamily);

            const std::set<uint32_t> uniqueQueueFamilies = {
                m_graphicsQueueFamily,
                m_presentQueueFamily,
                m_computeQueueFamily,
                m_transferQueueFamily,
            };

            constexpr float queuePriority = 1.0f;
            std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
            queueCreateInfos.reserve(uniqueQueueFamilies.size());
            for (const uint32_t familyIndex : uniqueQueueFamilies)
            {
                queueCreateInfos.push_back(VkDeviceQueueCreateInfo{
                    .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                    .queueFamilyIndex = familyIndex,
                    .queueCount       = 1u,
                    .pQueuePriorities = &queuePriority,
                });
            }

            // Enumerate available device extensions once
            const std::vector<VkExtensionProperties> availableExtensions = enumerateDeviceExtensions(m_physicalDevice);

            constexpr std::array<const char*, 5u> requiredRTExtensions = {
                VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
                VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                VK_KHR_SPIRV_1_4_EXTENSION_NAME,
                VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME,
            };

            bool rtExtensionsSupported = true;
            for (const char* extName : requiredRTExtensions)
            {
                if (!hasDeviceExtension(availableExtensions, extName))
                {
                    rtExtensionsSupported = false;
                    break;
                }
            }

            // Query supported Vulkan 1.2, 1.3, and optional Ray Tracing features
            VkPhysicalDeviceRayTracingPipelineFeaturesKHR supportedRTFeatures{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
            };
            VkPhysicalDeviceAccelerationStructureFeaturesKHR supportedASFeatures{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
                .pNext = &supportedRTFeatures,
            };
            VkPhysicalDeviceVulkan13Features supported13{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                .pNext = rtExtensionsSupported ? static_cast<void*>(&supportedASFeatures) : nullptr,
            };
            VkPhysicalDeviceVulkan12Features supported12{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                .pNext = &supported13,
            };
            VkPhysicalDeviceFeatures2 supportedFeatures{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                .pNext = &supported12,
            };
            vkGetPhysicalDeviceFeatures2(m_physicalDevice, &supportedFeatures);

            if (supported12.timelineSemaphore == VK_FALSE ||
                supported12.bufferDeviceAddress == VK_FALSE ||
                supported13.synchronization2 == VK_FALSE ||
                supported13.dynamicRendering == VK_FALSE)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            m_bindlessSupported =
                supported12.descriptorIndexing == VK_TRUE &&
                supported12.shaderStorageBufferArrayNonUniformIndexing == VK_TRUE &&
                supported12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE &&
                supported12.shaderStorageImageArrayNonUniformIndexing == VK_TRUE &&
                supported12.descriptorBindingStorageBufferUpdateAfterBind == VK_TRUE &&
                supported12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE &&
                supported12.descriptorBindingStorageImageUpdateAfterBind == VK_TRUE &&
                supported12.descriptorBindingPartiallyBound == VK_TRUE &&
                supported12.runtimeDescriptorArray == VK_TRUE;
            m_drawIndirectCountSupported = (supported12.drawIndirectCount == VK_TRUE);

            m_rayTracingSupported =
                rtExtensionsSupported &&
                supported12.bufferDeviceAddress == VK_TRUE &&
                supportedASFeatures.accelerationStructure == VK_TRUE &&
                supportedRTFeatures.rayTracingPipeline == VK_TRUE;

            m_rtProperties       = {};
            m_rtProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
            m_asProperties       = {};
            m_asProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;

            if (m_rayTracingSupported)
            {
                m_rtProperties.pNext = &m_asProperties;
                VkPhysicalDeviceProperties2 props2{
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                    .pNext = &m_rtProperties,
                };
                vkGetPhysicalDeviceProperties2(m_physicalDevice, &props2);
                m_rtProperties.pNext = nullptr;
                m_asProperties.pNext = nullptr;
            }
            else
            {
                std::println("Info: Hardware Ray Tracing not supported on this GPU ({}); continuing without Ray Tracing.",
                             rtExtensionsSupported ? "missing RT features" : "missing RT extensions");
            }

            VkPhysicalDeviceRayTracingPipelineFeaturesKHR enabledRTFeatures{
                .sType              = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
                .rayTracingPipeline = VK_TRUE,
            };
            VkPhysicalDeviceAccelerationStructureFeaturesKHR enabledASFeatures{
                .sType                 = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
                .pNext                 = &enabledRTFeatures,
                .accelerationStructure = VK_TRUE,
            };
            VkPhysicalDeviceVulkan13Features enabled13{
                .sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                .pNext            = m_rayTracingSupported ? static_cast<void*>(&enabledASFeatures) : nullptr,
                .synchronization2 = VK_TRUE,
                .dynamicRendering = VK_TRUE,
            };
            VkPhysicalDeviceVulkan12Features enabled12{};
            enabled12.sType                                         = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
            enabled12.pNext                                         = &enabled13;
            enabled12.drawIndirectCount                             = supported12.drawIndirectCount;
            enabled12.descriptorIndexing                            = supported12.descriptorIndexing;
            enabled12.shaderSampledImageArrayNonUniformIndexing     = supported12.shaderSampledImageArrayNonUniformIndexing;
            enabled12.shaderStorageBufferArrayNonUniformIndexing    = supported12.shaderStorageBufferArrayNonUniformIndexing;
            enabled12.shaderStorageImageArrayNonUniformIndexing     = supported12.shaderStorageImageArrayNonUniformIndexing;
            enabled12.descriptorBindingSampledImageUpdateAfterBind  = supported12.descriptorBindingSampledImageUpdateAfterBind;
            enabled12.descriptorBindingStorageImageUpdateAfterBind  = supported12.descriptorBindingStorageImageUpdateAfterBind;
            enabled12.descriptorBindingStorageBufferUpdateAfterBind = supported12.descriptorBindingStorageBufferUpdateAfterBind;
            enabled12.descriptorBindingPartiallyBound               = supported12.descriptorBindingPartiallyBound;
            enabled12.runtimeDescriptorArray                        = supported12.runtimeDescriptorArray;
            enabled12.timelineSemaphore                             = VK_TRUE;
            enabled12.bufferDeviceAddress                           = VK_TRUE;
            VkPhysicalDeviceFeatures2 enabledFeatures{
                .sType    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                .pNext    = &enabled12,
                .features = {
                    .multiDrawIndirect = supportedFeatures.features.multiDrawIndirect,
                },
            };

            std::vector<const char*> deviceExtensions;
            if (hasDeviceExtension(availableExtensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            {
                deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
            }
            if (m_rayTracingSupported)
            {
                for (const char* extName : requiredRTExtensions)
                {
                    deviceExtensions.push_back(extName);
                }
            }

            const VkDeviceCreateInfo createInfo{
                .sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                .pNext                   = &enabledFeatures,
                .queueCreateInfoCount    = static_cast<uint32_t>(queueCreateInfos.size()),
                .pQueueCreateInfos       = queueCreateInfos.data(),
                .enabledExtensionCount   = static_cast<uint32_t>(deviceExtensions.size()),
                .ppEnabledExtensionNames = deviceExtensions.data(),
                .pEnabledFeatures        = nullptr,
            };

            if (vkCreateDevice(m_physicalDevice, &createInfo, nullptr, &m_device) != VK_SUCCESS)
            {
                return std::unexpected(RHIError::InitializationFailed);
            }

            // Load Buffer Device Address & Ray Tracing KHR function pointers
            m_rtFunctions = {};
            m_rtFunctions.vkGetBufferDeviceAddressKHR =
                reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(vkGetDeviceProcAddr(m_device, "vkGetBufferDeviceAddressKHR"));
            if (m_rtFunctions.vkGetBufferDeviceAddressKHR == nullptr)
            {
                m_rtFunctions.vkGetBufferDeviceAddressKHR =
                    reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(vkGetDeviceProcAddr(m_device, "vkGetBufferDeviceAddress"));
            }
            if (m_rtFunctions.vkGetBufferDeviceAddressKHR == nullptr)
            {
                m_rtFunctions.vkGetBufferDeviceAddressKHR = &vkGetBufferDeviceAddress;
            }

            if (m_rayTracingSupported)
            {
                m_rtFunctions.vkCreateAccelerationStructureKHR =
                    reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(vkGetDeviceProcAddr(m_device, "vkCreateAccelerationStructureKHR"));
                m_rtFunctions.vkDestroyAccelerationStructureKHR =
                    reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(vkGetDeviceProcAddr(m_device, "vkDestroyAccelerationStructureKHR"));
                m_rtFunctions.vkGetAccelerationStructureBuildSizesKHR =
                    reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(vkGetDeviceProcAddr(m_device, "vkGetAccelerationStructureBuildSizesKHR"));
                m_rtFunctions.vkCmdBuildAccelerationStructuresKHR =
                    reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(vkGetDeviceProcAddr(m_device, "vkCmdBuildAccelerationStructuresKHR"));
                m_rtFunctions.vkGetAccelerationStructureDeviceAddressKHR =
                    reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(vkGetDeviceProcAddr(m_device, "vkGetAccelerationStructureDeviceAddressKHR"));
                m_rtFunctions.vkCreateRayTracingPipelinesKHR =
                    reinterpret_cast<PFN_vkCreateRayTracingPipelinesKHR>(vkGetDeviceProcAddr(m_device, "vkCreateRayTracingPipelinesKHR"));
                m_rtFunctions.vkCmdTraceRaysKHR =
                    reinterpret_cast<PFN_vkCmdTraceRaysKHR>(vkGetDeviceProcAddr(m_device, "vkCmdTraceRaysKHR"));
                m_rtFunctions.vkGetRayTracingShaderGroupHandlesKHR =
                    reinterpret_cast<PFN_vkGetRayTracingShaderGroupHandlesKHR>(vkGetDeviceProcAddr(m_device, "vkGetRayTracingShaderGroupHandlesKHR"));

                const bool allRTFunctionsLoaded =
                    m_rtFunctions.vkGetBufferDeviceAddressKHR != nullptr &&
                    m_rtFunctions.vkCreateAccelerationStructureKHR != nullptr &&
                    m_rtFunctions.vkDestroyAccelerationStructureKHR != nullptr &&
                    m_rtFunctions.vkGetAccelerationStructureBuildSizesKHR != nullptr &&
                    m_rtFunctions.vkCmdBuildAccelerationStructuresKHR != nullptr &&
                    m_rtFunctions.vkGetAccelerationStructureDeviceAddressKHR != nullptr &&
                    m_rtFunctions.vkCreateRayTracingPipelinesKHR != nullptr &&
                    m_rtFunctions.vkCmdTraceRaysKHR != nullptr &&
                    m_rtFunctions.vkGetRayTracingShaderGroupHandlesKHR != nullptr;

                if (!allRTFunctionsLoaded)
                {
                    std::println("Warning: Failed to load one or more Vulkan Ray Tracing KHR function pointers; disabling Ray Tracing.");
                    m_rayTracingSupported = false;
                }
                else
                {
                    std::println("Info: Vulkan Hardware Ray Tracing enabled (maxRayRecursionDepth: {}, minScratchAlignment: {}).",
                                 m_rtProperties.maxRayRecursionDepth,
                                 m_asProperties.minAccelerationStructureScratchOffsetAlignment);
                }
            }

            vkGetDeviceQueue(m_device, m_graphicsQueueFamily, 0u, &m_graphicsQueue);
            vkGetDeviceQueue(m_device, m_presentQueueFamily, 0u, &m_presentQueue);
            vkGetDeviceQueue(m_device, m_computeQueueFamily, 0u, &m_computeQueue);
            vkGetDeviceQueue(m_device, m_transferQueueFamily, 0u, &m_transferQueue);

            const VmaAllocatorCreateInfo allocatorInfo{
                .flags            = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT,
                .physicalDevice   = m_physicalDevice,
                .device           = m_device,
                .instance         = m_instance,
                .vulkanApiVersion = VK_API_VERSION_1_3,
            };

            if (vmaCreateAllocator(&allocatorInfo, &m_allocator) != VK_SUCCESS)
            {
                vkDestroyDevice(m_device, nullptr);
                m_device = VK_NULL_HANDLE;
                return std::unexpected(RHIError::InitializationFailed);
            }

            return {};
        }

        void VulkanDevice::destroy()
        {
            if (m_device != VK_NULL_HANDLE)
            {
                vkDeviceWaitIdle(m_device);
            }

            // Flush all deferred deletions
            {
                std::scoped_lock lock(m_deletionMutex);
                for (auto& queue : m_deletionQueues)
                {
                    queue.flush();
                }
            }

            // Destroy all thread-local command pools
            {
                std::scoped_lock lock(m_threadPoolsMutex);
                if (m_device != VK_NULL_HANDLE)
                {
                    for (auto& [threadId, entry] : m_threadPools)
                    {
                        for (auto& framePools : entry->frames)
                        {
                            for (auto& queuePool : framePools.queues)
                            {
                                queuePool.cmdLists.clear();
                                queuePool.buffers.clear();
                                if (queuePool.pool != VK_NULL_HANDLE)
                                {
                                    vkDestroyCommandPool(m_device, queuePool.pool, nullptr);
                                    queuePool.pool = VK_NULL_HANDLE;
                                }
                            }
                        }
                    }
                }
                m_threadPools.clear();
            }

            m_bindlessHeap.destroy();
            m_bindlessSupported          = false;
            m_drawIndirectCountSupported = false;

            m_accelerationStructures.clear();
            m_timelineSemaphores.clear();
            m_textures.clear();
            m_buffers.clear();
            m_memoryHeaps.clear();

            m_rtFunctions         = {};
            m_rtProperties        = {};
            m_asProperties        = {};
            m_rayTracingSupported = false;

            if (m_allocator != VK_NULL_HANDLE)
            {
                vmaDestroyAllocator(m_allocator);
                m_allocator = VK_NULL_HANDLE;
            }

            if (m_device != VK_NULL_HANDLE)
            {
                vkDestroyDevice(m_device, nullptr);
                m_device = VK_NULL_HANDLE;
            }

            m_graphicsQueue  = VK_NULL_HANDLE;
            m_presentQueue   = VK_NULL_HANDLE;
            m_computeQueue   = VK_NULL_HANDLE;
            m_transferQueue  = VK_NULL_HANDLE;
            m_physicalDevice = VK_NULL_HANDLE;
            m_instance       = VK_NULL_HANDLE;
        }

        DeviceLimits VulkanDevice::getDeviceLimits() const
        {
            return m_limits;
        }

        Result<MemoryHeapHandle> VulkanDevice::allocateMemoryHeap(const MemoryHeapDesc& desc)
        {
            MemoryHeap heap;
            if (const auto res = heap.initialize(m_allocator, m_device, desc); !res.has_value())
            {
                return std::unexpected(res.error());
            }
            return m_memoryHeaps.insert(std::move(heap));
        }

        void VulkanDevice::freeMemoryHeap(MemoryHeapHandle handle)
        {
            auto removed = m_memoryHeaps.remove(handle);
            if (!removed.has_value())
            {
                return;
            }

            enqueueDeletion([heap = std::move(*removed)]() mutable
                            { heap.destroy(); });
        }

        void* VulkanDevice::mapHeap(MemoryHeapHandle handle)
        {
            if (MemoryHeap* heap = m_memoryHeaps.get(handle))
            {
                return heap->map();
            }
            return nullptr;
        }

        void VulkanDevice::unmapHeap(MemoryHeapHandle handle)
        {
            if (MemoryHeap* heap = m_memoryHeaps.get(handle))
            {
                heap->unmap();
            }
        }

        Result<BufferHandle> VulkanDevice::createPlacedBuffer(const BufferDesc& desc, MemoryHeapHandle heapHandle, uint64_t offset)
        {
            MemoryHeap* heap = m_memoryHeaps.get(heapHandle);
            if (heap == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            const VkBufferCreateInfo bufferInfo{
                .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size        = desc.size,
                .usage       = desc.usage,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };

            VkBuffer vkBuffer = VK_NULL_HANDLE;
            if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &vkBuffer) != VK_SUCCESS)
            {
                return std::unexpected(RHIError::OutOfMemory);
            }

            const auto bindRes = heap->bindBufferAtOffset(vkBuffer, offset);
            if (!bindRes.has_value())
            {
                vkDestroyBuffer(m_device, vkBuffer, nullptr);
                return std::unexpected(bindRes.error());
            }

            VulkanBufferResource res{
                .buffer     = vkBuffer,
                .allocation = VK_NULL_HANDLE,
                .size       = desc.size,
                .mappedData = nullptr,
                .isPlaced   = true,
            };

            return m_buffers.insert(std::move(res));
        }

        Result<TextureHandle> VulkanDevice::createPlacedTexture(const TextureDesc& desc, MemoryHeapHandle heapHandle, uint64_t offset)
        {
            MemoryHeap* heap = m_memoryHeaps.get(heapHandle);
            if (heap == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            const VkImageCreateInfo imageInfo{
                .sType     = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                .imageType = VK_IMAGE_TYPE_2D,
                .format    = desc.format,
                .extent    = {
                    .width  = desc.width,
                    .height = desc.height,
                    .depth  = 1u,
                },
                .mipLevels     = desc.mipLevels,
                .arrayLayers   = 1u,
                .samples       = VK_SAMPLE_COUNT_1_BIT,
                .tiling        = VK_IMAGE_TILING_OPTIMAL,
                .usage         = desc.usage,
                .sharingMode   = VK_SHARING_MODE_EXCLUSIVE,
                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            };

            VkImage vkImage = VK_NULL_HANDLE;
            if (vkCreateImage(m_device, &imageInfo, nullptr, &vkImage) != VK_SUCCESS)
            {
                return std::unexpected(RHIError::OutOfMemory);
            }

            const auto bindRes = heap->bindImageAtOffset(vkImage, offset);
            if (!bindRes.has_value())
            {
                vkDestroyImage(m_device, vkImage, nullptr);
                return std::unexpected(bindRes.error());
            }

            const VkImageViewCreateInfo viewInfo{
                .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image            = vkImage,
                .viewType         = VK_IMAGE_VIEW_TYPE_2D,
                .format           = desc.format,
                .subresourceRange = {
                    .aspectMask     = desc.aspectMask,
                    .baseMipLevel   = 0u,
                    .levelCount     = desc.mipLevels,
                    .baseArrayLayer = 0u,
                    .layerCount     = 1u,
                },
            };

            VkImageView vkView = VK_NULL_HANDLE;
            if (vkCreateImageView(m_device, &viewInfo, nullptr, &vkView) != VK_SUCCESS)
            {
                vkDestroyImage(m_device, vkImage, nullptr);
                return std::unexpected(RHIError::InitializationFailed);
            }

            VulkanTextureResource res{
                .image      = vkImage,
                .imageView  = vkView,
                .allocation = VK_NULL_HANDLE,
                .format     = desc.format,
                .width      = desc.width,
                .height     = desc.height,
                .aspectMask = desc.aspectMask,
                .isPlaced   = true,
                .isExternal = false,
            };

            return m_textures.insert(std::move(res));
        }

        Result<BufferHandle> VulkanDevice::createBuffer(const BufferDesc& desc)
        {
            const VkBufferCreateInfo bufferInfo{
                .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size        = desc.size,
                .usage       = desc.usage,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };

            VmaAllocationCreateInfo allocCreateInfo{
                .usage = toVmaMemoryUsage(desc.memoryType),
            };
            if (desc.mapped && desc.memoryType != MemoryType::DeviceLocal)
            {
                allocCreateInfo.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
            }

            VkBuffer vkBuffer        = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            VmaAllocationInfo allocInfo{};

            if (vmaCreateBuffer(m_allocator, &bufferInfo, &allocCreateInfo, &vkBuffer, &allocation, &allocInfo) != VK_SUCCESS)
            {
                return std::unexpected(RHIError::OutOfMemory);
            }

            VulkanBufferResource res{
                .buffer     = vkBuffer,
                .allocation = allocation,
                .size       = desc.size,
                .mappedData = allocInfo.pMappedData,
                .isPlaced   = false,
            };

            return m_buffers.insert(std::move(res));
        }

        void VulkanDevice::destroyBuffer(BufferHandle handle)
        {
            auto removed = m_buffers.remove(handle);
            if (!removed.has_value())
            {
                return;
            }

            const VkDevice device          = m_device;
            const VmaAllocator allocator   = m_allocator;
            const VulkanBufferResource res = *removed;

            enqueueDeletion([device, allocator, res]()
                            {
                if (res.buffer == VK_NULL_HANDLE)
                {
                    return;
                }
                if (res.isPlaced)
                {
                    vkDestroyBuffer(device, res.buffer, nullptr);
                }
                else
                {
                    vmaDestroyBuffer(allocator, res.buffer, res.allocation);
                } });
        }

        Result<TextureHandle> VulkanDevice::createTexture(const TextureDesc& desc)
        {
            const VkImageCreateInfo imageInfo{
                .sType     = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                .imageType = VK_IMAGE_TYPE_2D,
                .format    = desc.format,
                .extent    = {
                    .width  = desc.width,
                    .height = desc.height,
                    .depth  = 1u,
                },
                .mipLevels     = desc.mipLevels,
                .arrayLayers   = 1u,
                .samples       = VK_SAMPLE_COUNT_1_BIT,
                .tiling        = VK_IMAGE_TILING_OPTIMAL,
                .usage         = desc.usage,
                .sharingMode   = VK_SHARING_MODE_EXCLUSIVE,
                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            };

            constexpr VmaAllocationCreateInfo allocCreateInfo{
                .usage = VMA_MEMORY_USAGE_GPU_ONLY,
            };

            VkImage vkImage          = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            if (vmaCreateImage(m_allocator, &imageInfo, &allocCreateInfo, &vkImage, &allocation, nullptr) != VK_SUCCESS)
            {
                return std::unexpected(RHIError::OutOfMemory);
            }

            const VkImageViewCreateInfo viewInfo{
                .sType            = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image            = vkImage,
                .viewType         = VK_IMAGE_VIEW_TYPE_2D,
                .format           = desc.format,
                .subresourceRange = {
                    .aspectMask     = desc.aspectMask,
                    .baseMipLevel   = 0u,
                    .levelCount     = desc.mipLevels,
                    .baseArrayLayer = 0u,
                    .layerCount     = 1u,
                },
            };

            VkImageView vkView = VK_NULL_HANDLE;
            if (vkCreateImageView(m_device, &viewInfo, nullptr, &vkView) != VK_SUCCESS)
            {
                vmaDestroyImage(m_allocator, vkImage, allocation);
                return std::unexpected(RHIError::InitializationFailed);
            }

            VulkanTextureResource res{
                .image      = vkImage,
                .imageView  = vkView,
                .allocation = allocation,
                .format     = desc.format,
                .width      = desc.width,
                .height     = desc.height,
                .aspectMask = desc.aspectMask,
                .isPlaced   = false,
                .isExternal = false,
            };

            return m_textures.insert(std::move(res));
        }

        void VulkanDevice::destroyTexture(TextureHandle handle)
        {
            auto removed = m_textures.remove(handle);
            if (!removed.has_value() || removed->isExternal)
            {
                return;
            }

            const VkDevice device           = m_device;
            const VmaAllocator allocator    = m_allocator;
            const VulkanTextureResource res = *removed;

            enqueueDeletion([device, allocator, res]()
                            {
                if (res.imageView != VK_NULL_HANDLE)
                {
                    vkDestroyImageView(device, res.imageView, nullptr);
                }
                if (res.image != VK_NULL_HANDLE)
                {
                    if (res.isPlaced)
                    {
                        vkDestroyImage(device, res.image, nullptr);
                    }
                    else
                    {
                        vmaDestroyImage(allocator, res.image, res.allocation);
                    }
                } });
        }

        Result<TimelineSemaphoreHandle> VulkanDevice::createTimelineSemaphore(uint64_t initialValue)
        {
            VulkanTimelineSemaphore sem;
            if (const auto res = sem.create(m_device, initialValue); !res.has_value())
            {
                return std::unexpected(res.error());
            }
            return m_timelineSemaphores.insert(std::move(sem));
        }

        void VulkanDevice::destroyTimelineSemaphore(TimelineSemaphoreHandle handle)
        {
            auto removed = m_timelineSemaphores.remove(handle);
            if (!removed.has_value())
            {
                return;
            }

            enqueueDeletion([sem = std::move(*removed)]() mutable
                            { sem.destroy(); });
        }

        Result<void> VulkanDevice::waitTimelineSemaphore(TimelineSemaphoreHandle handle, uint64_t value, uint64_t timeoutNs)
        {
            const VulkanTimelineSemaphore* sem = m_timelineSemaphores.get(handle);
            if (sem == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            return sem->wait(value, timeoutNs);
        }

        Result<void> VulkanDevice::signalTimelineSemaphore(TimelineSemaphoreHandle handle, uint64_t value)
        {
            const VulkanTimelineSemaphore* sem = m_timelineSemaphores.get(handle);
            if (sem == nullptr)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            return sem->signal(value);
        }

        IGraphicsCommandList* VulkanDevice::getGraphicsCommandList()
        {
            return allocateCommandList(QueueType::Graphics);
        }

        IComputeCommandList* VulkanDevice::getComputeCommandList()
        {
            return allocateCommandList(QueueType::Compute);
        }

        ITransferCommandList* VulkanDevice::getTransferCommandList()
        {
            return allocateCommandList(QueueType::Transfer);
        }

        IRayTracingCommandList* VulkanDevice::getRayTracingCommandList()
        {
            return allocateCommandList(QueueType::Compute);
        }

        Result<void> VulkanDevice::submitCommandLists(QueueType queueType,
                                                      std::span<ICommandList* const> cmdLists,
                                                      TimelineSemaphoreHandle waitSem,
                                                      uint64_t waitVal,
                                                      TimelineSemaphoreHandle signalSem,
                                                      uint64_t signalVal,
                                                      VkSemaphore binaryWaitSem,
                                                      VkSemaphore binarySignalSem)
        {
            const VkQueue queue = getVkQueue(queueType);
            if (queue == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            std::vector<VkCommandBufferSubmitInfo> cmdInfos;
            cmdInfos.reserve(cmdLists.size());
            for (ICommandList* cmd : cmdLists)
            {
                const auto* vkCmd = dynamic_cast<VulkanCommandList*>(cmd);
                if (vkCmd == nullptr || vkCmd->getVkCommandBuffer() == VK_NULL_HANDLE)
                {
                    return std::unexpected(RHIError::InvalidHandle);
                }

                cmdInfos.push_back(VkCommandBufferSubmitInfo{
                    .sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                    .commandBuffer = vkCmd->getVkCommandBuffer(),
                });
            }

            std::vector<VkSemaphoreSubmitInfo> waitInfos;
            if (waitSem.isValid())
            {
                const VulkanTimelineSemaphore* sem = m_timelineSemaphores.get(waitSem);
                if (sem == nullptr)
                {
                    return std::unexpected(RHIError::InvalidHandle);
                }
                waitInfos.push_back(VkSemaphoreSubmitInfo{
                    .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                    .semaphore = sem->getHandle(),
                    .value     = waitVal,
                    .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                });
            }
            if (binaryWaitSem != VK_NULL_HANDLE)
            {
                waitInfos.push_back(VkSemaphoreSubmitInfo{
                    .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                    .semaphore = binaryWaitSem,
                    .value     = 0u,
                    .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                });
            }

            std::vector<VkSemaphoreSubmitInfo> signalInfos;
            if (signalSem.isValid())
            {
                const VulkanTimelineSemaphore* sem = m_timelineSemaphores.get(signalSem);
                if (sem == nullptr)
                {
                    return std::unexpected(RHIError::InvalidHandle);
                }
                signalInfos.push_back(VkSemaphoreSubmitInfo{
                    .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                    .semaphore = sem->getHandle(),
                    .value     = signalVal,
                    .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                });
            }
            if (binarySignalSem != VK_NULL_HANDLE)
            {
                signalInfos.push_back(VkSemaphoreSubmitInfo{
                    .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                    .semaphore = binarySignalSem,
                    .value     = 0u,
                    .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                });
            }

            const VkSubmitInfo2 submitInfo{
                .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                .waitSemaphoreInfoCount   = static_cast<uint32_t>(waitInfos.size()),
                .pWaitSemaphoreInfos      = waitInfos.data(),
                .commandBufferInfoCount   = static_cast<uint32_t>(cmdInfos.size()),
                .pCommandBufferInfos      = cmdInfos.data(),
                .signalSemaphoreInfoCount = static_cast<uint32_t>(signalInfos.size()),
                .pSignalSemaphoreInfos    = signalInfos.data(),
            };

            const VkResult result = vkQueueSubmit2(queue, 1u, &submitInfo, VK_NULL_HANDLE);
            if (result == VK_ERROR_DEVICE_LOST)
            {
                return std::unexpected(RHIError::DeviceLost);
            }
            if (result != VK_SUCCESS)
            {
                return std::unexpected(RHIError::UnknownError);
            }

            return {};
        }

        void VulkanDevice::beginFrame(uint32_t frameIndex)
        {
            m_currentFrameIndex = frameIndex % MAX_FRAMES_IN_FLIGHT;

            std::scoped_lock lock(m_threadPoolsMutex);
            for (auto& [threadId, entry] : m_threadPools)
            {
                auto& framePools = entry->frames[m_currentFrameIndex];
                for (auto& queuePool : framePools.queues)
                {
                    if (queuePool.pool != VK_NULL_HANDLE)
                    {
                        vkResetCommandPool(m_device, queuePool.pool, 0u);
                    }
                    queuePool.nextIndex = 0u;
                }
            }
        }

        void VulkanDevice::flushDeletionQueue(uint32_t frameIndex)
        {
            const uint32_t slot = frameIndex % MAX_FRAMES_IN_FLIGHT;
            std::scoped_lock lock(m_deletionMutex);
            m_deletionQueues[slot].flush();
        }

        void VulkanDevice::waitIdle()
        {
            if (m_device != VK_NULL_HANDLE)
            {
                vkDeviceWaitIdle(m_device);
            }
        }

        Result<void> VulkanDevice::initGlobalBindlessHeap()
        {
            return initGlobalBindlessHeap(BindlessHeapConfig{});
        }

        Result<void> VulkanDevice::initGlobalBindlessHeap(const BindlessHeapConfig& config)
        {
            if (m_device == VK_NULL_HANDLE || m_physicalDevice == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }
            if (!m_bindlessSupported)
            {
                return std::unexpected(RHIError::NotSupported);
            }
            return m_bindlessHeap.initialize(m_physicalDevice, m_device, config);
        }

        TextureHandle VulkanDevice::registerExternalTexture(VkImage image, VkImageView imageView, VkFormat format, uint32_t width, uint32_t height)
        {
            VulkanTextureResource res{
                .image      = image,
                .imageView  = imageView,
                .allocation = VK_NULL_HANDLE,
                .format     = format,
                .width      = width,
                .height     = height,
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .isPlaced   = false,
                .isExternal = true,
            };
            return m_textures.insert(std::move(res));
        }

        void VulkanDevice::unregisterExternalTexture(TextureHandle handle)
        {
            (void)m_textures.remove(handle);
        }

        uint32_t VulkanDevice::getQueueFamilyIndex(QueueType queueType) const
        {
            switch (queueType)
            {
                case QueueType::Graphics:
                {
                    return m_graphicsQueueFamily;
                }
                case QueueType::Compute:
                {
                    return m_computeQueueFamily;
                }
                case QueueType::Transfer:
                {
                    return m_transferQueueFamily;
                }
            }
            return m_graphicsQueueFamily;
        }

        VkBuffer VulkanDevice::getVkBuffer(BufferHandle handle) const
        {
            if (const VulkanBufferResource* res = m_buffers.get(handle))
            {
                return res->buffer;
            }
            return VK_NULL_HANDLE;
        }

        VkImage VulkanDevice::getVkImage(TextureHandle handle) const
        {
            if (const VulkanTextureResource* res = m_textures.get(handle))
            {
                return res->image;
            }
            return VK_NULL_HANDLE;
        }

        VkImageView VulkanDevice::getVkImageView(TextureHandle handle) const
        {
            if (const VulkanTextureResource* res = m_textures.get(handle))
            {
                return res->imageView;
            }
            return VK_NULL_HANDLE;
        }

        VkImageAspectFlags VulkanDevice::getTextureAspectMask(TextureHandle handle) const
        {
            if (const VulkanTextureResource* res = m_textures.get(handle))
            {
                return res->aspectMask;
            }
            return VK_IMAGE_ASPECT_COLOR_BIT;
        }

        void* VulkanDevice::getMappedBufferData(BufferHandle handle) const
        {
            if (const VulkanBufferResource* res = m_buffers.get(handle))
            {
                return res->mappedData;
            }
            return nullptr;
        }

        VulkanTimelineSemaphore* VulkanDevice::getTimelineSemaphore(TimelineSemaphoreHandle handle)
        {
            return m_timelineSemaphores.get(handle);
        }

        VkDeviceAddress VulkanDevice::getBufferDeviceAddress(BufferHandle handle) const
        {
            if (m_device == VK_NULL_HANDLE)
            {
                return 0u;
            }

            const VulkanBufferResource* res = m_buffers.get(handle);
            if (res == nullptr || res->buffer == VK_NULL_HANDLE)
            {
                return 0u;
            }

            const VkBufferDeviceAddressInfo addressInfo{
                .sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                .buffer = res->buffer,
            };

            if (m_rtFunctions.vkGetBufferDeviceAddressKHR != nullptr)
            {
                return m_rtFunctions.vkGetBufferDeviceAddressKHR(m_device, &addressInfo);
            }
            return vkGetBufferDeviceAddress(m_device, &addressInfo);
        }

        Result<AccelerationStructureHandle> VulkanDevice::createAccelerationStructure(VkAccelerationStructureTypeKHR type, uint64_t size, const char* debugName)
        {
            (void)debugName;

            if (!m_rayTracingSupported ||
                m_rtFunctions.vkCreateAccelerationStructureKHR == nullptr ||
                m_rtFunctions.vkGetAccelerationStructureDeviceAddressKHR == nullptr)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            if (m_device == VK_NULL_HANDLE || m_allocator == VK_NULL_HANDLE || size == 0u)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            const VkBufferCreateInfo bufferInfo{
                .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                .size        = size,
                .usage       = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            };

            constexpr VmaAllocationCreateInfo allocCreateInfo{
                .usage = VMA_MEMORY_USAGE_GPU_ONLY,
            };

            VkBuffer backingBuffer   = VK_NULL_HANDLE;
            VmaAllocation allocation = VK_NULL_HANDLE;
            if (vmaCreateBuffer(m_allocator, &bufferInfo, &allocCreateInfo, &backingBuffer, &allocation, nullptr) != VK_SUCCESS)
            {
                return std::unexpected(RHIError::OutOfMemory);
            }

            const VkAccelerationStructureCreateInfoKHR createInfo{
                .sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                .buffer = backingBuffer,
                .offset = 0u,
                .size   = size,
                .type   = type,
            };

            VkAccelerationStructureKHR vkAS = VK_NULL_HANDLE;
            if (m_rtFunctions.vkCreateAccelerationStructureKHR(m_device, &createInfo, nullptr, &vkAS) != VK_SUCCESS)
            {
                vmaDestroyBuffer(m_allocator, backingBuffer, allocation);
                return std::unexpected(RHIError::InitializationFailed);
            }

            const VkAccelerationStructureDeviceAddressInfoKHR addressInfo{
                .sType                 = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
                .accelerationStructure = vkAS,
            };
            const VkDeviceAddress deviceAddress = m_rtFunctions.vkGetAccelerationStructureDeviceAddressKHR(m_device, &addressInfo);

            VulkanAccelerationStructureResource res{
                .handle        = vkAS,
                .backingBuffer = backingBuffer,
                .allocation    = allocation,
                .deviceAddress = deviceAddress,
                .size          = size,
                .type          = type,
            };

            return m_accelerationStructures.insert(std::move(res));
        }

        void VulkanDevice::destroyAccelerationStructure(AccelerationStructureHandle handle)
        {
            auto removed = m_accelerationStructures.remove(handle);
            if (!removed.has_value())
            {
                return;
            }

            const VkDevice device                                 = m_device;
            const VmaAllocator allocator                          = m_allocator;
            const PFN_vkDestroyAccelerationStructureKHR destroyFn = m_rtFunctions.vkDestroyAccelerationStructureKHR;
            const VulkanAccelerationStructureResource res         = *removed;

            enqueueDeletion([device, allocator, destroyFn, res]()
                            {
                if (res.handle != VK_NULL_HANDLE && destroyFn != nullptr)
                {
                    destroyFn(device, res.handle, nullptr);
                }
                if (res.backingBuffer != VK_NULL_HANDLE)
                {
                    vmaDestroyBuffer(allocator, res.backingBuffer, res.allocation);
                } });
        }

        VkDeviceAddress VulkanDevice::getAccelerationStructureDeviceAddress(AccelerationStructureHandle handle) const
        {
            if (const VulkanAccelerationStructureResource* res = m_accelerationStructures.get(handle))
            {
                return res->deviceAddress;
            }
            return 0u;
        }

        VkAccelerationStructureKHR VulkanDevice::getVkAccelerationStructure(AccelerationStructureHandle handle) const
        {
            if (const VulkanAccelerationStructureResource* res = m_accelerationStructures.get(handle))
            {
                return res->handle;
            }
            return VK_NULL_HANDLE;
        }

        VulkanCommandList* VulkanDevice::allocateCommandList(QueueType queueType)
        {
            ThreadPoolEntry* entry = nullptr;
            {
                const std::thread::id tid = std::this_thread::get_id();
                std::scoped_lock lock(m_threadPoolsMutex);
                auto& ptr = m_threadPools[tid];
                if (!ptr)
                {
                    ptr = std::make_unique<ThreadPoolEntry>();
                }
                entry = ptr.get();
            }

            const auto queueIdx       = static_cast<size_t>(queueType);
            QueuePoolState& poolState = entry->frames[m_currentFrameIndex].queues[queueIdx];

            if (poolState.pool == VK_NULL_HANDLE)
            {
                const VkCommandPoolCreateInfo poolInfo{
                    .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                    .flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
                    .queueFamilyIndex = getQueueFamilyIndex(queueType),
                };

                if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &poolState.pool) != VK_SUCCESS)
                {
                    return nullptr;
                }
            }

            if (poolState.nextIndex >= poolState.buffers.size())
            {
                VkCommandBuffer newCmdBuffer = VK_NULL_HANDLE;
                const VkCommandBufferAllocateInfo allocInfo{
                    .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                    .commandPool        = poolState.pool,
                    .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                    .commandBufferCount = 1u,
                };

                if (vkAllocateCommandBuffers(m_device, &allocInfo, &newCmdBuffer) != VK_SUCCESS)
                {
                    return nullptr;
                }

                poolState.buffers.push_back(newCmdBuffer);
                poolState.cmdLists.push_back(std::make_unique<VulkanCommandList>(this, newCmdBuffer, queueType));
            }

            VulkanCommandList* cmdList = poolState.cmdLists[poolState.nextIndex].get();
            cmdList->reset(poolState.buffers[poolState.nextIndex], queueType);
            ++poolState.nextIndex;
            return cmdList;
        }

        VkQueue VulkanDevice::getVkQueue(QueueType queueType) const
        {
            switch (queueType)
            {
                case QueueType::Graphics:
                {
                    return m_graphicsQueue;
                }
                case QueueType::Compute:
                {
                    return m_computeQueue;
                }
                case QueueType::Transfer:
                {
                    return m_transferQueue;
                }
            }
            return m_graphicsQueue;
        }

        void VulkanDevice::enqueueDeletion(std::move_only_function<void()>&& func)
        {
            std::scoped_lock lock(m_deletionMutex);
            m_deletionQueues[m_currentFrameIndex].push(std::move(func));
        }
    } // namespace rhi
} // namespace voxl
