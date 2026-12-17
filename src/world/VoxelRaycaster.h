#pragma once

#include <optional>

#include <glm/glm.hpp>

#include "Chunk.h"
#include "WorldTypes.h"

namespace voxl
{
    class ChunkManager;

    /**
     * @brief Result of a voxel DDA raycast hit against solid blocks.
     */
    struct RaycastHit
    {
        glm::ivec3 hitPos{};
        glm::ivec3 placePos{};
        Block block{};
    };

    /**
     * @brief Performs 3D DDA voxel raycasting against loaded chunks.
     */
    class VoxelRaycaster
    {
    public:
        [[nodiscard]] static std::optional<RaycastHit> castRay(const ChunkManager& chunkManager,
                                                               const glm::vec3& cameraPos,
                                                               const glm::vec3& cameraFront,
                                                               float maxDistanceVoxels = MAX_INTERACTION_DISTANCE_VOXELS);
    };
} // namespace voxl
