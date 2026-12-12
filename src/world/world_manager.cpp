#include "world_manager.h"
#include <algorithm>
#include <cmath>

namespace vox {

int WorldManager::floor_div(int32_t a, int32_t b) {
    int32_t q = a / b;
    int32_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) --q;
    return q;
}

IVec3 WorldManager::world_to_chunk(int32_t wx, int32_t wy, int32_t wz) {
    return {floor_div(wx, Chunk::SIZE_X), floor_div(wy, Chunk::SIZE_Y), floor_div(wz, Chunk::SIZE_Z)};
}

WorldManager::WorldManager(std::shared_ptr<const BlockRegistry> block_reg,
                           std::shared_ptr<const BiomeRegistry> biome_reg)
    : block_reg_(std::move(block_reg)), biome_reg_(std::move(biome_reg)) {
    pool_ = std::make_unique<ThreadPool>();
}

WorldManager::~WorldManager() {
    stop_world();
}

void WorldManager::set_biome_registry(std::shared_ptr<const BiomeRegistry> biome_reg) {
    biome_reg_ = std::move(biome_reg);
}

void WorldManager::start_world(int32_t seed, std::shared_ptr<WorldSaveService> save_service) {
    stop_world();
    save_service_ = std::move(save_service);
    generator_.configure(seed, biome_reg_);
    last_focus_chunk_ = {999999, 999999, 999999};
    initial_loading_ = true;
    initial_rendered_count_ = 0;
    initial_target_count_ = 0;
    gen_scan_needed_ = true;
    mesh_scan_needed_ = true;
}

void WorldManager::stop_world() {
    world_epoch_.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard lock(map_mutex_);
        chunks_.clear();
        water_queue_.clear();
        lava_queue_.clear();
        water_queued_.clear();
        lava_queued_.clear();
    }
    {
        std::lock_guard lock(gen_done_mutex_);
        gen_done_.clear();
    }
    {
        std::lock_guard lock(mesh_done_mutex_);
        mesh_done_.clear();
    }
    {
        std::lock_guard lock(remote_edits_mutex_);
        remote_edits_.clear();
    }
    pending_fluid_notifs_.clear();
    if (save_service_) {
        save_service_->flush_edits();
    }
}

void WorldManager::set_render_distance(int horizontal, int vertical) {
    horiz_range_ = std::clamp(horizontal, 2, 30);
    vert_range_ = std::clamp(vertical, 1, 6);
    last_focus_chunk_ = {INT32_MAX, INT32_MAX, INT32_MAX};
    gen_scan_needed_ = true;
    mesh_scan_needed_ = true;
}

bool WorldManager::is_initial_loading() const {
    return initial_loading_;
}

float WorldManager::initial_loading_progress() const {
    if (!initial_loading_ || initial_target_count_ == 0) return 1.0f;
    return std::clamp(float(initial_rendered_count_) / float(initial_target_count_), 0.0f, 1.0f);
}

void WorldManager::enqueue_generation(const IVec3& cpos, uint64_t epoch) {
    pool_->enqueue([this, cpos, epoch]() {
        if (world_epoch_.load(std::memory_order_acquire) != epoch) return;
        auto chunk = generator_.generate_chunk(cpos);
        if (save_service_) {
            save_service_->apply_edits(cpos, *chunk);
        }
        {
            std::lock_guard rlock(remote_edits_mutex_);
            auto rit = remote_edits_.find(cpos);
            if (rit != remote_edits_.end()) {
                for (const auto& [packed, blk] : rit->second) {
                    int lx, ly, lz;
                    unpack_remote_local(packed, lx, ly, lz);
                    chunk->set_block(lx, ly, lz, blk);
                }
            }
        }
        if (world_epoch_.load(std::memory_order_acquire) != epoch) return;
        std::lock_guard lock(gen_done_mutex_);
        gen_done_.push_back({cpos, epoch, std::move(chunk)});
    });
}

void WorldManager::enqueue_meshing(const IVec3& cpos, uint64_t epoch, uint64_t rev, const ChunkNeighbors& neighbors) {
    pool_->enqueue([this, cpos, epoch, rev, neighbors]() {
        if (world_epoch_.load(std::memory_order_acquire) != epoch) return;
        ChunkMeshBuilder builder(block_reg_);
        ChunkMeshData mesh = builder.build(neighbors);
        if (world_epoch_.load(std::memory_order_acquire) != epoch) return;
        std::lock_guard lock(mesh_done_mutex_);
        mesh_done_.push_back({cpos, epoch, rev, std::move(mesh)});
    });
}

bool WorldManager::build_neighbors_locked(const IVec3& cpos, ChunkNeighbors& out) const {
    auto center_it = chunks_.find(cpos);
    if (center_it == chunks_.end() || !center_it->second.chunk) return false;
    out.center = center_it->second.chunk;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const IVec3 np{cpos.x + dx, cpos.y + dy, cpos.z + dz};
                if (np.y < WORLD_MIN_CHUNK_Y || np.y > WORLD_MAX_CHUNK_Y) {
                    out.halo[ChunkNeighbors::halo_index(dx, dy, dz)] = nullptr;
                    continue;
                }
                auto it = chunks_.find(np);
                if (it == chunks_.end() || !it->second.chunk) {
                    return false;
                }
                out.halo[ChunkNeighbors::halo_index(dx, dy, dz)] = it->second.chunk;
            }
        }
    }
    return true;
}

