#pragma once

#include "../core/types.h"
#include "../net/lan_net.h"
#include "../world/world_manager.h"
#include "../world/world_save.h"
#include "audio.h"
#include "entity_model.h"
#include "inventory.h"
#include "player.h"
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace vox {

struct EntityPose {
    EntityModelType type = EntityModelType::STEVE;
    Mat4 world{1.0f};
    std::array<Vec3, 12> part_rotations{};
    Vec4 tint{1.0f};
};

struct MobEntity {
    uint32_t id = 0;
    EntityModelType type = EntityModelType::PIG;
    Vec3 position{0.0f};
    Vec3 target_position{0.0f};
    Vec3 velocity{0.0f};
    float yaw = 0.0f;
    float target_yaw = 0.0f;
    float head_yaw = 0.0f;
    float walk_phase = 0.0f;
    float move_speed_norm = 0.0f;
    float ai_timer = 0.0f;
    float idle_time = 0.0f;
    bool moving = false;
    bool on_ground = false;
    Vec4 tint{1.0f};

    float hp = 10.0f;
    float max_hp = 10.0f;
    float health_regen_timer = 0.0f;
    float submerged_seconds = 0.0f;
    float airless_seconds = 0.0f;
    float fall_start_y = 0.0f;
    bool was_falling = false;
    float age_seconds = 0.0f;
    float hurt_timer = 0.0f;
    float attack_cooldown = 0.0f;
    float attack_windup_remaining = 0.0f;
    uint32_t pending_attack_target_remote_id = 0;
    bool attack_pending = false;
    float panic_timer = 0.0f;
    float sound_timer = 4.0f;
    float love_timer = 0.0f;
    float breed_cooldown = 0.0f;
    uint32_t remembered_target_remote_id = 0;
    Vec3 remembered_target_position{0.0f};
    float target_memory_remaining = 0.0f;
    bool has_remembered_target = false;
    std::string active_behavior_type;
    std::string exhausted_behavior_type;
    float active_behavior_elapsed = 0.0f;
};

struct Projectile {
    Vec3 position{0.0f};
    Vec3 velocity{0.0f};
    float life = 3.5f;
    int damage = 3;
};

struct DroppedItem { uint16_t item_id=0; int count=1; Vec3 position{0.0f}; Vec3 velocity{0.0f}; };

struct MobRuntimeDrop {
    uint16_t item_id = 0;
    uint16_t min_count = 1;
    uint16_t max_count = 1;
    float chance = 1.0f;
};

struct MobRuntimeCondition {
    std::string operation = "AND";
    std::string type;
    float value = 0.0f;
    std::vector<MobRuntimeCondition> rules;
};

struct MobRuntimeBehavior {
    std::string type;
    int priority = 0;
    float speed = 1.0f;
    float activation_distance = 0.0f;
    float interrupt_distance = 0.0f;
    float max_duration = 0.0f;
    MobRuntimeCondition conditions;
};

struct MobRuntimeDefinition {
    bool configured = false;
    bool enabled = true;
    bool natural_spawn_enabled = true;
    float spawn_chance = 1.0f;
    uint16_t spawn_group_min = 1;
    uint16_t spawn_group_max = 4;
    uint16_t spawn_population_limit = 16;
    float spawn_attempt_interval = 10.0f;
    float spawn_min_player_distance = 24.0f;
    float spawn_max_player_distance = 96.0f;
    int spawn_min_altitude = 0;
    int spawn_max_altitude = 255;
    bool spawn_allow_caves = false;
    bool spawn_surface = true;
    bool spawn_solid_required = true;
    bool spawn_free_space_above = true;
    bool spawn_allow_water = false;
    bool spawn_allow_lava = false;
    std::vector<uint16_t> spawn_biome_ids;
    std::vector<std::string> spawn_biome_names;
    std::vector<uint16_t> spawn_allowed_blocks;
    std::vector<uint16_t> spawn_forbidden_blocks;
    std::vector<std::string> spawn_times;
    bool spawn_times_configured = false;
    float radius = 0.30f;
    float height = 1.80f;
    Vec3 hitbox_offset{0.0f};
    float walk_speed = 4.3f;
    float run_speed = 4.3f;
    float chase_speed = 4.3f;
    float jump_force = 7.2f;
    float rotation_speed_degrees = 0.0f;
    float acceleration = 0.0f;
    float deceleration = 0.0f;
    bool has_rotation_speed = false;
    bool has_acceleration = false;
    bool has_deceleration = false;
    bool can_walk = true;
    bool can_run = true;
    bool can_jump = false;
    bool can_swim = false;
    bool can_float = false;
    float gravity_multiplier = 1.0f;
    float push_resistance = 0.0f;
    bool pushable = true;
    bool block_collision = true;
    bool entity_collision = true;
    float step_height = 0.5f;
    bool has_step_height = false;
    float max_health = 20.0f;
    float initial_health = 20.0f;
    float health_regeneration = 0.0f;
    float health_regeneration_interval = 1.0f;
    bool persistent = true;
    bool despawn_enabled = true;
    float despawn_distance = 96.0f;
    float max_lifetime_seconds = 0.0f;
    bool save_health = true;
    bool save_ai_state = true;
    bool can_attack = true;
    bool can_receive_damage = true;
    float base_damage = 3.0f;
    float attack_range = 1.85f;
    float attack_interval = 1.1f;
    float attack_windup = 0.0f;
    float attack_recovery = 0.0f;
    float attack_chance = 1.0f;
    float target_detection_range = 22.0f;
    float vision_radius = 256.0f;
    float field_of_view_degrees = 360.0f;
    float aggression_distance = 256.0f;
    float target_memory_seconds = 0.0f;
    bool requires_line_of_sight = false;
    bool detect_players = true;
    bool ai_behaviors_configured = false;
    std::vector<MobRuntimeBehavior> ai_behaviors;
    bool feedable = false;
    bool breedable = false;
    bool reproduction_enabled = false;
    float breeding_cooldown_seconds = 300.0f;
    uint16_t offspring_min = 1;
    uint16_t offspring_max = 1;
    std::vector<uint16_t> breeding_item_ids;
    std::vector<uint16_t> favorite_food_ids;
    float damage_received_multiplier = 1.0f;
    float damage_resistance = 0.0f;
    float knockback_resistance = 0.0f;
    bool breathes_air = true;
    bool breathes_water = false;
    float max_submerged_seconds = 15.0f;
    float max_air_seconds = 15.0f;
    float drowning_damage = 2.0f;
    bool survives_water = false;
    bool lava_resistant = false;
    bool survives_lava = false;
    float fall_damage_multiplier = 1.0f;
    uint16_t experience_reward = 0;
    std::string sound_ambient;
    float sound_ambient_volume = 0.55f;
    float sound_ambient_distance = 18.0f;
    float sound_ambient_interval_min = 7.0f;
    float sound_ambient_interval_max = 17.0f;
    float sound_ambient_chance = 1.0f;
    std::string sound_step;
    std::string sound_hurt;
    std::string sound_attack;
    std::string sound_death;
    std::string sound_interaction;
    bool drops_configured = false;
    std::vector<MobRuntimeDrop> drops;
};

class EntityManager {
public:
    bool load_mob_definitions(const std::string& assets_dir, std::vector<std::string>& warnings, std::string& out_error);
    const MobRuntimeDefinition& mob_definition(EntityModelType type) const;
    void clear();
    void spawn_initial_mobs(const Vec3& center, const WorldManager& world, uint32_t seed, bool is_night);
    std::vector<SavedEntity> export_saved(const Vec3& center, float max_radius = 96.0f) const;
    void import_saved(const std::vector<SavedEntity>& saved, const WorldManager& world, uint32_t seed);
    void update(float dt, float elapsed_time, Player& player, const WorldManager& world,
                AudioSystem& audio, Inventory& inventory, bool is_night, bool creative_mode, int difficulty = 2,
                const std::vector<NetPlayerState>& remote_players = {},
                const std::function<void(uint32_t, int, const Vec3&)>& on_remote_player_damage = {});
    void drop_item(uint16_t id, int count, const Vec3& pos, const Vec3& impulse = Vec3(0.0f));
    bool feed_animal_ray(const Vec3& origin, const Vec3& direction, float range, Inventory& inventory, AudioSystem& audio);
    const std::vector<DroppedItem>& dropped_items() const { return dropped_items_; }
    void update_client_interpolation(float dt);
    bool attack_mob_ray(const Vec3& ray_origin, const Vec3& ray_dir, float max_dist, float damage,
                        Inventory& inv, AudioSystem& audio, std::string& out_msg, uint16_t& out_experience);
    bool raycast_mob(const Vec3& ray_origin, const Vec3& ray_dir, float max_dist, uint32_t& out_mob_id) const;
    bool apply_remote_attack(uint32_t mob_id, const Vec3& ray_dir, float damage,
                             NetAttackMobResult& out_res, AudioSystem& audio);
    std::vector<NetMobState> export_net_mobs() const;
    std::vector<NetProjectileState> export_net_projectiles() const;
    void apply_net_snapshot(const std::vector<NetMobState>& mobs, const std::vector<NetProjectileState>& projs);
    void build_render_poses(const Player& player, float elapsed_time, bool include_player,
                            std::vector<EntityPose>& out_poses,
                            const std::vector<NetPlayerState>& remote_players = {}) const;

    size_t mob_count() const { return mobs_.size(); }
    void kill_all() { mobs_.clear(); projectiles_.clear(); }

private:
    std::vector<MobEntity> mobs_;
    std::vector<Projectile> projectiles_;
    std::vector<DroppedItem> dropped_items_;
    uint32_t next_mob_id_ = 1;
    uint32_t rng_state_ = 123456789u;
    float passive_spawn_timer_ = 0.0f;
    float night_spawn_timer_ = 0.0f;
    std::array<float, size_t(EntityModelType::COUNT)> configured_spawn_timers_{};
    std::unordered_map<uint64_t, float> region_cooldowns_;
    std::array<MobRuntimeDefinition, size_t(EntityModelType::COUNT)> mob_definitions_{};

    bool mob_enabled(EntityModelType type) const;
    bool natural_spawn_enabled(EntityModelType type) const;
    std::vector<NetMobDrop> roll_mob_drops(EntityModelType type);

    static constexpr int MAX_PASSIVE_MOBS = 18;
    static constexpr int MAX_HOSTILE_MOBS = 12;
    static constexpr float DESPAWN_RADIUS = 96.0f;

    float rand_float();
    static uint64_t region_key(int wx, int wz);
    bool find_spawn_pos(const Vec3& center, const WorldManager& world, float min_dist, float max_dist, Vec3& out_pos,
                        const MobRuntimeDefinition* spawn_rules = nullptr);
    bool spawn_mob_at(EntityModelType type, const Vec3& pos, const WorldManager& world);
    void spawn_mob_near(EntityModelType type, const Vec3& center, const WorldManager& world, float min_dist, float max_dist);
    bool collides_at(const Vec3& feet, float radius, float height, const WorldManager& world, const Vec3& offset) const;
    void move_mob(MobEntity& m, float dt, float radius, float height, const Vec3& offset, const WorldManager& world);
    void resolve_entity_collisions(const WorldManager& world);
};

} // namespace vox
