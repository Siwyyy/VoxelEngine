#pragma once

#include "RHIError.h"
#include "RHITypes.h"
#include "Result.h"

#include <cstdint>
#include <vma/vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace voxl
{
    namespace rhi
    {

        class MemoryHeap
        {
        public:
            MemoryHeap() = default;
            ~MemoryHeap();

            MemoryHeap(const MemoryHeap&)            = delete;
            MemoryHeap& operator=(const MemoryHeap&) = delete;
            MemoryHeap(MemoryHeap&& other) noexcept;
            MemoryHeap& operator=(MemoryHeap&& other) noexcept;

            Result<void> initialize(VmaAllocator allocator, VkDevice device, const MemoryHeapDesc& desc);
            void destroy();

            Result<VmaVirtualAllocation> allocateVirtualSpace(uint64_t size, uint64_t alignment, uint64_t* outOffset = nullptr);
            void freeVirtualSpace(VmaVirtualAllocation allocation);

            Result<void> bindBufferToHeap(VkBuffer buffer, VmaVirtualAllocation virtualAlloc);
            Result<void> bindBufferAtOffset(VkBuffer buffer, uint64_t offset);
            Result<void> bindImageToHeap(VkImage image, VmaVirtualAllocation virtualAlloc);
            Result<void> bindImageAtOffset(VkImage image, uint64_t offset);

            void* map();
            void unmap();

            [[nodiscard]] VkDeviceMemory getDeviceMemory() const
            {
                return m_backingMemory;
            }

            [[nodiscard]] uint64_t getSize() const
            {
                return m_size;
            }

            [[nodiscard]] bool isMapped() const
            {
                return m_mappedPtr != nullptr;
            }

        private:
            VkDevice m_device              = VK_NULL_HANDLE;
            VmaAllocator m_allocator       = VK_NULL_HANDLE;
            VmaAllocation m_mainAllocation = VK_NULL_HANDLE;
            VkDeviceMemory m_backingMemory = VK_NULL_HANDLE;
            VmaVirtualBlock m_virtualBlock = VK_NULL_HANDLE;
            uint64_t m_baseOffset          = 0u;
            uint64_t m_size                = 0u;
            void* m_mappedPtr              = nullptr;
            MemoryType m_memoryType        = MemoryType::DeviceLocal;
            bool m_persistentlyMapped      = false;
        };

    } // namespace rhi
} // namespace voxl
