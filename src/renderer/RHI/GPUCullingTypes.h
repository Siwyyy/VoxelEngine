#pragma once

#include <array>
#include <cstdint>

#include <glm/glm.hpp>

namespace voxl
{
    namespace rhi
    {
        namespace CullingFlags
        {
            inline constexpr uint32_t None           = 0u;
            inline constexpr uint32_t DisableFrustum = 1u << 0u;
            inline constexpr uint32_t EnableDistance = 1u << 1u;
        } // namespace CullingFlags

        // Matches std430 ChunkCullData in shaders/culling.comp (binding 0)
        struct alignas(16) ChunkCullData
        {
            glm::vec4 aabbMin{0.0f}; // xyz = world-space AABB min, w = optional flags/unused
            glm::vec4 aabbMax{0.0f}; // xyz = world-space AABB max, w = optional bounding radius
        };

        static_assert(sizeof(ChunkCullData) == 32u, "ChunkCullData must be 32 bytes (std430)");

        // Matches VkDrawIndexedIndirectCommand and std430 DrawCommand in shaders/culling.comp (bindings 1 & 2)
        struct DrawIndexedIndirectCommand
        {
            uint32_t indexCount    = 0u;
            uint32_t instanceCount = 0u;
            uint32_t firstIndex    = 0u;
            int32_t vertexOffset   = 0;
            uint32_t firstInstance = 0u;
        };

        static_assert(sizeof(DrawIndexedIndirectCommand) == 20u, "DrawIndexedIndirectCommand must be 20 bytes");

        // Matches push_constant block in shaders/culling.comp (112 bytes <= 128-byte Vulkan minimum)
        struct alignas(16) CullingPushConstants
        {
            std::array<glm::vec4, 6u> frustumPlanes{}; // xyz = inward unit normal, w = plane distance
            uint32_t objectCount = 0u;
            uint32_t flags       = CullingFlags::None;
            uint32_t padding0    = 0u;
            uint32_t padding1    = 0u;
        };

        static_assert(sizeof(CullingPushConstants) == 112u, "CullingPushConstants must be 112 bytes");
        static_assert(sizeof(CullingPushConstants) <= 128u, "CullingPushConstants must fit in Vulkan 128-byte minimum push constant limit");

        inline constexpr uint32_t CULLING_WORKGROUP_SIZE_X = 64u;
    } // namespace rhi
} // namespace voxl
