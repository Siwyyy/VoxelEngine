#include "MemoryHeap.h"

#include <utility>

namespace voxl
{
    namespace rhi
    {

        MemoryHeap::~MemoryHeap()
        {
            destroy();
        }

        MemoryHeap::MemoryHeap(MemoryHeap&& other) noexcept
            : m_device(std::exchange(other.m_device, VK_NULL_HANDLE)), m_allocator(std::exchange(other.m_allocator, VK_NULL_HANDLE)), m_mainAllocation(std::exchange(other.m_mainAllocation, VK_NULL_HANDLE)), m_backingMemory(std::exchange(other.m_backingMemory, VK_NULL_HANDLE)), m_virtualBlock(std::exchange(other.m_virtualBlock, VK_NULL_HANDLE)), m_baseOffset(std::exchange(other.m_baseOffset, 0u)), m_size(std::exchange(other.m_size, 0u)), m_mappedPtr(std::exchange(other.m_mappedPtr, nullptr)), m_memoryType(std::exchange(other.m_memoryType, MemoryType::DeviceLocal)), m_persistentlyMapped(std::exchange(other.m_persistentlyMapped, false))
        {
        }

        MemoryHeap& MemoryHeap::operator=(MemoryHeap&& other) noexcept
        {
            if (this != &other)
            {
                destroy();
                m_device             = std::exchange(other.m_device, VK_NULL_HANDLE);
                m_allocator          = std::exchange(other.m_allocator, VK_NULL_HANDLE);
                m_mainAllocation     = std::exchange(other.m_mainAllocation, VK_NULL_HANDLE);
                m_backingMemory      = std::exchange(other.m_backingMemory, VK_NULL_HANDLE);
                m_virtualBlock       = std::exchange(other.m_virtualBlock, VK_NULL_HANDLE);
                m_baseOffset         = std::exchange(other.m_baseOffset, 0u);
                m_size               = std::exchange(other.m_size, 0u);
                m_mappedPtr          = std::exchange(other.m_mappedPtr, nullptr);
                m_memoryType         = std::exchange(other.m_memoryType, MemoryType::DeviceLocal);
                m_persistentlyMapped = std::exchange(other.m_persistentlyMapped, false);
            }
            return *this;
        }

        Result<void> MemoryHeap::initialize(VmaAllocator allocator, VkDevice device, const MemoryHeapDesc& desc)
        {
            if (allocator == VK_NULL_HANDLE || device == VK_NULL_HANDLE || desc.sizeInBytes == 0u)
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            destroy();

            m_allocator  = allocator;
            m_device     = device;
            m_size       = desc.sizeInBytes;
            m_memoryType = desc.memoryType;

            VkMemoryRequirements memReqs = {};
            memReqs.size                 = m_size;
            memReqs.alignment            = 65536u;
            memReqs.memoryTypeBits       = (desc.memoryTypeBits != 0u) ? desc.memoryTypeBits : 0xFFFFFFFFu;

            VmaAllocationCreateInfo allocCreateInfo = {};
            allocCreateInfo.flags                   = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
            switch (desc.memoryType)
            {
                case MemoryType::DeviceLocal:
                    allocCreateInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
                    break;
                case MemoryType::HostVisible:
                    allocCreateInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
                    allocCreateInfo.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
                    break;
                case MemoryType::HostReadback:
                    allocCreateInfo.usage = VMA_MEMORY_USAGE_GPU_TO_CPU;
                    allocCreateInfo.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
                    break;
            }

            VmaAllocationInfo allocInfo = {};
            VkResult vkRes              = vmaAllocateMemory(m_allocator, &memReqs, &allocCreateInfo, &m_mainAllocation, &allocInfo);
            if (vkRes != VK_SUCCESS)
            {
                m_allocator = VK_NULL_HANDLE;
                m_device    = VK_NULL_HANDLE;
                m_size      = 0u;
                return std::unexpected(RHIError::OutOfMemory);
            }

            if (desc.debugName != nullptr)
            {
                vmaSetAllocationName(m_allocator, m_mainAllocation, desc.debugName);
            }

            m_backingMemory      = allocInfo.deviceMemory;
            m_baseOffset         = static_cast<uint64_t>(allocInfo.offset);
            m_mappedPtr          = allocInfo.pMappedData;
            m_persistentlyMapped = (allocInfo.pMappedData != nullptr);

            VmaVirtualBlockCreateInfo blockCreateInfo = {};
            blockCreateInfo.size                      = m_size;

            vkRes = vmaCreateVirtualBlock(&blockCreateInfo, &m_virtualBlock);
            if (vkRes != VK_SUCCESS)
            {
                vmaFreeMemory(m_allocator, m_mainAllocation);
                m_mainAllocation     = VK_NULL_HANDLE;
                m_backingMemory      = VK_NULL_HANDLE;
                m_mappedPtr          = nullptr;
                m_persistentlyMapped = false;
                m_allocator          = VK_NULL_HANDLE;
                m_device             = VK_NULL_HANDLE;
                m_size               = 0u;
                return std::unexpected(RHIError::InitializationFailed);
            }

            return {};
        }

