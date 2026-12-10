#include "game/audio.h"
#include "game/day_night.h"
#include "game/entities.h"
#include "game/inventory.h"
#include "game/player.h"
#include "game/settings.h"
#include "render/renderer.h"
#include "world/biome_registry.h"
#include "world/block_registry.h"
#include "world/world_manager.h"
#include "world/world_save.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

enum class AppState {
    MAIN_MENU,
    WORLD_SELECT,
    CREATE_WORLD,
    PLAYING,
    PAUSED,
    SETTINGS
};

struct Button {
    float x, y, w, h;
    std::string label;
    bool contains(float mx, float my) const {
        return mx >= x && mx <= x + w && my >= y && my <= y + h;
    }
};

struct ChestData {
    vox::IVec3 position{0};
    std::array<vox::InventorySlot, 27> slots{};
};

struct FurnaceData {
    vox::IVec3 position{0};
    vox::InventorySlot input;
    vox::InventorySlot fuel;
    vox::InventorySlot output;
    float cook_progress = 0.0f;
    float burn_time = 0.0f;
    float burn_total = 0.0f;
};

uint16_t furnace_result(uint16_t item_id) {
    using namespace vox;
    if (item_id == item_ids::raw_iron) return item_ids::iron_ingot;
    if (item_id == item_ids::raw_gold) return item_ids::gold_ingot;
    if (item_id == item_ids::raw_copper) return item_ids::copper_ingot;
    if (item_id == item_ids::beef_raw) return item_ids::beef_cooked;
    if (item_id == item_ids::porkchop_raw) return item_ids::porkchop_cooked;
    if (item_id == item_ids::mutton_raw) return item_ids::mutton_cooked;
    if (item_id == item_ids::chicken_raw) return item_ids::chicken_cooked;
    if (item_id == item_ids::fish_raw) return item_ids::fish_cooked;
    return 0;
}

bool is_furnace_fuel(uint16_t item_id) {
    return item_id == vox::item_ids::coal;
}

bool recipe_requires_table(uint16_t id) {
    using namespace vox;
    switch (id) {
        case item_ids::wood_pickaxe: case item_ids::wood_axe: case item_ids::wood_shovel: case item_ids::wood_sword:
        case item_ids::stone_pickaxe: case item_ids::stone_axe: case item_ids::stone_shovel: case item_ids::stone_sword:
        case item_ids::iron_pickaxe: case item_ids::iron_axe: case item_ids::iron_shovel: case item_ids::iron_sword:
        case item_ids::diamond_pickaxe: case item_ids::diamond_axe: case item_ids::diamond_shovel: case item_ids::diamond_sword:
        case item_ids::leather_helmet: case item_ids::leather_chestplate: case item_ids::leather_leggings: case item_ids::leather_boots:
        case item_ids::iron_helmet: case item_ids::iron_chestplate: case item_ids::iron_leggings: case item_ids::iron_boots:
        case item_ids::diamond_helmet: case item_ids::diamond_chestplate: case item_ids::diamond_leggings: case item_ids::diamond_boots:
        case voxel::block_ids::bed: case voxel::block_ids::chest: case voxel::block_ids::furnace:
            return true;
        default:
            return false;
    }
}

void draw_button(vox::Renderer& r, const Button& b, float mx, float my, bool active = false) {
    bool hover = b.contains(mx, my);
    vox::Vec4 bg = active ? vox::Vec4(0.24f, 0.45f, 0.72f, 0.92f)
                          : (hover ? vox::Vec4(0.22f, 0.27f, 0.35f, 0.92f)
                                   : vox::Vec4(0.13f, 0.16f, 0.22f, 0.88f));
    vox::Vec4 border = hover ? vox::Vec4(0.68f, 0.82f, 1.0f, 0.95f) : vox::Vec4(0.35f, 0.42f, 0.52f, 0.85f);
    r.draw_rect(b.x, b.y, b.w, b.h, bg);
    r.draw_rect_outline(b.x, b.y, b.w, b.h, 2.0f, border);
    float tw = r.measure_text(b.label, 1.0f);
    float th = r.font_line_height(1.0f);
    r.draw_text(b.x + (b.w - tw) * 0.5f, b.y + (b.h - th) * 0.5f, b.label, vox::Vec4(0.95f, 0.97f, 1.0f, 1.0f), 1.0f);
}

std::string resolve_dir(const std::string& local_rel, const std::string& marker_file, const std::string& compile_def) {
    if (std::filesystem::exists(local_rel + "/" + marker_file)) return local_rel;
    return compile_def;
}

} // namespace

