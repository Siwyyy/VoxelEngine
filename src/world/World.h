#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "Chunk.h"
#include "ChunkManager.h"

namespace voxl
{
    class VulkanContext;

    /**
     * @brief High-level facade coordinating world lifecycle, chunk streaming, and player voxel interaction.
     */
    class World
    {
    public:
        World() = delete;
        explicit World(VulkanContext* context);
        World(const World&)     = delete;
        World(World&&) noexcept = delete;
        ~World() noexcept;
        World& operator=(const World&)     = delete;
        World& operator=(World&&) noexcept = delete;

        void update(const glm::vec3& cameraPos, const glm::vec3& cameraFront, float deltaTime);
        void processPlayerInteraction(const glm::vec3& cameraPos, const glm::vec3& cameraFront, bool leftClick, bool rightClick);

        void saveWorld();
        void loadWorld();

        void changeWorld(const std::string& newPath);
        [[nodiscard]] const std::string& getWorldPath() const { return m_worldPath; }

        void setRenderDistance(int32_t distance) { m_renderDistance = distance; }
        [[nodiscard]] int32_t getRenderDistance() const { return m_renderDistance; }

        void setBlockAt(int32_t x, int32_t y, int32_t z, Block block);
        [[nodiscard]] Block getBlockAt(int32_t x, int32_t y, int32_t z) const;

        void saveAllChunks() const;
        [[nodiscard]] const std::vector<Chunk*>& getActiveChunks() const { return m_chunkManager.getActiveChunks(); }

        [[nodiscard]] size_t getQueuedChunksCount() const { return m_chunkManager.getQueuedChunksCount(); }
        [[nodiscard]] size_t getChunksToDeleteCount() const { return m_chunkManager.getChunksToDeleteCount(); }

        void setMemoryLimitGB(float limit) { m_memoryLimitGB = limit; }
        [[nodiscard]] float getMemoryLimitGB() const { return m_memoryLimitGB; }
        [[nodiscard]] float getEstimatedMemoryUsageGB() const { return m_chunkManager.getEstimatedMemoryUsageGB(); }

    private:
        std::string m_worldPath  = "saves/world1/";
        int32_t m_renderDistance = 16;
        float m_memoryLimitGB    = 8.0f;
        float m_updateTimer      = 0.0f;

        ChunkManager m_chunkManager;
    };
} // namespace voxl