void WorldManager::mark_neighbors_dirty_locked(const IVec3& cpos, int lx, int ly, int lz) {
    auto mark = [&](const IVec3& p) {
        auto it = chunks_.find(p);
        if (it != chunks_.end() && it->second.chunk) {
            it->second.mesh_dirty = true;
            it->second.revision++;
            mesh_scan_needed_ = true;
        }
    };
    mark(cpos);
    if (lx == 0) mark({cpos.x - 1, cpos.y, cpos.z});
    if (lx == Chunk::MAX_X) mark({cpos.x + 1, cpos.y, cpos.z});
    if (ly == 0) mark({cpos.x, cpos.y - 1, cpos.z});
    if (ly == Chunk::MAX_Y) mark({cpos.x, cpos.y + 1, cpos.z});
    if (lz == 0) mark({cpos.x, cpos.y, cpos.z - 1});
    if (lz == Chunk::MAX_Z) mark({cpos.x, cpos.y, cpos.z + 1});
    // Diagonal corners for AO
    if (lx == 0 && lz == 0) mark({cpos.x - 1, cpos.y, cpos.z - 1});
    if (lx == Chunk::MAX_X && lz == 0) mark({cpos.x + 1, cpos.y, cpos.z - 1});
    if (lx == 0 && lz == Chunk::MAX_Z) mark({cpos.x - 1, cpos.y, cpos.z + 1});
    if (lx == Chunk::MAX_X && lz == Chunk::MAX_Z) mark({cpos.x + 1, cpos.y, cpos.z + 1});
}

