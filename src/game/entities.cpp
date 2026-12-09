#include "entities.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace vox {
namespace {

struct MobDims {
    float radius;
    float height;
    float walk_speed;
};

MobDims mob_dims(EntityModelType t) {
    switch (t) {
        case EntityModelType::PIG:      return {0.45f, 0.90f, 1.8f};
        case EntityModelType::COW:      return {0.45f, 1.40f, 1.6f};
        case EntityModelType::SHEEP:    return {0.45f, 1.30f, 1.7f};
        case EntityModelType::SPIDER:   return {0.65f, 0.85f, 2.6f};
        case EntityModelType::SKELETON: return {0.30f, 1.85f, 2.1f};
        default:                        return {0.30f, 1.80f, 4.3f};
    }
}

} // namespace

float EntityManager::rand_float() {
    rng_state_ ^= rng_state_ << 13;
    rng_state_ ^= rng_state_ >> 17;
    rng_state_ ^= rng_state_ << 5;
    return float(rng_state_ & 0x00FFFFFFu) / float(0x01000000u);
}

void EntityManager::clear() {
    mobs_.clear();
    night_spawn_timer_ = 0.0f;
}

void EntityManager::spawn_mob_near(EntityModelType type, const Vec3& center, const WorldManager& world,
                                   float min_dist, float max_dist) {
    const Vec4 sheep_tints[4] = {
        {1.0f, 1.0f, 1.0f, 1.0f},
        {0.92f, 0.90f, 0.86f, 1.0f},
        {0.82f, 0.82f, 0.85f, 1.0f},
        {0.95f, 0.85f, 0.88f, 1.0f}
    };

    float angle = rand_float() * 6.2831853f;
    float dist = min_dist + rand_float() * (max_dist - min_dist);
    int wx = int(std::floor(center.x + std::cos(angle) * dist));
    int wz = int(std::floor(center.z + std::sin(angle) * dist));

    int start_y = std::clamp(int(std::floor(center.y)) + 20, 2, 240);
    int ground_y = -1;
    for (int y = start_y; y >= 1; --y) {
        voxel::Block b = world.get_block(wx, y, wz);
        voxel::Block above = world.get_block(wx, y + 1, wz);
        voxel::Block above2 = world.get_block(wx, y + 2, wz);
        if (voxel::is_collidable(b) && !voxel::is_collidable(above) && !voxel::is_collidable(above2) && !voxel::is_fluid(above)) {
            ground_y = y + 1;
            break;
        }
    }
    if (ground_y < 0) ground_y = int(std::ceil(center.y)) + 1;

    MobEntity m;
    m.type = type;
    m.position = Vec3(float(wx) + 0.5f, float(ground_y) + 0.05f, float(wz) + 0.5f);
    m.yaw = rand_float() * 6.2831853f;
    m.target_yaw = m.yaw;
    m.ai_timer = 0.5f + rand_float() * 3.0f;
    m.moving = (rand_float() > 0.35f);
    m.idle_time = rand_float() * 10.0f;
    if (m.type == EntityModelType::SHEEP) {
        m.tint = sheep_tints[rng_state_ % 4];
    }
    mobs_.push_back(m);
}

void EntityManager::spawn_initial_mobs(const Vec3& center, const WorldManager& world, uint32_t seed, bool is_night) {
    mobs_.clear();
    night_spawn_timer_ = 0.0f;
    rng_state_ = seed ^ 0x9E3779B9u;
    if (rng_state_ == 0) rng_state_ = 1337u;

    const EntityModelType passive_types[3] = {
        EntityModelType::PIG,
        EntityModelType::COW,
        EntityModelType::SHEEP
    };
    for (int t = 0; t < 3; ++t) {
        for (int k = 0; k < 3; ++k) {
            spawn_mob_near(passive_types[t], center, world, 7.0f, 26.0f);
        }
    }

    if (is_night) {
        for (int k = 0; k < 3; ++k) {
            spawn_mob_near(EntityModelType::SPIDER, center, world, 10.0f, 28.0f);
            spawn_mob_near(EntityModelType::SKELETON, center, world, 10.0f, 28.0f);
        }
    }
}

