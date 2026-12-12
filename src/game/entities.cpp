#include "entities.h"
#include "items.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>

namespace vox {
namespace {

struct MobDims {
    float radius;
    float height;
    float walk_speed;
    float max_hp;
    Vec3 offset{0.0f};
};

MobDims mob_dims(EntityModelType type, const std::array<MobRuntimeDefinition, size_t(EntityModelType::COUNT)>& definitions) {
    MobDims dims{};
    switch (type) {
        case EntityModelType::PIG:      dims = {0.45f, 0.90f, 1.8f, 10.0f}; break;
        case EntityModelType::COW:      dims = {0.45f, 1.40f, 1.6f, 12.0f}; break;
        case EntityModelType::SHEEP:    dims = {0.45f, 1.30f, 1.7f, 10.0f}; break;
        case EntityModelType::SPIDER:   dims = {0.65f, 0.85f, 3.1f, 14.0f}; break;
        case EntityModelType::SKELETON: dims = {0.32f, 1.85f, 2.3f, 16.0f}; break;
        default:                        dims = {0.30f, 1.80f, 4.3f, 20.0f}; break;
    }
    const auto index = static_cast<size_t>(type);
    if (index < definitions.size() && definitions[index].configured) {
        const auto& definition = definitions[index];
        dims.radius = definition.radius;
        dims.height = definition.height;
        dims.walk_speed = definition.walk_speed;
        dims.max_hp = definition.max_health;
        dims.offset = definition.hitbox_offset;
    }
    return dims;
}

void play_mob_sound(AudioSystem& audio, const std::string& configured_path, SoundEffect fallback, float gain) {
    if (!configured_path.empty() && audio.play_asset_file(configured_path, gain)) return;
    audio.play(fallback, gain);
}

bool json_number(const nlohmann::json& object, const char* key, double& value) {
    if (!object.is_object() || !object.contains(key) || !object[key].is_number()) return false;
    value = object[key].get<double>();
    return std::isfinite(value);
}

bool json_boolean(const nlohmann::json& object, const char* key, bool& value) {
    if (!object.is_object() || !object.contains(key) || !object[key].is_boolean()) return false;
    value = object[key].get<bool>();
    return true;
}

bool builtin_model_type(const std::string& name, EntityModelType& out_type) {
    if (name == "pig") out_type = EntityModelType::PIG;
    else if (name == "cow") out_type = EntityModelType::COW;
    else if (name == "sheep") out_type = EntityModelType::SHEEP;
    else if (name == "spider") out_type = EntityModelType::SPIDER;
    else if (name == "skeleton") out_type = EntityModelType::SKELETON;
    else return false;
    return true;
}

bool ray_aabb(const Vec3& orig, const Vec3& dir, const Vec3& bmin, const Vec3& bmax, float& out_t) {
    float tmin = 0.0f;
    float tmax = 1e9f;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(dir[i]) < 1e-6f) {
            if (orig[i] < bmin[i] || orig[i] > bmax[i]) return false;
        } else {
            float inv = 1.0f / dir[i];
            float t1 = (bmin[i] - orig[i]) * inv;
            float t2 = (bmax[i] - orig[i]) * inv;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
    }
    out_t = tmin;
    return true;
}

} // namespace