void WorldManager::update(const Vec3& focus_pos,
                          const std::function<void(const IVec3&, const ChunkMeshData&)>& on_mesh_ready,
                          const std::function<void(const IVec3&)>& on_chunk_unloaded) {
    const uint64_t epoch = world_epoch_.load(std::memory_order_acquire);
    const IVec3 focus_chunk = world_to_chunk(
        int32_t(std::floor(focus_pos.x)),
        int32_t(std::floor(focus_pos.y)),
        int32_t(std::floor(focus_pos.z)));

    auto chunk_priority = [&](const IVec3& cp) {
        const int dx = cp.x - focus_chunk.x;
        const int dy = cp.y - focus_chunk.y;
        const int dz = cp.z - focus_chunk.z;
        return dx * dx + dz * dz + dy * dy * 4;
    };

    // 1. Drain completed chunk generations
    {
        std::vector<GenResult> done;
        {
            std::lock_guard lock(gen_done_mutex_);
            done.swap(gen_done_);
        }
        std::lock_guard lock(map_mutex_);
        for (auto& g : done) {
            if (g.epoch != epoch) continue;
            auto it = chunks_.find(g.pos);
            if (it == chunks_.end()) continue;
            it->second.chunk = std::move(g.chunk);
            it->second.gen_in_flight = false;
            it->second.mesh_dirty = true;
            schedule_chunk_fluids_locked(g.pos, *it->second.chunk);
            gen_scan_needed_ = true;
            mesh_scan_needed_ = true;
        }
    }

    // 2. Drain completed meshes (respect per-frame upload budget)
    {
        std::vector<MeshResult> done;
        {
            std::lock_guard lock(mesh_done_mutex_);
            done.swap(mesh_done_);
        }

        if (done.size() > 1) {
            std::sort(done.begin(), done.end(),
                      [&](const MeshResult& a, const MeshResult& b) {
                          return chunk_priority(a.pos) < chunk_priority(b.pos);
                      });
        }

        const int max_uploads = initial_loading_ ? 48 : 16;
        const auto upload_start = std::chrono::steady_clock::now();
        int uploaded = 0;
        std::vector<MeshResult> deferred;

        std::unique_lock lock(map_mutex_);
        for (auto& m : done) {
            if (m.epoch != epoch) continue;
            auto it = chunks_.find(m.pos);
            if (it == chunks_.end()) continue;
            it->second.mesh_in_flight = false;
            if (it->second.revision != m.revision) {
                it->second.mesh_dirty = true;
                mesh_scan_needed_ = true;
                continue;
            }
            const bool over_budget = !initial_loading_ && uploaded >= 2 &&
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - upload_start).count() >= 1.5;
            if (uploaded < max_uploads && !over_budget) {
                it->second.local_torches = m.mesh.light_positions;
                if (!it->second.rendered) {
                    it->second.rendered = true;
                    ++initial_rendered_count_;
                }
                lock.unlock();
                on_mesh_ready(m.pos, m.mesh);
                lock.lock();
                ++uploaded;
            } else {
                deferred.push_back(std::move(m));
            }
        }
        if (!deferred.empty()) {
            std::lock_guard dlock(mesh_done_mutex_);
            for (auto& d : deferred) mesh_done_.push_back(std::move(d));
        }
    }

    // 3. Stream in/out chunks around focus_chunk
    {
        std::lock_guard lock(map_mutex_);
        const int data_h = horiz_range_ + 1;
        const int data_v = vert_range_ + 1;

        if (focus_chunk != last_focus_chunk_) {
            last_focus_chunk_ = focus_chunk;

            // Unload out-of-range chunks
            for (auto it = chunks_.begin(); it != chunks_.end();) {
                const int dx = it->first.x - focus_chunk.x;
                const int dz = it->first.z - focus_chunk.z;
                const int dy = std::abs(it->first.y - focus_chunk.y);
                if (dx * dx + dz * dz > (data_h + 1) * (data_h + 1) || dy > data_v + 1) {
                    if (it->second.rendered) {
                        on_chunk_unloaded(it->first);
                    }
                    it = chunks_.erase(it);
                } else {
                    ++it;
                }
            }

            // Register needed chunks in range (dispatched incrementally by distance)
            size_t visible_count = 0;
            for (int dy = -data_v; dy <= data_v; ++dy) {
                const int cy = focus_chunk.y + dy;
                if (cy < WORLD_MIN_CHUNK_Y || cy > WORLD_MAX_CHUNK_Y) continue;
                for (int dz = -data_h; dz <= data_h; ++dz) {
                    for (int dx = -data_h; dx <= data_h; ++dx) {
                        const int dist2 = dx * dx + dz * dz;
                        if (dist2 > data_h * data_h) continue;
                        if (dist2 <= horiz_range_ * horiz_range_ && std::abs(dy) <= vert_range_) {
                            ++visible_count;
                        }
                        const IVec3 cp{focus_chunk.x + dx, cy, focus_chunk.z + dz};
                        chunks_.try_emplace(cp);
                    }
                }
            }

            if (initial_loading_ && initial_target_count_ == 0) {
                initial_target_count_ = std::min<size_t>(visible_count, 64);
            }
            gen_scan_needed_ = true;
            mesh_scan_needed_ = true;
        }

        // 3b. Dispatch chunk generation prioritized by distance to player (throttled so distant chunks never clog the pool)
        if (gen_scan_needed_) {
            int gen_in_flight_count = 0;
            std::vector<std::pair<int, IVec3>> to_gen;
            for (const auto& [cp, slot] : chunks_) {
                if (slot.gen_in_flight) {
                    ++gen_in_flight_count;
                } else if (!slot.chunk) {
                    to_gen.emplace_back(chunk_priority(cp), cp);
                }
            }
            const int max_gen_in_flight = initial_loading_ ? 48 : 24;
            const int budget = std::max(0, max_gen_in_flight - gen_in_flight_count);
            if (budget > 0 && !to_gen.empty()) {
                const size_t count = std::min<size_t>(size_t(budget), to_gen.size());
                if (to_gen.size() > count) {
                    std::partial_sort(to_gen.begin(), to_gen.begin() + ptrdiff_t(count), to_gen.end(),
                                      [](const auto& a, const auto& b) { return a.first < b.first; });
                } else {
                    std::sort(to_gen.begin(), to_gen.end(),
                              [](const auto& a, const auto& b) { return a.first < b.first; });
                }
                for (size_t i = 0; i < count; ++i) {
                    const IVec3& cp = to_gen[i].second;
                    chunks_[cp].gen_in_flight = true;
                    enqueue_generation(cp, epoch);
                }
                if (to_gen.size() <= count) {
                    gen_scan_needed_ = false;
                }
            } else if (to_gen.empty()) {
                gen_scan_needed_ = false;
            }
        }

        // 4. Dispatch meshing for visible chunks whose halo is ready (with backpressure so RAM never balloons)
        if (mesh_scan_needed_) {
            size_t pending_done = 0;
            {
                std::lock_guard dlock(mesh_done_mutex_);
                pending_done = mesh_done_.size();
            }
            const size_t max_mesh_backlog = initial_loading_ ? 96 : 32;
            if (pending_done < max_mesh_backlog) {
                int mesh_in_flight_count = 0;
                std::vector<std::pair<int, IVec3>> to_mesh;
                for (auto& [cp, slot] : chunks_) {
                    if (slot.mesh_in_flight) {
                        ++mesh_in_flight_count;
                        continue;
                    }
                    if (!slot.chunk || !slot.mesh_dirty) continue;
                    const int dx = cp.x - focus_chunk.x;
                    const int dz = cp.z - focus_chunk.z;
                    const int dy = std::abs(cp.y - focus_chunk.y);
                    if (dx * dx + dz * dz > horiz_range_ * horiz_range_ || dy > vert_range_) continue;
                    to_mesh.emplace_back(dx * dx + dz * dz + dy * dy * 4, cp);
                }

                if (to_mesh.empty()) {
                    mesh_scan_needed_ = false;
                } else {
                    const int max_in_flight = initial_loading_ ? 48 : 16;
                    const int max_dispatch = std::min<int>(
                        std::max(0, max_in_flight - mesh_in_flight_count),
                        int(max_mesh_backlog - pending_done));
                    if (max_dispatch > 0) {
                        if (to_mesh.size() > size_t(max_dispatch) * 2) {
                            std::partial_sort(to_mesh.begin(), to_mesh.begin() + ptrdiff_t(max_dispatch) * 2, to_mesh.end(),
                                              [](const auto& a, const auto& b) { return a.first < b.first; });
                        } else {
                            std::sort(to_mesh.begin(), to_mesh.end(),
                                      [](const auto& a, const auto& b) { return a.first < b.first; });
                        }

                        int dispatched = 0;
                        for (const auto& [d, cp] : to_mesh) {
                            if (dispatched >= max_dispatch) break;
                            ChunkNeighbors neighbors;
                            if (!build_neighbors_locked(cp, neighbors)) continue;
                            auto& slot = chunks_[cp];
                            slot.mesh_dirty = false;
                            slot.mesh_in_flight = true;
                            enqueue_meshing(cp, epoch, slot.revision, neighbors);
                            ++dispatched;
                        }
                        if (dispatched == int(to_mesh.size())) {
                            mesh_scan_needed_ = false;
                        }
                    }
                }
            }
        }

        if (initial_loading_ && initial_rendered_count_ >= initial_target_count_) {
            initial_loading_ = false;
        }
        if (!initial_loading_ && fluid_sim_enabled_) {
            tick_fluids_locked();
        }
    }

    if (!pending_fluid_notifs_.empty()) {
        std::vector<BlockEditEntry> notifs;
        notifs.swap(pending_fluid_notifs_);
        if (on_block_changed_) {
            for (const auto& n : notifs) {
                on_block_changed_(n.wx, n.wy, n.wz, n.block);
            }
        }
    }
}

