#include "biome_registry.h"
#include "biome_rarity.h"
#include "block_registry.h"
#include "terrain_transition.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <unordered_set>

namespace vox {
namespace {

bool matches_climate(float t, float lo, float hi) {
    return t >= lo && (t < hi || (hi == 1.0f && t == 1.0f));
}

uint16_t parse_block(const nlohmann::json& j, const char* key, uint16_t fallback) {
    if (!j.contains(key) || !j[key].is_string()) return fallback;
    uint16_t id = voxel::block_id_from_name(j[key].get<std::string>());
    return (id == 0xffff || id == 0) ? fallback : id;
}

std::vector<WeightedPlant> parse_plants(const nlohmann::json& j, const char* key) {
    std::vector<WeightedPlant> out;
    if (!j.contains(key) || !j[key].is_array()) return out;
    for (const auto& p : j[key]) {
        if (!p.is_object()) continue;
        WeightedPlant wp;
        wp.block = parse_block(p, "block", voxel::block_ids::short_grass);
        wp.weight = p.value("weight", 1);
        wp.min_height = p.value("min_height", 1);
        wp.max_height = p.value("max_height", wp.min_height);
        out.push_back(wp);
    }
    return out;
}

} // namespace

const BiomeDefinition& BiomeRegistry::fallback_land(float climate) const {
    const BiomeDefinition* best = nullptr;
    for (const auto& b : biomes) {
        if (b.kind != BiomeKind::LAND || b.rarity > 1) continue;
        if (matches_climate(climate, b.climate_min, b.climate_max)) {
            if (!best || b.priority > best->priority) best = &b;
        }
    }
    if (best) return *best;
    for (const auto& b : biomes) {
        if (b.kind == BiomeKind::LAND && b.rarity <= 1) return b;
    }
    return biomes.front();
}

const BiomeDefinition& BiomeRegistry::land_at(float climate, int64_t seed, int32_t x, int32_t z) const {
    const BiomeDefinition* best = nullptr;
    for (const auto& b : biomes) {
        if (b.kind != BiomeKind::LAND) continue;
        if (!matches_climate(climate, b.climate_min, b.climate_max)) continue;
        if (b.rarity > 1) {
            const float thresh = 0.5f + (voxel::transition_patch(seed ^ (int64_t(b.id) * 0x9E3779B9LL), x, z) - 0.5f) * 0.14f;
            if (voxel::biome_presence(b.rarity, seed, b.id, x, z) < thresh) continue;
        }
        if (!best || b.priority > best->priority || (b.priority == best->priority && b.rarity > best->rarity)) {
            best = &b;
        }
    }
    return best ? *best : fallback_land(climate);
}

const BiomeDefinition* BiomeRegistry::overlay_at(BiomeKind kind, float climate, int64_t seed, int32_t x, int32_t z) const {
    const BiomeDefinition* best = nullptr;
    for (const auto& b : biomes) {
        if (b.kind != kind) continue;
        if (!matches_climate(climate, b.climate_min, b.climate_max)) continue;
        if (b.rarity > 1) {
            const float thresh = 0.5f + (voxel::transition_patch(seed ^ (int64_t(b.id) * 0x9E3779B9LL), x, z) - 0.5f) * 0.14f;
            if (voxel::biome_presence(b.rarity, seed, b.id, x, z) < thresh) continue;
        }
        if (!best || b.priority > best->priority) best = &b;
    }
    return best;
}

void BiomeRegistry::relief_pair_info(float climate, const BiomeDefinition*& a, const BiomeDefinition*& b,
                                     float& raw_t, float& span, float& default_blend) const {
    if (biomes.empty()) {
        a = b = nullptr;
        raw_t = 0.0f;
        span = 0.0f;
        default_blend = 0.0f;
        return;
    }

    auto resolve_from_indices = [&](const std::vector<size_t>& order) {
        if (order.empty()) {
            a = b = &biomes.front();
            raw_t = 0.0f;
            span = 0.0f;
            default_blend = 0.0f;
            return;
        }
        const BiomeDefinition* first = &biomes[order.front()];
        const BiomeDefinition* last = &biomes[order.back()];
        if (climate <= first->height_anchor) {
            a = b = first;
            raw_t = 0.0f;
            span = 0.0f;
            default_blend = 0.0f;
            return;
        }
        if (climate >= last->height_anchor) {
            a = b = last;
            raw_t = 0.0f;
            span = 0.0f;
            default_blend = 0.0f;
            return;
        }
        for (size_t i = 0; i + 1 < order.size(); ++i) {
            const BiomeDefinition* bi = &biomes[order[i]];
            const BiomeDefinition* bj = &biomes[order[i + 1]];
            if (climate <= bj->height_anchor) {
                a = bi;
                b = bj;
                span = b->height_anchor - a->height_anchor;
                raw_t = span > 0.0f ? std::clamp((climate - a->height_anchor) / span, 0.0f, 1.0f) : 0.0f;
                // Use a second smooth interpolation layer before the final
                // parameter lerps. This keeps the biome identity transition and
                // the terrain-height transition from changing at the same rate.
                default_blend = raw_t * raw_t * (3.0f - 2.0f * raw_t);
                default_blend = default_blend * default_blend * (3.0f - 2.0f * default_blend);
                return;
            }
        }
        a = b = last;
        raw_t = 0.0f;
        span = 0.0f;
        default_blend = 0.0f;
    };

    if (cached_biome_count == biomes.size() && !common_land_anchor_order.empty()) {
        resolve_from_indices(common_land_anchor_order);
        return;
    }

    // Fallback when sanitize() has not been called yet
    std::vector<size_t> lands;
    lands.reserve(biomes.size());
    for (size_t i = 0; i < biomes.size(); ++i) {
        if (biomes[i].kind == BiomeKind::LAND && biomes[i].rarity <= 1) lands.push_back(i);
    }
    std::sort(lands.begin(), lands.end(), [&](size_t x, size_t y) {
        return biomes[x].height_anchor < biomes[y].height_anchor;
    });
    resolve_from_indices(lands);
}

void BiomeRegistry::relief_pair(float climate, const BiomeDefinition*& a, const BiomeDefinition*& b, float& blend) const {
    float raw_t = 0.0f, span = 0.0f;
    relief_pair_info(climate, a, b, raw_t, span, blend);
}

const BiomeDefinition* BiomeRegistry::find_biome_by_id(uint16_t id) const {
    for (const auto& b : biomes) {
        if (b.id == id) return &b;
    }
    return nullptr;
}

const BiomeDefinition* BiomeRegistry::find_biome_by_name(const std::string& name) const {
    for (const auto& b : biomes) {
        if (b.name == name) return &b;
    }
    return nullptr;
}

const BiomeTransitionRule* BiomeRegistry::find_transition(uint16_t id_a, uint16_t id_b) const {
    if (id_a == id_b) return nullptr;
    for (const auto& tr : transitions) {
        if ((tr.biome_a == id_a && tr.biome_b == id_b) ||
            (tr.biome_a == id_b && tr.biome_b == id_a)) {
            return &tr;
        }
    }
    return nullptr;
}

BiomeTransitionRule* BiomeRegistry::find_transition_mut(uint16_t id_a, uint16_t id_b) {
    if (id_a == id_b) return nullptr;
    for (auto& tr : transitions) {
        if ((tr.biome_a == id_a && tr.biome_b == id_b) ||
            (tr.biome_a == id_b && tr.biome_b == id_a)) {
            return &tr;
        }
    }
    return nullptr;
}

int BiomeRegistry::max_tree_candidates() const {
    int m = 0;
    for (const auto& b : biomes) {
        int sum = 0;
        for (const auto& t : b.trees) {
            sum += std::max(0, t.max_per_chunk);
        }
        m = std::max(m, std::min(sum, 64));
    }
    return m;
}

std::shared_ptr<const BiomeRegistry> BiomeRegistry::load(const std::string& json_path) {
    std::ifstream f(json_path);
    if (!f.is_open()) {
        std::cerr << "Warning: could not open " << json_path << ", using defaults.\n";
        return defaults();
    }
    nlohmann::json root = nlohmann::json::parse(f, nullptr, false);
    if (!root.is_object() || !root.contains("biomes")) {
        std::cerr << "Warning: invalid biome_registry.json, using defaults.\n";
        return defaults();
    }

    auto reg = std::make_shared<BiomeRegistry>();
    reg->version = root.value("version", 1);
    if (root.contains("world") && root["world"].is_object()) {
        const auto& w = root["world"];
        reg->world.base_height = w.value("base_height", 35);
        reg->world.sea_level = w.value("sea_level", 20);
        reg->world.amplitude = w.value("amplitude", 15.0f);
        reg->world.climate_start = w.value("climate_start", -0.90f);
        reg->world.climate_span = w.value("climate_span", 2.0f);
        reg->world.coast_start = w.value("coast_start", 0.25f);
        reg->world.coast_span = w.value("coast_span", 0.80f);
        reg->world.dry_coast_start = w.value("dry_coast_start", 0.05f);
        reg->world.dry_coast_span = w.value("dry_coast_span", 0.65f);
        reg->world.coast_blend_start = w.value("coast_blend_start", 0.34f);
        reg->world.coast_blend_end = w.value("coast_blend_end", 0.68f);
        reg->world.wet_coast_offset = w.value("wet_coast_offset", -8);
        reg->world.dry_coast_offset = w.value("dry_coast_offset", 1);
        reg->world.dry_coast_clamp = w.value("dry_coast_clamp", 0.85f);
        reg->world.river_width = w.value("river_width", 0.07f);
        reg->world.river_bed_offset = w.value("river_bed_offset", -2);
        if (w.contains("noises") && w["noises"].is_object()) {
            const auto& ns = w["noises"];
            auto read_np = [&](const char* k, TerrainNoiseProfile& p) {
                if (ns.contains(k) && ns[k].is_object()) {
                    p.frequency = ns[k].value("frequency", p.frequency);
                    p.octaves = ns[k].value("octaves", p.octaves);
                    p.lacunarity = ns[k].value("lacunarity", p.lacunarity);
                    p.gain = ns[k].value("gain", p.gain);
                }
            };
            read_np("terrain", reg->world.terrain);
            read_np("climate", reg->world.climate);
            read_np("dune", reg->world.dune);
            read_np("mountain", reg->world.mountain);
            read_np("ocean", reg->world.ocean);
            read_np("river", reg->world.river);
        }
    }

    for (const auto& d : root["biomes"]) {
        if (!d.is_object()) continue;
        BiomeDefinition b;
        b.id = static_cast<uint16_t>(d.value("id", 0));
        b.name = d.value("name", "biome");
        b.rarity = d.value("rarity", 1);
        b.base_height = static_cast<float>(reg->world.base_height);
        b.terrain_amplitude = reg->world.amplitude;

        if (d.contains("selection") && d["selection"].is_object()) {
            const auto& s = d["selection"];
            std::string kind = s.value("kind", "land");
            if (kind == "land") b.kind = BiomeKind::LAND;
            else if (kind == "ocean") b.kind = BiomeKind::OCEAN;
            else if (kind == "river") b.kind = BiomeKind::RIVER;
            else if (kind == "beach") b.kind = BiomeKind::BEACH;
            b.climate_min = s.value("climate_min", 0.0f);
            b.climate_max = s.value("climate_max", 1.0f);
            b.priority = s.value("priority", 0);
            if (s.contains("rarity")) b.rarity = s.value("rarity", b.rarity);
            b.selection_height_offset = s.value("height_max_offset", 2);
            b.selection_influence = s.value("min_influence", 0.5f);
        }

        if (d.contains("relief") && d["relief"].is_object()) {
            const auto& r = d["relief"];
            b.base_height = r.value("base_height", b.base_height);
            b.terrain_amplitude = r.value("amplitude", b.terrain_amplitude);
            b.height_anchor = r.value("anchor", 0.0f);
            b.height_scale = r.value("scale", 2.4f);
            b.ridge_amplitude = r.value("ridge_amplitude", 19.0f);
            b.ridge_power = r.value("ridge_power", 2.0f);
            b.height_bias = r.value("bias", -5.0f);
            b.plateau_cap = std::clamp(r.value("plateau_cap", 1.0f), 0.55f, 1.0f);
            std::string rn = r.value("noise", "mountain");
            if (rn == "mountain") b.relief_noise = ReliefNoise::MOUNTAIN;
            else if (rn == "plateau") b.relief_noise = ReliefNoise::PLATEAU;
            else if (rn == "dune") b.relief_noise = ReliefNoise::DUNE;
            else if (rn == "terrain") b.relief_noise = ReliefNoise::TERRAIN;
        }

        if (d.contains("materials") && d["materials"].is_object()) {
            const auto& m = d["materials"];
            b.surface = parse_block(m, "surface", voxel::block_ids::grass);
            b.soil = parse_block(m, "soil", voxel::block_ids::dirt);
            b.rock = parse_block(m, "rock", voxel::block_ids::stone);
            b.deep_rock = parse_block(m, "deep_rock", voxel::block_ids::deepslate);
        }

        b.soil_depth = d.value("soil_depth", 15);
        b.deep_rock_below_y = d.value("deep_rock_below_y", -32);
        b.dry_coast = d.value("dry_coast", false);
        b.surface_water = d.value("surface_water", true);
        b.surface_fill = parse_block(d, "surface_fill", voxel::block_ids::water);

        if (d.contains("surface_overrides") && d["surface_overrides"].is_array()) {
            for (const auto& o : d["surface_overrides"]) {
                SurfaceOverride so;
                so.climate_min = o.value("climate_min", 0.0f);
                so.climate_max = o.value("climate_max", 1.0f);
                so.surface = parse_block(o, "surface", voxel::block_ids::dirt);
                so.soil_depth = o.value("soil_depth", -1);
                b.surface_overrides.push_back(so);
            }
        }

        if (d.contains("strata") && d["strata"].is_array()) {
            for (const auto& st : d["strata"]) {
                TerrainStratum ts;
                ts.block = parse_block(st, "block", voxel::block_ids::stone);
                ts.min_depth = st.value("min_depth", 1);
                ts.max_depth = st.value("max_depth", 65535);
                ts.min_y = st.value("min_y", WORLD_BEDROCK_Y + 1);
                ts.max_y = st.value("max_y", 255);
                b.strata.push_back(ts);
            }
        }

        auto parse_tree = [](const nlohmann::json& tr) {
            TreeProfile tp;
            std::string shape = tr.value("shape", "oak");
            if (shape == "oak") tp.shape = TreeProfile::Shape::OAK;
            else if (shape == "palm") tp.shape = TreeProfile::Shape::PALM;
            else if (shape == "pine") tp.shape = TreeProfile::Shape::PINE;
            tp.max_per_chunk = tr.value("max_per_chunk", 0);
            tp.min_height = tr.value("min_height", 5);
            tp.max_height = tr.value("max_height", std::max(7, tp.min_height));
            tp.crown_radius = tr.value("crown_radius", 2);
            tp.trunk = parse_block(tr, "trunk", voxel::block_ids::oak_log);
            tp.leaves = parse_block(tr, "leaves", voxel::block_ids::oak_leaves);
            tp.climate_min = tr.value("climate_min", 0.0f);
            tp.climate_max = tr.value("climate_max", 1.0f);
            return tp;
        };

        if (d.contains("trees")) {
            const auto& tr = d["trees"];
            if (tr.is_array()) {
                for (const auto& item : tr) {
                    if (item.is_object() && !item.empty()) {
                        b.trees.push_back(parse_tree(item));
                    }
                }
            } else if (tr.is_object() && !tr.empty()) {
                b.trees.push_back(parse_tree(tr));
            }
        }

        if (d.contains("vegetation") && d["vegetation"].is_object()) {
            const auto& vg = d["vegetation"];
            b.vegetation.patch_size = vg.value("patch_size", 12);
            b.vegetation.patch_chance = vg.value("patch_chance", 1000);
            b.vegetation.cluster_radius = vg.value("cluster_radius", 0);
            b.vegetation.coverage_min = vg.value("coverage_min", 0);
            b.vegetation.coverage_max = vg.value("coverage_max", 0);
            b.vegetation.flowers_min = vg.value("flowers_min", 0);
            b.vegetation.flowers_max = vg.value("flowers_max", 0);
            b.vegetation.climate_min = vg.value("climate_min", 0.0f);
            b.vegetation.climate_max = vg.value("climate_max", 1.0f);
            b.vegetation.plants = parse_plants(vg, "plants");
            b.vegetation.flowers = parse_plants(vg, "flowers");
        }

        if (d.contains("caves") && d["caves"].is_object()) {
            const auto& cv = d["caves"];
            b.caves.enabled = cv.value("enabled", b.caves.enabled);
            b.caves.density = cv.value("density", b.caves.density);
            b.caves.connectivity = cv.value("connectivity", b.caves.connectivity);
            b.caves.cheese_threshold = cv.value("cheese_threshold", b.caves.cheese_threshold);
            b.caves.spaghetti_threshold = cv.value("spaghetti_threshold", b.caves.spaghetti_threshold);
            b.caves.noodle_threshold = cv.value("noodle_threshold", b.caves.noodle_threshold);
            b.caves.pillar_threshold = cv.value("pillar_threshold", b.caves.pillar_threshold);
            b.caves.min_y = cv.value("min_y", b.caves.min_y);
            b.caves.max_y = cv.value("max_y", b.caves.max_y);
            b.caves.min_depth = cv.value("min_depth", b.caves.min_depth);
            b.caves.lush_bias = cv.value("lush_bias", b.caves.lush_bias);
            b.caves.lava_chance = cv.value("lava_chance", b.caves.lava_chance);
            b.caves.lava_level = cv.value("lava_level", b.caves.lava_level);
            b.caves.allow_surface_openings = cv.value("allow_surface_openings", b.caves.allow_surface_openings);
        }

        reg->biomes.push_back(std::move(b));
    }

    if (reg->biomes.empty()) return defaults();

    auto parse_curve = [](const std::string& s) {
        if (s == "linear") return TransitionCurve::LINEAR;
        if (s == "smoothstep") return TransitionCurve::SMOOTHSTEP;
        if (s == "smootherstep") return TransitionCurve::SMOOTHERSTEP;
        if (s == "sharp") return TransitionCurve::SHARP;
        if (s == "ease_in") return TransitionCurve::EASE_IN;
        if (s == "ease_out") return TransitionCurve::EASE_OUT;
        if (s == "stepped") return TransitionCurve::STEPPED;
        return TransitionCurve::SMOOTHERSTEP;
    };

    auto resolve_biome_ref = [&](const nlohmann::json& j, const char* name_key, const char* id_key, uint16_t& out_id) -> bool {
        if (j.contains(name_key) && j[name_key].is_string()) {
            if (const auto* b = reg->find_biome_by_name(j[name_key].get<std::string>())) {
                out_id = b->id;
                return true;
            }
        }
        if (j.contains(id_key) && j[id_key].is_number_integer()) {
            const uint16_t id = static_cast<uint16_t>(j[id_key].get<int>());
            if (reg->find_biome_by_id(id)) {
                out_id = id;
                return true;
            }
        }
        if (j.contains(name_key) && j[name_key].is_number_integer()) {
            const uint16_t id = static_cast<uint16_t>(j[name_key].get<int>());
            if (reg->find_biome_by_id(id)) {
                out_id = id;
                return true;
            }
        }
        return false;
    };

    if (root.contains("transitions") && root["transitions"].is_array()) {
        for (const auto& t : root["transitions"]) {
            if (!t.is_object()) continue;
            uint16_t id_a = 0, id_b = 0;
            if (!resolve_biome_ref(t, "biome_a", "biome_a_id", id_a)) continue;
            if (!resolve_biome_ref(t, "biome_b", "biome_b_id", id_b)) continue;
            if (id_a == id_b) continue;
            BiomeTransitionRule rule = make_default_transition(id_a, id_b);
            rule.enabled = t.value("enabled", true);
            rule.width = t.value("width", rule.width);
            rule.height_curve = parse_curve(t.value("height_curve", std::string("smootherstep")));
            rule.curve_sharpness = t.value("curve_sharpness", rule.curve_sharpness);
            rule.terrace_steps = t.value("terrace_steps", rule.terrace_steps);
            rule.elevation_offset = t.value("elevation_offset", rule.elevation_offset);
            rule.border_noise_amp = t.value("border_noise_amp", rule.border_noise_amp);
            rule.border_patch_scale = t.value("border_patch_scale", rule.border_patch_scale);
            rule.material_blend_width = t.value("material_blend_width", rule.material_blend_width);
            rule.use_transition_block = t.value("use_transition_block", rule.use_transition_block);
            rule.transition_surface = parse_block(t, "transition_surface", rule.transition_surface);
            rule.transition_soil = parse_block(t, "transition_soil", rule.transition_soil);
            rule.transition_block_strength = t.value("transition_block_strength", rule.transition_block_strength);
            rule.flora_fade = t.value("flora_fade", rule.flora_fade);
            reg->transitions.push_back(rule);
        }
    }

    reg->sanitize();
    return reg;
}

namespace {

std::string block_name_from_id(uint16_t id, const BlockRegistry* block_reg) {
    if (block_reg && id < block_reg->blocks.size() && !block_reg->blocks[id].name.empty()) {
        return block_reg->blocks[id].name;
    }
    using namespace voxel::block_ids;
    switch (id) {
        case air: return "air";
        case grass: return "grass";
        case dirt: return "dirt";
        case stone: return "stone";
        case oak_wood: return "oak_wood";
        case deepslate: return "deepslate";
        case iron_ore: return "iron_ore";
        case diamond_ore: return "diamond_ore";
        case oak_log: return "oak_log";
        case oak_leaves: return "oak_leaves";
        case water: return "water";
        case sand: return "sand";
        case sandstone: return "sandstone";
        case cactus: return "cactus";
        case flower: return "flower";
        case tall_grass: return "tall_grass";
        case bedrock: return "bedrock";
        case daisy: return "daisy";
        case cornflower: return "cornflower";
        case poppy: return "poppy";
        case short_grass: return "short_grass";
        case fern: return "fern";
        case coal_ore: return "coal_ore";
        case palm_log: return "palm_log";
        case palm_leaves: return "palm_leaves";
        case snow: return "snow";
        case ice: return "ice";
        case pine_log: return "pine_log";
        case pine_leaves: return "pine_leaves";
        case oak_planks: return "oak_planks";
        case palm_planks: return "palm_planks";
        case pine_planks: return "pine_planks";
        case torch: return "torch";
        case podzol: return "podzol";
        case red_sand: return "red_sand";
        case red_sandstone: return "red_sandstone";
        case terracotta: return "terracotta";
        case terracotta_orange: return "terracotta_orange";
        case mud: return "mud";
        case moss_block: return "moss_block";
        case birch_log: return "birch_log";
        case birch_leaves: return "birch_leaves";
        case acacia_log: return "acacia_log";
        case acacia_leaves: return "acacia_leaves";
        case jungle_log: return "jungle_log";
        case jungle_leaves: return "jungle_leaves";
        case cherry_log: return "cherry_log";
        case cherry_leaves: return "cherry_leaves";
        case tulip_red: return "tulip_red";
        case tulip_orange: return "tulip_orange";
        case tulip_pink: return "tulip_pink";
        case tulip_white: return "tulip_white";
        case blue_orchid: return "blue_orchid";
        case allium: return "allium";
        case lily_of_the_valley: return "lily_of_the_valley";
        case deadbush: return "deadbush";
        case mushroom_red: return "mushroom_red";
        case mushroom_brown: return "mushroom_brown";
        case lava: return "lava";
        case gold_ore: return "gold_ore";
        case copper_ore: return "copper_ore";
        case obsidian: return "obsidian";
        case bed: return "bed";
        case chest: return "chest";
        case furnace: return "furnace";
        case crafting_table: return "crafting_table";
        default: return "stone";
    }
}

const char* biome_kind_to_str(BiomeKind k) {
    switch (k) {
        case BiomeKind::LAND: return "land";
        case BiomeKind::OCEAN: return "ocean";
        case BiomeKind::RIVER: return "river";
        case BiomeKind::BEACH: return "beach";
    }
    return "land";
}

const char* relief_noise_to_str(ReliefNoise r) {
    switch (r) {
        case ReliefNoise::MOUNTAIN: return "mountain";
        case ReliefNoise::PLATEAU: return "plateau";
        case ReliefNoise::DUNE: return "dune";
        case ReliefNoise::TERRAIN: return "terrain";
    }
    return "mountain";
}

const char* tree_shape_to_str(TreeProfile::Shape s) {
    switch (s) {
        case TreeProfile::Shape::OAK: return "oak";
        case TreeProfile::Shape::PALM: return "palm";
        case TreeProfile::Shape::PINE: return "pine";
    }
    return "oak";
}

const char* transition_curve_to_str(TransitionCurve c) {
    switch (c) {
        case TransitionCurve::LINEAR: return "linear";
        case TransitionCurve::SMOOTHSTEP: return "smoothstep";
        case TransitionCurve::SMOOTHERSTEP: return "smootherstep";
        case TransitionCurve::SHARP: return "sharp";
        case TransitionCurve::EASE_IN: return "ease_in";
        case TransitionCurve::EASE_OUT: return "ease_out";
        case TransitionCurve::STEPPED: return "stepped";
    }
    return "smootherstep";
}

nlohmann::ordered_json noise_to_json(const TerrainNoiseProfile& p) {
    nlohmann::ordered_json j;
    j["frequency"] = p.frequency;
    j["octaves"] = p.octaves;
    j["lacunarity"] = p.lacunarity;
    j["gain"] = p.gain;
    return j;
}

nlohmann::ordered_json plants_to_json(const std::vector<WeightedPlant>& list, const BlockRegistry* block_reg) {
    nlohmann::ordered_json arr = nlohmann::ordered_json::array();
    for (const auto& p : list) {
        nlohmann::ordered_json item;
        item["block"] = block_name_from_id(p.block, block_reg);
        item["weight"] = std::max(1, p.weight);
        if (p.min_height != 1 || p.max_height != 1) {
            item["min_height"] = std::max(1, p.min_height);
            item["max_height"] = std::max(std::max(1, p.min_height), p.max_height);
        }
        arr.push_back(std::move(item));
    }
    return arr;
}

void sanitize_noise(TerrainNoiseProfile& p) {
    p.frequency = std::clamp(p.frequency, 0.00005f, 0.25f);
    p.octaves = std::clamp(p.octaves, 1, 10);
    p.lacunarity = std::clamp(p.lacunarity, 1.5f, 3.0f);
    p.gain = std::clamp(p.gain, 0.1f, 0.9f);
}

} // namespace

void BiomeRegistry::sanitize() {
    world.climate_span = std::max(0.01f, world.climate_span);
    world.coast_span = std::max(0.01f, world.coast_span);
    world.dry_coast_span = std::max(0.01f, world.dry_coast_span);
    world.dry_coast_clamp = std::clamp(world.dry_coast_clamp, 0.0f, 1.0f);
    world.river_width = std::clamp(world.river_width, 0.0f, 1.0f);
    sanitize_noise(world.terrain);
    sanitize_noise(world.climate);
    sanitize_noise(world.dune);
    sanitize_noise(world.mountain);
    sanitize_noise(world.ocean);
    sanitize_noise(world.river);

    if (biomes.empty()) {
        biomes.push_back(make_default_biome(0, "plains", world));
    }

    for (auto& b : biomes) {
        if (b.name.empty()) b.name = "biome_" + std::to_string(b.id);
        b.climate_min = std::clamp(b.climate_min, 0.0f, 1.0f);
        b.climate_max = std::clamp(b.climate_max, b.climate_min, 1.0f);
        b.height_anchor = std::clamp(b.height_anchor, 0.0f, 1.0f);
        b.rarity = std::clamp(b.rarity, 0, 100);
        b.ridge_power = std::clamp(b.ridge_power, 0.1f, 6.0f);
        b.plateau_cap = std::clamp(b.plateau_cap, 0.55f, 1.0f);
        b.soil_depth = std::clamp(b.soil_depth, 0, 64);
        b.deep_rock_below_y = std::clamp(b.deep_rock_below_y, WORLD_BEDROCK_Y, 255);
        b.selection_influence = std::clamp(b.selection_influence, 0.0f, 1.0f);

        for (auto& so : b.surface_overrides) {
            so.climate_min = std::clamp(so.climate_min, 0.0f, 1.0f);
            so.climate_max = std::clamp(so.climate_max, so.climate_min, 1.0f);
            if (so.surface == 0) so.surface = voxel::block_ids::dirt;
        }

        for (auto& st : b.strata) {
            if (st.block == 0) st.block = voxel::block_ids::stone;
            st.min_depth = std::max(1, st.min_depth);
            st.max_depth = std::max(st.min_depth, st.max_depth);
            st.max_y = std::max(st.min_y, st.max_y);
        }

        for (auto& tr : b.trees) {
            tr.max_per_chunk = std::clamp(tr.max_per_chunk, 0, 32);
            tr.min_height = std::clamp(tr.min_height, 2, 32);
            tr.max_height = std::clamp(tr.max_height, tr.min_height, 36);
            tr.crown_radius = std::clamp(tr.crown_radius, 1, 8);
            tr.climate_min = std::clamp(tr.climate_min, 0.0f, 1.0f);
            tr.climate_max = std::clamp(tr.climate_max, tr.climate_min, 1.0f);
            if (tr.trunk == 0) tr.trunk = voxel::block_ids::oak_log;
            if (tr.leaves == 0) tr.leaves = voxel::block_ids::oak_leaves;
        }

        b.vegetation.patch_size = std::clamp(b.vegetation.patch_size, 3, 64);
        b.vegetation.patch_chance = std::clamp(b.vegetation.patch_chance, 0, 1000);
        const int max_cluster = std::max(0, (b.vegetation.patch_size - 1) / 2);
        b.vegetation.cluster_radius = std::clamp(b.vegetation.cluster_radius, 0, max_cluster);
        b.vegetation.coverage_min = std::clamp(b.vegetation.coverage_min, 0, 1000);
        b.vegetation.coverage_max = std::clamp(b.vegetation.coverage_max, b.vegetation.coverage_min, 1000);
        b.vegetation.flowers_min = std::clamp(b.vegetation.flowers_min, 0, 1000);
        b.vegetation.flowers_max = std::clamp(b.vegetation.flowers_max, b.vegetation.flowers_min, 1000);
        b.vegetation.climate_min = std::clamp(b.vegetation.climate_min, 0.0f, 1.0f);
        b.vegetation.climate_max = std::clamp(b.vegetation.climate_max, b.vegetation.climate_min, 1.0f);
        for (auto& pl : b.vegetation.plants) {
            if (pl.block == 0) pl.block = voxel::block_ids::short_grass;
            pl.weight = std::max(1, pl.weight);
            pl.min_height = std::clamp(pl.min_height, 1, 8);
            pl.max_height = std::clamp(pl.max_height, pl.min_height, 8);
        }
        for (auto& fl : b.vegetation.flowers) {
            if (fl.block == 0) fl.block = voxel::block_ids::flower;
            fl.weight = std::max(1, fl.weight);
            fl.min_height = std::clamp(fl.min_height, 1, 8);
            fl.max_height = std::clamp(fl.max_height, fl.min_height, 8);
        }

        b.caves.density = std::clamp(b.caves.density, 0.0f, 3.0f);
        b.caves.connectivity = std::clamp(b.caves.connectivity, 0.0f, 1.0f);
        b.caves.cheese_threshold = std::clamp(b.caves.cheese_threshold, 0.1f, 1.5f);
        b.caves.spaghetti_threshold = std::clamp(b.caves.spaghetti_threshold, 0.0f, 0.2f);
        b.caves.noodle_threshold = std::clamp(b.caves.noodle_threshold, 0.0f, 0.1f);
        b.caves.pillar_threshold = std::clamp(b.caves.pillar_threshold, -0.5f, 1.0f);
        b.caves.min_y = std::clamp(b.caves.min_y, WORLD_BEDROCK_Y + 1, 255);
        b.caves.max_y = std::clamp(b.caves.max_y, b.caves.min_y, 255);
        b.caves.min_depth = std::clamp(b.caves.min_depth, 0, 64);
        b.caves.lush_bias = std::clamp(b.caves.lush_bias, -1.0f, 1.0f);
        b.caves.lava_chance = std::clamp(b.caves.lava_chance, 0.0f, 2.0f);
        b.caves.lava_level = std::clamp(b.caves.lava_level, WORLD_BEDROCK_Y, 64);
    }

    // Sanitize pairwise transition rules (deduplicate unordered pairs and drop missing biomes)
    std::unordered_set<uint16_t> valid_ids;
    for (const auto& b : biomes) valid_ids.insert(b.id);

    std::vector<BiomeTransitionRule> clean_transitions;
    std::unordered_set<uint32_t> seen_pairs;
    max_transition_width = 0.08f;
    for (auto tr : transitions) {
        if (tr.biome_a == tr.biome_b) continue;
        if (!valid_ids.count(tr.biome_a) || !valid_ids.count(tr.biome_b)) continue;
        const uint16_t lo = std::min(tr.biome_a, tr.biome_b);
        const uint16_t hi = std::max(tr.biome_a, tr.biome_b);
        const uint32_t key = (uint32_t(lo) << 16) | uint32_t(hi);
        if (!seen_pairs.insert(key).second) continue;

        tr.width = std::clamp(tr.width, 0.01f, 0.35f);
        tr.curve_sharpness = std::clamp(tr.curve_sharpness, 0.25f, 4.0f);
        tr.terrace_steps = std::clamp(tr.terrace_steps, 2, 12);
        tr.elevation_offset = std::clamp(tr.elevation_offset, -24.0f, 24.0f);
        tr.border_noise_amp = std::clamp(tr.border_noise_amp, 0.0f, 0.18f);
        tr.border_patch_scale = std::clamp(tr.border_patch_scale, 2.0f, 32.0f);
        tr.material_blend_width = std::clamp(tr.material_blend_width, 0.0f, 0.25f);
        tr.transition_block_strength = std::clamp(tr.transition_block_strength, 0.0f, 1.0f);
        tr.flora_fade = std::clamp(tr.flora_fade, 0.0f, 1.0f);
        if (tr.transition_surface == 0) tr.transition_surface = voxel::block_ids::dirt;
        if (tr.transition_soil == 0) tr.transition_soil = voxel::block_ids::dirt;
        if (tr.enabled) {
            max_transition_width = std::max(max_transition_width,
                                            std::max(tr.width, tr.material_blend_width + tr.border_noise_amp));
        }
        clean_transitions.push_back(tr);
    }
    transitions = std::move(clean_transitions);

    // Rebuild sorted common LAND anchor indices so relief_pair_info runs allocation-free
    common_land_anchor_order.clear();
    common_land_anchor_order.reserve(biomes.size());
    for (size_t i = 0; i < biomes.size(); ++i) {
        if (biomes[i].kind == BiomeKind::LAND && biomes[i].rarity <= 1) {
            common_land_anchor_order.push_back(i);
        }
    }
    std::stable_sort(common_land_anchor_order.begin(), common_land_anchor_order.end(), [&](size_t x, size_t y) {
        return biomes[x].height_anchor < biomes[y].height_anchor;
    });
    cached_biome_count = biomes.size();
}

BiomeTransitionRule BiomeRegistry::make_default_transition(uint16_t id_a, uint16_t id_b) {
    BiomeTransitionRule r;
    r.biome_a = id_a;
    r.biome_b = id_b;
    r.enabled = true;
    r.width = 0.09f;
    r.height_curve = TransitionCurve::SMOOTHERSTEP;
    r.curve_sharpness = 1.0f;
    r.terrace_steps = 4;
    r.elevation_offset = 0.0f;
    r.border_noise_amp = 0.035f;
    r.border_patch_scale = 8.0f;
    r.material_blend_width = 0.045f;
    r.use_transition_block = false;
    r.transition_surface = voxel::block_ids::dirt;
    r.transition_soil = voxel::block_ids::dirt;
    r.transition_block_strength = 0.65f;
    r.flora_fade = 0.30f;
    return r;
}

uint16_t BiomeRegistry::next_free_id() const {
    std::unordered_set<uint16_t> used;
    for (const auto& b : biomes) used.insert(b.id);
    uint16_t cand = 0;
    while (used.count(cand)) ++cand;
    return cand;
}

BiomeDefinition BiomeRegistry::make_default_biome(uint16_t id, const std::string& name, const TerrainWorldProfile& world) {
    BiomeDefinition b;
    b.id = id;
    b.name = name;
    b.kind = BiomeKind::LAND;
    b.climate_min = 0.40f;
    b.climate_max = 0.60f;
    b.height_anchor = 0.50f;
    b.priority = 5;
    b.rarity = 1;
    b.base_height = static_cast<float>(world.base_height);
    b.terrain_amplitude = world.amplitude;
    b.height_scale = 0.6f;
    b.ridge_amplitude = 6.0f;
    b.ridge_power = 1.2f;
    b.height_bias = 0.0f;
    b.plateau_cap = 1.0f;
    b.relief_noise = ReliefNoise::TERRAIN;
    b.dry_coast = false;
    b.surface_water = true;
    b.surface_fill = voxel::block_ids::water;
    b.surface = voxel::block_ids::grass;
    b.soil = voxel::block_ids::dirt;
    b.rock = voxel::block_ids::stone;
    b.deep_rock = voxel::block_ids::deepslate;
    b.soil_depth = 6;
    b.deep_rock_below_y = -32;
    TreeProfile default_tree;
    default_tree.shape = TreeProfile::Shape::OAK;
    default_tree.max_per_chunk = 3;
    default_tree.min_height = 5;
    default_tree.max_height = 8;
    default_tree.crown_radius = 2;
    default_tree.trunk = voxel::block_ids::oak_log;
    default_tree.leaves = voxel::block_ids::oak_leaves;
    b.trees.push_back(default_tree);
    b.vegetation.patch_size = 16;
    b.vegetation.patch_chance = 350;
    b.vegetation.cluster_radius = 2;
    b.vegetation.coverage_min = 250;
    b.vegetation.coverage_max = 450;
    b.vegetation.flowers_min = 20;
    b.vegetation.flowers_max = 40;
    b.vegetation.plants = {{voxel::block_ids::short_grass, 60, 1, 1}, {voxel::block_ids::tall_grass, 30, 1, 1}, {voxel::block_ids::fern, 10, 1, 1}};
    b.vegetation.flowers = {{voxel::block_ids::flower, 2, 1, 1}, {voxel::block_ids::daisy, 2, 1, 1}};
    return b;
}

std::string BiomeRegistry::to_json_string(const BlockRegistry* block_reg) const {
    nlohmann::ordered_json root;
    root["version"] = version;

    nlohmann::ordered_json w;
    w["base_height"] = world.base_height;
    w["sea_level"] = world.sea_level;
    w["amplitude"] = world.amplitude;
    w["climate_start"] = world.climate_start;
    w["climate_span"] = world.climate_span;
    w["coast_start"] = world.coast_start;
    w["coast_span"] = world.coast_span;
    w["dry_coast_start"] = world.dry_coast_start;
    w["dry_coast_span"] = world.dry_coast_span;
    w["coast_blend_start"] = world.coast_blend_start;
    w["coast_blend_end"] = world.coast_blend_end;
    w["wet_coast_offset"] = world.wet_coast_offset;
    w["dry_coast_offset"] = world.dry_coast_offset;
    w["dry_coast_clamp"] = world.dry_coast_clamp;
    w["river_width"] = world.river_width;
    w["river_bed_offset"] = world.river_bed_offset;

    nlohmann::ordered_json noises;
    noises["terrain"] = noise_to_json(world.terrain);
    noises["climate"] = noise_to_json(world.climate);
    noises["dune"] = noise_to_json(world.dune);
    noises["mountain"] = noise_to_json(world.mountain);
    noises["ocean"] = noise_to_json(world.ocean);
    noises["river"] = noise_to_json(world.river);
    w["noises"] = std::move(noises);
    root["world"] = std::move(w);

    nlohmann::ordered_json arr = nlohmann::ordered_json::array();
    for (const auto& b : biomes) {
        nlohmann::ordered_json jb;
        jb["id"] = b.id;
        jb["name"] = b.name;
        jb["rarity"] = b.rarity;

        nlohmann::ordered_json sel;
        sel["kind"] = biome_kind_to_str(b.kind);
        sel["climate_min"] = b.climate_min;
        sel["climate_max"] = b.climate_max;
        sel["priority"] = b.priority;
        sel["rarity"] = b.rarity;
        if (b.kind != BiomeKind::LAND) {
            sel["height_max_offset"] = b.selection_height_offset;
            sel["min_influence"] = b.selection_influence;
        }
        jb["selection"] = std::move(sel);

        if (b.kind == BiomeKind::LAND) {
            nlohmann::ordered_json rel;
            rel["anchor"] = b.height_anchor;
            rel["base_height"] = b.base_height;
            rel["amplitude"] = b.terrain_amplitude;
            rel["noise"] = relief_noise_to_str(b.relief_noise);
            rel["scale"] = b.height_scale;
            rel["ridge_amplitude"] = b.ridge_amplitude;
            rel["ridge_power"] = b.ridge_power;
            rel["plateau_cap"] = b.plateau_cap;
            rel["bias"] = b.height_bias;
            jb["relief"] = std::move(rel);
        }

        nlohmann::ordered_json mat;
        mat["surface"] = block_name_from_id(b.surface, block_reg);
        mat["soil"] = block_name_from_id(b.soil, block_reg);
        mat["rock"] = block_name_from_id(b.rock, block_reg);
        mat["deep_rock"] = block_name_from_id(b.deep_rock, block_reg);
        jb["materials"] = std::move(mat);

        jb["soil_depth"] = b.soil_depth;
        jb["deep_rock_below_y"] = b.deep_rock_below_y;
        if (b.dry_coast) jb["dry_coast"] = true;
        if (!b.surface_water) jb["surface_water"] = false;
        if (b.surface_fill != voxel::block_ids::water) {
            jb["surface_fill"] = block_name_from_id(b.surface_fill, block_reg);
        }

        if (!b.surface_overrides.empty()) {
            nlohmann::ordered_json sov = nlohmann::ordered_json::array();
            for (const auto& o : b.surface_overrides) {
                nlohmann::ordered_json jo;
                jo["climate_min"] = o.climate_min;
                jo["climate_max"] = o.climate_max;
                jo["surface"] = block_name_from_id(o.surface, block_reg);
                if (o.soil_depth >= 0) jo["soil_depth"] = o.soil_depth;
                sov.push_back(std::move(jo));
            }
            jb["surface_overrides"] = std::move(sov);
        }

        if (!b.strata.empty()) {
            nlohmann::ordered_json sta = nlohmann::ordered_json::array();
            for (const auto& s : b.strata) {
                nlohmann::ordered_json js;
                js["block"] = block_name_from_id(s.block, block_reg);
                js["min_depth"] = s.min_depth;
                js["max_depth"] = s.max_depth;
                js["min_y"] = s.min_y;
                js["max_y"] = s.max_y;
                sta.push_back(std::move(js));
            }
            jb["strata"] = std::move(sta);
        }

        auto tree_to_json = [&](const TreeProfile& tp) {
            nlohmann::ordered_json tr;
            tr["shape"] = tree_shape_to_str(tp.shape);
            tr["max_per_chunk"] = tp.max_per_chunk;
            tr["min_height"] = tp.min_height;
            tr["max_height"] = tp.max_height;
            tr["crown_radius"] = tp.crown_radius;
            tr["trunk"] = block_name_from_id(tp.trunk, block_reg);
            tr["leaves"] = block_name_from_id(tp.leaves, block_reg);
            tr["climate_min"] = tp.climate_min;
            tr["climate_max"] = tp.climate_max;
            return tr;
        };

        if (b.trees.empty()) {
            jb["trees"] = nlohmann::ordered_json::object();
        } else if (b.trees.size() == 1) {
            jb["trees"] = tree_to_json(b.trees.front());
        } else {
            nlohmann::ordered_json tarr = nlohmann::ordered_json::array();
            for (const auto& tp : b.trees) {
                tarr.push_back(tree_to_json(tp));
            }
            jb["trees"] = std::move(tarr);
        }

        if (b.vegetation.coverage_max > 0 || !b.vegetation.plants.empty() || !b.vegetation.flowers.empty()) {
            nlohmann::ordered_json vg;
            vg["patch_size"] = b.vegetation.patch_size;
            vg["patch_chance"] = b.vegetation.patch_chance;
            vg["cluster_radius"] = b.vegetation.cluster_radius;
            vg["coverage_min"] = b.vegetation.coverage_min;
            vg["coverage_max"] = b.vegetation.coverage_max;
            vg["flowers_min"] = b.vegetation.flowers_min;
            vg["flowers_max"] = b.vegetation.flowers_max;
            vg["climate_min"] = b.vegetation.climate_min;
            vg["climate_max"] = b.vegetation.climate_max;
            vg["plants"] = plants_to_json(b.vegetation.plants, block_reg);
            vg["flowers"] = plants_to_json(b.vegetation.flowers, block_reg);
            jb["vegetation"] = std::move(vg);
        }

        nlohmann::ordered_json cv;
        cv["enabled"] = b.caves.enabled;
        cv["density"] = b.caves.density;
        cv["connectivity"] = b.caves.connectivity;
        cv["cheese_threshold"] = b.caves.cheese_threshold;
        cv["spaghetti_threshold"] = b.caves.spaghetti_threshold;
        cv["noodle_threshold"] = b.caves.noodle_threshold;
        cv["pillar_threshold"] = b.caves.pillar_threshold;
        cv["min_y"] = b.caves.min_y;
        cv["max_y"] = b.caves.max_y;
        cv["min_depth"] = b.caves.min_depth;
        cv["lush_bias"] = b.caves.lush_bias;
        cv["lava_chance"] = b.caves.lava_chance;
        cv["lava_level"] = b.caves.lava_level;
        cv["allow_surface_openings"] = b.caves.allow_surface_openings;
        jb["caves"] = std::move(cv);

        arr.push_back(std::move(jb));
    }
    root["biomes"] = std::move(arr);

    if (!transitions.empty()) {
        nlohmann::ordered_json tarr = nlohmann::ordered_json::array();
        for (const auto& tr : transitions) {
            const auto* ba = find_biome_by_id(tr.biome_a);
            const auto* bb = find_biome_by_id(tr.biome_b);
            if (!ba || !bb) continue;
            nlohmann::ordered_json jt;
            jt["biome_a"] = ba->name;
            jt["biome_b"] = bb->name;
            jt["biome_a_id"] = tr.biome_a;
            jt["biome_b_id"] = tr.biome_b;
            jt["enabled"] = tr.enabled;
            jt["width"] = tr.width;
            jt["height_curve"] = transition_curve_to_str(tr.height_curve);
            jt["curve_sharpness"] = tr.curve_sharpness;
            jt["terrace_steps"] = tr.terrace_steps;
            jt["elevation_offset"] = tr.elevation_offset;
            jt["border_noise_amp"] = tr.border_noise_amp;
            jt["border_patch_scale"] = tr.border_patch_scale;
            jt["material_blend_width"] = tr.material_blend_width;
            jt["use_transition_block"] = tr.use_transition_block;
            jt["transition_surface"] = block_name_from_id(tr.transition_surface, block_reg);
            jt["transition_soil"] = block_name_from_id(tr.transition_soil, block_reg);
            jt["transition_block_strength"] = tr.transition_block_strength;
            jt["flora_fade"] = tr.flora_fade;
            tarr.push_back(std::move(jt));
        }
        if (!tarr.empty()) {
            root["transitions"] = std::move(tarr);
        }
    }

    return root.dump(1, '\t');
}

bool BiomeRegistry::save(const std::string& json_path, const BlockRegistry* block_reg) const {
    std::ofstream out(json_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        std::cerr << "Error: could not write biome registry to " << json_path << "\n";
        return false;
    }
    out << to_json_string(block_reg) << "\n";
    return out.good();
}

std::shared_ptr<const BiomeRegistry> BiomeRegistry::make_focused_preview(size_t biome_index) const {
    auto copy = std::make_shared<BiomeRegistry>(*this);
    copy->sanitize();
    if (copy->biomes.empty()) return copy;
    if (biome_index >= copy->biomes.size()) biome_index = 0;

    BiomeDefinition target = copy->biomes[biome_index];
    const float orig_cmin = target.climate_min;
    const float orig_cmax = target.climate_max;
    target.climate_min = 0.0f;
    target.climate_max = 1.0f;
    target.rarity = 1;
    target.priority = 1000;

    if (target.kind == BiomeKind::LAND) {
        // Show the selected land biome across the preview area with its exact relief,
        // noises, materials, overrides, strata, trees, vegetation, and caves.
        // Center the climate sampling around the biome's natural climate band so
        // climate-gated trees, vegetation, and surface_overrides appear immediately.
        const float mid_climate = 0.5f * (orig_cmin + orig_cmax);
        copy->world.climate_start = -mid_climate * copy->world.climate_span;
        copy->biomes.clear();
        copy->biomes.push_back(target);
        copy->world.coast_start = -10.0f;
        copy->world.dry_coast_start = -10.0f;
        copy->sanitize();
        return copy;
    }

    // For overlay biomes (OCEAN, BEACH, RIVER), provide a clean host land biome and
    // tune coast offsets so the selected overlay biome is clearly showcased.
    BiomeDefinition host = make_default_biome(999, "preview_host", copy->world);
    host.climate_min = 0.0f;
    host.climate_max = 1.0f;
    host.rarity = 1;
    host.priority = 1;
    host.trees.clear();
    host.vegetation.coverage_max = 0;

    if (target.kind == BiomeKind::OCEAN) {
        host.base_height = float(copy->world.sea_level - 8);
        host.terrain_amplitude = 5.0f;
        host.height_scale = 0.5f;
        host.ridge_amplitude = 2.0f;
        copy->world.coast_start = 10.0f;
        copy->biomes.clear();
        copy->biomes.push_back(host);
        copy->biomes.push_back(target);
    } else if (target.kind == BiomeKind::BEACH) {
        host.base_height = float(copy->world.sea_level + 1);
        host.terrain_amplitude = 4.0f;
        host.height_scale = 0.4f;
        host.ridge_amplitude = 2.0f;
        copy->world.coast_start = 0.35f;
        copy->world.coast_span = 0.7f;
        copy->biomes.clear();
        copy->biomes.push_back(host);
        copy->biomes.push_back(target);
        // Include a matching ocean overlay below sea level for shoreline realism
        for (const auto& b : biomes) {
            if (b.kind == BiomeKind::OCEAN) {
                BiomeDefinition oc = b;
                oc.climate_min = 0.0f;
                oc.climate_max = 1.0f;
                oc.rarity = 1;
                oc.priority = 10;
                copy->biomes.push_back(oc);
                break;
            }
        }
    } else if (target.kind == BiomeKind::RIVER) {
        host.base_height = float(copy->world.sea_level + 2);
        host.terrain_amplitude = 4.0f;
        host.height_scale = 0.35f;
        host.ridge_amplitude = 2.0f;
        copy->world.coast_start = -10.0f;
        copy->biomes.clear();
        copy->biomes.push_back(host);
        copy->biomes.push_back(target);
    }

    copy->sanitize();
    return copy;
}

std::shared_ptr<const BiomeRegistry> BiomeRegistry::make_transition_preview(size_t biome_a_index, size_t biome_b_index) const {
    auto copy = std::make_shared<BiomeRegistry>(*this);
    copy->sanitize();
    if (copy->biomes.empty()) return copy;
    if (biome_a_index >= copy->biomes.size()) biome_a_index = 0;
    if (biome_b_index >= copy->biomes.size()) biome_b_index = (copy->biomes.size() > 1) ? 1 : 0;
    if (biome_a_index == biome_b_index) {
        return make_focused_preview(biome_a_index);
    }

    auto prepare_side = [&](BiomeDefinition b, float cmin, float cmax, float anchor) {
        if (b.kind == BiomeKind::OCEAN) {
            b.base_height = float(copy->world.sea_level - 8);
            b.terrain_amplitude = 5.0f;
            b.height_scale = 0.45f;
            b.ridge_amplitude = 2.0f;
            b.height_bias = 0.0f;
            b.surface_water = true;
        } else if (b.kind == BiomeKind::BEACH) {
            b.base_height = float(copy->world.sea_level + 1);
            b.terrain_amplitude = 3.5f;
            b.height_scale = 0.35f;
            b.ridge_amplitude = 1.5f;
            b.height_bias = 0.0f;
        } else if (b.kind == BiomeKind::RIVER) {
            b.base_height = float(copy->world.sea_level - 2);
            b.terrain_amplitude = 3.0f;
            b.height_scale = 0.30f;
            b.ridge_amplitude = 1.0f;
            b.height_bias = 0.0f;
            b.surface_water = true;
        }
        b.kind = BiomeKind::LAND;
        b.climate_min = cmin;
        b.climate_max = cmax;
        b.height_anchor = anchor;
        b.rarity = 1;
        b.priority = 100;
        // Ensure trees and vegetation appear in the synthetic [0..0.5] / [0.5..1] band
        for (auto& tr : b.trees) {
            tr.climate_min = 0.0f;
            tr.climate_max = 1.0f;
        }
        b.vegetation.climate_min = 0.0f;
        b.vegetation.climate_max = 1.0f;
        return b;
    };

    BiomeDefinition ba = prepare_side(copy->biomes[biome_a_index], 0.0f, 0.50f, 0.25f);
    BiomeDefinition bb = prepare_side(copy->biomes[biome_b_index], 0.50f, 1.0f, 0.75f);

    // Keep only the transition rule matching this pair (if any)
    std::vector<BiomeTransitionRule> kept;
    if (const auto* rule = copy->find_transition(ba.id, bb.id)) {
        kept.push_back(*rule);
    }

    copy->biomes.clear();
    copy->biomes.push_back(std::move(ba));
    copy->biomes.push_back(std::move(bb));
    copy->transitions = std::move(kept);
    copy->world.coast_start = -10.0f;
    copy->world.dry_coast_start = -10.0f;
    copy->preview_linear_climate = true;
    copy->preview_linear_span = 112.0f;
    copy->sanitize();
    return copy;
}

std::shared_ptr<const BiomeRegistry> BiomeRegistry::defaults() {
    static const std::shared_ptr<const BiomeRegistry> fallback = [] {
        auto r = std::make_shared<BiomeRegistry>();
        BiomeDefinition plains;
        plains.id = 0;
        plains.name = "plains";
        plains.kind = BiomeKind::LAND;
        plains.surface = voxel::block_ids::grass;
        plains.soil = voxel::block_ids::dirt;
        plains.rock = voxel::block_ids::stone;
        plains.deep_rock = voxel::block_ids::deepslate;
        plains.base_height = static_cast<float>(r->world.base_height);
        plains.terrain_amplitude = r->world.amplitude;
        r->biomes.push_back(plains);
        r->sanitize();
        return r;
    }();
    return fallback;
}

} // namespace vox
