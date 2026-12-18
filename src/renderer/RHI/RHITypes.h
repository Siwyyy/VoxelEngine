#pragma once

#include "ResourceHandle.h"

#include <cstdint>
#include <span>
#include <string>
#include <vulkan/vulkan.h>

namespace voxl
{
    namespace rhi
    {
        class ICommandList;

        enum class QueueType : uint32_t
        {
            Graphics = 0u,
            Compute,
            Transfer
        };

        enum class AdapterType : uint32_t
        {
            Discrete = 0u,
            Integrated,
            Virtual,
            Cpu,
            Unknown
        };

        struct PhysicalAdapterInfo
        {
            std::string name;
            uint32_t vendorId             = 0u;
            uint32_t deviceId             = 0u;
            uint32_t deviceMask           = 1u;
            AdapterType type              = AdapterType::Unknown;
            uint64_t dedicatedVideoMemory = 0u;
            uint32_t adapterIndex         = 0u;
        };

        struct DeviceLimits
        {
            uint32_t minUniformBufferOffsetAlignment = 256u;
            uint32_t minStorageBufferOffsetAlignment = 256u;
            float timestampPeriod                    = 1.0f;
        };

        enum class MemoryType : uint32_t
        {
            DeviceLocal = 0u,
            HostVisible,
            HostReadback
        };

        struct MemoryHeapDesc
        {
            uint64_t sizeInBytes    = 0u;
            MemoryType memoryType   = MemoryType::DeviceLocal;
            uint32_t memoryTypeBits = 0xFFFFFFFFu;
            uint32_t nodeMask       = 1u;
            const char* debugName   = nullptr;
        };

        struct BufferDesc
        {
            uint64_t size            = 0u;
            VkBufferUsageFlags usage = 0u;
            MemoryType memoryType    = MemoryType::DeviceLocal;
            bool mapped              = false;
            const char* debugName    = nullptr;
        };

        struct TextureDesc
        {
            uint32_t width                = 1u;
            uint32_t height               = 1u;
            uint32_t mipLevels            = 1u;
            VkFormat format               = VK_FORMAT_UNDEFINED;
            VkImageUsageFlags usage       = 0u;
            VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            const char* debugName         = nullptr;
        };

        struct FrameSyncInfo
        {
            uint32_t frameIndex         = 0u;
            uint64_t frameTimelineValue = 0u;
            TimelineSemaphoreHandle frameSemaphore{};
        };

        struct SubmitDesc
        {
            QueueType queueType = QueueType::Graphics;
            std::span<ICommandList* const> cmdLists{};
            TimelineSemaphoreHandle waitSem{};
            uint64_t waitVal = 0u;
            TimelineSemaphoreHandle signalSem{};
            uint64_t signalVal          = 0u;
            VkSemaphore binaryWaitSem   = VK_NULL_HANDLE;
            VkSemaphore binarySignalSem = VK_NULL_HANDLE;
        };

        struct AccelerationStructureDesc
        {
            VkAccelerationStructureTypeKHR type = VK_ACCELERATION_STRUCTURE_TYPE_GENERIC_KHR;
            uint64_t size                       = 0u;
            const char* debugName               = nullptr;
        };

    } // namespace rhi
} // namespace voxl
