#pragma once

#include <compare>
#include <cstdint>
#include <variant>

namespace voxl
{
    namespace rhi
    {

        template <typename Tag>
        struct ResourceHandle
        {
            uint64_t id;

            static constexpr uint64_t kInvalidId = ~0ULL;

            constexpr ResourceHandle()
                : id(kInvalidId)
            {
            }

            constexpr explicit ResourceHandle(uint64_t rawId)
                : id(rawId)
            {
            }

            constexpr ResourceHandle(uint32_t index, uint32_t generation)
                : id((static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(index))
            {
            }

            [[nodiscard]] constexpr bool isValid() const
            {
                return id != kInvalidId;
            }

            [[nodiscard]] constexpr uint32_t getIndex() const
            {
                return static_cast<uint32_t>(id & 0xFFFFFFFFULL);
            }

            [[nodiscard]] constexpr uint32_t getGeneration() const
            {
                return static_cast<uint32_t>((id >> 32) & 0xFFFFFFFFULL);
            }

            auto operator<=>(const ResourceHandle&) const = default;
        };

        struct BufferTag
        {
        };
        struct TextureTag
        {
        };
        struct SamplerTag
        {
        };
        struct ShaderTag
        {
        };
        struct PipelineTag
        {
        };
        struct FuturePipelineTag
        {
        };
        struct MemoryHeapTag
        {
        };
        struct SwapchainTag
        {
        };
        struct TimelineSemaphoreTag
        {
        };
        struct AccelerationStructureTag
        {
        };

        using BufferHandle                = ResourceHandle<BufferTag>;
        using TextureHandle               = ResourceHandle<TextureTag>;
        using SamplerHandle               = ResourceHandle<SamplerTag>;
        using ShaderHandle                = ResourceHandle<ShaderTag>;
        using PipelineHandle              = ResourceHandle<PipelineTag>;
        using FuturePipelineHandle        = ResourceHandle<FuturePipelineTag>;
        using MemoryHeapHandle            = ResourceHandle<MemoryHeapTag>;
        using SwapchainHandle             = ResourceHandle<SwapchainTag>;
        using TimelineSemaphoreHandle     = ResourceHandle<TimelineSemaphoreTag>;
        using AccelerationStructureHandle = ResourceHandle<AccelerationStructureTag>;

        using ResourceVariant = std::variant<BufferHandle, TextureHandle>;

    } // namespace rhi
} // namespace voxl
