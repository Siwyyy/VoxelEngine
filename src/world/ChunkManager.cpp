#include "ChunkManager.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <ranges>
#include <thread>
#include <utility>

#include "renderer/Renderer.h"

namespace voxl
{
    ChunkManager::ChunkManager(Renderer* renderer) : m_renderer(renderer) {}

    ChunkManager::~ChunkManager() noexcept
    {
        stopThreadPool();
    }

    void ChunkManager::initializeThreadPool()
    {
        if (m_threadPool)
        {
            return;
        }

        const uint32_t hardwareThreads = std::thread::hardware_concurrency();
        const uint32_t workerThreads   = (hardwareThreads > 2u) ? (hardwareThreads - 2u) : 2u;
        m_threadPool                   = std::make_unique<ThreadPool>(workerThreads);
    }

    void ChunkManager::shutdown(const std::string& worldPath)
    {
        stopThreadPool();

        if (m_renderer != nullptr && m_renderer->getDevice() != VK_NULL_HANDLE)
        {
            m_renderer->deviceWaitIdle();
        }

        saveAllChunks(worldPath);

        m_meshingChunks.clear();
        m_dirtyChunks.clear();
        m_chunkMap.clear();
        m_chunkFutures.clear();
        m_activeChunks.clear();
        m_activeChunkSet.clear();
        m_activeChunksDirty = false;
        m_lastSortChunk.reset();
        m_pendingSpawnQueue.clear();
        m_lastStreamChunk.reset();
        m_lastRenderDistance = -1;

        {
            std::scoped_lock lock(m_deletionMutex);
            m_chunksToDelete.clear();
        }
        m_frameCount = 0u;
    }

    void ChunkManager::update(const glm::vec3& cameraPos,
                              const glm::vec3& cameraFront,
                              const std::string& worldPath,
                              const int32_t renderDistance,
                              const float memoryLimitGB,
                              const bool shouldStreamChunks)
    {
        if (!m_threadPool)
        {
            return;
        }

        processMeshingAndReadyChunks();

        const ChunkCoord playerChunk = worldToChunkCoord(cameraPos);
        m_playerChunkX.store(playerChunk.x);
        m_playerChunkY.store(playerChunk.y);
        m_playerChunkZ.store(playerChunk.z);
        m_atomicRenderDistance.store(renderDistance);

        collectGarbage();

        if (shouldStreamChunks)
        {
            streamChunks(cameraPos, cameraFront, playerChunk, worldPath, renderDistance, memoryLimitGB);
        }

        collectReadyFutures();
        rebuildActiveChunks(cameraPos, playerChunk);
    }

    void ChunkManager::setBlockAt(const int32_t x, const int32_t y, const int32_t z, const Block block)
    {
        const ChunkCoord coord = voxelToChunkCoord(x, y, z);
        const auto it          = m_chunkMap.find(coord);
        if (it == m_chunkMap.end())
        {
            return;
        }

        const glm::ivec3 local = voxelToLocalCoord(x, y, z, coord);
        if (it->second->setBlock(local.x, local.y, local.z, block))
        {
            markChunkDirty(coord, *it->second);
            notifyNeighborBoundaries(coord, local);
        }
    }

    Block ChunkManager::getBlockAt(const int32_t x, const int32_t y, const int32_t z) const
    {
        const ChunkCoord coord = voxelToChunkCoord(x, y, z);
        const auto it          = m_chunkMap.find(coord);
        if (it == m_chunkMap.end())
        {
            return {BlockType::Air};
        }

        const glm::ivec3 local = voxelToLocalCoord(x, y, z, coord);
        return it->second->getBlock(local.x, local.y, local.z);
    }

    void ChunkManager::saveAllChunks(const std::string& worldPath) const
    {
        for (const auto& [coord, chunk] : m_chunkMap)
        {
            chunk->save(makeChunkFilePath(worldPath, coord));
        }
    }

    size_t ChunkManager::getChunksToDeleteCount() const
    {
        std::scoped_lock lock(m_deletionMutex);
        return m_chunksToDelete.size();
    }

    float ChunkManager::getEstimatedMemoryUsageGB() const
    {
        const size_t totalChunks = m_chunkMap.size() + m_chunkFutures.size() + getChunksToDeleteCount();
        return static_cast<float>(totalChunks * sizeof(Chunk)) / (1024.0f * 1024.0f * 1024.0f);
    }

