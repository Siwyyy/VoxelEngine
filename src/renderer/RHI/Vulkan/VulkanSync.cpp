#include "VulkanSync.h"

#include <cstring>

namespace voxl
{
    namespace rhi
    {
        namespace
        {
            [[nodiscard]] RHIError mapVkResult(VkResult result, RHIError fallback = RHIError::UnknownError)
            {
                switch (result)
                {
                    case VK_SUCCESS:
                        return RHIError::Success;
                    case VK_TIMEOUT:
                        return RHIError::Timeout;
                    case VK_ERROR_OUT_OF_HOST_MEMORY:
                    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
                        return RHIError::OutOfMemory;
                    case VK_ERROR_DEVICE_LOST:
                        return RHIError::DeviceLost;
                    case VK_ERROR_SURFACE_LOST_KHR:
                        return RHIError::SurfaceLost;
                    case VK_ERROR_INITIALIZATION_FAILED:
                        return RHIError::InitializationFailed;
                    default:
                        return fallback;
                }
            }

            [[nodiscard]] bool isCrossQueueTransfer(uint32_t srcQueueFamily, uint32_t dstQueueFamily)
            {
                return srcQueueFamily != dstQueueFamily &&
                       srcQueueFamily != VK_QUEUE_FAMILY_IGNORED &&
                       dstQueueFamily != VK_QUEUE_FAMILY_IGNORED;
            }
        } // namespace

        // ====================================================================
        // VulkanTimelineSemaphore
        // ====================================================================

        VulkanTimelineSemaphore::~VulkanTimelineSemaphore()
        {
            destroy();
        }

        VulkanTimelineSemaphore::VulkanTimelineSemaphore(VulkanTimelineSemaphore&& other) noexcept
            : m_device(other.m_device), m_semaphore(other.m_semaphore)
        {
            other.m_device    = VK_NULL_HANDLE;
            other.m_semaphore = VK_NULL_HANDLE;
        }

        VulkanTimelineSemaphore& VulkanTimelineSemaphore::operator=(VulkanTimelineSemaphore&& other) noexcept
        {
            if (this != &other)
            {
                destroy();
                m_device          = other.m_device;
                m_semaphore       = other.m_semaphore;
                other.m_device    = VK_NULL_HANDLE;
                other.m_semaphore = VK_NULL_HANDLE;
            }
            return *this;
        }

        Result<void> VulkanTimelineSemaphore::create(VkDevice device, uint64_t initialValue)
        {
            if (device == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            if (m_semaphore != VK_NULL_HANDLE)
            {
                destroy();
            }

            VkSemaphoreTypeCreateInfo timelineCreateInfo{};
            timelineCreateInfo.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
            timelineCreateInfo.pNext         = nullptr;
            timelineCreateInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
            timelineCreateInfo.initialValue  = initialValue;

            VkSemaphoreCreateInfo semaphoreInfo{};
            semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            semaphoreInfo.pNext = &timelineCreateInfo;
            semaphoreInfo.flags = 0u;

            VkSemaphore semaphore = VK_NULL_HANDLE;
            const VkResult result = vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result, RHIError::InitializationFailed));
            }