bool EntityManager::load_mob_definitions(const std::string& assets_dir, std::vector<std::string>& warnings, std::string& out_error) {
    namespace fs = std::filesystem;
    const fs::path root = fs::path(assets_dir) / "data" / "mobs";
    std::error_code ec;
    if (!fs::exists(root, ec)) {
        if (ec) { out_error = "Nao foi possivel verificar o diretorio de mobs: " + ec.message(); return false; }
        mob_definitions_ = {};
        configured_spawn_timers_.fill(0.0f);
        warnings.clear();
        out_error.clear();
        return true;
    }
    if (!fs::is_directory(root, ec) || ec) {
        out_error = "Diretorio de mobs invalido: " + root.string();
        return false;
    }

    std::vector<fs::path> files;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec) || ec) continue;
        const fs::path file = it->path() / "mob.json";
        if (fs::is_regular_file(file, ec) && !ec) files.push_back(file);
        ec.clear();
    }
    if (ec) { out_error = "Falha ao listar definicoes de mobs: " + ec.message(); return false; }
    std::sort(files.begin(), files.end());

    std::array<MobRuntimeDefinition, size_t(EntityModelType::COUNT)> loaded{};
    warnings.clear();
    for (const auto& file : files) {
        nlohmann::json data;
        try {
            std::ifstream stream(file);
            if (!stream) { warnings.push_back(file.string() + ": nao foi possivel abrir o arquivo"); continue; }
            stream >> data;
        } catch (const std::exception& exception) {
            warnings.push_back(file.string() + ": JSON invalido: " + exception.what());
            continue;
        }
        if (!data.is_object() || !data.contains("model") || !data["model"].is_object() ||
            !data["model"].contains("format") || !data["model"]["format"].is_string() ||
            (data["model"]["format"] != "builtin" && data["model"]["format"] != "cubes_v1") ||
            !data["model"].contains("builtin_type") || !data["model"]["builtin_type"].is_string()) {
            warnings.push_back(file.string() + ": selecione um modelo builtin ou cubes_v1 com tipo de entidade suportado");
            continue;
        }

        EntityModelType type{};
        if (!builtin_model_type(data["model"]["builtin_type"].get<std::string>(), type)) {
            warnings.push_back(file.string() + ": modelo nao suportado pelo runtime; use pig, cow, sheep, spider ou skeleton");
            continue;
        }
        if (data["model"]["format"] == "cubes_v1") {
            EntityModelMesh custom_mesh;
            std::string model_error;
            if (!build_cuboid_entity_model_from_json(type, data["model"], custom_mesh, model_error, false)) {
                warnings.push_back(file.string() + ": modelo cubes_v1 invalido: " + model_error);
                continue;
            }
        }
        const size_t index = static_cast<size_t>(type);
        if (loaded[index].configured) {
            warnings.push_back(file.string() + ": modelo builtin duplicado; a primeira definicao valida permanece ativa");
            continue;
        }

        bool enabled = true;
        bool natural_enabled = false;
        bool persistent = true, despawn_enabled = true, save_health = true, save_ai_state = true;
        double despawn_distance = 96.0, max_lifetime_seconds = 0.0;
        bool pushable = true, block_collision = true, entity_collision = true;
        double step_height = 0.5;
        bool can_attack = false;
        bool can_receive_damage = true;
        double max_health = 0.0, initial_health = 0.0, health_regeneration = 0.0, health_regeneration_interval = 1.0;
        double attribute_experience = 0.0, drops_experience = 0.0;
        double width = 0.0, height = 0.0, depth = 0.0, walk_speed = 0.0, run_speed = 0.0, chase_speed = 0.0;
        double jump_force = 7.2, rotation_speed = 0.0, acceleration = 0.0, deceleration = 0.0;
        bool can_walk = true, can_run = true, can_jump = false, can_swim = false, can_float = false;
        double gravity_multiplier = 1.0, push_resistance = 0.0;
        double spawn_chance = 0.1, spawn_group_min = 1.0, spawn_group_max = 4.0, spawn_population_limit = 16.0;
        double spawn_attempt_interval = 10.0, spawn_min_player_distance = 24.0, spawn_max_player_distance = 96.0;
        double spawn_min_altitude = 0.0, spawn_max_altitude = 255.0;
        bool spawn_allow_caves = false, spawn_surface = true, spawn_solid_required = true;
        bool spawn_free_space_above = true, spawn_allow_water = false, spawn_allow_lava = false;
        double base_damage = 0.0, attack_range = 0.0, attack_interval = 0.0, attack_windup = 0.0, attack_recovery = 0.0;
        double attack_chance = 1.0, target_detection_range = 0.0;
        double vision_radius = 256.0, field_of_view_degrees = 360.0, aggression_distance = 256.0, target_memory_seconds = 0.0;
        bool requires_line_of_sight = false, detect_players = true;
        bool feedable = false, breedable = false, reproduction_enabled = false;
        double breeding_cooldown_seconds = 300.0, offspring_min = 1.0, offspring_max = 1.0;
        std::vector<uint16_t> breeding_item_ids, favorite_food_ids;
        double damage_received_multiplier = 0.0, damage_resistance = 0.0, knockback_resistance = 0.0;
        std::string breathing = "air";
        double max_submerged_seconds = 15.0, max_air_seconds = 15.0, drowning_damage = 2.0, fall_damage_multiplier = 1.0;
        double ambient_volume = 0.55, ambient_distance = 18.0, ambient_interval_min = 7.0, ambient_interval_max = 17.0, ambient_chance = 1.0;
        bool survives_water = false, lava_resistant = false, survives_lava = false;
        const auto object_field = [](const nlohmann::json& object, const char* key) -> const nlohmann::json& {
            static const nlohmann::json empty_object = nlohmann::json::object();
            return object.is_object() && object.contains(key) && object[key].is_object() ? object[key] : empty_object;
        };
        const auto& attributes = object_field(data, "attributes");
        const auto& health = object_field(attributes, "health");
        const auto& drops = object_field(data, "drops");
        const auto& persistence = object_field(data, "persistence");
        const auto& physics = object_field(data, "physics");
        const auto& hitbox = object_field(physics, "hitbox");
        const auto& movement = object_field(data, "movement");
        const auto& combat = object_field(data, "combat");
        const auto& ai = object_field(data, "ai");
        const auto& perception = object_field(ai, "perception");
        const auto& interaction = object_field(data, "interaction");
        const auto& reproduction = object_field(data, "reproduction");
        const auto& environment = object_field(data, "environment");
        const auto& sounds = object_field(data, "sounds");
        const auto& ambient_settings = object_field(sounds, "ambient_settings");
        const bool sounds_object_valid = !data.contains("sounds") || data["sounds"].is_object();
        const bool ambient_settings_object_valid = !sounds.contains("ambient_settings") || sounds["ambient_settings"].is_object();
        const auto& resistances = object_field(attributes, "resistances");
        const auto& spawn = object_field(data, "spawn");
        const auto& natural = object_field(spawn, "natural");
        const auto& altitude = object_field(spawn, "altitude");
        const auto& surface = object_field(spawn, "surface");
        const auto optional_natural_number = [&](const char* key, double& value) {
            return !natural.contains(key) || json_number(natural, key, value);
        };
        const auto optional_number = [&](const nlohmann::json& object, const char* key, double& value) {
            return !object.contains(key) || json_number(object, key, value);
        };
        const auto optional_boolean = [&](const nlohmann::json& object, const char* key, bool& value) {
            return !object.contains(key) || json_boolean(object, key, value);
        };
        const auto read_sound_path = [&](const char* key) {
            if (!sounds.contains(key)) return std::string{};
            if (!sounds[key].is_string()) {
                warnings.push_back(file.string() + ": sounds." + key + " deve ser um caminho WAV relativo a assets");
                return std::string{};
            }
            const std::string value = sounds[key].get<std::string>();
            const fs::path relative(value);
            if (value.size() > 260 || (!value.empty() && (relative.is_absolute() || relative.has_root_name() || relative.extension() != ".wav")) ||
                std::any_of(relative.begin(), relative.end(), [](const fs::path& component) { return component == ".."; })) {
                warnings.push_back(file.string() + ": sounds." + key + " deve apontar para um WAV dentro de assets");
                return std::string{};
            }
            return value;
        };
        bool breathing_valid = true;
        if (environment.contains("breathing")) {
            if (!environment["breathing"].is_string()) breathing_valid = false;
            else breathing = environment["breathing"].get<std::string>();
        }
        breathing_valid = breathing_valid && (breathing == "air" || breathing == "water" || breathing == "none");
        Vec3 hitbox_offset(0.0f);
        bool hitbox_offset_valid = true;
        if (hitbox.contains("offset")) {
            const auto& offset = hitbox["offset"];
            if (!offset.is_array() || offset.size() != 3) {
                hitbox_offset_valid = false;
            } else {
                for (size_t axis = 0; axis < 3; ++axis) {
                    if (!offset[axis].is_number()) {
                        hitbox_offset_valid = false;
                        break;
                    }
                    const double component = offset[axis].get<double>();
                    if (!std::isfinite(component) || component < -64.0 || component > 64.0) {
                        hitbox_offset_valid = false;
                        break;
                    }
                    hitbox_offset[static_cast<int>(axis)] = static_cast<float>(component);
                }
            }
        }
        bool experience_valid = optional_number(attributes, "experience", attribute_experience) &&
            attribute_experience >= 0.0 && attribute_experience <= 10000.0 && std::floor(attribute_experience) == attribute_experience;
        if (drops.contains("experience")) {
            experience_valid = experience_valid && json_number(drops, "experience", drops_experience) &&
                drops_experience >= 0.0 && drops_experience <= 10000.0 && std::floor(drops_experience) == drops_experience;
        }
        bool health_valid = json_number(health, "max", max_health);
        if (health_valid) {
            initial_health = max_health;
            health_valid = optional_number(health, "initial", initial_health) &&
                optional_number(health, "regeneration", health_regeneration) &&
                optional_number(health, "regeneration_interval", health_regeneration_interval);
        }
        bool movement_valid = json_number(movement, "walk_speed", walk_speed);
        if (movement_valid) {
            run_speed = walk_speed;
            chase_speed = walk_speed;
            movement_valid = optional_number(movement, "run_speed", run_speed) &&
                optional_number(movement, "chase_speed", chase_speed) &&
                optional_number(movement, "jump_force", jump_force) &&
                optional_number(movement, "rotation_speed", rotation_speed) &&
                optional_number(movement, "acceleration", acceleration) &&
                optional_number(movement, "deceleration", deceleration) &&
                optional_boolean(movement, "can_walk", can_walk) && optional_boolean(movement, "can_run", can_run) &&
                optional_boolean(movement, "can_jump", can_jump) && optional_boolean(movement, "can_swim", can_swim) &&
                optional_boolean(movement, "can_float", can_float);
        }
        const bool gravity_valid = optional_number(physics, "gravity", gravity_multiplier) &&
            optional_number(physics, "push_resistance", push_resistance) &&
            optional_boolean(physics, "pushable", pushable) &&
            optional_boolean(physics, "block_collision", block_collision) &&
            optional_boolean(physics, "entity_collision", entity_collision) &&
            optional_number(physics, "step_height", step_height);
        bool ai_behaviors_valid = true;
        std::vector<MobRuntimeBehavior> ai_behaviors;
        std::function<bool(const nlohmann::json&, MobRuntimeCondition&, int)> parse_condition;
        parse_condition = [&](const nlohmann::json& source, MobRuntimeCondition& destination, int depth) {
            if (!source.is_object() || depth > 8) return false;
            destination = MobRuntimeCondition{};
            if (source.contains("operator")) {
                if (!source["operator"].is_string() || !source.contains("rules") || !source["rules"].is_array() || source["rules"].size() > 64)
                    return false;
                destination.operation = source["operator"].get<std::string>();
                if (destination.operation != "AND" && destination.operation != "OR" && destination.operation != "NOT") return false;
                for (const auto& child : source["rules"]) {
                    MobRuntimeCondition parsed_child;
                    if (!parse_condition(child, parsed_child, depth + 1)) return false;
                    destination.rules.push_back(std::move(parsed_child));
                }
                return true;
            }
            if (!source.contains("type") || !source["type"].is_string()) return false;
            destination.operation.clear();
            destination.type = source["type"].get<std::string>();
            if (destination.type.empty()) return false;
            if (destination.type == "health_below" || destination.type == "health_above") destination.value = 0.5f;
            else if (destination.type == "target_distance_below" || destination.type == "target_distance_above") destination.value = 8.0f;
            if (source.contains("value")) {
                if (!source["value"].is_number()) return false;
                const double value = source["value"].get<double>();
                const bool health_condition = destination.type == "health_below" || destination.type == "health_above";
                const double maximum = health_condition ? 1.0 : 4096.0;
                if (!std::isfinite(value) || value < 0.0 || value > maximum) return false;
                destination.value = static_cast<float>(value);
            }
            return true;
        };
        const bool ai_behaviors_configured = ai.contains("behaviors");
        if (ai_behaviors_configured) {
            if (!ai["behaviors"].is_array()) {
                ai_behaviors_valid = false;
            } else {
                static const std::vector<std::string> runtime_behavior_types{
                    "idle", "wander", "look_around", "panic", "chase_target", "follow_player", "attack_target", "flee", "stay", "avoid_water"
                };
                for (const auto& behavior : ai["behaviors"]) {
                    if (!behavior.is_object() || !behavior.contains("type") || !behavior["type"].is_string()) {
                        ai_behaviors_valid = false;
                        break;
                    }
                    const std::string type = behavior["type"].get<std::string>();
                    if (!std::count(runtime_behavior_types.begin(), runtime_behavior_types.end(), type)) continue;
                    bool enabled = true;
                    double priority = 0.0, speed = 1.0, activation_distance = 0.0, interrupt_distance = 0.0, max_duration = 0.0;
                    MobRuntimeCondition conditions;
                    if (!optional_boolean(behavior, "enabled", enabled) ||
                        !optional_number(behavior, "priority", priority) || priority < 0.0 || priority > 100.0 || std::floor(priority) != priority ||
                        !optional_number(behavior, "speed", speed) || speed < 0.0 || speed > 10.0 ||
                        !optional_number(behavior, "activation_distance", activation_distance) || activation_distance < 0.0 || activation_distance > 4096.0 ||
                        !optional_number(behavior, "interrupt_distance", interrupt_distance) || interrupt_distance < 0.0 || interrupt_distance > 4096.0 ||
                        !optional_number(behavior, "max_duration", max_duration) || max_duration < 0.0 || max_duration > 3600.0 ||
                        (behavior.contains("conditions") && !parse_condition(behavior["conditions"], conditions, 0))) {
                        ai_behaviors_valid = false;
                        break;
                    }
                    if (enabled) {
                        const auto existing = std::find_if(ai_behaviors.begin(), ai_behaviors.end(), [&](const MobRuntimeBehavior& current) {
                            return current.type == type;
                        });
                        const MobRuntimeBehavior parsed{type, static_cast<int>(priority), static_cast<float>(speed),
                            static_cast<float>(activation_distance), static_cast<float>(interrupt_distance), static_cast<float>(max_duration), std::move(conditions)};
                        if (existing == ai_behaviors.end()) ai_behaviors.push_back(parsed);
                        else if (priority >= existing->priority) *existing = parsed;
                    }
                }
            }
        }
        std::vector<uint16_t> spawn_biome_ids, spawn_allowed_blocks, spawn_forbidden_blocks;
        std::vector<std::string> spawn_biome_names, spawn_times;
        bool spawn_times_configured = spawn.contains("time_of_day");
        const auto parse_id_array = [](const nlohmann::json& object, const char* key, uint32_t max_value, std::vector<uint16_t>& values) {
            if (!object.contains(key)) return true;
            if (!object[key].is_array()) return false;
            for (const auto& value : object[key]) {
                uint64_t id = 0;
                if (value.is_number_unsigned()) {
                    id = value.get<uint64_t>();
                } else if (value.is_number_integer()) {
                    const int64_t signed_id = value.get<int64_t>();
                    if (signed_id < 0) return false;
                    id = static_cast<uint64_t>(signed_id);
                } else return false;
                if (id > max_value) return false;
                const uint16_t converted = static_cast<uint16_t>(id);
                if (std::find(values.begin(), values.end(), converted) == values.end()) values.push_back(converted);
            }
            return true;
        };
        const auto parse_item_array = [&](const nlohmann::json& object, const char* key, std::vector<uint16_t>& values) {
            if (!object.contains(key)) return true;
            if (!object[key].is_array()) return false;
            for (const auto& value : object[key]) {
                uint64_t item_id = 0;
                if (value.is_number_unsigned()) item_id = value.get<uint64_t>();
                else if (value.is_number_integer()) {
                    const int64_t signed_id = value.get<int64_t>();
                    if (signed_id < 0) return false;
                    item_id = static_cast<uint64_t>(signed_id);
                } else return false;
                if (item_id > 65535 || !is_item_id(static_cast<uint16_t>(item_id))) return false;
                const uint16_t id = static_cast<uint16_t>(item_id);
                if (std::find(values.begin(), values.end(), id) == values.end()) values.push_back(id);
            }
            return true;
        };
        bool times_valid = true;
        if (spawn_times_configured) {
            if (!spawn["time_of_day"].is_array()) times_valid = false;
            else for (const auto& time : spawn["time_of_day"]) {
                if (!time.is_string()) { times_valid = false; break; }
                const std::string value = time.get<std::string>();
                if (value != "any" && value != "day" && value != "night") { times_valid = false; break; }
                if (std::find(spawn_times.begin(), spawn_times.end(), value) == spawn_times.end()) spawn_times.push_back(value);
            }
        }
        bool biomes_valid = true;
        if (spawn.contains("biomes")) {
            if (!spawn["biomes"].is_array()) biomes_valid = false;
            else for (const auto& biome : spawn["biomes"]) {
                if (biome.is_string()) {
                    if (!biome.get<std::string>().empty()) spawn_biome_names.push_back(biome.get<std::string>());
                } else if (biome.is_number_unsigned()) {
                    const uint64_t id = biome.get<uint64_t>();
                    if (id > 65535) { biomes_valid = false; break; }
                    spawn_biome_ids.push_back(static_cast<uint16_t>(id));
                } else if (biome.is_number_integer()) {
                    const int64_t id = biome.get<int64_t>();
                    if (id < 0 || id > 65535) { biomes_valid = false; break; }
                    spawn_biome_ids.push_back(static_cast<uint16_t>(id));
                } else { biomes_valid = false; break; }
            }
        }
        if (!health_valid || !experience_valid || max_health <= 0.0 || max_health > 1000000.0 || initial_health <= 0.0 || initial_health > max_health ||
            health_regeneration < 0.0 || health_regeneration > 10000.0 || health_regeneration_interval < 0.1 || health_regeneration_interval > 3600.0 ||
            !hitbox_offset_valid ||
            !json_number(hitbox, "width", width) || width <= 0.0 || width > 64.0 ||
            !json_number(hitbox, "height", height) || height <= 0.0 || height > 64.0 ||
            !json_number(hitbox, "depth", depth) || depth <= 0.0 || depth > 64.0 ||
            !movement_valid || walk_speed < 0.0 || walk_speed > 100.0 || run_speed < 0.0 || run_speed > 100.0 ||
            chase_speed < 0.0 || chase_speed > 100.0 || jump_force < 0.0 || jump_force > 20.0 ||
            rotation_speed < 0.0 || rotation_speed > 720.0 || acceleration < 0.0 || acceleration > 20.0 ||
            deceleration < 0.0 || deceleration > 20.0 ||
            !gravity_valid || gravity_multiplier < 0.0 || gravity_multiplier > 5.0 ||
            push_resistance < 0.0 || push_resistance > 1.0 || step_height < 0.0 || step_height > 4.0 ||
            !optional_natural_number("chance", spawn_chance) || spawn_chance < 0.0 || spawn_chance > 1.0 ||
            !optional_natural_number("group_min", spawn_group_min) || spawn_group_min < 1.0 || spawn_group_min > 128.0 || std::floor(spawn_group_min) != spawn_group_min ||
            !optional_natural_number("group_max", spawn_group_max) || spawn_group_max < spawn_group_min || spawn_group_max > 128.0 || std::floor(spawn_group_max) != spawn_group_max ||
            !optional_natural_number("population_limit", spawn_population_limit) || spawn_population_limit < 0.0 || spawn_population_limit > 10000.0 || std::floor(spawn_population_limit) != spawn_population_limit ||
            !optional_natural_number("attempt_interval_seconds", spawn_attempt_interval) || spawn_attempt_interval < 0.1 || spawn_attempt_interval > 3600.0 ||
            !optional_natural_number("min_player_distance", spawn_min_player_distance) || spawn_min_player_distance < 0.0 || spawn_min_player_distance > 2048.0 ||
            !optional_natural_number("max_player_distance", spawn_max_player_distance) || spawn_max_player_distance < spawn_min_player_distance || spawn_max_player_distance > 4096.0 ||
            !optional_number(altitude, "min", spawn_min_altitude) || spawn_min_altitude < -1024.0 || spawn_min_altitude > 4096.0 || std::floor(spawn_min_altitude) != spawn_min_altitude ||
            !optional_number(altitude, "max", spawn_max_altitude) || spawn_max_altitude < spawn_min_altitude || spawn_max_altitude > 4096.0 || std::floor(spawn_max_altitude) != spawn_max_altitude ||
            !optional_boolean(altitude, "allow_caves", spawn_allow_caves) || !optional_boolean(altitude, "surface", spawn_surface) ||
            !optional_boolean(surface, "solid_required", spawn_solid_required) || !optional_boolean(surface, "free_space_above", spawn_free_space_above) ||
            !optional_boolean(surface, "allow_water", spawn_allow_water) || !optional_boolean(surface, "allow_lava", spawn_allow_lava) ||
            !optional_number(perception, "vision_radius", vision_radius) || vision_radius < 0.0 || vision_radius > 256.0 ||
            !optional_number(perception, "field_of_view_degrees", field_of_view_degrees) || field_of_view_degrees < 0.0 || field_of_view_degrees > 360.0 ||
            !optional_number(perception, "aggression_distance", aggression_distance) || aggression_distance < 0.0 || aggression_distance > 256.0 ||
            !optional_number(perception, "target_memory_seconds", target_memory_seconds) || target_memory_seconds < 0.0 || target_memory_seconds > 3600.0 ||
            !optional_boolean(perception, "requires_line_of_sight", requires_line_of_sight) ||
            !optional_boolean(perception, "detect_players", detect_players) || !ai_behaviors_valid ||
            !optional_boolean(persistence, "persistent", persistent) ||
            !optional_boolean(persistence, "despawn_enabled", despawn_enabled) ||
            !optional_number(persistence, "despawn_distance", despawn_distance) || despawn_distance < 0.0 || despawn_distance > 4096.0 ||
            !optional_number(persistence, "max_lifetime_seconds", max_lifetime_seconds) || max_lifetime_seconds < 0.0 || max_lifetime_seconds > 604800.0 ||
            !optional_boolean(persistence, "save_health", save_health) || !optional_boolean(persistence, "save_ai_state", save_ai_state) ||
            !optional_boolean(interaction, "feedable", feedable) || !optional_boolean(interaction, "breedable", breedable) ||
            !optional_boolean(reproduction, "enabled", reproduction_enabled) ||
            !optional_number(reproduction, "breeding_cooldown_seconds", breeding_cooldown_seconds) || breeding_cooldown_seconds < 0.0 || breeding_cooldown_seconds > 86400.0 ||
            !optional_number(reproduction, "offspring_min", offspring_min) || offspring_min < 1.0 || offspring_min > 32.0 || std::floor(offspring_min) != offspring_min ||
            !optional_number(reproduction, "offspring_max", offspring_max) || offspring_max < offspring_min || offspring_max > 32.0 || std::floor(offspring_max) != offspring_max ||
            !parse_item_array(interaction, "breeding_items", breeding_item_ids) || !parse_item_array(interaction, "favorite_foods", favorite_food_ids) ||
            !breathing_valid || !optional_number(environment, "max_submerged_seconds", max_submerged_seconds) ||
            max_submerged_seconds < 0.0 || max_submerged_seconds > 3600.0 ||
            !optional_number(environment, "max_air_seconds", max_air_seconds) || max_air_seconds < 0.0 || max_air_seconds > 3600.0 ||
            !optional_number(environment, "drowning_damage", drowning_damage) || drowning_damage < 0.0 || drowning_damage > 100.0 ||
            !optional_boolean(environment, "survives_water", survives_water) ||
            !optional_boolean(environment, "lava_resistant", lava_resistant) ||
            !optional_boolean(environment, "survives_lava", survives_lava) ||
            !optional_number(environment, "fall_damage_multiplier", fall_damage_multiplier) ||
            fall_damage_multiplier < 0.0 || fall_damage_multiplier > 10.0 ||
            !optional_number(ambient_settings, "volume", ambient_volume) || ambient_volume < 0.0 || ambient_volume > 1.0 ||
            !optional_number(ambient_settings, "audibility_distance", ambient_distance) || ambient_distance < 0.0 || ambient_distance > 256.0 ||
            !optional_number(ambient_settings, "interval_min_seconds", ambient_interval_min) || ambient_interval_min < 0.1 || ambient_interval_min > 3600.0 ||
            !optional_number(ambient_settings, "interval_max_seconds", ambient_interval_max) || ambient_interval_max < ambient_interval_min || ambient_interval_max > 3600.0 ||
            !optional_number(ambient_settings, "chance", ambient_chance) || ambient_chance < 0.0 || ambient_chance > 1.0 ||
            !sounds_object_valid || !ambient_settings_object_valid ||
            !parse_id_array(surface, "allowed_blocks", voxel::BLOCK_ID_MASK, spawn_allowed_blocks) ||
            !parse_id_array(surface, "forbidden_blocks", voxel::BLOCK_ID_MASK, spawn_forbidden_blocks) || !biomes_valid || !times_valid ||
            !json_number(combat, "base_damage", base_damage) || base_damage < 0.0 || base_damage > 1000.0 ||
            !json_number(combat, "attack_range", attack_range) || attack_range < 0.0 || attack_range > 128.0 ||
            !json_number(combat, "attack_interval", attack_interval) || attack_interval < 0.05 || attack_interval > 3600.0 ||
            !optional_number(combat, "windup", attack_windup) || attack_windup < 0.0 || attack_windup > 30.0 ||
            !optional_number(combat, "recovery", attack_recovery) || attack_recovery < 0.0 || attack_recovery > 30.0 ||
            !optional_number(combat, "attack_chance", attack_chance) || attack_chance < 0.0 || attack_chance > 1.0 ||
            !json_number(combat, "target_detection_range", target_detection_range) || target_detection_range < 0.0 || target_detection_range > 256.0 ||
            !json_number(combat, "damage_received_multiplier", damage_received_multiplier) || damage_received_multiplier < 0.0 || damage_received_multiplier > 100.0 ||
            !json_number(resistances, "damage", damage_resistance) || damage_resistance < 0.0 || damage_resistance > 1.0 ||
            !json_number(resistances, "knockback", knockback_resistance) || knockback_resistance < 0.0 || knockback_resistance > 1.0 ||
            !json_boolean(combat, "can_attack", can_attack) || !json_boolean(combat, "can_receive_damage", can_receive_damage) ||
            !json_boolean(data, "enabled", enabled) || !json_boolean(natural, "enabled", natural_enabled)) {
            warnings.push_back(file.string() + ": campos de runtime invalidos ou ausentes; definicao ignorada");
            continue;
        }

        MobRuntimeDefinition definition;
        definition.configured = true;
        definition.enabled = enabled;
        definition.natural_spawn_enabled = natural_enabled;
        definition.spawn_chance = static_cast<float>(spawn_chance);
        definition.spawn_group_min = static_cast<uint16_t>(spawn_group_min);
        definition.spawn_group_max = static_cast<uint16_t>(spawn_group_max);
        definition.spawn_population_limit = static_cast<uint16_t>(spawn_population_limit);
        definition.spawn_attempt_interval = static_cast<float>(spawn_attempt_interval);
        definition.spawn_min_player_distance = static_cast<float>(spawn_min_player_distance);
        definition.spawn_max_player_distance = static_cast<float>(spawn_max_player_distance);
        definition.spawn_min_altitude = static_cast<int>(spawn_min_altitude);
        definition.spawn_max_altitude = static_cast<int>(spawn_max_altitude);
        definition.spawn_allow_caves = spawn_allow_caves;
        definition.spawn_surface = spawn_surface;
        definition.spawn_solid_required = spawn_solid_required;
        definition.spawn_free_space_above = spawn_free_space_above;
        definition.spawn_allow_water = spawn_allow_water;
        definition.spawn_allow_lava = spawn_allow_lava;
        definition.spawn_biome_ids = std::move(spawn_biome_ids);
        definition.spawn_biome_names = std::move(spawn_biome_names);
        definition.spawn_allowed_blocks = std::move(spawn_allowed_blocks);
        definition.spawn_forbidden_blocks = std::move(spawn_forbidden_blocks);
        definition.spawn_times = std::move(spawn_times);
        definition.spawn_times_configured = spawn_times_configured;
        definition.radius = static_cast<float>(std::max(width, depth) * 0.5);
        definition.height = static_cast<float>(height);
        definition.hitbox_offset = hitbox_offset;
        definition.walk_speed = static_cast<float>(walk_speed);
        definition.run_speed = static_cast<float>(run_speed);
        definition.chase_speed = static_cast<float>(chase_speed);
        definition.jump_force = static_cast<float>(jump_force);
        definition.rotation_speed_degrees = static_cast<float>(rotation_speed);
        definition.acceleration = static_cast<float>(acceleration);
        definition.deceleration = static_cast<float>(deceleration);
        definition.has_rotation_speed = movement.contains("rotation_speed");
        definition.has_acceleration = movement.contains("acceleration");
        definition.has_deceleration = movement.contains("deceleration");
        definition.can_walk = can_walk;
        definition.can_run = can_run;
        definition.can_jump = can_jump;
        definition.can_swim = can_swim;
        definition.can_float = can_float;
        definition.gravity_multiplier = static_cast<float>(gravity_multiplier);
        definition.push_resistance = static_cast<float>(push_resistance);
        definition.pushable = pushable;
        definition.block_collision = block_collision;
        definition.entity_collision = entity_collision;
        definition.step_height = static_cast<float>(step_height);
        definition.has_step_height = physics.contains("step_height");
        definition.max_health = static_cast<float>(max_health);
        definition.initial_health = static_cast<float>(initial_health);
        definition.health_regeneration = static_cast<float>(health_regeneration);
        definition.health_regeneration_interval = static_cast<float>(health_regeneration_interval);
        definition.persistent = persistent;
        definition.despawn_enabled = despawn_enabled;
        definition.despawn_distance = static_cast<float>(despawn_distance);
        definition.max_lifetime_seconds = static_cast<float>(max_lifetime_seconds);
        definition.save_health = save_health;
        definition.save_ai_state = save_ai_state;
        definition.can_attack = can_attack;
        definition.can_receive_damage = can_receive_damage;
        definition.base_damage = static_cast<float>(base_damage);
        definition.attack_range = static_cast<float>(attack_range);
        definition.attack_interval = static_cast<float>(attack_interval);
        definition.attack_windup = static_cast<float>(attack_windup);
        definition.attack_recovery = static_cast<float>(attack_recovery);
        definition.attack_chance = static_cast<float>(attack_chance);
        definition.target_detection_range = static_cast<float>(target_detection_range);
        definition.vision_radius = static_cast<float>(vision_radius);
        definition.field_of_view_degrees = static_cast<float>(field_of_view_degrees);
        definition.aggression_distance = static_cast<float>(aggression_distance);
        definition.target_memory_seconds = static_cast<float>(target_memory_seconds);
        definition.requires_line_of_sight = requires_line_of_sight;
        definition.detect_players = detect_players;
        definition.ai_behaviors_configured = ai_behaviors_configured;
        definition.ai_behaviors = std::move(ai_behaviors);
        definition.feedable = feedable;
        definition.breedable = breedable;
        definition.reproduction_enabled = reproduction_enabled;
        definition.breeding_cooldown_seconds = static_cast<float>(breeding_cooldown_seconds);
        definition.offspring_min = static_cast<uint16_t>(offspring_min);
        definition.offspring_max = static_cast<uint16_t>(offspring_max);
        definition.breeding_item_ids = std::move(breeding_item_ids);
        definition.favorite_food_ids = std::move(favorite_food_ids);
        definition.damage_received_multiplier = static_cast<float>(damage_received_multiplier);
        definition.damage_resistance = static_cast<float>(damage_resistance);
        definition.knockback_resistance = static_cast<float>(knockback_resistance);
        definition.breathes_air = breathing == "air";
        definition.breathes_water = breathing == "water";
        definition.max_submerged_seconds = static_cast<float>(max_submerged_seconds);
        definition.max_air_seconds = static_cast<float>(max_air_seconds);
        definition.drowning_damage = static_cast<float>(drowning_damage);
        definition.survives_water = survives_water;
        definition.lava_resistant = lava_resistant;
        definition.survives_lava = survives_lava;
        definition.fall_damage_multiplier = static_cast<float>(fall_damage_multiplier);
        definition.experience_reward = static_cast<uint16_t>(std::max(attribute_experience, drops_experience));
        definition.sound_ambient = read_sound_path("ambient");
        definition.sound_ambient_volume = static_cast<float>(ambient_volume);
        definition.sound_ambient_distance = static_cast<float>(ambient_distance);
        definition.sound_ambient_interval_min = static_cast<float>(ambient_interval_min);
        definition.sound_ambient_interval_max = static_cast<float>(ambient_interval_max);
        definition.sound_ambient_chance = static_cast<float>(ambient_chance);
        definition.sound_step = read_sound_path("step");
        definition.sound_hurt = read_sound_path("hurt");
        definition.sound_attack = read_sound_path("attack");
        definition.sound_death = read_sound_path("death");
        definition.sound_interaction = read_sound_path("interaction");
        if (data.contains("drops")) {
            if (!data["drops"].is_object() || !data["drops"].contains("tables") || !data["drops"]["tables"].is_array()) {
                warnings.push_back(file.string() + ": drops.tables deve ser uma lista; definicao ignorada");
                continue;
            }
            definition.drops_configured = true;
            bool drops_valid = true;
            for (const auto& table : data["drops"]["tables"]) {
                if (!table.is_object() || !table.contains("entries") || !table["entries"].is_array()) {
                    drops_valid = false;
                    break;
                }
                for (const auto& entry : table["entries"]) {
                    double item_id = 0.0, minimum = 0.0, maximum = 0.0, chance = 0.0;
                    if (definition.drops.size() >= 64 || !json_number(entry, "item_id", item_id) ||
                        item_id < 0.0 || item_id > 65535.0 || std::floor(item_id) != item_id ||
                        !is_item_id(static_cast<uint16_t>(item_id)) || !json_number(entry, "min_count", minimum) ||
                        !json_number(entry, "max_count", maximum) || minimum < 1.0 || maximum < minimum ||
                        maximum > 65535.0 || std::floor(minimum) != minimum || std::floor(maximum) != maximum ||
                        !json_number(entry, "chance", chance) || chance < 0.0 || chance > 1.0) {
                        drops_valid = false;
                        break;
                    }
                    definition.drops.push_back({static_cast<uint16_t>(item_id), static_cast<uint16_t>(minimum),
                                                static_cast<uint16_t>(maximum), static_cast<float>(chance)});
                }
                if (!drops_valid) break;
            }
            if (!drops_valid) {
                warnings.push_back(file.string() + ": tabela de drops invalida (item nao registrado, quantidades ou chance); definicao ignorada");
                continue;
            }
        }
        loaded[index] = std::move(definition);
    }
    mob_definitions_ = loaded;
    configured_spawn_timers_.fill(0.0f);
    out_error.clear();
    return true;
}