        void MemoryHeap::destroy()
        {
            if (m_virtualBlock != VK_NULL_HANDLE)
            {
                vmaDestroyVirtualBlock(m_virtualBlock);
                m_virtualBlock = VK_NULL_HANDLE;
            }

            if (m_mainAllocation != VK_NULL_HANDLE)
            {
                if (!m_persistentlyMapped && m_mappedPtr != nullptr && m_allocator != VK_NULL_HANDLE)
                {
                    vmaUnmapMemory(m_allocator, m_mainAllocation);
                }
                if (m_allocator != VK_NULL_HANDLE)
                {
                    vmaFreeMemory(m_allocator, m_mainAllocation);
                }
                m_mainAllocation = VK_NULL_HANDLE;
            }

            m_backingMemory      = VK_NULL_HANDLE;
            m_baseOffset         = 0u;
            m_mappedPtr          = nullptr;
            m_persistentlyMapped = false;
            m_size               = 0u;
            m_device             = VK_NULL_HANDLE;
            m_allocator          = VK_NULL_HANDLE;
            m_memoryType         = MemoryType::DeviceLocal;
        }

        Result<VmaVirtualAllocation> MemoryHeap::allocateVirtualSpace(uint64_t size, uint64_t alignment, uint64_t* outOffset)
        {
            if (m_virtualBlock == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            VmaVirtualAllocationCreateInfo allocInfo = {};
            allocInfo.size                           = size;
            allocInfo.alignment                      = alignment;

            VmaVirtualAllocation virtualAlloc = VK_NULL_HANDLE;
            VkDeviceSize offset               = 0;
            const VkResult vkRes              = vmaVirtualAllocate(m_virtualBlock, &allocInfo, &virtualAlloc, &offset);
            if (vkRes != VK_SUCCESS)
            {
                return std::unexpected(RHIError::OutOfMemory);
            }

            if (outOffset != nullptr)
            {
                *outOffset = static_cast<uint64_t>(offset);
            }

            return virtualAlloc;
        }

        void MemoryHeap::freeVirtualSpace(VmaVirtualAllocation allocation)
        {
            if (m_virtualBlock != VK_NULL_HANDLE && allocation != VK_NULL_HANDLE)
            {
                vmaVirtualFree(m_virtualBlock, allocation);
            }
        }

        Result<void> MemoryHeap::bindBufferToHeap(VkBuffer buffer, VmaVirtualAllocation virtualAlloc)
        {
            if (m_virtualBlock == VK_NULL_HANDLE || virtualAlloc == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            VmaVirtualAllocationInfo allocInfo = {};
            vmaGetVirtualAllocationInfo(m_virtualBlock, virtualAlloc, &allocInfo);
            return bindBufferAtOffset(buffer, static_cast<uint64_t>(allocInfo.offset));
        }

        Result<void> MemoryHeap::bindBufferAtOffset(VkBuffer buffer, uint64_t offset)
        {
            if (m_device == VK_NULL_HANDLE || m_backingMemory == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            const VkResult vkRes = vkBindBufferMemory(m_device, buffer, m_backingMemory, static_cast<VkDeviceSize>(m_baseOffset + offset));
            if (vkRes != VK_SUCCESS)
            {
                return std::unexpected(RHIError::UnknownError);
            }

            return {};
        }

        Result<void> MemoryHeap::bindImageToHeap(VkImage image, VmaVirtualAllocation virtualAlloc)
        {
            if (m_virtualBlock == VK_NULL_HANDLE || virtualAlloc == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            VmaVirtualAllocationInfo allocInfo = {};
            vmaGetVirtualAllocationInfo(m_virtualBlock, virtualAlloc, &allocInfo);
            return bindImageAtOffset(image, static_cast<uint64_t>(allocInfo.offset));
        }

        Result<void> MemoryHeap::bindImageAtOffset(VkImage image, uint64_t offset)
        {
            if (m_device == VK_NULL_HANDLE || m_backingMemory == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            const VkResult vkRes = vkBindImageMemory(m_device, image, m_backingMemory, static_cast<VkDeviceSize>(m_baseOffset + offset));
            if (vkRes != VK_SUCCESS)
            {
                return std::unexpected(RHIError::UnknownError);
            }

            return {};
        }

        void* MemoryHeap::map()
        {
            if (m_memoryType == MemoryType::DeviceLocal || m_allocator == VK_NULL_HANDLE || m_mainAllocation == VK_NULL_HANDLE)
            {
                return nullptr;
            }

            if (m_mappedPtr != nullptr)
            {
                return m_mappedPtr;
            }

            void* ptr = nullptr;
            if (vmaMapMemory(m_allocator, m_mainAllocation, &ptr) != VK_SUCCESS)
            {
                return nullptr;
            }

            m_mappedPtr = ptr;
            return m_mappedPtr;
        }

        void MemoryHeap::unmap()
        {
            if (!m_persistentlyMapped && m_mappedPtr != nullptr && m_allocator != VK_NULL_HANDLE && m_mainAllocation != VK_NULL_HANDLE)
            {
                vmaUnmapMemory(m_allocator, m_mainAllocation);
                m_mappedPtr = nullptr;
            }
        }

    } // namespace rhi
} // namespace voxl
