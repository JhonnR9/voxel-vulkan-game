#include "block_registry.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>

namespace vox {

std::shared_ptr<const BlockRegistry> BlockRegistry::load(const std::string& assets_dir) {
    auto reg = std::make_shared<BlockRegistry>();

    // Load texture mapping
    {
        std::ifstream f(assets_dir + "/textures/block_mapping.json");
        if (f.is_open()) {
            nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
            if (j.is_object()) {
                int max_idx = -1;
                for (auto it = j.begin(); it != j.end(); ++it) {
                    int idx = it.value().get<int>();
                    reg->texture_mapping[it.key()] = idx;
                    if (idx > max_idx) max_idx = idx;
                }
                if (max_idx >= 0) {
                    reg->texture_names.resize(static_cast<size_t>(max_idx + 1));
                    for (const auto& [name, idx] : reg->texture_mapping) {
                        if (idx >= 0 && idx < static_cast<int>(reg->texture_names.size())) {
                            reg->texture_names[static_cast<size_t>(idx)] = name;
                        }
                    }
                }
            }
        } else {
            std::cerr << "Warning: could not open block_mapping.json\n";
        }
    }

    if (auto it = reg->texture_mapping.find("iron_ore"); it != reg->texture_mapping.end())
        reg->iron_ore_layer = it->second;
    if (auto it = reg->texture_mapping.find("diamond_ore"); it != reg->texture_mapping.end())
        reg->diamond_ore_layer = it->second;
    if (auto it = reg->texture_mapping.find("torch"); it != reg->texture_mapping.end())
        reg->torch_layer = it->second;
    if (auto it = reg->texture_mapping.find("lava"); it != reg->texture_mapping.end())
        reg->lava_layer = it->second;
    if (auto it = reg->texture_mapping.find("water_still"); it != reg->texture_mapping.end())
        reg->water_still_layer = it->second;

    // Load block_registry.generated.json
    std::ifstream f(assets_dir + "/data/block_registry.generated.json");
    if (!f.is_open()) {
        std::cerr << "Error: could not open block_registry.generated.json\n";
        return reg;
    }

    nlohmann::json root = nlohmann::json::parse(f, nullptr, false);
    if (!root.is_object() || !root.contains("blocks")) {
        std::cerr << "Error: invalid block_registry.generated.json\n";
        return reg;
    }

    for (const auto& item : root["blocks"]) {
        uint16_t id = static_cast<uint16_t>(item.value("id", 0));
        if (id >= reg->blocks.size()) continue;

        BlockDef& def = reg->blocks[id];
        def.id = id;
        def.name = item.value("name", "");
        def.display_name = item.value("display_name", def.name);
        def.category = item.value("category", "");

        if (item.contains("tint") && item["tint"].is_array() && item["tint"].size() == 4) {
            def.tint = Color{
                item["tint"][0].get<float>(),
                item["tint"][1].get<float>(),
                item["tint"][2].get<float>(),
                item["tint"][3].get<float>()
            };
        }

        if (item.contains("texture_layers") && item["texture_layers"].is_object()) {
            const auto& tl = item["texture_layers"];
            int side = tl.value("side", -1);
            int top = tl.value("top", side);
            int bottom = tl.value("bottom", side);
            if (side >= 0) {
                def.tex_layers[static_cast<size_t>(CubeFace::F)] = side;
                def.tex_layers[static_cast<size_t>(CubeFace::B)] = side;
                def.tex_layers[static_cast<size_t>(CubeFace::L)] = side;
                def.tex_layers[static_cast<size_t>(CubeFace::R)] = side;
            }
            if (top >= 0) def.tex_layers[static_cast<size_t>(CubeFace::U)] = top;
            if (bottom >= 0) def.tex_layers[static_cast<size_t>(CubeFace::D)] = bottom;
        }

        if (item.contains("flags") && item["flags"].is_array()) {
            for (const auto& fl : item["flags"]) {
                std::string s = fl.get<std::string>();
                if (s == "solid") def.solid = true;
                else if (s == "transparent") def.transparent = true;
                else if (s == "cutout") def.cutout = true;
                else if (s == "crossed") def.crossed = true;
                else if (s == "emissive") def.emissive = true;
            }
        }

        if (id != voxel::block_ids::air && id != voxel::block_ids::water && id != voxel::block_ids::bedrock) {
            reg->placeable_ids.push_back(id);
        }
    }

    return reg;
}

} // namespace vox
