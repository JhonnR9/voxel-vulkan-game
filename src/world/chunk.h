#pragma once

#include "voxel.h"
#include <cstdint>

namespace vox {

enum class ChunkStage : uint8_t {
    UNLOADED,
    QUEUED_GENERATION,
    GENERATING,
    LOADED,
    WAITING_NEIGHBORS,
    QUEUED_MESH,
    GENERATING_MESH,
    MESH_READY,
    RENDERED,
    UNLOADING,
};

enum class ChunkFlag : uint8_t {
    NONE       = 0,
    DIRTY      = 1 << 0,
    MESH_DIRTY = 1 << 1,
};

struct Chunk {
    static constexpr int SIZE_X = 16;
    static constexpr int SIZE_Y = 128;
    static constexpr int SIZE_Z = 16;
    static_assert(SIZE_X >= 8 && SIZE_X <= 1024, "Chunk::SIZE_X must be in [8, 1024]");
    static_assert(SIZE_Y >= 8 && SIZE_Y <= 1024, "Chunk::SIZE_Y must be in [8, 1024]");
    static_assert(SIZE_Z >= 8 && SIZE_Z <= 1024, "Chunk::SIZE_Z must be in [8, 1024]");

    static constexpr int MAX_X = SIZE_X - 1;
    static constexpr int MAX_Y = SIZE_Y - 1;
    static constexpr int MAX_Z = SIZE_Z - 1;

    static constexpr int VOLUME = SIZE_X * SIZE_Y * SIZE_Z;

    ChunkStage stage = ChunkStage::UNLOADED;
    uint8_t flags = 0;

    constexpr voxel::Block get_block(int x, int y, int z) const {
        if (unsigned(x) >= unsigned(SIZE_X) || unsigned(y) >= unsigned(SIZE_Y) || unsigned(z) >= unsigned(SIZE_Z)) {
            return 0;
        }
        return _blocks[index(x, y, z)];
    }

    constexpr void set_block(int x, int y, int z, voxel::Block b) {
        if (unsigned(x) >= unsigned(SIZE_X) || unsigned(y) >= unsigned(SIZE_Y) || unsigned(z) >= unsigned(SIZE_Z)) {
            return;
        }
        const int i = index(x, y, z);
        _non_air_blocks -= !voxel::is_air(_blocks[i]);
        _non_air_blocks += !voxel::is_air(b);
        _blocks[i] = b;
    }

    constexpr bool is_empty() const { return _non_air_blocks == 0; }

    constexpr bool has_flag(ChunkFlag flag) const {
        return (flags & static_cast<uint8_t>(flag)) != 0;
    }

    constexpr void add_flag(ChunkFlag flag) {
        flags |= static_cast<uint8_t>(flag);
    }

    constexpr void remove_flag(ChunkFlag flag) {
        flags &= ~static_cast<uint8_t>(flag);
    }

    constexpr void clear_flags() { flags = 0; }

    const voxel::Block* raw_blocks() const { return _blocks; }
    voxel::Block* raw_blocks() { return _blocks; }

    void recount_non_air() {
        uint32_t count = 0;
        for (int i = 0; i < VOLUME; ++i) {
            if (!voxel::is_air(_blocks[i])) ++count;
        }
        _non_air_blocks = count;
    }

private:
    voxel::Block _blocks[VOLUME]{};
    uint32_t _non_air_blocks = 0;

    static constexpr int index(int x, int y, int z) {
        return x + y * SIZE_X + z * SIZE_X * SIZE_Y;
    }
};

constexpr int WORLD_MIN_CHUNK_Y = -16;
constexpr int WORLD_MAX_CHUNK_Y = 15;
constexpr int WORLD_BEDROCK_Y = WORLD_MIN_CHUNK_Y * Chunk::SIZE_Y;

} // namespace vox