            m_device    = device;
            m_semaphore = semaphore;
            return {};
        }

        void VulkanTimelineSemaphore::destroy()
        {
            if (m_device != VK_NULL_HANDLE && m_semaphore != VK_NULL_HANDLE)
            {
                vkDestroySemaphore(m_device, m_semaphore, nullptr);
            }

            m_semaphore = VK_NULL_HANDLE;
            m_device    = VK_NULL_HANDLE;
        }

        Result<void> VulkanTimelineSemaphore::wait(uint64_t value, uint64_t timeoutNs) const
        {
            if (m_device == VK_NULL_HANDLE || m_semaphore == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            VkSemaphoreWaitInfo waitInfo{};
            waitInfo.sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
            waitInfo.pNext          = nullptr;
            waitInfo.flags          = 0u;
            waitInfo.semaphoreCount = 1u;
            waitInfo.pSemaphores    = &m_semaphore;
            waitInfo.pValues        = &value;

            const VkResult result = vkWaitSemaphores(m_device, &waitInfo, timeoutNs);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result));
            }

            return {};
        }

        Result<void> VulkanTimelineSemaphore::signal(uint64_t value) const
        {
            if (m_device == VK_NULL_HANDLE || m_semaphore == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            VkSemaphoreSignalInfo signalInfo{};
            signalInfo.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO;
            signalInfo.pNext     = nullptr;
            signalInfo.semaphore = m_semaphore;
            signalInfo.value     = value;

            const VkResult result = vkSignalSemaphore(m_device, &signalInfo);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result));
            }

            return {};
        }

        Result<uint64_t> VulkanTimelineSemaphore::getCounterValue() const
        {
            if (m_device == VK_NULL_HANDLE || m_semaphore == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            uint64_t value        = 0u;
            const VkResult result = vkGetSemaphoreCounterValue(m_device, m_semaphore, &value);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result));
            }

            return value;
        }

        // ====================================================================
        // VulkanQueueTransfer
        // ====================================================================

        namespace VulkanQueueTransfer
        {
            void recordBufferRelease(VkCommandBuffer srcCmd, const BufferQueueTransferDesc& desc)
            {
                if (srcCmd == VK_NULL_HANDLE || desc.buffer == VK_NULL_HANDLE)
                {
                    return;
                }

                VkBufferMemoryBarrier2 barrier{};
                barrier.sType  = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                barrier.pNext  = nullptr;
                barrier.buffer = desc.buffer;
                barrier.offset = desc.offset;
                barrier.size   = desc.size;

                if (isCrossQueueTransfer(desc.srcQueueFamily, desc.dstQueueFamily))
                {
                    barrier.srcStageMask        = desc.srcStage;
                    barrier.srcAccessMask       = desc.srcAccess;
                    barrier.dstStageMask        = VK_PIPELINE_STAGE_2_NONE;
                    barrier.dstAccessMask       = VK_ACCESS_2_NONE;
                    barrier.srcQueueFamilyIndex = desc.srcQueueFamily;
                    barrier.dstQueueFamilyIndex = desc.dstQueueFamily;
                }
                else
                {
                    if (desc.srcStage == VK_PIPELINE_STAGE_2_NONE && desc.dstStage == VK_PIPELINE_STAGE_2_NONE)
                    {
                        return;
                    }

                    barrier.srcStageMask        = desc.srcStage;
                    barrier.srcAccessMask       = desc.srcAccess;
                    barrier.dstStageMask        = desc.dstStage;
                    barrier.dstAccessMask       = desc.dstAccess;
                    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                }

                VkDependencyInfo dependencyInfo{};
                dependencyInfo.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dependencyInfo.pNext                    = nullptr;
                dependencyInfo.dependencyFlags          = 0u;
                dependencyInfo.bufferMemoryBarrierCount = 1u;
                dependencyInfo.pBufferMemoryBarriers    = &barrier;

                vkCmdPipelineBarrier2(srcCmd, &dependencyInfo);
            }

            void recordBufferAcquire(VkCommandBuffer dstCmd, const BufferQueueTransferDesc& desc)
            {
                if (dstCmd == VK_NULL_HANDLE || desc.buffer == VK_NULL_HANDLE)
                {
                    return;
                }

                // Same-queue memory barrier was already emitted during Release.
                if (!isCrossQueueTransfer(desc.srcQueueFamily, desc.dstQueueFamily))
                {
                    return;
                }

                VkBufferMemoryBarrier2 barrier{};
                barrier.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
                barrier.pNext               = nullptr;
                barrier.srcStageMask        = VK_PIPELINE_STAGE_2_NONE;
                barrier.srcAccessMask       = VK_ACCESS_2_NONE;
                barrier.dstStageMask        = desc.dstStage;
                barrier.dstAccessMask       = desc.dstAccess;
                barrier.srcQueueFamilyIndex = desc.srcQueueFamily;
                barrier.dstQueueFamilyIndex = desc.dstQueueFamily;
                barrier.buffer              = desc.buffer;
                barrier.offset              = desc.offset;
                barrier.size                = desc.size;

                VkDependencyInfo dependencyInfo{};
                dependencyInfo.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dependencyInfo.pNext                    = nullptr;
                dependencyInfo.dependencyFlags          = 0u;
                dependencyInfo.bufferMemoryBarrierCount = 1u;
                dependencyInfo.pBufferMemoryBarriers    = &barrier;

                vkCmdPipelineBarrier2(dstCmd, &dependencyInfo);
            }

            void recordImageRelease(VkCommandBuffer srcCmd, const ImageQueueTransferDesc& desc)
            {
                if (srcCmd == VK_NULL_HANDLE || desc.image == VK_NULL_HANDLE)
                {
                    return;
                }

                VkImageMemoryBarrier2 barrier{};
                barrier.sType            = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                barrier.pNext            = nullptr;
                barrier.oldLayout        = desc.oldLayout;
                barrier.newLayout        = desc.newLayout;
                barrier.image            = desc.image;
                barrier.subresourceRange = desc.subresourceRange;

                if (isCrossQueueTransfer(desc.srcQueueFamily, desc.dstQueueFamily))
                {
                    barrier.srcStageMask        = desc.srcStage;
                    barrier.srcAccessMask       = desc.srcAccess;
                    barrier.dstStageMask        = VK_PIPELINE_STAGE_2_NONE;
                    barrier.dstAccessMask       = VK_ACCESS_2_NONE;
                    barrier.srcQueueFamilyIndex = desc.srcQueueFamily;
                    barrier.dstQueueFamilyIndex = desc.dstQueueFamily;
                }
                else
                {
                    if (desc.oldLayout == desc.newLayout &&
                        desc.srcStage == VK_PIPELINE_STAGE_2_NONE &&
                        desc.dstStage == VK_PIPELINE_STAGE_2_NONE)
                    {
                        return;
                    }

                    barrier.srcStageMask        = desc.srcStage;
                    barrier.srcAccessMask       = desc.srcAccess;
                    barrier.dstStageMask        = desc.dstStage;
                    barrier.dstAccessMask       = desc.dstAccess;
                    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                }

                VkDependencyInfo dependencyInfo{};
                dependencyInfo.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dependencyInfo.pNext                   = nullptr;
                dependencyInfo.dependencyFlags         = 0u;
                dependencyInfo.imageMemoryBarrierCount = 1u;
                dependencyInfo.pImageMemoryBarriers    = &barrier;

                vkCmdPipelineBarrier2(srcCmd, &dependencyInfo);
            }

            void recordImageAcquire(VkCommandBuffer dstCmd, const ImageQueueTransferDesc& desc)
            {
                if (dstCmd == VK_NULL_HANDLE || desc.image == VK_NULL_HANDLE)
                {
                    return;
                }

                // Same-queue barrier and layout transition were already emitted during Release.
                if (!isCrossQueueTransfer(desc.srcQueueFamily, desc.dstQueueFamily))
                {
                    return;
                }

                VkImageMemoryBarrier2 barrier{};
                barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                barrier.pNext               = nullptr;
                barrier.srcStageMask        = VK_PIPELINE_STAGE_2_NONE;
                barrier.srcAccessMask       = VK_ACCESS_2_NONE;
                barrier.dstStageMask        = desc.dstStage;
                barrier.dstAccessMask       = desc.dstAccess;
                barrier.oldLayout           = desc.oldLayout;
                barrier.newLayout           = desc.newLayout;
                barrier.srcQueueFamilyIndex = desc.srcQueueFamily;
                barrier.dstQueueFamilyIndex = desc.dstQueueFamily;
                barrier.image               = desc.image;
                barrier.subresourceRange    = desc.subresourceRange;

                VkDependencyInfo dependencyInfo{};
                dependencyInfo.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dependencyInfo.pNext                   = nullptr;
                dependencyInfo.dependencyFlags         = 0u;
                dependencyInfo.imageMemoryBarrierCount = 1u;
                dependencyInfo.pImageMemoryBarriers    = &barrier;

                vkCmdPipelineBarrier2(dstCmd, &dependencyInfo);
            }

            void recordImageLayoutTransition(
                VkCommandBuffer cmd,
                VkImage image,
                VkImageAspectFlags aspectMask,
                VkImageLayout oldLayout,
                VkImageLayout newLayout,
                VkPipelineStageFlags2 srcStage,
                VkAccessFlags2 srcAccess,
                VkPipelineStageFlags2 dstStage,
                VkAccessFlags2 dstAccess)
            {
                if (cmd == VK_NULL_HANDLE || image == VK_NULL_HANDLE)
                {
                    return;
                }

                VkImageMemoryBarrier2 barrier{};
                barrier.sType                           = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                barrier.pNext                           = nullptr;
                barrier.srcStageMask                    = srcStage;
                barrier.srcAccessMask                   = srcAccess;
                barrier.dstStageMask                    = dstStage;
                barrier.dstAccessMask                   = dstAccess;
                barrier.oldLayout                       = oldLayout;
                barrier.newLayout                       = newLayout;
                barrier.srcQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex             = VK_QUEUE_FAMILY_IGNORED;
                barrier.image                           = image;
                barrier.subresourceRange.aspectMask     = aspectMask;
                barrier.subresourceRange.baseMipLevel   = 0u;
                barrier.subresourceRange.levelCount     = VK_REMAINING_MIP_LEVELS;
                barrier.subresourceRange.baseArrayLayer = 0u;
                barrier.subresourceRange.layerCount     = VK_REMAINING_ARRAY_LAYERS;

                VkDependencyInfo dependencyInfo{};
                dependencyInfo.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dependencyInfo.pNext                   = nullptr;
                dependencyInfo.dependencyFlags         = 0u;
                dependencyInfo.imageMemoryBarrierCount = 1u;
                dependencyInfo.pImageMemoryBarriers    = &barrier;

                vkCmdPipelineBarrier2(cmd, &dependencyInfo);
            }
        } // namespace VulkanQueueTransfer

        // ====================================================================
        // VulkanStagingTransfer
        // ====================================================================

        Result<void> VulkanStagingTransfer::recordBufferUpload(
            VkCommandBuffer cmd,
            VkBuffer stagingBuffer,
            uint64_t srcOffset,
            VkBuffer dstBuffer,
            uint64_t dstOffset,
            uint64_t sizeBytes)
        {
            if (cmd == VK_NULL_HANDLE || stagingBuffer == VK_NULL_HANDLE || dstBuffer == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            if (sizeBytes == 0u)
            {
                return {};
            }

            VkBufferCopy copyRegion{};
            copyRegion.srcOffset = srcOffset;
            copyRegion.dstOffset = dstOffset;
            copyRegion.size      = sizeBytes;

            vkCmdCopyBuffer(cmd, stagingBuffer, dstBuffer, 1u, &copyRegion);
            return {};
        }

        Result<void> VulkanStagingTransfer::uploadBufferImmediate(
            VkDevice device,
            VmaAllocator allocator,
            VkQueue transferQueue,
            VkCommandPool transferPool,
            VkBuffer dstBuffer,
            uint64_t dstOffset,
            const void* data,
            uint64_t sizeBytes,
            VulkanTimelineSemaphore* timelineSem,
            uint64_t* timelineCounter)
        {
            if (device == VK_NULL_HANDLE ||
                allocator == nullptr ||
                transferQueue == VK_NULL_HANDLE ||
                transferPool == VK_NULL_HANDLE ||
                dstBuffer == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            if (sizeBytes == 0u)
            {
                return {};
            }

            if (data == nullptr)
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            VkBufferCreateInfo stagingBufferInfo{};
            stagingBufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            stagingBufferInfo.pNext       = nullptr;
            stagingBufferInfo.size        = sizeBytes;
            stagingBufferInfo.usage       = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            stagingBufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

            VmaAllocationCreateInfo stagingAllocInfo{};
            stagingAllocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
            stagingAllocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                     VMA_ALLOCATION_CREATE_MAPPED_BIT;

            VkBuffer stagingBuffer          = VK_NULL_HANDLE;
            VmaAllocation stagingAllocation = nullptr;
            VmaAllocationInfo allocInfo{};

            VkResult result = vmaCreateBuffer(
                allocator,
                &stagingBufferInfo,
                &stagingAllocInfo,
                &stagingBuffer,
                &stagingAllocation,
                &allocInfo);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result));
            }

            struct TransferCleanupGuard
            {
                VkDevice device            = VK_NULL_HANDLE;
                VmaAllocator allocator     = nullptr;
                VkCommandPool pool         = VK_NULL_HANDLE;
                VkCommandBuffer cmd        = VK_NULL_HANDLE;
                VkFence fence              = VK_NULL_HANDLE;
                VkBuffer stagingBuffer     = VK_NULL_HANDLE;
                VmaAllocation stagingAlloc = nullptr;

                ~TransferCleanupGuard()
                {
                    if (fence != VK_NULL_HANDLE)
                    {
                        vkDestroyFence(device, fence, nullptr);
                    }
                    if (cmd != VK_NULL_HANDLE)
                    {
                        vkFreeCommandBuffers(device, pool, 1u, &cmd);
                    }
                    if (stagingBuffer != VK_NULL_HANDLE && stagingAlloc != nullptr)
                    {
                        vmaDestroyBuffer(allocator, stagingBuffer, stagingAlloc);
                    }
                }
            };

            TransferCleanupGuard cleanup{};
            cleanup.device        = device;
            cleanup.allocator     = allocator;
            cleanup.pool          = transferPool;
            cleanup.stagingBuffer = stagingBuffer;
            cleanup.stagingAlloc  = stagingAllocation;

            if (allocInfo.pMappedData != nullptr)
            {
                std::memcpy(allocInfo.pMappedData, data, static_cast<size_t>(sizeBytes));
            }
            else
            {
                void* mappedData = nullptr;
                result           = vmaMapMemory(allocator, stagingAllocation, &mappedData);
                if (result != VK_SUCCESS || mappedData == nullptr)
                {
                    return std::unexpected(mapVkResult(result));
                }

                std::memcpy(mappedData, data, static_cast<size_t>(sizeBytes));
                vmaUnmapMemory(allocator, stagingAllocation);
            }

            result = vmaFlushAllocation(allocator, stagingAllocation, 0u, sizeBytes);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result));
            }

            VkCommandBufferAllocateInfo cmdAllocInfo{};
            cmdAllocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cmdAllocInfo.pNext              = nullptr;
            cmdAllocInfo.commandPool        = transferPool;
            cmdAllocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cmdAllocInfo.commandBufferCount = 1u;

            result = vkAllocateCommandBuffers(device, &cmdAllocInfo, &cleanup.cmd);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result));
            }

            VkCommandBufferBeginInfo beginInfo{};
            beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            beginInfo.pNext = nullptr;
            beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

            result = vkBeginCommandBuffer(cleanup.cmd, &beginInfo);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result));
            }

            auto recordResult = recordBufferUpload(cleanup.cmd, stagingBuffer, 0u, dstBuffer, dstOffset, sizeBytes);
            if (!recordResult)
            {
                return recordResult;
            }

            result = vkEndCommandBuffer(cleanup.cmd);
            if (result != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(result));
            }

            VkCommandBufferSubmitInfo cmdSubmitInfo{};
            cmdSubmitInfo.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
            cmdSubmitInfo.pNext         = nullptr;
            cmdSubmitInfo.commandBuffer = cleanup.cmd;
            cmdSubmitInfo.deviceMask    = 0u;

            if (timelineSem != nullptr && timelineSem->isValid())
            {
                uint64_t signalValue = 0u;
                if (timelineCounter != nullptr)
                {
                    signalValue = ++(*timelineCounter);
                }
                else
                {
                    auto currentValue = timelineSem->getCounterValue();
                    if (!currentValue)
                    {
                        return std::unexpected(currentValue.error());
                    }
                    signalValue = currentValue.value() + 1u;
                }

                VkSemaphoreSubmitInfo signalSemInfo{};
                signalSemInfo.sType       = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
                signalSemInfo.pNext       = nullptr;
                signalSemInfo.semaphore   = timelineSem->getHandle();
                signalSemInfo.value       = signalValue;
                signalSemInfo.stageMask   = VK_PIPELINE_STAGE_2_COPY_BIT;
                signalSemInfo.deviceIndex = 0u;

                VkSubmitInfo2 submitInfo{};
                submitInfo.sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
                submitInfo.pNext                    = nullptr;
                submitInfo.flags                    = 0u;
                submitInfo.commandBufferInfoCount   = 1u;
                submitInfo.pCommandBufferInfos      = &cmdSubmitInfo;
                submitInfo.signalSemaphoreInfoCount = 1u;
                submitInfo.pSignalSemaphoreInfos    = &signalSemInfo;

                result = vkQueueSubmit2(transferQueue, 1u, &submitInfo, VK_NULL_HANDLE);
                if (result != VK_SUCCESS)
                {
                    return std::unexpected(mapVkResult(result));
                }

                auto waitResult = timelineSem->wait(signalValue);
                if (!waitResult)
                {
                    return waitResult;
                }
            }
            else
            {
                VkFenceCreateInfo fenceInfo{};
                fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                fenceInfo.pNext = nullptr;
                fenceInfo.flags = 0u;

                result = vkCreateFence(device, &fenceInfo, nullptr, &cleanup.fence);
                if (result != VK_SUCCESS)
                {
                    return std::unexpected(mapVkResult(result));
                }

                VkSubmitInfo2 submitInfo{};
                submitInfo.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
                submitInfo.pNext                  = nullptr;
                submitInfo.flags                  = 0u;
                submitInfo.commandBufferInfoCount = 1u;
                submitInfo.pCommandBufferInfos    = &cmdSubmitInfo;

                result = vkQueueSubmit2(transferQueue, 1u, &submitInfo, cleanup.fence);
                if (result != VK_SUCCESS)
                {
                    return std::unexpected(mapVkResult(result));
                }

                result = vkWaitForFences(device, 1u, &cleanup.fence, VK_TRUE, UINT64_MAX);
                if (result != VK_SUCCESS)
                {
                    return std::unexpected(mapVkResult(result));
                }
            }

            return {};
        }
    } // namespace rhi
} // namespace voxl