voxel::Block WorldManager::get_block(int32_t wx, int32_t wy, int32_t wz) const {
    const IVec3 cp = world_to_chunk(wx, wy, wz);
    const int lx = wx - cp.x * Chunk::SIZE_X;
    const int ly = wy - cp.y * Chunk::SIZE_Y;
    const int lz = wz - cp.z * Chunk::SIZE_Z;
    std::lock_guard lock(map_mutex_);
    auto it = chunks_.find(cp);
    if (it == chunks_.end() || !it->second.chunk) return 0;
    return it->second.chunk->get_block(lx, ly, lz);
}

bool WorldManager::collides_aabb(int32_t min_x, int32_t max_x,
                                 int32_t min_y, int32_t max_y,
                                 int32_t min_z, int32_t max_z) const {
    std::lock_guard lock(map_mutex_);
    IVec3 cached_cp{INT32_MAX, INT32_MAX, INT32_MAX};
    const Chunk* cached_chunk = nullptr;

    for (int32_t y = min_y; y <= max_y; ++y) {
        const int cy = floor_div(y, Chunk::SIZE_Y);
        const int ly = y - cy * Chunk::SIZE_Y;
        for (int32_t z = min_z; z <= max_z; ++z) {
            const int cz = floor_div(z, Chunk::SIZE_Z);
            const int lz = z - cz * Chunk::SIZE_Z;
            for (int32_t x = min_x; x <= max_x; ++x) {
                const int cx = floor_div(x, Chunk::SIZE_X);
                const int lx = x - cx * Chunk::SIZE_X;
                const IVec3 cp{cx, cy, cz};
                if (cp != cached_cp) {
                    cached_cp = cp;
                    auto it = chunks_.find(cp);
                    cached_chunk = (it != chunks_.end() && it->second.chunk) ? it->second.chunk.get() : nullptr;
                }
                if (cached_chunk && voxel::is_collidable(cached_chunk->get_block(lx, ly, lz))) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool WorldManager::set_block(int32_t wx, int32_t wy, int32_t wz, voxel::Block block) {
    const IVec3 cp = world_to_chunk(wx, wy, wz);
    if (cp.y < WORLD_MIN_CHUNK_Y || cp.y > WORLD_MAX_CHUNK_Y) return false;
    if (wy <= WORLD_BEDROCK_Y) return false;
    const int lx = wx - cp.x * Chunk::SIZE_X;
    const int ly = wy - cp.y * Chunk::SIZE_Y;
    const int lz = wz - cp.z * Chunk::SIZE_Z;

    {
        std::lock_guard lock(map_mutex_);
        auto it = chunks_.find(cp);
        if (it == chunks_.end() || !it->second.chunk) return false;
        it->second.chunk->set_block(lx, ly, lz, block);
        mark_neighbors_dirty_locked(cp, lx, ly, lz);
        if (fluid_sim_enabled_) {
            schedule_fluid_locked(wx, wy, wz);
            schedule_fluid_neighbors_locked(wx, wy, wz);
        }
    }

    if (save_service_) {
        save_service_->record_edit(cp, lx, ly, lz, block);
    } else {
        std::lock_guard rlock(remote_edits_mutex_);
        remote_edits_[cp][pack_remote_local(lx, ly, lz)] = block;
    }
    if (on_block_changed_) {
        on_block_changed_(wx, wy, wz, block);
    }
    return true;
}

void WorldManager::apply_remote_block(int32_t wx, int32_t wy, int32_t wz, voxel::Block block) {
    const IVec3 cp = world_to_chunk(wx, wy, wz);
    if (cp.y < WORLD_MIN_CHUNK_Y || cp.y > WORLD_MAX_CHUNK_Y) return;
    if (wy <= WORLD_BEDROCK_Y) return;
    const int lx = wx - cp.x * Chunk::SIZE_X;
    const int ly = wy - cp.y * Chunk::SIZE_Y;
    const int lz = wz - cp.z * Chunk::SIZE_Z;

    if (save_service_) {
        save_service_->record_edit(cp, lx, ly, lz, block);
    } else {
        std::lock_guard rlock(remote_edits_mutex_);
        remote_edits_[cp][pack_remote_local(lx, ly, lz)] = block;
    }

    std::lock_guard lock(map_mutex_);
    auto it = chunks_.find(cp);
    if (it != chunks_.end() && it->second.chunk) {
        it->second.chunk->set_block(lx, ly, lz, block);
        mark_neighbors_dirty_locked(cp, lx, ly, lz);
        if (fluid_sim_enabled_) {
            schedule_fluid_locked(wx, wy, wz);
            schedule_fluid_neighbors_locked(wx, wy, wz);
        }
    }
}

void WorldManager::set_block_change_callback(std::function<void(int32_t, int32_t, int32_t, voxel::Block)> cb) {
    on_block_changed_ = std::move(cb);
}

std::vector<BlockEditEntry> WorldManager::export_all_edits() const {
    if (save_service_) {
        return save_service_->export_all_edits();
    }
    std::lock_guard rlock(remote_edits_mutex_);
    std::vector<BlockEditEntry> out;
    for (const auto& [cpos, cmap] : remote_edits_) {
        for (const auto& [packed, blk] : cmap) {
            int lx, ly, lz;
            unpack_remote_local(packed, lx, ly, lz);
            out.push_back({
                cpos.x * Chunk::SIZE_X + lx,
                cpos.y * Chunk::SIZE_Y + ly,
                cpos.z * Chunk::SIZE_Z + lz,
                blk
            });
        }
    }
    return out;
}

bool WorldManager::is_water_at(const Vec3& pos) const {
    const int32_t wx = int32_t(std::floor(pos.x));
    const int32_t wy = int32_t(std::floor(pos.y));
    const int32_t wz = int32_t(std::floor(pos.z));
    return voxel::type(get_block(wx, wy, wz)) == voxel::block_ids::water;
}

bool WorldManager::is_ocean_at(const Vec3& pos) const {
    const int32_t wx = int32_t(std::floor(pos.x));
    const int32_t wy = int32_t(std::floor(pos.y));
    const int32_t wz = int32_t(std::floor(pos.z));
    return voxel::has_flag(get_block(wx, wy, wz), voxel::BLOCK_FLAG_OCEAN);
}

int32_t WorldManager::find_spawn_y(int32_t wx, int32_t wz) const {
    auto col = generator_.sample_column(wx, wz);
    return std::max(col.surface_height, col.water_level) + 2;
}

std::string WorldManager::biome_name_at(int32_t wx, int32_t wz) const {
    auto info = generator_.query_biome(wx, wz);
    return info.definition ? info.definition->name : "unknown";
}

RaycastHit WorldManager::raycast(const Vec3& origin, const Vec3& dir, float max_dist) const {
    Vec3 d = glm::normalize(dir);
    int32_t x = int32_t(std::floor(origin.x));
    int32_t y = int32_t(std::floor(origin.y));
    int32_t z = int32_t(std::floor(origin.z));

    const int32_t step_x = d.x > 0 ? 1 : (d.x < 0 ? -1 : 0);
    const int32_t step_y = d.y > 0 ? 1 : (d.y < 0 ? -1 : 0);
    const int32_t step_z = d.z > 0 ? 1 : (d.z < 0 ? -1 : 0);

    const float inf = 1e30f;
    const float t_delta_x = (step_x != 0) ? std::abs(1.0f / d.x) : inf;
    const float t_delta_y = (step_y != 0) ? std::abs(1.0f / d.y) : inf;
    const float t_delta_z = (step_z != 0) ? std::abs(1.0f / d.z) : inf;

    float t_max_x = (step_x > 0) ? (float(x + 1) - origin.x) * t_delta_x : (origin.x - float(x)) * t_delta_x;
    float t_max_y = (step_y > 0) ? (float(y + 1) - origin.y) * t_delta_y : (origin.y - float(y)) * t_delta_y;
    float t_max_z = (step_z > 0) ? (float(z + 1) - origin.z) * t_delta_z : (origin.z - float(z)) * t_delta_z;
    if (step_x == 0) t_max_x = inf;
    if (step_y == 0) t_max_y = inf;
    if (step_z == 0) t_max_z = inf;

    IVec3 normal{0};
    float dist = 0.0f;

    std::lock_guard lock(map_mutex_);
    IVec3 cached_cp{INT32_MAX, INT32_MAX, INT32_MAX};
    const Chunk* cached_chunk = nullptr;

    while (dist <= max_dist) {
        const IVec3 cp = world_to_chunk(x, y, z);
        if (cp != cached_cp) {
            cached_cp = cp;
            auto it = chunks_.find(cp);
            cached_chunk = (it != chunks_.end() && it->second.chunk) ? it->second.chunk.get() : nullptr;
        }
        const voxel::Block blk = cached_chunk
            ? cached_chunk->get_block(x - cp.x * Chunk::SIZE_X,
                                      y - cp.y * Chunk::SIZE_Y,
                                      z - cp.z * Chunk::SIZE_Z)
            : 0;
        if (!voxel::is_air(blk) && voxel::type(blk) != voxel::block_ids::water) {
            return RaycastHit{true, {x, y, z}, normal, blk, dist};
        }
        if (t_max_x < t_max_y) {
            if (t_max_x < t_max_z) {
                dist = t_max_x;
                t_max_x += t_delta_x;
                x += step_x;
                normal = {-step_x, 0, 0};
            } else {
                dist = t_max_z;
                t_max_z += t_delta_z;
                z += step_z;
                normal = {0, 0, -step_z};
            }
        } else {
            if (t_max_y < t_max_z) {
                dist = t_max_y;
                t_max_y += t_delta_y;
                y += step_y;
                normal = {0, -step_y, 0};
            } else {
                dist = t_max_z;
                t_max_z += t_delta_z;
                z += step_z;
                normal = {0, 0, -step_z};
            }
        }
    }
    return {};
}

std::vector<Vec3> WorldManager::gather_nearby_torches(const Vec3& center, float max_dist) const {
    std::vector<std::pair<float, Vec3>> found;
    const float max_d2 = max_dist * max_dist;
    const IVec3 center_cp = world_to_chunk(
        int32_t(std::floor(center.x)),
        int32_t(std::floor(center.y)),
        int32_t(std::floor(center.z)));
    const int rxz = int(std::ceil(max_dist / float(Chunk::SIZE_X))) + 1;
    const int ry = int(std::ceil(max_dist / float(Chunk::SIZE_Y))) + 1;

    std::lock_guard lock(map_mutex_);
    for (int dy = -ry; dy <= ry; ++dy) {
        const int cy = center_cp.y + dy;
        if (cy < WORLD_MIN_CHUNK_Y || cy > WORLD_MAX_CHUNK_Y) continue;
        for (int dz = -rxz; dz <= rxz; ++dz) {
            for (int dx = -rxz; dx <= rxz; ++dx) {
                const IVec3 cp{center_cp.x + dx, cy, center_cp.z + dz};
                auto it = chunks_.find(cp);
                if (it == chunks_.end() || it->second.local_torches.empty()) continue;
                const Vec3 base(cp.x * Chunk::SIZE_X, cp.y * Chunk::SIZE_Y, cp.z * Chunk::SIZE_Z);
                for (const auto& lt : it->second.local_torches) {
                    Vec3 wp = base + lt;
                    Vec3 diff = wp - center;
                    float d2 = glm::dot(diff, diff);
                    if (d2 <= max_d2) {
                        found.emplace_back(d2, wp);
                    }
                }
            }
        }
    }
    const size_t keep = std::min<size_t>(found.size(), 16);
    if (found.size() > keep) {
        std::partial_sort(found.begin(), found.begin() + ptrdiff_t(keep), found.end(),
                          [](const auto& a, const auto& b) { return a.first < b.first; });
    } else {
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    }
    std::vector<Vec3> out;
    out.reserve(keep);
    for (size_t i = 0; i < keep; ++i) {
        out.push_back(found[i].second);
    }
    return out;
}

voxel::Block WorldManager::get_block_locked(int32_t wx, int32_t wy, int32_t wz) const {
    const IVec3 cp = world_to_chunk(wx, wy, wz);
    if (cp.y < WORLD_MIN_CHUNK_Y || cp.y > WORLD_MAX_CHUNK_Y) return 0;
    auto it = chunks_.find(cp);
    if (it == chunks_.end() || !it->second.chunk) return 0;
    return it->second.chunk->get_block(
        wx - cp.x * Chunk::SIZE_X, wy - cp.y * Chunk::SIZE_Y, wz - cp.z * Chunk::SIZE_Z);
}

bool WorldManager::set_block_locked(int32_t wx, int32_t wy, int32_t wz, voxel::Block block) {
    const IVec3 cp = world_to_chunk(wx, wy, wz);
    if (cp.y < WORLD_MIN_CHUNK_Y || cp.y > WORLD_MAX_CHUNK_Y) return false;
    if (wy <= WORLD_BEDROCK_Y) return false;
    auto it = chunks_.find(cp);
    if (it == chunks_.end() || !it->second.chunk) return false;
    const int lx = wx - cp.x * Chunk::SIZE_X;
    const int ly = wy - cp.y * Chunk::SIZE_Y;
    const int lz = wz - cp.z * Chunk::SIZE_Z;
    it->second.chunk->set_block(lx, ly, lz, block);
    mark_neighbors_dirty_locked(cp, lx, ly, lz);
    if (save_service_) {
        save_service_->record_edit(cp, lx, ly, lz, block);
    }
    if (on_block_changed_) {
        pending_fluid_notifs_.push_back({wx, wy, wz, block});
    }
    return true;
}

void WorldManager::schedule_fluid_locked(int32_t wx, int32_t wy, int32_t wz) {
    const voxel::Block b = get_block_locked(wx, wy, wz);
    const uint16_t id = voxel::type(b);
    const IVec3 p{wx, wy, wz};
    if (id == voxel::block_ids::water) {
        if (water_queued_.insert(p).second) {
            water_queue_.push_back(p);
        }
    } else if (id == voxel::block_ids::lava) {
        if (lava_queued_.insert(p).second) {
            lava_queue_.push_back(p);
        }
    }
}

void WorldManager::schedule_chunk_fluids_locked(const IVec3& cp, const Chunk& chunk) {
    const int32_t ox = cp.x * Chunk::SIZE_X;
    const int32_t oy = cp.y * Chunk::SIZE_Y;
    const int32_t oz = cp.z * Chunk::SIZE_Z;
    auto is_replaceable = [](voxel::Block b) {
        return voxel::is_air(b) || (!voxel::is_collidable(b) && !voxel::is_fluid(b));
    };
    auto neighbor_at = [&](int x, int y, int z) -> voxel::Block {
        if (x >= 0 && x < Chunk::SIZE_X &&
            y >= 0 && y < Chunk::SIZE_Y &&
            z >= 0 && z < Chunk::SIZE_Z) {
            return chunk.get_block(x, y, z);
        }
        const IVec3 ncp = world_to_chunk(ox + x, oy + y, oz + z);
        auto it = chunks_.find(ncp);
        if (it == chunks_.end() || !it->second.chunk) {
            return voxel::make_block(voxel::block_ids::stone);
        }
        return it->second.chunk->get_block(
            ox + x - ncp.x * Chunk::SIZE_X,
            oy + y - ncp.y * Chunk::SIZE_Y,
            oz + z - ncp.z * Chunk::SIZE_Z);
    };
    for (int z = 0; z < Chunk::SIZE_Z; ++z) {
        for (int y = 0; y < Chunk::SIZE_Y; ++y) {
            for (int x = 0; x < Chunk::SIZE_X; ++x) {
                if (voxel::type(chunk.get_block(x, y, z)) != voxel::block_ids::water) continue;
                const bool can_flow =
                    is_replaceable(neighbor_at(x, y - 1, z)) ||
                    is_replaceable(neighbor_at(x + 1, y, z)) ||
                    is_replaceable(neighbor_at(x - 1, y, z)) ||
                    is_replaceable(neighbor_at(x, y, z + 1)) ||
                    is_replaceable(neighbor_at(x, y, z - 1));
                if (can_flow) {
                    schedule_fluid_locked(ox + x, oy + y, oz + z);
                }
            }
        }
    }
}

void WorldManager::schedule_fluid_neighbors_locked(int32_t wx, int32_t wy, int32_t wz) {
    static constexpr int dirs[6][3] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
    };
    for (const auto& d : dirs) {
        schedule_fluid_locked(wx + d[0], wy + d[1], wz + d[2]);
    }
}

void WorldManager::tick_fluids_locked() {
    const auto now = std::chrono::steady_clock::now();

    if (!water_queue_.empty()) {
        if (last_water_tick_.time_since_epoch().count() == 0 ||
            std::chrono::duration<double>(now - last_water_tick_).count() >= 0.20) {
            last_water_tick_ = now;
            const size_t count = std::min<size_t>(water_queue_.size(), 1024);
            for (size_t i = 0; i < count; ++i) {
                const IVec3 pos = water_queue_.front();
                water_queue_.pop_front();
                water_queued_.erase(pos);
                step_fluid_locked(pos, voxel::block_ids::water);
            }
        }
    }

    if (!lava_queue_.empty()) {
        if (last_lava_tick_.time_since_epoch().count() == 0 ||
            std::chrono::duration<double>(now - last_lava_tick_).count() >= 1.00) {
            last_lava_tick_ = now;
            const size_t count = std::min<size_t>(lava_queue_.size(), 128);
            for (size_t i = 0; i < count; ++i) {
                const IVec3 pos = lava_queue_.front();
                lava_queue_.pop_front();
                lava_queued_.erase(pos);
                step_fluid_locked(pos, voxel::block_ids::lava);
            }
        }
    }
}

void WorldManager::step_fluid_locked(const IVec3& pos, uint16_t fluid_id) {
    const voxel::Block cur = get_block_locked(pos.x, pos.y, pos.z);
    if (voxel::type(cur) != fluid_id) return;

    const int max_level = (fluid_id == voxel::block_ids::water) ? 7 : 3;
    const uint8_t level = voxel::fluid_level(cur);
    const voxel::Block above = get_block_locked(pos.x, pos.y + 1, pos.z);
    const voxel::Block below = get_block_locked(pos.x, pos.y - 1, pos.z);

    auto is_replaceable = [](voxel::Block b) {
        return voxel::is_air(b) || voxel::is_crossed(b);
    };

    auto make_fluid_block = [&](uint8_t lvl) -> voxel::Block {
        voxel::Block b = voxel::make_block(fluid_id);
        if (fluid_id == voxel::block_ids::water) b |= voxel::BLOCK_FLAG_TRANSPARENT;
        return voxel::with_fluid_level(b, lvl);
    };

    static constexpr int hdirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};

    // 1. Water + Lava interaction -> Obsidian (lava source) / Stone (flowing lava)
    if (fluid_id == voxel::block_ids::lava) {
        bool touches_water = (voxel::type(above) == voxel::block_ids::water);
        for (const auto& d : hdirs) {
            if (voxel::type(get_block_locked(pos.x + d[0], pos.y, pos.z + d[1])) == voxel::block_ids::water) {
                touches_water = true;
                break;
            }
        }
        if (touches_water) {
            const uint16_t solid_id = (level == 0) ? voxel::block_ids::obsidian : voxel::block_ids::stone;
            set_block_locked(pos.x, pos.y, pos.z, voxel::make_block(solid_id));
            schedule_fluid_neighbors_locked(pos.x, pos.y, pos.z);
            return;
        }
    } else {
        auto quench_lava = [&](int32_t lx, int32_t ly, int32_t lz) {
            const voxel::Block lb = get_block_locked(lx, ly, lz);
            if (voxel::type(lb) == voxel::block_ids::lava) {
                const uint16_t solid_id = (voxel::fluid_level(lb) == 0) ? voxel::block_ids::obsidian : voxel::block_ids::stone;
                set_block_locked(lx, ly, lz, voxel::make_block(solid_id));
                schedule_fluid_neighbors_locked(lx, ly, lz);
            }
        };
        quench_lava(pos.x, pos.y - 1, pos.z);
        for (const auto& d : hdirs) quench_lava(pos.x + d[0], pos.y, pos.z + d[1]);
    }

    // 2. Infinite water source: >= 2 adjacent water sources over solid/source water
    if (fluid_id == voxel::block_ids::water && level > 0) {
        int adj_sources = 0;
        for (const auto& d : hdirs) {
            const voxel::Block nb = get_block_locked(pos.x + d[0], pos.y, pos.z + d[1]);
            if (voxel::type(nb) == voxel::block_ids::water && voxel::fluid_level(nb) == 0) {
                ++adj_sources;
            }
        }
        const bool supported = voxel::is_collidable(below) ||
            (voxel::type(below) == voxel::block_ids::water && voxel::fluid_level(below) == 0);
        if (adj_sources >= 2 && supported) {
            set_block_locked(pos.x, pos.y, pos.z, make_fluid_block(0));
            schedule_fluid_locked(pos.x, pos.y, pos.z);
            schedule_fluid_neighbors_locked(pos.x, pos.y, pos.z);
            return;
        }
    }

    // 3. Decay / update level for flowing fluid
    uint8_t active_level = level;
    if (level > 0) {
        int expected = max_level + 1;
        if (voxel::type(above) == fluid_id) {
            expected = 1;
        } else {
            for (const auto& d : hdirs) {
                const voxel::Block nb = get_block_locked(pos.x + d[0], pos.y, pos.z + d[1]);
                if (voxel::type(nb) == fluid_id) {
                    expected = std::min(expected, int(voxel::fluid_level(nb)) + 1);
                }
            }
        }
        if (expected > max_level) {
            set_block_locked(pos.x, pos.y, pos.z, 0);
            schedule_fluid_neighbors_locked(pos.x, pos.y, pos.z);
            return;
        }
        if (expected != int(level)) {
            active_level = static_cast<uint8_t>(expected);
            set_block_locked(pos.x, pos.y, pos.z, make_fluid_block(active_level));
            schedule_fluid_locked(pos.x, pos.y, pos.z);
            schedule_fluid_neighbors_locked(pos.x, pos.y, pos.z);
            return;
        }
    }

    // 4. Flow downward if space below is air or replaceable plant
    if (pos.y > WORLD_BEDROCK_Y + 1 && is_replaceable(below)) {
        set_block_locked(pos.x, pos.y - 1, pos.z, make_fluid_block(1));
        schedule_fluid_locked(pos.x, pos.y - 1, pos.z);
        schedule_fluid_neighbors_locked(pos.x, pos.y - 1, pos.z);
        return;
    }

    // 5. Spread horizontally when resting on solid or same fluid
    const bool can_spread_from_here = (voxel::type(below) == fluid_id)
        ? (active_level == 0)
        : !is_replaceable(below);
    if (!can_spread_from_here || active_level >= max_level) return;

    // Minecraft-style drop-off pathfinding (up to 4 blocks)
    auto find_drop_dist = [&](int dx, int dz) -> int {
        for (int step = 1; step <= 4; ++step) {
            const int32_t sx = pos.x + dx * step;
            const int32_t sz = pos.z + dz * step;
            const voxel::Block sb = get_block_locked(sx, pos.y, sz);
            if (!is_replaceable(sb) && voxel::type(sb) != fluid_id) return 99;
            const voxel::Block sbelow = get_block_locked(sx, pos.y - 1, sz);
            if (is_replaceable(sbelow)) return step;
        }
        return 99;
    };

    int dir_dist[4]{99, 99, 99, 99};
    int best_dist = 99;
    for (int i = 0; i < 4; ++i) {
        const voxel::Block nb = get_block_locked(pos.x + hdirs[i][0], pos.y, pos.z + hdirs[i][1]);
        if (is_replaceable(nb)) {
            dir_dist[i] = find_drop_dist(hdirs[i][0], hdirs[i][1]);
            best_dist = std::min(best_dist, dir_dist[i]);
        }
    }

    const uint8_t next_lvl = static_cast<uint8_t>(active_level + 1);
    for (int i = 0; i < 4; ++i) {
        if (best_dist < 99 && dir_dist[i] > best_dist) continue;
        const int32_t nx = pos.x + hdirs[i][0];
        const int32_t nz = pos.z + hdirs[i][1];
        const voxel::Block nb = get_block_locked(nx, pos.y, nz);
        if (is_replaceable(nb)) {
            set_block_locked(nx, pos.y, nz, make_fluid_block(next_lvl));
            schedule_fluid_locked(nx, pos.y, nz);
            schedule_fluid_neighbors_locked(nx, pos.y, nz);
        }
    }
}

} // namespace vox