    void ChunkManager::processMeshingAndReadyChunks()
    {
        if (m_renderer == nullptr)
        {
            return;
        }

        std::erase_if(m_meshingChunks,
                      [this](const ChunkCoord& coord)
                      {
                          const auto chunkIt = m_chunkMap.find(coord);
                          if (chunkIt == m_chunkMap.end())
                          {
                              return true;
                          }

                          const auto& chunk = chunkIt->second;
                          if (chunk->isMeshReady())
                          {
                              chunk->applyNewMesh();
                              if (chunk->getIndexCount() > 0u && chunk->hasValidAllocation())
                              {
                                  m_activeChunkSet.insert(chunk.get());
                              }
                              else
                              {
                                  m_activeChunkSet.erase(chunk.get());
                              }
                              m_activeChunksDirty = true;
                              return true;
                          }

                          return false;
                      });

        std::erase_if(m_dirtyChunks,
                      [this](const ChunkCoord& coord)
                      {
                          const auto chunkIt = m_chunkMap.find(coord);
                          if (chunkIt == m_chunkMap.end())
                          {
                              return true;
                          }

                          const auto& chunk = chunkIt->second;
                          if (!chunk->isDirty())
                          {
                              return true;
                          }

                          if (!chunk->isMeshing())
                          {
                              chunk->setDirty(false);
                              chunk->setMeshing(true);
                              const int32_t priority = chunk->isHighPriorityMesh() ? 0 : 50;
                              chunk->setHighPriorityMesh(false);
                              m_threadPool->enqueueWithPriority(priority,
                                                              [chunk]()
                                                                {
                                                                    chunk->buildMesh();
                                                                });
                              m_meshingChunks.insert(coord);
                              return true;
                          }

                          return false;
                      });


    }

    void ChunkManager::collectGarbage()
    {
        ++m_frameCount;

        std::scoped_lock lock(m_deletionMutex);
        std::erase_if(m_chunksToDelete,
                      [this](const ChunkGarbage& garbage)
                      { return m_frameCount - garbage.frameRemoved > GARBAGE_COLLECTION_DELAY_FRAMES; });
    }

    void ChunkManager::streamChunks(const glm::vec3& cameraPos,
                                    const glm::vec3& cameraFront,
                                    const ChunkCoord& playerChunk,
                                    const std::string& worldPath,
                                    const int32_t renderDistance,
                                    const float memoryLimitGB)
    {
        const bool streamWindowChanged = (m_lastStreamChunk != playerChunk) || (m_lastRenderDistance != renderDistance);
        if (streamWindowChanged)
        {
            unloadOutOfRangeChunks(playerChunk, worldPath, renderDistance);
            rebuildSpawnQueue(cameraPos, cameraFront, playerChunk, renderDistance);
            m_lastStreamChunk    = playerChunk;
            m_lastRenderDistance = renderDistance;
        }

        queueMissingChunks(playerChunk, worldPath, renderDistance, memoryLimitGB);
    }

    void ChunkManager::rebuildSpawnQueue(const glm::vec3& cameraPos,
                                         const glm::vec3& cameraFront,
                                         const ChunkCoord& playerChunk,
                                         const int32_t renderDistance)
    {
        struct ChunkScore
        {
            ChunkCoord coord;
            float score;
        };

        m_pendingSpawnQueue.clear();

        std::vector<ChunkScore> expectedChunks;
        const auto offsets = std::views::cartesian_product(std::views::iota(-renderDistance, renderDistance + 1),
                                                           std::views::iota(-renderDistance, renderDistance + 1),
                                                           std::views::iota(-renderDistance, renderDistance + 1));

        for (const auto [dx, dy, dz] : offsets)
        {
            const ChunkCoord coord{
                .x = playerChunk.x + dx,
                .y = playerChunk.y + dy,
                .z = playerChunk.z + dz,
            };

            if (!isChunkInRange(coord, playerChunk, renderDistance))
            {
                continue;
            }
            if (m_chunkMap.contains(coord) || m_chunkFutures.contains(coord))
            {
                continue;
            }

            const glm::vec3 center = chunkToWorldCenter(coord);
            const glm::vec3 dir    = center - cameraPos;
            const float dist       = glm::length(dir);
            const float dot        = dist > 0.1f ? glm::dot(dir / dist, cameraFront) : 1.0f;
            const float score      = dist * (2.0f - dot);
            expectedChunks.push_back({.coord = coord, .score = score});
        }

        // Sort descending so the highest-priority (lowest score) chunk sits at the back for O(1) pop_back().
        std::ranges::sort(expectedChunks, [](const ChunkScore& a, const ChunkScore& b)
                          { return a.score > b.score; });

        m_pendingSpawnQueue.reserve(expectedChunks.size());
        for (const auto& [coord, score] : expectedChunks)
        {
            m_pendingSpawnQueue.push_back(coord);
        }
    }

