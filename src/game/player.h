#pragma once

#include "../core/types.h"
#include "../world/world_manager.h"
#include "audio.h"
#include "inventory.h"
#include <string>

namespace vox {

enum class PlayerMode {
    WALK,
    FLY,
    NOCLIP
};

enum class CameraMode {
    FIRST_PERSON,
    THIRD_PERSON_BACK,
    THIRD_PERSON_FRONT
};

struct PlayerInput {
    bool forward = false;
    bool forward_pressed = false;
    bool backward = false;
    bool left = false;
    bool right = false;
    bool jump_pressed = false;
    bool jump_held = false;
    bool sprint = false;
    bool sneak = false;
    bool toggle_noclip = false;
    bool break_block = false;
    bool break_held = false;
    bool place_block = false;
    bool creative_mode = true;
    float mouse_dx = 0.0f;
    float mouse_dy = 0.0f;
};

class Player {
public:
    Vec3 position{0.0f, 50.0f, 0.0f}; // feet position
    Vec3 velocity{0.0f};
    float yaw = 0.0f;   // radians
    float pitch = 0.0f; // radians
    PlayerMode mode = PlayerMode::WALK;
    CameraMode camera_mode = CameraMode::FIRST_PERSON;
    bool on_ground = false;
    bool sneaking = false;
    float underwater_amount = 0.0f;
    float walk_phase = 0.0f;
    float move_speed_norm = 0.0f;
    float walk_speed = 4.317f;
    float run_speed = 5.83f;
    float fly_speed = 10.9f;
    float jump_force = 8.9f;
    float gravity = 28.0f;
    float arm_swing = 0.0f;
    float body_yaw = 0.0f;
    RaycastHit target_hit{};

    // Survival state
    int hp = 20;
    int max_hp = 20;
    float hurt_timer = 0.0f;
    float hurt_flash = 0.0f;
    float break_progress = 0.0f;
    IVec3 breaking_pos{0, -999, 0};
    std::string status_msg;
    float status_msg_timer = 0.0f;

    static constexpr float RADIUS = 0.3f;
    static constexpr float HEIGHT = 1.8f;
    static constexpr float EYE_HEIGHT = 1.62f;
    static constexpr float REACH = 8.0f;

    Vec3 eye_position() const { return position + Vec3(0.0f, EYE_HEIGHT - (sneaking ? 0.25f : 0.0f), 0.0f); }
    Vec3 forward_dir() const;
    Mat4 view_matrix() const;
    void cycle_camera_mode();
    Vec3 camera_position(const WorldManager& world) const;
    Mat4 camera_view_matrix(const WorldManager& world) const;

    void take_damage(int dmg, const Vec3& knockback_dir, AudioSystem& audio);
    void heal(int amount);
    void respawn(const Vec3& spawn_pos, AudioSystem& audio);
    void set_status(const std::string& msg, float duration = 2.2f);

    void update(float dt, const PlayerInput& input, WorldManager& world, Inventory& inv, AudioSystem& audio);

private:
    float double_tap_timer_ = 0.0f;
    float sprint_tap_timer_ = 0.0f;
    bool sprinting_ = false;
    float footstep_timer_ = 0.0f;
    bool was_underwater_ = false;
    float dig_sound_timer_ = 0.0f;
    float fall_start_y_ = 0.0f;
    bool was_falling_ = false;
    uint32_t rng_ = 0x9E3779B9u;

    void move_and_collide(float dt, const WorldManager& world);
    bool collides_at(const Vec3& feet_pos, const WorldManager& world) const;
    bool overlaps_player(const IVec3& block_pos) const;
};

} // namespace vox
