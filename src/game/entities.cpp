#include "entities.h"
#include "items.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace vox {
namespace {

struct MobDims {
    float radius;
    float height;
    float walk_speed;
    float max_hp;
};

MobDims mob_dims(EntityModelType t) {
    switch (t) {
        case EntityModelType::PIG:      return {0.45f, 0.90f, 1.8f, 10.0f};
        case EntityModelType::COW:      return {0.45f, 1.40f, 1.6f, 12.0f};
        case EntityModelType::SHEEP:    return {0.45f, 1.30f, 1.7f, 10.0f};
        case EntityModelType::SPIDER:   return {0.65f, 0.85f, 3.1f, 14.0f};
        case EntityModelType::SKELETON: return {0.32f, 1.85f, 2.3f, 16.0f};
        default:                        return {0.30f, 1.80f, 4.3f, 20.0f};
    }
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
    region_cooldowns_.clear();
}

void EntityManager::drop_item(uint16_t id, int count, const Vec3& pos, const Vec3& impulse) {
    if (id == 0 || count <= 0) return;
    dropped_items_.push_back({id, count, pos, impulse + Vec3((rand_float()-0.5f)*1.6f, 2.2f+rand_float(), (rand_float()-0.5f)*1.6f)});
}

bool EntityManager::feed_animal_ray(const Vec3& origin, const Vec3& direction, float range, Inventory& inventory) {
    const uint16_t food = inventory.selected_block_id();
    if (!is_item_id(food) || get_item_def(food).category != ItemCategory::FOOD) return false;
    int best=-1; float best_t=range;
    for(int i=0;i<int(mobs_.size());++i) {
        const auto& m=mobs_[size_t(i)];
        if(m.type!=EntityModelType::PIG && m.type!=EntityModelType::COW && m.type!=EntityModelType::SHEEP) continue;
        const MobDims d=mob_dims(m.type); float t=0.0f;
        if(ray_aabb(origin,direction,m.position-Vec3(d.radius,0,d.radius),m.position+Vec3(d.radius,d.height,d.radius),t)&&t<best_t){best=i;best_t=t;}
    }
    if(best<0 || mobs_[size_t(best)].love_timer>0.0f || mobs_[size_t(best)].breed_cooldown>0.0f) return false;
    mobs_[size_t(best)].love_timer=30.0f;
    inventory.consume_selected_one();
    return true;
}

uint64_t EntityManager::region_key(int wx, int wz) {
    int rx = (wx >= 0) ? (wx / 32) : ((wx - 31) / 32);
    int rz = (wz >= 0) ? (wz / 32) : ((wz - 31) / 32);
    return (uint64_t(uint32_t(rx)) << 32) | uint64_t(uint32_t(rz));
}

bool EntityManager::find_spawn_pos(const Vec3& center, const WorldManager& world,
                                   float min_dist, float max_dist, Vec3& out_pos) {
    for (int attempt = 0; attempt < 6; ++attempt) {
        float angle = rand_float() * 6.2831853f;
        float dist = min_dist + rand_float() * (max_dist - min_dist);
        int wx = int(std::floor(center.x + std::cos(angle) * dist));
        int wz = int(std::floor(center.z + std::sin(angle) * dist));

        int start_y = std::clamp(int(std::floor(center.y)) + 24, 2, 240);
        int end_y = std::max(1, int(std::floor(center.y)) - 24);
        for (int y = start_y; y >= end_y; --y) {
            voxel::Block b = world.get_block(wx, y, wz);
            voxel::Block above = world.get_block(wx, y + 1, wz);
            voxel::Block above2 = world.get_block(wx, y + 2, wz);
            if (voxel::is_collidable(b) && !voxel::is_collidable(above) &&
                !voxel::is_collidable(above2) && !voxel::is_fluid(above)) {
                out_pos = Vec3(float(wx) + 0.5f, float(y + 1) + 0.05f, float(wz) + 0.5f);
                return true;
            }
        }
    }
    return false;
}

bool EntityManager::spawn_mob_at(EntityModelType type, const Vec3& pos, const WorldManager& world) {
    const MobDims d = mob_dims(type);
    if (collides_at(pos, d.radius, d.height, world)) return false;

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
    m.hp = d.max_hp;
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
    region_cooldowns_.clear();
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
            spawn_mob_near(EntityModelType::SPIDER, center, world, 14.0f, 30.0f);
            spawn_mob_near(EntityModelType::SKELETON, center, world, 14.0f, 30.0f);
        }
    }
}