    void ChunkManager::queueMissingChunks(const ChunkCoord& playerChunk,
                                          const std::string& worldPath,
                                          const int32_t renderDistance,
                                          const float memoryLimitGB)
    {
        MegaBuffer* const vb = (m_renderer != nullptr) ? m_renderer->getMegaVertexBuffer() : nullptr;
        MegaBuffer* const ib = (m_renderer != nullptr) ? m_renderer->getMegaIndexBuffer() : nullptr;

        while (!m_pendingSpawnQueue.empty() &&
               m_chunkFutures.size() < MAX_IN_FLIGHT_CHUNKS &&
               getEstimatedMemoryUsageGB() < memoryLimitGB)
        {
            const ChunkCoord coord = m_pendingSpawnQueue.back();
            m_pendingSpawnQueue.pop_back();

            if (!isChunkInRange(coord, playerChunk, renderDistance) ||
                m_chunkMap.contains(coord) ||
                m_chunkFutures.contains(coord))
            {
                continue;
            }

            const glm::vec3 chunkPos(static_cast<float>(coord.x) * static_cast<float>(Chunk::CHUNK_SIZE),
                                     static_cast<float>(coord.y) * static_cast<float>(Chunk::CHUNK_SIZE),
                                     static_cast<float>(coord.z) * static_cast<float>(Chunk::CHUNK_SIZE));
            std::string filepath = makeChunkFilePath(worldPath, coord);

            m_chunkFutures[coord] = m_threadPool->enqueue(
                [this, chunkPos, filepath = std::move(filepath), coord, vb, ib]()
                {
                    if (isChunkOutOfRangeAsync(coord))
                    {
                        return std::shared_ptr<Chunk>(nullptr);
                    }

                    auto chunk = std::make_shared<Chunk>(chunkPos, vb, ib);
                    if (!chunk->load(filepath))
                    {
                        chunk->generateTerrain();
                    }

                    if (isChunkOutOfRangeAsync(coord))
                    {
                        return std::shared_ptr<Chunk>(nullptr);
                    }

                    return chunk;
                });
        }
    }

    void ChunkManager::unloadOutOfRangeChunks(const ChunkCoord& playerChunk,
                                              const std::string& worldPath,
                                              const int32_t renderDistance)
    {
        for (auto it = m_chunkMap.begin(); it != m_chunkMap.end();)
        {
            if (isChunkInRange(it->first, playerChunk, renderDistance))
            {
                ++it;
                continue;
            }

            std::string filepath = makeChunkFilePath(worldPath, it->first);
            auto chunk           = std::move(it->second);
            m_dirtyChunks.erase(it->first);
            m_meshingChunks.erase(it->first);
            it = m_chunkMap.erase(it);
            if (m_activeChunkSet.erase(chunk.get()))
            {
                m_activeChunksDirty = true;
            }

            m_threadPool->enqueue(
                [this, chunk = std::move(chunk), filepath = std::move(filepath), currentFrame = m_frameCount]() mutable
                {
                    chunk->save(filepath);

                    std::scoped_lock lock(m_deletionMutex);
                    m_chunksToDelete.push_back({.chunk = std::move(chunk), .frameRemoved = currentFrame});
                });
        }
    }

