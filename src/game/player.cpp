#include "player.h"
#include <algorithm>
#include <cmath>

namespace vox {

Vec3 Player::forward_dir() const {
    float cp = std::cos(pitch);
    return glm::normalize(Vec3(
        -std::sin(yaw) * cp,
        std::sin(pitch),
        -std::cos(yaw) * cp));
}

Mat4 Player::view_matrix() const {
    Vec3 eye = eye_position();
    return glm::lookAt(eye, eye + forward_dir(), Vec3(0.0f, 1.0f, 0.0f));
}

void Player::cycle_camera_mode() {
    switch (camera_mode) {
        case CameraMode::FIRST_PERSON: camera_mode = CameraMode::THIRD_PERSON_BACK; break;
        case CameraMode::THIRD_PERSON_BACK: camera_mode = CameraMode::THIRD_PERSON_FRONT; break;
        case CameraMode::THIRD_PERSON_FRONT: camera_mode = CameraMode::FIRST_PERSON; break;
    }
}

Vec3 Player::camera_position(const WorldManager& world) const {
    Vec3 eye = eye_position();
    if (camera_mode == CameraMode::FIRST_PERSON) return eye;
    constexpr float CAM_DIST = 4.0f;
    Vec3 dir = (camera_mode == CameraMode::THIRD_PERSON_BACK) ? -forward_dir() : forward_dir();
    RaycastHit hit = world.raycast(eye, dir, CAM_DIST);
    float dist = CAM_DIST;
    if (hit.hit) {
        dist = std::max(0.35f, hit.distance - 0.25f);
    }
    return eye + dir * dist;
}

Mat4 Player::camera_view_matrix(const WorldManager& world) const {
    Vec3 eye = eye_position();
    if (camera_mode == CameraMode::FIRST_PERSON) {
        return glm::lookAt(eye, eye + forward_dir(), Vec3(0.0f, 1.0f, 0.0f));
    }
    Vec3 cam = camera_position(world);
    return glm::lookAt(cam, eye, Vec3(0.0f, 1.0f, 0.0f));
}

bool Player::collides_at(const Vec3& feet, const WorldManager& world) const {
    constexpr float EPS = 1e-4f;
    const int min_x = int(std::floor(feet.x - RADIUS + EPS));
    const int max_x = int(std::floor(feet.x + RADIUS - EPS));
    const int min_y = int(std::floor(feet.y + EPS));
    const int max_y = int(std::floor(feet.y + HEIGHT - EPS));
    const int min_z = int(std::floor(feet.z - RADIUS + EPS));
    const int max_z = int(std::floor(feet.z + RADIUS - EPS));
    return world.collides_aabb(min_x, max_x, min_y, max_y, min_z, max_z);
}

bool Player::overlaps_player(const IVec3& bp) const {
    float p_min_x = position.x - RADIUS, p_max_x = position.x + RADIUS;
    float p_min_y = position.y, p_max_y = position.y + HEIGHT;
    float p_min_z = position.z - RADIUS, p_max_z = position.z + RADIUS;
    return (p_max_x > bp.x && p_min_x < bp.x + 1.0f) &&
           (p_max_y > bp.y && p_min_y < bp.y + 1.0f) &&
           (p_max_z > bp.z && p_min_z < bp.z + 1.0f);
}

void Player::move_and_collide(float dt, const WorldManager& world) {
    if (mode == PlayerMode::NOCLIP) {
        position += velocity * dt;
        on_ground = false;
        return;
    }

    constexpr float EPS = 1e-4f;

    // 1. X axis
    {
        float dx = velocity.x * dt;
        if (std::abs(dx) >= 1e-7f) {
            Vec3 next = position;
            next.x += dx;
            if (collides_at(next, world)) {
                if (dx > 0.0f) {
                    int bx = int(std::floor(next.x + RADIUS - EPS));
                    position.x = float(bx) - RADIUS;
                } else {
                    int bx = int(std::floor(next.x - RADIUS + EPS));
                    position.x = float(bx + 1) + RADIUS;
                }
                velocity.x = 0.0f;
            } else {
                position.x = next.x;
            }
        }
    }

    // 2. Z axis
    {
        float dz = velocity.z * dt;
        if (std::abs(dz) >= 1e-7f) {
            Vec3 next = position;
            next.z += dz;
            if (collides_at(next, world)) {
                if (dz > 0.0f) {
                    int bz = int(std::floor(next.z + RADIUS - EPS));
                    position.z = float(bz) - RADIUS;
                } else {
                    int bz = int(std::floor(next.z - RADIUS + EPS));
                    position.z = float(bz + 1) + RADIUS;
                }
                velocity.z = 0.0f;
            } else {
                position.z = next.z;
            }
        }
    }

    // 3. Y axis
    {
        float dy = velocity.y * dt;
        if (std::abs(dy) >= 1e-7f || mode == PlayerMode::WALK) {
            Vec3 next = position;
            next.y += dy;
            if (collides_at(next, world)) {
                if (dy <= 0.0f) {
                    int by = int(std::floor(next.y + EPS));
                    position.y = float(by + 1);
                    on_ground = true;
                } else {
                    int by = int(std::floor(next.y + HEIGHT - EPS));
                    position.y = float(by) - HEIGHT;
                }
                velocity.y = 0.0f;
            } else {
                position.y = next.y;
                on_ground = (mode == PlayerMode::WALK) ? collides_at(position - Vec3(0.0f, 0.002f, 0.0f), world) : false;
            }
        }
    }
}

void Player::update(float dt, const PlayerInput& input, WorldManager& world, Inventory& inv, AudioSystem& audio) {
    constexpr float SENS = 0.0025f;
    yaw -= input.mouse_dx * SENS;
    pitch = std::clamp(pitch - input.mouse_dy * SENS, -1.55f, 1.55f);

    if (double_tap_timer_ > 0.0f) double_tap_timer_ -= dt;
    if (sprint_tap_timer_ > 0.0f) sprint_tap_timer_ -= dt;

    if (input.jump_pressed && input.creative_mode) {
        if (double_tap_timer_ > 0.0f) {
            mode = (mode == PlayerMode::WALK) ? PlayerMode::FLY : PlayerMode::WALK;
            double_tap_timer_ = 0.0f;
        } else {
            double_tap_timer_ = 0.30f;
        }
    }
    if (!input.creative_mode && mode == PlayerMode::FLY) {
        mode = PlayerMode::WALK;
    }

    if (input.toggle_noclip) {
        mode = (mode == PlayerMode::NOCLIP) ? PlayerMode::WALK : PlayerMode::NOCLIP;
    }

    // Minecraft sprint: hold Ctrl while moving forward, or double-tap W
    if (input.forward_pressed) {
        if (sprint_tap_timer_ > 0.0f) {
            sprinting_ = true;
            sprint_tap_timer_ = 0.0f;
        } else {
            sprint_tap_timer_ = 0.30f;
        }
    }
    if (input.sprint && input.forward && !input.sneak) {
        sprinting_ = true;
    }
    if (!input.forward || input.sneak) {
        sprinting_ = false;
    }

    Vec3 fwd(-std::sin(yaw), 0.0f, -std::cos(yaw));
    Vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw));
    Vec3 move_dir(0.0f);
    if (input.forward) move_dir += fwd;
    if (input.backward) move_dir -= fwd;
    if (input.right) move_dir += right;
    if (input.left) move_dir -= right;
    if (glm::length(move_dir) > 0.001f) move_dir = glm::normalize(move_dir);

    const bool in_water_body = world.is_water_at(position + Vec3(0.0f, 0.5f, 0.0f));
    const bool in_water_eye = world.is_water_at(eye_position());

    if (in_water_eye && !was_underwater_) {
        audio.play(SoundEffect::WaterSplash);
    }
    was_underwater_ = in_water_eye;
    float target_uw = in_water_eye ? 1.0f : 0.0f;
    if (underwater_amount < target_uw) underwater_amount = std::min(target_uw, underwater_amount + dt * 2.5f);
    else if (underwater_amount > target_uw) underwater_amount = std::max(target_uw, underwater_amount - dt * 2.5f);

    sneaking = (mode == PlayerMode::WALK && input.sneak && !in_water_body);

    if (mode == PlayerMode::WALK) {
        float spd = 4.317f * (sprinting_ ? 1.35f : 1.0f); // Minecraft walk ~4.3 m/s, sprint ~5.6 m/s
        if (sneaking) spd *= 0.35f;
        if (in_water_body) spd *= 0.65f;

        float vx = move_dir.x * spd;
        float vz = move_dir.z * spd;

        // Minecraft sneak edge-guard: don't walk off ledges when sneaking on ground
        if (sneaking && on_ground) {
            if (std::abs(vx) > 1e-5f) {
                Vec3 test_x = position + Vec3(vx * dt, -0.05f, 0.0f);
                if (!collides_at(test_x, world)) vx = 0.0f;
            }
            if (std::abs(vz) > 1e-5f) {
                Vec3 test_z = position + Vec3(0.0f, -0.05f, vz * dt);
                if (!collides_at(test_z, world)) vz = 0.0f;
            }
        }

        velocity.x = vx;
        velocity.z = vz;

        if (in_water_body) {
            velocity.y -= 8.0f * dt;
            if (input.jump_held) velocity.y = 4.5f;
            velocity.y = std::max(velocity.y, -4.0f);
        } else {
            velocity.y -= 28.0f * dt;
            if (on_ground && input.jump_held) {
                velocity.y = 8.9f;
                on_ground = false;
            }
            velocity.y = std::max(velocity.y, -50.0f);
        }
    } else {
        // Minecraft-style Creative flight: Space = up, Shift = down, Ctrl/double-W = sprint
        float base = (mode == PlayerMode::FLY) ? 10.9f : 14.0f;
        float spd = base * (sprinting_ ? 2.0f : 1.0f);
        float blend = std::min(1.0f, dt * 14.0f);
        velocity.x += (move_dir.x * spd - velocity.x) * blend;
        velocity.z += (move_dir.z * spd - velocity.z) * blend;
        float vy = 0.0f;
        if (input.jump_held) vy += 1.0f;
        if (input.sneak) vy -= 1.0f;
        float target_vy = vy * (mode == PlayerMode::FLY ? 7.5f : spd);
        velocity.y += (target_vy - velocity.y) * blend;
    }

    move_and_collide(dt, world);

    // Update articulated animation state for 3rd-person Steve model
    const float horiz_speed = glm::length(Vec2(velocity.x, velocity.z));
    const float target_norm = std::clamp(horiz_speed / 4.317f, 0.0f, 1.4f);
    move_speed_norm += (target_norm - move_speed_norm) * std::min(1.0f, dt * 12.0f);
    if (horiz_speed > 0.1f) {
        walk_phase += dt * horiz_speed * 2.2f;
        body_yaw = yaw;
    } else {
        // Clamp body yaw within 45 deg of head yaw (Minecraft style)
        float diff = std::remainder(yaw - body_yaw, 6.2831853f);
        if (diff > 0.78f) body_yaw = yaw - 0.78f;
        if (diff < -0.78f) body_yaw = yaw + 0.78f;
    }
    if (input.break_block || input.place_block) {
        arm_swing = 1.0f;
    } else if (arm_swing > 0.0f) {
        arm_swing = std::max(0.0f, arm_swing - dt * 4.5f);
    }

    // Landing on ground while descending in FLY switches back to WALK (like Minecraft)
    if (mode == PlayerMode::FLY && input.sneak && collides_at(position - Vec3(0.0f, 0.05f, 0.0f), world)) {
        mode = PlayerMode::WALK;
        velocity.y = 0.0f;
    }

    // Footsteps
    if (mode == PlayerMode::WALK && on_ground && glm::length(Vec2(velocity.x, velocity.z)) > 0.5f && !in_water_body) {
        footstep_timer_ -= dt * (input.sprint ? 1.5f : 1.0f);
        if (footstep_timer_ <= 0.0f) {
            footstep_timer_ = 0.42f;
            uint16_t under = voxel::type(world.get_block(
                int32_t(std::floor(position.x)),
                int32_t(std::floor(position.y - 0.1f)),
                int32_t(std::floor(position.z))));
            if (under == voxel::block_ids::sand) audio.play(SoundEffect::FootstepSand);
            else if (under == voxel::block_ids::stone || under == voxel::block_ids::deepslate ||
                     under == voxel::block_ids::sandstone) audio.play(SoundEffect::FootstepStone);
            else if (under == voxel::block_ids::oak_log || under == voxel::block_ids::oak_planks ||
                     under == voxel::block_ids::palm_log || under == voxel::block_ids::palm_planks ||
                     under == voxel::block_ids::pine_log || under == voxel::block_ids::pine_planks) {
                audio.play(SoundEffect::FootstepWood);
            } else {
                audio.play(SoundEffect::FootstepGrass);
            }
        }
    } else {
        footstep_timer_ = 0.05f;
    }

    // Raycast & interaction
    target_hit = world.raycast(eye_position(), forward_dir(), REACH);
    if (target_hit.hit) {
        if (input.break_block) {
            uint16_t bid = voxel::type(target_hit.block);
            if (input.creative_mode || bid != voxel::block_ids::bedrock) {
                if (!input.creative_mode && bid != voxel::block_ids::air) {
                    inv.add_item(bid, 1);
                }
                world.set_block(target_hit.block_pos.x, target_hit.block_pos.y, target_hit.block_pos.z, 0);
            }
        } else if (input.place_block) {
            uint16_t sel = inv.selected_block_id();
            if (sel != 0) {
                IVec3 place_pos = target_hit.block_pos + target_hit.normal;
                voxel::Block existing = world.get_block(place_pos.x, place_pos.y, place_pos.z);
                if (voxel::is_air(existing) || voxel::is_fluid(existing)) {
                    voxel::Block nb = voxel::make_block(sel);
                    if (!voxel::is_collidable(nb) || !overlaps_player(place_pos)) {
                        world.set_block(place_pos.x, place_pos.y, place_pos.z, nb);
                        if (!input.creative_mode) {
                            auto& slot = inv.slot_mut(true, inv.selected_hotbar);
                            if (slot.count > 0) {
                                --slot.count;
                                if (slot.count <= 0) slot.clear();
                            }
                        }
                    }
                }
            }
        }
    }
}

} // namespace vox
