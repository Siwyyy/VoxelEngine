#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

#include "Chunk.h"
#include "WorldTypes.h"
#include "utils/ThreadPool.h"

namespace voxl
{
    class Renderer;

    /**
     * @brief Manages chunk storage, asynchronous streaming, meshing, and deferred GPU resource release.
     */
    class ChunkManager
    {
    public:
        explicit ChunkManager(Renderer* renderer);
        ChunkManager(const ChunkManager&)     = delete;
        ChunkManager(ChunkManager&&) noexcept = delete;
        ~ChunkManager() noexcept;
        ChunkManager& operator=(const ChunkManager&)     = delete;
        ChunkManager& operator=(ChunkManager&&) noexcept = delete;

        // Lifecycle & Frame Update
        void initializeThreadPool();
        void shutdown(const std::string& worldPath);

        void update(const glm::vec3& cameraPos,
                    const glm::vec3& cameraFront,
                    const std::string& worldPath,
                    int32_t renderDistance,
                    float memoryLimitGB,
                    bool shouldStreamChunks);

        // Block Access & Persistence
        void setBlockAt(int32_t x, int32_t y, int32_t z, Block block);
        void saveAllChunks(const std::string& worldPath) const;

        // Queries & Stats
        [[nodiscard]] Block getBlockAt(int32_t x, int32_t y, int32_t z) const;
        [[nodiscard]] const std::vector<Chunk*>& getActiveChunks() const noexcept { return m_activeChunks; }
        [[nodiscard]] size_t getQueuedChunksCount() const noexcept { return m_chunkFutures.size(); }
        [[nodiscard]] size_t getChunksToDeleteCount() const;
        [[nodiscard]] float getEstimatedMemoryUsageGB() const;

    private:
        static constexpr size_t MAX_IN_FLIGHT_CHUNKS = 256u;

        struct ChunkGarbage
        {
            std::shared_ptr<Chunk> chunk;
            uint64_t frameRemoved = 0u;
        };

        // Meshing, Streaming & Garbage Collection
        void processMeshingAndReadyChunks();
        void collectGarbage();
        void streamChunks(const glm::vec3& cameraPos,
                          const glm::vec3& cameraFront,
                          const ChunkCoord& playerChunk,
                          const std::string& worldPath,
                          int32_t renderDistance,
                          float memoryLimitGB);
        void rebuildSpawnQueue(const glm::vec3& cameraPos,
                               const glm::vec3& cameraFront,
                               const ChunkCoord& playerChunk,
                               int32_t renderDistance);
        void queueMissingChunks(const ChunkCoord& playerChunk,
                                const std::string& worldPath,
                                int32_t renderDistance,
                                float memoryLimitGB);
        void unloadOutOfRangeChunks(const ChunkCoord& playerChunk,
                                    const std::string& worldPath,
                                    int32_t renderDistance);
        void collectReadyFutures();
        void rebuildActiveChunks(const glm::vec3& cameraPos, const ChunkCoord& playerChunk);

        // Neighbor Linking & Async Helpers
        void markChunkDirty(const ChunkCoord& coord, Chunk& chunk);
        void linkNeighbors(const ChunkCoord& coord);
        void notifyNeighborBoundaries(const ChunkCoord& chunkCoord, const glm::ivec3& localCoord);
        [[nodiscard]] bool isChunkOutOfRangeAsync(const ChunkCoord& coord) const noexcept;
        void stopThreadPool() noexcept;

        Renderer* m_renderer = nullptr;

        // Shared Atomic Streaming State
        std::atomic<int32_t> m_playerChunkX{0};
        std::atomic<int32_t> m_playerChunkY{0};
        std::atomic<int32_t> m_playerChunkZ{0};
        std::atomic<int32_t> m_atomicRenderDistance{0};

        // Chunk Storage & Meshing State
        std::unordered_map<ChunkCoord, std::shared_ptr<Chunk>, ChunkCoordHash> m_chunkMap;
        std::unordered_set<ChunkCoord, ChunkCoordHash> m_dirtyChunks;
        std::unordered_set<ChunkCoord, ChunkCoordHash> m_meshingChunks;
        std::vector<Chunk*> m_activeChunks;
        std::unordered_set<Chunk*> m_activeChunkSet;
        bool m_activeChunksDirty = false;
        std::optional<ChunkCoord> m_lastSortChunk;

        // Deferred Deletion
        std::vector<ChunkGarbage> m_chunksToDelete;
        mutable std::mutex m_deletionMutex;
        uint64_t m_frameCount = 0u;

        // Async Streaming Queue
        std::unordered_map<ChunkCoord, std::future<std::shared_ptr<Chunk>>, ChunkCoordHash> m_chunkFutures;
        std::vector<ChunkCoord> m_pendingSpawnQueue;
        std::optional<ChunkCoord> m_lastStreamChunk;
        int32_t m_lastRenderDistance = -1;

        // Must be declared last so worker threads are stopped and joined before shared state is destroyed.
        std::unique_ptr<ThreadPool> m_threadPool;
    };
} // namespace voxl