const MobRuntimeDefinition& EntityManager::mob_definition(EntityModelType type) const {
    static const MobRuntimeDefinition fallback{};
    const size_t index = static_cast<size_t>(type);
    return index < mob_definitions_.size() ? mob_definitions_[index] : fallback;
}

bool EntityManager::mob_enabled(EntityModelType type) const {
    const auto& definition = mob_definition(type);
    return !definition.configured || definition.enabled;
}

bool EntityManager::natural_spawn_enabled(EntityModelType type) const {
    const auto& definition = mob_definition(type);
    return !definition.configured || (definition.enabled && definition.natural_spawn_enabled);
}

std::vector<NetMobDrop> EntityManager::roll_mob_drops(EntityModelType type) {
    std::vector<NetMobDrop> result;
    const auto& definition = mob_definition(type);
    if (!definition.drops_configured) return result;
    result.reserve(definition.drops.size());
    for (const auto& entry : definition.drops) {
        if (rand_float() >= entry.chance) continue;
        const uint32_t range = uint32_t(entry.max_count) - entry.min_count + 1u;
        const uint16_t count = static_cast<uint16_t>(entry.min_count + uint32_t(rand_float() * range));
        if (count > 0) result.push_back({entry.item_id, count});
    }
    return result;
}

float EntityManager::rand_float() {
    rng_state_ ^= rng_state_ << 13;
    rng_state_ ^= rng_state_ >> 17;
    rng_state_ ^= rng_state_ << 5;
    return float(rng_state_ & 0x00FFFFFFu) / float(0x01000000u);
}

void EntityManager::clear() {
    mobs_.clear();
    projectiles_.clear();
    dropped_items_.clear();
    passive_spawn_timer_ = 0.0f;
    night_spawn_timer_ = 0.0f;
    configured_spawn_timers_.fill(0.0f);
    region_cooldowns_.clear();
}

void EntityManager::drop_item(uint16_t id, int count, const Vec3& pos, const Vec3& impulse) {
    if (id == 0 || count <= 0) return;
    dropped_items_.push_back({id, count, pos, impulse + Vec3((rand_float()-0.5f)*1.6f, 2.2f+rand_float(), (rand_float()-0.5f)*1.6f)});
}

bool EntityManager::feed_animal_ray(const Vec3& origin, const Vec3& direction, float range, Inventory& inventory, AudioSystem& audio) {
    const uint16_t food = inventory.selected_block_id();
    if (!is_item_id(food)) return false;
    int best = -1;
    float best_t = range;
    for (int i = 0; i < int(mobs_.size()); ++i) {
        const auto& mob = mobs_[size_t(i)];
        const auto& definition = mob_definition(mob.type);
        if (definition.configured) {
            if (!definition.feedable || !definition.breedable || !definition.reproduction_enabled) continue;
            const bool accepted = std::find(definition.breeding_item_ids.begin(), definition.breeding_item_ids.end(), food) != definition.breeding_item_ids.end() ||
                std::find(definition.favorite_food_ids.begin(), definition.favorite_food_ids.end(), food) != definition.favorite_food_ids.end();
            if (!accepted) continue;
        } else {
            const bool legacy_animal = mob.type == EntityModelType::PIG || mob.type == EntityModelType::COW || mob.type == EntityModelType::SHEEP;
            if (!legacy_animal || get_item_def(food).category != ItemCategory::FOOD) continue;
        }
        if (mob.love_timer > 0.0f || mob.breed_cooldown > 0.0f) continue;
        const MobDims dims = mob_dims(mob.type, mob_definitions_);
        const Vec3 hitbox_position = mob.position + dims.offset;
        float hit_distance = 0.0f;
        if (ray_aabb(origin, direction, hitbox_position - Vec3(dims.radius, 0.0f, dims.radius),
                     hitbox_position + Vec3(dims.radius, dims.height, dims.radius), hit_distance) && hit_distance < best_t) {
            best = i;
            best_t = hit_distance;
        }
    }
    if (best < 0) return false;
    MobEntity& fed_mob = mobs_[size_t(best)];
    fed_mob.love_timer = 30.0f;
    inventory.consume_selected_one();
    const MobRuntimeDefinition& definition = mob_definition(fed_mob.type);
    play_mob_sound(audio, definition.sound_interaction, SoundEffect::Eat, 0.65f);
    return true;
}

uint64_t EntityManager::region_key(int wx, int wz) {
    int rx = (wx >= 0) ? (wx / 32) : ((wx - 31) / 32);
    int rz = (wz >= 0) ? (wz / 32) : ((wz - 31) / 32);
    return (uint64_t(uint32_t(rx)) << 32) | uint64_t(uint32_t(rz));
}

bool EntityManager::find_spawn_pos(const Vec3& center, const WorldManager& world,
                                   float min_dist, float max_dist, Vec3& out_pos,
                                   const MobRuntimeDefinition* spawn_rules) {
    for (int attempt = 0; attempt < 6; ++attempt) {
        float angle = rand_float() * 6.2831853f;
        float dist = min_dist + rand_float() * (max_dist - min_dist);
        int wx = int(std::floor(center.x + std::cos(angle) * dist));
        int wz = int(std::floor(center.z + std::sin(angle) * dist));
        const BiomeAtPoint biome = spawn_rules &&
            (!spawn_rules->spawn_biome_ids.empty() || !spawn_rules->spawn_biome_names.empty())
            ? world.biome_at(wx, wz) : BiomeAtPoint{};
        const int surface_y = spawn_rules && (spawn_rules->spawn_surface != spawn_rules->spawn_allow_caves)
            ? world.find_spawn_y(wx, wz) - 2 : 0;

        int start_y = std::clamp(int(std::floor(center.y)) + 24, 2, 240);
        int end_y = std::max(1, int(std::floor(center.y)) - 24);
        for (int y = start_y; y >= end_y; --y) {
            const voxel::Block below = world.get_block(wx, y, wz);
            const voxel::Block above = world.get_block(wx, y + 1, wz);
            const voxel::Block above2 = world.get_block(wx, y + 2, wz);
            if (!spawn_rules) {
                if (voxel::is_collidable(below) && !voxel::is_collidable(above) &&
                    !voxel::is_collidable(above2) && !voxel::is_fluid(above)) {
                    out_pos = Vec3(float(wx) + 0.5f, float(y + 1) + 0.05f, float(wz) + 0.5f);
                    return true;
                }
                continue;
            }

            const int feet_y = y + 1;
            if (feet_y < spawn_rules->spawn_min_altitude || feet_y > spawn_rules->spawn_max_altitude) continue;
            if (!spawn_rules->spawn_surface && !spawn_rules->spawn_allow_caves) continue;
            if (!spawn_rules->spawn_biome_ids.empty() || !spawn_rules->spawn_biome_names.empty()) {
                const std::string biome_name = biome.definition ? biome.definition->name : std::string{};
                const bool id_matches = std::find(spawn_rules->spawn_biome_ids.begin(), spawn_rules->spawn_biome_ids.end(), biome.biome_id) != spawn_rules->spawn_biome_ids.end();
                const bool name_matches = std::find(spawn_rules->spawn_biome_names.begin(), spawn_rules->spawn_biome_names.end(), biome_name) != spawn_rules->spawn_biome_names.end();
                if (!id_matches && !name_matches) continue;
            }

            const uint16_t below_id = voxel::type(below);
            if (!spawn_rules->spawn_allowed_blocks.empty() &&
                std::find(spawn_rules->spawn_allowed_blocks.begin(), spawn_rules->spawn_allowed_blocks.end(), below_id) == spawn_rules->spawn_allowed_blocks.end()) continue;
            if (std::find(spawn_rules->spawn_forbidden_blocks.begin(), spawn_rules->spawn_forbidden_blocks.end(), below_id) != spawn_rules->spawn_forbidden_blocks.end()) continue;
            const bool below_water = below_id == voxel::block_ids::water;
            const bool below_lava = below_id == voxel::block_ids::lava;
            const bool has_water = below_water || voxel::type(above) == voxel::block_ids::water || voxel::type(above2) == voxel::block_ids::water;
            const bool has_lava = below_lava || voxel::type(above) == voxel::block_ids::lava || voxel::type(above2) == voxel::block_ids::lava;
            const bool fluid_support = (below_water && spawn_rules->spawn_allow_water) || (below_lava && spawn_rules->spawn_allow_lava);
            if (spawn_rules->spawn_solid_required && !voxel::is_collidable(below) && !fluid_support) continue;
            if (voxel::is_air(below) && !fluid_support) continue;
            if (has_water && !spawn_rules->spawn_allow_water) continue;
            if (has_lava && !spawn_rules->spawn_allow_lava) continue;
            if (spawn_rules->spawn_free_space_above &&
                (voxel::is_collidable(above) || voxel::is_collidable(above2))) continue;

            const bool is_surface = y >= surface_y;
            if (is_surface && !spawn_rules->spawn_surface) continue;
            if (!is_surface && !spawn_rules->spawn_allow_caves) continue;
            out_pos = Vec3(float(wx) + 0.5f, float(feet_y) + 0.05f, float(wz) + 0.5f);
            return true;
        }
    }
    return false;
}

