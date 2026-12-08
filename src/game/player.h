#pragma once

#include "../core/types.h"
#include "../world/world_manager.h"
#include "audio.h"
#include "inventory.h"

namespace vox {

enum class PlayerMode {
    WALK,
    FLY,
    NOCLIP
};

struct PlayerInput {
    bool forward = false;
    bool backward = false;
    bool left = false;
    bool right = false;
    bool jump_pressed = false;
    bool jump_held = false;
    bool sprint = false;
    bool ascend = false;
    bool descend = false;
    bool toggle_noclip = false;
    bool break_block = false;
    bool place_block = false;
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
    bool on_ground = false;
    float underwater_amount = 0.0f;
    RaycastHit target_hit{};

    static constexpr float RADIUS = 0.3f;
    static constexpr float HEIGHT = 1.8f;
    static constexpr float EYE_HEIGHT = 1.62f;
    static constexpr float REACH = 8.0f;

    Vec3 eye_position() const { return position + Vec3(0.0f, EYE_HEIGHT, 0.0f); }
    Vec3 forward_dir() const;
    Mat4 view_matrix() const;

    void update(float dt, const PlayerInput& input, WorldManager& world, Inventory& inv, AudioSystem& audio);

private:
    float double_tap_timer_ = 0.0f;
    float footstep_timer_ = 0.0f;
    bool was_underwater_ = false;

    void move_and_collide(float dt, const WorldManager& world);
    bool collides_at(const Vec3& feet_pos, const WorldManager& world) const;
    bool overlaps_player(const IVec3& block_pos) const;
};

} // namespace vox
