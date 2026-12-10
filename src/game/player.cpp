#include "player.h"
#include "items.h"
#include <algorithm>
#include <cmath>

namespace vox {

static SoundEffect dig_sound_for_block(uint16_t bid) {
    using namespace voxel::block_ids;
    if (bid == sand || bid == red_sand) return SoundEffect::DigSand;
    if (bid == snow || bid == ice) return SoundEffect::DigSnow;
    if (bid == oak_log || bid == palm_log || bid == pine_log || bid == birch_log ||
        bid == acacia_log || bid == jungle_log || bid == cherry_log ||
        bid == oak_planks || bid == palm_planks || bid == pine_planks || bid == oak_wood) {
        return SoundEffect::DigWood;
    }
    if (bid == stone || bid == deepslate || bid == sandstone || bid == red_sandstone ||
        bid == coal_ore || bid == iron_ore || bid == gold_ore || bid == copper_ore ||
        bid == diamond_ore || bid == obsidian) {
        return SoundEffect::DigStone;
    }
    return SoundEffect::DigGrass;
}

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

void Player::take_damage(int dmg, const Vec3& knockback_dir, AudioSystem& audio, bool armor_applies) {
    if (dmg <= 0 || hurt_timer > 0.0f || hp <= 0) return;
    cancel_eating();
    const int armor_wear = std::max(1, dmg);
    if (armor_applies && armor_points > 0) {
        const float reduction = std::min(0.80f, float(armor_points) * 0.04f);
        dmg = std::max(1, int(std::lround(float(dmg) * (1.0f - reduction))));
    }
    for (size_t i = 0; armor_applies && i < equipped_armor.size(); ++i) {
        const uint16_t id = equipped_armor[i];
        if (!is_item_id(id) || get_item_def(id).category != ItemCategory::ARMOR) continue;
        const int max_durability = get_item_def(id).max_durability;
        if (max_durability <= 0) continue;
        if (equipped_armor_durability[i] < 0) equipped_armor_durability[i] = max_durability;
        equipped_armor_durability[i] -= armor_wear;
        if (equipped_armor_durability[i] <= 0) {
            equipped_armor[i] = 0;
            equipped_armor_durability[i] = -1;
        }
    }
    armor_points = 0;
    for (uint16_t id : equipped_armor) {
        if (is_item_id(id) && get_item_def(id).category == ItemCategory::ARMOR)
            armor_points += get_item_def(id).armor_points;
    }
    hp = std::max(0, hp - dmg);
    damage_taken += static_cast<uint64_t>(dmg);
    hurt_timer = 0.55f;
    hurt_flash = 1.0f;
    velocity.x += knockback_dir.x * 5.2f;
    velocity.z += knockback_dir.z * 5.2f;
    velocity.y = std::max(velocity.y, 4.2f);
    audio.play(SoundEffect::PlayerHurt);
}

void Player::apply_poison(float duration) {
    if (duration <= 0.0f) return;
    poison_timer = std::max(poison_timer, duration);
    poison_tick_timer_ = 0.0f;
}

void Player::cancel_eating() {
    eating_timer_ = 0.0f;
    eating_item_id_ = 0;
}

void Player::heal(int amount) {
    if (amount <= 0 || hp <= 0) return;
    hp = std::min(max_hp, hp + amount);
}

void Player::respawn(const Vec3& spawn_pos, AudioSystem& audio) {
    position = spawn_pos;
    velocity = {0, 0, 0};
    hp = max_hp;
    hunger = 20.0f;
    saturation = 5.0f;
    oxygen = 10.0f;
    poison_timer = 0.0f;
    hunger_timer_ = 0.0f;
    regen_timer_ = 0.0f;
    air_timer_ = 0.0f;
    poison_tick_timer_ = 0.0f;
    suffocation_timer_ = 0.0f;
    cancel_eating();
    hurt_timer = 1.0f;
    hurt_flash = 0.0f;
    break_progress = 0.0f;
    was_falling_ = false;
    audio.play(SoundEffect::LevelUp);
    set_status("Respawned!", 2.5f);
}

void Player::set_status(const std::string& msg, float duration) {
    status_msg = msg;
    status_msg_timer = duration;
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

void Player::update(float dt, const PlayerInput& input, WorldManager& world, Inventory& inv, AudioSystem& audio,
                    const std::function<void(uint16_t,int,const Vec3&)>& drop_item) {
    if (hurt_timer > 0.0f) hurt_timer = std::max(0.0f, hurt_timer - dt);
    if (hurt_flash > 0.0f) hurt_flash = std::max(0.0f, hurt_flash - dt * 2.5f);
    if (status_msg_timer > 0.0f) status_msg_timer = std::max(0.0f, status_msg_timer - dt);

    if (hp <= 0 && !input.creative_mode) {
        return;
    }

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
    if (!input.creative_mode) {
        const int bx=int(std::floor(position.x)), by=int(std::floor(position.y)), bz=int(std::floor(position.z));
        const auto feet=voxel::type(world.get_block(bx,by,bz));
        const auto legs=voxel::type(world.get_block(bx,int(std::floor(position.y+0.8f)),bz));
        if (feet==voxel::block_ids::lava || legs==voxel::block_ids::lava) take_damage(4,Vec3(0,0,0),audio);
        else if (feet==voxel::block_ids::cactus || legs==voxel::block_ids::cactus) take_damage(1,Vec3(0,0,0),audio);
        const int head_x = int(std::floor(position.x));
        const int head_y = int(std::floor(position.y + HEIGHT - 0.08f));
        const int head_z = int(std::floor(position.z));
        if (voxel::is_collidable(world.get_block(head_x, head_y, head_z))) {
            suffocation_timer_ += dt;
            if (suffocation_timer_ >= 1.0f) {
                suffocation_timer_ -= 1.0f;
                take_damage(2, Vec3(0.0f), audio);
            }
        } else {
            suffocation_timer_ = 0.0f;
        }
    }

    if (in_water_eye && !was_underwater_) {
        audio.play(SoundEffect::WaterSplash);
    }
    was_underwater_ = in_water_eye;
    float target_uw = in_water_eye ? 1.0f : 0.0f;
    if (underwater_amount < target_uw) underwater_amount = std::min(target_uw, underwater_amount + dt * 2.5f);
    else if (underwater_amount > target_uw) underwater_amount = std::max(target_uw, underwater_amount - dt * 2.5f);

    if (input.creative_mode) { oxygen = 10.0f; }
    else if (in_water_eye) {
        oxygen = std::max(0.0f, oxygen - dt);
        if (oxygen <= 0.0f) { air_timer_ += dt; if (air_timer_ >= 1.0f) { air_timer_ = 0.0f; take_damage(2, Vec3(0), audio); } }
    } else { oxygen = std::min(10.0f, oxygen + dt * 2.0f); air_timer_ = 0.0f; }

    if (!input.creative_mode) {
        if (input.difficulty <= 0) {
            hunger = 20.0f;
            saturation = 5.0f;
            hunger_timer_ = 0.0f;
            if (hp < max_hp) {
                regen_timer_ += dt;
                if (regen_timer_ >= 0.5f) { regen_timer_ = 0.0f; heal(1); }
            } else {
                regen_timer_ = 0.0f;
            }
        } else {
            if (sprinting_ && move_speed_norm > 0.1f) hunger_timer_ += dt * 0.08f;
            hunger_timer_ += dt * 0.0125f;
            if (hunger_timer_ >= 1.0f) { hunger_timer_ -= 1.0f; if (saturation > 0.0f) saturation = std::max(0.0f, saturation - 1.0f); else hunger = std::max(0.0f, hunger - 1.0f); }
            if (hunger >= 18.0f && hp < max_hp) { regen_timer_ += dt; if (regen_timer_ >= 4.0f) { regen_timer_=0.0f; heal(1); hunger=std::max(0.0f,hunger-0.2f); } }
            else {
                regen_timer_ = 0.0f;
                if (hunger <= 0.0f) {
                    regen_timer_ += dt;
                    const int starvation_floor = input.difficulty == 1 ? 10 : 1;
                    if (regen_timer_ >= 4.0f) { regen_timer_ = 0.0f; if (hp > starvation_floor) take_damage(1, Vec3(0.0f), audio); }
                }
            }
        }
        if (poison_timer > 0.0f) {
            poison_timer = std::max(0.0f, poison_timer - dt);
            poison_tick_timer_ += dt;
            if (poison_tick_timer_ >= 1.5f) {
                poison_tick_timer_ -= 1.5f;
                if (hp > 1) take_damage(1, Vec3(0.0f), audio, false);
            }
        } else {
            poison_tick_timer_ = 0.0f;
        }
    } else {
        poison_timer = 0.0f;
        poison_tick_timer_ = 0.0f;
    }

    if (input.creative_mode || (eating_timer_ > 0.0f && inv.selected_block_id() != eating_item_id_)) {
        cancel_eating();
    } else if (eating_timer_ > 0.0f) {
        eating_timer_ = std::max(0.0f, eating_timer_ - dt);
        arm_swing = std::max(arm_swing, 0.5f);
        if (eating_timer_ <= 0.0f) {
            const uint16_t eaten_id = eating_item_id_;
            eating_item_id_ = 0;
            if (is_item_id(eaten_id) && get_item_def(eaten_id).category == ItemCategory::FOOD && hunger < 20.0f) {
                const auto& food = get_item_def(eaten_id);
                hunger = std::min(20.0f, hunger + float(food.food_points));
                saturation = std::min(hunger, saturation + food.saturation_restore);
                if (eaten_id == item_ids::spider_eye) {
                    apply_poison(8.0f);
                    set_status("Spider eye poisoned you");
                } else {
                    set_status("Ate " + food.display_name + " (+" + std::to_string(food.food_points) + " hunger)");
                }
                inv.consume_selected_one();
                audio.play(SoundEffect::Eat);
            } else {
                set_status("You are already full");
            }
        }
    }

    sneaking = (mode == PlayerMode::WALK && input.sneak && !in_water_body);

    if (mode == PlayerMode::WALK) {
        float spd = sprinting_ ? run_speed : walk_speed;
        if (sneaking) spd *= 0.35f;
        if (in_water_body) spd *= 0.65f;

        float vx = move_dir.x * spd;
        float vz = move_dir.z * spd;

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

        // Preserve knockback slightly when hurt
        if (hurt_timer > 0.35f) {
            velocity.x = velocity.x * 0.85f + vx * 0.15f;
            velocity.z = velocity.z * 0.85f + vz * 0.15f;
        } else {
            velocity.x = vx;
            velocity.z = vz;
        }

        if (in_water_body) {
            velocity.y -= 8.0f * dt;
            if (input.jump_held) velocity.y = 4.5f;
            velocity.y = std::max(velocity.y, -4.0f);
            was_falling_ = false;
        } else {
            velocity.y -= gravity * dt;
            if (on_ground && input.jump_held) {
                velocity.y = jump_force;
                on_ground = false;
                if (!input.creative_mode) hunger_timer_ += 0.04f;
            }
            velocity.y = std::max(velocity.y, -50.0f);
        }
    } else {
        float base = (mode == PlayerMode::FLY) ? fly_speed : 14.0f;
        float spd = base * (sprinting_ ? 2.0f : 1.0f);
        float blend = std::min(1.0f, dt * 14.0f);
        velocity.x += (move_dir.x * spd - velocity.x) * blend;
        velocity.z += (move_dir.z * spd - velocity.z) * blend;
        float vy = 0.0f;
        if (input.jump_held) vy += 1.0f;
        if (input.sneak) vy -= 1.0f;
        float target_vy = vy * (mode == PlayerMode::FLY ? 7.5f : spd);
        velocity.y += (target_vy - velocity.y) * blend;
        was_falling_ = false;
    }

    const bool prev_ground = on_ground;
    move_and_collide(dt, world);

    // Fall damage tracking in Survival
    if (mode == PlayerMode::WALK && !in_water_body && !on_ground) {
        if (!was_falling_ || position.y > fall_start_y_) {
            fall_start_y_ = position.y;
            was_falling_ = true;
        }
    } else if (on_ground && !prev_ground && was_falling_) {
        float fall_dist = fall_start_y_ - position.y;
        was_falling_ = false;
        if (!input.creative_mode && fall_dist > 3.5f) {
            int dmg = std::max(1, int(fall_dist - 3.0f));
            audio.play(fall_dist > 7.0f ? SoundEffect::FallBig : SoundEffect::FallSmall);
            take_damage(dmg, Vec3(0.0f), audio);
        }
    } else if (on_ground) {
        was_falling_ = false;
    }

    // Update articulated animation state for 3rd-person Steve model
    const float horiz_speed = glm::length(Vec2(velocity.x, velocity.z));
    const float target_norm = std::clamp(horiz_speed / 4.317f, 0.0f, 1.4f);
    move_speed_norm += (target_norm - move_speed_norm) * std::min(1.0f, dt * 12.0f);
    if (horiz_speed > 0.1f) {
        walk_phase += dt * horiz_speed * 2.2f;
        body_yaw = yaw;
    } else {
        float diff = std::remainder(yaw - body_yaw, 6.2831853f);
        if (diff > 0.78f) body_yaw = yaw - 0.78f;
        if (diff < -0.78f) body_yaw = yaw + 0.78f;
    }
    if (input.break_block || input.break_held || input.place_block) {
        arm_swing = 1.0f;
    } else if (arm_swing > 0.0f) {
        arm_swing = std::max(0.0f, arm_swing - dt * 4.5f);
    }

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
            if (under == voxel::block_ids::sand || under == voxel::block_ids::red_sand) {
                audio.play(SoundEffect::FootstepSand);
            } else if (under == voxel::block_ids::snow || under == voxel::block_ids::ice) {
                audio.play(SoundEffect::FootstepSnow);
            } else if (under == voxel::block_ids::stone || under == voxel::block_ids::deepslate ||
                       under == voxel::block_ids::sandstone || under == voxel::block_ids::red_sandstone) {
                audio.play(SoundEffect::FootstepStone);
            } else if (under == voxel::block_ids::oak_log || under == voxel::block_ids::oak_planks ||
                       under == voxel::block_ids::palm_log || under == voxel::block_ids::palm_planks ||
                       under == voxel::block_ids::pine_log || under == voxel::block_ids::pine_planks ||
                       under == voxel::block_ids::birch_log) {
                audio.play(SoundEffect::FootstepWood);
            } else {
                audio.play(SoundEffect::FootstepGrass);
            }
        }
    } else {
        footstep_timer_ = 0.05f;
    }

