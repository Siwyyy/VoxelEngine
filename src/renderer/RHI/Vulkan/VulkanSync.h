#pragma once

#include "../RHIError.h"
#include "../Result.h"

#include <cstdint>
#include <vma/vk_mem_alloc.h>
#include <vulkan/vulkan.h>

namespace voxl
{
    namespace rhi
    {
        class VulkanTimelineSemaphore
        {
        public:
            VulkanTimelineSemaphore() = default;
            ~VulkanTimelineSemaphore();

            VulkanTimelineSemaphore(const VulkanTimelineSemaphore&)            = delete;
            VulkanTimelineSemaphore& operator=(const VulkanTimelineSemaphore&) = delete;

            VulkanTimelineSemaphore(VulkanTimelineSemaphore&& other) noexcept;
            VulkanTimelineSemaphore& operator=(VulkanTimelineSemaphore&& other) noexcept;

            Result<void> create(VkDevice device, uint64_t initialValue = 0u);
            void destroy();

            Result<void> wait(uint64_t value, uint64_t timeoutNs = UINT64_MAX) const;
            Result<void> signal(uint64_t value) const;
            Result<uint64_t> getCounterValue() const;

            [[nodiscard]] VkSemaphore getHandle() const { return m_semaphore; }
            [[nodiscard]] bool isValid() const { return m_semaphore != VK_NULL_HANDLE; }

        private:
            VkDevice m_device       = VK_NULL_HANDLE;
            VkSemaphore m_semaphore = VK_NULL_HANDLE;
        };

        struct BufferQueueTransferDesc
        {
            VkBuffer buffer                = VK_NULL_HANDLE;
            uint64_t offset                = 0u;
            uint64_t size                  = VK_WHOLE_SIZE;
            uint32_t srcQueueFamily        = VK_QUEUE_FAMILY_IGNORED;
            uint32_t dstQueueFamily        = VK_QUEUE_FAMILY_IGNORED;
            VkPipelineStageFlags2 srcStage = VK_PIPELINE_STAGE_2_NONE;
            VkAccessFlags2 srcAccess       = VK_ACCESS_2_NONE;
            VkPipelineStageFlags2 dstStage = VK_PIPELINE_STAGE_2_NONE;
            VkAccessFlags2 dstAccess       = VK_ACCESS_2_NONE;
        };

        struct ImageQueueTransferDesc
        {
            VkImage image = VK_NULL_HANDLE;
            VkImageSubresourceRange subresourceRange{};
            VkImageLayout oldLayout        = VK_IMAGE_LAYOUT_UNDEFINED;
            VkImageLayout newLayout        = VK_IMAGE_LAYOUT_UNDEFINED;
            uint32_t srcQueueFamily        = VK_QUEUE_FAMILY_IGNORED;
            uint32_t dstQueueFamily        = VK_QUEUE_FAMILY_IGNORED;
            VkPipelineStageFlags2 srcStage = VK_PIPELINE_STAGE_2_NONE;
            VkAccessFlags2 srcAccess       = VK_ACCESS_2_NONE;
            VkPipelineStageFlags2 dstStage = VK_PIPELINE_STAGE_2_NONE;
            VkAccessFlags2 dstAccess       = VK_ACCESS_2_NONE;
        };

        namespace VulkanQueueTransfer
        {
            void recordBufferRelease(VkCommandBuffer srcCmd, const BufferQueueTransferDesc& desc);
            void recordBufferAcquire(VkCommandBuffer dstCmd, const BufferQueueTransferDesc& desc);

            void recordImageRelease(VkCommandBuffer srcCmd, const ImageQueueTransferDesc& desc);
            void recordImageAcquire(VkCommandBuffer dstCmd, const ImageQueueTransferDesc& desc);

            void recordImageLayoutTransition(
                VkCommandBuffer cmd,
                VkImage image,
                VkImageAspectFlags aspectMask,
                VkImageLayout oldLayout,
                VkImageLayout newLayout,
                VkPipelineStageFlags2 srcStage,
                VkAccessFlags2 srcAccess,
                VkPipelineStageFlags2 dstStage,
                VkAccessFlags2 dstAccess);
        } // namespace VulkanQueueTransfer

        class VulkanStagingTransfer
        {
        public:
            static Result<void> recordBufferUpload(
                VkCommandBuffer cmd,
                VkBuffer stagingBuffer,
                uint64_t srcOffset,
                VkBuffer dstBuffer,
                uint64_t dstOffset,
                uint64_t sizeBytes);

            static Result<void> uploadBufferImmediate(
                VkDevice device,
                VmaAllocator allocator,
                VkQueue transferQueue,
                VkCommandPool transferPool,
                VkBuffer dstBuffer,
                uint64_t dstOffset,
                const void* data,
                uint64_t sizeBytes,
                VulkanTimelineSemaphore* timelineSem = nullptr,
                uint64_t* timelineCounter            = nullptr);
        };
    } // namespace rhi
} // namespace voxl