bool EntityManager::spawn_mob_at(EntityModelType type, const Vec3& pos, const WorldManager& world) {
    if (!mob_enabled(type)) return false;
    const MobDims d = mob_dims(type, mob_definitions_);
    if (collides_at(pos, d.radius, d.height, world, d.offset)) return false;

    const Vec4 sheep_tints[4] = {
        {1.0f, 1.0f, 1.0f, 1.0f},
        {0.92f, 0.90f, 0.86f, 1.0f},
        {0.82f, 0.82f, 0.85f, 1.0f},
        {0.95f, 0.85f, 0.88f, 1.0f}
    };

    MobEntity m;
    m.id = next_mob_id_++;
    m.type = type;
    m.position = pos;
    m.target_position = pos;
    m.yaw = rand_float() * 6.2831853f;
    m.target_yaw = m.yaw;
    m.ai_timer = 0.5f + rand_float() * 3.0f;
    m.moving = (rand_float() > 0.35f);
    m.idle_time = rand_float() * 10.0f;
    const auto& definition = mob_definition(type);
    m.hp = definition.configured ? definition.initial_health : d.max_hp;
    m.max_hp = d.max_hp;
    m.sound_timer = 3.0f + rand_float() * 9.0f;
    if (m.type == EntityModelType::SHEEP) {
        m.tint = sheep_tints[rng_state_ % 4];
    }
    mobs_.push_back(m);
    return true;
}

void EntityManager::spawn_mob_near(EntityModelType type, const Vec3& center, const WorldManager& world,
                                   float min_dist, float max_dist) {
    Vec3 pos;
    if (find_spawn_pos(center, world, min_dist, max_dist, pos)) {
        spawn_mob_at(type, pos, world);
    }
}

void EntityManager::spawn_initial_mobs(const Vec3& center, const WorldManager& world, uint32_t seed, bool is_night) {
    mobs_.clear();
    projectiles_.clear();
    passive_spawn_timer_ = 1.5f;
    night_spawn_timer_ = 1.0f;
    configured_spawn_timers_.fill(0.0f);
    region_cooldowns_.clear();
    rng_state_ = seed ^ 0x9E3779B9u;
    if (rng_state_ == 0) rng_state_ = 1337u;

    int passive_count = 0;
    int hostile_count = 0;
    const auto spawn_initial_group = [&](EntityModelType type, int legacy_count, float legacy_min, float legacy_max, int global_limit) {
        if (!natural_spawn_enabled(type)) return;
        const bool hostile = type == EntityModelType::SPIDER || type == EntityModelType::SKELETON;
        const auto& definition = mob_definition(type);
        if (definition.spawn_times_configured &&
            std::find(definition.spawn_times.begin(), definition.spawn_times.end(), "any") == definition.spawn_times.end() &&
            std::find(definition.spawn_times.begin(), definition.spawn_times.end(), is_night ? "night" : "day") == definition.spawn_times.end()) return;
        if (hostile && !is_night &&
            (!definition.spawn_times_configured ||
             std::find(definition.spawn_times.begin(), definition.spawn_times.end(), "any") != definition.spawn_times.end())) return;
        const int type_count = static_cast<int>(std::count_if(mobs_.begin(), mobs_.end(), [type](const MobEntity& mob) { return mob.type == type; }));
        int group_size = legacy_count;
        float min_distance = legacy_min;
        float max_distance = legacy_max;
        if (definition.configured) {
            if (rand_float() >= definition.spawn_chance || definition.spawn_population_limit == 0 ||
                type_count >= definition.spawn_population_limit) return;
            group_size = definition.spawn_group_min + int(rand_float() * (definition.spawn_group_max - definition.spawn_group_min + 1));
            min_distance = definition.spawn_min_player_distance;
            max_distance = definition.spawn_max_player_distance;
        }
        const int global_count = hostile ? hostile_count : passive_count;
        const int available = std::min(global_limit - global_count, int(definition.configured ? definition.spawn_population_limit : global_limit) - type_count);
        if (available < (definition.configured ? int(definition.spawn_group_min) : 1)) return;
        group_size = std::min(group_size, available);
        Vec3 anchor;
        const MobRuntimeDefinition* spawn_rules = definition.configured ? &definition : nullptr;
        if (!find_spawn_pos(center, world, min_distance, max_distance, anchor, spawn_rules)) return;
        for (int k = 0; k < group_size; ++k) {
            Vec3 pos = anchor;
            if (k > 0) {
                bool found = false;
                for (int attempt = 0; attempt < 8 && !found; ++attempt) {
                    if (!find_spawn_pos(anchor, world, 1.5f, 5.5f, pos, spawn_rules)) continue;
                    const float player_distance = glm::length(Vec2(pos.x - center.x, pos.z - center.z));
                    found = !definition.configured ||
                        (player_distance >= min_distance && player_distance <= max_distance);
                }
                if (!found) continue;
            }
            if (spawn_mob_at(type, pos, world)) {
                if (hostile) ++hostile_count;
                else ++passive_count;
            }
        }
    };

    for (EntityModelType type : {EntityModelType::PIG, EntityModelType::COW, EntityModelType::SHEEP})
        spawn_initial_group(type, 3, 7.0f, 26.0f, MAX_PASSIVE_MOBS);
    spawn_initial_group(EntityModelType::SPIDER, 3, 14.0f, 30.0f, MAX_HOSTILE_MOBS);
    spawn_initial_group(EntityModelType::SKELETON, 3, 14.0f, 30.0f, MAX_HOSTILE_MOBS);
}

std::vector<SavedEntity> EntityManager::export_saved(const Vec3& center, float max_radius) const {
    std::vector<SavedEntity> out;
    const float r2 = max_radius * max_radius;
    for (const auto& m : mobs_) {
        const auto& definition = mob_definition(m.type);
        if (definition.configured && !definition.persistent) continue;
        Vec3 d = m.position - center;
        if ((definition.configured && definition.persistent) || glm::dot(d, d) <= r2) {
            SavedEntity se;
            se.type = static_cast<uint8_t>(m.type);
            se.position = m.position;
            se.yaw = m.yaw;
            se.tint = m.tint;
            const auto& definition = mob_definition(m.type);
            se.health = definition.configured && !definition.save_health ? 0.0f : m.hp;
            se.age_seconds = m.age_seconds;
            if (definition.configured && definition.save_ai_state) {
                se.active_behavior_type = m.active_behavior_type;
                se.active_behavior_elapsed = m.active_behavior_elapsed;
                se.has_remembered_target = m.has_remembered_target;
                se.remembered_target_position = m.remembered_target_position;
                se.target_memory_remaining = m.target_memory_remaining;
            }
            out.push_back(se);
        }
    }
    for (const auto& d : dropped_items_) {
        Vec3 delta=d.position-center;
        if(glm::dot(delta,delta)<=r2){ SavedEntity se; se.type=0xff; se.position=d.position; se.item_id=d.item_id; se.item_count=uint16_t(std::clamp(d.count,1,65535)); out.push_back(se); }
    }
    return out;
}

void EntityManager::import_saved(const std::vector<SavedEntity>& saved, const WorldManager& world, uint32_t seed) {
    mobs_.clear();
    projectiles_.clear();
    dropped_items_.clear();
    passive_spawn_timer_ = 2.0f;
    night_spawn_timer_ = 1.5f;
    region_cooldowns_.clear();
    rng_state_ = seed ^ 0x9E3779B9u;
    if (rng_state_ == 0) rng_state_ = 1337u;

    for (const auto& se : saved) {
        if (se.type == 0xff) { if(is_item_id(se.item_id)&&se.item_count>0) dropped_items_.push_back({se.item_id,se.item_count,se.position,Vec3(0.0f)}); continue; }
        if (se.type == 0 || se.type >= static_cast<uint8_t>(EntityModelType::COUNT)) continue;
        MobEntity m;
        m.id = next_mob_id_++;
        m.type = static_cast<EntityModelType>(se.type);
        if (!mob_enabled(m.type)) continue;
        m.position = se.position;
        m.target_position = se.position;
        m.yaw = se.yaw;
        m.target_yaw = se.yaw;
        m.tint = se.tint;
        m.ai_timer = 0.5f + rand_float() * 3.0f;
        m.moving = (rand_float() > 0.4f);
        m.idle_time = rand_float() * 10.0f;
        const MobDims d = mob_dims(m.type, mob_definitions_);
        const auto& definition = mob_definition(m.type);
        const float initial_health = definition.configured ? definition.initial_health : d.max_hp;
        const bool restore_saved_health = !definition.configured || definition.save_health;
        m.hp = restore_saved_health && se.health > 0.0f && std::isfinite(se.health)
            ? std::min(se.health, d.max_hp) : initial_health;
        m.max_hp = d.max_hp;
        m.age_seconds = std::isfinite(se.age_seconds) ? std::max(0.0f, se.age_seconds) : 0.0f;
        if ((!definition.configured || definition.save_ai_state) && std::isfinite(se.active_behavior_elapsed)) {
            const auto behavior = std::find_if(definition.ai_behaviors.begin(), definition.ai_behaviors.end(), [&](const MobRuntimeBehavior& candidate) {
                return candidate.type == se.active_behavior_type;
            });
            if (behavior != definition.ai_behaviors.end()) {
                m.active_behavior_type = se.active_behavior_type;
                m.active_behavior_elapsed = std::max(0.0f, se.active_behavior_elapsed);
            }
            if (se.has_remembered_target && definition.target_memory_seconds > 0.0f && se.target_memory_remaining > 0.0f) {
                m.has_remembered_target = true;
                m.remembered_target_position = se.remembered_target_position;
                m.target_memory_remaining = std::min(se.target_memory_remaining, definition.target_memory_seconds);
            }
        }
        m.sound_timer = 3.0f + rand_float() * 9.0f;

        for (int step = 0; step < 4 && collides_at(m.position, d.radius, d.height, world, d.offset); ++step) {
            m.position.y += 1.0f;
        }
        mobs_.push_back(m);
    }
}

bool EntityManager::collides_at(const Vec3& feet, float radius, float height, const WorldManager& world, const Vec3& offset) const {
    constexpr float EPS = 1e-4f;
    const Vec3 collision_feet = feet + offset;
    const int min_x = int(std::floor(collision_feet.x - radius + EPS));
    const int max_x = int(std::floor(collision_feet.x + radius - EPS));
    const int min_y = int(std::floor(collision_feet.y + EPS));
    const int max_y = int(std::floor(collision_feet.y + height - EPS));
    const int min_z = int(std::floor(collision_feet.z - radius + EPS));
    const int max_z = int(std::floor(collision_feet.z + radius - EPS));
    return world.collides_aabb(min_x, max_x, min_y, max_y, min_z, max_z);
}

void EntityManager::move_mob(MobEntity& m, float dt, float radius, float height, const Vec3& offset, const WorldManager& world) {
    constexpr float EPS = 1e-4f;
    const auto& definition = mob_definition(m.type);
    if (!definition.block_collision) {
        m.position += m.velocity * dt;
        m.on_ground = false;
        return;
    }
    const auto attempt_jump = [&]() {
        if (!definition.configured || !definition.can_jump || !m.on_ground || definition.jump_force <= 0.0f) return false;
        m.velocity.y = definition.jump_force;
        m.on_ground = false;
        return true;
    };
    const auto attempt_step = [&](const Vec3& horizontal_position) {
        if (!definition.configured || !definition.has_step_height || !m.on_ground || definition.step_height <= 0.0f) return false;
        const int steps = static_cast<int>(std::ceil(definition.step_height / 0.05f));
        for (int step_index = 1; step_index <= steps; ++step_index) {
            const float step = std::min(float(step_index) * 0.05f, definition.step_height);
            const Vec3 raised = m.position + Vec3(0.0f, step, 0.0f);
            if (collides_at(raised, radius, height, world, offset)) break;
            const Vec3 candidate = horizontal_position + Vec3(0.0f, step, 0.0f);
            if (!collides_at(candidate, radius, height, world, offset)) {
                m.position = candidate;
                return true;
            }
        }
        return false;
    };
    bool hit_wall = false;

    if (std::abs(m.velocity.x) > 1e-5f) {
        Vec3 next = m.position;
        next.x += m.velocity.x * dt;
        if (collides_at(next, radius, height, world, offset)) {
            if (!attempt_step(next) && !attempt_jump()) {
                hit_wall = true;
                m.velocity.x = 0.0f;
            }
        } else {
            m.position.x = next.x;
        }
    }
    if (std::abs(m.velocity.z) > 1e-5f) {
        Vec3 next = m.position;
        next.z += m.velocity.z * dt;
        if (collides_at(next, radius, height, world, offset)) {
            if (!attempt_step(next) && !attempt_jump()) {
                hit_wall = true;
                m.velocity.z = 0.0f;
            }
        } else {
            m.position.z = next.z;
        }
    }

    if (hit_wall && m.on_ground && (!definition.configured || !definition.has_step_height)) {
        m.velocity.y = 7.2f;
        m.on_ground = false;
    }

    Vec3 next = m.position;
    next.y += m.velocity.y * dt;
    if (collides_at(next, radius, height, world, offset)) {
        if (m.velocity.y <= 0.0f) {
            int by = int(std::floor(next.y + EPS));
            m.position.y = float(by + 1);
            m.on_ground = true;
        } else {
            int by = int(std::floor(next.y + height - EPS));
            m.position.y = float(by) - height;
        }
        m.velocity.y = 0.0f;
    } else {
        m.position.y = next.y;
        m.on_ground = collides_at(m.position - Vec3(0.0f, 0.01f, 0.0f), radius, height, world, offset);
    }
}

void EntityManager::resolve_entity_collisions(const WorldManager& world) {
    for (size_t i = 0; i < mobs_.size(); ++i) {
        auto& first = mobs_[i];
        const auto& first_definition = mob_definition(first.type);
        const MobDims first_dims = mob_dims(first.type, mob_definitions_);
        for (size_t j = i + 1; j < mobs_.size(); ++j) {
            auto& second = mobs_[j];
            const auto& second_definition = mob_definition(second.type);
            const bool collision_requested =
                (first_definition.configured && first_definition.entity_collision) ||
                (second_definition.configured && second_definition.entity_collision);
            if (!collision_requested ||
                (first_definition.configured && !first_definition.entity_collision) ||
                (second_definition.configured && !second_definition.entity_collision)) continue;

            const MobDims second_dims = mob_dims(second.type, mob_definitions_);
            const float first_bottom = first.position.y + first_dims.offset.y;
            const float second_bottom = second.position.y + second_dims.offset.y;
            if (first_bottom >= second_bottom + second_dims.height ||
                second_bottom >= first_bottom + first_dims.height) continue;

            Vec2 separation(first.position.x + first_dims.offset.x - second.position.x - second_dims.offset.x,
                            first.position.z + first_dims.offset.z - second.position.z - second_dims.offset.z);
            const float distance = glm::length(separation);
            const float min_distance = first_dims.radius + second_dims.radius;
            if (distance >= min_distance) continue;
            const Vec2 direction = distance <= 1e-5f
                ? (first.id < second.id ? Vec2(1.0f, 0.0f) : Vec2(-1.0f, 0.0f))
                : separation / distance;
            const float overlap = min_distance - distance;
            const Vec3 first_offset(direction.x * overlap * 0.5f, 0.0f, direction.y * overlap * 0.5f);
            const Vec3 second_offset = -first_offset;
            const bool first_can_move = !first_definition.block_collision ||
                !collides_at(first.position + first_offset, first_dims.radius, first_dims.height, world, first_dims.offset);
            const bool second_can_move = !second_definition.block_collision ||
                !collides_at(second.position + second_offset, second_dims.radius, second_dims.height, world, second_dims.offset);

            if (first_can_move && second_can_move) {
                first.position += first_offset;
                second.position += second_offset;
            } else if (first_can_move) {
                first.position += first_offset * 2.0f;
            } else if (second_can_move) {
                second.position += second_offset * 2.0f;
            }
        }
    }
}

