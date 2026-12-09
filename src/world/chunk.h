#pragma once

#include "voxel.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>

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

// Sparse section-based 16x128x16 chunk:
// - Subdivided into 8 vertical 16x16x16 sections (4096 blocks each).
// - Uniform sections (e.g. all air or all stone) allocate 0 heap bytes.
// - Non-uniform sections store 2 bytes/block (uint16_t: 10-bit id + dynamic flags) = 8 KiB.
struct Chunk {
    static constexpr int SIZE_X = 16;
    static constexpr int SIZE_Y = 128;
    static constexpr int SIZE_Z = 16;
    static constexpr int SECTION_Y = 16;
    static constexpr int NUM_SECTIONS = SIZE_Y / SECTION_Y;
    static constexpr int SECTION_VOL = SIZE_X * SECTION_Y * SIZE_Z; // 4096
    static_assert(SIZE_X >= 8 && SIZE_X <= 1024, "Chunk::SIZE_X must be in [8, 1024]");
    static_assert(SIZE_Y >= 8 && SIZE_Y <= 1024, "Chunk::SIZE_Y must be in [8, 1024]");
    static_assert(SIZE_Z >= 8 && SIZE_Z <= 1024, "Chunk::SIZE_Z must be in [8, 1024]");
    static_assert(SIZE_Y % SECTION_Y == 0, "Chunk::SIZE_Y must be a multiple of SECTION_Y");

    static constexpr int MAX_X = SIZE_X - 1;
    static constexpr int MAX_Y = SIZE_Y - 1;
    static constexpr int MAX_Z = SIZE_Z - 1;

    static constexpr int VOLUME = SIZE_X * SIZE_Y * SIZE_Z;

    ChunkStage stage = ChunkStage::UNLOADED;
    uint8_t flags = 0;

    inline voxel::Block get_block(int x, int y, int z) const {
        if (unsigned(x) >= unsigned(SIZE_X) || unsigned(y) >= unsigned(SIZE_Y) || unsigned(z) >= unsigned(SIZE_Z)) {
            return 0;
        }
        const auto& sec = _sections[y >> 4];
        if (!sec.blocks) {
            return unpack_block(sec.uniform_packed);
        }
        return unpack_block(sec.blocks[sec_index(x, y & 15, z)]);
    }

    inline void set_block(int x, int y, int z, voxel::Block b) {
        if (unsigned(x) >= unsigned(SIZE_X) || unsigned(y) >= unsigned(SIZE_Y) || unsigned(z) >= unsigned(SIZE_Z)) {
            return;
        }
        const uint16_t packed = pack_block(b);
        auto& sec = _sections[y >> 4];
        if (!sec.blocks) {
            if (packed == sec.uniform_packed) return;
            sec.blocks = std::make_unique<uint16_t[]>(SECTION_VOL);
            std::fill_n(sec.blocks.get(), SECTION_VOL, sec.uniform_packed);
        }
        const int idx = sec_index(x, y & 15, z);
        const uint16_t prev = sec.blocks[idx];
        if (prev == packed) return;
        const bool was_non_air = (prev & voxel::BLOCK_ID_MASK) != 0;
        const bool now_non_air = (packed & voxel::BLOCK_ID_MASK) != 0;
        if (was_non_air != now_non_air) {
            if (now_non_air) {
                ++sec.non_air;
                ++_non_air_blocks;
            } else {
                --sec.non_air;
                --_non_air_blocks;
            }
        }
        sec.blocks[idx] = packed;
    }

    // Collapse any uniform 16x16x16 section (all air or all identical blocks) back to 0 heap bytes
    void compact() {
        for (auto& sec : _sections) {
            if (!sec.blocks) continue;
            if (sec.non_air == 0) {
                sec.blocks.reset();
                sec.uniform_packed = 0;
                continue;
            }
            const uint16_t first = sec.blocks[0];
            bool all_same = true;
            for (int i = 1; i < SECTION_VOL; ++i) {
                if (sec.blocks[i] != first) {
                    all_same = false;
                    break;
                }
            }
            if (all_same) {
                sec.uniform_packed = first;
                sec.blocks.reset();
            }
        }
    }

    bool is_section_uniform(int section_idx, voxel::Block& out_block) const {
        if (unsigned(section_idx) >= unsigned(NUM_SECTIONS)) {
            out_block = 0;
            return true;
        }
        const auto& sec = _sections[section_idx];
        if (!sec.blocks) {
            out_block = unpack_block(sec.uniform_packed);
            return true;
        }
        return false;
    }

    bool is_section_empty(int section_idx) const {
        if (unsigned(section_idx) >= unsigned(NUM_SECTIONS)) return true;
        return _sections[section_idx].non_air == 0;
    }

    size_t heap_bytes() const {
        size_t total = 0;
        for (const auto& sec : _sections) {
            if (sec.blocks) total += SECTION_VOL * sizeof(uint16_t);
        }
        return total;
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

private:
    static constexpr uint16_t PACKED_FLAG_OCEAN       = 1u << 10;
    static constexpr uint16_t PACKED_FLAG_WATERLOG    = 1u << 11;
    static constexpr uint16_t PACKED_FLAG_TRANSPARENT = 1u << 12;

    static constexpr uint16_t pack_block(voxel::Block b) {
        const uint16_t id = voxel::block_id(b);
        if (id == 0) return 0;
        uint16_t p = id;
        if (b & voxel::BLOCK_FLAG_OCEAN) p |= PACKED_FLAG_OCEAN;
        if (b & voxel::BLOCK_FLAG_WATERLOG) p |= PACKED_FLAG_WATERLOG;
        if (b & voxel::BLOCK_FLAG_TRANSPARENT) p |= PACKED_FLAG_TRANSPARENT;
        p |= static_cast<uint16_t>(voxel::fluid_level(b)) << 13;
        return p;
    }

    static constexpr voxel::Block unpack_block(uint16_t p) {
        if (p == 0) return 0;
        const uint16_t id = p & voxel::BLOCK_ID_MASK;
        voxel::Block b = static_cast<voxel::Block>(id) | voxel::default_block_flags(id);
        if (p & PACKED_FLAG_OCEAN) b |= voxel::BLOCK_FLAG_OCEAN;
        if (p & PACKED_FLAG_WATERLOG) b |= voxel::BLOCK_FLAG_WATERLOG;
        if (p & PACKED_FLAG_TRANSPARENT) b |= voxel::BLOCK_FLAG_TRANSPARENT;
        b |= static_cast<voxel::Block>((p >> 13) & 7u) << voxel::FLUID_LEVEL_SHIFT;
        return b;
    }

    static constexpr int sec_index(int x, int ly, int z) {
        return x + (ly << 4) + (z << 8);
    }

    struct Section {
        std::unique_ptr<uint16_t[]> blocks;
        uint16_t uniform_packed = 0;
        uint16_t non_air = 0;
    };

    std::array<Section, NUM_SECTIONS> _sections{};
    uint32_t _non_air_blocks = 0;
};

constexpr int WORLD_MIN_CHUNK_Y = -1;
constexpr int WORLD_MAX_CHUNK_Y = 15;
constexpr int WORLD_BEDROCK_Y = WORLD_MIN_CHUNK_Y * Chunk::SIZE_Y;

} // namespace vox
