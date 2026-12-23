#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <FastNoiseLite/FastNoiseLite.h>
#include <glm/glm.hpp>

#include "renderer/MegaBuffer.h"
#include "renderer/Vertex.h"

namespace voxl
{
    enum class BlockType : uint8_t
    {
        Air   = 0,
        Grass = 1,
        Dirt  = 2,
        Stone = 3,
        Water = 6
    };

    struct Block
    {
        BlockType type;

        Block() : type(BlockType::Air) {}
        Block(const BlockType t) : type(t) {} // NOLINT(google-explicit-constructor)

        bool operator==(const Block& other) const { return type == other.type; }
        bool operator!=(const Block& other) const { return type != other.type; }
        bool operator==(const BlockType t) const { return type == t; }
        bool operator!=(const BlockType t) const { return type != t; }

        operator BlockType() const { return type; }
    };

    class Chunk
    {
    public:
        static constexpr size_t CHUNK_SIZE = 32;

        Chunk(glm::vec3 position, MegaBuffer* vb, MegaBuffer* ib);
        Chunk(Chunk&&)            = delete;
        Chunk& operator=(Chunk&&) = delete;
        ~Chunk();

        void generateTerrain();

        [[nodiscard]] glm::vec3 getPosition() const { return m_position; }

        void setNeighbor(int32_t direction, const std::weak_ptr<Chunk>& neighbor) { m_neighbors[direction] = neighbor; }

        bool setBlock(int32_t x, int32_t y, int32_t z, Block block);
        [[nodiscard]] Block getBlock(int32_t x, int32_t y, int32_t z) const;

        bool save(const std::string& filepath);
        bool load(const std::string& filepath);
        void setDirty(const bool dirty) { m_isDirty = dirty; }
        void setSaveDirty(const bool dirty) { m_isSaveDirty = dirty; }
        void setHighPriorityMesh(const bool priority) { m_highPriorityMesh = priority; }
        [[nodiscard]] bool isDirty() const { return m_isDirty; }
        [[nodiscard]] bool isSaveDirty() const { return m_isSaveDirty; }
        [[nodiscard]] bool isHighPriorityMesh() const { return m_highPriorityMesh; }

        void buildMesh();
        void applyNewMesh();
        [[nodiscard]] bool isMeshReady() const { return m_meshReady; }

        void setMeshing(bool m) { m_isMeshing = m; }
        [[nodiscard]] bool isMeshing() const { return m_isMeshing; }
        [[nodiscard]] uint32_t getIndexCount() const { return m_indexCount; }

        [[nodiscard]] bool hasValidAllocation() const { return m_vertexAllocation.has_value() && m_indexAllocation.has_value(); }
        [[nodiscard]] uint32_t getVertexOffset() const { return m_vertexAllocation->offset; }
        [[nodiscard]] uint32_t getIndexOffset() const { return m_indexAllocation->offset; }

    private:
        glm::vec3 m_position;
        std::array<std::weak_ptr<Chunk>, 6> m_neighbors; // X-, X+, Y-, Y+, Z-, Z+

        std::array<Block, CHUNK_SIZE * CHUNK_SIZE * CHUNK_SIZE> m_blocks{};
        FastNoiseLite m_noise;

        std::atomic<bool> m_isMeshing{false};
        std::atomic<bool> m_meshReady{false};
        bool m_isDirty          = false;
        bool m_isSaveDirty      = false;
        bool m_highPriorityMesh = false;

        uint32_t m_indexCount    = 0u;
        uint32_t m_newIndexCount = 0u;

        MegaBuffer* m_megaVertexBuffer;
        MegaBuffer* m_megaIndexBuffer;
        std::optional<BlockAllocation> m_vertexAllocation;
        std::optional<BlockAllocation> m_indexAllocation;
        std::optional<BlockAllocation> m_newVertexAllocation;
        std::optional<BlockAllocation> m_newIndexAllocation;

        [[nodiscard]] bool isFaceVisible(int32_t x, int32_t y, int32_t z) const;

        void addFace(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices, int32_t x, int32_t y, int32_t z, int32_t faceIndex,
                     Block block) const;
    };
} // namespace voxl
