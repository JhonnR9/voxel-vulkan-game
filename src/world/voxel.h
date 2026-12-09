#pragma once

#include "block_registry.generated.h"
#include <cstdint>

namespace voxel {

using Block = uint32_t;

constexpr uint32_t BLOCK_ID_MASK = 0x3FF; // 10 bits
constexpr Block BLOCK_FLAG_SOLID       = Block{1u} << 10;
constexpr Block BLOCK_FLAG_TRANSPARENT = Block{1u} << 11;
constexpr Block BLOCK_FLAG_EMISSIVE    = Block{1u} << 12;
constexpr Block BLOCK_FLAG_WATERLOG    = Block{1u} << 13;
constexpr Block BLOCK_FLAG_CUTOUT      = Block{1u} << 14;
constexpr Block BLOCK_FLAG_OCEAN       = Block{1u} << 15;
constexpr Block BLOCK_FLAG_CROSSED     = Block{1u} << 16;
constexpr uint32_t FLUID_LEVEL_SHIFT   = 17;
constexpr Block FLUID_LEVEL_MASK       = Block{7u} << FLUID_LEVEL_SHIFT;

constexpr uint16_t block_id(Block b) {
    return b & BLOCK_ID_MASK;
}

constexpr uint16_t type(Block b) {
    return block_id(b);
}

constexpr bool has_flag(Block b, Block flag) {
    return (b & flag) != 0;
}

constexpr bool is_air(Block b) {
    return block_id(b) == 0;
}

constexpr bool is_transparent(Block b) {
    return has_flag(b, BLOCK_FLAG_TRANSPARENT) ||
           has_flag(default_block_flags(block_id(b)), BLOCK_FLAG_TRANSPARENT);
}

constexpr bool is_cutout(Block b) {
    return has_flag(b, BLOCK_FLAG_CUTOUT) ||
           has_flag(default_block_flags(block_id(b)), BLOCK_FLAG_CUTOUT);
}

constexpr bool is_collidable(Block b) {
    return !is_air(b) && !is_transparent(b) && block_id(b) != block_ids::lava &&
           has_flag(default_block_flags(block_id(b)), BLOCK_FLAG_SOLID);
}

constexpr uint8_t fluid_level(Block b) {
    return static_cast<uint8_t>((b & FLUID_LEVEL_MASK) >> FLUID_LEVEL_SHIFT);
}

constexpr Block with_fluid_level(Block b, uint8_t level) {
    return (b & ~FLUID_LEVEL_MASK) | (static_cast<Block>(level & 7u) << FLUID_LEVEL_SHIFT);
}

constexpr bool is_fluid(Block b) {
    const uint16_t id = block_id(b);
    return id == block_ids::water || id == block_ids::lava;
}

constexpr bool is_crossed(Block b) {
    return has_flag(b, BLOCK_FLAG_CROSSED) ||
           has_flag(default_block_flags(block_id(b)), BLOCK_FLAG_CROSSED);
}

constexpr bool is_emissive(Block b) {
    return has_flag(b, BLOCK_FLAG_EMISSIVE) ||
           has_flag(default_block_flags(block_id(b)), BLOCK_FLAG_EMISSIVE);
}

constexpr Block make_block(uint16_t id, Block flags = 0) {
    if (id == block_ids::air || id > BLOCK_ID_MASK) return 0;
    return static_cast<Block>(id) | default_block_flags(id) | flags;
}

} // namespace voxel
