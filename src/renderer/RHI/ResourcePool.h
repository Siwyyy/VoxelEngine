#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace voxl
{
    namespace rhi
    {

        template <typename HandleT, typename ResourceT>
        class ResourcePool
        {
        public:
            ResourcePool()  = default;
            ~ResourcePool() = default;

            ResourcePool(const ResourcePool&)                = delete;
            ResourcePool& operator=(const ResourcePool&)     = delete;
            ResourcePool(ResourcePool&&) noexcept            = default;
            ResourcePool& operator=(ResourcePool&&) noexcept = default;

            HandleT insert(ResourceT&& resource)
            {
                if (!m_freeList.empty())
                {
                    const uint32_t index = m_freeList.back();
                    m_freeList.pop_back();

                    Slot& slot    = m_slots[index];
                    slot.resource = std::move(resource);
                    slot.occupied = true;
                    return HandleT(index, slot.generation);
                }

                const uint32_t index = static_cast<uint32_t>(m_slots.size());
                m_slots.push_back(Slot{std::move(resource), 1u, true});
                return HandleT(index, 1u);
            }

            [[nodiscard]] ResourceT* get(HandleT handle)
            {
                if (!handle.isValid())
                {
                    return nullptr;
                }

                const uint32_t index = handle.getIndex();
                if (index >= m_slots.size())
                {
                    return nullptr;
                }

                Slot& slot = m_slots[index];
                if (!slot.occupied || slot.generation != handle.getGeneration())
                {
                    return nullptr;
                }

                return &slot.resource;
            }

            [[nodiscard]] const ResourceT* get(HandleT handle) const
            {
                if (!handle.isValid())
                {
                    return nullptr;
                }

                const uint32_t index = handle.getIndex();
                if (index >= m_slots.size())
                {
                    return nullptr;
                }

                const Slot& slot = m_slots[index];
                if (!slot.occupied || slot.generation != handle.getGeneration())
                {
                    return nullptr;
                }

                return &slot.resource;
            }

            std::optional<ResourceT> remove(HandleT handle)
            {
                if (!handle.isValid())
                {
                    return std::nullopt;
                }

                const uint32_t index = handle.getIndex();
                if (index >= m_slots.size())
                {
                    return std::nullopt;
                }

                Slot& slot = m_slots[index];
                if (!slot.occupied || slot.generation != handle.getGeneration())
                {
                    return std::nullopt;
                }

                std::optional<ResourceT> removed(std::move(slot.resource));
                slot.resource = ResourceT{};
                slot.occupied = false;
                ++slot.generation;
                if (slot.generation == 0u)
                {
                    slot.generation = 1u;
                }
                m_freeList.push_back(index);
                return removed;
            }

            [[nodiscard]] bool isValid(HandleT handle) const
            {
                return get(handle) != nullptr;
            }

            void clear()
            {
                m_slots.clear();
                m_freeList.clear();
            }

        private:
            struct Slot
            {
                ResourceT resource{};
                uint32_t generation = 1u;
                bool occupied       = false;
            };

            std::vector<Slot> m_slots;
            std::vector<uint32_t> m_freeList;
        };

    } // namespace rhi
} // namespace voxl