    void ChunkManager::collectReadyFutures()
    {
        for (auto it = m_chunkFutures.begin(); it != m_chunkFutures.end();)
        {
            if (it->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            {
                if (auto chunk = it->second.get())
                {
                    const auto [insertedIt, inserted] = m_chunkMap.insert_or_assign(it->first, std::move(chunk));
                    linkNeighbors(insertedIt->first);
                    markChunkDirty(insertedIt->first, *insertedIt->second);
                }
                it = m_chunkFutures.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void ChunkManager::rebuildActiveChunks(const glm::vec3& cameraPos, const ChunkCoord& playerChunk)
    {
        if (!m_activeChunksDirty && m_lastSortChunk == playerChunk)
        {
            return;
        }

        if (m_activeChunksDirty)
        {
            m_activeChunks.clear();
            m_activeChunks.reserve(m_activeChunkSet.size());
            m_activeChunks.assign_range(m_activeChunkSet);
            m_activeChunksDirty = false;
        }

        // Sort front-to-back for Early-Z hardware occlusion culling
        std::ranges::sort(m_activeChunks,
                          [&cameraPos](const Chunk* a, const Chunk* b)
                          {
                              const glm::vec3 dA = chunkToWorldCenter(*a) - cameraPos;
                              const glm::vec3 dB = chunkToWorldCenter(*b) - cameraPos;
                              return dot(dA, dA) < dot(dB, dB);
                          });
        m_lastSortChunk = playerChunk;
    }

    void ChunkManager::markChunkDirty(const ChunkCoord& coord, Chunk& chunk)
    {
        chunk.setDirty(true);
        m_dirtyChunks.insert(coord);
    }

    void ChunkManager::linkNeighbors(const ChunkCoord& coord)
    {
        const auto chunkIt = m_chunkMap.find(coord);
        if (chunkIt == m_chunkMap.end())
        {
            return;
        }
        const auto& chunk = chunkIt->second;

        for (const auto& [offset, thisSide, oppositeSide] : NEIGHBOR_DIRECTIONS)
        {
            const ChunkCoord neighborCoord = coord + offset;
            if (const auto nIt = m_chunkMap.find(neighborCoord); nIt != m_chunkMap.end())
            {
                const auto& neighborChunk = nIt->second;
                chunk->setNeighbor(thisSide, neighborChunk);
                neighborChunk->setNeighbor(oppositeSide, chunk);
                markChunkDirty(neighborCoord, *neighborChunk);
            }
        }
    }

    void ChunkManager::notifyNeighborBoundaries(const ChunkCoord& chunkCoord, const glm::ivec3& localCoord)
    {
        constexpr auto maxLocal = static_cast<int32_t>(Chunk::CHUNK_SIZE) - 1;
        struct BoundaryNeighbor
        {
            int32_t coordValue;
            int32_t boundaryValue;
            ChunkCoord offset;
        };

        const std::array<BoundaryNeighbor, 6> boundaryNeighbors = {{
            {.coordValue = localCoord.x, .boundaryValue = 0, .offset = NEIGHBOR_DIRECTIONS[0].offset},
            {.coordValue = localCoord.x, .boundaryValue = maxLocal, .offset = NEIGHBOR_DIRECTIONS[1].offset},
            {.coordValue = localCoord.y, .boundaryValue = 0, .offset = NEIGHBOR_DIRECTIONS[2].offset},
            {.coordValue = localCoord.y, .boundaryValue = maxLocal, .offset = NEIGHBOR_DIRECTIONS[3].offset},
            {.coordValue = localCoord.z, .boundaryValue = 0, .offset = NEIGHBOR_DIRECTIONS[4].offset},
            {.coordValue = localCoord.z, .boundaryValue = maxLocal, .offset = NEIGHBOR_DIRECTIONS[5].offset},
        }};

        for (const auto& [coordValue, boundaryValue, offset] : boundaryNeighbors)
        {
            if (coordValue != boundaryValue)
            {
                continue;
            }

            const ChunkCoord neighborCoord = chunkCoord + offset;
            if (const auto neighborIt = m_chunkMap.find(neighborCoord); neighborIt != m_chunkMap.end())
            {
                markChunkDirty(neighborCoord, *neighborIt->second);
                neighborIt->second->setHighPriorityMesh(true);
            }
        }
    }

    bool ChunkManager::isChunkOutOfRangeAsync(const ChunkCoord& coord) const noexcept
    {
        const ChunkCoord playerChunk{
            .x = m_playerChunkX.load(),
            .y = m_playerChunkY.load(),
            .z = m_playerChunkZ.load(),
        };
        return !isChunkInRange(coord, playerChunk, m_atomicRenderDistance.load());
    }

    void ChunkManager::stopThreadPool() noexcept
    {
        if (m_threadPool)
        {
            m_threadPool->clearTasks();
            m_threadPool.reset();
        }
    }
} // namespace voxl