int main(int argc, char** argv) {
    bool headless_smoke = false;
    bool headless_bench = false;
    bool headless_walk = false;
    bool headless_profile = false;
    int profile_horiz = 16;
    int profile_vert = 4;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--smoke") headless_smoke = true;
        if (std::string(argv[i]) == "--bench") headless_bench = true;
        if (std::string(argv[i]) == "--walk") headless_walk = true;
        if (std::string(argv[i]) == "--profile") {
            headless_profile = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') profile_horiz = std::stoi(argv[++i]);
            if (i + 1 < argc && argv[i + 1][0] != '-') profile_vert = std::stoi(argv[++i]);
        }
    }

    if (headless_profile) {
        using clock = std::chrono::steady_clock;
        auto ms_since = [](clock::time_point t0) {
            return std::chrono::duration<double, std::milli>(clock::now() - t0).count();
        };
        auto read_rss_mb = []() -> double {
#ifdef __linux__
            std::ifstream f("/proc/self/status");
            std::string line;
            while (std::getline(f, line)) {
                if (line.rfind("VmRSS:", 0) == 0) {
                    size_t kb = 0;
                    std::sscanf(line.c_str() + 6, "%zu", &kb);
                    return double(kb) / 1024.0;
                }
            }
#endif
            return 0.0;
        };

        const std::string p_assets = resolve_dir("assets", "data/block_registry.generated.json", GAME_ASSETS_DIR);
        auto p_block_reg = vox::BlockRegistry::load(p_assets);
        auto p_biome_reg = vox::BiomeRegistry::load(p_assets + "/data/biome_registry.json");

        std::cout << "=== ISOLATED PIPELINE PROFILE (horiz=" << profile_horiz << ", vert=" << profile_vert << ") ===\n";
        std::cout << "sizeof(Chunk)=" << sizeof(vox::Chunk)
                  << " B, sizeof(VoxelVertex)=" << sizeof(vox::VoxelVertex)
                  << " B, sizeof(SectionDrawMeta)=" << sizeof(vox::SectionDrawMeta) << " B\n";
        double rss0 = read_rss_mb();

        // Test 1: Multi-thread vs Single-thread WorldGenerator scalability (lock contention check)
        {
            vox::WorldGenerator gen;
            gen.configure(1337, p_biome_reg);
            std::vector<vox::IVec3> coords;
            for (int cy = -1; cy <= 2; ++cy)
                for (int cz = -5; cz <= 5; ++cz)
                    for (int cx = -5; cx <= 5; ++cx)
                        coords.push_back({cx, cy, cz}); // 484 chunks

            auto t1s = clock::now();
            size_t empty_c = 0;
            for (const auto& c : coords) {
                auto ch = gen.generate_chunk(c);
                if (ch->is_empty()) ++empty_c;
            }
            double st_ms = ms_since(t1s);

            gen.configure(1337, p_biome_reg); // clear caches
            const size_t nthreads = std::max<size_t>(2, std::thread::hardware_concurrency() - 1);
            vox::ThreadPool tp(nthreads);
            std::atomic<size_t> done_cnt{0};
            auto t1m = clock::now();
            for (const auto& c : coords) {
                tp.enqueue([&, c]() {
                    auto ch = gen.generate_chunk(c);
                    (void)ch;
                    done_cnt.fetch_add(1, std::memory_order_release);
                });
            }
            while (done_cnt.load(std::memory_order_acquire) < coords.size()) {
                std::this_thread::yield();
            }
            double mt_ms = ms_since(t1m);
            double speedup = st_ms / std::max(mt_ms, 0.001);
            std::cout << "\n[1] Thread Scaling (484 chunks, " << nthreads << " workers):\n"
                      << "  1-thread: " << st_ms << " ms (" << (st_ms / coords.size()) << " ms/chunk)\n"
                      << "  " << nthreads << "-thread: " << mt_ms << " ms (" << (mt_ms / coords.size()) << " ms/chunk)\n"
                      << "  Speedup:  " << speedup << "x (ideal " << nthreads << "x, efficiency "
                      << (100.0 * speedup / double(nthreads)) << "%)\n"
                      << "  Empty chunks in test: " << empty_c << "/" << coords.size()
                      << " (" << (100.0 * double(empty_c) / double(coords.size())) << "%)\n";
        }

        // Test 2: Full WorldManager streaming + RAM footprint + Culling/Draw-Call CPU simulation
        {
            vox::WorldManager wm(p_block_reg, p_biome_reg);
            wm.set_render_distance(profile_horiz, profile_vert);
            wm.start_world(1337, nullptr);
            int sy = wm.find_spawn_y(0, 0);
            vox::Vec3 focus(0.5f, float(sy) + 30.0f, 0.5f);

            struct SimMesh {
                std::array<vox::SectionDrawMeta, vox::SECTIONS_PER_CHUNK> sections{};
                size_t vb_bytes = 0;
                size_t ib_bytes = 0;
                size_t water_bytes = 0;
                size_t cpu_idx_bytes = 0;
                uint32_t opaque_indices = 0;
            };
            std::unordered_map<vox::IVec3, SimMesh, vox::IVec3Hash> meshes;
            size_t total_vb = 0, total_ib = 0, total_water = 0, total_cpu_idx = 0;
            size_t empty_meshes = 0, geo_meshes = 0;

            auto t_stream = clock::now();
            int idle_ticks = 0;
            double max_update_ms = 0.0;
            double sum_update_ms = 0.0;
            int ticks = 0;
            for (int step = 0; step < 800; ++step) {
                size_t before = meshes.size();
                auto tu = clock::now();
                wm.update(focus,
                          [&](const vox::IVec3& cp, const vox::ChunkMeshData& m) {
                              SimMesh sm;
                              sm.sections = m.sections;
                              sm.vb_bytes = m.opaque_vertices.size() * sizeof(vox::VoxelVertex);
                              sm.ib_bytes = m.opaque_indices.size() * sizeof(uint32_t);
                              sm.water_bytes = m.water_vertices.size() * sizeof(vox::VoxelVertex) +
                                               m.water_indices.size() * sizeof(uint32_t);
                              sm.cpu_idx_bytes = (m.opaque_indices.size() + m.water_indices.size()) * sizeof(uint32_t);
                              sm.opaque_indices = uint32_t(m.opaque_indices.size());
                              if (m.empty()) ++empty_meshes; else ++geo_meshes;
                              total_vb += sm.vb_bytes;
                              total_ib += sm.ib_bytes;
                              total_water += sm.water_bytes;
                              total_cpu_idx += sm.cpu_idx_bytes;
                              meshes[cp] = sm;
                          },
                          [&](const vox::IVec3& cp) { meshes.erase(cp); });
                double ums = ms_since(tu);
                max_update_ms = std::max(max_update_ms, ums);
                sum_update_ms += ums;
                ++ticks;
                if (meshes.size() == before && !wm.is_initial_loading()) {
                    if (++idle_ticks > 20) break;
                } else {
                    idle_ticks = 0;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            double stream_ms = ms_since(t_stream);
            double rss1 = read_rss_mb();

            std::cout << "\n[2] Memory Footprint (after streaming " << meshes.size() << " chunks in " << stream_ms << " ms):\n"
                      << "  Process VmRSS:      " << rss1 << " MiB (delta +" << (rss1 - rss0) << " MiB)\n"
                      << "  Chunks w/ geo:      " << geo_meshes << " | empty/solid: " << empty_meshes << "\n"
                      << "  GPU Opaque VB:      " << (double(total_vb) / (1024.0 * 1024.0)) << " MiB\n"
                      << "  GPU Opaque IB:      " << (double(total_ib) / (1024.0 * 1024.0)) << " MiB\n"
                      << "  GPU Water VB+IB:    " << (double(total_water) / (1024.0 * 1024.0)) << " MiB\n"
                      << "  CPU wireframe idx:  " << (double(total_cpu_idx) / (1024.0 * 1024.0)) << " MiB (wasted if F3+C OFF)\n"
                      << "  Est. BLAS VRAM:     ~" << (double(total_vb + total_ib) * 1.4 / (1024.0 * 1024.0)) << " MiB (wasted if RT OFF)\n"
                      << "  WorldManager::update avg=" << (sum_update_ms / std::max(ticks, 1))
                      << " ms, max=" << max_update_ms << " ms (" << ticks << " ticks)\n";

            // Test 3: Per-frame Culling + Draw-Call CPU cost (exact mirror of renderer.cpp)
            vox::Mat4 view = glm::lookAt(focus, focus + vox::Vec3(10.0f, -2.0f, 10.0f), vox::Vec3(0.0f, 1.0f, 0.0f));
            vox::Mat4 proj = glm::perspective(glm::radians(72.0f), 16.0f / 9.0f, 0.1f, 600.0f);
            proj[1][1] *= -1.0f;
            vox::Mat4 vp = proj * view;
            vox::Frustum cam_frustum = vox::Frustum::from_view_proj(vp);

            std::vector<float> fake_hiz(vox::HiZPyramid::BASE_W * vox::HiZPyramid::BASE_H, 0.995f);
            vox::HiZPyramid hiz;

            const int NFRAMES = 200;
            double t_hiz_build = 0, t_bfs = 0, t_sort = 0, t_drawloop = 0, t_shadow = 0;
            size_t total_vis_sec = 0, total_draw_calls = 0, total_buf_binds = 0, total_shadow_draws = 0;

            auto fdiv = [](int32_t a, int32_t b) {
                int32_t q = a / b;
                int32_t r = a % b;
                if (r != 0 && ((r < 0) != (b < 0))) --q;
                return q;
            };

            // Pre-built cached chunk grid (rebuilt only on chunk load/unload, not per-frame)
            int min_cx = INT32_MAX, max_cx = INT32_MIN;
            int min_cy = INT32_MAX, max_cy = INT32_MIN;
            int min_cz = INT32_MAX, max_cz = INT32_MIN;
            for (const auto& [cp, gm] : meshes) {
                min_cx = std::min(min_cx, cp.x); max_cx = std::max(max_cx, cp.x);
                min_cy = std::min(min_cy, cp.y); max_cy = std::max(max_cy, cp.y);
                min_cz = std::min(min_cz, cp.z); max_cz = std::max(max_cz, cp.z);
            }
            const int cdim_x = max_cx - min_cx + 1, cdim_y = max_cy - min_cy + 1, cdim_z = max_cz - min_cz + 1;
            std::vector<const SimMesh*> chunk_grid(size_t(cdim_x) * size_t(cdim_y) * size_t(cdim_z), nullptr);
            for (const auto& [cp, gm] : meshes) {
                chunk_grid[size_t(cp.x - min_cx) + size_t(cdim_x) * (size_t(cp.y - min_cy) + size_t(cdim_y) * size_t(cp.z - min_cz))] = &gm;
            }
            struct VisSec { vox::IVec3 cp; const SimMesh* gm; int s; uint16_t dist; };
            struct BFSNode { vox::IVec3 sc; uint8_t entry; uint8_t dirs; uint16_t dist; };
            std::vector<uint8_t> expanded_exits, rendered_flag;
            std::vector<VisSec> vis_secs;
            std::vector<BFSNode> queue;

            for (int f = 0; f < NFRAMES; ++f) {
                auto ta = clock::now();
                hiz.build_from_base(fake_hiz.data(), vp, focus);
                t_hiz_build += ms_since(ta);

                auto td = clock::now();
                const vox::IVec3 cam_sc{
                    fdiv(int32_t(std::floor(focus.x)), vox::SUBCHUNK_SIZE),
                    fdiv(int32_t(std::floor(focus.y)), vox::SUBCHUNK_SIZE),
                    fdiv(int32_t(std::floor(focus.z)), vox::SUBCHUNK_SIZE)
                };
                const int min_sx = std::min(min_cx, cam_sc.x), max_sx = std::max(max_cx, cam_sc.x);
                const int min_sy = std::min(min_cy * vox::SECTIONS_PER_CHUNK, cam_sc.y);
                const int max_sy = std::max((max_cy + 1) * vox::SECTIONS_PER_CHUNK - 1, cam_sc.y);
                const int min_sz = std::min(min_cz, cam_sc.z), max_sz = std::max(max_cz, cam_sc.z);
                const int dim_x = max_sx - min_sx + 1, dim_y = max_sy - min_sy + 1, dim_z = max_sz - min_sz + 1;
                const int loaded_max_sy = (max_cy + 1) * vox::SECTIONS_PER_CHUNK - 1;
                const size_t sec_grid_size = size_t(dim_x) * size_t(dim_y) * size_t(dim_z);
                expanded_exits.assign(sec_grid_size, 0);
                rendered_flag.assign(sec_grid_size, 0);
                vis_secs.clear();
                queue.clear();
                queue.push_back({cam_sc, 6, 0, 0});
                auto chunk_at = [&](int cx, int cy, int cz) -> const SimMesh* {
                    if (cx < min_cx || cx > max_cx || cy < min_cy || cy > max_cy || cz < min_cz || cz > max_cz) return nullptr;
                    return chunk_grid[size_t(cx - min_cx) + size_t(cdim_x) * (size_t(cy - min_cy) + size_t(cdim_y) * size_t(cz - min_cz))];
                };
                auto sec_idx_of = [&](const vox::IVec3& sc) -> size_t {
                    return size_t(sc.x - min_sx) + size_t(dim_x) * (size_t(sc.y - min_sy) + size_t(dim_y) * size_t(sc.z - min_sz));
                };
                for (size_t qh = 0; qh < queue.size(); ++qh) {
                    const BFSNode cur = queue[qh];
                    const size_t gidx = sec_idx_of(cur.sc);
                    const int cy = fdiv(cur.sc.y, vox::SECTIONS_PER_CHUNK);
                    const int ls = cur.sc.y - cy * vox::SECTIONS_PER_CHUNK;
                    const SimMesh* gm = chunk_at(cur.sc.x, cy, cur.sc.z);
                    vox::SectionVisibility vis{vox::SectionVisibility::ALL_BLOCKED};
                    if (gm) {
                        const auto& sec = gm->sections[ls];
                        vis = sec.visibility;
                        if (sec.has_geometry() && !rendered_flag[gidx]) {
                            const vox::Vec3 origin(float(cur.sc.x * vox::Chunk::SIZE_X), float(cy * vox::Chunk::SIZE_Y), float(cur.sc.z * vox::Chunk::SIZE_Z));
                            const vox::Vec3 wmin = origin + sec.min_local;
                            const vox::Vec3 wmax = origin + sec.max_local;
                            if (cam_frustum.intersects_aabb(wmin, wmax)) {
                                rendered_flag[gidx] = 1;
                                if (!(cur.dist >= 1 && hiz.is_occluded(wmin, wmax, focus))) {
                                    vis_secs.push_back({{cur.sc.x, cy, cur.sc.z}, gm, ls, cur.dist});
                                }
                            }
                        }
                    } else if (cur.sc.y > loaded_max_sy || cur.entry == 6) {
                        vis = {vox::SectionVisibility::ALL_OPEN};
                    }
                    const uint8_t exits = (cur.entry == 6) ? 0x3Fu : vis.reachable_from(cur.entry);
                    const uint8_t fresh = exits & ~expanded_exits[gidx];
                    if (fresh == 0) continue;
                    for (uint8_t dir = 0; dir < 6; ++dir) {
                        const uint8_t dbit = uint8_t(1u << dir);
                        if (!(fresh & dbit)) continue;
                        if (cur.dirs & (1u << vox::opposite_face(dir))) continue;
                        const vox::IVec3 nsc = cur.sc + vox::face_offset(dir);
                        if (nsc.x < min_sx || nsc.x > max_sx || nsc.y < min_sy || nsc.y > max_sy || nsc.z < min_sz || nsc.z > max_sz) continue;
                        if (cur.dist >= 1) {
                            const vox::Vec3 cmin(float(nsc.x * vox::SUBCHUNK_SIZE), float(nsc.y * vox::SUBCHUNK_SIZE), float(nsc.z * vox::SUBCHUNK_SIZE));
                            if (!cam_frustum.intersects_aabb(cmin, cmin + vox::Vec3(float(vox::SUBCHUNK_SIZE)))) continue;
                        }
                        expanded_exits[gidx] |= dbit;
                        queue.push_back({nsc, vox::opposite_face(dir), uint8_t(cur.dirs | dbit), uint16_t(cur.dist + 1)});
                    }
                }
                t_bfs += ms_since(td);

                auto ts = clock::now();
                std::sort(vis_secs.begin(), vis_secs.end(), [](const VisSec& a, const VisSec& b) {
                    const uint16_t ba = a.dist >> 2, bb = b.dist >> 2;
                    if (ba != bb) return ba < bb;
                    if (a.gm != b.gm) return a.gm < b.gm;
                    return a.s < b.s;
                });
                t_sort += ms_since(ts);

                auto te = clock::now();
                const SimMesh* bound_gm = nullptr;
                size_t draws = 0, binds = 0;
                for (const auto& vs : vis_secs) {
                    const auto& sec = vs.gm->sections[vs.s];
                    if (!sec.has_opaque()) continue;
                    if (vs.gm != bound_gm) { ++binds; bound_gm = vs.gm; }
                    const vox::Vec3 origin(float(vs.cp.x * vox::Chunk::SIZE_X), float(vs.cp.y * vox::Chunk::SIZE_Y), float(vs.cp.z * vox::Chunk::SIZE_Z));
                    const vox::Vec3 wmin = origin + sec.min_local, wmax = origin + sec.max_local;
                    const bool fv[7] = {
                        focus.z >= wmin.z - 0.001f, focus.z <= wmax.z + 0.001f,
                        focus.x <= wmax.x + 0.001f, focus.x >= wmin.x - 0.001f,
                        focus.y >= wmin.y - 0.001f, focus.y <= wmax.y + 0.001f, true
                    };
                    uint32_t run_first = 0, run_count = 0;
                    for (int b = 0; b < 7; ++b) {
                        const auto& fb = sec.opaque_buckets[b];
                        if (fb.index_count == 0) continue;
                        if (fv[b]) {
                            if (run_count == 0) { run_first = fb.first_index; run_count = fb.index_count; }
                            else if (run_first + run_count == fb.first_index) { run_count += fb.index_count; }
                            else { ++draws; run_first = fb.first_index; run_count = fb.index_count; }
                        } else if (run_count > 0) { ++draws; run_count = 0; }
                    }
                    if (run_count > 0) ++draws;
                }
                t_drawloop += ms_since(te);

                auto tf = clock::now();
                size_t sdraws = 0;
                for (const auto& [cp, gm] : meshes) {
                    if (gm.opaque_indices == 0) continue;
                    const vox::Vec3 origin(float(cp.x * vox::Chunk::SIZE_X), float(cp.y * vox::Chunk::SIZE_Y), float(cp.z * vox::Chunk::SIZE_Z));
                    if (std::abs(origin.x + 8.0f - focus.x) > 184.0f || std::abs(origin.z + 8.0f - focus.z) > 184.0f) continue;
                    uint32_t r_first = 0, r_cnt = 0;
                    for (int s = 0; s < vox::SECTIONS_PER_CHUNK; ++s) {
                        const auto& sec = gm.sections[s];
                        if (!sec.has_opaque()) continue;
                        if (r_cnt == 0) { r_first = sec.opaque_first_index; r_cnt = sec.opaque_index_count; }
                        else if (r_first + r_cnt == sec.opaque_first_index) { r_cnt += sec.opaque_index_count; }
                        else { ++sdraws; r_first = sec.opaque_first_index; r_cnt = sec.opaque_index_count; }
                    }
                    if (r_cnt > 0) ++sdraws;
                }
                t_shadow += ms_since(tf);

                if (f == 0) {
                    total_vis_sec = vis_secs.size();
                    total_draw_calls = draws;
                    total_buf_binds = binds;
                    total_shadow_draws = sdraws;
                }
            }

            std::cout << "\n[3] Per-Frame CPU Culling & Draw Submission (avg over " << NFRAMES << " frames):\n"
                      << "  Hi-Z pyramid build:   " << (t_hiz_build / NFRAMES) << " ms\n"
                      << "  BFS + Hi-Z queries:   " << (t_bfs / NFRAMES) << " ms\n"
                      << "  Chunk-band sort:      " << (t_sort / NFRAMES) << " ms\n"
                      << "  Opaque draw loop:     " << (t_drawloop / NFRAMES) << " ms\n"
                      << "  Shadow pass scan:     " << (t_shadow / NFRAMES) << " ms\n"
                      << "  TOTAL CPU culling:    " << ((t_hiz_build + t_bfs + t_sort + t_drawloop + t_shadow) / NFRAMES) << " ms/frame\n"
                      << "  Visible sections:     " << total_vis_sec << "\n"
                      << "  Opaque draw calls:    " << total_draw_calls << " (VB/IB rebinds: " << total_buf_binds << ")\n"
                      << "  Shadow draw calls:    " << total_shadow_draws << "\n";
            wm.stop_world();
        }
        return 0;
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }

    const std::string assets_dir = resolve_dir("assets", "data/block_registry.generated.json", GAME_ASSETS_DIR);
    const std::string shaders_dir = resolve_dir("shaders", "shadow.vert.spv", GAME_SHADERS_DIR);

    auto block_reg = vox::BlockRegistry::load(assets_dir);
    auto biome_reg = vox::BiomeRegistry::load(assets_dir + "/data/biome_registry.json");

    if (headless_smoke) {
        auto tmp_save = std::make_shared<vox::WorldSaveService>("_smoke_test");
        tmp_save->record_edit({0, 0, 0}, 15, 127, 15, voxel::make_block(voxel::block_ids::stone));
        vox::WorldManager wm(block_reg, biome_reg);
        wm.set_render_distance(4, 2);
        wm.start_world(1337, tmp_save);
        int chunks_built = 0;
        for (int step = 0; step < 60 && wm.is_initial_loading(); ++step) {
            wm.update({0.0f, 40.0f, 0.0f},
                      [&](const vox::IVec3&, const vox::ChunkMeshData&) { ++chunks_built; },
                      [&](const vox::IVec3&) {});
            SDL_Delay(25);
        }
        std::cout << "Smoke test OK: built " << chunks_built << " chunk meshes, spawn_y="
                  << wm.find_spawn_y(0, 0) << "\n";
        wm.stop_world();
        vox::WorldSaveService::delete_world("_smoke_test");
        SDL_Quit();
        return 0;
    }

    if (headless_walk) {
        // Simulates walking/flying across the map with streaming, physics and raycasts.
        vox::WorldManager wm(block_reg, biome_reg);
        wm.set_render_distance(8, 3);
        wm.start_world(1337, nullptr);
        vox::Player player;
        vox::Inventory inv(block_reg);
        vox::AudioSystem audio;
        player.position = {0.5f, float(wm.find_spawn_y(0, 0)), 0.5f};
        player.mode = vox::PlayerMode::NOCLIP;
        size_t loaded = 0, unloaded = 0;
        for (int step = 0; step < 3000; ++step) {
            vox::PlayerInput in{};
            in.forward = true;
            in.sprint = true;
            in.mouse_dx = (step % 600 < 300) ? 1.0f : -1.0f;
            player.update(1.0f / 20.0f, in, wm, inv, audio);
            wm.update(player.position,
                      [&](const vox::IVec3&, const vox::ChunkMeshData&) { ++loaded; },
                      [&](const vox::IVec3&) { ++unloaded; });
            (void)wm.gather_nearby_torches(player.eye_position(), 48.0f);
            if (step % 250 == 0) wm.set_render_distance(4 + (step / 250) % 6 * 4, 3);
            SDL_Delay(1);
        }
        std::cout << "Walk test OK: pos=" << player.position.x << "," << player.position.y << "," << player.position.z
                  << " loaded=" << loaded << " unloaded=" << unloaded << "\n";
        wm.stop_world();
        SDL_Quit();
        return 0;
    }

    if (headless_bench) {
        using clock = std::chrono::steady_clock;
        auto ms_since = [](clock::time_point t0) {
            return std::chrono::duration<double, std::milli>(clock::now() - t0).count();
        };

        // Stage 1: Terrain generation (3x3x3 chunks around 0,0,0)
        vox::WorldGenerator gen;
        gen.configure(1337, biome_reg);
        std::shared_ptr<vox::Chunk> grid[3][3][3];
        auto t1 = clock::now();
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    grid[dx + 1][dy + 1][dz + 1] = gen.generate_chunk({dx, dy, dz});
                }
            }
        }
        double gen_ms = ms_since(t1);

        // Stage 2: Chunk meshing (center chunk x 20 iterations)
        vox::ChunkNeighbors nb;
        nb.center = grid[1][1][1];
        for (int dz = -1; dz <= 1; ++dz) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    nb.halo[vox::ChunkNeighbors::halo_index(dx, dy, dz)] = grid[dx + 1][dy + 1][dz + 1];
                }
            }
        }
        vox::ChunkMeshBuilder mesher(block_reg);
        size_t total_verts = 0, total_idx = 0;
        int vis_solid = 0, vis_partial = 0, vis_open = 0;
        auto t2 = clock::now();
        for (int i = 0; i < 20; ++i) {
            auto m = mesher.build(nb);
            total_verts += m.opaque_vertices.size();
            total_idx += m.opaque_indices.size();
            if (i == 0) {
                for (const auto& sec : m.sections) {
                    if (sec.visibility.is_all_blocked()) ++vis_solid;
                    else if (sec.visibility.is_all_open()) ++vis_open;
                    else ++vis_partial;
                }
            }
        }
        double mesh_ms = ms_since(t2);

        // Stage 3 & 4: WorldManager physics, raycast, torch gather, update
        vox::WorldManager wm(block_reg, biome_reg);
        wm.set_render_distance(8, 3);
        wm.start_world(1337, nullptr);
        for (int step = 0; step < 80 && wm.is_initial_loading(); ++step) {
            wm.update({0.0f, 40.0f, 0.0f},
                      [&](const vox::IVec3&, const vox::ChunkMeshData&) {},
                      [&](const vox::IVec3&) {});
            SDL_Delay(15);
        }

        const int spawn_y = wm.find_spawn_y(0, 0);
        volatile bool hit_acc = false;
        auto t3 = clock::now();
        for (int i = 0; i < 10000; ++i) {
            hit_acc = hit_acc ^ wm.collides_aabb(-1, 1, spawn_y - 2, spawn_y, -1, 1);
        }
        double phys_ms = ms_since(t3);

        volatile int ray_acc = 0;
        auto t4 = clock::now();
        for (int i = 0; i < 10000; ++i) {
            auto r = wm.raycast({0.5f, float(spawn_y) + 1.6f, 0.5f}, {0.3f, -0.7f, 0.6f}, 8.0f);
            ray_acc += r.hit ? 1 : 0;
        }
        double ray_ms = ms_since(t4);

        volatile size_t torch_acc = 0;
        auto t5 = clock::now();
        for (int i = 0; i < 2000; ++i) {
            auto ts = wm.gather_nearby_torches({0.5f, float(spawn_y), 0.5f}, 48.0f);
            torch_acc += ts.size();
        }
        double torch_ms = ms_since(t5);

        auto t6 = clock::now();
        for (int i = 0; i < 200; ++i) {
            wm.update({0.5f, float(spawn_y), 0.5f},
                      [&](const vox::IVec3&, const vox::ChunkMeshData&) {},
                      [&](const vox::IVec3&) {});
        }
        double update_ms = ms_since(t6);

        std::cout << "=== ISOLATED STAGE BENCHMARK ===\n"
                  << "1. Terrain Gen (27 chunks):   " << gen_ms << " ms (" << (gen_ms / 27.0) << " ms/chunk)\n"
                  << "2. Chunk Meshing (20x):       " << mesh_ms << " ms (" << (mesh_ms / 20.0) << " ms/chunk, "
                  << (total_verts / 20) << " verts, " << (total_idx / 20) << " idx, vis[solid="
                  << vis_solid << ",partial=" << vis_partial << ",open=" << vis_open << "])\n"
                  << "3. Physics AABB (10k calls):  " << phys_ms << " ms (" << (phys_ms * 1000.0 / 10000.0) << " us/call)\n"
                  << "4. Raycast (10k calls):       " << ray_ms << " ms (" << (ray_ms * 1000.0 / 10000.0) << " us/call)\n"
                  << "5. Torch Gather (2k calls):   " << torch_ms << " ms (" << (torch_ms * 1000.0 / 2000.0) << " us/call)\n"
                  << "6. World Update (200 ticks):  " << update_ms << " ms (" << (update_ms * 1000.0 / 200.0) << " us/tick)\n"
                  << "(acc=" << hit_acc << "," << ray_acc << "," << torch_acc << ")\n";
        wm.stop_world();
        SDL_Quit();
        return 0;
    }

    vox::GameSettings settings;
    settings.load();

    vox::Renderer renderer;
    if (!renderer.prepare_vulkan()) {
        std::cerr << "Vulkan library initialization failed\n";
        SDL_Quit();
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow(
        "VoxelGames (C++20 / SDL3 / Vulkan)",
        1280, 720,
        SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::cerr << "SDL_CreateWindow failed: " << SDL_GetError() << "\n";
        renderer.shutdown();
        SDL_Quit();
        return 1;
    }

    const std::pair<int, int> resolutions[3] = {{1280, 720}, {1600, 900}, {1920, 1080}};
    if (settings.fullscreen) {
        SDL_SetWindowFullscreen(window, true);
    } else {
        SDL_SetWindowSize(window, resolutions[settings.res_index].first, resolutions[settings.res_index].second);
    }

    if (!renderer.init(window, assets_dir, shaders_dir, block_reg, settings.vsync)) {
        std::cerr << "Renderer init failed\n";
        renderer.shutdown();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    vox::AudioSystem audio;
    audio.init(assets_dir);
    audio.set_master_volume(settings.master_volume);
    audio.set_sfx_volume(settings.sfx_volume);

    vox::WorldManager world(block_reg, biome_reg);
    vox::DayNightCycle day_night;
    day_night.set_hour(8.5f);
    vox::Inventory inventory(block_reg);
    vox::Player player;

    std::shared_ptr<vox::WorldSaveService> active_save;
    vox::WorldInfo active_world_info;
    std::vector<vox::WorldInfo> world_list = vox::WorldSaveService::list_worlds();

    // Settings
    int horiz_dist = settings.horiz_dist;
    int vert_dist = settings.vert_dist;
    bool distance_fog_enabled = settings.distance_fog_enabled;
    float fog_start_ratio = settings.fog_start_ratio;
    bool vsync = settings.vsync;
    int max_fps = settings.max_fps;
    bool shadows_enabled = settings.shadows_enabled && !(settings.rt_shadows && renderer.rt_supported());
    vox::AAMode aa_mode = static_cast<vox::AAMode>(settings.aa_mode);
    vox::FSRMode fsr_level = static_cast<vox::FSRMode>(std::clamp(settings.fsr_level, 1, 5));
    if (aa_mode == vox::AAMode::DLSS && !renderer.dlss_available()) aa_mode = vox::AAMode::FSR3;
    if (aa_mode == vox::AAMode::FSR4 && !renderer.fsr4_available()) aa_mode = vox::AAMode::FSR3;
    vox::FSRMode fsr_mode = aa_mode == vox::AAMode::Off ? vox::FSRMode::Off
                          : aa_mode == vox::AAMode::DLSS && fsr_level == vox::FSRMode::NativeAA ? vox::FSRMode::DLAA
                          : fsr_level;
    bool use_fsr4 = aa_mode == vox::AAMode::FSR4;
    bool frame_gen = settings.frame_gen;
    bool rt_shadows = settings.rt_shadows && renderer.rt_supported();
    bool rt_reflections = settings.rt_reflections && renderer.rt_supported();
    bool rt_ao = settings.rt_ao && renderer.rt_supported();
    bool cheats = settings.cheats;
    float console_opacity = settings.console_opacity;
    bool keep_inventory = false;
    bool fullscreen = settings.fullscreen;
    int res_index = settings.res_index;
    float music_volume = settings.music_volume;
    bool show_debug = false;
    bool debug_wireframe = false;
    bool debug_chunk_borders = false;
    bool occlusion_culling = true;
    bool f3_combo_used = false;

    auto sync_and_save_settings = [&]() {
        settings.horiz_dist = horiz_dist;
        settings.vert_dist = vert_dist;
        settings.distance_fog_enabled = distance_fog_enabled;
        settings.fog_start_ratio = fog_start_ratio;
        settings.vsync = vsync;
        settings.max_fps = max_fps;
        settings.shadows_enabled = shadows_enabled;
        settings.fsr_mode = int(fsr_mode);
        settings.fsr_level = int(fsr_level);
        settings.aa_mode = int(aa_mode);
        settings.use_fsr4 = use_fsr4;
        settings.frame_gen = frame_gen;
        settings.rt_shadows = rt_shadows;
        settings.rt_reflections = rt_reflections;
        settings.rt_ao = rt_ao;
        settings.fullscreen = fullscreen;
        settings.res_index = res_index;
        settings.master_volume = audio.master_volume();
        settings.music_volume = music_volume;
        settings.sfx_volume = audio.sfx_volume();
        settings.cheats = cheats;
        settings.console_opacity = console_opacity;
        settings.save();
    };

    // UI State
    AppState state = AppState::MAIN_MENU;
    AppState settings_return = AppState::MAIN_MENU;
    int settings_tab = 1; // 0=Display, 1=Graphics, 2=Audio (matches settings_panel.tscn)
    int active_slider = -1;
    bool mouse_unlocked = false;
    bool console_open = false;
    std::string console_input;
    std::vector<std::string> console_lines;
    std::vector<std::string> console_history;
    int console_history_pos = -1;
    bool creative_mode = false;
    int difficulty = 2;
    bool death_registered_for_life = false;
    vox::CreativeTab creative_tab = vox::CreativeTab::SURVIVAL_INV;
    int creative_scroll = 0;
    int recipe_scroll = 0;
    std::string creative_search;
    bool search_focused = false;
    std::array<vox::InventorySlot, 9> craft_grid{};
    bool chest_open = false;
    vox::IVec3 open_chest_pos{0};
    bool furnace_open = false;
    vox::IVec3 open_furnace_pos{0};
    bool workbench_open = false;
    uint16_t held_item_id = 0;
    int held_item_count = 0;
    int held_item_durability = -1;
    bool dragging_rmb = false;
    std::vector<vox::InventorySlot*> drag_visited;
    float last_lmb_time = -10.0f;
    uint16_t last_lmb_item = 0;
    float hotbar_label_timer = 0.0f;

    std::string new_world_name = "My World";
    std::string new_world_seed = "";
    bool new_world_creative = false;
    int selected_world_idx = 0;
    int editing_field = 0; // 0=none, 1=name, 2=seed

    // Start background menu world
    world.set_render_distance(6, 2);
    world.start_world(4242, nullptr);
    float menu_angle = 0.0f;
    vox::EntityManager entities;
    bool mobs_spawned = false;
    std::vector<ChestData> chest_data;
    std::vector<FurnaceData> furnace_data;

    auto set_relative_mouse = [&](bool captured) {
        SDL_SetWindowRelativeMouseMode(window, captured);
    };

    auto find_chest_data = [&](const vox::IVec3& pos) -> ChestData* {
        for (auto& chest : chest_data) {
            if (chest.position.x == pos.x && chest.position.y == pos.y && chest.position.z == pos.z)
                return &chest;
        }
        return nullptr;
    };

    auto save_chest_data = [&]() {
        if (!active_save) return;
        std::vector<vox::SavedChest> saved_chests;
        saved_chests.reserve(chest_data.size());
        for (const auto& chest : chest_data) {
            vox::SavedChest saved;
            saved.position = chest.position;
            for (const auto& slot : chest.slots)
                saved.slots.push_back({slot.item_id, slot.count, slot.durability});
            saved_chests.push_back(std::move(saved));
        }
        active_save->save_chests(saved_chests);
    };

    auto find_furnace_data = [&](const vox::IVec3& pos) -> FurnaceData* {
        for (auto& furnace : furnace_data) {
            if (furnace.position.x == pos.x && furnace.position.y == pos.y && furnace.position.z == pos.z)
                return &furnace;
        }
        return nullptr;
    };

    auto save_furnace_data = [&]() {
        if (!active_save) return;
        std::vector<vox::SavedFurnace> saved_furnaces;
        saved_furnaces.reserve(furnace_data.size());
        for (const auto& furnace : furnace_data) {
            vox::SavedFurnace saved;
            saved.position = furnace.position;
            saved.input = {furnace.input.item_id, furnace.input.count, furnace.input.durability};
            saved.fuel = {furnace.fuel.item_id, furnace.fuel.count, furnace.fuel.durability};
            saved.output = {furnace.output.item_id, furnace.output.count, furnace.output.durability};
            saved.cook_progress = furnace.cook_progress;
            saved.burn_time = furnace.burn_time;
            saved.burn_total = furnace.burn_total;
            saved_furnaces.push_back(saved);
        }
        active_save->save_furnaces(saved_furnaces);
    };

    auto enter_world = [&](const vox::WorldInfo& info) {
        death_registered_for_life = false;
        active_world_info = info;
        active_save = std::make_shared<vox::WorldSaveService>(info.id);
        renderer.clear_all_chunks();
        world.set_render_distance(horiz_dist, vert_dist);
        world.start_world(info.seed, active_save);

        player.hunger = 20.0f; player.saturation = 5.0f; player.oxygen = 10.0f; player.poison_timer = 0.0f;
        player.experience = 0; player.equipped_armor = {}; player.equipped_armor_durability = {{-1,-1,-1,-1}}; player.armor_points = 0;
        player.blocks_mined = 0; player.blocks_placed = 0; player.damage_taken = 0;

        vox::WorldInfo loaded = info;
        const bool loaded_meta = active_save->load_meta(loaded);
        if (loaded_meta) {
            active_world_info = loaded;
            player.hunger = loaded.player_hunger;
            player.saturation = loaded.player_saturation;
            player.oxygen = loaded.player_oxygen;
            player.poison_timer = loaded.player_poison;
            player.experience = loaded.player_experience;
            player.blocks_mined = loaded.stats_blocks_mined;
            player.blocks_placed = loaded.stats_blocks_placed;
            player.damage_taken = loaded.stats_damage_taken;
            player.equipped_armor = loaded.armor;
            player.equipped_armor_durability = loaded.armor_durability;
            player.armor_points = 0;
            for (size_t i = 0; i < player.equipped_armor.size(); ++i) {
                const uint16_t id = player.equipped_armor[i];
                if (!vox::is_item_id(id) || vox::get_item_def(id).category != vox::ItemCategory::ARMOR) {
                    player.equipped_armor[i] = 0;
                    player.equipped_armor_durability[i] = -1;
                    continue;
                }
                const int max_durability = vox::get_item_def(id).max_durability;
                if (player.equipped_armor_durability[i] <= 0 || player.equipped_armor_durability[i] > max_durability)
                    player.equipped_armor_durability[i] = max_durability;
                player.armor_points += vox::get_item_def(id).armor_points;
            }
            day_night.time_scale = std::clamp(loaded.time_scale, 0.1f, 100.0f);
        }
        creative_mode = active_world_info.creative_mode;
        difficulty = std::clamp(active_world_info.difficulty, 0, 3);
        keep_inventory = active_world_info.keep_inventory;
        creative_tab = creative_mode ? vox::CreativeTab::BUILDING : vox::CreativeTab::SURVIVAL_INV;
        if (loaded_meta && loaded.player_pos.y != 60.0f) {
            player.position = loaded.player_pos;
            player.yaw = loaded.player_yaw;
            player.pitch = loaded.player_pitch;
            day_night.set_hour(loaded.time_hour);
        } else {
            int sy = world.find_spawn_y(0, 0);
            player.position = {0.5f, float(sy), 0.5f};
            player.yaw = 0.0f;
            player.pitch = -0.1f;
            day_night.set_hour(8.5f);
        }
        player.velocity = {0, 0, 0};
        player.mode = vox::PlayerMode::WALK;
        player.body_yaw = player.yaw;
        player.hp = std::clamp(active_world_info.player_hp, 0, player.max_hp);
        death_registered_for_life = player.hp <= 0;
        player.hurt_timer = 0.0f;
        player.hurt_flash = 0.0f;
        player.break_progress = 0.0f;
        player.status_msg_timer = 0.0f;
        entities.clear();
        mobs_spawned = false;
        chest_data.clear();
        furnace_data.clear();
        {
            std::vector<vox::SavedChest> loaded_chests;
            if (active_save->load_chests(loaded_chests)) {
                for (const auto& saved : loaded_chests) {
                    ChestData chest;
                    chest.position = saved.position;
                    for (size_t i = 0; i < std::min(chest.slots.size(), saved.slots.size()); ++i) {
                        const auto& slot = saved.slots[i];
                        if (slot.item_id == 0 || slot.count <= 0) continue;
                        int durability = -1;
                        if (vox::is_item_id(slot.item_id) && vox::get_item_def(slot.item_id).max_durability > 0) {
                            const int max_durability = vox::get_item_def(slot.item_id).max_durability;
                            durability = slot.durability > 0 ? std::clamp(slot.durability, 1, max_durability) : max_durability;
                        }
                        chest.slots[i] = {slot.item_id, std::min(slot.count, vox::item_max_stack(slot.item_id)), durability};
                    }
                    chest_data.push_back(std::move(chest));
                }
            }
        }
        {
            std::vector<vox::SavedFurnace> loaded_furnaces;
            if (active_save->load_furnaces(loaded_furnaces)) {
                for (const auto& saved : loaded_furnaces) {
                    FurnaceData furnace;
                    furnace.position = saved.position;
                    auto restore_slot = [](const vox::SavedInventorySlot& slot) {
                        vox::InventorySlot restored;
                        if (slot.item_id == 0 || slot.count <= 0) return restored;
                        int durability = -1;
                        if (vox::is_item_id(slot.item_id) && vox::get_item_def(slot.item_id).max_durability > 0) {
                            const int max_durability = vox::get_item_def(slot.item_id).max_durability;
                            durability = slot.durability > 0 ? std::clamp(slot.durability, 1, max_durability) : max_durability;
                        }
                        restored = {slot.item_id, std::min(slot.count, vox::item_max_stack(slot.item_id)), durability};
                        return restored;
                    };
                    furnace.input = restore_slot(saved.input);
                    furnace.fuel = restore_slot(saved.fuel);
                    furnace.output = restore_slot(saved.output);
                    furnace.cook_progress = std::clamp(saved.cook_progress, 0.0f, 4.0f);
                    furnace.burn_time = std::max(0.0f, saved.burn_time);
                    furnace.burn_total = std::max(0.0f, saved.burn_total);
                    furnace_data.push_back(furnace);
                }
            }
        }
        {
            std::vector<vox::SavedInventorySlot> hb_chk, bp_chk;
            if (active_save->load_inventory(hb_chk, bp_chk)) {
                inventory.load_from_save(*active_save);
            } else if (creative_mode) {
                inventory.reset_defaults();
            } else {
                inventory.reset_survival_defaults();
            }
        }

        state = AppState::PLAYING;
        player.cancel_eating();
        mouse_unlocked = false;
        chest_open = false;
        furnace_open = false;
        workbench_open = false;
        held_item_id = 0;
        held_item_count = 0;
        held_item_durability = -1;
        dragging_rmb = false;
        drag_visited.clear();
        for (auto& cs : craft_grid) cs.clear();
        creative_search.clear();
        search_focused = false;
        creative_scroll = 0;
        set_relative_mouse(true);
    };

    auto close_inventory = [&]() {
        if (held_item_id != 0 && held_item_count > 0) {
            if (!creative_mode) {
                const int added = inventory.add_item_count(held_item_id, held_item_count, held_item_durability);
                if (added < held_item_count) {
                    const vox::Vec3 drop_pos = player.position + player.forward_dir() * 1.5f + vox::Vec3(0.0f, 1.0f, 0.0f);
                    entities.drop_item(held_item_id, held_item_count - added, drop_pos);
                }
            }
            held_item_id = 0;
            held_item_count = 0;
            held_item_durability = -1;
        }
        dragging_rmb = false;
        drag_visited.clear();
        for (auto& cs : craft_grid) {
            if (!cs.empty()) {
                const int added = inventory.add_item_count(cs.item_id, cs.count, cs.durability);
                if (added < cs.count) {
                    const vox::Vec3 drop_pos = player.position + player.forward_dir() * 1.5f + vox::Vec3(0.0f, 1.0f, 0.0f);
                    entities.drop_item(cs.item_id, cs.count - added, drop_pos);
                }
                cs.clear();
            }
        }
        save_chest_data();
        save_furnace_data();
        if (search_focused) {
            search_focused = false;
            SDL_StopTextInput(window);
        }
        mouse_unlocked = false;
        chest_open = false;
        furnace_open = false;
        workbench_open = false;
        set_relative_mouse(true);
    };

    auto save_current_world = [&]() {
        if (!active_save) return;
        active_world_info.player_pos = player.position;
        active_world_info.player_yaw = player.yaw;
        active_world_info.player_pitch = player.pitch;
        active_world_info.player_hp = player.hp;
        active_world_info.time_hour = day_night.hour;
        active_world_info.player_hunger = player.hunger;
        active_world_info.player_saturation = player.saturation;
        active_world_info.player_oxygen = player.oxygen;
        active_world_info.player_poison = player.poison_timer;
        active_world_info.player_experience = player.experience;
        active_world_info.stats_blocks_mined = player.blocks_mined;
        active_world_info.stats_blocks_placed = player.blocks_placed;
        active_world_info.stats_damage_taken = player.damage_taken;
        active_world_info.armor = player.equipped_armor;
        active_world_info.armor_durability = player.equipped_armor_durability;
        active_world_info.time_scale = day_night.time_scale;
        active_world_info.difficulty = difficulty;
        active_world_info.keep_inventory = keep_inventory;
        active_save->save_meta(active_world_info);
        active_save->flush_edits();
        inventory.save_to(*active_save);
        save_chest_data();
        save_furnace_data();
        if (mobs_spawned) {
            active_save->save_entities(entities.export_saved(player.position, 96.0f));
        }
    };

    auto console_print = [&](const std::string& line) {
        console_lines.push_back(line);
        if (console_lines.size() > 32) console_lines.erase(console_lines.begin());
    };
    auto run_console_line = [&](std::string line) {
        if (line.empty()) return;
        console_print("> " + line);
        if (line[0] != '/') { console_print("Chat: " + line); return; }
        std::istringstream in(line.substr(1));
        std::string cmd, a, b, c;
        in >> cmd >> a >> b >> c;
        if (cmd == "help") { for (const char* item : {"/help - list commands", "/clear - clear console", "/stats - show survival statistics", "/time set <0-24|day|night>", "/time speed <n>", "/difficulty <0-3>", "/gamemode <0|1>", "/tgm - toggle game mode", "/seed - show world seed", "/tp <x y z|spawn>", "/spawnpoint - set your respawn point", "/world [regenerate]", "/noclip", "/fly", "/kill all", "/player.<walk_speed|run_speed|fly_speed|jump_force|gravity> <n>", "/gamerule keepinventory <true|false>"}) console_print(item); return; }
        if (cmd == "clear") { console_lines.clear(); return; }
        if (cmd == "seed") { console_print("Seed: " + std::to_string(active_world_info.seed)); return; }
        if (cmd == "stats") {
            const auto play_seconds = static_cast<uint64_t>(std::max(0.0, active_world_info.stats_play_time_seconds));
            const uint64_t hours = play_seconds / 3600;
            const uint64_t minutes = (play_seconds / 60) % 60;
            const uint64_t seconds = play_seconds % 60;
            console_print("Statistics");
            console_print("Blocks mined: " + std::to_string(player.blocks_mined));
            console_print("Blocks placed: " + std::to_string(player.blocks_placed));
            console_print("Mobs killed: " + std::to_string(active_world_info.stats_mobs_killed));
            console_print("Deaths: " + std::to_string(active_world_info.stats_deaths));
            console_print("Damage taken: " + std::to_string(player.damage_taken) + " HP");
            console_print("Play time: " + std::to_string(hours) + "h " + std::to_string(minutes) + "m " + std::to_string(seconds) + "s");
            return;
        }
        if (cmd == "difficulty") { if(a.empty()) { console_print("Difficulty: "+std::to_string(difficulty)); return; } try { int d=std::stoi(a); if(d<0||d>3) throw std::out_of_range("difficulty"); difficulty=d; active_world_info.difficulty=d; console_print("Difficulty set: "+std::to_string(d)); } catch (...) { console_print("Usage: /difficulty <0 peaceful, 1 easy, 2 normal, 3 hard>"); } return; }
        if (cmd == "world") {
            if (a == "regenerate") {
                if (!active_save) { console_print("No active world"); return; }
                const std::string id = active_world_info.id; const int32_t seed = active_world_info.seed;
                world.stop_world(); vox::WorldSaveService::delete_world(id);
                active_save = std::make_shared<vox::WorldSaveService>(id);
                renderer.clear_all_chunks(); world.start_world(seed, active_save); entities.clear(); mobs_spawned = false;
                chest_data.clear();
                furnace_data.clear();
                active_world_info.stats_blocks_mined = 0; active_world_info.stats_blocks_placed = 0;
                active_world_info.stats_mobs_killed = 0; active_world_info.stats_deaths = 0;
                active_world_info.stats_damage_taken = 0; active_world_info.stats_play_time_seconds = 0.0;
                player.blocks_mined = 0; player.blocks_placed = 0; player.damage_taken = 0;
                death_registered_for_life = false;
                active_world_info.has_spawn_point = false;
                player.position = {0.5f, float(world.find_spawn_y(0, 0)), 0.5f}; player.velocity = {0,0,0};
                console_print("World regenerated with seed " + std::to_string(seed)); return;
            }
            console_print("World options: seed=" + std::to_string(active_world_info.seed) + ", mode=" + (creative_mode ? "creative" : "survival") + ", difficulty=" + std::to_string(difficulty) + ", time=" + std::to_string(day_night.hour)); return;
        }
        if (cmd == "time" && a == "set") {
            if (b == "day") day_night.set_hour(10.0f);
            else if (b == "night") day_night.set_hour(20.0f);
            else { try { float h = std::stof(b); if (h < 0 || h > 24) throw std::out_of_range("hour"); day_night.set_hour(h); } catch (...) { console_print("Usage: /time set <0-24|day|night>"); return; } }
            console_print("Time updated"); return;
        }
        if (cmd == "time" && a == "speed") { try { float v=std::stof(b); if(v<0.1f||v>100.0f) throw std::out_of_range("speed"); day_night.time_scale=v; console_print("Day/night cycle speed = "+std::to_string(v)); } catch (...) { console_print("Usage: /time speed <0.1-100>"); } return; }
        if (!cheats) { console_print("Cheats are disabled in Settings."); return; }
        if (cmd == "gamemode" && (a == "0" || a == "1")) { creative_mode = (a == "1"); active_world_info.creative_mode = creative_mode; player.hp = player.max_hp; player.mode = vox::PlayerMode::WALK; console_print(creative_mode ? "Creative mode" : "Survival mode"); return; }
        if (cmd == "tgm") { creative_mode = !creative_mode; active_world_info.creative_mode = creative_mode; player.mode = vox::PlayerMode::WALK; console_print(creative_mode ? "Creative mode" : "Survival mode"); return; }
        if (cmd == "noclip") { player.mode = player.mode == vox::PlayerMode::NOCLIP ? vox::PlayerMode::WALK : vox::PlayerMode::NOCLIP; console_print("Noclip toggled"); return; }
        if (cmd == "fly") { player.mode = player.mode == vox::PlayerMode::FLY ? vox::PlayerMode::WALK : vox::PlayerMode::FLY; console_print("Fly toggled"); return; }
        if (cmd == "kill" && a == "all") { entities.kill_all(); console_print("All mobs removed"); return; }
        if (cmd == "gamerule" && a == "keepinventory" && (b == "true" || b == "false")) {
            keep_inventory = b == "true";
            active_world_info.keep_inventory = keep_inventory;
            save_current_world();
            console_print(std::string("keepinventory = ") + (keep_inventory ? "true" : "false"));
            return;
        }
        if (cmd == "spawnpoint" && a.empty()) {
            active_world_info.has_spawn_point = true;
            active_world_info.player_spawn_pos = player.position;
            save_current_world();
            console_print("Respawn point set");
            return;
        }
        if (cmd.rfind("player.", 0) == 0) {
            float v; try { v = std::stof(a); if (!(v > 0.0f) || v > 100.0f) throw std::out_of_range("value"); }
            catch (...) { console_print("Provide a positive value up to 100."); return; }
            if (cmd == "player.walk_speed") player.walk_speed = v;
            else if (cmd == "player.run_speed") player.run_speed = v;
            else if (cmd == "player.fly_speed") player.fly_speed = v;
            else if (cmd == "player.jump_force") player.jump_force = v;
            else if (cmd == "player.gravity") player.gravity = v;
            else { console_print("Unknown player property"); return; }
            console_print(cmd + " = " + std::to_string(v)); return;
        }
        if (cmd == "tp" && a == "spawn") {
            player.position = active_world_info.has_spawn_point
                ? active_world_info.player_spawn_pos
                : vox::Vec3(0.5f, float(world.find_spawn_y(0, 0)), 0.5f);
            player.velocity = {0,0,0};
            console_print("Teleported to spawn");
            return;
        }
        if (cmd == "tp") { float x,y,z; try { x=std::stof(a); y=std::stof(b); std::string zs; in >> zs; z=std::stof(zs); player.position={x,y,z}; player.velocity={0,0,0}; console_print("Teleported"); } catch (...) { console_print("Usage: /tp x y z"); } return; }
        console_print("Unknown or not yet implemented command: /" + cmd);
    };

    Uint64 last_ticks = SDL_GetTicksNS();
    float elapsed_time = 0.0f;
    float fps_timer = 0.0f;
    int fps_frames = 0;
    int current_fps = 0;
    bool running = true;

    while (running) {
        Uint64 now_ticks = SDL_GetTicksNS();
        float dt = std::clamp(float(now_ticks - last_ticks) / 1e9f, 0.0001f, 0.05f);
        last_ticks = now_ticks;
        elapsed_time += dt;
        if (state == AppState::PLAYING && active_save && !world.is_initial_loading())
            active_world_info.stats_play_time_seconds += dt;

        fps_timer += dt;
        ++fps_frames;
        if (fps_timer >= 0.5f) {
            current_fps = int(float(fps_frames) / fps_timer);
            fps_frames = 0;
            fps_timer = 0.0f;
        }

        vox::PlayerInput pinput{};
        bool lmb_clicked = false;
        bool rmb_clicked = false;
        float mx = 0.0f, my = 0.0f;
        uint32_t mouse_buttons = SDL_GetMouseState(&mx, &my);

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                renderer.on_window_resized();
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                if (state == AppState::PLAYING && !mouse_unlocked && !world.is_initial_loading()) {
                    pinput.mouse_dx += ev.motion.xrel;
                    pinput.mouse_dy += ev.motion.yrel;
                }
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                if (state == AppState::PLAYING && !mouse_unlocked) {
                    int delta = (ev.wheel.y > 0) ? -1 : (ev.wheel.y < 0 ? 1 : 0);
                    inventory.selected_hotbar = (inventory.selected_hotbar + delta + 9) % 9;
                    hotbar_label_timer = 2.0f;
                } else if (state == AppState::PLAYING && mouse_unlocked && creative_mode &&
                           creative_tab != vox::CreativeTab::SURVIVAL_INV) {
                    int delta = (ev.wheel.y > 0) ? -1 : (ev.wheel.y < 0 ? 1 : 0);
                    creative_scroll = std::max(0, creative_scroll + delta);
                } else if (state == AppState::PLAYING && mouse_unlocked &&
                           (!creative_mode || creative_tab == vox::CreativeTab::SURVIVAL_INV)) {
                    int delta = (ev.wheel.y > 0) ? -1 : (ev.wheel.y < 0 ? 1 : 0);
                    recipe_scroll = std::max(0, recipe_scroll + delta);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    lmb_clicked = true;
                    if (state == AppState::PLAYING && !mouse_unlocked && (creative_mode || player.hp > 0)) {
                        pinput.break_block = true;
                    }
                } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                    rmb_clicked = true;
                    if (state == AppState::PLAYING && mouse_unlocked) {
                        dragging_rmb = true;
                        drag_visited.clear();
                    }
                    if (state == AppState::PLAYING && !mouse_unlocked && (creative_mode || player.hp > 0)) {
                        pinput.place_block = true;
                        const auto hit = world.raycast(player.eye_position(), player.forward_dir(), 8.0f);
                        if (hit.hit && voxel::type(hit.block) == voxel::block_ids::chest) {
                            pinput.place_block = false;
                            open_chest_pos = hit.block_pos;
                            if (!find_chest_data(open_chest_pos)) {
                                ChestData chest;
                                chest.position = open_chest_pos;
                                chest_data.push_back(std::move(chest));
                            }
                            chest_open = true;
                            furnace_open = false;
                            workbench_open = false;
                            mouse_unlocked = true;
                            set_relative_mouse(false);
                            audio.play(vox::SoundEffect::UiClick, 0.5f);
                        } else if (hit.hit && voxel::type(hit.block) == voxel::block_ids::furnace) {
                            pinput.place_block = false;
                            open_furnace_pos = hit.block_pos;
                            if (!find_furnace_data(open_furnace_pos)) {
                                FurnaceData furnace;
                                furnace.position = open_furnace_pos;
                                furnace_data.push_back(std::move(furnace));
                            }
                            chest_open = false;
                            furnace_open = true;
                            workbench_open = false;
                            mouse_unlocked = true;
                            set_relative_mouse(false);
                            audio.play(vox::SoundEffect::UiClick, 0.5f);
                        } else if (hit.hit && voxel::type(hit.block) == voxel::block_ids::crafting_table) {
                            pinput.place_block = false;
                            chest_open = false;
                            furnace_open = false;
                            workbench_open = true;
                            mouse_unlocked = true;
                            set_relative_mouse(false);
                            audio.play(vox::SoundEffect::UiClick, 0.5f);
                        } else if (hit.hit && voxel::type(hit.block) == voxel::block_ids::bed) {
                            pinput.place_block = false;
                            if (day_night.hour >= 18.0f || day_night.hour < 6.0f) {
                                active_world_info.has_spawn_point = true;
                                active_world_info.player_spawn_pos =
                                    vox::Vec3(float(hit.block_pos.x) + 0.5f, float(hit.block_pos.y) + 1.0f,
                                             float(hit.block_pos.z) + 0.5f);
                                day_night.set_hour(8.0f);
                                player.set_status("Slept; respawn point set");
                                audio.play(vox::SoundEffect::UiClick, 0.55f);
                                save_current_world();
                            } else {
                                player.set_status("You can only sleep at night");
                            }
                        }
                    }
                } else if (ev.button.button == SDL_BUTTON_MIDDLE && state == AppState::PLAYING && !mouse_unlocked) {
                    auto hit = world.raycast(player.eye_position(), player.forward_dir(), 8.0f);
                    if (hit.hit) {
                        const uint16_t hid = voxel::type(hit.block);
                        int found_hb = -1;
                        for (int i = 0; i < vox::Inventory::HOTBAR_SIZE; ++i) {
                            if (inventory.hotbar()[i].item_id == hid) { found_hb = i; break; }
                        }
                        if (found_hb >= 0) {
                            inventory.selected_hotbar = found_hb;
                            hotbar_label_timer = 2.0f;
                        } else if (creative_mode && hid != 0) {
                            inventory.set_slot(true, inventory.selected_hotbar, hid, 64);
                            hotbar_label_timer = 2.0f;
                        }
                    }
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    active_slider = -1;
                } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                    dragging_rmb = false;
                    drag_visited.clear();
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT && console_open) {
                console_input += ev.text.text;
            } else if (ev.type == SDL_EVENT_TEXT_INPUT && state == AppState::PLAYING && mouse_unlocked && search_focused) {
                for (const char* p = ev.text.text; *p; ++p) {
                    if (*p >= 32 && *p < 127 && creative_search.size() < 24) {
                        creative_search += *p;
                        creative_scroll = 0;
                    }
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT && state == AppState::CREATE_WORLD && editing_field != 0) {
                if (editing_field == 1 && new_world_name.size() < 24) {
                    new_world_name += ev.text.text;
                } else if (editing_field == 2 && new_world_seed.size() < 12) {
                    for (const char* p = ev.text.text; *p; ++p) {
                        if ((*p >= '0' && *p <= '9') || (*p == '-' && new_world_seed.empty())) {
                            new_world_seed += *p;
                        }
                    }
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                SDL_Keycode key = ev.key.key;
                if (state == AppState::PLAYING && key == SDLK_SLASH && !console_open) {
                    console_open = true; console_input.clear(); mouse_unlocked = true; set_relative_mouse(false); SDL_StartTextInput(window); continue;
                }
                if (console_open) {
                    if (key == SDLK_ESCAPE) { console_open = false; mouse_unlocked = false; SDL_StopTextInput(window); set_relative_mouse(true); }
                    else if (key == SDLK_BACKSPACE && !console_input.empty()) console_input.pop_back();
                    else if (key == SDLK_UP && !console_history.empty()) { if(console_history_pos<0) console_history_pos=int(console_history.size()); console_history_pos=std::max(0,console_history_pos-1); console_input=console_history[size_t(console_history_pos)]; }
                    else if (key == SDLK_TAB) { static const std::vector<std::string> suggestions={"/help","/clear","/stats","/time set ","/time speed ","/gamemode ","/tgm","/seed","/tp ","/spawnpoint","/world","/noclip","/fly","/kill all","/player.walk_speed ","/player.run_speed ","/player.fly_speed ","/player.jump_force ","/player.gravity ","/gamerule keepinventory "}; for(const auto& s:suggestions) if(s.rfind(console_input,0)==0){console_input=s;break;} }
                    else if (key == SDLK_RETURN) { if(!console_input.empty()) console_history.push_back(console_input); run_console_line(console_input); console_input.clear(); console_open=false; mouse_unlocked=false; SDL_StopTextInput(window); set_relative_mouse(true); }
                    continue;
                }
                if (state == AppState::CREATE_WORLD && editing_field != 0) {
                    if (key == SDLK_BACKSPACE) {
                        if (editing_field == 1 && !new_world_name.empty()) new_world_name.pop_back();
                        if (editing_field == 2 && !new_world_seed.empty()) new_world_seed.pop_back();
                    } else if (key == SDLK_RETURN || key == SDLK_ESCAPE) {
                        editing_field = 0;
                        SDL_StopTextInput(window);
                    }
                    continue;
                }

                if (key == SDLK_F2) {
                    vsync = !vsync;
                    renderer.set_vsync(vsync);
                } else if (key == SDLK_F3) {
                    f3_combo_used = false;
                } else if (SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_F3] && key == SDLK_C) {
                    debug_wireframe = !debug_wireframe;
                    f3_combo_used = true;
                } else if (SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_F3] && key == SDLK_G) {
                    debug_chunk_borders = !debug_chunk_borders;
                    f3_combo_used = true;
                } else if (SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_F3] && key == SDLK_O) {
                    occlusion_culling = !occlusion_culling;
                    f3_combo_used = true;
                } else if (state == AppState::PLAYING) {
                    if (mouse_unlocked && search_focused) {
                        if (key == SDLK_BACKSPACE && !creative_search.empty()) {
                            creative_search.pop_back();
                            creative_scroll = 0;
                            continue;
                        } else if (key == SDLK_ESCAPE || key == SDLK_RETURN) {
                            search_focused = false;
                            SDL_StopTextInput(window);
                            continue;
                        }
                        continue;
                    }
                    if (key == SDLK_E || key == SDLK_F1) {
                        if (mouse_unlocked) {
                            close_inventory();
                        } else {
                            mouse_unlocked = true;
                            if (!creative_mode) creative_tab = vox::CreativeTab::SURVIVAL_INV;
                            set_relative_mouse(false);
                        }
                    } else if (key == SDLK_ESCAPE) {
                        if (mouse_unlocked) {
                            close_inventory();
                        } else {
                            state = AppState::PAUSED;
                            set_relative_mouse(false);
                        }
                    } else if (key == SDLK_F5) {
                        player.cycle_camera_mode();
                    } else if (key == SDLK_F6) {
                        save_current_world();
                    } else if (key == SDLK_SPACE) {
                        pinput.jump_pressed = true;
                    } else if (key == SDLK_W && !mouse_unlocked) {
                        pinput.forward_pressed = true;
                    } else if (key == SDLK_F || key == SDLK_TAB) {
                        pinput.toggle_noclip = true;
                    } else if (key >= SDLK_1 && key <= SDLK_9) {
                        inventory.selected_hotbar = int(key - SDLK_1);
                        hotbar_label_timer = 2.0f;
                    }
                } else if (state == AppState::PAUSED && key == SDLK_ESCAPE) {
                    state = AppState::PLAYING;
                    set_relative_mouse(!mouse_unlocked);
                }
            } else if (ev.type == SDL_EVENT_KEY_UP && ev.key.key == SDLK_F3) {
                if (!f3_combo_used) {
                    show_debug = !show_debug;
                }
            }
        }

        // Continuous keyboard & mouse state
        const bool* keys = SDL_GetKeyboardState(nullptr);
        if (state == AppState::PLAYING && !mouse_unlocked && !world.is_initial_loading() && (creative_mode || player.hp > 0)) {
            pinput.forward = keys[SDL_SCANCODE_W];
            pinput.backward = keys[SDL_SCANCODE_S];
            pinput.left = keys[SDL_SCANCODE_A];
            pinput.right = keys[SDL_SCANCODE_D];
            pinput.jump_held = keys[SDL_SCANCODE_SPACE];
            pinput.sprint = keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL];
            pinput.sneak = keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT];
            pinput.break_held = (mouse_buttons & SDL_BUTTON_LMASK) != 0;
        }

        // Update simulation & streaming
        vox::Vec3 cam_pos{0.0f, 52.0f, 0.0f};
        vox::Mat4 view_mat{1.0f};
        if (state == AppState::MAIN_MENU || state == AppState::WORLD_SELECT || state == AppState::CREATE_WORLD ||
            (state == AppState::SETTINGS && settings_return == AppState::MAIN_MENU)) {
            menu_angle += dt * 0.12f;
            float r = 28.0f;
            cam_pos = {std::cos(menu_angle) * r, 48.0f, std::sin(menu_angle) * r};
            view_mat = glm::lookAt(cam_pos, vox::Vec3(0.0f, 34.0f, 0.0f), vox::Vec3(0.0f, 1.0f, 0.0f));
            day_night.update(dt);
            world.update(cam_pos,
                         [&](const vox::IVec3& cp, const vox::ChunkMeshData& m) { renderer.upload_chunk_mesh(cp, m); },
                         [&](const vox::IVec3& cp) { renderer.remove_chunk_mesh(cp); });
        } else {
            if (state == AppState::PLAYING) {
                day_night.update(dt);
                for (auto& furnace : furnace_data) {
                    const uint16_t result_id = furnace_result(furnace.input.item_id);
                    const bool output_fits = result_id != 0 &&
                        (furnace.output.empty() ||
                         (furnace.output.item_id == result_id &&
                          furnace.output.count < vox::item_max_stack(result_id)));
                    if (furnace.burn_time > 0.0f)
                        furnace.burn_time = std::max(0.0f, furnace.burn_time - dt);
                    if (!output_fits) {
                        furnace.cook_progress = 0.0f;
                        continue;
                    }
                    if (furnace.burn_time <= 0.0f && is_furnace_fuel(furnace.fuel.item_id) && furnace.fuel.count > 0) {
                        --furnace.fuel.count;
                        if (furnace.fuel.count <= 0) furnace.fuel.clear();
                        furnace.burn_time = 32.0f;
                        furnace.burn_total = 32.0f;
                    }
                    if (furnace.burn_time > 0.0f) {
                        furnace.cook_progress += dt;
                        if (furnace.cook_progress >= 4.0f) {
                            furnace.cook_progress -= 4.0f;
                            --furnace.input.count;
                            if (furnace.input.count <= 0) furnace.input.clear();
                            if (furnace.output.empty()) furnace.output = {result_id, 1, -1};
                            else ++furnace.output.count;
                            if (!creative_mode &&
                                (result_id == vox::item_ids::iron_ingot ||
                                 result_id == vox::item_ids::gold_ingot ||
                                 result_id == vox::item_ids::copper_ingot))
                                player.gain_experience(1);
                        }
                    }
                }
                if (!world.is_initial_loading()) {
                    const bool is_night = day_night.state().daylight < 0.35f;
                    if (!mobs_spawned) {
                        std::vector<vox::SavedEntity> saved_mobs;
                        if (active_save && active_save->load_entities(saved_mobs) && !saved_mobs.empty()) {
                            entities.import_saved(saved_mobs, world, active_world_info.seed);
                        } else {
                            entities.spawn_initial_mobs(player.position, world, active_world_info.seed, is_night);
                        }
                        mobs_spawned = true;
                    }
                    pinput.creative_mode = creative_mode;
                    pinput.difficulty = difficulty;
                    if (pinput.break_block && (creative_mode || player.hp > 0)) {
                        std::string kill_msg;
                        float dmg = vox::weapon_attack_damage(inventory.selected_block_id());
                        if (entities.attack_mob_ray(player.eye_position(), player.forward_dir(), 4.2f, dmg, inventory, audio, kill_msg)) {
                            audio.play(vox::SoundEffect::Swing, 0.65f);
                            if (!kill_msg.empty()) { player.set_status(kill_msg, 2.5f); if (!creative_mode) { player.gain_experience(3); ++active_world_info.stats_mobs_killed; } }
                            if (!creative_mode && inventory.damage_selected_tool()) {
                                audio.play(vox::SoundEffect::ToolBreak);
                                player.set_status("Weapon broke!", 2.0f);
                            }
                            player.arm_swing = 1.0f;
                            pinput.break_block = false;
                            pinput.break_held = false;
                        }
                    }
                    if (pinput.place_block && !creative_mode && entities.feed_animal_ray(player.eye_position(), player.forward_dir(), 4.2f, inventory)) {
                        pinput.place_block = false; player.set_status("Animal is ready to breed"); audio.play(vox::SoundEffect::Eat,0.65f);
                    }
                    auto drop_world_item = [&](uint16_t id, int count, const vox::Vec3& pos) {
                        entities.drop_item(id, count, pos);
                        if (id != voxel::block_ids::chest && id != voxel::block_ids::furnace) return;
                        const vox::IVec3 broken_pos(int(std::floor(pos.x)), int(std::floor(pos.y)), int(std::floor(pos.z)));
                        if (id == voxel::block_ids::chest) {
                            for (auto it = chest_data.begin(); it != chest_data.end(); ++it) {
                                if (it->position.x != broken_pos.x || it->position.y != broken_pos.y || it->position.z != broken_pos.z)
                                    continue;
                                for (const auto& slot : it->slots) {
                                    if (!slot.empty()) entities.drop_item(slot.item_id, slot.count, pos);
                                }
                                const bool was_open = chest_open && open_chest_pos.x == broken_pos.x &&
                                                      open_chest_pos.y == broken_pos.y && open_chest_pos.z == broken_pos.z;
                                chest_data.erase(it);
                                save_chest_data();
                                if (was_open) {
                                    chest_open = false;
                                    mouse_unlocked = false;
                                    set_relative_mouse(true);
                                }
                                break;
                            }
                        } else {
                            for (auto it = furnace_data.begin(); it != furnace_data.end(); ++it) {
                                if (it->position.x != broken_pos.x || it->position.y != broken_pos.y || it->position.z != broken_pos.z)
                                    continue;
                                for (const auto* slot : {&it->input, &it->fuel, &it->output})
                                    if (!slot->empty()) entities.drop_item(slot->item_id, slot->count, pos);
                                const bool was_open = furnace_open && open_furnace_pos.x == broken_pos.x &&
                                                      open_furnace_pos.y == broken_pos.y && open_furnace_pos.z == broken_pos.z;
                                furnace_data.erase(it);
                                save_furnace_data();
                                if (was_open) {
                                    furnace_open = false;
                                    mouse_unlocked = false;
                                    set_relative_mouse(true);
                                }
                                break;
                            }
                        }
                    };
                    player.update(dt, pinput, world, inventory, audio, drop_world_item);
                    entities.update(dt, elapsed_time, player, world, audio, inventory, is_night, creative_mode, difficulty);
                    if (!creative_mode && player.hp <= 0) {
                        set_relative_mouse(false);
                        if (!death_registered_for_life) {
                            death_registered_for_life = true;
                            ++active_world_info.stats_deaths;
                            save_current_world();
                        }
                    }
                }
            }
            cam_pos = player.camera_position(world);
            view_mat = player.camera_view_matrix(world);
            world.update(player.position,
                         [&](const vox::IVec3& cp, const vox::ChunkMeshData& m) { renderer.upload_chunk_mesh(cp, m); },
                         [&](const vox::IVec3& cp) { renderer.remove_chunk_mesh(cp); });
        }

        // --- Build 2D UI ---
        renderer.begin_ui();
        const float sw = float(renderer.screen_width());
        const float sh = float(renderer.screen_height());

        if (state == AppState::MAIN_MENU) {
            renderer.draw_rect(0, 0, sw, sh, {0.03f, 0.05f, 0.09f, 0.42f});
            const std::string title = "VOXELGAMES";
            float tw = renderer.measure_text(title, 2.5f);
            renderer.draw_text((sw - tw) * 0.5f, sh * 0.20f, title, {0.95f, 0.97f, 1.0f, 1.0f}, 2.5f);

            const std::string sub = "C++20 + SDL3 + Vulkan";
            float subw = renderer.measure_text(sub, 1.0f);
            renderer.draw_text((sw - subw) * 0.5f, sh * 0.20f + 56.0f, sub, {0.65f, 0.78f, 0.95f, 1.0f}, 1.0f);

            float bw = 260.0f, bh = 46.0f, bx = (sw - bw) * 0.5f, by = sh * 0.45f;
            Button play_btn{bx, by, bw, bh, "Play / Worlds"};
            Button set_btn{bx, by + 62.0f, bw, bh, "Settings"};
            Button quit_btn{bx, by + 124.0f, bw, bh, "Quit"};
            draw_button(renderer, play_btn, mx, my);
            draw_button(renderer, set_btn, mx, my);
            draw_button(renderer, quit_btn, mx, my);

            if (lmb_clicked) {
                if (play_btn.contains(mx, my)) {
                    world_list = vox::WorldSaveService::list_worlds();
                    selected_world_idx = world_list.empty() ? -1 : 0;
                    state = AppState::WORLD_SELECT;
                } else if (set_btn.contains(mx, my)) {
                    settings_return = AppState::MAIN_MENU;
                    state = AppState::SETTINGS;
                } else if (quit_btn.contains(mx, my)) {
                    running = false;
                }
            }
        } else if (state == AppState::WORLD_SELECT) {
            renderer.draw_rect(0, 0, sw, sh, {0.16f, 0.16f, 0.17f, 0.86f});
            float cw = 560.0f;
            float ch = 460.0f;
            float cx = (sw - cw) * 0.5f;
            float cy = (sh - ch) * 0.5f;

            renderer.draw_text(cx, cy, "WORLDS", {0.96f, 0.97f, 0.99f, 1.0f}, 1.7f);

            // Scrollable / selectable world list
            float ly = cy + 54.0f;
            if (world_list.empty()) {
                renderer.draw_rect(cx, ly, cw, 62.0f, {0.12f, 0.12f, 0.13f, 0.92f});
                renderer.draw_text(cx + 16.0f, ly + 18.0f, "No worlds yet. Click 'create new' below.", {0.65f, 0.68f, 0.73f, 1.0f}, 0.85f);
            } else {
                if (selected_world_idx < 0 || selected_world_idx >= int(world_list.size())) {
                    selected_world_idx = 0;
                }
                for (size_t i = 0; i < world_list.size() && i < 5; ++i) {
                    const auto& w = world_list[i];
                    bool sel = (int(i) == selected_world_idx);
                    bool hover = (mx >= cx && mx <= cx + cw && my >= ly && my <= ly + 56.0f);
                    renderer.draw_rect(cx, ly, cw, 56.0f,
                                       sel ? vox::Vec4(0.20f, 0.24f, 0.30f, 0.96f)
                                           : (hover ? vox::Vec4(0.16f, 0.17f, 0.19f, 0.95f)
                                                    : vox::Vec4(0.12f, 0.12f, 0.13f, 0.92f)));
                    if (sel) {
                        renderer.draw_rect_outline(cx, ly, cw, 56.0f, 2.0f, {0.58f, 0.72f, 0.92f, 0.95f});
                    }
                    renderer.draw_text(cx + 14.0f, ly + 8.0f, w.name, {0.95f, 0.96f, 0.98f, 1.0f}, 0.95f);
                    renderer.draw_text(cx + 14.0f, ly + 32.0f, "seed: " + std::to_string(w.seed),
                                       {0.62f, 0.65f, 0.70f, 1.0f}, 0.72f);
                    renderer.draw_text(cx + cw - 112.0f, ly + 20.0f,
                                       w.creative_mode ? "Creative" : "Survival",
                                       w.creative_mode ? vox::Vec4(0.72f, 0.95f, 0.68f, 1.0f)
                                                        : vox::Vec4(0.95f, 0.78f, 0.52f, 1.0f), 0.72f);
                    if (lmb_clicked && hover) {
                        selected_world_idx = int(i);
                    }
                    ly += 62.0f;
                }
            }

            // Bottom centered button rows matching original WORLDS screen
            const float btn_y1 = cy + ch - 92.0f;
            const float btn_y2 = cy + ch - 44.0f;
            const float gap = 8.0f;
            const float bw3 = (cw - 2.0f * gap) / 3.0f;
            Button load_btn{cx, btn_y1, bw3, 40.0f, "load"};
            Button create_new_btn{cx + bw3 + gap, btn_y1, bw3, 40.0f, "create new"};
            Button delete_btn{cx + 2.0f * (bw3 + gap), btn_y1, bw3, 40.0f, "delete"};
            Button back_btn{cx, btn_y2, cw, 40.0f, "back"};

            draw_button(renderer, load_btn, mx, my);
            draw_button(renderer, create_new_btn, mx, my);
            draw_button(renderer, delete_btn, mx, my);
            draw_button(renderer, back_btn, mx, my);

            if (lmb_clicked) {
                if (load_btn.contains(mx, my) && !world_list.empty() &&
                    selected_world_idx >= 0 && selected_world_idx < int(world_list.size())) {
                    enter_world(world_list[selected_world_idx]);
                } else if (create_new_btn.contains(mx, my)) {
                    new_world_name = "My World";
                    new_world_seed.clear();
                    new_world_creative = false;
                    editing_field = 1;
                    SDL_StartTextInput(window);
                    state = AppState::CREATE_WORLD;
                } else if (delete_btn.contains(mx, my) && !world_list.empty() &&
                           selected_world_idx >= 0 && selected_world_idx < int(world_list.size())) {
                    vox::WorldSaveService::delete_world(world_list[selected_world_idx].id);
                    world_list = vox::WorldSaveService::list_worlds();
                    if (selected_world_idx >= int(world_list.size())) {
                        selected_world_idx = int(world_list.size()) - 1;
                    }
                } else if (back_btn.contains(mx, my)) {
                    state = AppState::MAIN_MENU;
                }
            }
        } else if (state == AppState::CREATE_WORLD) {
            renderer.draw_rect(0, 0, sw, sh, {0.08f, 0.09f, 0.12f, 0.84f});
            float pw = 480.0f, ph = 390.0f;
            float px = (sw - pw) * 0.5f, py = (sh - ph) * 0.5f;
            renderer.draw_rect(px, py, pw, ph, {0.11f, 0.13f, 0.17f, 0.96f});
            renderer.draw_rect_outline(px, py, pw, ph, 2.0f, {0.35f, 0.44f, 0.58f, 0.95f});

            const std::string title = "CREATE WORLD";
            float tw = renderer.measure_text(title, 1.25f);
            renderer.draw_text(px + (pw - tw) * 0.5f, py + 22.0f, title, {0.95f, 0.97f, 1.0f, 1.0f}, 1.25f);

            const float bw = 340.0f;
            const float bx = px + (pw - bw) * 0.5f;
            std::string seed_label = new_world_seed.empty() && editing_field != 2
                                         ? "Seed: (random)"
                                         : ("Seed: " + new_world_seed + (editing_field == 2 ? "_" : ""));
            Button name_box{bx, py + 74.0f, bw, 40.0f, "Name: " + new_world_name + (editing_field == 1 ? "_" : "")};
            Button seed_box{bx, py + 126.0f, bw, 40.0f, seed_label};
            const float mode_y = py + 184.0f;
            const float mode_gap = 10.0f;
            const float mode_w = (bw - mode_gap) * 0.5f;
            Button survival_btn{bx, mode_y, mode_w, 48.0f, "Survival"};
            Button creative_btn{bx + mode_w + mode_gap, mode_y, mode_w, 48.0f, "Creative"};
            Button create_btn{bx, py + 250.0f, bw, 42.0f, "Create & Play"};
            Button cancel_btn{bx, py + 306.0f, bw, 38.0f, "Cancel"};

            draw_button(renderer, name_box, mx, my, editing_field == 1);
            draw_button(renderer, seed_box, mx, my, editing_field == 2);
            draw_button(renderer, survival_btn, mx, my, !new_world_creative);
            draw_button(renderer, creative_btn, mx, my, new_world_creative);
            draw_button(renderer, create_btn, mx, my);
            draw_button(renderer, cancel_btn, mx, my);

            if (lmb_clicked) {
                if (name_box.contains(mx, my)) {
                    editing_field = 1;
                    SDL_StartTextInput(window);
                } else if (seed_box.contains(mx, my)) {
                    editing_field = 2;
                    SDL_StartTextInput(window);
                } else if (survival_btn.contains(mx, my)) {
                    new_world_creative = false;
                } else if (creative_btn.contains(mx, my)) {
                    new_world_creative = true;
                } else if (create_btn.contains(mx, my)) {
                    editing_field = 0;
                    SDL_StopTextInput(window);
                    int32_t seed = 0;
                    if (new_world_seed.empty()) {
                        std::random_device rd;
                        std::mt19937 rng(rd());
                        seed = static_cast<int32_t>(rng() & 0x7FFFFFFF);
                    } else {
                        try { seed = std::stoi(new_world_seed); } catch (...) { seed = 1337; }
                    }
                    auto info = vox::WorldSaveService::create_world(new_world_name, seed, new_world_creative);
                    enter_world(info);
                } else if (cancel_btn.contains(mx, my)) {
                    editing_field = 0;
                    SDL_StopTextInput(window);
                    state = AppState::WORLD_SELECT;
                }
            }
        } else if (state == AppState::SETTINGS) {
            renderer.draw_rect(0, 0, sw, sh, {0.015f, 0.025f, 0.04f, 0.88f});
            float pw = 720.0f, ph = 696.0f;
            float px = (sw - pw) * 0.5f, py = (sh - ph) * 0.5f;
            renderer.draw_rect(px, py, pw, ph, {0.11f, 0.13f, 0.16f, 0.96f});
            renderer.draw_rect_outline(px, py, pw, ph, 1.0f, {0.26f, 0.30f, 0.36f, 0.95f});

            const float mx_in = px + 28.0f;
            const float cw_in = pw - 56.0f;
            renderer.draw_text(mx_in, py + 24.0f, "Settings", {0.95f, 0.96f, 0.98f, 1.0f}, 1.15f);
            renderer.draw_text(mx_in, py + 60.0f, "Changes are saved automatically.", {0.68f, 0.72f, 0.78f, 1.0f}, 0.75f);

            // Tabs: Display | Graphics | Audio | General
            const char* tab_names[4] = {"Display", "Graphics", "Audio", "General"};
            float tab_y = py + 94.0f;
            float tab_h = 34.0f;
            float tab_w = 116.0f;
            for (int t = 0; t < 4; ++t) {
                float tx = mx_in + t * (tab_w + 4.0f);
                bool active = (settings_tab == t);
                bool hover = (mx >= tx && mx <= tx + tab_w && my >= tab_y && my <= tab_y + tab_h);
                vox::Vec4 tbg = active ? vox::Vec4(0.15f, 0.17f, 0.21f, 1.0f)
                                       : (hover ? vox::Vec4(0.13f, 0.15f, 0.19f, 1.0f) : vox::Vec4(0.09f, 0.11f, 0.14f, 1.0f));
                renderer.draw_rect(tx, tab_y, tab_w, tab_h, tbg);
                renderer.draw_rect_outline(tx, tab_y, tab_w, tab_h, 1.0f, {0.26f, 0.30f, 0.36f, 0.9f});
                if (active) {
                    renderer.draw_rect(tx, tab_y, tab_w, 2.0f, {0.42f, 0.65f, 0.95f, 1.0f});
                }
                float tw = renderer.measure_text(tab_names[t], 0.8f);
                renderer.draw_text(tx + (tab_w - tw) * 0.5f, tab_y + 7.0f, tab_names[t],
                                   active ? vox::Vec4(0.98f, 0.99f, 1.0f, 1.0f) : vox::Vec4(0.68f, 0.72f, 0.78f, 1.0f), 0.8f);
                if (lmb_clicked && hover) {
                    settings_tab = t;
                    active_slider = -1;
                }
            }

            // Tab panel body
            float body_y = tab_y + tab_h;
            float body_h = ph - (body_y - py) - 68.0f;
            renderer.draw_rect(mx_in, body_y, cw_in, body_h, {0.15f, 0.17f, 0.21f, 1.0f});
            renderer.draw_rect_outline(mx_in, body_y, cw_in, body_h, 1.0f, {0.26f, 0.30f, 0.36f, 0.95f});

            bool lmb_down = (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;
            float row_x = mx_in + 20.0f;
            float row_y = body_y + 18.0f;
            float label_w = 220.0f;
            float ctrl_x = row_x + label_w + 16.0f;
            float ctrl_w = cw_in - 40.0f - label_w - 16.0f;
            float row_step = 44.0f;

            auto draw_option = [&](const char* label, const std::string& val, bool enabled = true) -> bool {
                renderer.draw_text(row_x, row_y + 6.0f, label, {0.90f, 0.92f, 0.95f, 1.0f}, 0.78f);
                Button ob{ctrl_x, row_y, ctrl_w, 34.0f, val};
                draw_button(renderer, ob, mx, my, false);
                bool clicked = enabled && lmb_clicked && ob.contains(mx, my);
                row_y += row_step;
                return clicked;
            };

            auto draw_check = [&](const char* label, bool checked, bool enabled = true, const char* off_text = "Disabled") -> bool {
                renderer.draw_text(row_x, row_y + 6.0f, label,
                                   enabled ? vox::Vec4(0.90f, 0.92f, 0.95f, 1.0f) : vox::Vec4(0.50f, 0.53f, 0.58f, 1.0f), 0.78f);
                float pill_w = 46.0f, pill_h = 24.0f;
                float py_c = row_y + 5.0f;
                bool hover = enabled && (mx >= ctrl_x && mx <= ctrl_x + 160.0f && my >= row_y && my <= row_y + 34.0f);
                renderer.draw_rect(ctrl_x, py_c, pill_w, pill_h,
                                   (checked && enabled) ? vox::Vec4(0.28f, 0.56f, 0.85f, 1.0f) : vox::Vec4(0.22f, 0.25f, 0.30f, 1.0f));
                renderer.draw_rect_outline(ctrl_x, py_c, pill_w, pill_h, 1.0f, {0.42f, 0.48f, 0.56f, 0.9f});
                float knob_x = (checked && enabled) ? (ctrl_x + pill_w - 20.0f) : (ctrl_x + 4.0f);
                renderer.draw_rect(knob_x, py_c + 4.0f, 16.0f, 16.0f, {0.95f, 0.97f, 1.0f, 1.0f});
                renderer.draw_text(ctrl_x + pill_w + 12.0f, row_y + 6.0f, (checked && enabled) ? "Enabled" : off_text,
                                   enabled ? vox::Vec4(0.88f, 0.91f, 0.95f, 1.0f) : vox::Vec4(0.55f, 0.58f, 0.64f, 1.0f), 0.78f);
                row_y += row_step;
                return enabled && lmb_clicked && hover;
            };

            auto draw_slider = [&](int id, const char* label, float val, float min_v, float max_v,
                                   float step, const std::string& val_str, bool editable = true) -> float {
                renderer.draw_text(row_x, row_y + 6.0f, label,
                                   editable ? vox::Vec4(0.90f, 0.92f, 0.95f, 1.0f) : vox::Vec4(0.5f, 0.53f, 0.58f, 1.0f), 0.78f);
                float val_w = 78.0f;
                float sw_bar = ctrl_w - val_w - 12.0f;
                float bar_y = row_y + 14.0f;
                float bar_h = 6.0f;
                bool hit = (mx >= ctrl_x - 6.0f && mx <= ctrl_x + sw_bar + 6.0f && my >= row_y && my <= row_y + 34.0f);
                if (editable && lmb_clicked && hit) active_slider = id;
                if (editable && lmb_down && active_slider == id) {
                    float t = std::clamp((mx - ctrl_x) / sw_bar, 0.0f, 1.0f);
                    float raw = min_v + t * (max_v - min_v);
                    if (step > 0.0f) raw = std::round(raw / step) * step;
                    val = std::clamp(raw, min_v, max_v);
                }
                float norm = (max_v > min_v) ? std::clamp((val - min_v) / (max_v - min_v), 0.0f, 1.0f) : 0.0f;
                renderer.draw_rect(ctrl_x, bar_y, sw_bar, bar_h, {0.09f, 0.11f, 0.14f, 1.0f});
                renderer.draw_rect(ctrl_x, bar_y, sw_bar * norm, bar_h,
                                   editable ? vox::Vec4(0.36f, 0.62f, 0.92f, 1.0f) : vox::Vec4(0.3f, 0.35f, 0.42f, 1.0f));
                float gx = ctrl_x + sw_bar * norm - 6.0f;
                renderer.draw_rect(gx, row_y + 8.0f, 12.0f, 18.0f,
                                   (active_slider == id || hit) ? vox::Vec4(0.95f, 0.97f, 1.0f, 1.0f) : vox::Vec4(0.78f, 0.82f, 0.88f, 1.0f));
                float vw = renderer.measure_text(val_str, 0.78f);
                renderer.draw_text(ctrl_x + ctrl_w - vw, row_y + 6.0f, val_str, {0.90f, 0.92f, 0.95f, 1.0f}, 0.78f);
                row_y += row_step;
                return val;
            };

            bool settings_changed = false;
            if (settings_tab == 0) {
                if (draw_option("Window mode", fullscreen ? "Fullscreen" : "Windowed")) {
                    fullscreen = !fullscreen;
                    SDL_SetWindowFullscreen(window, fullscreen);
                    settings_changed = true;
                }
                std::string res_str = std::to_string(resolutions[res_index].first) + " x " + std::to_string(resolutions[res_index].second);
                if (draw_option("Window resolution", res_str, !fullscreen)) {
                    res_index = (res_index + 1) % 3;
                    if (!fullscreen) {
                        SDL_SetWindowSize(window, resolutions[res_index].first, resolutions[res_index].second);
                    }
                    settings_changed = true;
                }
                if (draw_option("VSync", vsync ? "On" : "Off")) {
                    vsync = !vsync;
                    renderer.set_vsync(vsync);
                    settings_changed = true;
                }
                static constexpr int kFpsSteps[10] = {30, 45, 60, 75, 90, 120, 144, 165, 240, 0};
                int fps_idx = 9;
                for (int i = 0; i < 10; ++i) {
                    if (kFpsSteps[i] == max_fps) {
                        fps_idx = i;
                        break;
                    }
                }
                const std::string fps_label = (max_fps <= 0) ? "Unlimited" : (std::to_string(max_fps) + " FPS");
                const int new_fps_idx = int(std::lround(draw_slider(
                    10, "Max FPS", float(fps_idx), 0.0f, 9.0f, 1.0f, fps_label)));
                if (new_fps_idx != fps_idx) {
                    max_fps = kFpsSteps[std::clamp(new_fps_idx, 0, 9)];
                    settings_changed = true;
                }
            } else if (settings_tab == 1) {
                const bool has_dlss = renderer.dlss_available();
                const bool has_fsr4 = renderer.fsr4_available();

                std::vector<vox::AAMode> aa_options{vox::AAMode::Off, vox::AAMode::FSR3};
                if (has_fsr4) aa_options.push_back(vox::AAMode::FSR4);
                if (has_dlss) aa_options.push_back(vox::AAMode::DLSS);

                auto aa_name = [](vox::AAMode mode) -> const char* {
                    switch (mode) {
                        case vox::AAMode::Off: return "Desativado";
                        case vox::AAMode::FSR3: return "FSR 3 / TAAU";
                        case vox::AAMode::FSR4: return "FSR 4.1 (Vulkan ML)";
                        case vox::AAMode::DLSS: return "NVIDIA DLSS / DLAA";
                    }
                    return "Desativado";
                };
                if (draw_option("Antisserrilhamento", aa_name(aa_mode))) {
                    auto it = std::find(aa_options.begin(), aa_options.end(), aa_mode);
                    const size_t next = it == aa_options.end() ? 0 : (std::distance(aa_options.begin(), it) + 1) % aa_options.size();
                    aa_mode = aa_options[next];
                    if (aa_mode == vox::AAMode::FSR4) use_fsr4 = true;
                    if (aa_mode == vox::AAMode::FSR3 || aa_mode == vox::AAMode::Off) use_fsr4 = false;
                    if (aa_mode == vox::AAMode::Off) fsr_mode = vox::FSRMode::Off;
                    else if (aa_mode == vox::AAMode::DLSS && fsr_level == vox::FSRMode::NativeAA) fsr_mode = vox::FSRMode::DLAA;
                    else fsr_mode = fsr_level;
                    settings_changed = true;
                }

                const char* level_names_fsr[] = {
                    "Nativo (100%)",
                    "Quality (67%)",
                    "Balanced (59%)",
                    "Performance (50%)",
                    "Ultra Performance (33%)"
                };
                const char* level_names_dlss[] = {
                    "DLAA (100%)",
                    "Quality (67%)",
                    "Balanced (59%)",
                    "Performance (50%)",
                    "Ultra Performance (33%)"
                };
                const char* const* level_names = aa_mode == vox::AAMode::DLSS ? level_names_dlss : level_names_fsr;
                if (draw_option("Nivel do upscaling",
                                aa_mode == vox::AAMode::Off ? "Não utilizado"
                                : level_names[std::clamp(int(fsr_level) - 1, 0, 4)],
                                aa_mode != vox::AAMode::Off)) {
                    const int next_level = (std::clamp(int(fsr_level), 1, 5) % 5) + 1;
                    fsr_level = static_cast<vox::FSRMode>(next_level);
                    if (aa_mode == vox::AAMode::DLSS && fsr_level == vox::FSRMode::NativeAA) fsr_mode = vox::FSRMode::DLAA;
                    else if (aa_mode != vox::AAMode::Off) fsr_mode = fsr_level;
                    settings_changed = true;
                }

                if (!has_dlss) {
                    const std::string dlss_status = renderer.dlss_status();
                    const std::string dlss_ui_status = dlss_status.find("ARM64") != std::string::npos
                        ? "ARM64 DLLs; x64 needed"
                        : dlss_status.find("runtime not found") != std::string::npos
                            ? "Streamline runtime not found"
                            : "Unavailable (see startup log)";
                    draw_option("NVIDIA DLSS", dlss_ui_status, false);
                }
                if (draw_check("Frame Generation (2x)", frame_gen, true, "Off")) {
                    frame_gen = !frame_gen;
                    settings_changed = true;
                }
                const bool has_rt = renderer.rt_supported();
                const int shadow_mode = rt_shadows ? 2 : (shadows_enabled ? 1 : 0);
                const char* shadow_mode_name = shadow_mode == 2 ? "Ray Tracing (near) + LOD distant"
                                            : shadow_mode == 1 ? "Standard + LOD distant"
                                                               : "Off";
                if (draw_option("Shadow mode", has_rt ? shadow_mode_name : (shadow_mode == 1 ? "Standard + LOD distant" : "Off"), true)) {
                    if (has_rt) {
                        const int next_mode = (shadow_mode + 1) % 3;
                        shadows_enabled = next_mode == 1;
                        rt_shadows = next_mode == 2;
                    } else {
                        shadows_enabled = !shadows_enabled;
                        rt_shadows = false;
                    }
                    settings_changed = true;
                }
                if (draw_check("Ray Tracing Reflections", rt_reflections, has_rt, has_rt ? "Disabled" : "Unavailable")) {
                    rt_reflections = !rt_reflections;
                    settings_changed = true;
                }
                if (draw_check("Ray Tracing AO", rt_ao, has_rt, has_rt ? "Disabled" : "Unavailable")) {
                    rt_ao = !rt_ao;
                    settings_changed = true;
                }
                float rd = draw_slider(0, "Render distance", float(horiz_dist), 4.0f, 30.0f, 1.0f,
                                       std::to_string(horiz_dist) + " chunks");
                if (int(rd) != horiz_dist) {
                    horiz_dist = int(rd);
                    world.set_render_distance(horiz_dist, vert_dist);
                    settings_changed = true;
                }
                float vd = draw_slider(1, "Vertical render distance", float(vert_dist), 2.0f, 6.0f, 1.0f,
                                       std::to_string(vert_dist) + " chunks");
                if (int(vd) != vert_dist) {
                    vert_dist = int(vd);
                    world.set_render_distance(horiz_dist, vert_dist);
                    settings_changed = true;
                }
                if (draw_check("Distance fog", distance_fog_enabled)) {
                    distance_fog_enabled = !distance_fog_enabled;
                    settings_changed = true;
                }
                float fs = draw_slider(2, "Fog starts at", fog_start_ratio * 100.0f, 45.0f, 75.0f, 5.0f,
                                       std::to_string(int(std::round(fog_start_ratio * 100.0f))) + "%", distance_fog_enabled);
                if (std::abs(fs / 100.0f - fog_start_ratio) > 0.001f) {
                    fog_start_ratio = fs / 100.0f;
                    settings_changed = true;
                }
            } else if (settings_tab == 2) {
                float mv = draw_slider(3, "Master volume", audio.master_volume() * 100.0f, 0.0f, 100.0f, 1.0f,
                                       std::to_string(int(std::round(audio.master_volume() * 100.0f))) + "%");
                if (std::abs(mv / 100.0f - audio.master_volume()) > 0.001f) {
                    audio.set_master_volume(mv / 100.0f);
                    settings_changed = true;
                }
                float mus = draw_slider(4, "Music", music_volume * 100.0f, 0.0f, 100.0f, 1.0f,
                                        std::to_string(int(std::round(music_volume * 100.0f))) + "%") / 100.0f;
                if (std::abs(mus - music_volume) > 0.001f) {
                    music_volume = mus;
                    settings_changed = true;
                }
                float sv = draw_slider(5, "Effects", audio.sfx_volume() * 100.0f, 0.0f, 100.0f, 1.0f,
                                       std::to_string(int(std::round(audio.sfx_volume() * 100.0f))) + "%");
                if (std::abs(sv / 100.0f - audio.sfx_volume()) > 0.001f) {
                    audio.set_sfx_volume(sv / 100.0f);
                    settings_changed = true;
                }
            } else {
                if (draw_check("Cheats / comandos", cheats)) { cheats = !cheats; settings_changed = true; }
                static const char* difficulty_names[] = {"Peaceful", "Easy", "Normal", "Hard"};
                if (draw_option("Survival difficulty", difficulty_names[std::clamp(difficulty,0,3)])) {
                    difficulty=(difficulty+1)%4; active_world_info.difficulty=difficulty; save_current_world(); settings_changed=true;
                }
                float op = draw_slider(6, "Console opacity", console_opacity * 100.0f, 10.0f, 100.0f, 5.0f,
                                       std::to_string(int(std::round(console_opacity * 100.0f))) + "%");
                if (std::abs(op / 100.0f - console_opacity) > 0.001f) { console_opacity = op / 100.0f; settings_changed = true; }
            }

            if (settings_changed) {
                sync_and_save_settings();
            }

            Button save_btn{px + pw * 0.5f - 160.0f, py + ph - 52.0f, 150.0f, 36.0f, "Save"};
            Button back_btn{px + pw * 0.5f + 10.0f, py + ph - 52.0f, 150.0f, 36.0f, "Back"};
            draw_button(renderer, save_btn, mx, my);
            draw_button(renderer, back_btn, mx, my);
            if (lmb_clicked && save_btn.contains(mx, my)) {
                sync_and_save_settings();
            }
            if (lmb_clicked && back_btn.contains(mx, my)) {
                sync_and_save_settings();
                active_slider = -1;
                state = settings_return;
            }
        } else if (state == AppState::PLAYING || state == AppState::PAUSED) {
            if (world.is_initial_loading()) {
                renderer.draw_rect(0, 0, sw, sh, {0.04f, 0.06f, 0.10f, 0.85f});
                float p = world.initial_loading_progress();
                std::string msg = "Generating World... " + std::to_string(int(p * 100.0f)) + "%";
                float mw = renderer.measure_text(msg, 1.2f);
                renderer.draw_text((sw - mw) * 0.5f, sh * 0.45f, msg, {0.95f, 0.97f, 1.0f, 1.0f}, 1.2f);
                float bar_w = 340.0f, bar_h = 18.0f;
                renderer.draw_rect((sw - bar_w) * 0.5f, sh * 0.52f, bar_w, bar_h, {0.15f, 0.18f, 0.24f, 1.0f});
                renderer.draw_rect((sw - bar_w) * 0.5f, sh * 0.52f, bar_w * p, bar_h, {0.28f, 0.68f, 0.45f, 1.0f});
            } else {
                // Hurt flash overlay
                if (!creative_mode && player.hurt_flash > 0.0f) {
                    renderer.draw_rect(0, 0, sw, sh, {0.85f, 0.08f, 0.08f, player.hurt_flash * 0.28f});
                }

                // Crosshair + Survival break progress
                if (!mouse_unlocked && state == AppState::PLAYING && (creative_mode || player.hp > 0)) {
                    float cx = sw * 0.5f, cy = sh * 0.5f;
                    renderer.draw_rect(cx - 8.0f, cy - 1.5f, 16.0f, 3.0f, {1.0f, 1.0f, 1.0f, 0.85f});
                    renderer.draw_rect(cx - 1.5f, cy - 8.0f, 3.0f, 16.0f, {1.0f, 1.0f, 1.0f, 0.85f});
                    if (!creative_mode && player.break_progress > 0.01f) {
                        float bw = 44.0f, bh = 5.0f;
                        renderer.draw_rect(cx - bw * 0.5f, cy + 16.0f, bw, bh, {0.08f, 0.10f, 0.14f, 0.85f});
                        renderer.draw_rect(cx - bw * 0.5f, cy + 16.0f, bw * std::min(1.0f, player.break_progress), bh, {0.95f, 0.82f, 0.25f, 0.95f});
                    }
                }

                // Debug HUD
                if (show_debug) {
                    const char* mode_str = player.mode == vox::PlayerMode::WALK ? "WALK"
                                         : (player.mode == vox::PlayerMode::FLY ? "FLY" : "NOCLIP");
                    const vox::IVec3 cur_cp = vox::WorldManager::world_to_chunk(
                        int32_t(std::floor(player.position.x)),
                        int32_t(std::floor(player.position.y)),
                        int32_t(std::floor(player.position.z)));
                    char fps_buf[48];
                    if (frame_gen) {
                        std::snprintf(fps_buf, sizeof(fps_buf), "%d (%dx2 FG)", current_fps * 2, current_fps);
                    } else {
                        std::snprintf(fps_buf, sizeof(fps_buf), "%d", current_fps);
                    }
                    char buf[256];
                    std::snprintf(buf, sizeof(buf),
                                  "FPS: %s  |  XYZ: %.1f, %.1f, %.1f  |  Chunk: %d, %d, %d  |  Mode: %s  |  Hour: %.1f",
                                  fps_buf, player.position.x, player.position.y, player.position.z,
                                  cur_cp.x, cur_cp.y, cur_cp.z, mode_str, day_night.hour);
                    const std::string biome_name = world.biome_name_at(
                        int32_t(std::floor(player.position.x)),
                        int32_t(std::floor(player.position.z)));
                    char buf2[224];
                    std::snprintf(buf2, sizeof(buf2),
                                  "Biome: %s  |  F3+C Wireframe: %s  |  F3+G Borders: %s  |  F3+O Occlusion: %s",
                                  biome_name.c_str(),
                                  debug_wireframe ? "ON" : "OFF",
                                  debug_chunk_borders ? "ON" : "OFF",
                                  occlusion_culling ? "ON" : "OFF");
                    const auto& cs = renderer.culling_stats();
                    const int bf_pct = (cs.total_visible_tris > 0)
                        ? int(std::round(100.0 * double(cs.culled_backface_tris) / double(cs.total_visible_tris)))
                        : 0;
                    char buf3[256];
                    std::snprintf(buf3, sizeof(buf3),
                                  "Culling: Sec %u/%u (Frust:%u CaveGraph:%u HiZ:%u) | Tris: %.1fk (-%d%% faces) | Shadow: %u/%u",
                                  cs.drawn_sections, cs.total_sections_with_geo,
                                  cs.culled_frustum, cs.culled_cave_graph, cs.culled_hiz,
                                  double(cs.drawn_tris) / 1000.0, bf_pct,
                                  cs.shadow_sections_drawn, cs.shadow_sections_total);
                    const float box_w = std::max({
                        renderer.measure_text(buf, 0.9f),
                        renderer.measure_text(buf2, 0.85f),
                        renderer.measure_text(buf3, 0.82f)
                    }) + 16.0f;
                    renderer.draw_rect(10.0f, 10.0f, box_w, 72.0f, {0.04f, 0.06f, 0.10f, 0.68f});
                    renderer.draw_text(18.0f, 14.0f, buf, {0.95f, 0.97f, 1.0f, 1.0f}, 0.9f);
                    renderer.draw_text(18.0f, 36.0f, buf2, {0.72f, 0.86f, 0.98f, 0.95f}, 0.85f);
                    renderer.draw_text(18.0f, 58.0f, buf3, {0.65f, 0.96f, 0.72f, 0.95f}, 0.82f);
                }

                // Hotbar (9 slots)
                if (hotbar_label_timer > 0.0f) hotbar_label_timer = std::max(0.0f, hotbar_label_timer - dt);
                const float slot_sz = 48.0f, gap = 6.0f;
                const float hb_w = 9 * slot_sz + 8 * gap + 16.0f;
                const float hb_x = (sw - hb_w) * 0.5f;
                const float hb_y = sh - slot_sz - 22.0f;
                if (!mouse_unlocked) {
                    renderer.draw_rect(hb_x, hb_y - 8.0f, hb_w, slot_sz + 16.0f, {0.07f, 0.09f, 0.13f, 0.82f});
                    renderer.draw_rect_outline(hb_x, hb_y - 8.0f, hb_w, slot_sz + 16.0f, 2.0f, {0.30f, 0.36f, 0.48f, 0.9f});

                    for (int i = 0; i < vox::Inventory::HOTBAR_SIZE; ++i) {
                        float sx = hb_x + 8.0f + i * (slot_sz + gap);
                        bool sel = (i == inventory.selected_hotbar);
                        renderer.draw_rect(sx, hb_y, slot_sz, slot_sz,
                                           sel ? vox::Vec4(0.25f, 0.33f, 0.46f, 0.95f) : vox::Vec4(0.14f, 0.17f, 0.22f, 0.88f));
                        renderer.draw_rect_outline(sx, hb_y, slot_sz, slot_sz, sel ? 3.0f : 1.0f,
                                                   sel ? vox::Vec4(0.95f, 0.85f, 0.35f, 1.0f) : vox::Vec4(0.35f, 0.40f, 0.50f, 0.8f));
                        const auto& slot = inventory.hotbar()[i];
                        if (!slot.empty()) {
                            renderer.draw_block_icon(sx + 6.0f, hb_y + 6.0f, slot_sz - 12.0f, slot.item_id);
                            if (slot.count > 1) {
                                renderer.draw_text(sx + 4.0f, hb_y + slot_sz - 18.0f, std::to_string(slot.count), {1, 1, 1, 1}, 0.75f);
                            }
                            if (vox::is_item_id(slot.item_id) && slot.durability >= 0) {
                                int max_d = vox::get_item_def(slot.item_id).max_durability;
                                if (max_d > 0 && slot.durability < max_d) {
                                    float frac = std::clamp(float(slot.durability) / float(max_d), 0.0f, 1.0f);
                                    renderer.draw_rect(sx + 6.0f, hb_y + slot_sz - 7.0f, slot_sz - 12.0f, 4.0f, {0.08f, 0.08f, 0.10f, 0.9f});
                                    renderer.draw_rect(sx + 6.0f, hb_y + slot_sz - 7.0f, (slot_sz - 12.0f) * frac, 4.0f,
                                                       {1.0f - frac, frac, 0.15f, 0.95f});
                                }
                            }
                        }
                    }

                    // Survival Health Bar above hotbar
                    if (!creative_mode) {
                        float hp_y = hb_y - 26.0f;
                        static constexpr const char* heart[6] = {"0110110", "1111111", "1111111", "0111110", "0011100", "0001000"};
                        for (int h = 0; h < 10; ++h) {
                            float hx = hb_x + 8.0f + h * 18.0f;
                            int seg = player.hp - h * 2;
                            for (int yy=0; yy<6; ++yy) for (int xx=0; xx<7; ++xx) if (heart[yy][xx]=='1') {
                                const bool filled = seg >= 2 || (seg == 1 && xx < 4);
                                renderer.draw_rect(hx + xx*2.0f, hp_y + yy*2.0f, 2.0f, 2.0f,
                                    filled ? vox::Vec4(0.95f,0.16f,0.24f,1.0f) : vox::Vec4(0.19f,0.12f,0.15f,0.95f));
                            }
                        }
                        char hp_buf[32];
                        std::snprintf(hp_buf, sizeof(hp_buf), "HP %d/%d  Armor %d", player.hp, player.max_hp, player.armor_points);
                        renderer.draw_text(hb_x + 196.0f, hp_y - 2.0f, hp_buf, {1.0f, 0.78f, 0.80f, 0.95f}, 0.72f);
                        if (player.poison_timer > 0.0f) {
                            const std::string poison = "Poison " + std::to_string(int(std::ceil(player.poison_timer))) + "s";
                            renderer.draw_text(sw - renderer.measure_text(poison, 0.72f) - 18.0f,
                                               hp_y - 2.0f, poison, {0.72f, 0.95f, 0.38f, 0.95f}, 0.72f);
                        }
                        for (int i=0;i<10;++i) {
                            const float x=hb_x+8.0f+i*18.0f;
                            renderer.draw_rect(x,hp_y-10.0f,14.0f,5.0f,{0.12f,0.10f,0.08f,0.9f});
                            if (player.hunger >= (i+1)*2) renderer.draw_rect(x,hp_y-10.0f,14.0f,5.0f,{0.94f,0.62f,0.18f,1.0f});
                            else if (player.hunger > i*2) renderer.draw_rect(x,hp_y-10.0f,7.0f,5.0f,{0.94f,0.62f,0.18f,1.0f});
                        }
                        if (player.oxygen < 10.0f) for (int i=0;i<10;++i) {
                            const float x=hb_x+8.0f+i*18.0f;
                            renderer.draw_rect(x,hp_y-18.0f,14.0f,5.0f,{0.10f,0.12f,0.15f,0.9f});
                            if (player.oxygen >= i+1) renderer.draw_rect(x,hp_y-18.0f,14.0f,5.0f,{0.30f,0.72f,0.98f,1.0f});
                        }
                        const float xp_w=170.0f, xp_x=(sw-xp_w)*0.5f, xp_y=hb_y-5.0f;
                        renderer.draw_rect(xp_x,xp_y,xp_w,4.0f,{0.08f,0.10f,0.08f,0.9f});
                        renderer.draw_rect(xp_x,xp_y,xp_w*player.experience_progress(),4.0f,{0.32f,0.92f,0.18f,1.0f});
                        if (player.experience_level()>0) renderer.draw_text(xp_x+xp_w+5.0f,xp_y-8.0f,std::to_string(player.experience_level()),{0.7f,1.0f,0.35f,1.0f},0.62f);
                    }

                    if (player.status_msg_timer > 0.0f && !player.status_msg.empty()) {
                        float alpha = std::min(1.0f, player.status_msg_timer * 1.5f);
                        float tw = renderer.measure_text(player.status_msg, 0.82f);
                        renderer.draw_text((sw - tw) * 0.5f, hb_y - 68.0f, player.status_msg, {0.78f, 0.96f, 0.72f, alpha}, 0.82f);
                    }

                    if (hotbar_label_timer > 0.0f) {
                        uint16_t sel_id = inventory.selected_block_id();
                        if (sel_id != 0) {
                            const std::string dname = vox::item_display_name(sel_id, *block_reg);
                            float alpha = std::min(1.0f, hotbar_label_timer * 1.5f);
                            float tw = renderer.measure_text(dname, 0.9f);
                            renderer.draw_text((sw - tw) * 0.5f, hb_y - 48.0f, dname, {1.0f, 1.0f, 0.88f, alpha}, 0.9f);
                        }
                    }
                }

                // Survival Death & Respawn Overlay
                if (!creative_mode && player.hp <= 0 && state == AppState::PLAYING) {
                    renderer.draw_rect(0, 0, sw, sh, {0.42f, 0.04f, 0.04f, 0.65f});
                    const std::string dtitle = "YOU DIED!";
                    float dtw = renderer.measure_text(dtitle, 2.2f);
                    renderer.draw_text((sw - dtw) * 0.5f, sh * 0.34f, dtitle, {1.0f, 0.85f, 0.85f, 1.0f}, 2.2f);
                    Button respawn_btn{(sw - 220.0f) * 0.5f, sh * 0.48f, 220.0f, 46.0f, "Respawn"};
                    draw_button(renderer, respawn_btn, mx, my);
                    if (lmb_clicked && respawn_btn.contains(mx, my)) {
                        const vox::Vec3 spawn_pos = active_world_info.has_spawn_point
                            ? active_world_info.player_spawn_pos
                            : vox::Vec3(0.5f, float(world.find_spawn_y(0, 0)), 0.5f);
                        if (!keep_inventory) {
                            inventory.clear_all();
                            player.equipped_armor = {};
                            player.equipped_armor_durability = {{-1,-1,-1,-1}};
                            player.armor_points = 0;
                            player.experience = 0;
                        }
                        player.respawn(spawn_pos, audio);
                        death_registered_for_life = false;
                        mouse_unlocked = false;
                        set_relative_mouse(true);
                    }
                }

                // Minecraft-style Inventory & Creative Menu (E or F1)
                if (mouse_unlocked && state == AppState::PLAYING) {
                    const bool shift_held = SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_LSHIFT] ||
                                            SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_RSHIFT];
                    std::string hovered_tip;

                    auto draw_slot_box = [&](float sx, float sy, uint16_t id, int count, int dur = -1, bool highlight = false) {
                        bool hov = (mx >= sx && mx <= sx + 48.0f && my >= sy && my <= sy + 48.0f);
                        renderer.draw_rect(sx, sy, 48.0f, 48.0f,
                                           highlight ? vox::Vec4(0.24f, 0.30f, 0.40f, 0.96f)
                                                     : (hov ? vox::Vec4(0.22f, 0.27f, 0.36f, 0.95f) : vox::Vec4(0.13f, 0.16f, 0.21f, 0.95f)));
                        renderer.draw_rect_outline(sx, sy, 48.0f, 48.0f, highlight ? 2.0f : 1.0f,
                                                   highlight ? vox::Vec4(0.95f, 0.85f, 0.35f, 1.0f)
                                                             : (hov ? vox::Vec4(0.65f, 0.72f, 0.85f, 0.95f) : vox::Vec4(0.32f, 0.37f, 0.46f, 0.85f)));
                        if (id != 0 && count > 0) {
                            renderer.draw_block_icon(sx + 6.0f, sy + 6.0f, 36.0f, id);
                            if (count > 1) {
                                renderer.draw_text(sx + 4.0f, sy + 30.0f, std::to_string(count), {1, 1, 1, 1}, 0.75f);
                            }
                            if (vox::is_item_id(id) && dur >= 0) {
                                int max_d = vox::get_item_def(id).max_durability;
                                if (max_d > 0 && dur < max_d) {
                                    float frac = std::clamp(float(dur) / float(max_d), 0.0f, 1.0f);
                                    renderer.draw_rect(sx + 6.0f, sy + 41.0f, 36.0f, 4.0f, {0.08f, 0.08f, 0.10f, 0.9f});
                                    renderer.draw_rect(sx + 6.0f, sy + 41.0f, 36.0f * frac, 4.0f, {1.0f - frac, frac, 0.15f, 0.95f});
                                }
                            }
                            if (hov) hovered_tip = vox::item_tooltip(id, dur, *block_reg);
                        }
                        return hov;
                    };

                    auto move_to_chest = [&](vox::InventorySlot& source) {
                        ChestData* chest = find_chest_data(open_chest_pos);
                        if (!chest || source.empty()) return false;
                        const int max_stack = std::max(1, vox::item_max_stack(source.item_id));
                        int remaining = source.count;
                        if (max_stack > 1) {
                            for (auto& dst : chest->slots) {
                                if (dst.item_id != source.item_id || dst.count >= max_stack) continue;
                                const int moved = std::min(remaining, max_stack - dst.count);
                                dst.count += moved;
                                remaining -= moved;
                                if (remaining == 0) break;
                            }
                        }
                        for (auto& dst : chest->slots) {
                            if (remaining == 0) break;
                            if (!dst.empty()) continue;
                            const int moved = std::min(remaining, max_stack);
                            dst = {source.item_id, moved, source.durability};
                            remaining -= moved;
                        }
                        const bool moved_any = remaining < source.count;
                        source.count = remaining;
                        if (source.count <= 0) source.clear();
                        return moved_any;
                    };

                    auto move_to_furnace = [&](vox::InventorySlot& source) {
                        FurnaceData* furnace = find_furnace_data(open_furnace_pos);
                        if (!furnace || source.empty()) return false;
                        vox::InventorySlot* destination = nullptr;
                        if (furnace_result(source.item_id) != 0) destination = &furnace->input;
                        else if (is_furnace_fuel(source.item_id)) destination = &furnace->fuel;
                        if (!destination) return false;
                        const int max_stack = std::max(1, vox::item_max_stack(source.item_id));
                        if (!destination->empty() && destination->item_id != source.item_id) return false;
                        const int room = destination->empty() ? max_stack : max_stack - destination->count;
                        const int moved = std::min(source.count, room);
                        if (moved <= 0) return false;
                        if (destination->empty()) *destination = {source.item_id, moved, source.durability};
                        else destination->count += moved;
                        source.count -= moved;
                        if (source.count <= 0) source.clear();
                        return true;
                    };

                    auto handle_slot_interact = [&](vox::InventorySlot& slot, bool is_hotbar, int idx, bool allow_quick_move) {
                        const int held_max = vox::item_max_stack(held_item_id);
                        if (lmb_clicked) {
                            if (allow_quick_move && shift_held) {
                                const bool moved = chest_open ? move_to_chest(slot)
                                                  : furnace_open ? move_to_furnace(slot)
                                                                 : inventory.quick_move(is_hotbar, idx);
                                if (moved) audio.play(vox::SoundEffect::UiClick, 0.4f);
                            } else if (held_item_id == 0) {
                                if (!slot.empty()) {
                                    held_item_id = slot.item_id;
                                    held_item_count = slot.count;
                                    held_item_durability = slot.durability;
                                    slot.clear();
                                    last_lmb_time = elapsed_time;
                                    last_lmb_item = held_item_id;
                                    audio.play(vox::SoundEffect::UiClick, 0.4f);
                                }
                            } else if (slot.empty()) {
                                // Double-click gather matching items from inventory
                                if (elapsed_time - last_lmb_time < 0.32f && last_lmb_item == held_item_id && held_max > 1) {
                                    auto gather_from = [&](auto& arr) {
                                        for (auto& s : arr) {
                                            if (&s == &slot || s.empty() || s.item_id != held_item_id) continue;
                                            int take = std::min(s.count, held_max - held_item_count);
                                            if (take <= 0) break;
                                            held_item_count += take;
                                            s.count -= take;
                                            if (s.count <= 0) s.clear();
                                        }
                                    };
                                    gather_from(const_cast<std::array<vox::InventorySlot, vox::Inventory::BACKPACK_SIZE>&>(inventory.backpack()));
                                    gather_from(const_cast<std::array<vox::InventorySlot, vox::Inventory::HOTBAR_SIZE>&>(inventory.hotbar()));
                                    last_lmb_time = -10.0f;
                                    audio.play(vox::SoundEffect::ItemPickup, 0.5f);
                                } else {
                                    slot.item_id = held_item_id;
                                    slot.count = held_item_count;
                                    slot.durability = held_item_durability;
                                    held_item_id = 0;
                                    held_item_count = 0;
                                    held_item_durability = -1;
                                    audio.play(vox::SoundEffect::UiClick, 0.4f);
                                }
                            } else if (slot.item_id == held_item_id && held_max > 1) {
                                int add = std::min(held_item_count, held_max - slot.count);
                                slot.count += add;
                                held_item_count -= add;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                audio.play(vox::SoundEffect::UiClick, 0.4f);
                            } else {
                                std::swap(held_item_id, slot.item_id);
                                std::swap(held_item_count, slot.count);
                                std::swap(held_item_durability, slot.durability);
                                audio.play(vox::SoundEffect::UiClick, 0.4f);
                            }
                        } else if (rmb_clicked) {
                            drag_visited.push_back(&slot);
                            if (held_item_id == 0) {
                                if (!slot.empty()) {
                                    int take = (slot.count + 1) / 2;
                                    held_item_id = slot.item_id;
                                    held_item_count = take;
                                    held_item_durability = slot.durability;
                                    slot.count -= take;
                                    if (slot.count <= 0) slot.clear();
                                    audio.play(vox::SoundEffect::UiClick, 0.35f);
                                }
                            } else if (slot.empty()) {
                                slot.item_id = held_item_id;
                                slot.count = 1;
                                slot.durability = held_item_durability;
                                --held_item_count;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                audio.play(vox::SoundEffect::UiClick, 0.35f);
                            } else if (slot.item_id == held_item_id && slot.count < held_max) {
                                ++slot.count;
                                --held_item_count;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                audio.play(vox::SoundEffect::UiClick, 0.35f);
                            } else {
                                std::swap(held_item_id, slot.item_id);
                                std::swap(held_item_count, slot.count);
                                std::swap(held_item_durability, slot.durability);
                                audio.play(vox::SoundEffect::UiClick, 0.35f);
                            }
                        } else if (dragging_rmb && held_item_id != 0 && held_item_count > 0 && held_max > 1) {
                            bool visited = std::find(drag_visited.begin(), drag_visited.end(), &slot) != drag_visited.end();
                            if (!visited && (slot.empty() || (slot.item_id == held_item_id && slot.count < held_max))) {
                                drag_visited.push_back(&slot);
                                if (slot.empty()) {
                                    slot.item_id = held_item_id;
                                    slot.count = 1;
                                    slot.durability = held_item_durability;
                                } else {
                                    ++slot.count;
                                }
                                --held_item_count;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                audio.play(vox::SoundEffect::UiClick, 0.25f);
                            }
                        }
                    };

                    auto handle_chest_slot_interact = [&](vox::InventorySlot& slot) {
                        if (lmb_clicked) {
                            if (shift_held && held_item_id == 0 && !slot.empty()) {
                                const int moved = inventory.add_item_count(slot.item_id, slot.count, slot.durability);
                                if (moved > 0) {
                                    slot.count -= moved;
                                    if (slot.count <= 0) slot.clear();
                                    audio.play(vox::SoundEffect::UiClick, 0.4f);
                                }
                            } else if (held_item_id == 0 && !slot.empty()) {
                                held_item_id = slot.item_id;
                                held_item_count = slot.count;
                                held_item_durability = slot.durability;
                                slot.clear();
                                audio.play(vox::SoundEffect::UiClick, 0.4f);
                            } else if (slot.empty()) {
                                const int moved = std::min(held_item_count, std::max(1, vox::item_max_stack(held_item_id)));
                                slot = {held_item_id, moved, held_item_durability};
                                held_item_count -= moved;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                audio.play(vox::SoundEffect::UiClick, 0.4f);
                            } else if (slot.item_id == held_item_id && vox::item_max_stack(held_item_id) > 1) {
                                const int moved = std::min(held_item_count, vox::item_max_stack(held_item_id) - slot.count);
                                slot.count += moved;
                                held_item_count -= moved;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                audio.play(vox::SoundEffect::UiClick, 0.4f);
                            } else {
                                std::swap(held_item_id, slot.item_id);
                                std::swap(held_item_count, slot.count);
                                std::swap(held_item_durability, slot.durability);
                                audio.play(vox::SoundEffect::UiClick, 0.4f);
                            }
                        } else if (rmb_clicked) {
                            drag_visited.push_back(&slot);
                            if (held_item_id == 0 && !slot.empty()) {
                                const int moved = (slot.count + 1) / 2;
                                held_item_id = slot.item_id;
                                held_item_count = moved;
                                held_item_durability = slot.durability;
                                slot.count -= moved;
                                if (slot.count <= 0) slot.clear();
                                audio.play(vox::SoundEffect::UiClick, 0.35f);
                            } else if (held_item_id != 0 && (slot.empty() || slot.item_id == held_item_id) &&
                                       slot.count < vox::item_max_stack(held_item_id)) {
                                if (slot.empty()) slot = {held_item_id, 0, held_item_durability};
                                ++slot.count;
                                --held_item_count;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                audio.play(vox::SoundEffect::UiClick, 0.35f);
                            }
                        } else if (dragging_rmb && held_item_id != 0 && held_item_count > 0 &&
                                   vox::item_max_stack(held_item_id) > 1) {
                            const bool visited = std::find(drag_visited.begin(), drag_visited.end(), &slot) != drag_visited.end();
                            if (!visited && (slot.empty() || (slot.item_id == held_item_id && slot.count < vox::item_max_stack(held_item_id)))) {
                                drag_visited.push_back(&slot);
                                if (slot.empty()) slot = {held_item_id, 0, held_item_durability};
                                ++slot.count;
                                --held_item_count;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                            }
                        }
                    };

                    auto handle_furnace_slot_interact = [&](vox::InventorySlot& slot, bool fuel_slot, bool output_slot) {
                        if (output_slot) {
                            if (held_item_id == 0 && !slot.empty() && (lmb_clicked || rmb_clicked)) {
                                const int moved = lmb_clicked ? slot.count : (slot.count + 1) / 2;
                                held_item_id = slot.item_id;
                                held_item_count = moved;
                                held_item_durability = slot.durability;
                                slot.count -= moved;
                                if (slot.count <= 0) slot.clear();
                                audio.play(vox::SoundEffect::UiClick, 0.4f);
                            } else if (lmb_clicked && held_item_id != 0 && slot.item_id == held_item_id &&
                                       vox::item_max_stack(held_item_id) > 1) {
                                const int moved = std::min(held_item_count,
                                    vox::item_max_stack(held_item_id) - slot.count);
                                slot.count += moved;
                                held_item_count -= moved;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                            }
                            return;
                        }
                        auto accepted = [&](uint16_t id) {
                            return fuel_slot ? is_furnace_fuel(id) : furnace_result(id) != 0;
                        };
                        if (lmb_clicked) {
                            if (held_item_id == 0 && !slot.empty()) {
                                held_item_id = slot.item_id;
                                held_item_count = slot.count;
                                held_item_durability = slot.durability;
                                slot.clear();
                            } else if (held_item_id != 0 && accepted(held_item_id)) {
                                const int max_stack = std::max(1, vox::item_max_stack(held_item_id));
                                if (slot.empty()) {
                                    const int moved = std::min(held_item_count, max_stack);
                                    slot = {held_item_id, moved, held_item_durability};
                                    held_item_count -= moved;
                                    if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                } else if (slot.item_id == held_item_id && slot.count < max_stack) {
                                    const int moved = std::min(held_item_count, max_stack - slot.count);
                                    slot.count += moved;
                                    held_item_count -= moved;
                                    if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                                } else if (accepted(slot.item_id)) {
                                    std::swap(held_item_id, slot.item_id);
                                    std::swap(held_item_count, slot.count);
                                    std::swap(held_item_durability, slot.durability);
                                }
                            }
                            audio.play(vox::SoundEffect::UiClick, 0.35f);
                        } else if (rmb_clicked) {
                            if (held_item_id == 0 && !slot.empty()) {
                                const int moved = (slot.count + 1) / 2;
                                held_item_id = slot.item_id;
                                held_item_count = moved;
                                held_item_durability = slot.durability;
                                slot.count -= moved;
                                if (slot.count <= 0) slot.clear();
                            } else if (held_item_id != 0 && accepted(held_item_id) &&
                                       (slot.empty() || slot.item_id == held_item_id) &&
                                       slot.count < vox::item_max_stack(held_item_id)) {
                                if (slot.empty()) slot = {held_item_id, 0, held_item_durability};
                                ++slot.count;
                                --held_item_count;
                                if (held_item_count <= 0) { held_item_id = 0; held_item_durability = -1; }
                            }
                            audio.play(vox::SoundEffect::UiClick, 0.35f);
                        }
                    };

                    // Darkened backdrop like Minecraft
                    renderer.draw_rect(0, 0, sw, sh, {0.02f, 0.03f, 0.05f, 0.55f});

                    const float win_w = 9 * 48.0f + 8 * 6.0f + 56.0f; // 536px
                    const float win_h = 460.0f;
                    const float wx = (sw - win_w) * 0.5f;
                    const float wy = (sh - win_h) * 0.5f + 10.0f;

                    // Top Creative Tabs (when creative_mode is active)
                    if (creative_mode && !chest_open && !furnace_open && !workbench_open) {
                        struct TabInfo { vox::CreativeTab tab; const char* label; uint16_t icon; };
                        const TabInfo tabs[5] = {
                            {vox::CreativeTab::BUILDING,     "Building",  voxel::block_ids::oak_planks},
                            {vox::CreativeTab::NATURAL,      "Nature",    voxel::block_ids::grass},
                            {vox::CreativeTab::FUNCTIONAL,   "Misc",      voxel::block_ids::torch},
                            {vox::CreativeTab::SEARCH,       "Search",    voxel::block_ids::diamond_ore},
                            {vox::CreativeTab::SURVIVAL_INV, "Inventory", voxel::block_ids::oak_log},
                        };
                        const float tab_w = 98.0f, tab_h = 38.0f;
                        for (int t = 0; t < 5; ++t) {
                            float tx = wx + 8.0f + t * (tab_w + 6.0f);
                            float ty = wy - tab_h + 2.0f;
                            bool active = (creative_tab == tabs[t].tab);
                            bool hov = (mx >= tx && mx <= tx + tab_w && my >= ty && my <= ty + tab_h);
                            renderer.draw_rect(tx, active ? ty - 4.0f : ty, tab_w, active ? tab_h + 4.0f : tab_h,
                                               active ? vox::Vec4(0.11f, 0.14f, 0.20f, 0.98f)
                                                      : (hov ? vox::Vec4(0.15f, 0.19f, 0.26f, 0.92f) : vox::Vec4(0.08f, 0.10f, 0.14f, 0.88f)));
                            renderer.draw_rect_outline(tx, active ? ty - 4.0f : ty, tab_w, active ? tab_h + 4.0f : tab_h, 2.0f,
                                                       active ? vox::Vec4(0.45f, 0.62f, 0.88f, 1.0f) : vox::Vec4(0.28f, 0.34f, 0.44f, 0.85f));
                            renderer.draw_block_icon(tx + 6.0f, (active ? ty - 4.0f : ty) + 7.0f, 22.0f, tabs[t].icon);
                            renderer.draw_text(tx + 32.0f, (active ? ty - 4.0f : ty) + 11.0f, tabs[t].label,
                                               active ? vox::Vec4(1, 1, 1, 1) : vox::Vec4(0.76f, 0.82f, 0.90f, 0.9f), 0.72f);
                            if (lmb_clicked && hov) {
                                creative_tab = tabs[t].tab;
                                creative_scroll = 0;
                                if (creative_tab == vox::CreativeTab::SEARCH) {
                                    search_focused = true;
                                    SDL_StartTextInput(window);
                                } else if (search_focused) {
                                    search_focused = false;
                                    SDL_StopTextInput(window);
                                }
                            }
                        }
                    }

                    // Main Inventory Window
                    renderer.draw_rect(wx, wy, win_w, win_h, {0.10f, 0.13f, 0.18f, 0.96f});
                    renderer.draw_rect_outline(wx, wy, win_w, win_h, 2.0f, {0.38f, 0.48f, 0.64f, 0.95f});

                    // World mode is selected when the world is created and stays fixed.
                    Button mode_btn{wx + win_w - 138.0f, wy + 8.0f, 124.0f, 24.0f,
                                   chest_open ? "Chest Storage"
                                   : furnace_open ? "Furnace"
                                   : workbench_open ? "Workbench"
                                                    : (creative_mode ? "World: Creative" : "World: Survival")};
                    draw_button(renderer, mode_btn, mx, my, true);

                    const float grid_x = wx + 16.0f;
                    const float hb_row_y = wy + win_h - 60.0f;
                    for (int armor_slot = 0; armor_slot < int(player.equipped_armor.size()); ++armor_slot) {
                        const float ex = wx + 228.0f + armor_slot * 38.0f;
                        const float ey = wy + 5.0f;
                        const uint16_t armor_id = player.equipped_armor[size_t(armor_slot)];
                        const bool hov = mx >= ex && mx <= ex + 30.0f && my >= ey && my <= ey + 30.0f;
                        renderer.draw_rect(ex, ey, 30.0f, 30.0f,
                                           hov ? vox::Vec4(0.22f,0.28f,0.38f,0.98f) : vox::Vec4(0.08f,0.10f,0.15f,0.96f));
                        renderer.draw_rect_outline(ex, ey, 30.0f, 30.0f, 1.0f,
                                                   hov ? vox::Vec4(0.72f,0.82f,0.98f,1.0f) : vox::Vec4(0.34f,0.40f,0.52f,0.9f));
                        if (vox::is_item_id(armor_id)) {
                            renderer.draw_block_icon(ex + 4.0f, ey + 4.0f, 22.0f, armor_id);
                            const auto& armor_def = vox::get_item_def(armor_id);
                            const int dur = player.equipped_armor_durability[size_t(armor_slot)];
                            if (armor_def.max_durability > 0 && dur >= 0) {
                                const float frac = std::clamp(float(dur) / float(armor_def.max_durability), 0.0f, 1.0f);
                                renderer.draw_rect(ex + 3.0f, ey + 27.0f, 24.0f, 2.0f, {0.08f,0.08f,0.10f,0.95f});
                                renderer.draw_rect(ex + 3.0f, ey + 27.0f, 24.0f * frac, 2.0f,
                                                   {1.0f-frac,frac,0.15f,0.95f});
                            }
                            if (hov) {
                                hovered_tip = vox::item_tooltip(armor_id, dur, *block_reg) + " (click to unequip)";
                                if (lmb_clicked) {
                                    if (inventory.add_item(armor_id, 1, dur)) {
                                        player.equipped_armor[size_t(armor_slot)] = 0;
                                        player.equipped_armor_durability[size_t(armor_slot)] = -1;
                                        player.armor_points = 0;
                                        for (uint16_t id : player.equipped_armor) {
                                            if (vox::is_item_id(id) && vox::get_item_def(id).category == vox::ItemCategory::ARMOR)
                                                player.armor_points += vox::get_item_def(id).armor_points;
                                        }
                                        audio.play(vox::SoundEffect::UiClick, 0.45f);
                                    } else {
                                        player.set_status("No inventory space");
                                    }
                                }
                            }
                        } else if (hov) {
                            hovered_tip = "Empty armor slot";
                        }
                    }

                    if (chest_open) {
                        ChestData* chest = find_chest_data(open_chest_pos);
                        renderer.draw_text(grid_x, wy + 12.0f, "Chest storage (E or Esc to close)", {0.92f, 0.95f, 1.0f, 1.0f}, 0.84f);
                        if (chest) {
                            for (int idx = 0; idx < int(chest->slots.size()); ++idx) {
                                const int col = idx % 9, row = idx / 9;
                                const float sx = grid_x + col * 54.0f;
                                const float sy = wy + 44.0f + row * 54.0f;
                                auto& slot = chest->slots[size_t(idx)];
                                if (draw_slot_box(sx, sy, slot.item_id, slot.count, slot.durability))
                                    handle_chest_slot_interact(slot);
                            }
                        }
                        renderer.draw_text(grid_x, wy + 210.0f, "Your inventory", {0.72f, 0.82f, 0.95f, 0.9f}, 0.78f);
                        for (int idx = 0; idx < vox::Inventory::BACKPACK_SIZE; ++idx) {
                            const int col = idx % 9, row = idx / 9;
                            const float sx = grid_x + col * 54.0f;
                            const float sy = wy + 224.0f + row * 54.0f;
                            auto& slot = inventory.slot_mut(false, idx);
                            if (draw_slot_box(sx, sy, slot.item_id, slot.count, slot.durability))
                                handle_slot_interact(slot, false, idx, true);
                        }
                    } else if (furnace_open) {
                        FurnaceData* furnace = find_furnace_data(open_furnace_pos);
                        renderer.draw_text(grid_x, wy + 12.0f, "Furnace (coal fuel; E or Esc to close)", {0.92f, 0.95f, 1.0f, 1.0f}, 0.82f);
                        renderer.draw_text(grid_x + 58.0f, wy + 40.0f, "Input", {0.72f,0.82f,0.95f,0.9f}, 0.7f);
                        renderer.draw_text(grid_x + 58.0f, wy + 108.0f, "Fuel", {0.72f,0.82f,0.95f,0.9f}, 0.7f);
                        renderer.draw_text(grid_x + 304.0f, wy + 40.0f, "Output", {0.72f,0.82f,0.95f,0.9f}, 0.7f);
                        if (furnace) {
                            const float input_x = grid_x + 54.0f, input_y = wy + 56.0f;
                            const float fuel_x = grid_x + 54.0f, fuel_y = wy + 124.0f;
                            const float output_x = grid_x + 300.0f, output_y = wy + 56.0f;
                            if (draw_slot_box(input_x, input_y, furnace->input.item_id, furnace->input.count, furnace->input.durability))
                                handle_furnace_slot_interact(furnace->input, false, false);
                            if (draw_slot_box(fuel_x, fuel_y, furnace->fuel.item_id, furnace->fuel.count, furnace->fuel.durability))
                                handle_furnace_slot_interact(furnace->fuel, true, false);
                            if (draw_slot_box(output_x, output_y, furnace->output.item_id, furnace->output.count, furnace->output.durability))
                                handle_furnace_slot_interact(furnace->output, false, true);
                            renderer.draw_text(grid_x + 188.0f, wy + 73.0f, "->", {0.85f,0.90f,1.0f,1.0f}, 1.2f);
                            renderer.draw_rect(grid_x + 170.0f, wy + 105.0f, 96.0f, 7.0f, {0.07f,0.08f,0.11f,0.95f});
                            renderer.draw_rect(grid_x + 170.0f, wy + 105.0f,
                                96.0f * std::clamp(furnace->cook_progress / 4.0f, 0.0f, 1.0f),
                                7.0f, {0.95f,0.65f,0.18f,1.0f});
                            const float fuel_fraction = furnace->burn_total > 0.0f
                                ? std::clamp(furnace->burn_time / furnace->burn_total, 0.0f, 1.0f) : 0.0f;
                            renderer.draw_rect(fuel_x + 6.0f, fuel_y + 50.0f, 36.0f, 4.0f, {0.07f,0.08f,0.11f,0.95f});
                            renderer.draw_rect(fuel_x + 6.0f, fuel_y + 50.0f, 36.0f * fuel_fraction, 4.0f,
                                               {0.96f,0.35f,0.12f,1.0f});
                        }
                        renderer.draw_text(grid_x, wy + 210.0f, "Your inventory", {0.72f, 0.82f, 0.95f, 0.9f}, 0.78f);
                        for (int idx = 0; idx < vox::Inventory::BACKPACK_SIZE; ++idx) {
                            const int col = idx % 9, row = idx / 9;
                            const float sx = grid_x + col * 54.0f;
                            const float sy = wy + 224.0f + row * 54.0f;
                            auto& slot = inventory.slot_mut(false, idx);
                            if (draw_slot_box(sx, sy, slot.item_id, slot.count, slot.durability))
                                handle_slot_interact(slot, false, idx, true);
                        }
                    } else if (creative_mode && !workbench_open && creative_tab != vox::CreativeTab::SURVIVAL_INV) {
                        // Creative Catalog View (9x5 scrollable grid)
                        if (creative_tab == vox::CreativeTab::SEARCH) {
                            renderer.draw_text(grid_x, wy + 12.0f, "Search Items", {0.92f, 0.95f, 1.0f, 1.0f}, 0.9f);
                            float sbx = grid_x + 112.0f, sby = wy + 8.0f, sbw = 240.0f, sbh = 24.0f;
                            renderer.draw_rect(sbx, sby, sbw, sbh, {0.06f, 0.08f, 0.12f, 0.98f});
                            renderer.draw_rect_outline(sbx, sby, sbw, sbh, 1.5f,
                                                       search_focused ? vox::Vec4(0.45f, 0.72f, 1.0f, 1.0f) : vox::Vec4(0.32f, 0.38f, 0.48f, 0.9f));
                            std::string sdisp = creative_search.empty() ? (search_focused ? "_" : "Type to search...")
                                                                        : (creative_search + (search_focused ? "_" : ""));
                            renderer.draw_text(sbx + 8.0f, sby + 4.0f, sdisp,
                                               creative_search.empty() && !search_focused ? vox::Vec4(0.5f, 0.56f, 0.65f, 0.9f)
                                                                                          : vox::Vec4(1, 1, 1, 1), 0.78f);
                            if (lmb_clicked) {
                                bool hit_sb = (mx >= sbx && mx <= sbx + sbw && my >= sby && my <= sby + sbh);
                                if (hit_sb && !search_focused) {
                                    search_focused = true;
                                    SDL_StartTextInput(window);
                                } else if (!hit_sb && search_focused) {
                                    search_focused = false;
                                    SDL_StopTextInput(window);
                                }
                            }
                        } else {
                            const char* title = creative_tab == vox::CreativeTab::BUILDING ? "Building Blocks"
                                              : creative_tab == vox::CreativeTab::NATURAL  ? "Natural Blocks"
                                                                                           : "Functional & Misc";
                            renderer.draw_text(grid_x, wy + 12.0f, title, {0.92f, 0.95f, 1.0f, 1.0f}, 0.95f);
                        }

                        const auto items = inventory.creative_items_for_tab(creative_tab, creative_search);
                        constexpr int COLS = 9;
                        constexpr int VIS_ROWS = 5;
                        const int total_rows = std::max(VIS_ROWS, int((items.size() + COLS - 1) / COLS));
                        const int max_scroll = std::max(0, total_rows - VIS_ROWS);
                        creative_scroll = std::clamp(creative_scroll, 0, max_scroll);

                        for (int r = 0; r < VIS_ROWS; ++r) {
                            for (int c = 0; c < COLS; ++c) {
                                const size_t item_idx = size_t(creative_scroll + r) * COLS + size_t(c);
                                float sx = grid_x + c * 54.0f;
                                float sy = wy + 44.0f + r * 54.0f;
                                uint16_t bid = (item_idx < items.size()) ? items[item_idx] : 0;
                                bool hov = draw_slot_box(sx, sy, bid, bid ? 1 : 0);
                                if (hov && bid != 0 && lmb_clicked) {
                                    int st = vox::item_max_stack(bid);
                                    int dur = (vox::is_item_id(bid) && vox::get_item_def(bid).max_durability > 0)
                                                  ? vox::get_item_def(bid).max_durability : -1;
                                    if (shift_held) {
                                        inventory.add_item(bid, st, dur);
                                    } else if (held_item_id == bid) {
                                        held_item_count = st;
                                    } else if (held_item_id == 0) {
                                        held_item_id = bid;
                                        held_item_count = st;
                                        held_item_durability = dur;
                                    } else {
                                        held_item_id = 0;
                                        held_item_count = 0;
                                        held_item_durability = -1;
                                    }
                                } else if (hov && bid != 0 && rmb_clicked) {
                                    int st = vox::item_max_stack(bid);
                                    int dur = (vox::is_item_id(bid) && vox::get_item_def(bid).max_durability > 0)
                                                  ? vox::get_item_def(bid).max_durability : -1;
                                    if (held_item_id == 0) {
                                        held_item_id = bid;
                                        held_item_count = 1;
                                        held_item_durability = dur;
                                    } else if (held_item_id == bid && held_item_count < st) {
                                        ++held_item_count;
                                    }
                                }
                            }
                        }

                        // Scrollbar on the right
                        float sb_x = grid_x + 9 * 54.0f + 4.0f;
                        float sb_y = wy + 44.0f;
                        float sb_h = VIS_ROWS * 54.0f - 6.0f;
                        renderer.draw_rect(sb_x, sb_y, 12.0f, sb_h, {0.06f, 0.08f, 0.12f, 0.9f});
                        float knob_h = max_scroll > 0 ? std::max(28.0f, sb_h * float(VIS_ROWS) / float(total_rows)) : sb_h;
                        float knob_y = max_scroll > 0 ? sb_y + (sb_h - knob_h) * (float(creative_scroll) / float(max_scroll)) : sb_y;
                        renderer.draw_rect(sb_x + 1.0f, knob_y, 10.0f, knob_h, {0.42f, 0.52f, 0.68f, 0.95f});

                        // Trash / Destroy Item slot (bottom-right next to hotbar)
                        float tr_x = grid_x + 9 * 54.0f - 10.0f;
                        float tr_y = hb_row_y;
                        bool tr_hov = (mx >= tr_x && mx <= tr_x + 32.0f && my >= tr_y + 8.0f && my <= tr_y + 40.0f);
                        renderer.draw_rect(tr_x, tr_y + 8.0f, 32.0f, 32.0f,
                                           tr_hov ? vox::Vec4(0.65f, 0.18f, 0.18f, 0.95f) : vox::Vec4(0.38f, 0.14f, 0.14f, 0.9f));
                        renderer.draw_rect_outline(tr_x, tr_y + 8.0f, 32.0f, 32.0f, 1.5f, {0.85f, 0.35f, 0.35f, 0.95f});
                        renderer.draw_text(tr_x + 10.0f, tr_y + 15.0f, "X", {1, 1, 1, 1}, 0.85f);
                        if (tr_hov) {
                            hovered_tip = shift_held ? "Clear Inventory" : "Destroy Item";
                            if (lmb_clicked) {
                                if (shift_held) inventory.clear_all();
                                held_item_id = 0;
                                held_item_count = 0;
                            }
                        }
                    } else {
                        // Survival Inventory View (3x3 Crafting + Quick Recipes + 27 Backpack)
                        renderer.draw_text(grid_x, wy + 12.0f,
                            workbench_open ? "Crafting Table (E or Esc to close)" : "Survival Inventory (2x2 Crafting)",
                            {0.92f, 0.95f, 1.0f, 1.0f}, 0.88f);

                        // Quick Craft Recipe List (left side)
                        const float rb_x = grid_x;
                        const float rb_y = wy + 40.0f;
                        const float rb_w = 212.0f;
                        const float rb_h = 166.0f;
                        renderer.draw_rect(rb_x, rb_y, rb_w, rb_h, {0.07f, 0.09f, 0.14f, 0.92f});
                        renderer.draw_rect_outline(rb_x, rb_y, rb_w, rb_h, 1.0f, {0.28f, 0.35f, 0.48f, 0.85f});
                        renderer.draw_text(rb_x + 6.0f, rb_y + 4.0f, "Quick Craft (scroll/click)", {0.72f, 0.82f, 0.95f, 0.9f}, 0.68f);

                        const auto& recipes = inventory.all_recipes();
                        constexpr int VIS_REC = 4;
                        int max_rec_scroll = std::max(0, int(recipes.size()) - VIS_REC);
                        recipe_scroll = std::clamp(recipe_scroll, 0, max_rec_scroll);
                        for (int r = 0; r < VIS_REC && (recipe_scroll + r) < int(recipes.size()); ++r) {
                            const auto& rec = recipes[recipe_scroll + r];
                            const bool requires_table = recipe_requires_table(rec.output_id);
                            bool can = inventory.can_craft_recipe(rec) && (!requires_table || workbench_open);
                            float rx = rb_x + 6.0f;
                            float ry = rb_y + 24.0f + r * 34.0f;
                            bool rhov = (mx >= rx && mx <= rx + rb_w - 12.0f && my >= ry && my <= ry + 30.0f);
                            renderer.draw_rect(rx, ry, rb_w - 12.0f, 30.0f,
                                               can ? (rhov ? vox::Vec4(0.18f, 0.34f, 0.24f, 0.96f) : vox::Vec4(0.13f, 0.24f, 0.18f, 0.92f))
                                                   : vox::Vec4(0.11f, 0.12f, 0.16f, 0.78f));
                            renderer.draw_block_icon(rx + 3.0f, ry + 3.0f, 24.0f, rec.output_id, can ? 1.0f : 0.45f);
                            std::string rname = vox::item_display_name(rec.output_id, *block_reg);
                            if (rec.output_count > 1) rname += " x" + std::to_string(rec.output_count);
                            renderer.draw_text(rx + 32.0f, ry + 7.0f, rname,
                                               can ? vox::Vec4(0.95f, 1.0f, 0.95f, 1.0f) : vox::Vec4(0.55f, 0.58f, 0.65f, 0.8f), 0.70f);
                            if (rhov) {
                                std::string reqs = rname + " = ";
                                for (size_t k = 0; k < rec.ingredients.size(); ++k) {
                                    if (k > 0) reqs += " + ";
                                    reqs += std::to_string(rec.ingredients[k].second) + "x " +
                                            vox::item_display_name(rec.ingredients[k].first, *block_reg);
                                }
                                if (requires_table && !workbench_open) reqs += " (requires crafting table)";
                                hovered_tip = reqs;
                                if (lmb_clicked && can) {
                                    if (inventory.craft_recipe(rec)) audio.play(vox::SoundEffect::Craft, 0.85f);
                                }
                            }
                        }

                        // 3x3 Crafting Grid (right of Recipe Book)
                        const float cr_x = grid_x + 230.0f;
                        const float cr_y = wy + 40.0f;
                        for (int i = 0; i < 9; ++i) {
                            if (!workbench_open && i != 0 && i != 1 && i != 3 && i != 4) continue;
                            float sx = cr_x + (i % 3) * 52.0f;
                            float sy = cr_y + (i / 3) * 52.0f;
                            if (draw_slot_box(sx, sy, craft_grid[i].item_id, craft_grid[i].count, craft_grid[i].durability)) {
                                handle_slot_interact(craft_grid[i], false, 0, false);
                            }
                        }
                        renderer.draw_text(cr_x + 162.0f, cr_y + 66.0f, "->", {0.85f, 0.90f, 1.0f, 1.0f}, 1.1f);

                        const auto craft_out = inventory.evaluate_crafting(craft_grid);
                        float out_x = cr_x + 196.0f, out_y = cr_y + 52.0f;
                        if (draw_slot_box(out_x, out_y, craft_out.item_id, craft_out.count) && craft_out.item_id != 0 && lmb_clicked) {
                            int out_max = vox::item_max_stack(craft_out.item_id);
                            int out_dur = (vox::is_item_id(craft_out.item_id) && vox::get_item_def(craft_out.item_id).max_durability > 0)
                                              ? vox::get_item_def(craft_out.item_id).max_durability : -1;
                            auto consume_one = [&]() {
                                for (auto& cs : craft_grid) {
                                    if (!cs.empty()) {
                                        --cs.count;
                                        if (cs.count <= 0) cs.clear();
                                    }
                                }
                            };
                            if (shift_held) {
                                while (true) {
                                    auto res = inventory.evaluate_crafting(craft_grid);
                                    if (res.item_id == 0) break;
                                    if (!inventory.add_item(res.item_id, res.count, out_dur)) break;
                                    consume_one();
                                }
                                audio.play(vox::SoundEffect::Craft, 0.85f);
                            } else if (held_item_id == 0) {
                                held_item_id = craft_out.item_id;
                                held_item_count = craft_out.count;
                                held_item_durability = out_dur;
                                consume_one();
                                audio.play(vox::SoundEffect::Craft, 0.85f);
                            } else if (held_item_id == craft_out.item_id &&
                                       held_item_count + craft_out.count <= out_max) {
                                held_item_count += craft_out.count;
                                consume_one();
                                audio.play(vox::SoundEffect::Craft, 0.85f);
                            }
                        }

                        // 27-slot Backpack (9x3)
                        for (int idx = 0; idx < vox::Inventory::BACKPACK_SIZE; ++idx) {
                            int col = idx % 9, row = idx / 9;
                            float sx = grid_x + col * 54.0f;
                            float sy = wy + 220.0f + row * 54.0f;
                            auto& slot = inventory.slot_mut(false, idx);
                            if (draw_slot_box(sx, sy, slot.item_id, slot.count, slot.durability)) {
                                handle_slot_interact(slot, false, idx, true);
                            }
                        }
                    }

                    // Hotbar row inside Inventory Window (shared by both Creative & Survival views)
                    for (int i = 0; i < vox::Inventory::HOTBAR_SIZE; ++i) {
                        float sx = grid_x + i * 54.0f;
                        auto& slot = inventory.slot_mut(true, i);
                        if (draw_slot_box(sx, hb_row_y, slot.item_id, slot.count, slot.durability, i == inventory.selected_hotbar)) {
                            handle_slot_interact(slot, true, i, true);
                        }
                    }

                    // Clicking outside the window drops/clears held item
                    const bool inside_win = (mx >= wx && mx <= wx + win_w && my >= wy - 42.0f && my <= wy + win_h);
                    if (!inside_win && (lmb_clicked || rmb_clicked) && held_item_id != 0) {
                        if (!creative_mode) {
                            const vox::Vec3 drop_pos = player.position + player.forward_dir() * 1.5f + vox::Vec3(0.0f, 1.0f, 0.0f);
                            entities.drop_item(held_item_id, held_item_count, drop_pos);
                        }
                        held_item_id = 0;
                        held_item_count = 0;
                        held_item_durability = -1;
                    }

                    // Draw held item at cursor
                    if (held_item_id != 0) {
                        renderer.draw_block_icon(mx - 18.0f, my - 18.0f, 36.0f, held_item_id, 0.95f);
                        if (held_item_count > 1) {
                            renderer.draw_text(mx + 6.0f, my + 6.0f, std::to_string(held_item_count), {1, 1, 1, 1}, 0.8f);
                        }
                    } else if (!hovered_tip.empty()) {
                        // Minecraft-style hover tooltip
                        float tw = renderer.measure_text(hovered_tip, 0.78f) + 16.0f;
                        float tx = std::min(sw - tw - 8.0f, mx + 14.0f);
                        float ty = std::max(8.0f, my - 26.0f);
                        renderer.draw_rect(tx, ty, tw, 24.0f, {0.06f, 0.04f, 0.10f, 0.94f});
                        renderer.draw_rect_outline(tx, ty, tw, 24.0f, 1.5f, {0.42f, 0.20f, 0.72f, 0.95f});
                        renderer.draw_text(tx + 8.0f, ty + 4.0f, hovered_tip, {1, 1, 1, 1}, 0.78f);
                    }
                }
            }

            if (state == AppState::PLAYING && !world.is_initial_loading()) {
                const vox::Mat4 item_proj = glm::perspective(glm::radians(72.0f), sw / std::max(1.0f, sh), 0.1f, 600.0f);
                for (const auto& drop : entities.dropped_items()) {
                    const vox::Vec4 clip = item_proj * view_mat * vox::Vec4(drop.position + vox::Vec3(0.0f,0.35f,0.0f),1.0f);
                    if (clip.w <= 0.05f) continue;
                    const float nx=clip.x/clip.w, ny=clip.y/clip.w;
                    if (std::abs(nx)>0.95f || std::abs(ny)>0.95f) continue;
                    const float ix=(nx*0.5f+0.5f)*sw, iy=(0.5f-ny*0.5f)*sh;
                    renderer.draw_block_icon(ix-12.0f,iy-12.0f,24.0f,drop.item_id,0.95f);
                    if(drop.count>1) renderer.draw_text(ix+5.0f,iy+3.0f,std::to_string(drop.count),{1,1,1,1},0.6f);
                }
            }
            if (console_open) {
                const float panel_h = std::min(sh * 0.62f, 430.0f);
                const float panel_y = sh - panel_h;
                renderer.draw_rect(0, panel_y, sw, panel_h, {0.015f, 0.02f, 0.03f, console_opacity});
                renderer.draw_rect(0, panel_y, sw, 2.0f, {0.30f, 0.72f, 0.92f, 0.95f});
                renderer.draw_text(16.0f, panel_y + 10.0f, "Console  |  Tab autocomplete  |  Up history  |  Esc closes", {0.72f, 0.88f, 1.0f, 1.0f}, 0.9f);
                float ty = panel_y + 40.0f;
                const size_t visible = size_t(std::max(1.0f, (panel_h - 82.0f) / 20.0f));
                const size_t first = console_lines.size() > visible ? console_lines.size() - visible : 0;
                for (size_t i = first; i < console_lines.size(); ++i, ty += 20.0f)
                    renderer.draw_text(16.0f, ty, console_lines[i], {0.96f, 0.97f, 0.98f, 1.0f}, 0.9f);
                renderer.draw_rect(10.0f, sh - 34.0f, sw - 20.0f, 26.0f, {0.08f, 0.10f, 0.13f, 0.96f});
                renderer.draw_text(18.0f, sh - 30.0f, "> " + console_input + "_", {1.0f, 1.0f, 1.0f, 1.0f}, 0.95f);
            }
            if (state == AppState::PAUSED) {
                renderer.draw_rect(0, 0, sw, sh, {0.03f, 0.05f, 0.09f, 0.65f});
                float bw = 260.0f, bh = 46.0f, bx = (sw - bw) * 0.5f, by = sh * 0.36f;
                const std::string ptitle = "PAUSED";
                renderer.draw_text((sw - renderer.measure_text(ptitle, 1.8f)) * 0.5f, by - 64.0f, ptitle, {1, 1, 1, 1}, 1.8f);
                Button res_btn{bx, by, bw, bh, "Resume"};
                Button set_btn{bx, by + 60.0f, bw, bh, "Settings"};
                Button save_btn{bx, by + 120.0f, bw, bh, "Save World (F5)"};
                Button menu_btn{bx, by + 180.0f, bw, bh, "Save & Main Menu"};
                draw_button(renderer, res_btn, mx, my);
                draw_button(renderer, set_btn, mx, my);
                draw_button(renderer, save_btn, mx, my);
                draw_button(renderer, menu_btn, mx, my);

                if (lmb_clicked) {
                    if (res_btn.contains(mx, my)) {
                        state = AppState::PLAYING;
                        set_relative_mouse(!mouse_unlocked);
                    } else if (set_btn.contains(mx, my)) {
                        settings_return = AppState::PAUSED;
                        state = AppState::SETTINGS;
                    } else if (save_btn.contains(mx, my)) {
                        save_current_world();
                    } else if (menu_btn.contains(mx, my)) {
                        save_current_world();
                        active_save.reset();
                        entities.clear();
                        mobs_spawned = false;
                        renderer.clear_all_chunks();
                        world.set_render_distance(6, 2);
                        world.start_world(4242, nullptr);
                        state = AppState::MAIN_MENU;
                    }
                }
            }
        }

        // Render 3D + 2D Frame
        const float max_dist_m = float(world.horizontal_range()) * float(vox::Chunk::SIZE_X);
        vox::FrameRenderParams fp{};
        fp.view = view_mat;
        fp.proj = glm::perspective(glm::radians(72.0f), sw / std::max(1.0f, sh), 0.1f, max_dist_m + 64.0f);
        fp.camera_pos = cam_pos;
        fp.lighting = day_night.state();
        fp.time = elapsed_time;
        fp.underwater_amount = (state == AppState::PLAYING || state == AppState::PAUSED) ? player.underwater_amount : 0.0f;
        fp.fog_start = distance_fog_enabled ? (max_dist_m * fog_start_ratio) : 1e6f;
        fp.fog_end = distance_fog_enabled ? max_dist_m : 2e6f;
        fp.show_outline = (state == AppState::PLAYING && !world.is_initial_loading() && player.target_hit.hit);
        fp.outline_pos = player.target_hit.block_pos;
        fp.torches = world.gather_nearby_torches(cam_pos, 48.0f);
        fp.render_world = true;
        fp.shadows_enabled = shadows_enabled;
        fp.fsr_mode = fsr_mode;
        fp.aa_mode = aa_mode;
        fp.use_fsr4 = use_fsr4;
        fp.frame_gen = frame_gen;
        fp.delta_time = dt;
        fp.near_z = 0.1f;
        fp.far_z = max_dist_m + 64.0f;
        fp.fov_y_rad = glm::radians(72.0f);
        fp.rt_shadows = rt_shadows;
        fp.rt_reflections = rt_reflections;
        fp.rt_ao = rt_ao;
        fp.occlusion_culling = occlusion_culling;
        fp.debug_wireframe = debug_wireframe;
        fp.debug_chunk_borders = debug_chunk_borders;
        if (state == AppState::PLAYING || state == AppState::PAUSED) {
            entities.build_render_poses(
                player, elapsed_time,
                player.camera_mode != vox::CameraMode::FIRST_PERSON,
                fp.entities);
        }

        renderer.render_frame(fp);

        if (max_fps > 0) {
            const Uint64 target_ns = 1'000'000'000ull / Uint64(max_fps);
            const Uint64 deadline = now_ticks + target_ns;
            Uint64 cur = SDL_GetTicksNS();
            if (cur + 1'500'000ull < deadline) {
                SDL_DelayNS(deadline - cur - 1'500'000ull);
            }
            while (SDL_GetTicksNS() < deadline) {
                // Short spin-wait for accurate frame pacing
            }
        }
    }

    if (active_save) {
        save_current_world();
    }
    world.stop_world();
    renderer.shutdown();
    audio.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
