#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

#include <vulkan/vulkan.h>

#include "../Result.h"

namespace voxl
{
    namespace rhi
    {
        struct BindlessHeapConfig
        {
            uint32_t maxStorageBuffers = 4096u;
            uint32_t maxSampledImages  = 1024u;
            uint32_t maxStorageImages  = 512u;
        };

        class VulkanBindless final
        {
        public:
            static constexpr uint32_t INVALID_BINDLESS_INDEX = UINT32_MAX;
            static constexpr uint32_t STORAGE_BUFFER_BINDING = 0u;
            static constexpr uint32_t SAMPLED_IMAGE_BINDING  = 1u;
            static constexpr uint32_t STORAGE_IMAGE_BINDING  = 2u;

            VulkanBindless() = default;
            ~VulkanBindless();

            VulkanBindless(const VulkanBindless&)            = delete;
            VulkanBindless& operator=(const VulkanBindless&) = delete;

            [[nodiscard]] Result<void> initialize(VkPhysicalDevice physicalDevice,
                                                  VkDevice device,
                                                  const BindlessHeapConfig& config = {});
            void destroy();

            // Binding 0: Storage Buffers (MegaBuffer, chunk/instance SSBOs, indirect/count buffers)
            [[nodiscard]] uint32_t registerStorageBuffer(VkBuffer buffer,
                                                         VkDeviceSize offset = 0u,
                                                         VkDeviceSize range  = VK_WHOLE_SIZE);
            void unregisterStorageBuffer(uint32_t index);

            // Binding 1: Combined Image Samplers (render targets, shadow maps, Hi-Z)
            [[nodiscard]] uint32_t registerSampledImage(VkImageView imageView,
                                                        VkSampler sampler,
                                                        VkImageLayout imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            void unregisterSampledImage(uint32_t index);

            // Binding 2: Storage Images (compute, post-processing, GI targets)
            [[nodiscard]] uint32_t registerStorageImage(VkImageView imageView,
                                                        VkImageLayout imageLayout = VK_IMAGE_LAYOUT_GENERAL);
            void unregisterStorageImage(uint32_t index);

            [[nodiscard]] VkDescriptorSetLayout getDescriptorSetLayout() const { return m_setLayout; }
            [[nodiscard]] VkDescriptorSet getDescriptorSet() const { return m_descriptorSet; }
            [[nodiscard]] bool isInitialized() const { return m_descriptorSet != VK_NULL_HANDLE; }

            [[nodiscard]] uint32_t getMaxStorageBuffers() const { return m_storageBufferSlots.capacity; }
            [[nodiscard]] uint32_t getMaxSampledImages() const { return m_sampledImageSlots.capacity; }
            [[nodiscard]] uint32_t getMaxStorageImages() const { return m_storageImageSlots.capacity; }

        private:
            struct SlotPool
            {
                uint32_t capacity = 0u;
                uint32_t nextSlot = 0u;
                std::vector<uint32_t> freeList;
                std::vector<uint8_t> occupied;

                void reset(uint32_t newCapacity);
                [[nodiscard]] uint32_t allocate();
                void release(uint32_t index);
            };

            VkDevice m_device                 = VK_NULL_HANDLE;
            VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
            VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
            VkDescriptorSet m_descriptorSet   = VK_NULL_HANDLE;

            SlotPool m_storageBufferSlots;
            SlotPool m_sampledImageSlots;
            SlotPool m_storageImageSlots;

            std::mutex m_mutex;
        };
    } // namespace rhi
} // namespace voxl