bool EntityManager::attack_mob_ray(const Vec3& ray_origin, const Vec3& ray_dir, float max_dist, float damage,
                                   Inventory& inv, AudioSystem& audio, std::string& out_msg, uint16_t& out_experience) {
    out_experience = 0;
    int best_idx = -1;
    float best_t = max_dist;
    for (int i = 0; i < int(mobs_.size()); ++i) {
        const auto& m = mobs_[i];
        const MobDims d = mob_dims(m.type, mob_definitions_);
        const Vec3 hitbox_position = m.position + d.offset;
        Vec3 bmin = hitbox_position - Vec3(d.radius + 0.12f, 0.0f, d.radius + 0.12f);
        Vec3 bmax = hitbox_position + Vec3(d.radius + 0.12f, d.height + 0.12f, d.radius + 0.12f);
        float t = 0.0f;
        if (ray_aabb(ray_origin, ray_dir, bmin, bmax, t) && t <= best_t) {
            best_t = t;
            best_idx = i;
        }
    }

    if (best_idx < 0) return false;

    auto& m = mobs_[best_idx];
    const auto& definition = mob_definition(m.type);
    if (!definition.can_receive_damage) return true;
    const float applied_damage = damage * definition.damage_received_multiplier * (1.0f - definition.damage_resistance);
    if (applied_damage <= 0.0f) return true;
    m.hp = std::max(0.0f, m.hp - applied_damage);
    m.health_regen_timer = 0.0f;
    m.hurt_timer = 0.35f;
    Vec3 kb = Vec3(ray_dir.x, 0.0f, ray_dir.z);
    if (glm::length(kb) > 0.01f) kb = glm::normalize(kb);
    const float combined_knockback_resistance = 1.0f -
        (1.0f - definition.knockback_resistance) * (1.0f - definition.push_resistance);
    const float knockback = definition.pushable ? 5.5f * (1.0f - combined_knockback_resistance) : 0.0f;
    m.velocity.x = kb.x * knockback;
    m.velocity.z = kb.z * knockback;
    if (knockback > 0.0f) m.velocity.y = std::max(m.velocity.y, 3.6f * (1.0f - combined_knockback_resistance));

    const bool legacy_passive = m.type == EntityModelType::PIG || m.type == EntityModelType::COW || m.type == EntityModelType::SHEEP;
    const bool configured_panic = definition.configured && definition.ai_behaviors_configured &&
        std::any_of(definition.ai_behaviors.begin(), definition.ai_behaviors.end(), [](const MobRuntimeBehavior& behavior) {
            return behavior.type == "panic";
        });
    if (legacy_passive || configured_panic) {
        m.panic_timer = 4.0f;
        m.target_yaw = std::atan2(-kb.x, -kb.z);
        m.moving = true;
    }

    play_mob_sound(audio, definition.sound_hurt,
                   m.type == EntityModelType::COW ? SoundEffect::MobCowHurt : SoundEffect::PlayerHurt, 1.0f);

    if (m.hp <= 0.0f) {
        out_experience = definition.configured ? definition.experience_reward : 3;
        play_mob_sound(audio, definition.sound_death,
                       m.type == EntityModelType::PIG ? SoundEffect::MobPigDeath : SoundEffect::MobDeath, 1.0f);

        const auto& definition = mob_definition(m.type);
        if (definition.drops_configured) {
            for (const auto& drop : roll_mob_drops(m.type)) drop_item(drop.item_id, drop.count, m.position);
            out_msg = "Mob defeated";
        } else {
            int n1 = 1 + (rng_state_ & 1);
            rand_float();
            switch (m.type) {
                case EntityModelType::PIG:
                    drop_item(item_ids::porkchop_raw, n1, m.position);
                    out_msg = "Killed Pig: +" + std::to_string(n1) + " Raw Porkchop";
                    break;
                case EntityModelType::COW:
                    drop_item(item_ids::beef_raw, n1, m.position); drop_item(item_ids::leather, 1, m.position);
                    out_msg = "Killed Cow: +" + std::to_string(n1) + " Raw Beef, +1 Leather";
                    break;
                case EntityModelType::SHEEP:
                    drop_item(item_ids::mutton_raw, n1, m.position);
                    drop_item(item_ids::wool, 1 + int(rand_float() * 2.0f), m.position);
                    out_msg = "Killed Sheep: +" + std::to_string(n1) + " Raw Mutton, +Wool";
                    break;
                case EntityModelType::SPIDER:
                    drop_item(item_ids::string, n1, m.position);
                    if (rand_float() < 0.5f) drop_item(item_ids::spider_eye, 1, m.position);
                    out_msg = "Killed Spider: +" + std::to_string(n1) + " String";
                    break;
                case EntityModelType::SKELETON:
                    drop_item(item_ids::bone, n1, m.position);
                    drop_item(item_ids::arrow, 1 + (rng_state_ & 1), m.position);
                    out_msg = "Killed Skeleton: +" + std::to_string(n1) + " Bone";
                    break;
                default:
                    break;
            }
        }
        audio.play(SoundEffect::ItemPickup, 0.85f);
        mobs_.erase(mobs_.begin() + best_idx);
    }
    return true;
}

bool EntityManager::raycast_mob(const Vec3& ray_origin, const Vec3& ray_dir, float max_dist, uint32_t& out_mob_id) const {
    int best_idx = -1;
    float best_t = max_dist;
    for (int i = 0; i < int(mobs_.size()); ++i) {
        const auto& m = mobs_[i];
        const MobDims d = mob_dims(m.type, mob_definitions_);
        const Vec3 hitbox_position = m.position + d.offset;
        Vec3 bmin = hitbox_position - Vec3(d.radius + 0.12f, 0.0f, d.radius + 0.12f);
        Vec3 bmax = hitbox_position + Vec3(d.radius + 0.12f, d.height + 0.12f, d.radius + 0.12f);
        float t = 0.0f;
        if (ray_aabb(ray_origin, ray_dir, bmin, bmax, t) && t <= best_t) {
            best_t = t;
            best_idx = i;
        }
    }
    if (best_idx < 0) return false;
    out_mob_id = mobs_[best_idx].id;
    return true;
}

