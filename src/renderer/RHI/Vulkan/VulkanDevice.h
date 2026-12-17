#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <unordered_map>
#include <vector>

#include <vma/vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include "../IDevice.h"
#include "../MemoryHeap.h"
#include "../ResourcePool.h"
#include "VulkanBindless.h"
#include "VulkanCommandList.h"
#include "VulkanSync.h"

namespace voxl
{
    namespace rhi
    {
        struct VulkanRTFunctions
        {
            PFN_vkGetBufferDeviceAddressKHR vkGetBufferDeviceAddressKHR                               = nullptr;
            PFN_vkCreateAccelerationStructureKHR vkCreateAccelerationStructureKHR                     = nullptr;
            PFN_vkDestroyAccelerationStructureKHR vkDestroyAccelerationStructureKHR                   = nullptr;
            PFN_vkGetAccelerationStructureBuildSizesKHR vkGetAccelerationStructureBuildSizesKHR       = nullptr;
            PFN_vkCmdBuildAccelerationStructuresKHR vkCmdBuildAccelerationStructuresKHR               = nullptr;
            PFN_vkGetAccelerationStructureDeviceAddressKHR vkGetAccelerationStructureDeviceAddressKHR = nullptr;
            PFN_vkCreateRayTracingPipelinesKHR vkCreateRayTracingPipelinesKHR                         = nullptr;
            PFN_vkCmdTraceRaysKHR vkCmdTraceRaysKHR                                                   = nullptr;
            PFN_vkGetRayTracingShaderGroupHandlesKHR vkGetRayTracingShaderGroupHandlesKHR             = nullptr;
        };

        class VulkanDevice final : public IDevice
        {
        public:
            static constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2u;

            VulkanDevice() = default;
            ~VulkanDevice() override;

            VulkanDevice(const VulkanDevice&)            = delete;
            VulkanDevice& operator=(const VulkanDevice&) = delete;

            [[nodiscard]] Result<void> initialize(VkInstance instance, VkPhysicalDevice physicalDevice, VkSurfaceKHR surface = VK_NULL_HANDLE);
            void destroy();

            // IDevice
            [[nodiscard]] DeviceLimits getDeviceLimits() const override;

            [[nodiscard]] Result<MemoryHeapHandle> allocateMemoryHeap(const MemoryHeapDesc& desc) override;
            void freeMemoryHeap(MemoryHeapHandle handle) override;
            [[nodiscard]] void* mapHeap(MemoryHeapHandle handle) override;
            void unmapHeap(MemoryHeapHandle handle) override;
            [[nodiscard]] Result<BufferHandle> createPlacedBuffer(const BufferDesc& desc, MemoryHeapHandle heap, uint64_t offset) override;
            [[nodiscard]] Result<TextureHandle> createPlacedTexture(const TextureDesc& desc, MemoryHeapHandle heap, uint64_t offset) override;
            [[nodiscard]] Result<BufferHandle> createBuffer(const BufferDesc& desc) override;
            void destroyBuffer(BufferHandle handle) override;
            [[nodiscard]] Result<TextureHandle> createTexture(const TextureDesc& desc) override;
            void destroyTexture(TextureHandle handle) override;

            [[nodiscard]] Result<TimelineSemaphoreHandle> createTimelineSemaphore(uint64_t initialValue = 0u) override;
            void destroyTimelineSemaphore(TimelineSemaphoreHandle handle) override;
            [[nodiscard]] Result<void> waitTimelineSemaphore(TimelineSemaphoreHandle handle, uint64_t value, uint64_t timeoutNs = UINT64_MAX) override;
            [[nodiscard]] Result<void> signalTimelineSemaphore(TimelineSemaphoreHandle handle, uint64_t value) override;

            [[nodiscard]] IGraphicsCommandList* getGraphicsCommandList() override;
            [[nodiscard]] IComputeCommandList* getComputeCommandList() override;
            [[nodiscard]] ITransferCommandList* getTransferCommandList() override;
            [[nodiscard]] IRayTracingCommandList* getRayTracingCommandList() override;

            [[nodiscard]] Result<void> submitCommandLists(QueueType queueType,
                                                          std::span<ICommandList* const> cmdLists,
                                                          TimelineSemaphoreHandle waitSem   = {},
                                                          uint64_t waitVal                  = 0u,
                                                          TimelineSemaphoreHandle signalSem = {},
                                                          uint64_t signalVal                = 0u,
                                                          VkSemaphore binaryWaitSem         = VK_NULL_HANDLE,
                                                          VkSemaphore binarySignalSem       = VK_NULL_HANDLE) override;