std::vector<SavedEntity> EntityManager::export_saved(const Vec3& center, float max_radius) const {
    std::vector<SavedEntity> out;
    const float r2 = max_radius * max_radius;
    for (const auto& m : mobs_) {
        Vec3 d = m.position - center;
        if (glm::dot(d, d) <= r2) {
            SavedEntity se;
            se.type = static_cast<uint8_t>(m.type);
            se.position = m.position;
            se.yaw = m.yaw;
            se.tint = m.tint;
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
        m.position = se.position;
        m.target_position = se.position;
        m.yaw = se.yaw;
        m.target_yaw = se.yaw;
        m.tint = se.tint;
        m.ai_timer = 0.5f + rand_float() * 3.0f;
        m.moving = (rand_float() > 0.4f);
        m.idle_time = rand_float() * 10.0f;
        const MobDims d = mob_dims(m.type);
        m.hp = d.max_hp;
        m.max_hp = d.max_hp;
        m.sound_timer = 3.0f + rand_float() * 9.0f;

        for (int step = 0; step < 4 && collides_at(m.position, d.radius, d.height, world); ++step) {
            m.position.y += 1.0f;
        }
        mobs_.push_back(m);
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

bool EntityManager::attack_mob_ray(const Vec3& ray_origin, const Vec3& ray_dir, float max_dist, float damage,
                                   Inventory& inv, AudioSystem& audio, std::string& out_msg) {
    int best_idx = -1;
    float best_t = max_dist;
    for (int i = 0; i < int(mobs_.size()); ++i) {
        const auto& m = mobs_[i];
        const MobDims d = mob_dims(m.type);
        Vec3 bmin = m.position - Vec3(d.radius + 0.12f, 0.0f, d.radius + 0.12f);
        Vec3 bmax = m.position + Vec3(d.radius + 0.12f, d.height + 0.12f, d.radius + 0.12f);
        float t = 0.0f;
        if (ray_aabb(ray_origin, ray_dir, bmin, bmax, t) && t <= best_t) {
            best_t = t;
            best_idx = i;
        }
    }

    if (best_idx < 0) return false;

    auto& m = mobs_[best_idx];
    m.hp -= damage;
    m.hurt_timer = 0.35f;
    Vec3 kb = Vec3(ray_dir.x, 0.0f, ray_dir.z);
    if (glm::length(kb) > 0.01f) kb = glm::normalize(kb);
    m.velocity.x = kb.x * 5.5f;
    m.velocity.z = kb.z * 5.5f;
    m.velocity.y = std::max(m.velocity.y, 3.6f);

    if (m.type == EntityModelType::PIG || m.type == EntityModelType::COW || m.type == EntityModelType::SHEEP) {
        m.panic_timer = 4.0f;
        m.target_yaw = std::atan2(-kb.x, -kb.z);
        m.moving = true;
    }

    if (m.type == EntityModelType::COW) audio.play(SoundEffect::MobCowHurt);
    else audio.play(SoundEffect::PlayerHurt);

    if (m.hp <= 0.0f) {
        if (m.type == EntityModelType::PIG) audio.play(SoundEffect::MobPigDeath);
        else audio.play(SoundEffect::MobDeath);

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
        const MobDims d = mob_dims(m.type);
        Vec3 bmin = m.position - Vec3(d.radius + 0.12f, 0.0f, d.radius + 0.12f);
        Vec3 bmax = m.position + Vec3(d.radius + 0.12f, d.height + 0.12f, d.radius + 0.12f);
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
    m.hp -= damage;
    m.hurt_timer = 0.35f;
    Vec3 kb = Vec3(ray_dir.x, 0.0f, ray_dir.z);
    if (glm::length(kb) > 0.01f) kb = glm::normalize(kb);
    m.velocity.x = kb.x * 5.5f;
    m.velocity.z = kb.z * 5.5f;
    m.velocity.y = std::max(m.velocity.y, 3.6f);

    if (m.type == EntityModelType::PIG || m.type == EntityModelType::COW || m.type == EntityModelType::SHEEP) {
        m.panic_timer = 4.0f;
        m.target_yaw = std::atan2(-kb.x, -kb.z);
        m.moving = true;
    }

    out_res.mob_type = static_cast<uint8_t>(m.type);
    if (m.type == EntityModelType::COW) audio.play(SoundEffect::MobCowHurt, 0.5f);
    else audio.play(SoundEffect::PlayerHurt, 0.5f);

    if (m.hp <= 0.0f) {
        out_res.killed = true;
        int n1 = 1 + (rng_state_ & 1);
        rand_float();
        switch (m.type) {
            case EntityModelType::PIG:
                out_res.drop1_id = item_ids::porkchop_raw;
                out_res.drop1_count = uint16_t(n1);
                out_res.msg = "Killed Pig: +" + std::to_string(n1) + " Raw Porkchop";
                break;
            case EntityModelType::COW:
                out_res.drop1_id = item_ids::beef_raw;
                out_res.drop1_count = uint16_t(n1);
                out_res.drop2_id = item_ids::leather;
                out_res.drop2_count = 1;
                out_res.msg = "Killed Cow: +" + std::to_string(n1) + " Raw Beef, +1 Leather";
                break;
            case EntityModelType::SHEEP:
                out_res.drop1_id = item_ids::mutton_raw;
                out_res.drop1_count = uint16_t(n1);
                out_res.msg = "Killed Sheep: +" + std::to_string(n1) + " Raw Mutton";
                break;
            case EntityModelType::SPIDER:
                out_res.drop1_id = item_ids::string;
                out_res.drop1_count = uint16_t(n1);
                if (rand_float() < 0.5f) {
                    out_res.drop2_id = item_ids::spider_eye;
                    out_res.drop2_count = 1;
                }
                out_res.msg = "Killed Spider: +" + std::to_string(n1) + " String";
                break;
            case EntityModelType::SKELETON:
                out_res.drop1_id = item_ids::bone;
                out_res.drop1_count = uint16_t(n1);
                out_res.drop2_id = item_ids::arrow;
                out_res.drop2_count = uint16_t(1 + (rng_state_ & 1));
                out_res.msg = "Killed Skeleton: +" + std::to_string(n1) + " Bone";
                break;
            default:
                break;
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
    for(auto& m:mobs_){m.love_timer=std::max(0.0f,m.love_timer-dt);m.breed_cooldown=std::max(0.0f,m.breed_cooldown-dt);}
    for(size_t i=0;i<mobs_.size();++i) for(size_t j=i+1;j<mobs_.size();++j){
        auto& a=mobs_[i]; auto& b=mobs_[j];
        const bool animal=a.type==EntityModelType::PIG||a.type==EntityModelType::COW||a.type==EntityModelType::SHEEP;
        if(animal&&a.type==b.type&&a.love_timer>0&&b.love_timer>0&&a.breed_cooldown<=0&&b.breed_cooldown<=0&&glm::length(a.position-b.position)<2.5f){
            const auto child_type=a.type; const Vec3 child_pos=(a.position+b.position)*0.5f;
            a.love_timer=b.love_timer=0; a.breed_cooldown=b.breed_cooldown=300.0f;
            if(mobs_.size()<size_t(MAX_PASSIVE_MOBS+MAX_HOSTILE_MOBS)) spawn_mob_at(child_type,child_pos,world);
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

    // Despawn mobs beyond DESPAWN_RADIUS from ALL players or hostile mobs during daytime
    const float despawn_r2 = DESPAWN_RADIUS * DESPAWN_RADIUS;
    mobs_.erase(std::remove_if(mobs_.begin(), mobs_.end(), [&](const MobEntity& m) {
        if ((!is_night || difficulty == 0) && is_hostile(m.type)) return true;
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

    // Natural passive herd spawning
    passive_spawn_timer_ -= dt;
    if (passive_count < MAX_PASSIVE_MOBS && passive_spawn_timer_ <= 0.0f) {
        passive_spawn_timer_ = 2.0f;
        Vec3 anchor;
        if (find_spawn_pos(player_pos, world, 20.0f, 64.0f, anchor)) {
            uint64_t rk = region_key(int(std::floor(anchor.x)), int(std::floor(anchor.z)));
            if (region_cooldowns_.find(rk) == region_cooldowns_.end()) {
                region_cooldowns_[rk] = 35.0f;
                const EntityModelType passive_types[3] = {
                    EntityModelType::PIG,
                    EntityModelType::COW,
                    EntityModelType::SHEEP
                };
                EntityModelType herd_type = passive_types[rng_state_ % 3];
                int herd_size = 2 + int(rand_float() * 2.0f);
                for (int k = 0; k < herd_size && passive_count < MAX_PASSIVE_MOBS; ++k) {
                    Vec3 pos = anchor;
                    if (k > 0 && !find_spawn_pos(anchor, world, 1.5f, 5.5f, pos)) continue;
                    if (spawn_mob_at(herd_type, pos, world)) ++passive_count;
                }
            }
        }
    }

    // Hostile spawning at night in 14m..42m ring so monsters actually threaten player
    if (is_night && difficulty > 0) {
        night_spawn_timer_ -= dt;
        if (hostile_count < MAX_HOSTILE_MOBS && night_spawn_timer_ <= 0.0f) {
            night_spawn_timer_ = 1.6f;
            EntityModelType ht = (rand_float() < 0.5f) ? EntityModelType::SPIDER : EntityModelType::SKELETON;
            spawn_mob_near(ht, player_pos, world, 14.0f, 42.0f);
        }
    }

    for (auto& m : mobs_) {
        const MobDims d = mob_dims(m.type);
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

        for (const auto& rp : remote_players) {
            if (rp.hp <= 0) continue;
            float rd = glm::length(rp.position - m.position);
            if (rd < target_dist) {
                target_dist = rd;
                target_remote_id = rp.id;
                target_pos = rp.position;
                target_eye = rp.position + Vec3(0.0f, Player::EYE_HEIGHT - (rp.sneaking ? 0.25f : 0.0f), 0.0f);
                target_alive = true;
            }
        }
        Vec3 to_target = target_pos - m.position;

        // Ambient mob sounds
        m.sound_timer -= dt;
        if (m.sound_timer <= 0.0f) {
            m.sound_timer = 7.0f + rand_float() * 10.0f;
            if (dist_p < 18.0f) {
                if (m.type == EntityModelType::COW) audio.play(SoundEffect::MobCow, 0.55f);
                else if (m.type == EntityModelType::PIG) audio.play(SoundEffect::MobPig, 0.55f);
                else if (m.type == EntityModelType::SHEEP) audio.play(SoundEffect::MobSheep, 0.55f);
            }
        }

        const bool hostile = is_hostile(m.type);
        bool chasing = (hostile && !creative_mode && target_alive && target_dist < 22.0f);

        if (chasing) {
            float chase_yaw = std::atan2(-to_target.x, -to_target.z);
            m.target_yaw = chase_yaw;
            if (m.type == EntityModelType::SKELETON && target_dist < 9.0f) {
                m.moving = false;
            } else {
                m.moving = true;
            }

            if (m.type == EntityModelType::SPIDER) {
                if (target_dist < 1.85f && m.attack_cooldown <= 0.0f) {
                    Vec3 kb = target_dist > 0.01f ? glm::normalize(to_target) : Vec3(0.0f, 0.0f, 1.0f);
                    if (difficulty > 0) {
                        const int damage = difficulty == 1 ? 1 : difficulty == 2 ? 3 : 5;
                        if (target_remote_id == 0) player.take_damage(damage, kb, audio);
                        else if (on_remote_player_damage) on_remote_player_damage(target_remote_id, damage, kb);
                    }
                    m.attack_cooldown = 1.1f;
                }
            } else if (m.type == EntityModelType::SKELETON) {
                if (target_dist < 16.0f && m.attack_cooldown <= 0.0f) {
                    Vec3 origin = m.position + Vec3(0.0f, 1.45f, 0.0f);
                    Vec3 target = target_eye - Vec3(0.0f, 0.25f, 0.0f);
                    Vec3 dir = glm::normalize(target - origin);
                    Projectile p;
                    p.position = origin + dir * 0.5f;
                    p.velocity = dir * 18.0f + Vec3(0.0f, 1.4f, 0.0f);
                    p.damage = 3;
                    p.life = 3.0f;
                    projectiles_.push_back(p);
                    if (dist_p < 24.0f) audio.play(SoundEffect::MobSkeletonShoot, 0.85f);
                    m.attack_cooldown = 2.1f;
                }
            }
        } else {
            m.ai_timer -= dt;
            if (m.ai_timer <= 0.0f) {
                m.ai_timer = (m.panic_timer > 0.0f) ? (0.4f + rand_float() * 0.8f) : (1.5f + rand_float() * 3.5f);
                m.moving = (m.panic_timer > 0.0f) || (rand_float() > 0.3f);
                m.target_yaw = m.yaw + (rand_float() - 0.5f) * 2.8f;
            }
        }

        float diff = std::remainder(m.target_yaw - m.yaw, 6.2831853f);
        m.yaw += diff * std::min(1.0f, dt * (chasing ? 8.0f : 4.5f));

        if (dist_p < 12.0f && dist_p > 0.5f) {
            float look_yaw = std::atan2(-to_player.x, -to_player.z);
            float hdiff = std::remainder(look_yaw - m.yaw, 6.2831853f);
            m.head_yaw = std::clamp(hdiff, -0.8f, 0.8f);
        } else {
            m.head_yaw *= std::max(0.0f, 1.0f - dt * 3.0f);
        }

        float spd = d.walk_speed * (m.panic_timer > 0.0f ? 1.55f : 1.0f);
        if (m.hurt_timer > 0.15f) {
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

        if (world.is_water_at(m.position + Vec3(0.0f, 0.4f, 0.0f))) {
            m.velocity.y += (2.5f - m.velocity.y) * std::min(1.0f, dt * 5.0f);
        } else {
            m.velocity.y -= 24.0f * dt;
            m.velocity.y = std::max(m.velocity.y, -40.0f);
        }

        move_mob(m, dt, d.radius, d.height, world);

        float horiz = glm::length(Vec2(m.velocity.x, m.velocity.z));
        float target_norm = std::clamp(horiz / std::max(0.1f, spd), 0.0f, 1.0f);
        m.move_speed_norm += (target_norm - m.move_speed_norm) * std::min(1.0f, dt * 10.0f);
        if (horiz > 0.05f) {
            m.walk_phase += dt * horiz * 2.8f;
        }
        (void)elapsed_time;
    }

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
