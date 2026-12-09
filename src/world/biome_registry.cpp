#include "biome_registry.h"
#include "biome_rarity.h"
#include "terrain_transition.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>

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

void BiomeRegistry::relief_pair(float climate, const BiomeDefinition*& a, const BiomeDefinition*& b, float& blend) const {
    std::vector<const BiomeDefinition*> lands;
    for (const auto& biome : biomes) {
        if (biome.kind == BiomeKind::LAND && biome.rarity <= 1) lands.push_back(&biome);
    }
    std::sort(lands.begin(), lands.end(), [](const BiomeDefinition* x, const BiomeDefinition* y) {
        return x->height_anchor < y->height_anchor;
    });
    if (lands.empty()) {
        a = b = &biomes.front();
        blend = 0.0f;
        return;
    }
    if (climate <= lands.front()->height_anchor) {
        a = b = lands.front();
        blend = 0.0f;
        return;
    }
    if (climate >= lands.back()->height_anchor) {
        a = b = lands.back();
        blend = 0.0f;
        return;
    }
    for (size_t i = 0; i + 1 < lands.size(); ++i) {
        if (climate <= lands[i + 1]->height_anchor) {
            a = lands[i];
            b = lands[i + 1];
            float span = b->height_anchor - a->height_anchor;
            float t = span > 0.0f ? (climate - a->height_anchor) / span : 0.0f;
            t = std::clamp(t, 0.0f, 1.0f);
            // Use a second smooth interpolation layer before the final
            // parameter lerps. This keeps the biome identity transition and
            // the terrain-height transition from changing at the same rate.
            blend = t * t * (3.0f - 2.0f * t);
            blend = blend * blend * (3.0f - 2.0f * blend);
            return;
        }
    }
    a = b = lands.back();
    blend = 0.0f;
}

int BiomeRegistry::max_tree_candidates() const {
    int m = 0;
    for (const auto& b : biomes) m = std::max(m, b.trees.max_per_chunk);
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
            b.rarity = s.value("rarity", 1);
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

        if (d.contains("trees") && d["trees"].is_object()) {
            const auto& tr = d["trees"];
            std::string shape = tr.value("shape", "oak");
            if (shape == "oak") b.trees.shape = TreeProfile::Shape::OAK;
            else if (shape == "palm") b.trees.shape = TreeProfile::Shape::PALM;
            else if (shape == "pine") b.trees.shape = TreeProfile::Shape::PINE;
            b.trees.max_per_chunk = tr.value("max_per_chunk", 0);
            b.trees.min_height = tr.value("min_height", 5);
            b.trees.max_height = tr.value("max_height", std::max(7, b.trees.min_height));
            b.trees.crown_radius = tr.value("crown_radius", 2);
            b.trees.trunk = parse_block(tr, "trunk", voxel::block_ids::oak_log);
            b.trees.leaves = parse_block(tr, "leaves", voxel::block_ids::oak_leaves);
            b.trees.climate_min = tr.value("climate_min", 0.0f);
            b.trees.climate_max = tr.value("climate_max", 1.0f);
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
            b.caves.cheese_threshold = cv.value("cheese_threshold", b.caves.cheese_threshold);
            b.caves.spaghetti_threshold = cv.value("spaghetti_threshold", b.caves.spaghetti_threshold);
            b.caves.noodle_threshold = cv.value("noodle_threshold", b.caves.noodle_threshold);
            b.caves.lush_bias = cv.value("lush_bias", b.caves.lush_bias);
            b.caves.lava_chance = cv.value("lava_chance", b.caves.lava_chance);
            b.caves.lava_level = cv.value("lava_level", b.caves.lava_level);
            b.caves.allow_surface_openings = cv.value("allow_surface_openings", b.caves.allow_surface_openings);
        }

        reg->biomes.push_back(std::move(b));
    }

    if (reg->biomes.empty()) return defaults();
    return reg;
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
        return r;
    }();
    return fallback;
}

} // namespace vox