bool EntityManager::collides_at(const Vec3& feet, float radius, float height, const WorldManager& world) const {
    constexpr float EPS = 1e-4f;
    const int min_x = int(std::floor(feet.x - radius + EPS));
    const int max_x = int(std::floor(feet.x + radius - EPS));
    const int min_y = int(std::floor(feet.y + EPS));
    const int max_y = int(std::floor(feet.y + height - EPS));
    const int min_z = int(std::floor(feet.z - radius + EPS));
    const int max_z = int(std::floor(feet.z + radius - EPS));
    return world.collides_aabb(min_x, max_x, min_y, max_y, min_z, max_z);
}

void EntityManager::move_mob(MobEntity& m, float dt, float radius, float height, const WorldManager& world) {
    constexpr float EPS = 1e-4f;
    bool hit_wall = false;

    if (std::abs(m.velocity.x) > 1e-5f) {
        Vec3 next = m.position;
        next.x += m.velocity.x * dt;
        if (collides_at(next, radius, height, world)) {
            hit_wall = true;
            m.velocity.x = 0.0f;
        } else {
            m.position.x = next.x;
        }
    }
    if (std::abs(m.velocity.z) > 1e-5f) {
        Vec3 next = m.position;
        next.z += m.velocity.z * dt;
        if (collides_at(next, radius, height, world)) {
            hit_wall = true;
            m.velocity.z = 0.0f;
        } else {
            m.position.z = next.z;
        }
    }

    // Auto-jump 1-block ledge when hitting a wall on ground
    if (hit_wall && m.on_ground) {
        m.velocity.y = 7.2f;
        m.on_ground = false;
    }

    Vec3 next = m.position;
    next.y += m.velocity.y * dt;
    if (collides_at(next, radius, height, world)) {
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
        m.on_ground = collides_at(m.position - Vec3(0.0f, 0.01f, 0.0f), radius, height, world);
    }
}

void EntityManager::update(float dt, float elapsed_time, const Vec3& player_pos, const WorldManager& world, bool is_night) {
    auto is_hostile = [](EntityModelType t) {
        return t == EntityModelType::SPIDER || t == EntityModelType::SKELETON;
    };

    if (!is_night) {
        mobs_.erase(std::remove_if(mobs_.begin(), mobs_.end(), [&](const MobEntity& m) {
            return is_hostile(m.type);
        }), mobs_.end());
    } else {
        int hostile_count = 0;
        for (const auto& m : mobs_) {
            if (is_hostile(m.type)) ++hostile_count;
        }
        night_spawn_timer_ -= dt;
        if (hostile_count < 6 && night_spawn_timer_ <= 0.0f) {
            night_spawn_timer_ = 1.5f;
            EntityModelType ht = (rand_float() < 0.5f) ? EntityModelType::SPIDER : EntityModelType::SKELETON;
            spawn_mob_near(ht, player_pos, world, 12.0f, 30.0f);
        }
    }

    for (auto& m : mobs_) {
        const MobDims d = mob_dims(m.type);
        m.ai_timer -= dt;
        if (m.ai_timer <= 0.0f) {
            m.ai_timer = 1.5f + rand_float() * 3.5f;
            m.moving = (rand_float() > 0.3f);
            m.target_yaw = m.yaw + (rand_float() - 0.5f) * 2.8f;
        }

        // Smoothly turn toward target_yaw
        float diff = std::remainder(m.target_yaw - m.yaw, 6.2831853f);
        m.yaw += diff * std::min(1.0f, dt * 4.5f);

        // Look slightly toward player if nearby
        Vec3 to_player = player_pos - m.position;
        float dist_p = glm::length(to_player);
        if (dist_p < 10.0f && dist_p > 0.5f) {
            float look_yaw = std::atan2(-to_player.x, -to_player.z);
            float hdiff = std::remainder(look_yaw - m.yaw, 6.2831853f);
            m.head_yaw = std::clamp(hdiff, -0.8f, 0.8f);
        } else {
            m.head_yaw *= std::max(0.0f, 1.0f - dt * 3.0f);
        }

        if (m.moving) {
            Vec3 fwd(-std::sin(m.yaw), 0.0f, -std::cos(m.yaw));
            m.velocity.x = fwd.x * d.walk_speed;
            m.velocity.z = fwd.z * d.walk_speed;
        } else {
            m.velocity.x *= std::max(0.0f, 1.0f - dt * 10.0f);
            m.velocity.z *= std::max(0.0f, 1.0f - dt * 10.0f);
        }

        if (world.is_water_at(m.position + Vec3(0.0f, 0.4f, 0.0f))) {
            m.velocity.y += (2.5f - m.velocity.y) * std::min(1.0f, dt * 5.0f);
        } else {
            m.velocity.y -= 24.0f * dt;
            m.velocity.y = std::max(m.velocity.y, -40.0f);
        }

        move_mob(m, dt, d.radius, d.height, world);

        float horiz = glm::length(Vec2(m.velocity.x, m.velocity.z));
        float target_norm = std::clamp(horiz / std::max(0.1f, d.walk_speed), 0.0f, 1.0f);
        m.move_speed_norm += (target_norm - m.move_speed_norm) * std::min(1.0f, dt * 10.0f);
        if (horiz > 0.05f) {
            m.walk_phase += dt * horiz * 2.8f;
        }
        (void)elapsed_time;
    }
}

