#pragma once
#include <array>

#include "Vertex.h"

namespace voxl
{
    class VoxelMesh
    {
    public:
        // Sześcian o wymiarach 1x1x1 ze środkiem w punkcie (0,0,0)
        static constexpr std::array<Vertex, 8> vertices = {
            {
                // Przód
                {.pos = {-0.5f, -0.5f, 0.5f}, .color = {1.0f, 0.0f, 0.0f}},
                {.pos = {0.5f, -0.5f, 0.5f}, .color = {0.0f, 1.0f, 0.0f}},
                {.pos = {0.5f, 0.5f, 0.5f}, .color = {0.0f, 0.0f, 1.0f}},
                {.pos = {-0.5f, 0.5f, 0.5f}, .color = {1.0f, 1.0f, 1.0f}},

                // Tył
                {.pos = {-0.5f, -0.5f, -0.5f}, .color = {1.0f, 0.0f, 0.0f}},
                {.pos = {0.5f, -0.5f, -0.5f}, .color = {0.0f, 1.0f, 0.0f}},
                {.pos = {0.5f, 0.5f, -0.5f}, .color = {0.0f, 0.0f, 1.0f}},
                {.pos = {-0.5f, 0.5f, -0.5f}, .color = {1.0f, 1.0f, 1.0f}}
            }
        };

        static constexpr std::array<uint16_t, 36> indices = {
            {
                0u, 1u, 2u, 2u, 3u, 0u, // Przód
                1u, 5u, 6u, 6u, 2u, 1u, // Prawa
                5u, 4u, 7u, 7u, 6u, 5u, // Tył
                4u, 0u, 3u, 3u, 7u, 4u, // Lewa
                3u, 2u, 6u, 6u, 7u, 3u, // Góra
                4u, 5u, 1u, 1u, 0u, 4u // Dół
            }
        };
    };
} // namespace voxl
