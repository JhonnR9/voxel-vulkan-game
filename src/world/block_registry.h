#pragma once

#include "../core/types.h"
#include "voxel.h"
#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vox {

struct BlockDef {
    uint16_t id = 0;
    std::string name;
    std::string display_name;
    std::string category;
    std::array<int, 6> tex_layers{}; // indexed by CubeFace
    Color tint{1, 1, 1, 1};
    bool solid = false;
    bool transparent = false;
    bool cutout = false;
    bool crossed = false;
    bool emissive = false;
};

struct BlockRegistry {
    std::array<BlockDef, 1024> blocks{};
    std::vector<uint16_t> placeable_ids;
    std::unordered_map<std::string, int> texture_mapping; // name -> layer index
    std::vector<std::string> texture_names;               // layer index -> name

    int iron_ore_layer = -1;
    int diamond_ore_layer = -1;
    int torch_layer = -1;
    int lava_layer = -1;
    int water_still_layer = -1;

    static std::shared_ptr<const BlockRegistry> load(const std::string& assets_dir);

    int tex_layer(CubeFace face, uint16_t id) const {
        if (id == voxel::block_ids::water) return voxel::WATER_TEXTURE_LAYER;
        if (id >= blocks.size()) return 0;
        return blocks[id].tex_layers[static_cast<size_t>(face)];
    }

    Color tint(uint16_t id) const {
        if (id >= blocks.size()) return Color{1, 1, 1, 1};
        return blocks[id].tint;
    }

    const BlockDef& get(uint16_t id) const {
        static const BlockDef empty{};
        if (id >= blocks.size()) return empty;
        return blocks[id];
    }
};

} // namespace vox