void EntityManager::build_render_poses(const Player& player, float elapsed_time, bool include_player,
                                       std::vector<EntityPose>& out_poses) const {
    out_poses.clear();

    if (include_player) {
        EntityPose sp;
        sp.type = EntityModelType::STEVE;
        float crouch_y = player.sneaking ? -0.14f : 0.0f;
        Mat4 w = glm::translate(Mat4(1.0f), player.position + Vec3(0.0f, crouch_y, 0.0f));
        w = glm::rotate(w, player.body_yaw, Vec3(0.0f, 1.0f, 0.0f));
        sp.world = w;

        const float swing = std::sin(player.walk_phase) * 0.72f * player.move_speed_norm;
        const float idle_arm = std::cos(elapsed_time * 2.2f) * 0.04f;
        const float punch = std::sin(player.arm_swing * 3.1415926f) * 1.15f;

        // 0: body, 1: head, 2: right_arm, 3: left_arm, 4: right_leg, 5: left_leg
        sp.part_rotations[0] = {player.sneaking ? 0.35f : 0.0f, 0.0f, 0.0f};
        sp.part_rotations[1] = {player.pitch, std::remainder(player.yaw - player.body_yaw, 6.2831853f), 0.0f};
        sp.part_rotations[2] = {-swing + idle_arm + punch, 0.0f, 0.04f};
        sp.part_rotations[3] = {swing - idle_arm, 0.0f, -0.04f};
        sp.part_rotations[4] = {swing, 0.0f, 0.0f};
        sp.part_rotations[5] = {-swing, 0.0f, 0.0f};
        out_poses.push_back(sp);
    }

    for (const auto& m : mobs_) {
        EntityPose mp;
        mp.type = m.type;
        mp.tint = m.tint;
        Mat4 w = glm::translate(Mat4(1.0f), m.position);
        w = glm::rotate(w, m.yaw, Vec3(0.0f, 1.0f, 0.0f));
        mp.world = w;

        const float leg_swing = std::sin(m.walk_phase) * 0.68f * m.move_speed_norm;
        const float head_bob = std::sin(elapsed_time * 1.8f + m.idle_time) * 0.05f;

        switch (m.type) {
            case EntityModelType::PIG:
            case EntityModelType::COW:
            case EntityModelType::SHEEP: {
                // 0: body, 1: head, 2: leg_rf, 3: leg_lf, 4: leg_rb, 5: leg_lb
                mp.part_rotations[1] = {head_bob, m.head_yaw, 0.0f};
                mp.part_rotations[2] = {leg_swing, 0.0f, 0.0f};
                mp.part_rotations[3] = {-leg_swing, 0.0f, 0.0f};
                mp.part_rotations[4] = {-leg_swing, 0.0f, 0.0f};
                mp.part_rotations[5] = {leg_swing, 0.0f, 0.0f};
                break;
            }
            case EntityModelType::SPIDER: {
                // 0: body, 1: head, 2: abdomen, 3..6: leg_r0..r3, 7..10: leg_l0..l3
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
                // 0: body, 1: head, 2: right_arm, 3: left_arm, 4: right_leg, 5: left_leg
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
