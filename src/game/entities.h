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
    float hurt_timer = 0.0f;
    float attack_cooldown = 0.0f;
    float panic_timer = 0.0f;
    float sound_timer = 4.0f;
    float love_timer = 0.0f;
    float breed_cooldown = 0.0f;
};

struct Projectile {
    Vec3 position{0.0f};
    Vec3 velocity{0.0f};
    float life = 3.5f;
    int damage = 3;
};

struct DroppedItem { uint16_t item_id=0; int count=1; Vec3 position{0.0f}; Vec3 velocity{0.0f}; };

class EntityManager {
public:
    void clear();
    void spawn_initial_mobs(const Vec3& center, const WorldManager& world, uint32_t seed, bool is_night);
    std::vector<SavedEntity> export_saved(const Vec3& center, float max_radius = 96.0f) const;
    void import_saved(const std::vector<SavedEntity>& saved, const WorldManager& world, uint32_t seed);
    void update(float dt, float elapsed_time, Player& player, const WorldManager& world,
                AudioSystem& audio, Inventory& inventory, bool is_night, bool creative_mode, int difficulty = 2,
                const std::vector<NetPlayerState>& remote_players = {},
                const std::function<void(uint32_t, int, const Vec3&)>& on_remote_player_damage = {});
    void drop_item(uint16_t id, int count, const Vec3& pos, const Vec3& impulse = Vec3(0.0f));
    bool feed_animal_ray(const Vec3& origin, const Vec3& direction, float range, Inventory& inventory);
    const std::vector<DroppedItem>& dropped_items() const { return dropped_items_; }
    void update_client_interpolation(float dt);
    bool attack_mob_ray(const Vec3& ray_origin, const Vec3& ray_dir, float max_dist, float damage,
                        Inventory& inv, AudioSystem& audio, std::string& out_msg);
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
    std::unordered_map<uint64_t, float> region_cooldowns_;

    static constexpr int MAX_PASSIVE_MOBS = 18;
    static constexpr int MAX_HOSTILE_MOBS = 12;
    static constexpr float DESPAWN_RADIUS = 96.0f;

    float rand_float();
    static uint64_t region_key(int wx, int wz);
    bool find_spawn_pos(const Vec3& center, const WorldManager& world, float min_dist, float max_dist, Vec3& out_pos);
    bool spawn_mob_at(EntityModelType type, const Vec3& pos, const WorldManager& world);
    void spawn_mob_near(EntityModelType type, const Vec3& center, const WorldManager& world, float min_dist, float max_dist);
    bool collides_at(const Vec3& feet, float radius, float height, const WorldManager& world) const;
    void move_mob(MobEntity& m, float dt, float radius, float height, const WorldManager& world);
};

} // namespace vox
