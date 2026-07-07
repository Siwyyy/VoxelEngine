#pragma once
#include <array>
#include <cstdint>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

namespace voxl
{
    struct Vertex
    {
        glm::vec3 pos;
        glm::vec3 color;

        static VkVertexInputBindingDescription getBindingDescription()
        {
            return {
                .binding   = 0u,
                .stride    = sizeof(Vertex),
                .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
            };
        }

        static std::array<VkVertexInputAttributeDescription, 2> getAttributeDescriptions()
        {
            return std::array{
                VkVertexInputAttributeDescription{
                    .location = 0u,
                    .binding  = 0u,
                    .format   = VK_FORMAT_R32G32B32_SFLOAT,
                    .offset   = static_cast<uint32_t>(offsetof(Vertex, pos)),
                },
                VkVertexInputAttributeDescription{
                    .location = 1u,
                    .binding  = 0u,
                    .format   = VK_FORMAT_R32G32B32_SFLOAT,
                    .offset   = static_cast<uint32_t>(offsetof(Vertex, color)),
                },
            };
        }
    };
} // namespace voxl