            void beginFrame(uint32_t frameIndex) override;
            void flushDeletionQueue(uint32_t frameIndex) override;
            void waitIdle() override;

            [[nodiscard]] Result<void> initGlobalBindlessHeap() override;
            [[nodiscard]] Result<void> initGlobalBindlessHeap(const BindlessHeapConfig& config);
            [[nodiscard]] VulkanBindless* getBindlessHeap() { return m_bindlessHeap.isInitialized() ? &m_bindlessHeap : nullptr; }
            [[nodiscard]] const VulkanBindless* getBindlessHeap() const { return m_bindlessHeap.isInitialized() ? &m_bindlessHeap : nullptr; }
            [[nodiscard]] bool isBindlessSupported() const { return m_bindlessSupported; }
            [[nodiscard]] bool isDrawIndirectCountSupported() const { return m_drawIndirectCountSupported; }

            // Ray Tracing & Acceleration Structures
            [[nodiscard]] bool isRayTracingSupported() const override { return m_rayTracingSupported; }
            [[nodiscard]] const VulkanRTFunctions& getRTFunctions() const { return m_rtFunctions; }
            [[nodiscard]] const VkPhysicalDeviceRayTracingPipelinePropertiesKHR& getRTProperties() const { return m_rtProperties; }
            [[nodiscard]] const VkPhysicalDeviceAccelerationStructurePropertiesKHR& getASProperties() const { return m_asProperties; }
            [[nodiscard]] VkDeviceAddress getBufferDeviceAddress(BufferHandle handle) const override;
            [[nodiscard]] Result<AccelerationStructureHandle> createAccelerationStructure(VkAccelerationStructureTypeKHR type, uint64_t size, const char* debugName = nullptr) override;
            void destroyAccelerationStructure(AccelerationStructureHandle handle) override;
            [[nodiscard]] VkDeviceAddress getAccelerationStructureDeviceAddress(AccelerationStructureHandle handle) const override;
            [[nodiscard]] VkAccelerationStructureKHR getVkAccelerationStructure(AccelerationStructureHandle handle) const;

            // External texture registration (for swapchain backbuffers)
            [[nodiscard]] TextureHandle registerExternalTexture(VkImage image, VkImageView imageView, VkFormat format, uint32_t width, uint32_t height);
            void unregisterExternalTexture(TextureHandle handle);

            // Native Vulkan getters for interoperability (VulkanContext / ImGui)
            [[nodiscard]] VkDevice getVkDevice() const { return m_device; }
            [[nodiscard]] VkPhysicalDevice getVkPhysicalDevice() const { return m_physicalDevice; }
            [[nodiscard]] VmaAllocator getVmaAllocator() const { return m_allocator; }
            [[nodiscard]] VkInstance getVkInstance() const { return m_instance; }

            [[nodiscard]] VkQueue getGraphicsQueue() const { return m_graphicsQueue; }
            [[nodiscard]] VkQueue getPresentQueue() const { return m_presentQueue; }
            [[nodiscard]] VkQueue getComputeQueue() const { return m_computeQueue; }
            [[nodiscard]] VkQueue getTransferQueue() const { return m_transferQueue; }

            [[nodiscard]] uint32_t getGraphicsQueueFamily() const { return m_graphicsQueueFamily; }
            [[nodiscard]] uint32_t getPresentQueueFamily() const { return m_presentQueueFamily; }
            [[nodiscard]] uint32_t getComputeQueueFamily() const { return m_computeQueueFamily; }
            [[nodiscard]] uint32_t getTransferQueueFamily() const { return m_transferQueueFamily; }
            [[nodiscard]] uint32_t getQueueFamilyIndex(QueueType queueType) const;

            [[nodiscard]] VkBuffer getVkBuffer(BufferHandle handle) const;
            [[nodiscard]] VkImage getVkImage(TextureHandle handle) const;
            [[nodiscard]] VkImageView getVkImageView(TextureHandle handle) const;
            [[nodiscard]] VkImageAspectFlags getTextureAspectMask(TextureHandle handle) const;
            [[nodiscard]] void* getMappedBufferData(BufferHandle handle) const;
            [[nodiscard]] VulkanTimelineSemaphore* getTimelineSemaphore(TimelineSemaphoreHandle handle);

