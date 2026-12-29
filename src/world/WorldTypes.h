#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

#include "Chunk.h"

namespace voxl
{
    inline constexpr float VOXEL_SIZE                         = 0.05f;
    inline constexpr float CHUNK_PHYSICAL_SIZE                = static_cast<float>(Chunk::CHUNK_SIZE) * VOXEL_SIZE;
    inline constexpr float MAX_INTERACTION_DISTANCE_VOXELS    = 60.0f;
    inline constexpr int32_t MAX_RAYCAST_STEPS                = 200;
    inline constexpr uint64_t GARBAGE_COLLECTION_DELAY_FRAMES = 3u;
    inline constexpr float CHUNK_UPDATE_INTERVAL              = 0.1f;
    inline constexpr int32_t CHUNK_LOAD_RADIUS_PADDING        = 2;

    /**
     * @brief Grid coordinate identifying a chunk in 3D chunk space.
     */
    struct ChunkCoord
    {
        int32_t x = 0;
        int32_t y = 0;
        int32_t z = 0;

        bool operator==(const ChunkCoord& other) const = default;
        [[nodiscard]] constexpr ChunkCoord operator+(const ChunkCoord& other) const noexcept
        {
            return ChunkCoord{
                .x = x + other.x,
                .y = y + other.y,
                .z = z + other.z};
        }
    };

    /**
     * @brief Hash functor for ChunkCoord keys in unordered containers.
     */
    struct ChunkCoordHash
    {
        [[nodiscard]] size_t operator()(const ChunkCoord& coord) const noexcept
        {
            size_t seed = std::hash<int32_t>{}(coord.x);
            seed ^= std::hash<int32_t>{}(coord.y) + 0x9e3779b9u + (seed << 6u) + (seed >> 2u);
            seed ^= std::hash<int32_t>{}(coord.z) + 0x9e3779b9u + (seed << 6u) + (seed >> 2u);
            return seed;
        }
    };

    /**
     * @brief Neighbor direction descriptor matching Chunk::m_neighbors indices (X-, X+, Y-, Y+, Z-, Z+).
     */
    struct NeighborDirection
    {
        ChunkCoord offset;
        int32_t thisSide;
        int32_t oppositeSide;
    };

    inline constexpr std::array<NeighborDirection, 6> NEIGHBOR_DIRECTIONS = {
        {
            {.offset = {.x = -1, .y = 0, .z = 0}, .thisSide = 0, .oppositeSide = 1},
            {.offset = {.x = 1, .y = 0, .z = 0}, .thisSide = 1, .oppositeSide = 0},
            {.offset = {.x = 0, .y = -1, .z = 0}, .thisSide = 2, .oppositeSide = 3},
            {.offset = {.x = 0, .y = 1, .z = 0}, .thisSide = 3, .oppositeSide = 2},
            {.offset = {.x = 0, .y = 0, .z = -1}, .thisSide = 4, .oppositeSide = 5},
            {.offset = {.x = 0, .y = 0, .z = 1}, .thisSide = 5, .oppositeSide = 4},
        }};

    /**
     * @brief Performs integer floor division toward negative infinity.
     */
    [[nodiscard]] constexpr int32_t floorDiv(const int32_t value, const int32_t divisor) noexcept
    {
        const int32_t quotient  = value / divisor;
        const int32_t remainder = value % divisor;
        if (remainder != 0 && ((remainder < 0) != (divisor < 0)))
        {
            return quotient - 1;
        }
        return quotient;
    }

    /**
     * @brief Converts world-space coordinates (meters) to continuous voxel-space coordinates.
     */
    [[nodiscard]] inline glm::vec3 worldToVoxel(const glm::vec3& worldPos) noexcept
    {
        return worldPos / VOXEL_SIZE;
    }

    /**
     * @brief Converts world-space coordinates (meters) to discrete integer voxel coordinates.
     */
    [[nodiscard]] inline glm::ivec3 worldToVoxelCoord(const glm::vec3& worldPos) noexcept
    {
        const glm::vec3 voxel = worldToVoxel(worldPos);
        return {
            static_cast<int32_t>(std::floor(voxel.x)),
            static_cast<int32_t>(std::floor(voxel.y)),
            static_cast<int32_t>(std::floor(voxel.z)),
        };
    }

