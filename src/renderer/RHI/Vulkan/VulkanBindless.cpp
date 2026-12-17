#include "VulkanBindless.h"

#include <algorithm>
#include <array>

namespace voxl
{
    namespace rhi
    {
        void VulkanBindless::SlotPool::reset(uint32_t newCapacity)
        {
            capacity = newCapacity;
            nextSlot = 0u;
            freeList.clear();
            occupied.assign(newCapacity, 0u);
        }

        uint32_t VulkanBindless::SlotPool::allocate()
        {
            uint32_t slot = INVALID_BINDLESS_INDEX;
            if (!freeList.empty())
            {
                slot = freeList.back();
                freeList.pop_back();
            }
            else if (nextSlot < capacity)
            {
                slot = nextSlot++;
            }

            if (slot != INVALID_BINDLESS_INDEX)
            {
                occupied[slot] = 1u;
            }
            return slot;
        }

        void VulkanBindless::SlotPool::release(uint32_t index)
        {
            if (index >= capacity || occupied[index] == 0u)
            {
                return;
            }
            occupied[index] = 0u;
            freeList.push_back(index);
        }

        VulkanBindless::~VulkanBindless()
        {
            destroy();
        }

        Result<void> VulkanBindless::initialize(VkPhysicalDevice physicalDevice,
                                                VkDevice device,
                                                const BindlessHeapConfig& config)
        {
            if (physicalDevice == VK_NULL_HANDLE || device == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::InvalidHandle);
            }

            destroy();

            // Query actual hardware descriptor indexing limits so we never exceed GPU capabilities.
            VkPhysicalDeviceDescriptorIndexingProperties indexingProps{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES,
            };
            VkPhysicalDeviceProperties2 props2{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                .pNext = &indexingProps,
            };
            vkGetPhysicalDeviceProperties2(physicalDevice, &props2);

            const uint32_t hwMaxStorageBuffers = std::min(
                indexingProps.maxDescriptorSetUpdateAfterBindStorageBuffers,
                indexingProps.maxPerStageDescriptorUpdateAfterBindStorageBuffers);

            const uint32_t hwMaxSampledImages = std::min({
                indexingProps.maxDescriptorSetUpdateAfterBindSampledImages,
                indexingProps.maxPerStageDescriptorUpdateAfterBindSampledImages,
                indexingProps.maxDescriptorSetUpdateAfterBindSamplers,
                indexingProps.maxPerStageDescriptorUpdateAfterBindSamplers,
            });

            const uint32_t hwMaxStorageImages = std::min(
                indexingProps.maxDescriptorSetUpdateAfterBindStorageImages,
                indexingProps.maxPerStageDescriptorUpdateAfterBindStorageImages);

            const uint32_t storageBufferCount = std::min(config.maxStorageBuffers, hwMaxStorageBuffers);
            const uint32_t sampledImageCount  = std::min(config.maxSampledImages, hwMaxSampledImages);
            const uint32_t storageImageCount  = std::min(config.maxStorageImages, hwMaxStorageImages);

            if (storageBufferCount == 0u || sampledImageCount == 0u || storageImageCount == 0u)
            {
                return std::unexpected(RHIError::NotSupported);
            }

            m_device = device;

            const std::array<VkDescriptorPoolSize, 3u> poolSizes = {
                VkDescriptorPoolSize{
                    .type            = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    .descriptorCount = storageBufferCount,
                },
                VkDescriptorPoolSize{
                    .type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .descriptorCount = sampledImageCount,
                },
                VkDescriptorPoolSize{
                    .type            = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    .descriptorCount = storageImageCount,
                },
            };

            const VkDescriptorPoolCreateInfo poolInfo{
                .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                .flags         = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
                .maxSets       = 1u,
                .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
                .pPoolSizes    = poolSizes.data(),
            };

            if (vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_descriptorPool) != VK_SUCCESS)
            {
                destroy();
                return std::unexpected(RHIError::InitializationFailed);
            }

            const std::array<VkDescriptorSetLayoutBinding, 3u> bindings = {
                VkDescriptorSetLayoutBinding{
                    .binding         = STORAGE_BUFFER_BINDING,
                    .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    .descriptorCount = storageBufferCount,
                    .stageFlags      = VK_SHADER_STAGE_ALL,
                },
                VkDescriptorSetLayoutBinding{
                    .binding         = SAMPLED_IMAGE_BINDING,
                    .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .descriptorCount = sampledImageCount,
                    .stageFlags      = VK_SHADER_STAGE_ALL,
                },
                VkDescriptorSetLayoutBinding{
                    .binding         = STORAGE_IMAGE_BINDING,
                    .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                    .descriptorCount = storageImageCount,
                    .stageFlags      = VK_SHADER_STAGE_ALL,
                },
            };

            constexpr VkDescriptorBindingFlags bindlessFlags =
                VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;

            const std::array<VkDescriptorBindingFlags, 3u> bindingFlags = {
                bindlessFlags,
                bindlessFlags,
                bindlessFlags,
            };

            const VkDescriptorSetLayoutBindingFlagsCreateInfo bindingFlagsInfo{
                .sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
                .bindingCount  = static_cast<uint32_t>(bindingFlags.size()),
                .pBindingFlags = bindingFlags.data(),
            };

            const VkDescriptorSetLayoutCreateInfo layoutInfo{
                .sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                .pNext        = &bindingFlagsInfo,
                .flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,
                .bindingCount = static_cast<uint32_t>(bindings.size()),
                .pBindings    = bindings.data(),
            };