        private:
            struct VulkanBufferResource
            {
                VkBuffer buffer          = VK_NULL_HANDLE;
                VmaAllocation allocation = VK_NULL_HANDLE;
                uint64_t size            = 0u;
                void* mappedData         = nullptr;
                bool isPlaced            = false;
            };

            struct VulkanTextureResource
            {
                VkImage image                 = VK_NULL_HANDLE;
                VkImageView imageView         = VK_NULL_HANDLE;
                VmaAllocation allocation      = VK_NULL_HANDLE;
                VkFormat format               = VK_FORMAT_UNDEFINED;
                uint32_t width                = 0u;
                uint32_t height               = 0u;
                VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                bool isPlaced                 = false;
                bool isExternal               = false;
            };

            struct VulkanAccelerationStructureResource
            {
                VkAccelerationStructureKHR handle   = VK_NULL_HANDLE;
                VkBuffer backingBuffer              = VK_NULL_HANDLE;
                VmaAllocation allocation            = VK_NULL_HANDLE;
                VkDeviceAddress deviceAddress       = 0u;
                uint64_t size                       = 0u;
                VkAccelerationStructureTypeKHR type = VK_ACCELERATION_STRUCTURE_TYPE_GENERIC_KHR;
            };

            struct DeletionQueue
            {
                std::vector<std::move_only_function<void()>> deletors;

                void push(std::move_only_function<void()>&& func)
                {
                    deletors.push_back(std::move(func));
                }

                void flush()
                {
                    for (auto it = deletors.rbegin(); it != deletors.rend(); ++it)
                    {
                        (*it)();
                    }
                    deletors.clear();
                }
            };

            struct QueuePoolState
            {
                VkCommandPool pool = VK_NULL_HANDLE;
                std::vector<VkCommandBuffer> buffers;
                std::vector<std::unique_ptr<VulkanCommandList>> cmdLists;
                uint32_t nextIndex = 0u;
            };

            struct ThreadFramePools
            {
                std::array<QueuePoolState, 3u> queues;
            };

            struct ThreadPoolEntry
            {
                std::array<ThreadFramePools, MAX_FRAMES_IN_FLIGHT> frames;
            };

            [[nodiscard]] VulkanCommandList* allocateCommandList(QueueType queueType);
            [[nodiscard]] VkQueue getVkQueue(QueueType queueType) const;
            void enqueueDeletion(std::move_only_function<void()>&& func);

            VkInstance m_instance             = VK_NULL_HANDLE;
            VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
            VkDevice m_device                 = VK_NULL_HANDLE;
            VmaAllocator m_allocator          = VK_NULL_HANDLE;

            uint32_t m_graphicsQueueFamily = 0u;
            uint32_t m_presentQueueFamily  = 0u;
            uint32_t m_computeQueueFamily  = 0u;
            uint32_t m_transferQueueFamily = 0u;

            VkQueue m_graphicsQueue = VK_NULL_HANDLE;
            VkQueue m_presentQueue  = VK_NULL_HANDLE;
            VkQueue m_computeQueue  = VK_NULL_HANDLE;
            VkQueue m_transferQueue = VK_NULL_HANDLE;

            DeviceLimits m_limits{};
            uint32_t m_currentFrameIndex = 0u;

            ResourcePool<MemoryHeapHandle, MemoryHeap> m_memoryHeaps;
            ResourcePool<BufferHandle, VulkanBufferResource> m_buffers;
            ResourcePool<TextureHandle, VulkanTextureResource> m_textures;
            ResourcePool<TimelineSemaphoreHandle, VulkanTimelineSemaphore> m_timelineSemaphores;
            ResourcePool<AccelerationStructureHandle, VulkanAccelerationStructureResource> m_accelerationStructures;

            std::array<DeletionQueue, MAX_FRAMES_IN_FLIGHT> m_deletionQueues;
            std::mutex m_deletionMutex;

            std::unordered_map<std::thread::id, std::unique_ptr<ThreadPoolEntry>> m_threadPools;
            std::mutex m_threadPoolsMutex;

            VulkanBindless m_bindlessHeap;
            bool m_bindlessSupported          = false;
            bool m_drawIndirectCountSupported = false;

            VulkanRTFunctions m_rtFunctions{};
            VkPhysicalDeviceRayTracingPipelinePropertiesKHR m_rtProperties{};
            VkPhysicalDeviceAccelerationStructurePropertiesKHR m_asProperties{};
            bool m_rayTracingSupported = false;
        };
    } // namespace rhi
} // namespace voxl