    /**
     * @brief Converts integer voxel coordinates to the owning chunk's ChunkCoord.
     */
    [[nodiscard]] constexpr ChunkCoord voxelToChunkCoord(const int32_t x, const int32_t y, const int32_t z) noexcept
    {
        constexpr auto chunkSize = static_cast<int32_t>(Chunk::CHUNK_SIZE);
        return {
            .x = floorDiv(x, chunkSize),
            .y = floorDiv(y, chunkSize),
            .z = floorDiv(z, chunkSize),
        };
    }

    /**
     * @brief Converts continuous voxel-space coordinates to the owning chunk's ChunkCoord.
     */
    [[nodiscard]] inline ChunkCoord voxelToChunkCoord(const glm::vec3& voxelPos) noexcept
    {
        constexpr auto chunkSize = static_cast<float>(Chunk::CHUNK_SIZE);
        return {
            .x = static_cast<int32_t>(std::floor(voxelPos.x / chunkSize)),
            .y = static_cast<int32_t>(std::floor(voxelPos.y / chunkSize)),
            .z = static_cast<int32_t>(std::floor(voxelPos.z / chunkSize)),
        };
    }

    /**
     * @brief Converts world-space coordinates (meters) directly to the owning chunk's ChunkCoord.
     */
    [[nodiscard]] inline ChunkCoord worldToChunkCoord(const glm::vec3& worldPos) noexcept
    {
        return voxelToChunkCoord(worldToVoxel(worldPos));
    }

    /**
     * @brief Converts global integer voxel coordinates to chunk-local coordinates in [0, CHUNK_SIZE - 1].
     */
    [[nodiscard]] constexpr glm::ivec3 voxelToLocalCoord(const int32_t x,
                                                         const int32_t y,
                                                         const int32_t z,
                                                         const ChunkCoord& chunkCoord) noexcept
    {
        constexpr auto chunkSize = static_cast<int32_t>(Chunk::CHUNK_SIZE);
        return {
            x - chunkCoord.x * chunkSize,
            y - chunkCoord.y * chunkSize,
            z - chunkCoord.z * chunkSize,
        };
    }

    /**
     * @brief Returns the world-space center (meters) of a chunk given its ChunkCoord.
     */
    [[nodiscard]] inline glm::vec3 chunkToWorldCenter(const ChunkCoord& coord) noexcept
    {
        return {
            (static_cast<float>(coord.x) + 0.5f) * CHUNK_PHYSICAL_SIZE,
            (static_cast<float>(coord.y) + 0.5f) * CHUNK_PHYSICAL_SIZE,
            (static_cast<float>(coord.z) + 0.5f) * CHUNK_PHYSICAL_SIZE,
        };
    }

    /**
     * @brief Returns the world-space center (meters) of an existing Chunk instance.
     */
    [[nodiscard]] inline glm::vec3 chunkToWorldCenter(const Chunk& chunk) noexcept
    {
        return (chunk.getPosition() + glm::vec3(static_cast<float>(Chunk::CHUNK_SIZE) * 0.5f)) * VOXEL_SIZE;
    }

    /**
     * @brief Builds the canonical binary file path for a chunk within the specified world directory.
     */
    [[nodiscard]] inline std::string makeChunkFilePath(const std::string_view worldPath, const ChunkCoord& coord)
    {
        const bool needsSeparator = !worldPath.empty() && worldPath.back() != '/' && worldPath.back() != '\\';
        return std::format("{}{}chunk_{}_{}_{}.bin", worldPath, needsSeparator ? "/" : "", coord.x, coord.y, coord.z);
    }

    /**
     * @brief Tests whether a chunk falls within the active cylindrical loading boundaries around center.
     */
    [[nodiscard]] constexpr bool isChunkInRange(const ChunkCoord& coord,
                                                const ChunkCoord& center,
                                                const int32_t renderDistance) noexcept
    {
        const int64_t dx     = static_cast<int64_t>(coord.x) - center.x;
        const int64_t dy     = static_cast<int64_t>(coord.y) - center.y;
        const int64_t dz     = static_cast<int64_t>(coord.z) - center.z;
        const int64_t radius = static_cast<int64_t>(renderDistance) + CHUNK_LOAD_RADIUS_PADDING;
        const int64_t r2     = radius * radius;
        const bool inCylX    = (dy * dy + dz * dz) <= r2;
        const bool inCylZ    = (dx * dx + dy * dy) <= r2;
        return inCylX && inCylZ;
    }
} // namespace voxl