    // Eating food on right-click in Survival
    if (!input.creative_mode && input.place_block) {
        uint16_t sel = inv.selected_block_id();
        if (sel == item_ids::empty_bucket || sel == item_ids::water_bucket || sel == item_ids::lava_bucket) {
            const RaycastHit bucket_hit = world.raycast(eye_position(), forward_dir(), REACH);
            if (bucket_hit.hit) {
                const uint16_t hit_id = voxel::type(bucket_hit.block);
                auto& held = inv.slot_mut(true, inv.selected_hotbar);
                if (sel == item_ids::empty_bucket && (hit_id == voxel::block_ids::water || hit_id == voxel::block_ids::lava)) {
                    const uint16_t filled_id = hit_id == voxel::block_ids::water ? item_ids::water_bucket : item_ids::lava_bucket;
                    bool stored = false;
                    if (held.count == 1) {
                        held = {filled_id, 1, -1};
                        stored = true;
                    } else if (inv.add_item(filled_id)) {
                        inv.consume_selected_one();
                        stored = true;
                    }
                    if (stored) {
                        world.set_block(bucket_hit.block_pos.x, bucket_hit.block_pos.y, bucket_hit.block_pos.z, 0);
                        set_status(hit_id == voxel::block_ids::water ? "Water collected" : "Lava collected");
                        audio.play(SoundEffect::ItemPickup, 0.7f);
                    } else {
                        set_status("No inventory space for the filled bucket");
                    }
                    return;
                }
                if (sel == item_ids::water_bucket || sel == item_ids::lava_bucket) {
                    const IVec3 place_pos = bucket_hit.block_pos + bucket_hit.normal;
                    const uint16_t fluid_id = sel == item_ids::water_bucket ? voxel::block_ids::water : voxel::block_ids::lava;
                    const voxel::Block existing = world.get_block(place_pos.x, place_pos.y, place_pos.z);
                    if ((voxel::is_air(existing) || voxel::is_fluid(existing)) && !overlaps_player(place_pos)) {
                        world.set_block(place_pos.x, place_pos.y, place_pos.z, voxel::make_block(fluid_id));
                        held = {item_ids::empty_bucket, 1, -1};
                        set_status(sel == item_ids::water_bucket ? "Water placed" : "Lava placed");
                        audio.play(SoundEffect::WaterSplash, 0.7f);
                    }
                    return;
                }
            }
            return;
        }
        if (is_item_id(sel) && get_item_def(sel).category == ItemCategory::ARMOR) {
            const auto& armor = get_item_def(sel);
            const int slot = armor.armor_slot;
            if (slot >= 0 && slot < int(equipped_armor.size())) {
                if (equipped_armor[size_t(slot)] == sel) {
                    set_status("Already wearing " + armor.display_name);
                    return;
                }
                const int new_durability = inv.selected_durability();
                const uint16_t old_id = equipped_armor[size_t(slot)];
                const int old_durability = equipped_armor_durability[size_t(slot)];
                inv.consume_selected_one();
                if (is_item_id(old_id)) inv.add_item(old_id, 1, old_durability);
                equipped_armor[size_t(slot)] = sel;
                equipped_armor_durability[size_t(slot)] =
                    new_durability > 0 ? new_durability : armor.max_durability;
                armor_points = 0;
                for (uint16_t id : equipped_armor) {
                    if (is_item_id(id) && get_item_def(id).category == ItemCategory::ARMOR)
                        armor_points += get_item_def(id).armor_points;
                }
                set_status("Equipped " + armor.display_name);
                audio.play(SoundEffect::ItemPickup);
                return;
            }
        }
        if (is_item_id(sel) && get_item_def(sel).category == ItemCategory::FOOD) {
            if (eating_timer_ <= 0.0f) {
                eating_item_id_ = sel;
                eating_timer_ = 1.6f;
                set_status("Eating " + get_item_def(sel).display_name, 1.7f);
            }
            return;
        }
    }

