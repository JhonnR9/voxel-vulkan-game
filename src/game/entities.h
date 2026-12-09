#pragma once

#include "../core/types.h"
#include "../world/world_manager.h"
#include "entity_model.h"
#include "player.h"
#include <array>
#include <cstdint>
#include <vector>

namespace vox {

struct EntityPose {
    EntityModelType type = EntityModelType::STEVE;
    Mat4 world{1.0f};
    std::array<Vec3, 12> part_rotations{};
    Vec4 tint{1.0f};
};

struct MobEntity {
    EntityModelType type = EntityModelType::PIG;
    Vec3 position{0.0f};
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
};

class EntityManager {
public:
    void clear();
    void spawn_initial_mobs(const Vec3& center, const WorldManager& world, uint32_t seed, bool is_night);
    void update(float dt, float elapsed_time, const Vec3& player_pos, const WorldManager& world, bool is_night);
    void build_render_poses(const Player& player, float elapsed_time, bool include_player,
                            std::vector<EntityPose>& out_poses) const;

    size_t mob_count() const { return mobs_.size(); }

private:
    std::vector<MobEntity> mobs_;
    uint32_t rng_state_ = 123456789u;
    float night_spawn_timer_ = 0.0f;

    float rand_float();
    void spawn_mob_near(EntityModelType type, const Vec3& center, const WorldManager& world, float min_dist, float max_dist);
    bool collides_at(const Vec3& feet, float radius, float height, const WorldManager& world) const;
    void move_mob(MobEntity& m, float dt, float radius, float height, const WorldManager& world);
};

} // namespace vox
