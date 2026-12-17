#pragma once

#include <cstdint>
#include <span>

#include <vulkan/vulkan.h>

#include "ICommandList.h"
#include "RHITypes.h"
#include "ResourceHandle.h"
#include "Result.h"

namespace voxl
{
    namespace rhi
    {
        class IDevice
        {
        public:
            virtual ~IDevice() = default;

            [[nodiscard]] virtual DeviceLimits getDeviceLimits() const = 0;

            // Memory & Placed Resources
            [[nodiscard]] virtual Result<MemoryHeapHandle> allocateMemoryHeap(const MemoryHeapDesc& desc)                                    = 0;
            virtual void freeMemoryHeap(MemoryHeapHandle handle)                                                                             = 0;
            [[nodiscard]] virtual void* mapHeap(MemoryHeapHandle handle)                                                                     = 0;
            virtual void unmapHeap(MemoryHeapHandle handle)                                                                                  = 0;
            [[nodiscard]] virtual Result<BufferHandle> createPlacedBuffer(const BufferDesc& desc, MemoryHeapHandle heap, uint64_t offset)    = 0;
            [[nodiscard]] virtual Result<TextureHandle> createPlacedTexture(const TextureDesc& desc, MemoryHeapHandle heap, uint64_t offset) = 0;
            [[nodiscard]] virtual Result<BufferHandle> createBuffer(const BufferDesc& desc)                                                  = 0;
            virtual void destroyBuffer(BufferHandle handle)                                                                                  = 0;
            [[nodiscard]] virtual Result<TextureHandle> createTexture(const TextureDesc& desc)                                               = 0;
            virtual void destroyTexture(TextureHandle handle)                                                                                = 0;

            // Timeline Semaphores
            [[nodiscard]] virtual Result<TimelineSemaphoreHandle> createTimelineSemaphore(uint64_t initialValue = 0u)                                 = 0;
            virtual void destroyTimelineSemaphore(TimelineSemaphoreHandle handle)                                                                     = 0;
            [[nodiscard]] virtual Result<void> waitTimelineSemaphore(TimelineSemaphoreHandle handle, uint64_t value, uint64_t timeoutNs = UINT64_MAX) = 0;
            [[nodiscard]] virtual Result<void> signalTimelineSemaphore(TimelineSemaphoreHandle handle, uint64_t value)                                = 0;

            // Command Lists
            [[nodiscard]] virtual IGraphicsCommandList* getGraphicsCommandList()     = 0;
            [[nodiscard]] virtual IComputeCommandList* getComputeCommandList()       = 0;
            [[nodiscard]] virtual ITransferCommandList* getTransferCommandList()     = 0;
            [[nodiscard]] virtual IRayTracingCommandList* getRayTracingCommandList() = 0;

            // Submission
            [[nodiscard]] virtual Result<void> submitCommandLists(QueueType queueType,
                                                                  std::span<ICommandList* const> cmdLists,
                                                                  TimelineSemaphoreHandle waitSem   = {},
                                                                  uint64_t waitVal                  = 0u,
                                                                  TimelineSemaphoreHandle signalSem = {},
                                                                  uint64_t signalVal                = 0u,
                                                                  VkSemaphore binaryWaitSem         = VK_NULL_HANDLE,
                                                                  VkSemaphore binarySignalSem       = VK_NULL_HANDLE) = 0;

            // Frame lifecycle helpers
            virtual void beginFrame(uint32_t frameIndex)         = 0;
            virtual void flushDeletionQueue(uint32_t frameIndex) = 0;
            virtual void waitIdle()                              = 0;

            // Global Bindless Descriptor Heap
            [[nodiscard]] virtual Result<void> initGlobalBindlessHeap() = 0;

            // Ray Tracing & Acceleration Structures
            [[nodiscard]] virtual bool isRayTracingSupported() const                                                                                                                   = 0;
            [[nodiscard]] virtual VkDeviceAddress getBufferDeviceAddress(BufferHandle handle) const                                                                                    = 0;
            [[nodiscard]] virtual Result<AccelerationStructureHandle> createAccelerationStructure(VkAccelerationStructureTypeKHR type, uint64_t size, const char* debugName = nullptr) = 0;
            virtual void destroyAccelerationStructure(AccelerationStructureHandle handle)                                                                                              = 0;
            [[nodiscard]] virtual VkDeviceAddress getAccelerationStructureDeviceAddress(AccelerationStructureHandle handle) const                                                      = 0;
        };
    } // namespace rhi
} // namespace voxl
