#include "World.h"

#include <exception>
#include <filesystem>
#include <optional>
#include <print>

#include "VoxelRaycaster.h"
#include "WorldTypes.h"

namespace voxl
{
    World::World(VulkanContext* context) : m_chunkManager(context)
    {
        loadWorld();

        std::println("Initializing World Manager (render distance: {})...", m_renderDistance);
    }

    World::~World() noexcept // NOLINT(bugprone-exception-escape)
    {
        try
        {
            saveWorld();
        }
        catch (const std::exception& e)
        {
            std::println(stderr, "Exception while saving world in destructor: {}", e.what());
        }
        catch (...)
        {
            std::println(stderr, "Unknown exception while saving world in destructor.");
        }
    }

    void World::update(const glm::vec3& cameraPos, const glm::vec3& cameraFront, const float deltaTime)
    {
        m_updateTimer += deltaTime;
        bool shouldStreamChunks = false;
        if (m_updateTimer >= CHUNK_UPDATE_INTERVAL)
        {
            m_updateTimer      = 0.0f;
            shouldStreamChunks = true;
        }

        m_chunkManager.update(cameraPos, cameraFront, m_worldPath, m_renderDistance, m_memoryLimitGB, shouldStreamChunks);
    }

    void World::processPlayerInteraction(const glm::vec3& cameraPos,
                                         const glm::vec3& cameraFront,
                                         const bool leftClick,
                                         const bool rightClick)
    {
        if (!leftClick && !rightClick)
        {
            return;
        }

        const std::optional<RaycastHit> hit = VoxelRaycaster::castRay(m_chunkManager, cameraPos, cameraFront);
        if (!hit.has_value())
        {
            return;
        }

        if (leftClick)
        {
            m_chunkManager.setBlockAt(hit->hitPos.x, hit->hitPos.y, hit->hitPos.z, Block(BlockType::Air));
        }
        else if (rightClick)
        {
            const glm::ivec3 cameraVoxel = worldToVoxelCoord(cameraPos);
            if (hit->placePos != cameraVoxel)
            {
                m_chunkManager.setBlockAt(hit->placePos.x, hit->placePos.y, hit->placePos.z, Block(BlockType::Stone));
            }
        }
    }

    void World::saveWorld()
    {
        m_chunkManager.shutdown(m_worldPath);
        m_updateTimer = 0.0f;
    }

    void World::loadWorld()
    {
        std::filesystem::create_directories(m_worldPath);
        m_updateTimer = 0.0f;
        m_chunkManager.initializeThreadPool();
    }

    void World::changeWorld(const std::string& newPath)
    {
        saveWorld();
        m_worldPath = newPath;
        loadWorld();
    }

    void World::setBlockAt(const int32_t x, const int32_t y, const int32_t z, const Block block)
    {
        m_chunkManager.setBlockAt(x, y, z, block);
    }

    Block World::getBlockAt(const int32_t x, const int32_t y, const int32_t z) const
    {
        return m_chunkManager.getBlockAt(x, y, z);
    }

    void World::saveAllChunks() const
    {
        m_chunkManager.saveAllChunks(m_worldPath);
    }
} // namespace voxl