    // Raycast & block interaction
    target_hit = world.raycast(eye_position(), forward_dir(), REACH);
    if (target_hit.hit) {
        if (input.creative_mode) {
            break_progress = 0.0f;
            if (input.break_block) {
                uint16_t bid = voxel::type(target_hit.block);
                audio.play(dig_sound_for_block(bid));
                world.set_block(target_hit.block_pos.x, target_hit.block_pos.y, target_hit.block_pos.z, 0);
                if ((bid == voxel::block_ids::chest || bid == voxel::block_ids::furnace) && drop_item)
                    drop_item(bid, 0, Vec3(target_hit.block_pos) + Vec3(0.5f));
            }
        } else {
            // Survival mining: hold LMB to break with progress
            if (input.break_held) {
                uint16_t bid = voxel::type(target_hit.block);
                if (bid != voxel::block_ids::bedrock && bid != voxel::block_ids::air) {
                    if (target_hit.block_pos != breaking_pos) {
                        breaking_pos = target_hit.block_pos;
                        break_progress = 0.0f;
                        dig_sound_timer_ = 0.0f;
                    }
                    float hard = block_hardness(bid);
                    float spd = tool_mining_speed(inv.selected_block_id(), bid);
                    break_progress += (dt * spd) / std::max(0.08f, hard);

                    dig_sound_timer_ -= dt;
                    if (dig_sound_timer_ <= 0.0f) {
                        dig_sound_timer_ = 0.25f;
                        audio.play(dig_sound_for_block(bid), 0.7f);
                    }

                    if (break_progress >= 1.0f) {
                        rng_ ^= rng_ << 13;
                        rng_ ^= rng_ >> 17;
                        rng_ ^= rng_ << 5;
                        audio.play(dig_sound_for_block(bid), 1.0f);
                        if (bid == voxel::block_ids::coal_ore || bid == voxel::block_ids::iron_ore ||
                            bid == voxel::block_ids::gold_ore || bid == voxel::block_ids::copper_ore ||
                            bid == voxel::block_ids::diamond_ore) gain_experience(bid == voxel::block_ids::diamond_ore ? 5 : 2);
                        auto drop = block_survival_drop(bid, inv.selected_block_id(), rng_);
                        world.set_block(target_hit.block_pos.x, target_hit.block_pos.y, target_hit.block_pos.z, 0);
                        if (drop.first != 0 && drop.second > 0) {
                            if (drop_item) drop_item(drop.first, drop.second, Vec3(target_hit.block_pos)+Vec3(0.5f));
                            else { inv.add_item(drop.first, drop.second); audio.play(SoundEffect::ItemPickup, 0.7f); }
                        }
                        ++blocks_mined;
                        if (inv.damage_selected_tool()) {
                            audio.play(SoundEffect::ToolBreak);
                            set_status("Tool broke!");
                        }
                        break_progress = 0.0f;
                    }
                } else {
                    break_progress = 0.0f;
                }
            } else {
                break_progress = 0.0f;
            }
        }

        if (input.place_block) {
            uint16_t sel = inv.selected_block_id();
            if (sel != 0 && !is_item_id(sel)) {
                IVec3 place_pos = target_hit.block_pos + target_hit.normal;
                voxel::Block existing = world.get_block(place_pos.x, place_pos.y, place_pos.z);
                if (voxel::is_air(existing) || voxel::is_fluid(existing)) {
                    voxel::Block nb = voxel::make_block(sel);
                    if (!voxel::is_collidable(nb) || !overlaps_player(place_pos)) {
                        world.set_block(place_pos.x, place_pos.y, place_pos.z, nb);
                        audio.play(dig_sound_for_block(sel), 0.85f);
                        if (!input.creative_mode) {
                            inv.consume_selected_one();
                            ++blocks_placed;
                        }
                    }
                }
            }
        }
    } else {
        break_progress = 0.0f;
    }
}

} // namespace vox