bool EntityManager::apply_remote_attack(uint32_t mob_id, const Vec3& ray_dir, float damage,
                                        NetAttackMobResult& out_res, AudioSystem& audio) {
    out_res = {};
    int idx = -1;
    for (int i = 0; i < int(mobs_.size()); ++i) {
        if (mobs_[i].id == mob_id) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return false;

    auto& m = mobs_[idx];
    const auto& definition = mob_definition(m.type);
    out_res.mob_type = static_cast<uint8_t>(m.type);
    if (!definition.can_receive_damage) return true;
    const float applied_damage = damage * definition.damage_received_multiplier * (1.0f - definition.damage_resistance);
    if (applied_damage <= 0.0f) return true;
    m.hp = std::max(0.0f, m.hp - applied_damage);
    m.health_regen_timer = 0.0f;
    m.hurt_timer = 0.35f;
    Vec3 kb = Vec3(ray_dir.x, 0.0f, ray_dir.z);
    if (glm::length(kb) > 0.01f) kb = glm::normalize(kb);
    const float combined_knockback_resistance = 1.0f -
        (1.0f - definition.knockback_resistance) * (1.0f - definition.push_resistance);
    const float knockback = definition.pushable ? 5.5f * (1.0f - combined_knockback_resistance) : 0.0f;
    m.velocity.x = kb.x * knockback;
    m.velocity.z = kb.z * knockback;
    if (knockback > 0.0f) m.velocity.y = std::max(m.velocity.y, 3.6f * (1.0f - combined_knockback_resistance));

    const bool legacy_passive = m.type == EntityModelType::PIG || m.type == EntityModelType::COW || m.type == EntityModelType::SHEEP;
    const bool configured_panic = definition.configured && definition.ai_behaviors_configured &&
        std::any_of(definition.ai_behaviors.begin(), definition.ai_behaviors.end(), [](const MobRuntimeBehavior& behavior) {
            return behavior.type == "panic";
        });
    if (legacy_passive || configured_panic) {
        m.panic_timer = 4.0f;
        m.target_yaw = std::atan2(-kb.x, -kb.z);
        m.moving = true;
    }

    play_mob_sound(audio, definition.sound_hurt,
                   m.type == EntityModelType::COW ? SoundEffect::MobCowHurt : SoundEffect::PlayerHurt, 0.5f);

    if (m.hp <= 0.0f) {
        play_mob_sound(audio, definition.sound_death,
                       m.type == EntityModelType::PIG ? SoundEffect::MobPigDeath : SoundEffect::MobDeath, 1.0f);
        out_res.killed = true;
        out_res.experience = definition.configured ? definition.experience_reward : 3;
        if (definition.drops_configured) {
            out_res.drops = roll_mob_drops(m.type);
            out_res.msg = "Mob defeated";
        } else {
            int n1 = 1 + (rng_state_ & 1);
            rand_float();
            switch (m.type) {
                case EntityModelType::PIG:
                    out_res.drops.push_back({item_ids::porkchop_raw, uint16_t(n1)});
                    out_res.msg = "Killed Pig: +" + std::to_string(n1) + " Raw Porkchop";
                    break;
                case EntityModelType::COW:
                    out_res.drops.push_back({item_ids::beef_raw, uint16_t(n1)});
                    out_res.drops.push_back({item_ids::leather, 1});
                    out_res.msg = "Killed Cow: +" + std::to_string(n1) + " Raw Beef, +1 Leather";
                    break;
                case EntityModelType::SHEEP:
                    out_res.drops.push_back({item_ids::mutton_raw, uint16_t(n1)});
                    out_res.msg = "Killed Sheep: +" + std::to_string(n1) + " Raw Mutton";
                    break;
                case EntityModelType::SPIDER:
                    out_res.drops.push_back({item_ids::string, uint16_t(n1)});
                    if (rand_float() < 0.5f) out_res.drops.push_back({item_ids::spider_eye, 1});
                    out_res.msg = "Killed Spider: +" + std::to_string(n1) + " String";
                    break;
                case EntityModelType::SKELETON:
                    out_res.drops.push_back({item_ids::bone, uint16_t(n1)});
                    out_res.drops.push_back({item_ids::arrow, uint16_t(1 + (rng_state_ & 1))});
                    out_res.msg = "Killed Skeleton: +" + std::to_string(n1) + " Bone";
                    break;
                default:
                    break;
            }
        }
        mobs_.erase(mobs_.begin() + idx);
    }
    return true;
}

std::vector<NetMobState> EntityManager::export_net_mobs() const {
    std::vector<NetMobState> out;
    out.reserve(mobs_.size());
    for (const auto& m : mobs_) {
        NetMobState nm{};
        nm.id = m.id;
        nm.type = static_cast<uint8_t>(m.type);
        nm.position = m.position;
        nm.yaw = m.yaw;
        nm.head_yaw = m.head_yaw;
        nm.walk_phase = m.walk_phase;
        nm.move_speed_norm = m.move_speed_norm;
        nm.hp = m.hp;
        nm.max_hp = m.max_hp;
        nm.hurt_timer = m.hurt_timer;
        nm.tint = m.tint;
        out.push_back(nm);
    }
    return out;
}

std::vector<NetProjectileState> EntityManager::export_net_projectiles() const {
    std::vector<NetProjectileState> out;
    out.reserve(projectiles_.size());
    for (const auto& p : projectiles_) {
        out.push_back({p.position, p.velocity});
    }
    return out;
}

void EntityManager::apply_net_snapshot(const std::vector<NetMobState>& mobs,
                                       const std::vector<NetProjectileState>& projs) {
    std::unordered_map<uint32_t, MobEntity> prev_map;
    prev_map.reserve(mobs_.size());
    for (auto& m : mobs_) prev_map[m.id] = m;

    std::vector<MobEntity> next_mobs;
    next_mobs.reserve(mobs.size());
    for (const auto& nm : mobs) {
        if (nm.type == 0 || nm.type >= static_cast<uint8_t>(EntityModelType::COUNT)) continue;
        if (!mob_enabled(static_cast<EntityModelType>(nm.type))) continue;
        MobEntity m{};
        auto pit = prev_map.find(nm.id);
        if (pit != prev_map.end()) {
            m = pit->second;
            // Snap if teleported very far, otherwise smoothly interpolate in update_client_interpolation
            if (glm::length(nm.position - m.position) > 6.0f) {
                m.position = nm.position;
            }
            m.target_position = nm.position;
        } else {
            m.position = nm.position;
            m.target_position = nm.position;
            m.yaw = nm.yaw;
            m.idle_time = float(nm.id % 17) * 0.6f;
        }
        m.id = nm.id;
        m.type = static_cast<EntityModelType>(nm.type);
        m.target_yaw = nm.yaw;
        m.head_yaw = nm.head_yaw;
        m.walk_phase = nm.walk_phase;
        m.move_speed_norm = nm.move_speed_norm;
        m.hp = nm.hp;
        m.max_hp = nm.max_hp;
        m.hurt_timer = nm.hurt_timer;
        m.tint = nm.tint;
        next_mobs.push_back(m);
    }
    mobs_ = std::move(next_mobs);

    projectiles_.clear();
    projectiles_.reserve(projs.size());
    for (const auto& np : projs) {
        Projectile p{};
        p.position = np.position;
        p.velocity = np.velocity;
        p.life = 1.0f;
        projectiles_.push_back(p);
    }
}

void EntityManager::update_client_interpolation(float dt) {
    float alpha = std::min(1.0f, dt * 14.0f);
    for (auto& m : mobs_) {
        m.position += (m.target_position - m.position) * alpha;
        float diff = std::remainder(m.target_yaw - m.yaw, 6.2831853f);
        m.yaw += diff * alpha;
        if (m.hurt_timer > 0.0f) m.hurt_timer = std::max(0.0f, m.hurt_timer - dt);
    }
}

void EntityManager::update(float dt, float elapsed_time, Player& player, const WorldManager& world,
                           AudioSystem& audio, Inventory& inventory, bool is_night, bool creative_mode, int difficulty,
                           const std::vector<NetPlayerState>& remote_players,
                           const std::function<void(uint32_t, int, const Vec3&)>& on_remote_player_damage) {
    const Vec3 player_pos = player.position;
    for (auto& mob : mobs_) {
        mob.age_seconds += dt;
        mob.love_timer = std::max(0.0f, mob.love_timer - dt);
        mob.breed_cooldown = std::max(0.0f, mob.breed_cooldown - dt);
    }
    for (size_t i = 0; i < mobs_.size(); ++i) {
        for (size_t j = i + 1; j < mobs_.size(); ++j) {
            auto& first = mobs_[i];
            auto& second = mobs_[j];
            if (first.type != second.type || first.love_timer <= 0.0f || second.love_timer <= 0.0f ||
                first.breed_cooldown > 0.0f || second.breed_cooldown > 0.0f ||
                glm::length(first.position - second.position) >= 2.5f) continue;

            const auto& definition = mob_definition(first.type);
            if (definition.configured) {
                if (!definition.breedable || !definition.reproduction_enabled) continue;
            } else {
                const bool legacy_animal = first.type == EntityModelType::PIG || first.type == EntityModelType::COW || first.type == EntityModelType::SHEEP;
                if (!legacy_animal) continue;
            }

            const EntityModelType child_type = first.type;
            const Vec3 child_pos = (first.position + second.position) * 0.5f;
            first.love_timer = second.love_timer = 0.0f;
            const float cooldown = definition.configured ? definition.breeding_cooldown_seconds : 300.0f;
            first.breed_cooldown = second.breed_cooldown = cooldown;
            const int offspring_min = definition.configured ? definition.offspring_min : 1;
            const int offspring_max = definition.configured ? definition.offspring_max : 1;
            const int offspring_count = offspring_min + int(rand_float() * (offspring_max - offspring_min + 1));
            const size_t population_limit = size_t(MAX_PASSIVE_MOBS + MAX_HOSTILE_MOBS);
            for (int child = 0; child < offspring_count && mobs_.size() < population_limit; ++child) {
                const Vec3 offset((rand_float() - 0.5f) * 0.8f, 0.0f, (rand_float() - 0.5f) * 0.8f);
                spawn_mob_at(child_type, child_pos + offset, world);
            }
            break;
        }
    }
    for (auto it=dropped_items_.begin(); it!=dropped_items_.end();) {
        it->velocity.y -= 12.0f*dt; it->position += it->velocity*dt;
        if (voxel::is_collidable(world.get_block(int(std::floor(it->position.x)),int(std::floor(it->position.y-0.08f)),int(std::floor(it->position.z))))) {
            it->position.y = std::floor(it->position.y)+1.01f; it->velocity.y=0.0f; it->velocity.x*=0.82f; it->velocity.z*=0.82f;
        }
        const Vec3 delta=it->position-player_pos;
        if (glm::length(delta)<1.25f) {
            const int added = inventory.add_item_count(it->item_id, it->count);
            if (added > 0) {
                it->count -= added;
                audio.play(SoundEffect::ItemPickup,0.65f);
                if (it->count <= 0) { it=dropped_items_.erase(it); continue; }
            }
        }
        ++it;
    }
    auto is_hostile = [](EntityModelType t) {
        return t == EntityModelType::SPIDER || t == EntityModelType::SKELETON;
    };

    for (auto it = region_cooldowns_.begin(); it != region_cooldowns_.end();) {
        it->second -= dt;
        if (it->second <= 0.0f) it = region_cooldowns_.erase(it);
        else ++it;
    }

    // Despawn mobs beyond their configured radius from ALL players or hostile mobs during daytime.
    mobs_.erase(std::remove_if(mobs_.begin(), mobs_.end(), [&](const MobEntity& m) {
        if (difficulty == 0 && is_hostile(m.type)) return true;
        const auto& definition = mob_definition(m.type);
        if (definition.configured && definition.max_lifetime_seconds > 0.0f && m.age_seconds >= definition.max_lifetime_seconds) return true;
        if (!is_night && is_hostile(m.type)) {
            const auto& definition = mob_definition(m.type);
            const bool configured_day_spawn = definition.spawn_times_configured &&
                std::find(definition.spawn_times.begin(), definition.spawn_times.end(), "day") != definition.spawn_times.end() &&
                std::find(definition.spawn_times.begin(), definition.spawn_times.end(), "any") == definition.spawn_times.end();
            if (!configured_day_spawn) return true;
        }
        if (definition.configured && !definition.despawn_enabled) return false;
        const float despawn_distance = definition.configured ? definition.despawn_distance : DESPAWN_RADIUS;
        const float despawn_r2 = despawn_distance * despawn_distance;
        Vec3 d = m.position - player_pos;
        if (glm::dot(d, d) <= despawn_r2) return false;
        for (const auto& rp : remote_players) {
            Vec3 rd = m.position - rp.position;
            if (glm::dot(rd, rd) <= despawn_r2) return false;
        }
        return true;
    }), mobs_.end());

    int passive_count = 0;
    int hostile_count = 0;
    for (const auto& m : mobs_) {
        if (is_hostile(m.type)) ++hostile_count;
        else ++passive_count;
    }

    // Configured builtin types use independent intervals and per-type population limits.
    for (EntityModelType type : {EntityModelType::PIG, EntityModelType::COW, EntityModelType::SHEEP,
                                 EntityModelType::SPIDER, EntityModelType::SKELETON}) {
        const auto& definition = mob_definition(type);
        if (!definition.configured || !natural_spawn_enabled(type)) continue;
        if (definition.spawn_times_configured &&
            std::find(definition.spawn_times.begin(), definition.spawn_times.end(), "any") == definition.spawn_times.end() &&
            std::find(definition.spawn_times.begin(), definition.spawn_times.end(), is_night ? "night" : "day") == definition.spawn_times.end()) continue;
        if (is_hostile(type) && difficulty == 0) continue;
        if (is_hostile(type) && !is_night &&
            (!definition.spawn_times_configured ||
             std::find(definition.spawn_times.begin(), definition.spawn_times.end(), "any") != definition.spawn_times.end())) continue;
        float& timer = configured_spawn_timers_[static_cast<size_t>(type)];
        timer -= dt;
        if (timer > 0.0f) continue;
        timer = definition.spawn_attempt_interval;
        if (rand_float() >= definition.spawn_chance || definition.spawn_population_limit == 0) continue;

        const int type_count = static_cast<int>(std::count_if(mobs_.begin(), mobs_.end(), [type](const MobEntity& mob) { return mob.type == type; }));
        const int global_count = is_hostile(type) ? hostile_count : passive_count;
        const int global_limit = is_hostile(type) ? MAX_HOSTILE_MOBS : MAX_PASSIVE_MOBS;
        const int available = std::min(global_limit - global_count, int(definition.spawn_population_limit) - type_count);
        if (available < int(definition.spawn_group_min)) continue;

        Vec3 anchor;
        if (!find_spawn_pos(player_pos, world, definition.spawn_min_player_distance,
                            definition.spawn_max_player_distance, anchor, &definition)) continue;
        const int desired = definition.spawn_group_min + int(rand_float() * (definition.spawn_group_max - definition.spawn_group_min + 1));
        for (int k = 0; k < std::min(desired, available); ++k) {
            Vec3 pos = anchor;
            if (k > 0) {
                bool found = false;
                for (int attempt = 0; attempt < 8 && !found; ++attempt) {
                    if (!find_spawn_pos(anchor, world, 1.5f, 5.5f, pos, &definition)) continue;
                    const float player_distance = glm::length(Vec2(pos.x - player_pos.x, pos.z - player_pos.z));
                    found = player_distance >= definition.spawn_min_player_distance &&
                        player_distance <= definition.spawn_max_player_distance;
                }
                if (!found) continue;
            }
            if (spawn_mob_at(type, pos, world)) {
                if (is_hostile(type)) ++hostile_count;
                else ++passive_count;
            }
        }
    }

    // Legacy spawn flow remains unchanged for builtin types without a runtime definition.
    passive_spawn_timer_ -= dt;
    if (passive_count < MAX_PASSIVE_MOBS && passive_spawn_timer_ <= 0.0f) {
        passive_spawn_timer_ = 2.0f;
        Vec3 anchor;
        if (find_spawn_pos(player_pos, world, 20.0f, 64.0f, anchor)) {
            uint64_t rk = region_key(int(std::floor(anchor.x)), int(std::floor(anchor.z)));
            if (region_cooldowns_.find(rk) == region_cooldowns_.end()) {
                region_cooldowns_[rk] = 35.0f;
                std::vector<EntityModelType> passive_types;
                for (EntityModelType type : {EntityModelType::PIG, EntityModelType::COW, EntityModelType::SHEEP})
                    if (!mob_definition(type).configured && natural_spawn_enabled(type)) passive_types.push_back(type);
                if (!passive_types.empty()) {
                    EntityModelType herd_type = passive_types[size_t(rand_float() * passive_types.size())];
                    int herd_size = 2 + int(rand_float() * 2.0f);
                    for (int k = 0; k < herd_size && passive_count < MAX_PASSIVE_MOBS; ++k) {
                        Vec3 pos = anchor;
                        if (k > 0 && !find_spawn_pos(anchor, world, 1.5f, 5.5f, pos)) continue;
                        if (spawn_mob_at(herd_type, pos, world)) ++passive_count;
                    }
                }
            }
        }
    }

    // Hostile spawning at night in 14m..42m ring so monsters actually threaten player
    if (is_night && difficulty > 0) {
        night_spawn_timer_ -= dt;
        if (hostile_count < MAX_HOSTILE_MOBS && night_spawn_timer_ <= 0.0f) {
            night_spawn_timer_ = 1.6f;
            std::vector<EntityModelType> hostile_types;
            for (EntityModelType type : {EntityModelType::SPIDER, EntityModelType::SKELETON})
                if (!mob_definition(type).configured && natural_spawn_enabled(type)) hostile_types.push_back(type);
            if (!hostile_types.empty()) {
                const EntityModelType type = hostile_types[size_t(rand_float() * hostile_types.size())];
                spawn_mob_near(type, player_pos, world, 14.0f, 42.0f);
            }
        }
    }

    for (auto& m : mobs_) {
        const MobDims d = mob_dims(m.type, mob_definitions_);
        const auto& definition = mob_definition(m.type);
        if (definition.configured && definition.health_regeneration > 0.0f && m.hp > 0.0f && m.hp < m.max_hp) {
            m.health_regen_timer += dt;
            if (m.health_regen_timer >= definition.health_regeneration_interval) {
                const float intervals = std::floor(m.health_regen_timer / definition.health_regeneration_interval);
                m.health_regen_timer -= intervals * definition.health_regeneration_interval;
                m.hp = std::min(m.max_hp, m.hp + intervals * definition.health_regeneration);
            }
        } else if (m.hp >= m.max_hp) {
            m.health_regen_timer = 0.0f;
        }
        if (m.hurt_timer > 0.0f) m.hurt_timer = std::max(0.0f, m.hurt_timer - dt);
        if (m.attack_cooldown > 0.0f) m.attack_cooldown = std::max(0.0f, m.attack_cooldown - dt);
        if (m.panic_timer > 0.0f) m.panic_timer = std::max(0.0f, m.panic_timer - dt);

        Vec3 to_player = player_pos - m.position;
        float dist_p = glm::length(to_player);

        // Find nearest alive player target (host id=0 means local host player, >0 means remote client id)
        uint32_t target_remote_id = 0;
        Vec3 target_pos = player_pos;
        Vec3 target_eye = player.eye_position();
        bool target_alive = (player.hp > 0);
        float target_dist = target_alive ? dist_p : 1e9f;
        bool target_visible_now = false;

        const float configured_vision = definition.configured ? definition.vision_radius : 256.0f;
        const bool detect_players = !definition.configured || definition.detect_players;
        const bool requires_line_of_sight = definition.configured && definition.requires_line_of_sight;
        const float max_player_sight = definition.configured
            ? std::min(definition.target_detection_range, configured_vision) : 22.0f;
        const auto target_visible = [&](const Vec3& target_position, const Vec3& target_eye) {
            if (!detect_players) return false;
            const Vec3 offset = target_position - m.position;
            const float distance = glm::length(offset);
            if (distance > max_player_sight) return false;
            const float horizontal_distance = glm::length(Vec2(offset.x, offset.z));
            if (horizontal_distance > 0.001f && definition.configured && definition.field_of_view_degrees < 360.0f) {
                const Vec2 forward{-std::sin(m.yaw), -std::cos(m.yaw)};
                const Vec2 direction{offset.x / horizontal_distance, offset.z / horizontal_distance};
                const float minimum_dot = std::cos(glm::radians(definition.field_of_view_degrees * 0.5f));
                if (glm::dot(forward, direction) < minimum_dot) return false;
            }
            if (requires_line_of_sight && distance > 0.001f) {
                const RaycastHit obstruction = world.raycast(m.position + Vec3(0.0f, std::min(d.height * 0.75f, 1.4f), 0.0f),
                                                             target_eye - (m.position + Vec3(0.0f, std::min(d.height * 0.75f, 1.4f), 0.0f)),
                                                             std::max(0.0f, distance - 0.35f));
                if (obstruction.hit) return false;
            }
            return true;
        };
        if (target_alive && !target_visible(target_pos, target_eye)) {
            target_alive = false;
            target_dist = 1e9f;
        }
        for (const auto& rp : remote_players) {
            if (rp.hp <= 0) continue;
            float rd = glm::length(rp.position - m.position);
            const Vec3 remote_eye = rp.position + Vec3(0.0f, Player::EYE_HEIGHT - (rp.sneaking ? 0.25f : 0.0f), 0.0f);
            if (rd < target_dist && target_visible(rp.position, remote_eye)) {
                target_dist = rd;
                target_remote_id = rp.id;
                target_pos = rp.position;
                target_eye = remote_eye;
                target_alive = true;
            }
        }
        target_visible_now = target_alive;
        if (target_visible_now) {
            if (definition.configured && definition.target_memory_seconds > 0.0f) {
                m.remembered_target_remote_id = target_remote_id;
                m.remembered_target_position = target_pos;
                m.target_memory_remaining = definition.target_memory_seconds;
                m.has_remembered_target = true;
            } else {
                m.target_memory_remaining = 0.0f;
                m.has_remembered_target = false;
            }
        } else if (definition.configured && detect_players && definition.target_memory_seconds > 0.0f && m.has_remembered_target) {
            m.target_memory_remaining = std::max(0.0f, m.target_memory_remaining - dt);
            const bool remembered_player_alive = m.remembered_target_remote_id == 0
                ? player.hp > 0
                : std::any_of(remote_players.begin(), remote_players.end(), [&](const NetPlayerState& remote) {
                    return remote.id == m.remembered_target_remote_id && remote.hp > 0;
                });
            if (m.target_memory_remaining > 0.0f && remembered_player_alive) {
                target_remote_id = m.remembered_target_remote_id;
                target_pos = m.remembered_target_position;
                target_dist = glm::length(target_pos - m.position);
                target_alive = true;
            } else {
                m.target_memory_remaining = 0.0f;
                m.has_remembered_target = false;
            }
        } else {
            m.target_memory_remaining = 0.0f;
            m.has_remembered_target = false;
        }
        Vec3 to_target = target_pos - m.position;

        // Ambient mob sounds
        m.sound_timer -= dt;
        if (m.sound_timer <= 0.0f) {
            const float interval_min = definition.configured ? definition.sound_ambient_interval_min : 7.0f;
            const float interval_max = definition.configured ? definition.sound_ambient_interval_max : 17.0f;
            const float ambient_distance = definition.configured ? definition.sound_ambient_distance : 18.0f;
            const float ambient_volume = definition.configured ? definition.sound_ambient_volume : 0.55f;
            const float ambient_chance = definition.configured ? definition.sound_ambient_chance : 1.0f;
            m.sound_timer = interval_min + rand_float() * (interval_max - interval_min);
            if (dist_p < ambient_distance && (!definition.configured || rand_float() < ambient_chance)) {
                const bool legacy_animal = m.type == EntityModelType::COW || m.type == EntityModelType::PIG || m.type == EntityModelType::SHEEP;
                const SoundEffect fallback = m.type == EntityModelType::COW ? SoundEffect::MobCow
                    : m.type == EntityModelType::PIG ? SoundEffect::MobPig : SoundEffect::MobSheep;
                if (!definition.sound_ambient.empty()) {
                    if (!audio.play_asset_file(definition.sound_ambient, ambient_volume) && legacy_animal)
                        audio.play(fallback, ambient_volume);
                } else if (legacy_animal) {
                    audio.play(fallback, ambient_volume);
                }
            }
        }

        const bool hostile = is_hostile(m.type);
        const float detection_range = definition.configured
            ? std::min(definition.target_detection_range, definition.vision_radius) : 22.0f;
        const float aggression_range = definition.configured
            ? std::min(detection_range, definition.aggression_distance) : detection_range;
        const bool can_attack = !definition.configured || definition.can_attack;
        const auto behavior_priority = [&](const char* type) {
            int priority = -1;
            for (const auto& behavior : definition.ai_behaviors)
                if (behavior.type == type) priority = std::max(priority, behavior.priority);
            return priority;
        };
        const auto behavior_speed = [&](const char* type) {
            float speed = 1.0f;
            for (const auto& behavior : definition.ai_behaviors)
                if (behavior.type == type) speed = behavior.speed;
            return speed;
        };
        const auto behavior_in_range = [&](const char* type) {
            const auto behavior = std::find_if(definition.ai_behaviors.begin(), definition.ai_behaviors.end(), [&](const MobRuntimeBehavior& entry) {
                return entry.type == type;
            });
            if (behavior == definition.ai_behaviors.end() || m.exhausted_behavior_type == type) return false;
            const bool already_active = m.active_behavior_type == type;
            const float distance_limit = already_active && behavior->interrupt_distance > 0.0f
                ? behavior->interrupt_distance : behavior->activation_distance;
            return distance_limit <= 0.0f || (target_alive && target_dist <= distance_limit);
        };
        const auto condition_matches = [&](const auto& self, const MobRuntimeCondition& condition) -> bool {
            if (!condition.operation.empty()) {
                if (condition.operation == "AND")
                    return std::all_of(condition.rules.begin(), condition.rules.end(), [&](const MobRuntimeCondition& child) { return self(self, child); });
                if (condition.operation == "OR")
                    return std::any_of(condition.rules.begin(), condition.rules.end(), [&](const MobRuntimeCondition& child) { return self(self, child); });
                if (condition.operation == "NOT")
                    return !std::all_of(condition.rules.begin(), condition.rules.end(), [&](const MobRuntimeCondition& child) { return self(self, child); });
                return false;
            }
            if (condition.type == "has_target") return target_alive;
            if (condition.type == "target_visible") return target_visible_now;
            if (condition.type == "is_hurt") return m.hurt_timer > 0.0f;
            if (condition.type == "is_night") return is_night;
            if (condition.type == "health_below") return m.max_hp > 0.0f && m.hp / m.max_hp < condition.value;
            if (condition.type == "health_above") return m.max_hp > 0.0f && m.hp / m.max_hp > condition.value;
            if (condition.type == "target_distance_below") return target_alive && target_dist < condition.value;
            if (condition.type == "target_distance_above") return target_alive && target_dist > condition.value;
            return false;
        };
        const auto behavior_conditions_pass = [&](const char* type) {
            const auto behavior = std::find_if(definition.ai_behaviors.begin(), definition.ai_behaviors.end(), [&](const MobRuntimeBehavior& entry) {
                return entry.type == type;
            });
            return behavior != definition.ai_behaviors.end() && condition_matches(condition_matches, behavior->conditions);
        };
        if (definition.configured && definition.ai_behaviors_configured && !m.active_behavior_type.empty()) {
            const auto active_behavior = std::find_if(definition.ai_behaviors.begin(), definition.ai_behaviors.end(), [&](const MobRuntimeBehavior& behavior) {
                return behavior.type == m.active_behavior_type;
            });
            if (active_behavior != definition.ai_behaviors.end() && active_behavior->max_duration > 0.0f) {
                m.active_behavior_elapsed += dt;
                if (m.active_behavior_elapsed >= active_behavior->max_duration) {
                    m.exhausted_behavior_type = m.active_behavior_type;
                    m.active_behavior_type.clear();
                    m.active_behavior_elapsed = 0.0f;
                }
            }
        }
        const bool attack_behavior_enabled = !definition.configured || !definition.ai_behaviors_configured || behavior_priority("attack_target") >= 0;
        const bool can_execute_attack = can_attack && attack_behavior_enabled;
        enum class BehaviorMode { IDLE, WANDER, LOOK_AROUND, PANIC, FLEE, CHASE, FOLLOW, ATTACK, AVOID_WATER };
        BehaviorMode behavior_mode = BehaviorMode::WANDER;
        float behavior_speed_multiplier = 1.0f;
        bool chasing = hostile && !creative_mode && target_alive && target_dist < aggression_range;
        bool following = false;
        bool attacking = false;
        if (definition.configured && definition.ai_behaviors_configured) {
            behavior_mode = BehaviorMode::IDLE;
            int selected_priority = -1;
            std::string selected_behavior_type;
            const auto consider = [&](const char* type, bool eligible, BehaviorMode mode) {
                const int priority = behavior_priority(type);
                if (eligible && priority >= 0 && priority > selected_priority && behavior_in_range(type) && behavior_conditions_pass(type)) {
                    selected_priority = priority;
                    behavior_mode = mode;
                    behavior_speed_multiplier = behavior_speed(type);
                    selected_behavior_type = type;
                }
            };
            consider("panic", m.panic_timer > 0.0f, BehaviorMode::PANIC);
            const bool flee_target = target_alive && target_dist < aggression_range && !creative_mode;
            consider("flee", flee_target, BehaviorMode::FLEE);
            consider("chase_target", chasing, BehaviorMode::CHASE);
            const float attack_behavior_range = m.type == EntityModelType::SPIDER
                ? (definition.configured ? definition.attack_range : 1.85f)
                : m.type == EntityModelType::SKELETON
                    ? (definition.configured ? definition.target_detection_range : 16.0f) : 0.0f;
            const bool attack_available = can_execute_attack && hostile && !creative_mode && target_visible_now && target_dist < attack_behavior_range;
            consider("attack_target", attack_available, BehaviorMode::ATTACK);
            const float follow_range = std::min(detection_range, definition.vision_radius);
            following = !hostile && !creative_mode && target_alive && target_dist < follow_range;
            consider("follow_player", following, BehaviorMode::FOLLOW);
            bool avoid_water_eligible = false;
            if (behavior_priority("avoid_water") >= 0) {
                const Vec3 forward(-std::sin(m.yaw), 0.0f, -std::cos(m.yaw));
                const bool water_ahead = world.is_water_at(m.position + forward * 0.8f + Vec3(0.0f, 0.4f, 0.0f));
                const bool in_water_for_avoidance = world.is_water_at(m.position + Vec3(0.0f, 0.4f, 0.0f));
                avoid_water_eligible = water_ahead || in_water_for_avoidance;
            }
            consider("avoid_water", avoid_water_eligible, BehaviorMode::AVOID_WATER);
            consider("wander", true, BehaviorMode::WANDER);
            consider("look_around", true, BehaviorMode::LOOK_AROUND);
            consider("idle", true, BehaviorMode::IDLE);
            consider("stay", true, BehaviorMode::IDLE);
            chasing = behavior_mode == BehaviorMode::CHASE;
            following = behavior_mode == BehaviorMode::FOLLOW;
            attacking = behavior_mode == BehaviorMode::ATTACK;
            if (selected_behavior_type != m.active_behavior_type) {
                m.active_behavior_type = std::move(selected_behavior_type);
                m.active_behavior_elapsed = 0.0f;
                if (!m.exhausted_behavior_type.empty() && m.active_behavior_type != m.exhausted_behavior_type)
                    m.exhausted_behavior_type.clear();
            }
        } else {
            m.active_behavior_type.clear();
            m.exhausted_behavior_type.clear();
            m.active_behavior_elapsed = 0.0f;
            behavior_mode = chasing ? BehaviorMode::CHASE : m.panic_timer > 0.0f ? BehaviorMode::PANIC : BehaviorMode::WANDER;
        }
        const bool attack_execution_allowed = can_execute_attack &&
            (!definition.configured || !definition.ai_behaviors_configured || attacking);
        if (!target_visible_now || !attack_execution_allowed || !(chasing || attacking)) {
            m.attack_pending = false;
            m.attack_windup_remaining = 0.0f;
        }
        const auto perform_timed_attack = [&](bool in_range, float interval, const auto& attack_action) {
            if (!in_range) {
                m.attack_pending = false;
                m.attack_windup_remaining = 0.0f;
                return;
            }
            if (m.attack_cooldown > 0.0f) return;
            if (m.attack_pending && m.pending_attack_target_remote_id != target_remote_id) {
                m.attack_pending = false;
                m.attack_windup_remaining = 0.0f;
            }
            if (!m.attack_pending && definition.configured && definition.attack_windup > 0.0f) {
                m.attack_pending = true;
                m.pending_attack_target_remote_id = target_remote_id;
                m.attack_windup_remaining = definition.attack_windup;
                return;
            }
            if (m.attack_pending) {
                m.attack_windup_remaining = std::max(0.0f, m.attack_windup_remaining - dt);
                if (m.attack_windup_remaining > 0.0f) return;
            }
            attack_action();
            m.attack_pending = false;
            m.attack_windup_remaining = 0.0f;
            m.attack_cooldown = interval + (definition.configured ? definition.attack_recovery : 0.0f);
        };

        if (chasing || following || attacking) {
            float chase_yaw = std::atan2(-to_target.x, -to_target.z);
            m.target_yaw = chase_yaw;
            if ((!target_visible_now && target_dist < 0.6f) || attacking ||
                (m.type == EntityModelType::SKELETON && target_dist < 9.0f)) {
                m.moving = false;
            } else {
                m.moving = true;
            }

            if (target_visible_now && m.type == EntityModelType::SPIDER && attack_execution_allowed && (chasing || attacking)) {
                const float attack_range = definition.configured ? definition.attack_range : 1.85f;
                const float attack_interval = definition.configured ? definition.attack_interval : 1.1f;
                perform_timed_attack(target_dist < attack_range, attack_interval, [&] {
                    Vec3 kb = target_dist > 0.01f ? glm::normalize(to_target) : Vec3(0.0f, 0.0f, 1.0f);
                    const bool attack_hits = !definition.configured || definition.attack_chance >= 1.0f ||
                        rand_float() < definition.attack_chance;
                    if (attack_hits && definition.configured && !definition.sound_attack.empty())
                        play_mob_sound(audio, definition.sound_attack, SoundEffect::Swing, 0.8f);
                    if (difficulty > 0 && attack_hits) {
                        const int damage = definition.configured
                            ? std::max(0, int(std::lround(definition.base_damage * (difficulty == 1 ? 0.5f : difficulty == 3 ? 1.5f : 1.0f))))
                            : (difficulty == 1 ? 1 : difficulty == 2 ? 3 : 5);
                        if (target_remote_id == 0) player.take_damage(damage, kb, audio);
                        else if (on_remote_player_damage) on_remote_player_damage(target_remote_id, damage, kb);
                    }
                });
            } else if (target_visible_now && m.type == EntityModelType::SKELETON && attack_execution_allowed && (chasing || attacking)) {
                const float ranged_attack_range = definition.configured ? definition.target_detection_range : 16.0f;
                const float attack_interval = definition.configured ? definition.attack_interval : 2.1f;
                perform_timed_attack(target_dist < ranged_attack_range, attack_interval, [&] {
                    const bool attack_hits = !definition.configured || definition.attack_chance >= 1.0f ||
                        rand_float() < definition.attack_chance;
                    if (attack_hits) {
                        if (definition.configured && !definition.sound_attack.empty())
                            play_mob_sound(audio, definition.sound_attack, SoundEffect::MobSkeletonShoot, 0.85f);
                        Vec3 origin = m.position + Vec3(0.0f, 1.45f, 0.0f);
                        Vec3 target = target_eye - Vec3(0.0f, 0.25f, 0.0f);
                        Vec3 dir = glm::normalize(target - origin);
                        Projectile p;
                        p.position = origin + dir * 0.5f;
                        p.velocity = dir * 18.0f + Vec3(0.0f, 1.4f, 0.0f);
                        p.damage = definition.configured ? int(std::lround(definition.base_damage)) : 3;
                        p.life = 3.0f;
                        projectiles_.push_back(p);
                        if (dist_p < 24.0f && (!definition.configured || definition.sound_attack.empty()))
                            audio.play(SoundEffect::MobSkeletonShoot, 0.85f);
                    }
                });
            }
        } else if (behavior_mode == BehaviorMode::PANIC) {
            m.moving = true;
        } else if (behavior_mode == BehaviorMode::FLEE) {
            const Vec3 away = m.position - target_pos;
            m.target_yaw = std::atan2(-away.x, -away.z);
            m.moving = true;
        } else if (behavior_mode == BehaviorMode::WANDER) {
            m.ai_timer -= dt;
            if (m.ai_timer <= 0.0f) {
                m.ai_timer = 1.5f + rand_float() * 3.5f;
                m.moving = rand_float() > 0.3f;
                m.target_yaw = m.yaw + (rand_float() - 0.5f) * 2.8f;
            }
        } else if (behavior_mode == BehaviorMode::LOOK_AROUND) {
            m.moving = false;
            m.ai_timer -= dt;
            if (m.ai_timer <= 0.0f) {
                m.ai_timer = 1.0f + rand_float() * 2.0f;
                m.target_yaw = m.yaw + (rand_float() - 0.5f) * 1.8f;
            }
        } else if (behavior_mode == BehaviorMode::AVOID_WATER) {
            const float left_yaw = m.yaw - 1.5707963f;
            const float right_yaw = m.yaw + 1.5707963f;
            const Vec3 left_direction(-std::sin(left_yaw), 0.0f, -std::cos(left_yaw));
            const Vec3 right_direction(-std::sin(right_yaw), 0.0f, -std::cos(right_yaw));
            const bool left_is_dry = !world.is_water_at(m.position + left_direction * 0.8f + Vec3(0.0f, 0.4f, 0.0f));
            const bool right_is_dry = !world.is_water_at(m.position + right_direction * 0.8f + Vec3(0.0f, 0.4f, 0.0f));
            if (left_is_dry || right_is_dry) m.target_yaw = left_is_dry && right_is_dry
                ? (rand_float() < 0.5f ? left_yaw : right_yaw) : left_is_dry ? left_yaw : right_yaw;
            else m.target_yaw = m.yaw + 3.1415926f;
            m.moving = true;
        } else {
            m.moving = false;
        }

        float diff = std::remainder(m.target_yaw - m.yaw, 6.2831853f);
        if (definition.configured && definition.has_rotation_speed) {
            const float max_turn = glm::radians(definition.rotation_speed_degrees) * dt;
            m.yaw += std::clamp(diff, -max_turn, max_turn);
        } else {
            m.yaw += diff * std::min(1.0f, dt * (chasing ? 8.0f : 4.5f));
        }

        if (dist_p < 12.0f && dist_p > 0.5f) {
            float look_yaw = std::atan2(-to_player.x, -to_player.z);
            float hdiff = std::remainder(look_yaw - m.yaw, 6.2831853f);
            m.head_yaw = std::clamp(hdiff, -0.8f, 0.8f);
        } else {
            m.head_yaw *= std::max(0.0f, 1.0f - dt * 3.0f);
        }

        const bool panicking = behavior_mode == BehaviorMode::PANIC || behavior_mode == BehaviorMode::FLEE;
        float movement_speed = d.walk_speed;
        if (definition.configured && (chasing || following)) movement_speed = definition.chase_speed;
        else if (definition.configured && panicking && definition.can_run) movement_speed = definition.run_speed;
        if (definition.configured && !definition.can_walk) m.moving = false;
        float spd = movement_speed * behavior_speed_multiplier * (panicking && !definition.configured ? 1.55f : 1.0f);
        if (definition.configured && (definition.has_acceleration || definition.has_deceleration)) {
            Vec2 current_velocity(m.velocity.x, m.velocity.z);
            Vec2 target_velocity(0.0f);
            if (m.hurt_timer <= 0.15f && m.moving) {
                target_velocity = Vec2(-std::sin(m.yaw), -std::cos(m.yaw)) * spd;
            }
            const Vec2 delta = target_velocity - current_velocity;
            const bool accelerating = glm::dot(delta, current_velocity) >= 0.0f;
            const bool has_rate = accelerating ? definition.has_acceleration : definition.has_deceleration;
            const float rate = accelerating ? definition.acceleration : definition.deceleration;
            if (has_rate) {
                const float delta_length = glm::length(delta);
                const float max_delta = rate * dt;
                if (delta_length > 0.0f) {
                    current_velocity += delta * (std::min(delta_length, max_delta) / delta_length);
                }
            } else {
                current_velocity = target_velocity;
            }
            m.velocity.x = current_velocity.x;
            m.velocity.z = current_velocity.y;
        } else if (m.hurt_timer > 0.15f) {
            m.velocity.x *= std::max(0.0f, 1.0f - dt * 3.0f);
            m.velocity.z *= std::max(0.0f, 1.0f - dt * 3.0f);
        } else if (m.moving) {
            Vec3 fwd(-std::sin(m.yaw), 0.0f, -std::cos(m.yaw));
            m.velocity.x = fwd.x * spd;
            m.velocity.z = fwd.z * spd;
        } else {
            m.velocity.x *= std::max(0.0f, 1.0f - dt * 10.0f);
            m.velocity.z *= std::max(0.0f, 1.0f - dt * 10.0f);
        }

        const bool in_water = world.is_water_at(m.position + Vec3(0.0f, 0.4f, 0.0f));
        if (in_water && (!definition.configured || definition.can_swim || definition.can_float)) {
            const float target_water_velocity = !definition.configured || definition.can_float ? 2.5f : 0.0f;
            m.velocity.y += (target_water_velocity - m.velocity.y) * std::min(1.0f, dt * 5.0f);
        } else {
            const float gravity = definition.configured ? definition.gravity_multiplier : 1.0f;
            m.velocity.y -= 24.0f * gravity * dt;
            m.velocity.y = std::max(m.velocity.y, -40.0f);
        }

        const bool in_water_before_move = world.is_water_at(m.position + d.offset + Vec3(0.0f, 0.5f, 0.0f));
        const bool was_grounded_before_move = m.on_ground;
        if (!in_water_before_move && !m.on_ground) {
            if (!m.was_falling || m.position.y > m.fall_start_y) m.fall_start_y = m.position.y;
            m.was_falling = true;
        }
        move_mob(m, dt, d.radius, d.height, d.offset, world);

        const bool in_water_after_move = world.is_water_at(m.position + d.offset + Vec3(0.0f, 0.5f, 0.0f));
        if (in_water_after_move) {
            m.was_falling = false;
        } else if (m.on_ground && !was_grounded_before_move && m.was_falling) {
            const float fall_distance = m.fall_start_y - m.position.y;
            m.was_falling = false;
            if (definition.configured && definition.can_receive_damage && definition.fall_damage_multiplier > 0.0f && fall_distance > 3.5f) {
                const float fall_damage = std::max(1.0f, std::floor(fall_distance - 3.0f)) * definition.fall_damage_multiplier *
                    definition.damage_received_multiplier * (1.0f - definition.damage_resistance);
                if (fall_damage > 0.0f) {
                    m.hp = std::max(0.0f, m.hp - fall_damage);
                    m.health_regen_timer = 0.0f;
                    m.hurt_timer = std::max(m.hurt_timer, 0.2f);
                }
            }
        } else if (m.on_ground) {
            m.was_falling = false;
        }

        if (definition.configured) {
            const Vec3 environment_origin = m.position + d.offset;
            const bool head_underwater = world.is_water_at(environment_origin + Vec3(0.0f, std::max(0.1f, d.height - 0.1f), 0.0f));
            if (definition.breathes_air && !definition.survives_water && head_underwater) {
                const float previous_submerged = m.submerged_seconds;
                m.submerged_seconds += dt;
                const float damageable_seconds = std::max(0.0f, m.submerged_seconds - definition.max_submerged_seconds) -
                    std::max(0.0f, previous_submerged - definition.max_submerged_seconds);
                const float damage = damageable_seconds * definition.drowning_damage * definition.damage_received_multiplier *
                    (1.0f - definition.damage_resistance);
                if (definition.can_receive_damage && damage > 0.0f) {
                    m.hp = std::max(0.0f, m.hp - damage);
                    m.health_regen_timer = 0.0f;
                    m.hurt_timer = std::max(m.hurt_timer, 0.2f);
                }
            } else {
                m.submerged_seconds = 0.0f;
            }
            if (definition.breathes_water && !in_water_after_move) {
                const float previous_airless = m.airless_seconds;
                m.airless_seconds += dt;
                const float damageable_seconds = std::max(0.0f, m.airless_seconds - definition.max_air_seconds) -
                    std::max(0.0f, previous_airless - definition.max_air_seconds);
                const float damage = damageable_seconds * definition.drowning_damage * definition.damage_received_multiplier *
                    (1.0f - definition.damage_resistance);
                if (definition.can_receive_damage && damage > 0.0f) {
                    m.hp = std::max(0.0f, m.hp - damage);
                    m.health_regen_timer = 0.0f;
                    m.hurt_timer = std::max(m.hurt_timer, 0.2f);
                }
            } else {
                m.airless_seconds = 0.0f;
            }

            const auto is_lava_at = [&world](const Vec3& position) {
                return voxel::type(world.get_block(static_cast<int>(std::floor(position.x)),
                    static_cast<int>(std::floor(position.y)), static_cast<int>(std::floor(position.z)))) == voxel::block_ids::lava;
            };
            const bool touching_lava = is_lava_at(environment_origin + Vec3(0.0f, 0.1f, 0.0f)) ||
                is_lava_at(environment_origin + Vec3(0.0f, d.height * 0.5f, 0.0f)) ||
                is_lava_at(environment_origin + Vec3(0.0f, std::max(0.1f, d.height - 0.1f), 0.0f));
            const float lava_damage = 4.0f * dt * definition.damage_received_multiplier * (1.0f - definition.damage_resistance);
            if (touching_lava && !definition.lava_resistant && !definition.survives_lava &&
                definition.can_receive_damage && lava_damage > 0.0f) {
                m.hp = std::max(0.0f, m.hp - lava_damage);
                m.health_regen_timer = 0.0f;
                m.hurt_timer = std::max(m.hurt_timer, 0.2f);
            }
        }

        float horiz = glm::length(Vec2(m.velocity.x, m.velocity.z));
        float target_norm = std::clamp(horiz / std::max(0.1f, spd), 0.0f, 1.0f);
        m.move_speed_norm += (target_norm - m.move_speed_norm) * std::min(1.0f, dt * 10.0f);
        const float previous_walk_phase = m.walk_phase;
        if (horiz > 0.05f) {
            m.walk_phase += dt * horiz * 2.8f;
        }
        if (definition.configured && !definition.sound_step.empty() && m.on_ground && dist_p < 18.0f &&
            std::floor(m.walk_phase / 3.1415926f) > std::floor(previous_walk_phase / 3.1415926f)) {
            audio.play_asset_file(definition.sound_step, 0.5f);
        }
        (void)elapsed_time;
    }
    for (size_t index = mobs_.size(); index > 0; --index) {
        MobEntity& dead = mobs_[index - 1];
        if (dead.hp > 0.0f) continue;
        const auto& definition = mob_definition(dead.type);
        if (definition.drops_configured) {
            for (const auto& drop : roll_mob_drops(dead.type)) drop_item(drop.item_id, drop.count, dead.position);
        } else {
            const int count = 1 + int(rand_float() * 2.0f);
            switch (dead.type) {
                case EntityModelType::PIG:
                    drop_item(item_ids::porkchop_raw, count, dead.position);
                    break;
                case EntityModelType::COW:
                    drop_item(item_ids::beef_raw, count, dead.position);
                    drop_item(item_ids::leather, 1, dead.position);
                    break;
                case EntityModelType::SHEEP:
                    drop_item(item_ids::mutton_raw, count, dead.position);
                    drop_item(item_ids::wool, 1 + int(rand_float() * 2.0f), dead.position);
                    break;
                case EntityModelType::SPIDER:
                    drop_item(item_ids::string, count, dead.position);
                    if (rand_float() < 0.5f) drop_item(item_ids::spider_eye, 1, dead.position);
                    break;
                case EntityModelType::SKELETON:
                    drop_item(item_ids::bone, count, dead.position);
                    drop_item(item_ids::arrow, 1 + int(rand_float() * 2.0f), dead.position);
                    break;
                default:
                    break;
            }
        }
        play_mob_sound(audio, definition.sound_death,
                       dead.type == EntityModelType::PIG ? SoundEffect::MobPigDeath : SoundEffect::MobDeath, 1.0f);
        audio.play(SoundEffect::ItemPickup, 0.85f);
        mobs_.erase(mobs_.begin() + static_cast<std::ptrdiff_t>(index - 1));
    }
    resolve_entity_collisions(world);

    // Update skeleton arrow projectiles
    for (auto it = projectiles_.begin(); it != projectiles_.end();) {
        it->life -= dt;
        it->velocity.y -= 9.8f * dt;
        it->position += it->velocity * dt;

        bool hit_world = voxel::is_collidable(world.get_block(
            int(std::floor(it->position.x)),
            int(std::floor(it->position.y)),
            int(std::floor(it->position.z))));

        bool hit_player = !creative_mode && player.hp > 0 &&
                          std::abs(it->position.x - player.position.x) < Player::RADIUS + 0.15f &&
                          std::abs(it->position.z - player.position.z) < Player::RADIUS + 0.15f &&
                          it->position.y >= player.position.y &&
                          it->position.y <= player.position.y + Player::HEIGHT;

        uint32_t hit_remote_id = 0;
        if (!hit_player && !creative_mode) {
            for (const auto& rp : remote_players) {
                if (rp.hp <= 0) continue;
                if (std::abs(it->position.x - rp.position.x) < Player::RADIUS + 0.15f &&
                    std::abs(it->position.z - rp.position.z) < Player::RADIUS + 0.15f &&
                    it->position.y >= rp.position.y &&
                    it->position.y <= rp.position.y + Player::HEIGHT) {
                    hit_remote_id = rp.id;
                    break;
                }
            }
        }

        if (hit_player) {
            Vec3 kb = glm::length(it->velocity) > 0.01f ? glm::normalize(it->velocity) : Vec3(0, 0, 1);
            if (difficulty > 0) player.take_damage(difficulty == 1 ? 1 : difficulty == 2 ? it->damage : it->damage + 2, kb, audio);
            it = projectiles_.erase(it);
        } else if (hit_remote_id != 0) {
            if (on_remote_player_damage && difficulty > 0) {
                Vec3 kb = glm::length(it->velocity) > 0.01f ? glm::normalize(it->velocity) : Vec3(0, 0, 1);
                const int dmg = difficulty == 1 ? 1 : difficulty == 2 ? it->damage : it->damage + 2;
                on_remote_player_damage(hit_remote_id, dmg, kb);
            }
            it = projectiles_.erase(it);
        } else if (hit_world || it->life <= 0.0f) {
            it = projectiles_.erase(it);
        } else {
            ++it;
        }
    }
}

void EntityManager::build_render_poses(const Player& player, float elapsed_time, bool include_player,
                                       std::vector<EntityPose>& out_poses,
                                       const std::vector<NetPlayerState>& remote_players) const {
    out_poses.clear();

    auto append_steve_pose = [&](const Vec3& pos, float yaw, float pitch, float body_yaw,
                                 float walk_phase, float move_norm, float arm_swing,
                                 bool sneaking, bool hurt, const Vec4& base_tint) {
        EntityPose sp;
        sp.type = EntityModelType::STEVE;
        float crouch_y = sneaking ? -0.14f : 0.0f;
        Mat4 w = glm::translate(Mat4(1.0f), pos + Vec3(0.0f, crouch_y, 0.0f));
        w = glm::rotate(w, body_yaw, Vec3(0.0f, 1.0f, 0.0f));
        sp.world = w;
        sp.tint = hurt ? Vec4(1.0f, 0.4f, 0.4f, 1.0f) : base_tint;

        const float swing = std::sin(walk_phase) * 0.72f * move_norm;
        const float idle_arm = std::cos(elapsed_time * 2.2f) * 0.04f;
        const float punch = std::sin(arm_swing * 3.1415926f) * 1.15f;

        sp.part_rotations[0] = {sneaking ? 0.35f : 0.0f, 0.0f, 0.0f};
        sp.part_rotations[1] = {pitch, std::remainder(yaw - body_yaw, 6.2831853f), 0.0f};
        sp.part_rotations[2] = {-swing + idle_arm + punch, 0.0f, 0.04f};
        sp.part_rotations[3] = {swing - idle_arm, 0.0f, -0.04f};
        sp.part_rotations[4] = {swing, 0.0f, 0.0f};
        sp.part_rotations[5] = {-swing, 0.0f, 0.0f};
        out_poses.push_back(sp);
    };

    if (include_player) {
        append_steve_pose(player.position, player.yaw, player.pitch, player.body_yaw,
                          player.walk_phase, player.move_speed_norm, player.arm_swing,
                          player.sneaking, player.hurt_timer > 0.25f, Vec4(1.0f));
    }

    for (const auto& rp : remote_players) {
        append_steve_pose(rp.position, rp.yaw, rp.pitch, rp.body_yaw,
                          rp.walk_phase, rp.move_speed_norm, rp.arm_swing,
                          rp.sneaking, rp.hurt, rp.tint);
    }

    for (const auto& m : mobs_) {
        EntityPose mp;
        mp.type = m.type;
        mp.tint = (m.hurt_timer > 0.0f) ? Vec4(1.0f, 0.35f, 0.35f, 1.0f) : m.tint;
        Mat4 w = glm::translate(Mat4(1.0f), m.position);
        w = glm::rotate(w, m.yaw, Vec3(0.0f, 1.0f, 0.0f));
        mp.world = w;

        const float leg_swing = std::sin(m.walk_phase) * 0.68f * m.move_speed_norm;
        const float head_bob = std::sin(elapsed_time * 1.8f + m.idle_time) * 0.05f;

        switch (m.type) {
            case EntityModelType::PIG:
            case EntityModelType::COW:
            case EntityModelType::SHEEP: {
                mp.part_rotations[1] = {head_bob, m.head_yaw, 0.0f};
                mp.part_rotations[2] = {leg_swing, 0.0f, 0.0f};
                mp.part_rotations[3] = {-leg_swing, 0.0f, 0.0f};
                mp.part_rotations[4] = {-leg_swing, 0.0f, 0.0f};
                mp.part_rotations[5] = {leg_swing, 0.0f, 0.0f};
                break;
            }
            case EntityModelType::SPIDER: {
                mp.part_rotations[1] = {head_bob, m.head_yaw, 0.0f};
                for (int i = 0; i < 4; ++i) {
                    float s = (i % 2 == 0) ? 1.0f : -1.0f;
                    float y_osc = std::sin(m.walk_phase * 1.3f + float(i) * 1.57f) * 0.35f * m.move_speed_norm;
                    float z_osc = std::abs(std::cos(m.walk_phase * 1.3f + float(i) * 1.57f)) * 0.25f * m.move_speed_norm;
                    mp.part_rotations[3 + i] = {0.0f, s * y_osc, z_osc};
                    mp.part_rotations[7 + i] = {0.0f, -s * y_osc, -z_osc};
                }
                break;
            }
            case EntityModelType::SKELETON: {
                float arm_bob = std::sin(elapsed_time * 2.5f + m.idle_time) * 0.08f;
                mp.part_rotations[1] = {head_bob, m.head_yaw, 0.0f};
                mp.part_rotations[2] = {arm_bob, 0.0f, 0.05f};
                mp.part_rotations[3] = {-arm_bob, 0.0f, -0.05f};
                mp.part_rotations[4] = {leg_swing, 0.0f, 0.0f};
                mp.part_rotations[5] = {-leg_swing, 0.0f, 0.0f};
                break;
            }
            default:
                break;
        }
        out_poses.push_back(mp);
    }
}

} // namespace vox