            if (vkCreateDescriptorSetLayout(m_device, &layoutInfo, nullptr, &m_setLayout) != VK_SUCCESS)
            {
                destroy();
                return std::unexpected(RHIError::InitializationFailed);
            }

            const VkDescriptorSetAllocateInfo allocInfo{
                .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                .descriptorPool     = m_descriptorPool,
                .descriptorSetCount = 1u,
                .pSetLayouts        = &m_setLayout,
            };

            if (vkAllocateDescriptorSets(m_device, &allocInfo, &m_descriptorSet) != VK_SUCCESS)
            {
                destroy();
                return std::unexpected(RHIError::InitializationFailed);
            }

            std::scoped_lock lock(m_mutex);
            m_storageBufferSlots.reset(storageBufferCount);
            m_sampledImageSlots.reset(sampledImageCount);
            m_storageImageSlots.reset(storageImageCount);

            return {};
        }

        void VulkanBindless::destroy()
        {
            std::scoped_lock lock(m_mutex);

            if (m_device != VK_NULL_HANDLE)
            {
                if (m_setLayout != VK_NULL_HANDLE)
                {
                    vkDestroyDescriptorSetLayout(m_device, m_setLayout, nullptr);
                    m_setLayout = VK_NULL_HANDLE;
                }
                if (m_descriptorPool != VK_NULL_HANDLE)
                {
                    vkDestroyDescriptorPool(m_device, m_descriptorPool, nullptr);
                    m_descriptorPool = VK_NULL_HANDLE;
                }
            }

            m_descriptorSet = VK_NULL_HANDLE;
            m_device        = VK_NULL_HANDLE;

            m_storageBufferSlots.reset(0u);
            m_sampledImageSlots.reset(0u);
            m_storageImageSlots.reset(0u);
        }

        uint32_t VulkanBindless::registerStorageBuffer(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range)
        {
            if (buffer == VK_NULL_HANDLE || m_device == VK_NULL_HANDLE || m_descriptorSet == VK_NULL_HANDLE)
            {
                return INVALID_BINDLESS_INDEX;
            }

            std::scoped_lock lock(m_mutex);
            const uint32_t slot = m_storageBufferSlots.allocate();
            if (slot == INVALID_BINDLESS_INDEX)
            {
                return INVALID_BINDLESS_INDEX;
            }

            const VkDescriptorBufferInfo bufferInfo{
                .buffer = buffer,
                .offset = offset,
                .range  = range,
            };

            const VkWriteDescriptorSet write{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_descriptorSet,
                .dstBinding      = STORAGE_BUFFER_BINDING,
                .dstArrayElement = slot,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo     = &bufferInfo,
            };

            vkUpdateDescriptorSets(m_device, 1u, &write, 0u, nullptr);
            return slot;
        }

        void VulkanBindless::unregisterStorageBuffer(uint32_t index)
        {
            std::scoped_lock lock(m_mutex);
            m_storageBufferSlots.release(index);
        }

        uint32_t VulkanBindless::registerSampledImage(VkImageView imageView, VkSampler sampler, VkImageLayout imageLayout)
        {
            if (imageView == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE || m_device == VK_NULL_HANDLE || m_descriptorSet == VK_NULL_HANDLE)
            {
                return INVALID_BINDLESS_INDEX;
            }

            std::scoped_lock lock(m_mutex);
            const uint32_t slot = m_sampledImageSlots.allocate();
            if (slot == INVALID_BINDLESS_INDEX)
            {
                return INVALID_BINDLESS_INDEX;
            }

            const VkDescriptorImageInfo imageInfo{
                .sampler     = sampler,
                .imageView   = imageView,
                .imageLayout = imageLayout,
            };

            const VkWriteDescriptorSet write{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_descriptorSet,
                .dstBinding      = SAMPLED_IMAGE_BINDING,
                .dstArrayElement = slot,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo      = &imageInfo,
            };

            vkUpdateDescriptorSets(m_device, 1u, &write, 0u, nullptr);
            return slot;
        }

        void VulkanBindless::unregisterSampledImage(uint32_t index)
        {
            std::scoped_lock lock(m_mutex);
            m_sampledImageSlots.release(index);
        }

        uint32_t VulkanBindless::registerStorageImage(VkImageView imageView, VkImageLayout imageLayout)
        {
            if (imageView == VK_NULL_HANDLE || m_device == VK_NULL_HANDLE || m_descriptorSet == VK_NULL_HANDLE)
            {
                return INVALID_BINDLESS_INDEX;
            }

            std::scoped_lock lock(m_mutex);
            const uint32_t slot = m_storageImageSlots.allocate();
            if (slot == INVALID_BINDLESS_INDEX)
            {
                return INVALID_BINDLESS_INDEX;
            }

            const VkDescriptorImageInfo imageInfo{
                .sampler     = VK_NULL_HANDLE,
                .imageView   = imageView,
                .imageLayout = imageLayout,
            };

            const VkWriteDescriptorSet write{
                .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet          = m_descriptorSet,
                .dstBinding      = STORAGE_IMAGE_BINDING,
                .dstArrayElement = slot,
                .descriptorCount = 1u,
                .descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                .pImageInfo      = &imageInfo,
            };

            vkUpdateDescriptorSets(m_device, 1u, &write, 0u, nullptr);
            return slot;
        }

        void VulkanBindless::unregisterStorageImage(uint32_t index)
        {
            std::scoped_lock lock(m_mutex);
            m_storageImageSlots.release(index);
        }
    } // namespace rhi
} // namespace voxl
