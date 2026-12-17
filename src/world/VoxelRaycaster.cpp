#include "VoxelRaycaster.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "ChunkManager.h"

namespace voxl
{
    namespace
    {
        struct RayAxisState
        {
            int32_t step = 0;
            float tDelta = std::numeric_limits<float>::max();
            float tMax   = std::numeric_limits<float>::max();
        };

        [[nodiscard]] RayAxisState initAxisState(const float startCoord,
                                                 const float dirComponent,
                                                 const int32_t voxelCoord) noexcept
        {
            if (dirComponent == 0.0f)
            {
                return {};
            }

            const int32_t step       = (dirComponent > 0.0f) ? 1 : -1;
            const float nextBoundary = static_cast<float>(voxelCoord) + (step > 0 ? 1.0f : 0.0f);
            return {
                .step   = step,
                .tDelta = std::abs(1.0f / dirComponent),
                .tMax   = (nextBoundary - startCoord) / dirComponent,
            };
        }

        [[nodiscard]] size_t selectNextAxis(const std::array<RayAxisState, 3>& axes) noexcept
        {
            if (axes[0].tMax < axes[1].tMax)
            {
                return (axes[0].tMax < axes[2].tMax) ? 0u : 2u;
            }
            return (axes[1].tMax < axes[2].tMax) ? 1u : 2u;
        }
    } // namespace

    std::optional<RaycastHit> VoxelRaycaster::castRay(const ChunkManager& chunkManager,
                                                      const glm::vec3& cameraPos,
                                                      const glm::vec3& cameraFront,
                                                      const float maxDistanceVoxels)
    {
        if (glm::dot(cameraFront, cameraFront) <= 0.0f)
        {
            return std::nullopt;
        }

        const glm::vec3 rayStart = worldToVoxel(cameraPos);
        const glm::vec3 rayDir   = glm::normalize(cameraFront);

        glm::ivec3 voxel{
            static_cast<int32_t>(std::floor(rayStart.x)),
            static_cast<int32_t>(std::floor(rayStart.y)),
            static_cast<int32_t>(std::floor(rayStart.z)),
        };

        std::array<RayAxisState, 3> axes{};
        for (size_t axis = 0u; axis < 3u; ++axis)
        {
            const auto glmAxis = static_cast<glm::length_t>(axis);
            axes[axis]         = initAxisState(rayStart[glmAxis], rayDir[glmAxis], voxel[glmAxis]);
        }

        glm::ivec3 lastStepNormal{0};

        for (int32_t i = 0; i < MAX_RAYCAST_STEPS; ++i)
        {
            const float currentDist = std::min({axes[0].tMax, axes[1].tMax, axes[2].tMax});
            if (currentDist > maxDistanceVoxels)
            {
                break;
            }

            const Block block = chunkManager.getBlockAt(voxel.x, voxel.y, voxel.z);
            if (block.type != BlockType::Air)
            {
                return RaycastHit{
                    .hitPos   = voxel,
                    .placePos = voxel - lastStepNormal,
                    .block    = block,
                };
            }

            const size_t nextAxis = selectNextAxis(axes);
            const auto glmAxis    = static_cast<glm::length_t>(nextAxis);
            voxel[glmAxis] += axes[nextAxis].step;
            axes[nextAxis].tMax += axes[nextAxis].tDelta;

            lastStepNormal          = glm::ivec3(0);
            lastStepNormal[glmAxis] = axes[nextAxis].step;
        }

        return std::nullopt;
    }
} // namespace voxl
