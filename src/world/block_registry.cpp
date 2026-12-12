#include "block_registry.h"
#include "game/data_paths.h"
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
                    reg->texture_paths.resize(static_cast<size_t>(max_idx + 1));
                    for (const auto& [name, idx] : reg->texture_mapping) {
                        if (idx >= 0 && idx < static_cast<int>(reg->texture_names.size())) {
                            reg->texture_names[static_cast<size_t>(idx)] = name;
                            reg->texture_paths[static_cast<size_t>(idx)] = "textures/blocks/" + name + ".png";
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

    // Studio output is the active override; keep the generated registry as a
    // fallback for older packaged builds.
    std::ifstream f(runtime_data_file(assets_dir, "block_registry.json"));
    if (!f.is_open()) f.open(assets_dir + "/data/block_registry.generated.json");
    if (!f.is_open()) {
        std::cerr << "Error: could not open block registry JSON\n";
        return reg;
    }

    nlohmann::json root = nlohmann::json::parse(f, nullptr, false);
    if (!root.is_object() || !root.contains("blocks")) {
        std::cerr << "Error: invalid block registry JSON\n";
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
        def.hardness = item.value("durability", item.value("hardness", 0.8f));
        def.drops_when_hand_broken = item.value("drops_when_hand_broken", true);
        def.drop_item_id = static_cast<uint16_t>(item.value("drop_item_id", int(id)));
        def.drop_chance = item.value("drop_chance", 1.0f);
        def.drop_min_count = item.value("drop_min_count", 1);
        def.drop_max_count = item.value("drop_max_count", def.drop_min_count);
        def.break_sound = item.value("break_sound", std::string{});
        def.step_sound = item.value("step_sound", std::string{});

        if (item.contains("tint") && item["tint"].is_array() && item["tint"].size() == 4) {
            def.tint = Color{
                item["tint"][0].get<float>(),
                item["tint"][1].get<float>(),
                item["tint"][2].get<float>(),
                item["tint"][3].get<float>()
            };
        }

        const nlohmann::json* texture_defs = nullptr;
        if (item.contains("texture_paths") && item["texture_paths"].is_object()) texture_defs = &item["texture_paths"];
        else if (item.contains("texture_layers") && item["texture_layers"].is_object()) texture_defs = &item["texture_layers"];
        else if (item.contains("textures") && item["textures"].is_object()) texture_defs = &item["textures"];
        if (texture_defs) {
            const auto& tl = *texture_defs;
            auto layer = [&](const char* face, int fallback) {
                if (!tl.contains(face)) return fallback;
                if (tl[face].is_number_integer()) return tl[face].get<int>();
                if (tl[face].is_string()) {
                    std::string key = tl[face].get<std::string>();
                    std::string configured_path;
                    if (key.find('/') != std::string::npos || key.find('\\') != std::string::npos) {
                        configured_path = key;
                        if (configured_path.rfind("assets/", 0) == 0) configured_path.erase(0, 7);
                        const auto slash = key.find_last_of("/\\");
                        key = key.substr(slash == std::string::npos ? 0 : slash + 1);
                        const auto dot = key.find_last_of('.');
                        if (dot != std::string::npos) key.resize(dot);
                    }
                    auto found = reg->texture_mapping.find(key);
                    if (found == reg->texture_mapping.end()) {
                        const int index = static_cast<int>(reg->texture_names.size());
                        reg->texture_mapping[key] = index;
                        reg->texture_names.push_back(key);
                        reg->texture_paths.push_back(configured_path.empty() ? "textures/blocks/" + key + ".png" : configured_path);
                        return index;
                    }
                    if (!configured_path.empty() && found->second >= 0 && found->second < static_cast<int>(reg->texture_paths.size()))
                        reg->texture_paths[static_cast<size_t>(found->second)] = configured_path;
                    return found == reg->texture_mapping.end() ? fallback : found->second;
                }
                return fallback;
            };
            int side = layer("side", -1);
            int top = layer("top", side);
            int bottom = layer("bottom", side);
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
