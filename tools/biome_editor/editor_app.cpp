#include "editor_app.h"
#include "world/biome_locator.h"
#include "world/chunk_mesher.h"
#include "world/world_gen.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <random>

namespace editor {

namespace {

std::string resolve_dir(const std::string& local_rel, const std::string& marker_file, const std::string& compile_def) {
    if (std::filesystem::exists(local_rel + "/" + marker_file)) return local_rel;
    return compile_def;
}

std::string resolve_editable_json(const std::string& override_path, const std::string& assets_dir, std::string& local_copy_out) {
    if (!override_path.empty()) return override_path;

    // Prefer editing the source repository's assets/data/biome_registry.json directly
    // so saving updates the project data, while keeping any local runtime copy synced.
    const std::string source_json = std::string(GAME_ASSETS_DIR) + "/data/biome_registry.json";
    const std::string local_json = assets_dir + "/data/biome_registry.json";
    if (std::filesystem::exists(source_json)) {
        if (std::filesystem::exists(local_json) &&
            !std::filesystem::equivalent(source_json, local_json)) {
            local_copy_out = local_json;
        }
        return source_json;
    }
    return local_json;
}

const char* kind_label(vox::BiomeKind k) {
    switch (k) {
        case vox::BiomeKind::LAND: return "land";
        case vox::BiomeKind::OCEAN: return "ocean";
        case vox::BiomeKind::RIVER: return "river";
        case vox::BiomeKind::BEACH: return "beach";
    }
    return "land";
}

const char* relief_label(vox::ReliefNoise r) {
    switch (r) {
        case vox::ReliefNoise::MOUNTAIN: return "mountain";
        case vox::ReliefNoise::PLATEAU: return "plateau";
        case vox::ReliefNoise::DUNE: return "dune";
        case vox::ReliefNoise::TERRAIN: return "terrain";
    }
    return "mountain";
}

const char* curve_label(vox::TransitionCurve c) {
    switch (c) {
        case vox::TransitionCurve::LINEAR: return "Linear";
        case vox::TransitionCurve::SMOOTHSTEP: return "Smooth";
        case vox::TransitionCurve::SMOOTHERSTEP: return "Smoother";
        case vox::TransitionCurve::SHARP: return "Sharp";
        case vox::TransitionCurve::EASE_IN: return "Ease In";
        case vox::TransitionCurve::EASE_OUT: return "Ease Out";
        case vox::TransitionCurve::STEPPED: return "Stepped";
    }
    return "Smoother";
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return s;
}

std::string fmt1(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.1f", v);
    return b;
}

std::string fmt2(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.2f", v);
    return b;
}

enum class AdjacencyKind { CLIMATE_BORDER, RARE_OVERLAP, NOT_ADJACENT };

AdjacencyKind classify_pair_adjacency(const vox::BiomeDefinition& a, const vox::BiomeDefinition& b, float& out_seam) {
    out_seam = 0.5f;
    if (a.kind != vox::BiomeKind::LAND || b.kind != vox::BiomeKind::LAND) {
        return AdjacencyKind::NOT_ADJACENT;
    }
    const float ov_lo = std::max(a.climate_min, b.climate_min);
    const float ov_hi = std::min(a.climate_max, b.climate_max);
    if ((a.rarity > 1 || b.rarity > 1) && ov_hi > ov_lo + 1e-4f) {
        out_seam = 0.5f * (ov_lo + ov_hi);
        return AdjacencyKind::RARE_OVERLAP;
    }
    if (a.rarity <= 1 && b.rarity <= 1) {
        const float gap_ab = std::abs(a.climate_max - b.climate_min);
        const float gap_ba = std::abs(b.climate_max - a.climate_min);
        if (ov_hi >= ov_lo - 0.025f) {
            out_seam = (a.climate_min <= b.climate_min)
                           ? std::clamp(0.5f * (a.climate_max + b.climate_min), 0.0f, 1.0f)
                           : std::clamp(0.5f * (b.climate_max + a.climate_min), 0.0f, 1.0f);
            return AdjacencyKind::CLIMATE_BORDER;
        }
        if (gap_ab <= 0.03f || gap_ba <= 0.03f) {
            out_seam = (gap_ab <= gap_ba) ? 0.5f * (a.climate_max + b.climate_min)
                                          : 0.5f * (b.climate_max + a.climate_min);
            return AdjacencyKind::CLIMATE_BORDER;
        }
    }
    return AdjacencyKind::NOT_ADJACENT;
}

} // namespace

// ============================================================
// Undo / Redo & Helpers
// ============================================================

BiomeEditorApp::UndoSnapshot BiomeEditorApp::capture_snapshot() const {
    return UndoSnapshot{registry_, selected_biome_idx_, transition_a_id_, transition_b_id_};
}

void BiomeEditorApp::push_undo_snapshot() {
    push_undo_snapshot(capture_snapshot());
}

void BiomeEditorApp::push_undo_snapshot(UndoSnapshot snap) {
    undo_stack_.push_back(std::move(snap));
    if (undo_stack_.size() > MAX_UNDO_HISTORY) {
        undo_stack_.erase(undo_stack_.begin());
    }
    redo_stack_.clear();
}

void BiomeEditorApp::undo() {
    if (undo_stack_.empty()) {
        show_toast("Nothing to undo", {0.42f, 0.46f, 0.54f, 0.94f});
        return;
    }
    redo_stack_.push_back(capture_snapshot());
    UndoSnapshot prev = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    registry_ = std::move(prev.registry);
    selected_biome_idx_ = std::min(prev.selected_biome_idx, registry_.biomes.empty() ? 0 : registry_.biomes.size() - 1);
    transition_a_id_ = prev.transition_a_id;
    transition_b_id_ = prev.transition_b_id;
    ensure_valid_transition_pair();
    unsaved_changes_ = true;
    renaming_biome_ = false;
    ui_.cancel_text_edit();
    schedule_rebuild(true);
    show_toast("Undo (" + std::to_string(undo_stack_.size()) + " left)", {0.24f, 0.52f, 0.80f, 0.96f});
}

void BiomeEditorApp::redo() {
    if (redo_stack_.empty()) {
        show_toast("Nothing to redo", {0.42f, 0.46f, 0.54f, 0.94f});
        return;
    }
    undo_stack_.push_back(capture_snapshot());
    UndoSnapshot next = std::move(redo_stack_.back());
    redo_stack_.pop_back();
    registry_ = std::move(next.registry);
    selected_biome_idx_ = std::min(next.selected_biome_idx, registry_.biomes.empty() ? 0 : registry_.biomes.size() - 1);
    transition_a_id_ = next.transition_a_id;
    transition_b_id_ = next.transition_b_id;
    ensure_valid_transition_pair();
    unsaved_changes_ = true;
    renaming_biome_ = false;
    ui_.cancel_text_edit();
    schedule_rebuild(true);
    show_toast("Redo (" + std::to_string(redo_stack_.size()) + " left)", {0.24f, 0.52f, 0.80f, 0.96f});
}

size_t BiomeEditorApp::biome_index_by_id(uint16_t id) const {
    for (size_t i = 0; i < registry_.biomes.size(); ++i) {
        if (registry_.biomes[i].id == id) return i;
    }
    return 0;
}

void BiomeEditorApp::ensure_valid_transition_pair() {
    if (registry_.biomes.empty()) return;
    if (!registry_.find_biome_by_id(transition_a_id_)) {
        if (!registry_.transitions.empty()) {
            transition_a_id_ = registry_.transitions.front().biome_a;
        } else {
            transition_a_id_ = registry_.biomes[0].id;
        }
    }
    if (!registry_.find_biome_by_id(transition_b_id_) || transition_b_id_ == transition_a_id_) {
        if (!registry_.transitions.empty() && registry_.transitions.front().biome_a == transition_a_id_) {
            transition_b_id_ = registry_.transitions.front().biome_b;
        } else if (registry_.biomes.size() > 1) {
            for (const auto& b : registry_.biomes) {
                if (b.id != transition_a_id_ && b.kind == vox::BiomeKind::LAND) {
                    transition_b_id_ = b.id;
                    break;
                }
            }
            if (transition_b_id_ == transition_a_id_) {
                for (const auto& b : registry_.biomes) {
                    if (b.id != transition_a_id_) {
                        transition_b_id_ = b.id;
                        break;
                    }
                }
            }
        } else {
            transition_b_id_ = transition_a_id_;
        }
    }
}

void BiomeEditorApp::open_biome_picker(BiomePickTarget target) {
    biome_pick_target_ = target;
    popup_kind_ = PopupKind::BIOME_LIST;
    popup_scroll_ = 0.0f;
    popup_filter_.clear();
    biome_kind_filter_ = -1;
    ui_.cancel_text_edit();
}

void BiomeEditorApp::show_toast(const std::string& msg, const vox::Vec4& col) {
    toast_msg_ = msg;
    toast_color_ = col;
    toast_timer_ = 3.2f;
}

void BiomeEditorApp::load_json_from_disk() {
    auto loaded = vox::BiomeRegistry::load(json_path_);
    registry_ = *loaded;
    registry_.sanitize();
    if (selected_biome_idx_ >= registry_.biomes.size()) {
        selected_biome_idx_ = 0;
    }
    if (!registry_.transitions.empty()) {
        transition_a_id_ = registry_.transitions.front().biome_a;
        transition_b_id_ = registry_.transitions.front().biome_b;
    }
    ensure_valid_transition_pair();
    undo_stack_.clear();
    redo_stack_.clear();
    visited_transition_spots_.clear();
    unsaved_changes_ = false;
    if (active_tab_ == EditorTab::TRANSITIONS) {
        enter_transition_preview(false);
    } else {
        schedule_rebuild(true);
    }
}

void BiomeEditorApp::save_json_to_disk() {
    registry_.sanitize();
    bool saved = registry_.save(json_path_, block_reg_.get());
    if (saved && !local_json_copy_path_.empty()) {
        saved = registry_.save(local_json_copy_path_, block_reg_.get());
    }
    if (saved) {
        unsaved_changes_ = false;
        show_toast("Saved biome_registry.json (" + std::to_string(registry_.biomes.size()) +
                    " biomes, " + std::to_string(registry_.transitions.size()) + " transitions)",
                    {0.16f, 0.56f, 0.36f, 0.96f});
    } else {
        unsaved_changes_ = true;
        show_toast("Failed to save biome_registry.json; changes remain unsaved", {0.72f, 0.22f, 0.22f, 0.96f});
    }
}

void BiomeEditorApp::reset_to_defaults() {
    push_undo_snapshot();
    registry_ = *vox::BiomeRegistry::defaults();
    registry_.sanitize();
    selected_biome_idx_ = 0;
    ensure_valid_transition_pair();
    unsaved_changes_ = true;
    schedule_rebuild(true);
    show_toast("Reset to minimal default registry (Ctrl+Z to undo)", {0.26f, 0.48f, 0.78f, 0.96f});
}

void BiomeEditorApp::schedule_rebuild(bool immediate) {
    world_dirty_ = true;
    rebuild_timer_ = immediate ? 0.0f : 0.085f;
}

void BiomeEditorApp::rebuild_preview_world() {
    world_dirty_ = false;
    registry_.sanitize();
    if (selected_biome_idx_ >= registry_.biomes.size()) {
        selected_biome_idx_ = 0;
    }
    ensure_valid_transition_pair();

    if (preview_mode_ == PreviewMode::BIOME_FOCUS) {
        active_preview_reg_ = registry_.make_focused_preview(selected_biome_idx_);
    } else if (preview_mode_ == PreviewMode::TRANSITION_LAB) {
        active_preview_reg_ = registry_.make_transition_preview(
            biome_index_by_id(transition_a_id_), biome_index_by_id(transition_b_id_));
    } else {
        auto copy = std::make_shared<vox::BiomeRegistry>(registry_);
        copy->sanitize();
        active_preview_reg_ = copy;
    }

    R().clear_all_chunks();
    world_->set_render_distance(chunk_radius_, vert_radius_);
    world_->set_biome_registry(active_preview_reg_);
    world_->start_world(seed_);
}

void BiomeEditorApp::select_biome(size_t new_index) {
    if (registry_.biomes.empty()) return;
    selected_biome_idx_ = new_index % registry_.biomes.size();
    renaming_biome_ = false;
    ui_.cancel_text_edit();

    if (preview_mode_ == PreviewMode::BIOME_FOCUS) {
        schedule_rebuild(true);
    } else if (preview_mode_ == PreviewMode::FULL_WORLD && !transition_world_spot_active_ && auto_locate_in_world_) {
        int32_t fx = pos_x_, fz = pos_z_;
        if (locate_selected_biome_in_world(fx, fz)) {
            pos_x_ = fx;
            pos_z_ = fz;
            reset_camera_to_slice(false);
            schedule_rebuild(true);
            show_toast("Located '" + registry_.biomes[selected_biome_idx_].name +
                       "' at (" + std::to_string(pos_x_) + ", " + std::to_string(pos_z_) + ")",
                       {0.20f, 0.50f, 0.78f, 0.96f});
        } else {
            show_toast("Biome '" + registry_.biomes[selected_biome_idx_].name +
                       "' not found nearby (try Biome Focus)",
                       {0.72f, 0.48f, 0.16f, 0.96f});
        }
    }
}

void BiomeEditorApp::add_new_biome() {
    push_undo_snapshot();
    uint16_t id = registry_.next_free_id();
    std::string name = "custom_biome_" + std::to_string(id);
    vox::BiomeDefinition b = vox::BiomeRegistry::make_default_biome(id, name, registry_.world);
    registry_.biomes.push_back(std::move(b));
    selected_biome_idx_ = registry_.biomes.size() - 1;
    unsaved_changes_ = true;
    ui_.cancel_text_edit();
    schedule_rebuild(true);
    show_toast("Added biome '" + registry_.biomes[selected_biome_idx_].name + "' (id " + std::to_string(id) + ")");
}

void BiomeEditorApp::duplicate_selected_biome() {
    if (registry_.biomes.empty()) return;
    push_undo_snapshot();
    uint16_t id = registry_.next_free_id();
    vox::BiomeDefinition copy = registry_.biomes[selected_biome_idx_];
    copy.id = id;
    copy.name = copy.name + "_" + std::to_string(id);
    registry_.biomes.push_back(std::move(copy));
    selected_biome_idx_ = registry_.biomes.size() - 1;
    unsaved_changes_ = true;
    ui_.cancel_text_edit();
    schedule_rebuild(true);
    show_toast("Duplicated -> '" + registry_.biomes[selected_biome_idx_].name + "'");
}

void BiomeEditorApp::remove_selected_biome() {
    if (registry_.biomes.size() <= 1) {
        show_toast("Cannot remove the last remaining biome!", {0.72f, 0.24f, 0.24f, 0.96f});
        return;
    }
    push_undo_snapshot();
    renaming_biome_ = false;
    std::string removed_name = registry_.biomes[selected_biome_idx_].name;
    registry_.biomes.erase(registry_.biomes.begin() + ptrdiff_t(selected_biome_idx_));
    if (selected_biome_idx_ >= registry_.biomes.size()) {
        selected_biome_idx_ = registry_.biomes.size() - 1;
    }
    registry_.sanitize();
    ensure_valid_transition_pair();
    unsaved_changes_ = true;
    ui_.cancel_text_edit();
    schedule_rebuild(true);
    show_toast("Removed biome '" + removed_name + "' (Ctrl+Z to undo)", {0.72f, 0.34f, 0.22f, 0.96f});
}

void BiomeEditorApp::begin_rename_biome() {
    if (registry_.biomes.empty()) return;
    ui_.cancel_text_edit();
    renaming_biome_ = true;
    rename_buffer_ = registry_.biomes[selected_biome_idx_].name;
}

void BiomeEditorApp::commit_rename_biome() {
    if (!renaming_biome_ || registry_.biomes.empty()) return;
    renaming_biome_ = false;
    if (rename_buffer_.empty()) return;
    auto& b = registry_.biomes[selected_biome_idx_];
    if (b.name != rename_buffer_) {
        push_undo_snapshot();
        const std::string old_name = b.name;
        b.name = rename_buffer_;
        unsaved_changes_ = true;
        show_toast("Renamed '" + old_name + "' -> '" + b.name + "'", {0.20f, 0.58f, 0.38f, 0.96f});
    }
}

void BiomeEditorApp::set_active_tab(EditorTab new_tab) {
    if (new_tab == active_tab_) return;
    const EditorTab prev_tab = active_tab_;
    active_tab_ = new_tab;
    ui_.cancel_text_edit();

    auto is_normal_biome_tab = [](EditorTab t) {
        return t == EditorTab::BIOME || t == EditorTab::MATERIALS ||
               t == EditorTab::FLORA || t == EditorTab::CAVES;
    };

    if (new_tab == EditorTab::TRANSITIONS) {
        if (preview_mode_ == PreviewMode::BIOME_FOCUS) {
            solo_pos_x_ = pos_x_;
            solo_pos_z_ = pos_z_;
        }
        enter_transition_preview(false);
    } else if (is_normal_biome_tab(new_tab)) {
        if (prev_tab == EditorTab::TRANSITIONS ||
            transition_world_spot_active_ ||
            preview_mode_ == PreviewMode::TRANSITION_LAB) {
            enter_solo_biome_preview();
        }
    }
}

void BiomeEditorApp::enter_solo_biome_preview() {
    transition_world_spot_active_ = false;
    preview_mode_ = PreviewMode::BIOME_FOCUS;
    pos_x_ = solo_pos_x_;
    pos_z_ = solo_pos_z_;
    rebuild_preview_world();
    reset_camera_to_slice(false);
    if (!registry_.biomes.empty()) {
        show_toast("Solo Biome Preview: " + registry_.biomes[selected_biome_idx_].name,
                   {0.20f, 0.52f, 0.84f, 0.96f});
    }
}

void BiomeEditorApp::enter_transition_preview(bool find_next) {
    ensure_valid_transition_pair();
    if (registry_.biomes.size() < 2) {
        enter_solo_biome_preview();
        return;
    }

    const bool pair_changed =
        !active_transition_spot_.found ||
        !((active_transition_spot_.biome_a_id == transition_a_id_ &&
           active_transition_spot_.biome_b_id == transition_b_id_) ||
          (active_transition_spot_.biome_a_id == transition_b_id_ &&
           active_transition_spot_.biome_b_id == transition_a_id_));

    if (!find_next && pair_changed) {
        visited_transition_spots_.clear();
    }

    const auto* ba = registry_.find_biome_by_id(transition_a_id_);
    const auto* bb = registry_.find_biome_by_id(transition_b_id_);
    const std::string name_a = ba ? ba->name : "?";
    const std::string name_b = bb ? bb->name : "?";

    vox::BiomeTransitionSpot spot{};
    bool found = locate_transition_border_in_world(transition_a_id_, transition_b_id_, spot, find_next);
    if (!found && find_next && !visited_transition_spots_.empty()) {
        // Wrap around to the first natural border if all nearby distinct spots were visited
        visited_transition_spots_.clear();
        found = locate_transition_border_in_world(transition_a_id_, transition_b_id_, spot, false);
    }

    if (found && spot.found) {
        active_transition_spot_ = spot;
        visited_transition_spots_.push_back({spot.x, spot.z});
        if (visited_transition_spots_.size() > 24) {
            visited_transition_spots_.erase(visited_transition_spots_.begin());
        }
        pos_x_ = spot.x;
        pos_z_ = spot.z;
        preview_mode_ = PreviewMode::FULL_WORLD;
        transition_world_spot_active_ = true;
        rebuild_preview_world();
        reset_camera_to_slice(false);
        show_toast("Transition " + name_a + " <-> " + name_b + " @ (" +
                   std::to_string(spot.x) + ", " + std::to_string(spot.z) + ")",
                   {0.18f, 0.56f, 0.44f, 0.96f});
    } else {
        active_transition_spot_ = spot;
        transition_world_spot_active_ = false;
        pos_x_ = 0;
        pos_z_ = 0;
        preview_mode_ = PreviewMode::TRANSITION_LAB;
        rebuild_preview_world();
        reset_camera_to_slice(false);
        show_toast("No natural border for " + name_a + " <-> " + name_b + " - using 3D Lab",
                   {0.46f, 0.34f, 0.78f, 0.96f});
    }
}

bool BiomeEditorApp::locate_selected_biome_in_world(int32_t& out_x, int32_t& out_z) const {
    if (registry_.biomes.empty()) return false;
    const uint16_t target_id = registry_.biomes[selected_biome_idx_].id;

    auto full_reg = std::make_shared<vox::BiomeRegistry>(registry_);
    full_reg->sanitize();
    vox::BiomeLocator locator;
    locator.configure(seed_, full_reg);

    vox::BiomeSearchOptions opts;
    opts.origin_x = pos_x_;
    opts.origin_z = pos_z_;
    opts.max_radius = 6400;
    opts.fine_step = 24;
    opts.eval_radius = 32;

    const auto spot = locator.find_biome(target_id, opts);
    if (!spot.found) return false;
    out_x = spot.x;
    out_z = spot.z;
    return true;
}

bool BiomeEditorApp::locate_transition_border_in_world(uint16_t id_a, uint16_t id_b,
                                                       vox::BiomeTransitionSpot& out_spot,
                                                       bool avoid_visited) const {
    out_spot = {};
    if (id_a == id_b) return false;

    auto full_reg = std::make_shared<vox::BiomeRegistry>(registry_);
    full_reg->sanitize();
    vox::BiomeLocator locator;
    locator.configure(seed_, full_reg);

    vox::BiomeSearchOptions opts;
    opts.origin_x = 0;
    opts.origin_z = 0;
    opts.max_radius = 6400;
    opts.fine_step = 24;
    opts.coarse_step = 48;
    opts.eval_radius = std::max(28, chunk_radius_ * 10);
    opts.min_avoid_distance = 144;
    if (avoid_visited) {
        opts.avoid_points = visited_transition_spots_;
    }

    out_spot = locator.find_transition(id_a, id_b, opts);
    return out_spot.found;
}

void BiomeEditorApp::reset_camera_to_slice(bool underground) {
    int32_t sy = registry_.world.base_height;
    if (world_) {
        sy = world_->biome_at(pos_x_, pos_z_).surface_height;
    }
    if (underground) {
        cam_pos_ = {float(pos_x_), float(std::max(vox::WORLD_BEDROCK_Y + 12, sy - 26)), float(pos_z_)};
        cam_yaw_ = -1.5707963f;
        cam_pitch_ = -0.10f;
    } else if (preview_mode_ == PreviewMode::FULL_WORLD &&
               transition_world_spot_active_ && active_transition_spot_.found) {
        // Position camera perpendicular to the real biome seam so Biome A is on the left
        // and Biome B is on the right, looking straight across the transition corridor.
        const float dist = 36.0f + float(chunk_radius_) * 7.2f;
        const float dx = active_transition_spot_.dir_a_to_b_x;
        const float dz = active_transition_spot_.dir_a_to_b_z;
        const float back_x = -dz;
        const float back_z = dx;
        cam_pos_ = {
            float(pos_x_) + back_x * dist * 0.92f,
            float(sy) + dist * 0.58f,
            float(pos_z_) + back_z * dist * 0.92f
        };
        vox::Vec3 target{float(pos_x_), float(sy), float(pos_z_)};
        vox::Vec3 dir = glm::normalize(target - cam_pos_);
        cam_yaw_ = std::atan2(dir.z, dir.x);
        cam_pitch_ = std::asin(std::clamp(dir.y, -0.99f, 0.99f));
    } else if (preview_mode_ == PreviewMode::TRANSITION_LAB) {
        // Position camera perpendicular to the X=0 transition seam so Biome A is on the left and Biome B on the right!
        const float dist = 36.0f + float(chunk_radius_) * 7.0f;
        cam_pos_ = {float(pos_x_), float(sy) + dist * 0.56f, float(pos_z_) + dist * 0.92f};
        vox::Vec3 target{float(pos_x_), float(sy), float(pos_z_)};
        vox::Vec3 dir = glm::normalize(target - cam_pos_);
        cam_yaw_ = std::atan2(dir.z, dir.x);
        cam_pitch_ = std::asin(std::clamp(dir.y, -0.99f, 0.99f));
    } else {
        const float dist = 32.0f + float(chunk_radius_) * 7.5f;
        cam_pos_ = {float(pos_x_) + dist * 0.45f, float(sy) + dist * 0.58f, float(pos_z_) + dist * 0.85f};
        vox::Vec3 target{float(pos_x_), float(sy), float(pos_z_)};
        vox::Vec3 dir = glm::normalize(target - cam_pos_);
        cam_yaw_ = std::atan2(dir.z, dir.x);
        cam_pitch_ = std::asin(std::clamp(dir.y, -0.99f, 0.99f));
    }
}

void BiomeEditorApp::open_block_picker(const std::string& title, std::function<void(uint16_t)> on_select) {
    popup_kind_ = PopupKind::BLOCK_PICKER;
    block_picker_title_ = title;
    block_picker_on_select_ = std::move(on_select);
    popup_scroll_ = 0.0f;
    popup_filter_.clear();
    ui_.cancel_text_edit();
}

// ============================================================
// TAB 1: BIOME (UX-focused with Climate Spectrum, Archetype Presets, Range Sliders)
// ============================================================

void BiomeEditorApp::draw_tab_biome(vox::BiomeDefinition& b, float x, float& y, float w, bool& changed) {
    // 1. Live Interactive Climate Spectrum Bar
    int clicked_biome = ui_.climate_spectrum_bar(registry_.biomes, selected_biome_idx_, x, y, w);
    if (clicked_biome >= 0 && size_t(clicked_biome) != selected_biome_idx_) {
        select_biome(size_t(clicked_biome));
        return;
    }

    // 2. Identity & Placement (collapsible)
    const std::string id_badge = "id:" + std::to_string(b.id) + " | " + kind_label(b.kind) +
                                 (b.rarity > 1 ? (" | rare x" + std::to_string(b.rarity)) : " | common");
    if (ui_.collapsible_section("sec_bio_id", "Identity & Distribution", id_badge, x, y, w, true,
                                {0.24f, 0.64f, 0.96f, 1.0f})) {
        if (ui_.text_field("b_name_" + std::to_string(selected_biome_idx_), "Biome Name", b.name, x, y, w,
                           "Unique biome identifier used in JSON and transition rules")) {
            changed = true;
        }
        int kind_idx = int(b.kind);
        if (ui_.enum_row("Biome Category", kind_idx, {"Land", "Ocean", "River", "Beach"}, x, y, w,
                         "Land fills continents; Ocean/River/Beach act as hydrological overlays")) {
            b.kind = static_cast<vox::BiomeKind>(kind_idx);
            changed = true;
        }
        if (ui_.range_slider_float("b_clim_rng", "Climate Band (Cold -> Hot)", b.climate_min, b.climate_max,
                                   0.0f, 1.0f, 0.01f, 2, x, y, w,
                                   "Drag handles to resize where this biome spawns, or drag middle bar to shift")) {
            changed = true;
        }
        if (ui_.slider_int("b_rarity", "Rarity (1 = Common, >1 = Rare Patch)", b.rarity, 0, 20, x, y, w,
                           "0 disables spawning; 1 is standard continent biome; 2+ spawns in localized rare pockets")) {
            changed = true;
        }
        if (ui_.slider_int("b_prio", "Selection Priority", b.priority, -10, 30, x, y, w,
                           "Higher priority wins when two biomes overlap in climate range")) {
            changed = true;
        }
        if (b.kind != vox::BiomeKind::LAND) {
            if (ui_.slider_int("b_hmaxoff", "Overlay Max Height Offset", b.selection_height_offset, -20, 20, x, y, w,
                               "Max elevation above sea level where this overlay applies")) changed = true;
            if (ui_.slider_float("b_mininf", "Min Coast/River Influence", b.selection_influence, 0.0f, 1.0f, 0.01f, 2, x, y, w, false,
                                 "Minimum ocean/river weight required to trigger this overlay")) changed = true;
        }
        int32_t bid = int32_t(b.id);
        if (ui_.int_field("b_id_" + std::to_string(selected_biome_idx_), "Numeric ID", bid, 1, 0, 1023, {x, y, w, 24.0f},
                          "Stable numeric ID stored in biome_registry.json")) {
            b.id = uint16_t(bid);
            changed = true;
        }
        y += 30.0f;
    }

    // 3. Relief Shaping & One-Click Terrain Archetype Presets
    const std::string rel_badge = std::string(relief_label(b.relief_noise)) + " | Y:" + fmt1(b.base_height);
    if (ui_.collapsible_section("sec_bio_relief", "Terrain Relief & Height", rel_badge, x, y, w, true,
                                {0.22f, 0.72f, 0.56f, 1.0f})) {
        // Quick terrain archetype presets
        ui_.label_row("Quick Terrain Archetypes", "", x, y, w);
        {
            const float gap = 3.0f;
            const float bw = (w - gap * 4.0f) / 5.0f;
            auto apply_preset = [&](const char* pname, vox::ReliefNoise rn, float base_h, float amp,
                                    float scale, float ramp, float rpow, float cap, float bias) {
                push_undo_snapshot();
                b.relief_noise = rn;
                b.base_height = base_h;
                b.terrain_amplitude = amp;
                b.height_scale = scale;
                b.ridge_amplitude = ramp;
                b.ridge_power = rpow;
                b.plateau_cap = cap;
                b.height_bias = bias;
                changed = true;
                show_toast(std::string("Applied '") + pname + "' terrain preset");
            };
            if (ui_.button("Flat", {x, y, bw, 22.0f}, false, {0.22f, 0.50f, 0.44f, 0.95f}, 0.64f,
                           "Low, gentle plains terrain")) {
                apply_preset("Flat", vox::ReliefNoise::TERRAIN, 24.0f, 6.0f, 0.25f, 2.0f, 1.0f, 1.0f, 2.0f);
            }
            if (ui_.button("Hills", {x + (bw + gap), y, bw, 22.0f}, false, {0.22f, 0.52f, 0.62f, 0.95f}, 0.64f,
                           "Rolling woodland hills")) {
                apply_preset("Hills", vox::ReliefNoise::TERRAIN, 28.0f, 12.0f, 0.65f, 7.0f, 1.25f, 1.0f, 0.0f);
            }
            if (ui_.button("Dunes", {x + (bw + gap) * 2.0f, y, bw, 22.0f}, false, {0.66f, 0.54f, 0.22f, 0.95f}, 0.64f,
                           "Smooth wind-swept desert dunes")) {
                apply_preset("Dunes", vox::ReliefNoise::DUNE, 25.0f, 5.0f, 0.30f, 4.5f, 1.1f, 1.0f, -1.0f);
            }
            if (ui_.button("Plateau", {x + (bw + gap) * 3.0f, y, bw, 22.0f}, false, {0.58f, 0.38f, 0.26f, 0.95f}, 0.64f,
                           "Elevated flat-topped mesa plateau")) {
                apply_preset("Plateau", vox::ReliefNoise::PLATEAU, 42.0f, 24.0f, 1.25f, 32.0f, 0.85f, 0.78f, -2.0f);
            }
            if (ui_.button("Alpine", {x + (bw + gap) * 4.0f, y, bw, 22.0f}, false, {0.36f, 0.48f, 0.74f, 0.95f}, 0.64f,
                           "Dramatic steep mountain peaks")) {
                apply_preset("Alpine", vox::ReliefNoise::MOUNTAIN, 36.0f, 24.0f, 2.20f, 34.0f, 1.45f, 0.86f, -5.0f);
            }
            y += 28.0f;
        }

        int rnoise = int(b.relief_noise);
        if (ui_.enum_row("Relief Noise Generator", rnoise, {"Mountain", "Plateau", "Dune", "Terrain"}, x, y, w,
                         "Selects which world noise channel drives ridge/summit shaping")) {
            b.relief_noise = static_cast<vox::ReliefNoise>(rnoise);
            changed = true;
        }
        if (ui_.slider_float("b_anchor", "Relief Climate Anchor", b.height_anchor, 0.0f, 1.0f, 0.01f, 2, x, y, w, false,
                             "Climate point where this biome reaches 100% of its height profile (yellow pin on spectrum)")) changed = true;
        if (ui_.slider_float("b_base_h", "Base Elevation (Y)", b.base_height, -30.0f, 120.0f, 0.5f, 1, x, y, w, false,
                             "Baseline elevation in blocks before noise and ridges")) changed = true;
        if (ui_.slider_float("b_amp", "Terrain Amplitude", b.terrain_amplitude, 0.0f, 60.0f, 0.5f, 1, x, y, w, false,
                             "Vertical variation scale for rolling terrain noise")) changed = true;
        if (ui_.slider_float("b_scale", "Height Scale Multiplier", b.height_scale, 0.0f, 5.0f, 0.05f, 2, x, y, w, false,
                             "Multiplies terrain amplitude (lower = flatter, higher = steeper)")) changed = true;
        if (ui_.slider_float("b_ramp", "Ridge Height", b.ridge_amplitude, 0.0f, 70.0f, 0.5f, 1, x, y, w, false,
                             "Maximum height added by mountain/dune/plateau ridges")) changed = true;
        if (ui_.slider_float("b_rpow", "Ridge Sharpness (Power)", b.ridge_power, 0.2f, 4.0f, 0.05f, 2, x, y, w, false,
                             "Lower = broad domes/plateaus; higher = razor-sharp peaks")) changed = true;
        if (ui_.slider_float("b_pcap", "Summit Plateau Cap", b.plateau_cap, 0.55f, 1.0f, 0.01f, 2, x, y, w, false,
                             "Flattens high summits into walkable mesas (< 1.0 activates soft knee cap)")) changed = true;
        if (ui_.slider_float("b_bias", "Vertical Bias", b.height_bias, -30.0f, 30.0f, 0.5f, 1, x, y, w, false,
                             "Constant vertical offset added after ridge shaping")) changed = true;
    }

    // 4. Coast & Surface Water (collapsible, collapsed by default to reduce clutter)
    const std::string water_badge = std::string(b.surface_water ? "Water:ON" : "Dry") +
                                    (b.dry_coast ? " | DryCoast" : "");
    if (ui_.collapsible_section("sec_bio_coast", "Coast & Surface Water", water_badge, x, y, w, false,
                                {0.26f, 0.56f, 0.88f, 1.0f})) {
        if (ui_.toggle("Dry Coast Shelf (Desert Style)", b.dry_coast, x, y, w,
                       "Uses dry shallow coast shelf instead of beach transition")) changed = true;
        if (ui_.toggle("Fill Basins Below Sea Level", b.surface_water, x, y, w,
                       "Disable for arid basins that stay dry even below sea level")) changed = true;
        if (ui_.block_button("Surface Liquid/Ice", b.surface_fill, *block_reg_, x, y, w,
                             "Block used to fill sea-level water (e.g., water or ice)")) {
            size_t bidx = selected_biome_idx_;
            open_block_picker("Select Surface Fill Block", [this, bidx](uint16_t id) {
                if (bidx < registry_.biomes.size()) {
                    push_undo_snapshot();
                    registry_.biomes[bidx].surface_fill = id;
                    unsaved_changes_ = true;
                    schedule_rebuild(true);
                }
            });
        }
    }
}

// ============================================================
// TAB 2: PAIRWISE BIOME TRANSITIONS TOOL (NEW!)
// ============================================================

void BiomeEditorApp::draw_tab_transitions(float x, float& y, float w, bool& changed) {
    ensure_valid_transition_pair();
    if (registry_.biomes.size() < 2) {
        ui_.status_banner("Add at least 2 biomes to configure pairwise transitions.", {0.72f, 0.48f, 0.16f, 1.0f}, x, y, w);
        return;
    }

    const size_t idx_a = biome_index_by_id(transition_a_id_);
    const size_t idx_b = biome_index_by_id(transition_b_id_);
    const auto& ba = registry_.biomes[idx_a];
    const auto& bb = registry_.biomes[idx_b];

    // 1. Pair Picker Card: [Biome A] [<->] [Biome B]
    {
        const float swap_w = 36.0f;
        const float gap = 4.0f;
        const float side_w = (w - swap_w - gap * 2.0f) * 0.5f;
        const float card_h = 34.0f;

        auto draw_pair_btn = [&](const vox::BiomeDefinition& bio, const char* tag, const Rect& r,
                                 const vox::Vec4& border_acc, BiomePickTarget target) {
            const bool hov = ui_.is_hovered(r);
            ui_.register_hint(r, std::string("Click to pick ") + tag + " for transition editing");
            if (ui_.is_visible(r)) {
                R().draw_rect(r.x, r.y, r.w, r.h,
                                    hov ? vox::Vec4(0.17f, 0.24f, 0.35f, 0.98f) : vox::Vec4(0.11f, 0.14f, 0.20f, 0.96f));
                R().draw_rect(r.x, r.y, 3.0f, r.h, border_acc);
                R().draw_rect_outline(r.x, r.y, r.w, r.h, 1.0f,
                                            hov ? vox::Vec4(0.56f, 0.80f, 1.0f, 0.98f) : vox::Vec4(0.24f, 0.31f, 0.42f, 0.90f));
                R().draw_block_icon(r.x + 6.0f, r.y + 6.0f, 22.0f, bio.surface);
                R().draw_text(r.x + 32.0f, r.y + 3.0f, tag, {0.60f, 0.70f, 0.82f, 1.0f}, 0.58f);
                R().draw_text(r.x + 32.0f, r.y + 15.0f, bio.name, {0.95f, 0.98f, 1.0f, 1.0f}, 0.70f);
            }
            if (hov && ui_.input().lmb_clicked) {
                open_biome_picker(target);
            }
        };

        draw_pair_btn(ba, "BIOME A (LEFT)", {x, y, side_w, card_h}, {0.30f, 0.72f, 0.98f, 1.0f}, BiomePickTarget::TRANSITION_A);
        if (ui_.button("<->", {x + side_w + gap, y, swap_w, card_h}, false, {0.34f, 0.42f, 0.72f, 0.96f}, 0.70f,
                       "Swap Biome A and Biome B (reverses Ease In / Ease Out and 3D preview side)")) {
            std::swap(transition_a_id_, transition_b_id_);
            if (transition_world_spot_active_ && active_transition_spot_.found) {
                std::swap(active_transition_spot_.biome_a_id, active_transition_spot_.biome_b_id);
                std::swap(active_transition_spot_.coverage_a, active_transition_spot_.coverage_b);
                active_transition_spot_.dir_a_to_b_x = -active_transition_spot_.dir_a_to_b_x;
                active_transition_spot_.dir_a_to_b_z = -active_transition_spot_.dir_a_to_b_z;
                reset_camera_to_slice(false);
                schedule_rebuild(true);
            } else if (preview_mode_ == PreviewMode::TRANSITION_LAB) {
                schedule_rebuild(true);
            }
        }
        draw_pair_btn(bb, "BIOME B (RIGHT)", {x + side_w + swap_w + gap * 2.0f, y, side_w, card_h},
                      {0.96f, 0.68f, 0.32f, 1.0f}, BiomePickTarget::TRANSITION_B);
        y += card_h + 6.0f;
    }

    // 2. Real-World Transition Locator & Synthetic 3D Lab Controls
    {
        const float gap = 5.0f;
        const float half = (w - gap) * 0.5f;
        if (ui_.button(transition_world_spot_active_ ? "Next Real Border" : "Find Real Border",
                       {x, y, half, 25.0f}, transition_world_spot_active_,
                       {0.18f, 0.56f, 0.44f, 0.96f}, 0.70f,
                       "Uses BiomeLocator to find a real world location where Biome A meets Biome B")) {
            enter_transition_preview(transition_world_spot_active_);
        }
        if (ui_.button(preview_mode_ == PreviewMode::TRANSITION_LAB ? "Viewing 3D Lab" : "Synthetic 3D Lab",
                       {x + half + gap, y, half, 25.0f}, preview_mode_ == PreviewMode::TRANSITION_LAB,
                       {0.44f, 0.32f, 0.78f, 0.96f}, 0.70f,
                       "Opens synthetic 3D Transition Lab with Biome A on left (-X) and Biome B on right (+X)")) {
            transition_world_spot_active_ = false;
            preview_mode_ = PreviewMode::TRANSITION_LAB;
            pos_x_ = 0;
            pos_z_ = 0;
            rebuild_preview_world();
            reset_camera_to_slice(false);
            show_toast("Transition Lab: " + ba.name + " <-> " + bb.name, {0.42f, 0.32f, 0.76f, 0.96f});
        }
        y += 30.0f;
    }

    // 3. Located Border & World Adjacency Status Banner
    {
        if (transition_world_spot_active_ && active_transition_spot_.found) {
            const int pct_a = int(std::lround(active_transition_spot_.coverage_a * 100.0f));
            const int pct_b = int(std::lround(active_transition_spot_.coverage_b * 100.0f));
            ui_.status_banner("Real Border @ (" + std::to_string(active_transition_spot_.x) + ", " +
                                  std::to_string(active_transition_spot_.z) + ") | " +
                                  ba.name + " " + std::to_string(pct_a) + "% / " +
                                  bb.name + " " + std::to_string(pct_b) + "%",
                              {0.18f, 0.74f, 0.48f, 1.0f}, x, y, w);
        } else {
            float seam_c = 0.5f;
            const AdjacencyKind adj = classify_pair_adjacency(ba, bb, seam_c);
            if (adj == AdjacencyKind::CLIMATE_BORDER) {
                ui_.status_banner("Adjacent in World (climate seam ~" + fmt2(seam_c) + ") - active in game & lab",
                                  {0.20f, 0.74f, 0.46f, 1.0f}, x, y, w);
            } else if (adj == AdjacencyKind::RARE_OVERLAP) {
                ui_.status_banner("Rare Biome Overlap (climate ~" + fmt2(seam_c) + ") - active around rare pockets",
                                  {0.26f, 0.64f, 0.96f, 1.0f}, x, y, w);
            } else {
                ui_.status_banner("No natural border in world - previewing in Synthetic 3D Lab",
                                  {0.86f, 0.60f, 0.20f, 1.0f}, x, y, w);
            }
        }
    }

    vox::BiomeTransitionRule* rule = registry_.find_transition_mut(transition_a_id_, transition_b_id_);

    // 4. Live 2D Cross-Section + Surface Dither + Flora Density Graph
    ui_.transition_preview_graph(ba, bb, rule, x, y, w);

    // 5. Create / Manage Rule Controls
    if (!rule) {
        ui_.label_row("No custom transition rule for this pair (using engine default)", "", x, y, w);
        if (ui_.button("+ Create Custom Transition Rule (" + ba.name + " <-> " + bb.name + ")",
                       {x, y, w, 28.0f}, true, {0.18f, 0.58f, 0.38f, 0.98f}, 0.72f,
                       "Creates a dedicated engine transition rule saved to biome_registry.json")) {
            push_undo_snapshot();
            registry_.transitions.push_back(vox::BiomeRegistry::make_default_transition(transition_a_id_, transition_b_id_));
            changed = true;
            show_toast("Created transition rule: " + ba.name + " <-> " + bb.name);
        }
        y += 35.0f;
    } else {
        // Enable toggle + Delete Rule row
        {
            const float del_w = 88.0f;
            const float gap = 6.0f;
            float saved_y = y;
            if (ui_.toggle("Rule Active", rule->enabled, x, y, w - del_w - gap,
                           "Temporarily toggle this transition rule ON/OFF to compare with default")) {
                changed = true;
            }
            if (ui_.button("Delete Rule", {x + w - del_w, saved_y, del_w, 26.0f}, false,
                           {0.68f, 0.22f, 0.22f, 0.96f}, 0.70f,
                           "Removes this custom transition rule (Ctrl+Z to undo)")) {
                push_undo_snapshot();
                registry_.transitions.erase(
                    std::remove_if(registry_.transitions.begin(), registry_.transitions.end(),
                                   [&](const vox::BiomeTransitionRule& r) {
                                       return (r.biome_a == transition_a_id_ && r.biome_b == transition_b_id_) ||
                                              (r.biome_a == transition_b_id_ && r.biome_b == transition_a_id_);
                                   }),
                    registry_.transitions.end());
                changed = true;
                show_toast("Removed transition rule", {0.72f, 0.34f, 0.22f, 0.96f});
                rule = nullptr;
            }
        }

        if (rule) {
            // One-click Transition Style Presets
            ui_.label_row("Quick Transition Presets", "", x, y, w);
            {
                const float gap = 3.0f;
                const float bw = (w - gap * 2.0f) / 3.0f;
                auto apply_tp = [&](const char* pname, std::function<void(vox::BiomeTransitionRule&)> fn) {
                    push_undo_snapshot();
                    fn(*rule);
                    rule->enabled = true;
                    changed = true;
                    show_toast(std::string("Transition preset: ") + pname, {0.42f, 0.34f, 0.76f, 0.96f});
                };

                if (ui_.button("Natural Smooth", {x, y, bw, 22.0f}, false, {0.22f, 0.56f, 0.42f, 0.96f}, 0.64f,
                               "Wide organic blend with gentle elevation curve and natural block mix")) {
                    apply_tp("Natural Smooth", [](auto& r) {
                        r.width = 0.12f;
                        r.height_curve = vox::TransitionCurve::SMOOTHERSTEP;
                        r.curve_sharpness = 1.0f;
                        r.elevation_offset = 0.0f;
                        r.border_noise_amp = 0.045f;
                        r.border_patch_scale = 10.0f;
                        r.material_blend_width = 0.06f;
                        r.use_transition_block = false;
                        r.flora_fade = 0.25f;
                    });
                }
                if (ui_.button("Steep Cliff", {x + (bw + gap), y, bw, 22.0f}, false, {0.56f, 0.36f, 0.28f, 0.96f}, 0.64f,
                               "Dramatic narrow cliff edge between low and high biomes")) {
                    apply_tp("Steep Cliff", [](auto& r) {
                        r.width = 0.035f;
                        r.height_curve = vox::TransitionCurve::SHARP;
                        r.curve_sharpness = 1.6f;
                        r.elevation_offset = 0.0f;
                        r.border_noise_amp = 0.015f;
                        r.border_patch_scale = 6.0f;
                        r.material_blend_width = 0.02f;
                        r.use_transition_block = true;
                        r.transition_surface = voxel::block_ids::stone;
                        r.transition_soil = voxel::block_ids::stone;
                        r.transition_block_strength = 0.75f;
                        r.flora_fade = 0.85f;
                    });
                }
                if (ui_.button("Terraced Steps", {x + (bw + gap) * 2.0f, y, bw, 22.0f}, false, {0.58f, 0.46f, 0.22f, 0.96f}, 0.64f,
                               "Stepped mesa-style ledges bridging the two heights")) {
                    apply_tp("Terraced Steps", [](auto& r) {
                        r.width = 0.14f;
                        r.height_curve = vox::TransitionCurve::STEPPED;
                        r.curve_sharpness = 1.3f;
                        r.terrace_steps = 4;
                        r.elevation_offset = 0.0f;
                        r.border_noise_amp = 0.025f;
                        r.border_patch_scale = 8.0f;
                        r.material_blend_width = 0.05f;
                        r.use_transition_block = false;
                        r.flora_fade = 0.40f;
                    });
                }
                y += 26.0f;

                if (ui_.button("Valley Pass", {x, y, bw, 22.0f}, false, {0.22f, 0.48f, 0.74f, 0.96f}, 0.64f,
                               "Carves a scenic depression/valley along the seam between both biomes")) {
                    apply_tp("Valley Pass", [](auto& r) {
                        r.width = 0.13f;
                        r.height_curve = vox::TransitionCurve::SMOOTHSTEP;
                        r.curve_sharpness = 1.0f;
                        r.elevation_offset = -10.0f;
                        r.border_noise_amp = 0.04f;
                        r.border_patch_scale = 9.0f;
                        r.material_blend_width = 0.06f;
                        r.use_transition_block = true;
                        r.transition_surface = voxel::block_ids::dirt;
                        r.transition_soil = voxel::block_ids::dirt;
                        r.transition_block_strength = 0.55f;
                        r.flora_fade = 0.55f;
                    });
                }
                if (ui_.button("Border Ridge", {x + (bw + gap), y, bw, 22.0f}, false, {0.40f, 0.46f, 0.68f, 0.96f}, 0.64f,
                               "Raises a natural rocky ridge separating the two biomes")) {
                    apply_tp("Border Ridge", [](auto& r) {
                        r.width = 0.11f;
                        r.height_curve = vox::TransitionCurve::SMOOTHERSTEP;
                        r.curve_sharpness = 1.15f;
                        r.elevation_offset = 12.0f;
                        r.border_noise_amp = 0.03f;
                        r.border_patch_scale = 8.0f;
                        r.material_blend_width = 0.05f;
                        r.use_transition_block = true;
                        r.transition_surface = voxel::block_ids::stone;
                        r.transition_soil = voxel::block_ids::stone;
                        r.transition_block_strength = 0.65f;
                        r.flora_fade = 0.75f;
                    });
                }
                if (ui_.button("Buffer Strip", {x + (bw + gap) * 2.0f, y, bw, 22.0f}, false, {0.48f, 0.36f, 0.68f, 0.96f}, 0.64f,
                               "Adds an organic intermediate soil strip (e.g. dirt/sand/podzol) along the seam")) {
                    apply_tp("Buffer Strip", [](auto& r) {
                        r.width = 0.10f;
                        r.height_curve = vox::TransitionCurve::SMOOTHERSTEP;
                        r.curve_sharpness = 1.0f;
                        r.elevation_offset = 0.0f;
                        r.border_noise_amp = 0.055f;
                        r.border_patch_scale = 7.0f;
                        r.material_blend_width = 0.09f;
                        r.use_transition_block = true;
                        r.transition_surface = voxel::block_ids::dirt;
                        r.transition_soil = voxel::block_ids::dirt;
                        r.transition_block_strength = 0.72f;
                        r.flora_fade = 0.45f;
                    });
                }
                y += 28.0f;
            }

            // Section A: Elevation & Curve
            const std::string curv_badge = std::string(curve_label(rule->height_curve)) + " | w=" + fmt2(rule->width);
            if (ui_.collapsible_section("sec_tr_curve", "Elevation & Blend Curve", curv_badge, x, y, w, true,
                                        {0.46f, 0.38f, 0.92f, 1.0f})) {
                // 2-row visual curve picker (7 options cleanly laid out)
                int cidx = int(rule->height_curve);
                int row1 = (cidx <= 3) ? cidx : -1;
                if (ui_.enum_row("Height Interpolation Curve", row1, {"Linear", "Smooth", "Smoother", "Sharp"}, x, y, w,
                                 "Mathematical shape of terrain height blending from Biome A to Biome B")) {
                    rule->height_curve = static_cast<vox::TransitionCurve>(row1);
                    changed = true;
                }
                int row2 = (cidx >= 4) ? (cidx - 4) : -1;
                if (ui_.enum_row("", row2, {"Ease In", "Ease Out", "Stepped"}, x, y, w,
                                 "Directional curves (Ease In/Out) or terraced ledges (Stepped)")) {
                    rule->height_curve = static_cast<vox::TransitionCurve>(row2 + 4);
                    changed = true;
                }
                if (ui_.slider_float("tr_width", "Transition Width", rule->width, 0.01f, 0.35f, 0.005f, 3, x, y, w, false,
                                     "Corridor width in climate space: smaller = abrupt border, larger = gradual slope")) {
                    changed = true;
                }
                if (ui_.slider_float("tr_sharp", "Curve Sharpness", rule->curve_sharpness, 0.25f, 4.0f, 0.05f, 2, x, y, w, false,
                                     "Steepness around the midpoint (>1 steeper center, <1 gentler slope)")) {
                    changed = true;
                }
                if (rule->height_curve == vox::TransitionCurve::STEPPED) {
                    if (ui_.slider_int("tr_steps", "Terrace Steps", rule->terrace_steps, 2, 12, x, y, w,
                                       "Number of flat stepped plateaus across the transition")) {
                        changed = true;
                    }
                }
                if (ui_.slider_float("tr_elev", "Mid-Seam Ridge / Valley (Y)", rule->elevation_offset, -24.0f, 24.0f, 0.5f, 1, x, y, w, false,
                                     "Positive raises a border ridge; negative carves a smooth valley/pass right at the seam")) {
                    changed = true;
                }
            }

            // Section B: Border Noise & Surface Material Blending
            const std::string mat_badge = std::string("mix:") + fmt2(rule->material_blend_width) +
                                          (rule->use_transition_block ? " | Buffer:ON" : "");
            if (ui_.collapsible_section("sec_tr_mat", "Border Shape & Surface Blending", mat_badge, x, y, w, true,
                                        {0.24f, 0.72f, 0.56f, 1.0f})) {
                if (ui_.slider_float("tr_noise", "Border Organic Jitter", rule->border_noise_amp, 0.0f, 0.18f, 0.005f, 3, x, y, w, false,
                                     "Warps the biome seam with coherent noise so borders curve organically instead of straight lines")) {
                    changed = true;
                }
                if (ui_.slider_float("tr_pscale", "Patch Scale (Blocks)", rule->border_patch_scale, 2.0f, 32.0f, 0.5f, 1, x, y, w, false,
                                     "Size of organic surface patches in blocks (small = speckled, large = broad tongues)")) {
                    changed = true;
                }
                if (ui_.slider_float("tr_mwidth", "Material Mix Width", rule->material_blend_width, 0.0f, 0.25f, 0.005f, 3, x, y, w, false,
                                     "Width of dithered surface/soil block interleaving between Biome A and Biome B")) {
                    changed = true;
                }
                if (ui_.toggle("Use Intermediate Buffer Block", rule->use_transition_block, x, y, w,
                               "Places a third transitional material along the center of the seam (e.g. dirt, gravel, stone)")) {
                    changed = true;
                }
                if (rule->use_transition_block) {
                    const uint16_t id_a = transition_a_id_;
                    const uint16_t id_b = transition_b_id_;
                    if (ui_.block_button("Buffer Surface", rule->transition_surface, *block_reg_, x + 6.0f, y, w - 6.0f,
                                         "Top block placed along the seam center")) {
                        open_block_picker("Select Transition Buffer Surface", [this, id_a, id_b](uint16_t id) {
                            if (auto* r = registry_.find_transition_mut(id_a, id_b)) {
                                push_undo_snapshot();
                                r->transition_surface = id;
                                unsaved_changes_ = true;
                                schedule_rebuild(true);
                            }
                        });
                    }
                    if (ui_.block_button("Buffer Soil", rule->transition_soil, *block_reg_, x + 6.0f, y, w - 6.0f,
                                         "Subsurface block under the buffer surface")) {
                        open_block_picker("Select Transition Buffer Soil", [this, id_a, id_b](uint16_t id) {
                            if (auto* r = registry_.find_transition_mut(id_a, id_b)) {
                                push_undo_snapshot();
                                r->transition_soil = id;
                                unsaved_changes_ = true;
                                schedule_rebuild(true);
                            }
                        });
                    }
                    if (ui_.slider_float("tr_bstr", "Buffer Dominance", rule->transition_block_strength, 0.0f, 1.0f, 0.02f, 2,
                                         x + 6.0f, y, w - 6.0f, false,
                                         "How completely the buffer block covers the seam center (1.0 = solid strip)")) {
                        changed = true;
                    }
                }
            }

            // Section C: Flora & Tree Fade
            const std::string flora_badge = "fade " + std::to_string(int(std::lround(rule->flora_fade * 100.0f))) + "%";
            if (ui_.collapsible_section("sec_tr_flora", "Flora & Trees at Border", flora_badge, x, y, w, false,
                                        {0.28f, 0.74f, 0.38f, 1.0f})) {
                if (ui_.slider_float("tr_ffade", "Border Flora Fade", rule->flora_fade, 0.0f, 1.0f, 0.02f, 2, x, y, w, false,
                                     "Thins out trees and surface plants along the seam (0 = dense up to edge, 1 = clear corridor)")) {
                    changed = true;
                }
            }
        }
    }

    // 6. All Configured Transitions Directory
    const std::string dir_badge = std::to_string(registry_.transitions.size()) + " rules";
    if (ui_.collapsible_section("sec_tr_list", "All Configured Transitions", dir_badge, x, y, w, true,
                                {0.26f, 0.56f, 0.86f, 1.0f})) {
        if (registry_.transitions.empty()) {
            ui_.label_row("No pairwise transition rules saved yet.", "", x, y, w);
        } else {
            for (size_t i = 0; i < registry_.transitions.size(); ++i) {
                const auto& tr = registry_.transitions[i];
                const auto* b1 = registry_.find_biome_by_id(tr.biome_a);
                const auto* b2 = registry_.find_biome_by_id(tr.biome_b);
                if (!b1 || !b2) continue;

                const bool is_cur = ((tr.biome_a == transition_a_id_ && tr.biome_b == transition_b_id_) ||
                                     (tr.biome_a == transition_b_id_ && tr.biome_b == transition_a_id_));
                Rect card{x, y, w, 30.0f};
                const bool hov = ui_.is_hovered(card);
                ui_.register_hint(card, "Click to load and edit transition: " + b1->name + " <-> " + b2->name);
                if (ui_.is_visible(card)) {
                    R().draw_rect(card.x, card.y, card.w, card.h,
                                        is_cur ? vox::Vec4(0.20f, 0.34f, 0.56f, 0.96f)
                                               : (hov ? vox::Vec4(0.15f, 0.20f, 0.29f, 0.96f)
                                                      : vox::Vec4(0.09f, 0.12f, 0.17f, 0.94f)));
                    R().draw_rect_outline(card.x, card.y, card.w, card.h, 1.0f,
                                                (is_cur || hov) ? vox::Vec4(0.54f, 0.78f, 1.0f, 0.96f)
                                                                : vox::Vec4(0.22f, 0.28f, 0.38f, 0.88f));
                    R().draw_block_icon(card.x + 5.0f, card.y + 5.0f, 20.0f, b1->surface);
                    R().draw_block_icon(card.x + 28.0f, card.y + 5.0f, 20.0f, b2->surface);
                    std::string pair_lbl = b1->name + " <-> " + b2->name;
                    R().draw_text(card.x + 54.0f, card.y + 7.0f, pair_lbl,
                                        tr.enabled ? vox::Vec4(0.95f, 0.98f, 1.0f, 1.0f)
                                                   : vox::Vec4(0.56f, 0.62f, 0.70f, 1.0f), 0.70f);
                    std::string meta = std::string(curve_label(tr.height_curve)) + (tr.enabled ? "" : " [OFF]");
                    const float mw = R().measure_text(meta, 0.62f);
                    R().draw_text(card.x + card.w - mw - 8.0f, card.y + 8.0f, meta,
                                        tr.enabled ? vox::Vec4(0.68f, 0.86f, 0.98f, 1.0f)
                                                   : vox::Vec4(0.68f, 0.44f, 0.44f, 1.0f), 0.62f);
                }
                if (hov && ui_.input().lmb_clicked) {
                    transition_a_id_ = tr.biome_a;
                    transition_b_id_ = tr.biome_b;
                    visited_transition_spots_.clear();
                    enter_transition_preview(false);
                }
                y += 34.0f;
            }
        }
    }
}

// ============================================================
// TAB 3: MATERIALS
// ============================================================

void BiomeEditorApp::draw_tab_materials(vox::BiomeDefinition& b, float x, float& y, float w, bool& changed) {
    const size_t bidx = selected_biome_idx_;

    const std::string pbadge = block_reg_->get(b.surface).name + " / " + block_reg_->get(b.soil).name;
    if (ui_.collapsible_section("sec_mat_prim", "Primary Layers", pbadge, x, y, w, true,
                                {0.26f, 0.68f, 0.50f, 1.0f})) {
        if (ui_.block_button("Top Surface", b.surface, *block_reg_, x, y, w, "Topmost block layer exposed to sky")) {
            open_block_picker("Select Surface Block", [this, bidx](uint16_t id) {
                if (bidx < registry_.biomes.size()) {
                    push_undo_snapshot();
                    registry_.biomes[bidx].surface = id;
                    unsaved_changes_ = true;
                    schedule_rebuild(true);
                }
            });
        }
        if (ui_.block_button("Subsurface Soil", b.soil, *block_reg_, x, y, w, "Fill layer beneath surface up to Soil Depth")) {
            open_block_picker("Select Soil Block", [this, bidx](uint16_t id) {
                if (bidx < registry_.biomes.size()) {
                    push_undo_snapshot();
                    registry_.biomes[bidx].soil = id;
                    unsaved_changes_ = true;
                    schedule_rebuild(true);
                }
            });
        }
        if (ui_.block_button("Bedrock Stone", b.rock, *block_reg_, x, y, w, "Primary stone layer below soil")) {
            open_block_picker("Select Stone Block", [this, bidx](uint16_t id) {
                if (bidx < registry_.biomes.size()) {
                    push_undo_snapshot();
                    registry_.biomes[bidx].rock = id;
                    unsaved_changes_ = true;
                    schedule_rebuild(true);
                }
            });
        }
        if (ui_.block_button("Deep Stone", b.deep_rock, *block_reg_, x, y, w, "Deep underground rock (e.g. deepslate)")) {
            open_block_picker("Select Deep Rock Block", [this, bidx](uint16_t id) {
                if (bidx < registry_.biomes.size()) {
                    push_undo_snapshot();
                    registry_.biomes[bidx].deep_rock = id;
                    unsaved_changes_ = true;
                    schedule_rebuild(true);
                }
            });
        }
        if (ui_.slider_int("m_sdepth", "Soil Depth (Blocks)", b.soil_depth, 0, 32, x, y, w)) changed = true;
        if (ui_.slider_int("m_deeprock_y", "Deep Rock Below Y", b.deep_rock_below_y, vox::WORLD_BEDROCK_Y, 80, x, y, w)) changed = true;
    }

    // Surface overrides
    if (ui_.collapsible_section("sec_mat_ov", "Surface Overrides", std::to_string(b.surface_overrides.size()),
                                x, y, w, !b.surface_overrides.empty(), {0.72f, 0.56f, 0.24f, 1.0f})) {
        if (ui_.button("+ Add Surface Override", {x, y, w, 24.0f}, false, {0.18f, 0.54f, 0.36f, 0.95f}, 0.72f,
                       "Overrides the top surface block within a specific climate band")) {
            push_undo_snapshot();
            vox::SurfaceOverride so;
            so.climate_min = 0.6f;
            so.climate_max = 1.0f;
            so.surface = voxel::block_ids::dirt;
            so.soil_depth = 5;
            b.surface_overrides.push_back(so);
            changed = true;
        }
        y += 30.0f;

        int remove_override_idx = -1;
        for (size_t i = 0; i < b.surface_overrides.size(); ++i) {
            auto& so = b.surface_overrides[i];
            const std::string pfx = "so_" + std::to_string(i);
            ui_.label_row("Override #" + std::to_string(i + 1), "", x, y, w - 58.0f);
            if (ui_.button("Del", {x + w - 52.0f, y - 22.0f, 52.0f, 20.0f}, false, {0.68f, 0.22f, 0.22f, 0.95f}, 0.68f)) {
                remove_override_idx = int(i);
            }
            if (ui_.block_button("Surface Block", so.surface, *block_reg_, x + 6.0f, y, w - 6.0f)) {
                open_block_picker("Select Override #" + std::to_string(i + 1) + " Surface", [this, bidx, i](uint16_t id) {
                    if (bidx < registry_.biomes.size() && i < registry_.biomes[bidx].surface_overrides.size()) {
                        push_undo_snapshot();
                        registry_.biomes[bidx].surface_overrides[i].surface = id;
                        unsaved_changes_ = true;
                        schedule_rebuild(true);
                    }
                });
            }
            if (ui_.range_slider_float(pfx + "_crng", "Climate Range", so.climate_min, so.climate_max,
                                       0.0f, 1.0f, 0.01f, 2, x + 6.0f, y, w - 6.0f)) {
                changed = true;
            }
            if (ui_.slider_int(pfx + "_sd", "Soil Depth (-1 = inherit)", so.soil_depth, -1, 32, x + 6.0f, y, w - 6.0f)) changed = true;
            y += 6.0f;
        }
        if (remove_override_idx >= 0) {
            push_undo_snapshot();
            b.surface_overrides.erase(b.surface_overrides.begin() + remove_override_idx);
            changed = true;
        }
    }

    // Terrain strata
    if (ui_.collapsible_section("sec_mat_st", "Underground Strata", std::to_string(b.strata.size()),
                                x, y, w, !b.strata.empty(), {0.64f, 0.42f, 0.34f, 1.0f})) {
        if (ui_.button("+ Add Stratum Layer", {x, y, w, 24.0f}, false, {0.18f, 0.54f, 0.36f, 0.95f}, 0.72f,
                       "Adds a horizontal geological band (like terracotta in badlands)")) {
            push_undo_snapshot();
            vox::TerrainStratum ts;
            ts.block = voxel::block_ids::terracotta;
            ts.min_depth = 3;
            ts.max_depth = 12;
            ts.min_y = -64;
            ts.max_y = 120;
            b.strata.push_back(ts);
            changed = true;
        }
        y += 30.0f;

        int remove_stratum_idx = -1;
        for (size_t i = 0; i < b.strata.size(); ++i) {
            auto& st = b.strata[i];
            const std::string pfx = "st_" + std::to_string(i);
            ui_.label_row("Stratum #" + std::to_string(i + 1), "", x, y, w - 58.0f);
            if (ui_.button("Del", {x + w - 52.0f, y - 22.0f, 52.0f, 20.0f}, false, {0.68f, 0.22f, 0.22f, 0.95f}, 0.68f)) {
                remove_stratum_idx = int(i);
            }
            if (ui_.block_button("Layer Block", st.block, *block_reg_, x + 6.0f, y, w - 6.0f)) {
                open_block_picker("Select Stratum #" + std::to_string(i + 1) + " Block", [this, bidx, i](uint16_t id) {
                    if (bidx < registry_.biomes.size() && i < registry_.biomes[bidx].strata.size()) {
                        push_undo_snapshot();
                        registry_.biomes[bidx].strata[i].block = id;
                        unsaved_changes_ = true;
                        schedule_rebuild(true);
                    }
                });
            }
            if (ui_.range_slider_int(pfx + "_drng", "Depth Below Surface", st.min_depth, st.max_depth, 1, 128, x + 6.0f, y, w - 6.0f)) {
                changed = true;
            }
            if (ui_.range_slider_int(pfx + "_yrng", "World Y Band", st.min_y, st.max_y, vox::WORLD_BEDROCK_Y, 220, x + 6.0f, y, w - 6.0f)) {
                changed = true;
            }
            y += 6.0f;
        }
        if (remove_stratum_idx >= 0) {
            push_undo_snapshot();
            b.strata.erase(b.strata.begin() + remove_stratum_idx);
            changed = true;
        }
    }
}

// ============================================================
// TAB 4: FLORA
// ============================================================

void BiomeEditorApp::draw_tab_flora(vox::BiomeDefinition& b, float x, float& y, float w, bool& changed) {
    const size_t bidx = selected_biome_idx_;

    auto make_default_tree = []() {
        vox::TreeProfile tp;
        tp.shape = vox::TreeProfile::Shape::OAK;
        tp.max_per_chunk = 3;
        tp.min_height = 5;
        tp.max_height = 8;
        tp.crown_radius = 2;
        tp.climate_min = 0.0f;
        tp.climate_max = 1.0f;
        tp.trunk = voxel::block_ids::oak_log;
        tp.leaves = voxel::block_ids::oak_leaves;
        return tp;
    };

    if (ui_.collapsible_section("sec_fl_trees", "Trees", std::to_string(b.trees.size()) + " types",
                                x, y, w, true, {0.22f, 0.68f, 0.36f, 1.0f})) {
        if (b.trees.empty()) {
            ui_.label_row("No trees configured for this biome", "", x, y, w);
            if (ui_.button("+ Add Tree Species", {x, y, w, 24.0f}, false, {0.18f, 0.54f, 0.36f, 0.95f}, 0.72f)) {
                push_undo_snapshot();
                b.trees.push_back(make_default_tree());
                changed = true;
                show_toast("Added tree to '" + b.name + "'");
            }
            y += 30.0f;
        } else {
            const float gap = 6.0f;
            const float half_w = (w - gap) * 0.5f;
            if (ui_.button("+ Add Tree", {x, y, half_w, 24.0f}, false, {0.18f, 0.54f, 0.36f, 0.95f}, 0.72f)) {
                push_undo_snapshot();
                b.trees.push_back(make_default_tree());
                changed = true;
                show_toast("Added tree #" + std::to_string(b.trees.size()) + " to '" + b.name + "'");
            }
            if (ui_.button("Clear All", {x + half_w + gap, y, half_w, 24.0f}, false, {0.68f, 0.22f, 0.22f, 0.95f}, 0.72f)) {
                push_undo_snapshot();
                b.trees.clear();
                changed = true;
                show_toast("Removed all trees from '" + b.name + "'", {0.72f, 0.34f, 0.22f, 0.96f});
            }
            y += 30.0f;

            int rm_tree_idx = -1;
            for (size_t i = 0; i < b.trees.size(); ++i) {
                auto& tr = b.trees[i];
                const std::string pfx = "t_" + std::to_string(i);
                const char* shape_lbl = (tr.shape == vox::TreeProfile::Shape::PALM) ? "palm"
                                      : (tr.shape == vox::TreeProfile::Shape::PINE) ? "pine" : "oak";
                ui_.label_row("Species #" + std::to_string(i + 1) + " (" + shape_lbl + ")", "", x, y, w - 58.0f);
                if (ui_.button("Del", {x + w - 52.0f, y - 22.0f, 52.0f, 20.0f}, false, {0.68f, 0.22f, 0.22f, 0.95f}, 0.68f)) {
                    rm_tree_idx = int(i);
                }
                int shape_idx = int(tr.shape);
                if (ui_.enum_row("Canopy Shape", shape_idx, {"Oak", "Palm", "Pine"}, x + 6.0f, y, w - 6.0f)) {
                    tr.shape = static_cast<vox::TreeProfile::Shape>(shape_idx);
                    changed = true;
                }
                if (ui_.slider_int(pfx + "_max", "Max Per Chunk", tr.max_per_chunk, 0, 16, x + 6.0f, y, w - 6.0f)) changed = true;
                if (ui_.range_slider_int(pfx + "_hrng", "Trunk Height Range", tr.min_height, tr.max_height, 2, 28, x + 6.0f, y, w - 6.0f)) {
                    changed = true;
                }
                if (ui_.slider_int(pfx + "_crown", "Crown Radius", tr.crown_radius, 1, 6, x + 6.0f, y, w - 6.0f)) changed = true;
                if (ui_.range_slider_float(pfx + "_crng", "Climate Gate", tr.climate_min, tr.climate_max, 0.0f, 1.0f, 0.01f, 2, x + 6.0f, y, w - 6.0f)) {
                    changed = true;
                }
                if (ui_.block_button("Trunk Block", tr.trunk, *block_reg_, x + 6.0f, y, w - 6.0f)) {
                    open_block_picker("Select Tree #" + std::to_string(i + 1) + " Trunk", [this, bidx, i](uint16_t id) {
                        if (bidx < registry_.biomes.size() && i < registry_.biomes[bidx].trees.size()) {
                            push_undo_snapshot();
                            registry_.biomes[bidx].trees[i].trunk = id;
                            unsaved_changes_ = true;
                            schedule_rebuild(true);
                        }
                    });
                }
                if (ui_.block_button("Leaves Block", tr.leaves, *block_reg_, x + 6.0f, y, w - 6.0f)) {
                    open_block_picker("Select Tree #" + std::to_string(i + 1) + " Leaves", [this, bidx, i](uint16_t id) {
                        if (bidx < registry_.biomes.size() && i < registry_.biomes[bidx].trees.size()) {
                            push_undo_snapshot();
                            registry_.biomes[bidx].trees[i].leaves = id;
                            unsaved_changes_ = true;
                            schedule_rebuild(true);
                        }
                    });
                }
                y += 6.0f;
            }
            if (rm_tree_idx >= 0) {
                push_undo_snapshot();
                b.trees.erase(b.trees.begin() + rm_tree_idx);
                changed = true;
                show_toast("Removed tree #" + std::to_string(rm_tree_idx + 1), {0.72f, 0.34f, 0.22f, 0.96f});
            }
        }
    }

    auto& vg = b.vegetation;
    const std::string vg_badge = "cov " + std::to_string(vg.coverage_min / 10) + "-" + std::to_string(vg.coverage_max / 10) + "%";
    if (ui_.collapsible_section("sec_fl_veg", "Ground Vegetation", vg_badge, x, y, w, true,
                                {0.34f, 0.74f, 0.42f, 1.0f})) {
        if (ui_.slider_int("v_psize", "Patch Size (Blocks)", vg.patch_size, 3, 48, x, y, w)) {
            vg.cluster_radius = std::min(vg.cluster_radius, std::max(0, (vg.patch_size - 1) / 2));
            changed = true;
        }
        if (ui_.slider_int("v_pchance", "Patch Chance (0..1000)", vg.patch_chance, 0, 1000, x, y, w)) changed = true;
        if (ui_.slider_int("v_crad", "Cluster Radius", vg.cluster_radius, 0, std::max(0, (vg.patch_size - 1) / 2), x, y, w)) changed = true;
        if (ui_.range_slider_int("v_covrng", "Plant Coverage (0..1000)", vg.coverage_min, vg.coverage_max, 0, 1000, x, y, w)) changed = true;
        if (ui_.range_slider_int("v_flrng", "Flower Density (0..1000)", vg.flowers_min, vg.flowers_max, 0, 1000, x, y, w)) changed = true;
        if (ui_.range_slider_float("v_crng", "Climate Gate", vg.climate_min, vg.climate_max, 0.0f, 1.0f, 0.01f, 2, x, y, w)) changed = true;
    }

    auto draw_plant_list = [&](const std::string& sec_id, const std::string& title, const std::string& key,
                               std::vector<vox::WeightedPlant>& list, uint16_t default_block, bool is_flower) {
        if (ui_.collapsible_section(sec_id, title + " Palette", std::to_string(list.size()),
                                    x, y, w, false, is_flower ? vox::Vec4(0.86f, 0.48f, 0.66f, 1.0f)
                                                              : vox::Vec4(0.32f, 0.72f, 0.46f, 1.0f))) {
            if (ui_.button("+ Add " + title, {x, y, w, 24.0f}, false, {0.18f, 0.54f, 0.36f, 0.95f}, 0.72f)) {
                push_undo_snapshot();
                list.push_back({default_block, 10, 1, 1});
                changed = true;
            }
            y += 30.0f;

            int rm_idx = -1;
            for (size_t i = 0; i < list.size(); ++i) {
                auto& pl = list[i];
                const std::string pfx = key + "_" + std::to_string(i);
                ui_.label_row(title + " #" + std::to_string(i + 1), "", x, y, w - 58.0f);
                if (ui_.button("Del", {x + w - 52.0f, y - 22.0f, 52.0f, 20.0f}, false, {0.68f, 0.22f, 0.22f, 0.95f}, 0.68f)) {
                    rm_idx = int(i);
                }
                if (ui_.block_button("Block", pl.block, *block_reg_, x + 6.0f, y, w - 6.0f)) {
                    open_block_picker("Select " + title + " Block", [this, bidx, i, is_flower](uint16_t id) {
                        if (bidx >= registry_.biomes.size()) return;
                        auto& target_list = is_flower ? registry_.biomes[bidx].vegetation.flowers
                                                      : registry_.biomes[bidx].vegetation.plants;
                        if (i < target_list.size()) {
                            push_undo_snapshot();
                            target_list[i].block = id;
                            unsaved_changes_ = true;
                            schedule_rebuild(true);
                        }
                    });
                }
                if (ui_.slider_int(pfx + "_w", "Spawn Weight", pl.weight, 1, 100, x + 6.0f, y, w - 6.0f)) changed = true;
                if (ui_.range_slider_int(pfx + "_hrng", "Height Range", pl.min_height, pl.max_height, 1, 6, x + 6.0f, y, w - 6.0f)) {
                    changed = true;
                }
                y += 4.0f;
            }
            if (rm_idx >= 0) {
                push_undo_snapshot();
                list.erase(list.begin() + rm_idx);
                changed = true;
            }
        }
    };

    draw_plant_list("sec_fl_pl", "Plant", "pl", vg.plants, voxel::block_ids::short_grass, false);
    draw_plant_list("sec_fl_fl", "Flower", "fl", vg.flowers, voxel::block_ids::flower, true);
}

// ============================================================
// TAB 5: CAVES
// ============================================================

void BiomeEditorApp::draw_tab_caves(vox::BiomeDefinition& b, float x, float& y, float w, bool& changed) {
    auto& cv = b.caves;

    // Quick Cave Presets + Camera Inspection right at the top
    ui_.label_row("Cave Presets", "", x, y, w);
    {
        const float gap = 4.0f;
        const float bw = (w - gap * 3.0f) / 4.0f;
        if (ui_.button("Off", {x, y, bw, 24.0f}, !cv.enabled, {0.68f, 0.24f, 0.24f, 0.95f}, 0.70f,
                       "Disables all cave carving in this biome")) {
            push_undo_snapshot();
            cv.enabled = false;
            cv.density = 0.0f;
            changed = true;
            show_toast("Caves disabled for '" + b.name + "'", {0.72f, 0.34f, 0.22f, 0.96f});
        }
        if (ui_.button("Rare", {x + (bw + gap), y, bw, 24.0f},
                       cv.enabled && cv.density <= 0.35f, {0.36f, 0.50f, 0.68f, 0.95f}, 0.70f,
                       "Sparse underground caverns, sealed from surface")) {
            push_undo_snapshot();
            cv.enabled = true;
            cv.density = 0.22f;
            cv.connectivity = 0.15f;
            cv.cheese_threshold = 0.62f;
            cv.spaghetti_threshold = 0.009f;
            cv.noodle_threshold = 0.0025f;
            cv.min_depth = 12;
            cv.allow_surface_openings = false;
            changed = true;
            show_toast("Caves set to Rare");
        }
        if (ui_.button("Default", {x + (bw + gap) * 2.0f, y, bw, 24.0f},
                       false, {0.24f, 0.52f, 0.76f, 0.95f}, 0.70f,
                       "Balanced cave network with natural entrances")) {
            push_undo_snapshot();
            cv.enabled = true;
            cv.density = 1.0f;
            cv.connectivity = 0.35f;
            cv.cheese_threshold = 0.54f;
            cv.spaghetti_threshold = 0.012f;
            cv.noodle_threshold = 0.0045f;
            cv.pillar_threshold = 0.45f;
            cv.min_y = vox::WORLD_BEDROCK_Y + 4;
            cv.max_y = 255;
            cv.min_depth = 6;
            cv.allow_surface_openings = true;
            changed = true;
            show_toast("Caves reset to Default");
        }
        if (ui_.button("Connected", {x + (bw + gap) * 3.0f, y, bw, 24.0f},
                       cv.enabled && cv.connectivity >= 0.75f, {0.20f, 0.58f, 0.42f, 0.95f}, 0.66f,
                       "Massive interconnected cave systems")) {
            push_undo_snapshot();
            cv.enabled = true;
            cv.density = 1.35f;
            cv.connectivity = 0.95f;
            cv.cheese_threshold = 0.46f;
            cv.spaghetti_threshold = 0.020f;
            cv.noodle_threshold = 0.0080f;
            cv.pillar_threshold = 0.55f;
            cv.min_depth = 4;
            cv.allow_surface_openings = true;
            changed = true;
            show_toast("Caves set to Connected");
        }
        y += 30.0f;
    }

    {
        const float half_w = (w - 6.0f) * 0.5f;
        if (ui_.button("Fly Underground", {x, y, half_w, 25.0f}, false, {0.28f, 0.42f, 0.68f, 0.95f}, 0.70f,
                       "Teleports camera underground to inspect caves")) {
            reset_camera_to_slice(true);
        }
        if (ui_.button("Fly Surface", {x + half_w + 6.0f, y, half_w, 25.0f}, false, {0.22f, 0.52f, 0.46f, 0.95f}, 0.70f,
                       "Returns camera above surface")) {
            reset_camera_to_slice(false);
        }
        y += 32.0f;
    }

    const std::string cbadge = std::string(cv.enabled ? "ON" : "OFF") + " | dens " + fmt2(cv.density);
    if (ui_.collapsible_section("sec_cv_main", "Cave Generation Profile", cbadge, x, y, w, true,
                                {0.42f, 0.54f, 0.86f, 1.0f})) {
        if (ui_.toggle("Enable Caves", cv.enabled, x, y, w)) changed = true;
        if (ui_.slider_float("c_dens", "Overall Density", cv.density, 0.00f, 3.00f, 0.02f, 2, x, y, w, false,
                             "0 = no caves, 0.25 = rare, 1.0 = normal, 2+ = Swiss cheese")) changed = true;
        if (ui_.slider_float("c_conn", "Tunnel Connectivity", cv.connectivity, 0.00f, 1.00f, 0.02f, 2, x, y, w, false,
                             "How strongly tunnels connect across caverns")) changed = true;
        if (ui_.range_slider_int("c_yrng", "Vertical Y Range", cv.min_y, cv.max_y, vox::WORLD_BEDROCK_Y + 1, 255, x, y, w)) changed = true;
        if (ui_.slider_int("c_mdepth", "Surface Shield Depth", cv.min_depth, 0, 48, x, y, w,
                           "Minimum solid blocks below surface before caves start carving")) changed = true;
        if (ui_.toggle("Allow Surface Openings", cv.allow_surface_openings, x, y, w,
                       "Allows cave entrances to breach the terrain surface")) changed = true;
    }

    if (ui_.collapsible_section("sec_cv_shape", "Advanced Noise Thresholds", "cheese / tunnels", x, y, w, false,
                                {0.52f, 0.44f, 0.82f, 1.0f})) {
        if (ui_.slider_float("c_cheese", "Cavern (Cheese) Threshold", cv.cheese_threshold, 0.20f, 1.00f, 0.01f, 3, x, y, w)) changed = true;
        if (ui_.slider_float("c_spag", "Spaghetti Tunnel Width", cv.spaghetti_threshold, 0.000f, 0.060f, 0.0005f, 4, x, y, w)) changed = true;
        if (ui_.slider_float("c_nood", "Noodle Tunnel Width", cv.noodle_threshold, 0.000f, 0.030f, 0.0005f, 4, x, y, w)) changed = true;
        if (ui_.slider_float("c_pill", "Pillar Threshold (1 = None)", cv.pillar_threshold, -0.50f, 1.00f, 0.02f, 2, x, y, w)) changed = true;
    }

    if (ui_.collapsible_section("sec_cv_atmo", "Lush & Lava Pools", "lava Y:" + std::to_string(cv.lava_level), x, y, w, false,
                                {0.86f, 0.46f, 0.20f, 1.0f})) {
        if (ui_.slider_float("c_lush", "Lush Moss Bias", cv.lush_bias, -1.00f, 1.00f, 0.02f, 2, x, y, w)) changed = true;
        if (ui_.slider_float("c_lava_c", "Lava Aquifer Chance", cv.lava_chance, 0.00f, 2.00f, 0.05f, 2, x, y, w)) changed = true;
        if (ui_.slider_int("c_lava_y", "Lava Fill Level (Y)", cv.lava_level, vox::WORLD_BEDROCK_Y, 40, x, y, w)) changed = true;
    }
}

// ============================================================
// TAB 6: WORLD
// ============================================================

void BiomeEditorApp::draw_tab_world(float x, float& y, float w, bool& changed) {
    auto& wr = registry_.world;
    if (ui_.collapsible_section("sec_w_elev", "Global Elevation & Sea",
                                "sea:" + std::to_string(wr.sea_level) + " | base:" + std::to_string(wr.base_height),
                                x, y, w, true, {0.24f, 0.62f, 0.94f, 1.0f})) {
        if (ui_.slider_int("w_base_h", "Default Base Height", wr.base_height, -40, 120, x, y, w)) changed = true;
        if (ui_.slider_int("w_sea", "World Sea Level (Y)", wr.sea_level, -40, 100, x, y, w)) changed = true;
        if (ui_.slider_float("w_amp", "Default Amplitude", wr.amplitude, 0.0f, 60.0f, 0.5f, 1, x, y, w)) changed = true;
    }

    if (ui_.collapsible_section("sec_w_clim", "Climate Normalization",
                                fmt2(wr.climate_start) + " +" + fmt2(wr.climate_span),
                                x, y, w, true, {0.24f, 0.72f, 0.54f, 1.0f})) {
        if (ui_.slider_float("w_cstart", "Climate Offset", wr.climate_start, -1.5f, 0.5f, 0.02f, 2, x, y, w)) changed = true;
        if (ui_.slider_float("w_cspan", "Climate Span", wr.climate_span, 0.1f, 3.0f, 0.02f, 2, x, y, w)) changed = true;
    }

    if (ui_.collapsible_section("sec_w_coast", "Coast & Ocean Shaping",
                                "start:" + fmt2(wr.coast_start), x, y, w, false, {0.26f, 0.54f, 0.88f, 1.0f})) {
        if (ui_.slider_float("w_coast_s", "Coast Start", wr.coast_start, -1.0f, 1.5f, 0.01f, 2, x, y, w)) changed = true;
        if (ui_.slider_float("w_coast_sp", "Coast Span", wr.coast_span, 0.05f, 2.5f, 0.01f, 2, x, y, w)) changed = true;
        if (ui_.slider_float("w_dcoast_s", "Dry Coast Start", wr.dry_coast_start, -1.0f, 1.5f, 0.01f, 2, x, y, w)) changed = true;
        if (ui_.slider_float("w_dcoast_sp", "Dry Coast Span", wr.dry_coast_span, 0.05f, 2.5f, 0.01f, 2, x, y, w)) changed = true;
        if (ui_.range_slider_float("w_cblend", "Coast Blend Range", wr.coast_blend_start, wr.coast_blend_end, 0.0f, 1.0f, 0.01f, 2, x, y, w)) changed = true;
        if (ui_.slider_int("w_wet_off", "Wet Coast Depth Offset", wr.wet_coast_offset, -30, 10, x, y, w)) changed = true;
        if (ui_.slider_int("w_dry_off", "Dry Coast Height Offset", wr.dry_coast_offset, -15, 20, x, y, w)) changed = true;
        if (ui_.slider_float("w_dry_cl", "Dry Coast Clamp", wr.dry_coast_clamp, 0.0f, 1.0f, 0.01f, 2, x, y, w)) changed = true;
    }

    if (ui_.collapsible_section("sec_w_riv", "Rivers", "w:" + fmt2(wr.river_width),
                                x, y, w, false, {0.22f, 0.66f, 0.88f, 1.0f})) {
        if (ui_.slider_float("w_rwidth", "River Width Factor", wr.river_width, 0.0f, 0.6f, 0.01f, 2, x, y, w)) changed = true;
        if (ui_.slider_int("w_rbed", "River Bed Offset", wr.river_bed_offset, -15, 5, x, y, w)) changed = true;
    }
}

// ============================================================
// TAB 7: NOISES (Collapsible channels with live freq/oct badges)
// ============================================================

void BiomeEditorApp::draw_tab_noises(float x, float& y, float w, bool& changed) {
    auto draw_noise_group = [&](const std::string& key, const std::string& title,
                                vox::TerrainNoiseProfile& np, float freq_min, float freq_max, bool def_open) {
        char badge[48];
        std::snprintf(badge, sizeof(badge), "f=%.4f | oct %d", np.frequency, np.octaves);
        if (ui_.collapsible_section("sec_n_" + key, title, badge, x, y, w, def_open, {0.34f, 0.60f, 0.92f, 1.0f})) {
            if (ui_.slider_float("n_" + key + "_freq", "Frequency (Log)", np.frequency,
                                 freq_min, freq_max, 0.0f, 5, x, y, w, true,
                                 "Lower = larger continents/features; higher = tighter ripples")) changed = true;
            if (ui_.slider_int("n_" + key + "_oct", "Octaves", np.octaves, 1, 10, x, y, w,
                               "Layers of fractal detail")) changed = true;
            if (ui_.slider_float("n_" + key + "_lac", "Lacunarity", np.lacunarity,
                                 1.5f, 3.0f, 0.05f, 2, x, y, w)) changed = true;
            if (ui_.slider_float("n_" + key + "_gain", "Gain (Persistence)", np.gain,
                                 0.10f, 0.90f, 0.01f, 2, x, y, w)) changed = true;
        }
    };

    auto& wr = registry_.world;
    draw_noise_group("terrain", "Terrain Noise", wr.terrain, 0.001f, 0.08f, true);
    draw_noise_group("climate", "Climate Noise", wr.climate, 0.0001f, 0.02f, true);
    draw_noise_group("mountain", "Mountain Noise", wr.mountain, 0.0005f, 0.05f, false);
    draw_noise_group("dune", "Dune Noise", wr.dune, 0.001f, 0.08f, false);
    draw_noise_group("ocean", "Ocean Noise", wr.ocean, 0.0001f, 0.02f, false);
    draw_noise_group("river", "River Noise", wr.river, 0.0005f, 0.05f, false);
}

// ============================================================
// SEARCHABLE & FILTERABLE POPUPS (Biome Picker + Block Picker)
// ============================================================

void BiomeEditorApp::draw_popup(const UIInput& input, float sw, float sh) {
    if (popup_kind_ == PopupKind::NONE) return;

    R().draw_rect(0.0f, 0.0f, sw, sh, {0.0f, 0.0f, 0.0f, 0.56f});

    const float pw = (popup_kind_ == PopupKind::BLOCK_PICKER) ? 560.0f : 460.0f;
    const float ph = std::min(sh - 80.0f, 640.0f);
    const float px = (sw - pw) * 0.5f;
    const float py = (sh - ph) * 0.5f;
    Rect box{px, py, pw, ph};

    if ((input.lmb_clicked && !box.contains(input.mx, input.my)) || input.key_escape) {
        popup_kind_ = PopupKind::NONE;
        return;
    }

    R().draw_rect(px, py, pw, ph, {0.08f, 0.10f, 0.15f, 0.98f});
    R().draw_rect_outline(px, py, pw, ph, 2.0f, {0.40f, 0.64f, 0.94f, 0.98f});

    // Header
    std::string title;
    if (popup_kind_ == PopupKind::BIOME_LIST) {
        if (biome_pick_target_ == BiomePickTarget::TRANSITION_A) title = "Pick Transition Biome A (Left)";
        else if (biome_pick_target_ == BiomePickTarget::TRANSITION_B) title = "Pick Transition Biome B (Right)";
        else title = "Select Biome (" + std::to_string(registry_.biomes.size()) + ")";
    } else {
        title = block_picker_title_;
    }

    R().draw_rect(px, py, pw, 36.0f, {0.12f, 0.17f, 0.26f, 0.98f});
    R().draw_text(px + 12.0f, py + 9.0f, title, {0.95f, 0.97f, 1.0f, 1.0f}, 0.82f);

    Rect close_r{px + pw - 34.0f, py + 6.0f, 26.0f, 24.0f};
    bool close_h = close_r.contains(input.mx, input.my);
    R().draw_rect(close_r.x, close_r.y, close_r.w, close_r.h,
                        close_h ? vox::Vec4(0.74f, 0.24f, 0.24f, 0.95f) : vox::Vec4(0.22f, 0.26f, 0.34f, 0.95f));
    R().draw_text(close_r.x + 8.0f, close_r.y + 4.0f, "X", {1, 1, 1, 1}, 0.74f);
    if (close_h && input.lmb_clicked) {
        popup_kind_ = PopupKind::NONE;
        return;
    }

    // Live search bar for BOTH Biome List and Block Picker!
    float list_top = py + 44.0f;
    {
        for (char c : input.typed_text) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ' ') {
                if (popup_filter_.size() < 28) popup_filter_.push_back(c);
                popup_scroll_ = 0.0f;
            }
        }
        if (input.key_backspace && !popup_filter_.empty()) {
            popup_filter_.pop_back();
            popup_scroll_ = 0.0f;
        }
        Rect fbox{px + 12.0f, list_top, pw - 24.0f, 28.0f};
        R().draw_rect(fbox.x, fbox.y, fbox.w, fbox.h, {0.05f, 0.07f, 0.11f, 0.98f});
        R().draw_rect_outline(fbox.x, fbox.y, fbox.w, fbox.h, 1.0f, {0.36f, 0.56f, 0.84f, 0.95f});
        const char* placeholder = (popup_kind_ == PopupKind::BIOME_LIST)
                                      ? "Type to search biomes..."
                                      : "Type to filter blocks...";
        std::string shown = popup_filter_.empty() ? placeholder : (popup_filter_ + "|");
        vox::Vec4 col = popup_filter_.empty() ? vox::Vec4(0.52f, 0.60f, 0.70f, 1.0f) : vox::Vec4(0.95f, 0.97f, 1.0f, 1.0f);
        R().draw_text(fbox.x + 8.0f, fbox.y + 5.0f, shown, col, 0.74f);
        list_top += 34.0f;
    }

    // Category filter chips for Biome List
    if (popup_kind_ == PopupKind::BIOME_LIST) {
        static const char* CHIPS[5] = {"All", "Land", "Ocean", "River", "Beach"};
        const float gap = 4.0f;
        const float cw = (pw - 24.0f - gap * 4.0f) / 5.0f;
        for (int i = 0; i < 5; ++i) {
            const int val = i - 1;
            Rect cr{px + 12.0f + float(i) * (cw + gap), list_top, cw, 22.0f};
            const bool act = (biome_kind_filter_ == val);
            const bool hov = cr.contains(input.mx, input.my);
            R().draw_rect(cr.x, cr.y, cr.w, cr.h,
                                act ? vox::Vec4(0.20f, 0.54f, 0.86f, 0.96f)
                                    : (hov ? vox::Vec4(0.18f, 0.24f, 0.34f, 0.95f)
                                           : vox::Vec4(0.11f, 0.14f, 0.20f, 0.92f)));
            R().draw_rect_outline(cr.x, cr.y, cr.w, cr.h, 1.0f,
                                        (act || hov) ? vox::Vec4(0.56f, 0.80f, 1.0f, 0.95f)
                                                     : vox::Vec4(0.24f, 0.30f, 0.40f, 0.85f));
            const float tw = R().measure_text(CHIPS[i], 0.66f);
            R().draw_text(cr.x + (cr.w - tw) * 0.5f, cr.y + 4.0f, CHIPS[i], {0.94f, 0.97f, 1.0f, 1.0f}, 0.66f);
            if (hov && input.lmb_clicked) {
                biome_kind_filter_ = val;
                popup_scroll_ = 0.0f;
            }
        }
        list_top += 28.0f;
    }

    Rect list_view{px + 10.0f, list_top, pw - 20.0f, py + ph - list_top - 10.0f};
    if (list_view.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) {
        popup_scroll_ -= input.scroll_y * 36.0f;
    }

    R().push_ui_clip(list_view.x, list_view.y, list_view.w, list_view.h);

    float content_h = 0.0f;
    const std::string filt = to_lower_ascii(popup_filter_);

    if (popup_kind_ == PopupKind::BIOME_LIST) {
        std::vector<size_t> filtered;
        for (size_t i = 0; i < registry_.biomes.size(); ++i) {
            const auto& b = registry_.biomes[i];
            if (biome_kind_filter_ >= 0 && int(b.kind) != biome_kind_filter_) continue;
            if (!filt.empty() && to_lower_ascii(b.name).find(filt) == std::string::npos &&
                std::to_string(b.id).find(filt) == std::string::npos) {
                continue;
            }
            filtered.push_back(i);
        }

        const float row_h = 36.0f;
        const float gap = 4.0f;
        content_h = float(filtered.size()) * (row_h + gap);
        popup_scroll_ = std::clamp(popup_scroll_, 0.0f, std::max(0.0f, content_h - list_view.h));

        for (size_t fi = 0; fi < filtered.size(); ++fi) {
            const size_t i = filtered[fi];
            const auto& b = registry_.biomes[i];
            const float ry = list_view.y + float(fi) * (row_h + gap) - popup_scroll_;
            if (ry + row_h < list_view.y || ry > list_view.y + list_view.h) continue;

            Rect rr{list_view.x, ry, list_view.w - 14.0f, row_h};
            const bool sel = (biome_pick_target_ == BiomePickTarget::MAIN && i == selected_biome_idx_) ||
                             (biome_pick_target_ == BiomePickTarget::TRANSITION_A && b.id == transition_a_id_) ||
                             (biome_pick_target_ == BiomePickTarget::TRANSITION_B && b.id == transition_b_id_);
            const bool hov = list_view.contains(input.mx, input.my) && rr.contains(input.mx, input.my);
            R().draw_rect(rr.x, rr.y, rr.w, rr.h,
                                sel ? vox::Vec4(0.19f, 0.44f, 0.74f, 0.96f)
                                    : (hov ? vox::Vec4(0.17f, 0.23f, 0.33f, 0.96f)
                                           : vox::Vec4(0.11f, 0.14f, 0.20f, 0.94f)));
            R().draw_rect_outline(rr.x, rr.y, rr.w, rr.h, 1.0f,
                                        (sel || hov) ? vox::Vec4(0.58f, 0.80f, 1.0f, 0.96f)
                                                     : vox::Vec4(0.24f, 0.30f, 0.40f, 0.85f));
            R().draw_block_icon(rr.x + 6.0f, rr.y + 6.0f, 24.0f, b.surface);
            std::string label = "[" + std::to_string(b.id) + "] " + b.name;
            R().draw_text(rr.x + 38.0f, rr.y + 5.0f, label, {0.95f, 0.97f, 1.0f, 1.0f}, 0.74f);

            // Micro climate bar underneath biome name
            const float bar_x = rr.x + 38.0f;
            const float bar_y = rr.y + 24.0f;
            const float bar_w = 110.0f;
            R().draw_rect(bar_x, bar_y, bar_w, 5.0f, {0.06f, 0.08f, 0.12f, 0.95f});
            vox::Vec4 sw_col = ImmediateUI::block_swatch_color(b.surface);
            R().draw_rect(bar_x + b.climate_min * bar_w, bar_y,
                                std::max(3.0f, (b.climate_max - b.climate_min) * bar_w), 5.0f, sw_col);

            char meta[64];
            std::snprintf(meta, sizeof(meta), "%s | %.2f..%.2f%s",
                          kind_label(b.kind), b.climate_min, b.climate_max,
                          b.rarity > 1 ? (" | r=" + std::to_string(b.rarity)).c_str() : "");
            float mw = R().measure_text(meta, 0.64f);
            R().draw_text(rr.x + rr.w - mw - 8.0f, rr.y + 10.0f, meta, {0.72f, 0.80f, 0.90f, 1.0f}, 0.64f);

            if (hov && input.lmb_clicked) {
                if (biome_pick_target_ == BiomePickTarget::MAIN) {
                    select_biome(i);
                } else if (biome_pick_target_ == BiomePickTarget::TRANSITION_A) {
                    if (b.id == transition_b_id_) transition_b_id_ = transition_a_id_;
                    transition_a_id_ = b.id;
                    visited_transition_spots_.clear();
                    if (active_tab_ == EditorTab::TRANSITIONS || transition_world_spot_active_ ||
                        preview_mode_ == PreviewMode::TRANSITION_LAB) {
                        enter_transition_preview(false);
                    }
                } else if (biome_pick_target_ == BiomePickTarget::TRANSITION_B) {
                    if (b.id == transition_a_id_) transition_a_id_ = transition_b_id_;
                    transition_b_id_ = b.id;
                    visited_transition_spots_.clear();
                    if (active_tab_ == EditorTab::TRANSITIONS || transition_world_spot_active_ ||
                        preview_mode_ == PreviewMode::TRANSITION_LAB) {
                        enter_transition_preview(false);
                    }
                }
                popup_kind_ = PopupKind::NONE;
                break;
            }
        }
    } else if (popup_kind_ == PopupKind::BLOCK_PICKER) {
        std::vector<uint16_t> filtered;
        filtered.reserve(available_block_ids_.size());
        for (uint16_t id : available_block_ids_) {
            const auto& def = block_reg_->get(id);
            if (filt.empty() ||
                to_lower_ascii(def.name).find(filt) != std::string::npos ||
                to_lower_ascii(def.display_name).find(filt) != std::string::npos) {
                filtered.push_back(id);
            }
        }

        const int cols = 2;
        const float gap = 5.0f;
        const float cell_w = (list_view.w - 14.0f - gap * float(cols - 1)) / float(cols);
        const float cell_h = 32.0f;
        const int rows = int((filtered.size() + cols - 1) / cols);
        content_h = float(rows) * (cell_h + gap);
        popup_scroll_ = std::clamp(popup_scroll_, 0.0f, std::max(0.0f, content_h - list_view.h));

        for (size_t i = 0; i < filtered.size(); ++i) {
            const int r = int(i) / cols;
            const int c = int(i) % cols;
            const float cx = list_view.x + float(c) * (cell_w + gap);
            const float cy = list_view.y + float(r) * (cell_h + gap) - popup_scroll_;
            if (cy + cell_h < list_view.y || cy > list_view.y + list_view.h) continue;

            Rect cr{cx, cy, cell_w, cell_h};
            const bool hov = list_view.contains(input.mx, input.my) && cr.contains(input.mx, input.my);
            R().draw_rect(cr.x, cr.y, cr.w, cr.h,
                                hov ? vox::Vec4(0.20f, 0.34f, 0.54f, 0.96f) : vox::Vec4(0.11f, 0.14f, 0.20f, 0.94f));
            R().draw_rect_outline(cr.x, cr.y, cr.w, cr.h, 1.0f,
                                        hov ? vox::Vec4(0.62f, 0.82f, 1.0f, 0.96f) : vox::Vec4(0.24f, 0.30f, 0.40f, 0.85f));
            const uint16_t id = filtered[i];
            const auto& def = block_reg_->get(id);
            R().draw_block_icon(cr.x + 5.0f, cr.y + 4.0f, 24.0f, id);
            R().draw_text(cr.x + 34.0f, cr.y + 7.0f, def.name, {0.95f, 0.97f, 1.0f, 1.0f}, 0.72f);

            if (hov && input.lmb_clicked) {
                auto cb = block_picker_on_select_;
                popup_kind_ = PopupKind::NONE;
                if (cb) cb(id);
                break;
            }
        }
    }

    R().pop_ui_clip();

    const float max_s = std::max(0.0f, content_h - list_view.h);
    if (max_s > 1.0f) {
        const float bx = list_view.x + list_view.w - 8.0f;
        const float ratio = std::clamp(list_view.h / content_h, 0.08f, 1.0f);
        const float th = std::max(24.0f, list_view.h * ratio);
        const float ty = list_view.y + (popup_scroll_ / max_s) * (list_view.h - th);
        R().draw_rect(bx, list_view.y, 6.0f, list_view.h, {0.06f, 0.08f, 0.12f, 0.9f});
        R().draw_rect(bx, ty, 6.0f, th, {0.36f, 0.56f, 0.86f, 0.95f});
    }
}

// ============================================================
// FLOATING 3D VIEWPORT HUD & LIVE TRANSITION TELEMETRY
// ============================================================

void BiomeEditorApp::draw_hud(float sw, float sh, float fps, const UIInput& input) {
    const float hud_w = 360.0f;
    const float hud_x = sw - hud_w - 14.0f;
    float hud_y = dock_y_ + 14.0f;

    // Quick floating viewport toolbar
    {
        const float gap = 4.0f;
        const float bw = (hud_w - gap * 5.0f) / 6.0f;
        float bx = hud_x;
        if (ui_.button(show_panel_ ? "Hide UI" : "Show UI", {bx, hud_y, bw, 24.0f}, !show_panel_,
                       {0.22f, 0.48f, 0.78f, 0.92f}, 0.62f)) {
            show_panel_ = !show_panel_;
        }
        bx += bw + gap;
        if (ui_.button("Top", {bx, hud_y, bw, 24.0f}, false, {0.22f, 0.48f, 0.78f, 0.92f}, 0.64f)) {
            reset_camera_to_slice(false);
        }
        bx += bw + gap;
        if (ui_.button("Cave", {bx, hud_y, bw, 24.0f}, false, {0.28f, 0.42f, 0.70f, 0.92f}, 0.64f)) {
            reset_camera_to_slice(true);
        }
        bx += bw + gap;
        if (ui_.button("Wire", {bx, hud_y, bw, 24.0f}, wireframe_, {0.22f, 0.56f, 0.78f, 0.92f}, 0.64f)) {
            wireframe_ = !wireframe_;
        }
        bx += bw + gap;
        if (ui_.button("Grid", {bx, hud_y, bw, 24.0f}, chunk_borders_, {0.22f, 0.56f, 0.78f, 0.92f}, 0.64f)) {
            chunk_borders_ = !chunk_borders_;
        }
        bx += bw + gap;
        if (ui_.button("Shadow", {bx, hud_y, bw, 24.0f}, shadows_enabled_, {0.22f, 0.56f, 0.78f, 0.92f}, 0.62f)) {
            shadows_enabled_ = !shadows_enabled_;
        }
        hud_y += 30.0f;
    }

    // Live Telemetry Card
    const int32_t sample_x = int32_t(std::floor(cam_pos_.x));
    const int32_t sample_z = int32_t(std::floor(cam_pos_.z));
    const vox::ColumnGenerationData col = world_->sample_column(sample_x, sample_z);
    const std::string col_biome = col.definition ? col.definition->name : "unknown";
    const bool has_transition_here = (col.transition_other_biome_id != 0xffff && col.transition_edge_prox > 0.01f);
    const bool loading = world_->is_initial_loading();
    const float progress = world_->initial_loading_progress();

    const float card_h = 114.0f + (has_transition_here ? 20.0f : 0.0f) + (loading ? 22.0f : 0.0f);
    R().draw_rect(hud_x, hud_y, hud_w, card_h, {0.06f, 0.08f, 0.12f, 0.84f});
    R().draw_rect_outline(hud_x, hud_y, hud_w, card_h, 1.0f, {0.26f, 0.34f, 0.46f, 0.88f});

    float ty = hud_y + 8.0f;
    std::string mode_str;
    vox::Vec4 mode_col{0.58f, 0.86f, 1.0f, 1.0f};
    if (preview_mode_ == PreviewMode::BIOME_FOCUS) {
        mode_str = "FOCUS (SOLO): " + registry_.biomes[selected_biome_idx_].name;
    } else if (preview_mode_ == PreviewMode::TRANSITION_LAB) {
        const auto* ba = registry_.find_biome_by_id(transition_a_id_);
        const auto* bb = registry_.find_biome_by_id(transition_b_id_);
        mode_str = "LAB: " + (ba ? ba->name : "?") + " <-> " + (bb ? bb->name : "?");
        mode_col = {0.78f, 0.72f, 1.0f, 1.0f};
    } else if (transition_world_spot_active_) {
        const auto* ba = registry_.find_biome_by_id(transition_a_id_);
        const auto* bb = registry_.find_biome_by_id(transition_b_id_);
        mode_str = "BORDER: " + (ba ? ba->name : "?") + " <-> " + (bb ? bb->name : "?");
        mode_col = {0.42f, 0.96f, 0.72f, 1.0f};
    } else {
        mode_str = "FULL WORLD (REAL)";
        mode_col = {0.56f, 0.94f, 0.72f, 1.0f};
    }
    R().draw_text(hud_x + 10.0f, ty, mode_str, mode_col, 0.74f);
    char fps_buf[32];
    std::snprintf(fps_buf, sizeof(fps_buf), "%.0f FPS", fps);
    float fw = R().measure_text(fps_buf, 0.70f);
    R().draw_text(hud_x + hud_w - fw - 10.0f, ty, fps_buf, {0.72f, 0.92f, 0.72f, 1.0f}, 0.70f);
    ty += 21.0f;

    char line1[128];
    std::snprintf(line1, sizeof(line1), "Cam: (%.0f, %.0f, %.0f) | Surf Y: %d | Seed: %d",
                  cam_pos_.x, cam_pos_.y, cam_pos_.z, col.surface_height, seed_);
    R().draw_text(hud_x + 10.0f, ty, line1, {0.86f, 0.91f, 0.98f, 1.0f}, 0.68f);
    ty += 19.0f;

    char line2[160];
    std::snprintf(line2, sizeof(line2), "Biome: %s | Clim %.2f | Ocn %.2f",
                  col_biome.c_str(), col.climate_weight, col.ocean_weight);
    R().draw_text(hud_x + 10.0f, ty, line2, {0.80f, 0.94f, 0.84f, 1.0f}, 0.68f);
    ty += 19.0f;

    if (has_transition_here) {
        const auto* other = registry_.find_biome_by_id(col.transition_other_biome_id);
        char line_tr[160];
        std::snprintf(line_tr, sizeof(line_tr), "Seam: <-> %s | Blend %.0f%% | %s",
                      other ? other->name.c_str() : "?",
                      col.transition_blend * 100.0f,
                      col.transition_rule_active ? "Custom Rule" : "Default");
        R().draw_text(hud_x + 10.0f, ty, line_tr,
                            col.transition_rule_active ? vox::Vec4(0.96f, 0.84f, 0.44f, 1.0f)
                                                       : vox::Vec4(0.72f, 0.80f, 0.92f, 1.0f), 0.66f);
        ty += 19.0f;
    }

    R().draw_text(hud_x + 10.0f, ty + 2.0f, "RMB+WASD Fly | Q/E Down/Up | Shift Fast | R Reset Cam",
                        {0.58f, 0.66f, 0.76f, 1.0f}, 0.60f);

    if (loading) {
        ty += 22.0f;
        const float bar_w = hud_w - 20.0f;
        R().draw_rect(hud_x + 10.0f, ty, bar_w, 10.0f, {0.10f, 0.13f, 0.18f, 0.95f});
        R().draw_rect(hud_x + 10.0f, ty, bar_w * progress, 10.0f, {0.24f, 0.62f, 0.92f, 0.96f});
        R().draw_rect_outline(hud_x + 10.0f, ty, bar_w, 10.0f, 1.0f, {0.42f, 0.62f, 0.86f, 0.90f});
    }

    // Toast notification at bottom-right
    if (toast_timer_ > 0.0f && !toast_msg_.empty()) {
        const float alpha = std::clamp(toast_timer_, 0.0f, 1.0f);
        const float tw = R().measure_text(toast_msg_, 0.74f) + 28.0f;
        const float th = 30.0f;
        const float tx = sw - tw - 18.0f;
        const float ty2 = sh - th - 18.0f;
        vox::Vec4 bg = toast_color_;
        bg.w *= alpha;
        R().draw_rect(tx, ty2, tw, th, bg);
        R().draw_rect_outline(tx, ty2, tw, th, 1.0f, {0.9f, 0.96f, 1.0f, 0.85f * alpha});
        R().draw_text(tx + 14.0f, ty2 + 6.0f, toast_msg_, {1.0f, 1.0f, 1.0f, alpha}, 0.74f);
    }

    (void)input;
}

// ============================================================
// MAIN DOCK PANEL LAYOUT
// ============================================================

void BiomeEditorApp::draw_ui(float dt, float fps, const UIInput& input, bool manage_ui_frame) {
    if (toast_timer_ > 0.0f) toast_timer_ = std::max(0.0f, toast_timer_ - dt);

    const float sw = float(R().screen_width());
    const float sh = float(R().screen_height());

    if (manage_ui_frame) {
        R().begin_ui();
    }
    const bool has_popup = (popup_kind_ != PopupKind::NONE);
    ui_.begin_frame(R(), input, has_popup);

    // If a slider drag just finished after modifying values, commit its pre-drag snapshot once
    if (ui_.slider_just_released() && slider_snapshot_armed_) {
        slider_snapshot_armed_ = false;
    }

    if (show_panel_) {
        const float panel_w = std::min(480.0f, std::max(320.0f, (sw - dock_x_) * 0.46f));
        const float pad = 11.0f;
        const float inner_w = panel_w - pad * 2.0f;
        const float footer_h = 26.0f;

        // Left studio dock background
        R().draw_rect(dock_x_, dock_y_, panel_w, sh - dock_y_, {0.065f, 0.082f, 0.118f, 0.94f});
        R().draw_rect(dock_x_ + panel_w - 1.0f, dock_y_, 2.0f, sh - dock_y_, {0.24f, 0.34f, 0.48f, 0.92f});

        float y = dock_y_ + 10.0f;
        const float x = dock_x_ + pad;

        // Row 1: Title + Undo/Redo + Save/Reload
        {
            const std::string header = unsaved_changes_ ? "BIOME STUDIO *" : "BIOME STUDIO";
            R().draw_text(x, y + 3.0f, header,
                                unsaved_changes_ ? vox::Vec4(1.0f, 0.84f, 0.42f, 1.0f)
                                                 : vox::Vec4(0.88f, 0.95f, 1.0f, 1.0f), 0.88f);

            const float gap = 4.0f;
            const float u_w = 46.0f;
            const float s_w = 56.0f;
            const float r_w = 58.0f;
            const float total_btns = u_w * 2.0f + s_w + r_w + gap * 3.0f;
            float bx = x + inner_w - total_btns;

            if (ui_.button("Undo", {bx, y, u_w, 24.0f}, false,
                           undo_stack_.empty() ? vox::Vec4(0.16f, 0.19f, 0.25f, 0.90f) : vox::Vec4(0.24f, 0.44f, 0.72f, 0.95f),
                           0.66f, "Undo last change (Ctrl+Z) [" + std::to_string(undo_stack_.size()) + " steps]")) {
                undo();
            }
            bx += u_w + gap;
            if (ui_.button("Redo", {bx, y, u_w, 24.0f}, false,
                           redo_stack_.empty() ? vox::Vec4(0.16f, 0.19f, 0.25f, 0.90f) : vox::Vec4(0.24f, 0.44f, 0.72f, 0.95f),
                           0.66f, "Redo undone change (Ctrl+Y) [" + std::to_string(redo_stack_.size()) + " steps]")) {
                redo();
            }
            bx += u_w + gap;
            if (ui_.button("Save", {bx, y, s_w, 24.0f}, unsaved_changes_, {0.16f, 0.58f, 0.36f, 0.98f}, 0.68f,
                           "Save all biomes & transitions to biome_registry.json (Ctrl+S)")) {
                save_json_to_disk();
            }
            bx += s_w + gap;
            if (ui_.button("Reload", {bx, y, r_w, 24.0f}, false, {0.22f, 0.46f, 0.74f, 0.95f}, 0.66f,
                           "Reload biome_registry.json from disk, discarding unsaved edits")) {
                load_json_from_disk();
                show_toast("Reloaded biome_registry.json", {0.22f, 0.48f, 0.78f, 0.96f});
            }
            y += 30.0f;
        }

        // Row 2: Active Biome Selector + Quick CRUD (+ / Dup / Ren / Del)
        if (renaming_biome_) {
            for (char c : input.typed_text) {
                char out = (c == ' ') ? '_' : c;
                if ((out >= 'a' && out <= 'z') || (out >= 'A' && out <= 'Z') ||
                    (out >= '0' && out <= '9') || out == '_' || out == '-') {
                    if (rename_buffer_.size() < 40) rename_buffer_.push_back(out);
                }
            }
            if (input.key_backspace && !rename_buffer_.empty()) rename_buffer_.pop_back();
            if (input.key_enter) commit_rename_biome();
            else if (input.key_escape) renaming_biome_ = false;
        }
        if (renaming_biome_) {
            const float ok_w = 46.0f;
            const float cancel_w = 28.0f;
            Rect box_r{x, y, inner_w - ok_w - cancel_w - 8.0f, 28.0f};
            R().draw_rect(box_r.x, box_r.y, box_r.w, box_r.h, {0.12f, 0.19f, 0.30f, 0.98f});
            R().draw_rect_outline(box_r.x, box_r.y, box_r.w, box_r.h, 1.5f, {0.48f, 0.78f, 1.0f, 1.0f});
            R().draw_text(box_r.x + 8.0f, box_r.y + 5.0f, rename_buffer_ + "|", {0.98f, 0.99f, 1.0f, 1.0f}, 0.76f);
            if (ui_.button("OK", {box_r.x + box_r.w + 4.0f, y, ok_w, 28.0f}, true, {0.18f, 0.58f, 0.36f, 0.96f}, 0.72f)) {
                commit_rename_biome();
            }
            if (ui_.button("X", {box_r.x + box_r.w + ok_w + 8.0f, y, cancel_w, 28.0f}, false, {0.68f, 0.24f, 0.24f, 0.96f}, 0.72f)) {
                renaming_biome_ = false;
            }
            y += 33.0f;
        } else {
            const auto& cur_b = registry_.biomes[selected_biome_idx_];
            const float nav_w = 24.0f;
            const float crud_w = 28.0f;
            const float gap = 3.0f;
            const float drop_w = inner_w - (nav_w * 2.0f + crud_w * 4.0f + gap * 6.0f);
            float cx = x;

            if (ui_.button("<", {cx, y, nav_w, 28.0f}, false, {0.22f, 0.48f, 0.78f, 0.95f}, 0.74f, "Previous biome")) {
                select_biome((selected_biome_idx_ + registry_.biomes.size() - 1) % registry_.biomes.size());
            }
            cx += nav_w + gap;

            Rect drop_r{cx, y, drop_w, 28.0f};
            const bool dhov = ui_.is_hovered(drop_r);
            ui_.register_hint(drop_r, "Click to open searchable biome picker");
            R().draw_rect(drop_r.x, drop_r.y, drop_r.w, drop_r.h,
                                dhov ? vox::Vec4(0.17f, 0.26f, 0.40f, 0.98f) : vox::Vec4(0.11f, 0.16f, 0.24f, 0.96f));
            R().draw_rect_outline(drop_r.x, drop_r.y, drop_r.w, drop_r.h, 1.0f,
                                        dhov ? vox::Vec4(0.58f, 0.82f, 1.0f, 0.98f) : vox::Vec4(0.28f, 0.40f, 0.58f, 0.94f));
            R().draw_block_icon(drop_r.x + 5.0f, drop_r.y + 4.0f, 20.0f, cur_b.surface);
            std::string btitle = cur_b.name + " [" + std::to_string(cur_b.id) + "]";
            R().draw_text(drop_r.x + 30.0f, drop_r.y + 6.0f, btitle, {0.95f, 0.98f, 1.0f, 1.0f}, 0.74f);
            R().draw_text(drop_r.x + drop_r.w - 14.0f, drop_r.y + 6.0f, "v", {0.72f, 0.84f, 0.98f, 1.0f}, 0.68f);
            if (dhov && input.lmb_clicked) {
                open_biome_picker(BiomePickTarget::MAIN);
            }
            cx += drop_w + gap;

            if (ui_.button(">", {cx, y, nav_w, 28.0f}, false, {0.22f, 0.48f, 0.78f, 0.95f}, 0.74f, "Next biome")) {
                select_biome((selected_biome_idx_ + 1) % registry_.biomes.size());
            }
            cx += nav_w + gap;

            if (ui_.button("+", {cx, y, crud_w, 28.0f}, false, {0.16f, 0.56f, 0.36f, 0.96f}, 0.78f, "Create new biome")) {
                add_new_biome();
            }
            cx += crud_w + gap;
            if (ui_.button("Dup", {cx, y, crud_w, 28.0f}, false, {0.22f, 0.46f, 0.74f, 0.96f}, 0.60f, "Duplicate selected biome")) {
                duplicate_selected_biome();
            }
            cx += crud_w + gap;
            if (ui_.button("Ren", {cx, y, crud_w, 28.0f}, false, {0.66f, 0.48f, 0.18f, 0.96f}, 0.60f, "Rename selected biome (F3)")) {
                begin_rename_biome();
            }
            cx += crud_w + gap;
            if (ui_.button("Del", {cx, y, crud_w, 28.0f}, false, {0.68f, 0.22f, 0.22f, 0.96f}, 0.60f, "Delete selected biome")) {
                remove_selected_biome();
            }
            y += 33.0f;
        }

        // Row 3: 3-Way Preview Mode Switcher + Contextual Find Button
        {
            const float gap = 4.0f;
            const float find_w = 72.0f;
            const float mode_w = (inner_w - find_w - gap * 3.0f) / 3.0f;
            if (ui_.button("Focus", {x, y, mode_w, 24.0f}, preview_mode_ == PreviewMode::BIOME_FOCUS,
                           {0.20f, 0.54f, 0.88f, 0.98f}, 0.68f,
                           "Isolated solo 3D preview of the currently selected biome")) {
                if (preview_mode_ != PreviewMode::BIOME_FOCUS) {
                    enter_solo_biome_preview();
                }
            }
            const bool in_transition_view = (preview_mode_ == PreviewMode::TRANSITION_LAB || transition_world_spot_active_);
            if (ui_.button("Transition", {x + (mode_w + gap), y, mode_w, 24.0f}, in_transition_view,
                           {0.46f, 0.34f, 0.82f, 0.98f}, 0.68f,
                           "Locates and renders a real world transition between Biome A and Biome B (or 3D Lab fallback)")) {
                enter_transition_preview(in_transition_view && transition_world_spot_active_);
            }
            const bool in_plain_world = (preview_mode_ == PreviewMode::FULL_WORLD && !transition_world_spot_active_);
            if (ui_.button("World", {x + (mode_w + gap) * 2.0f, y, mode_w, 24.0f}, in_plain_world,
                           {0.18f, 0.56f, 0.44f, 0.98f}, 0.68f,
                           "Full real world generation using all biomes and transitions")) {
                if (!in_plain_world) {
                    transition_world_spot_active_ = false;
                    preview_mode_ = PreviewMode::FULL_WORLD;
                    schedule_rebuild(true);
                }
            }
            if (ui_.button("Locate", {x + inner_w - find_w, y, find_w, 24.0f}, false,
                           {0.24f, 0.52f, 0.46f, 0.96f}, 0.68f,
                           "Uses BiomeLocator to find the selected biome (or next transition border) in Full World")) {
                if (active_tab_ == EditorTab::TRANSITIONS) {
                    enter_transition_preview(transition_world_spot_active_);
                } else {
                    int32_t fx = pos_x_, fz = pos_z_;
                    if (locate_selected_biome_in_world(fx, fz)) {
                        pos_x_ = fx;
                        pos_z_ = fz;
                        transition_world_spot_active_ = false;
                        preview_mode_ = PreviewMode::FULL_WORLD;
                        rebuild_preview_world();
                        reset_camera_to_slice(false);
                        show_toast("Located '" + registry_.biomes[selected_biome_idx_].name +
                                   "' at (" + std::to_string(pos_x_) + ", " + std::to_string(pos_z_) + ")");
                    } else {
                        show_toast("Not found within search radius (try Focus)", {0.72f, 0.42f, 0.16f, 0.96f});
                    }
                }
            }
            y += 29.0f;
        }

        // Row 4: Compact Collapsible Viewport & Seed Strip (saves vertical space!)
        {
            char vsum[96];
            std::snprintf(vsum, sizeof(vsum), "Seed %d | (%d, %d) | Rad %d | %dh%s",
                          seed_, pos_x_, pos_z_, chunk_radius_, int(std::lround(time_of_day_)),
                          follow_camera_chunks_ ? " | Follow" : "");
            Rect bar{x, y, inner_w, 22.0f};
            const bool bhov = ui_.is_hovered(bar);
            ui_.register_hint(bar, "Click to expand/collapse Seed, Coordinates, Render Radius & Time controls");
            R().draw_rect(bar.x, bar.y, bar.w, bar.h, bhov ? vox::Vec4(0.15f, 0.20f, 0.28f, 0.95f) : vox::Vec4(0.09f, 0.12f, 0.17f, 0.94f));
            R().draw_rect_outline(bar.x, bar.y, bar.w, bar.h, 1.0f, bhov ? vox::Vec4(0.46f, 0.70f, 0.96f, 0.95f) : vox::Vec4(0.20f, 0.26f, 0.36f, 0.88f));
            R().draw_text(bar.x + 8.0f, bar.y + 4.0f, show_viewport_controls_ ? "v Viewport" : "> Viewport", {0.58f, 0.80f, 1.0f, 1.0f}, 0.64f);
            const float sw_txt = R().measure_text(vsum, 0.62f);
            R().draw_text(bar.x + bar.w - sw_txt - 8.0f, bar.y + 4.0f, vsum, {0.74f, 0.80f, 0.88f, 1.0f}, 0.62f);
            if (bhov && input.lmb_clicked) {
                show_viewport_controls_ = !show_viewport_controls_;
            }
            y += 26.0f;

            if (show_viewport_controls_) {
                const float rnd_w = 46.0f;
                bool seed_changed = false;
                if (ui_.int_field("global_seed", "Seed", seed_, 1, -2000000000, 2000000000,
                                  {x, y, inner_w - rnd_w - 5.0f, 23.0f})) {
                    seed_changed = true;
                }
                if (ui_.button("Rnd", {x + inner_w - rnd_w, y, rnd_w, 23.0f}, false, {0.26f, 0.46f, 0.76f, 0.95f}, 0.66f)) {
                    static std::mt19937 rng{std::random_device{}()};
                    seed_ = int32_t(rng() % 9999999);
                    seed_changed = true;
                }
                if (seed_changed) {
                    visited_transition_spots_.clear();
                    if (active_tab_ == EditorTab::TRANSITIONS && transition_world_spot_active_) {
                        enter_transition_preview(false);
                    } else {
                        schedule_rebuild(true);
                    }
                }
                y += 27.0f;

                const float zero_w = 46.0f;
                const float coord_w = (inner_w - zero_w - 10.0f) * 0.5f;
                bool pos_changed = false;
                if (ui_.int_field("pos_x", "X", pos_x_, 16, -1000000, 1000000, {x, y, coord_w, 23.0f})) pos_changed = true;
                if (ui_.int_field("pos_z", "Z", pos_z_, 16, -1000000, 1000000, {x + coord_w + 5.0f, y, coord_w, 23.0f})) pos_changed = true;
                if (ui_.button("0,0", {x + inner_w - zero_w, y, zero_w, 23.0f}, false, {0.26f, 0.46f, 0.76f, 0.95f}, 0.66f)) {
                    pos_x_ = 0;
                    pos_z_ = 0;
                    pos_changed = true;
                }
                if (pos_changed) {
                    reset_camera_to_slice(false);
                    schedule_rebuild(true);
                }
                y += 27.0f;

                const float gap = 5.0f;
                const float third = (inner_w - gap * 2.0f) / 3.0f;
                int32_t r32 = chunk_radius_;
                if (ui_.int_field("slice_rad", "Rad", r32, 1, 2, 8, {x, y, third, 23.0f})) {
                    chunk_radius_ = int(r32);
                    world_->set_render_distance(chunk_radius_, vert_radius_);
                    schedule_rebuild(true);
                }
                int32_t hr = int32_t(std::lround(time_of_day_));
                if (ui_.int_field("day_hour", "Hr", hr, 1, 0, 23, {x + third + gap, y, third, 23.0f})) {
                    time_of_day_ = float(hr);
                    day_night_.set_hour(time_of_day_);
                }
                if (ui_.button(follow_camera_chunks_ ? "Follow:ON" : "Follow:OFF",
                               {x + (third + gap) * 2.0f, y, third, 23.0f},
                               follow_camera_chunks_, {0.20f, 0.56f, 0.40f, 0.95f}, 0.64f)) {
                    follow_camera_chunks_ = !follow_camera_chunks_;
                }
                y += 28.0f;
            }
        }

        // Row 5: Clean 7-Tab Navigation Bar (Biome & Transitions first!)
        {
            static const char* TAB_NAMES[size_t(EditorTab::COUNT)] = {
                "Biome", "Transitions", "Blocks", "Flora", "Caves", "World", "Noise"
            };
            const float gap = 3.0f;
            // Give "Transitions" slightly more width so it never cramps
            const float weights[size_t(EditorTab::COUNT)] = {1.0f, 1.55f, 1.0f, 0.9f, 0.95f, 0.95f, 0.95f};
            float wsum = 0.0f;
            for (float wt : weights) wsum += wt;
            const float avail = inner_w - gap * float(int(EditorTab::COUNT) - 1);
            float tx = x;
            for (int i = 0; i < int(EditorTab::COUNT); ++i) {
                const float tw = avail * (weights[i] / wsum);
                Rect tr{tx, y, tw, 26.0f};
                const vox::Vec4 accent = (i == int(EditorTab::TRANSITIONS))
                                             ? vox::Vec4(0.46f, 0.34f, 0.84f, 0.98f)
                                             : vox::Vec4(0.20f, 0.54f, 0.88f, 0.98f);
                if (ui_.button(TAB_NAMES[i], tr, int(active_tab_) == i, accent, 0.64f,
                               std::string("Switch to ") + TAB_NAMES[i] + " tab (Key " + std::to_string(i + 1) + ")")) {
                    set_active_tab(static_cast<EditorTab>(i));
                }
                tx += tw + gap;
            }
            y += 31.0f;
        }

        // Scrollable Tab Content Area
        Rect scroll_view{x, y, inner_w, std::max(60.0f, sh - y - footer_h - 10.0f)};
        float& cur_scroll = tab_scroll_[size_t(active_tab_)];
        if (!has_popup && scroll_view.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) {
            cur_scroll -= input.scroll_y * 38.0f;
        }

        R().draw_rect(scroll_view.x, scroll_view.y, scroll_view.w, scroll_view.h, {0.048f, 0.062f, 0.094f, 0.80f});
        R().draw_rect_outline(scroll_view.x, scroll_view.y, scroll_view.w, scroll_view.h, 1.0f, {0.19f, 0.25f, 0.35f, 0.88f});

        // Capture pre-frame state so continuous slider drags record a single clean undo step
        const UndoSnapshot pre_frame_snap = capture_snapshot();

        ui_.push_clip(scroll_view);
        const float content_x = scroll_view.x + 8.0f;
        const float content_w = scroll_view.w - 24.0f;
        float cy = scroll_view.y + 8.0f - cur_scroll;
        const float cy_start = cy;

        bool changed = false;
        auto& cur_biome = registry_.biomes[selected_biome_idx_];
        switch (active_tab_) {
            case EditorTab::BIOME:       draw_tab_biome(cur_biome, content_x, cy, content_w, changed); break;
            case EditorTab::TRANSITIONS: draw_tab_transitions(content_x, cy, content_w, changed); break;
            case EditorTab::MATERIALS:   draw_tab_materials(cur_biome, content_x, cy, content_w, changed); break;
            case EditorTab::FLORA:       draw_tab_flora(cur_biome, content_x, cy, content_w, changed); break;
            case EditorTab::CAVES:       draw_tab_caves(cur_biome, content_x, cy, content_w, changed); break;
            case EditorTab::WORLD:       draw_tab_world(content_x, cy, content_w, changed); break;
            case EditorTab::NOISES:      draw_tab_noises(content_x, cy, content_w, changed); break;
            default: break;
        }

        const float total_content_h = (cy - cy_start) + 22.0f;
        ui_.pop_clip();
        ui_.draw_scrollbar(scroll_view, total_content_h, cur_scroll);

        if (changed) {
            if (ui_.is_slider_active()) {
                if (!slider_snapshot_armed_) {
                    push_undo_snapshot(pre_frame_snap);
                    slider_snapshot_armed_ = true;
                }
            } else {
                // Only push if a discrete control changed without already pushing its own snapshot
                if (undo_stack_.empty() ||
                    undo_stack_.back().registry.to_json_string(block_reg_.get()) != pre_frame_snap.registry.to_json_string(block_reg_.get())) {
                    push_undo_snapshot(pre_frame_snap);
                }
            }
            unsaved_changes_ = true;
            schedule_rebuild(!ui_.is_slider_active());
        }

        // Contextual Help Footer Bar at bottom of panel
        const float fy = sh - footer_h - 4.0f;
        R().draw_rect(x, fy, inner_w, footer_h, {0.08f, 0.11f, 0.16f, 0.96f});
        R().draw_rect_outline(x, fy, inner_w, footer_h, 1.0f, {0.20f, 0.28f, 0.38f, 0.90f});
        const std::string& hint = ui_.hover_hint();
        if (!hint.empty()) {
            R().draw_text(x + 8.0f, fy + 6.0f, hint, {0.68f, 0.88f, 1.0f, 1.0f}, 0.60f);
        } else {
            R().draw_text(x + 8.0f, fy + 6.0f,
                                "Ctrl+Z Undo | Ctrl+S Save | Shift+Drag Fine | 1-7 Tabs | Tab Hide UI",
                                {0.54f, 0.62f, 0.72f, 1.0f}, 0.60f);
        }
    }

    draw_hud(sw, sh, fps, input);
    ui_.end_frame();

    if (has_popup) {
        draw_popup(input, sw, sh);
    }
}

// ============================================================
// MAIN LOOP
// ============================================================

int BiomeEditorApp::run(const std::string& json_override_path) {
    assets_dir_ = resolve_dir("assets", "data/block_registry.generated.json", GAME_ASSETS_DIR);
    shaders_dir_ = resolve_dir("shaders", "chunk.vert.spv", GAME_SHADERS_DIR);
    json_path_ = resolve_editable_json(json_override_path, assets_dir_, local_json_copy_path_);

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }

    block_reg_ = vox::BlockRegistry::load(assets_dir_);
    for (uint16_t id = 1; id < block_reg_->blocks.size(); ++id) {
        if (!block_reg_->blocks[id].name.empty()) {
            available_block_ids_.push_back(id);
        }
    }

    if (!renderer_.prepare_vulkan()) {
        std::cerr << "Vulkan initialization failed\n";
        SDL_Quit();
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow(
        "Biome Studio - Vulkan Voxel Engine",
        1600, 920,
        SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::cerr << "SDL_CreateWindow failed: " << SDL_GetError() << "\n";
        renderer_.shutdown();
        SDL_Quit();
        return 1;
    }

    if (!renderer_.init(window, assets_dir_, shaders_dir_, block_reg_, true)) {
        std::cerr << "Renderer init failed\n";
        renderer_.shutdown();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    SDL_StartTextInput(window);

    auto loaded_reg = vox::BiomeRegistry::load(json_path_);
    registry_ = *loaded_reg;
    registry_.sanitize();
    if (!registry_.transitions.empty()) {
        transition_a_id_ = registry_.transitions.front().biome_a;
        transition_b_id_ = registry_.transitions.front().biome_b;
    }
    ensure_valid_transition_pair();

    day_night_.set_hour(time_of_day_);
    world_ = std::make_unique<vox::WorldManager>(block_reg_, loaded_reg);
    world_->set_fluid_simulation_enabled(false);
    world_->set_render_distance(chunk_radius_, vert_radius_);

    rebuild_preview_world();
    reset_camera_to_slice(false);
    show_toast("Loaded " + std::to_string(registry_.biomes.size()) + " biomes & " +
               std::to_string(registry_.transitions.size()) + " transitions",
               {0.20f, 0.50f, 0.78f, 0.96f});

    bool running = true;
    UIInput input{};
    auto last_t = std::chrono::steady_clock::now();
    float fps_smooth = 60.0f;

    while (running) {
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::clamp(std::chrono::duration<float>(now - last_t).count(), 0.0005f, 0.1f);
        last_t = now;
        fps_smooth = fps_smooth * 0.92f + (1.0f / std::max(0.001f, dt)) * 0.08f;

        input.lmb_clicked = false;
        input.lmb_released = false;
        input.scroll_y = 0.0f;
        input.typed_text.clear();
        input.key_backspace = false;
        input.key_enter = false;
        input.key_escape = false;

        const bool* kstate = SDL_GetKeyboardState(nullptr);
        input.shift_down = (kstate[SDL_SCANCODE_LSHIFT] || kstate[SDL_SCANCODE_RSHIFT]);

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_RESIZED || ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                R().on_window_resized();
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                input.mx = ev.motion.x;
                input.my = ev.motion.y;
                if (rmb_looking_) {
                    cam_yaw_ += ev.motion.xrel * 0.0038f;
                    cam_pitch_ = std::clamp(cam_pitch_ - ev.motion.yrel * 0.0038f, -1.52f, 1.52f);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                input.mx = ev.button.x;
                input.my = ev.button.y;
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    input.lmb_down = true;
                    input.lmb_clicked = true;
                } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                    const float panel_w = show_panel_ ? std::min(480.0f, float(R().screen_width()) * 0.46f) : 0.0f;
                    if (popup_kind_ == PopupKind::NONE && ev.button.x >= panel_w) {
                        rmb_looking_ = true;
                        SDL_SetWindowRelativeMouseMode(window, true);
                    }
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                input.mx = ev.button.x;
                input.my = ev.button.y;
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    input.lmb_down = false;
                    input.lmb_released = true;
                } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                    if (rmb_looking_) {
                        rmb_looking_ = false;
                        SDL_SetWindowRelativeMouseMode(window, false);
                    }
                }
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                input.scroll_y += ev.wheel.y;
                const float panel_w = show_panel_ ? std::min(480.0f, float(R().screen_width()) * 0.46f) : 0.0f;
                if (popup_kind_ == PopupKind::NONE && input.mx >= panel_w) {
                    vox::Vec3 fwd{
                        std::cos(cam_pitch_) * std::cos(cam_yaw_),
                        std::sin(cam_pitch_),
                        std::cos(cam_pitch_) * std::sin(cam_yaw_)
                    };
                    cam_pos_ += fwd * (ev.wheel.y * 6.0f);
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                if (ui_.is_text_editing() || renaming_biome_ ||
                    popup_kind_ == PopupKind::BLOCK_PICKER || popup_kind_ == PopupKind::BIOME_LIST) {
                    input.typed_text += ev.text.text;
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                const SDL_Keycode key = ev.key.key;
                const bool ctrl = (ev.key.mod & SDL_KMOD_CTRL) != 0;
                const bool shift = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
                if (key == SDLK_BACKSPACE) input.key_backspace = true;
                if (key == SDLK_RETURN || key == SDLK_KP_ENTER) input.key_enter = true;
                if (key == SDLK_ESCAPE) input.key_escape = true;

                if (!ev.key.repeat) {
                    const bool free_keys = !ui_.is_text_editing() && !renaming_biome_ && popup_kind_ == PopupKind::NONE;
                    if (ctrl && key == SDLK_S) {
                        save_json_to_disk();
                    } else if (ctrl && key == SDLK_Z && !shift) {
                        undo();
                    } else if ((ctrl && key == SDLK_Y) || (ctrl && shift && key == SDLK_Z)) {
                        redo();
                    } else if (key == SDLK_TAB && free_keys) {
                        show_panel_ = !show_panel_;
                    } else if (key == SDLK_F1) {
                        wireframe_ = !wireframe_;
                    } else if (key == SDLK_F2) {
                        chunk_borders_ = !chunk_borders_;
                    } else if (key == SDLK_F3 && !ui_.is_text_editing() && popup_kind_ == PopupKind::NONE) {
                        if (renaming_biome_) commit_rename_biome();
                        else begin_rename_biome();
                    } else if (key == SDLK_R && free_keys) {
                        reset_camera_to_slice(false);
                        schedule_rebuild(true);
                    } else if (free_keys && !ctrl && key >= SDLK_1 && key <= SDLK_7) {
                        set_active_tab(static_cast<EditorTab>(key - SDLK_1));
                    }
                }
            }
        }

        // Free-fly camera movement (active whenever not typing text)
        if (!ui_.is_text_editing() && !renaming_biome_ && popup_kind_ == PopupKind::NONE) {
            const bool* keys = SDL_GetKeyboardState(nullptr);
            vox::Vec3 fwd{
                std::cos(cam_pitch_) * std::cos(cam_yaw_),
                std::sin(cam_pitch_),
                std::cos(cam_pitch_) * std::sin(cam_yaw_)
            };
            vox::Vec3 flat_fwd = glm::normalize(vox::Vec3(std::cos(cam_yaw_), 0.0f, std::sin(cam_yaw_)));
            vox::Vec3 right = glm::normalize(glm::cross(flat_fwd, vox::Vec3(0.0f, 1.0f, 0.0f)));
            float speed = (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) ? 85.0f : 32.0f;

            if (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP])    cam_pos_ += (rmb_looking_ ? fwd : flat_fwd) * (speed * dt);
            if (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN])  cam_pos_ -= (rmb_looking_ ? fwd : flat_fwd) * (speed * dt);
            if (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]) cam_pos_ += right * (speed * dt);
            if (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT])  cam_pos_ -= right * (speed * dt);
            if (keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_E]) cam_pos_.y += speed * dt;
            if (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_Q]) cam_pos_.y -= speed * dt;
        }

        // Debounced live world rebuild
        if (world_dirty_) {
            if (rebuild_timer_ > 0.0f) rebuild_timer_ -= dt;
            if (rebuild_timer_ <= 0.0f) rebuild_preview_world();
        }

        // Stream/mesh chunks around slice coordinates (or camera if Follow is ON)
        const vox::Vec3 focus = follow_camera_chunks_
                                    ? cam_pos_
                                    : vox::Vec3(float(pos_x_), std::clamp(cam_pos_.y, -32.0f, 96.0f), float(pos_z_));
        world_->update(
            focus,
            [this](const vox::IVec3& cp, const vox::ChunkMeshData& mesh) {
                R().upload_chunk_mesh(cp, mesh);
            },
            [this](const vox::IVec3& cp) {
                R().remove_chunk_mesh(cp);
            });

        draw_ui(dt, fps_smooth, input);

        const float aspect = float(R().screen_width()) / std::max(1.0f, float(R().screen_height()));
        vox::Vec3 look_dir{
            std::cos(cam_pitch_) * std::cos(cam_yaw_),
            std::sin(cam_pitch_),
            std::cos(cam_pitch_) * std::sin(cam_yaw_)
        };

        vox::FrameRenderParams fp{};
        fp.view = glm::lookAt(cam_pos_, cam_pos_ + look_dir, vox::Vec3(0.0f, 1.0f, 0.0f));
        fp.fov_y_rad = glm::radians(68.0f);
        fp.near_z = 0.15f;
        fp.far_z = 600.0f;
        fp.proj = glm::perspective(fp.fov_y_rad, aspect, fp.near_z, fp.far_z);
        fp.camera_pos = cam_pos_;
        fp.lighting = day_night_.state();
        fp.time = float(SDL_GetTicks()) * 0.001f;
        fp.underwater_amount = world_->is_water_at(cam_pos_) ? 1.0f : 0.0f;
        fp.fog_start = 1e6f;
        fp.fog_end = 1e6f + 1.0f;
        fp.render_world = true;
        fp.shadows_enabled = shadows_enabled_;
        fp.delta_time = dt;
        fp.debug_wireframe = wireframe_;
        fp.debug_chunk_borders = chunk_borders_;
        fp.occlusion_culling = false;

        R().render_frame(fp);
    }

    world_->stop_world();
    world_.reset();
    SDL_StopTextInput(window);
    renderer_.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

// ============================================================
// EMBEDDED HOST SUPPORT (VOXEL ENGINE STUDIO)
// ============================================================

bool BiomeEditorApp::init_embedded(vox::Renderer* shared_renderer,
                                   const std::string& assets_dir,
                                   const std::string& shaders_dir,
                                   std::shared_ptr<const vox::BlockRegistry> block_reg,
                                   const std::string& json_override_path) {
    ext_renderer_ = shared_renderer;
    assets_dir_ = assets_dir;
    shaders_dir_ = shaders_dir;
    json_path_ = resolve_editable_json(json_override_path, assets_dir_, local_json_copy_path_);
    block_reg_ = std::move(block_reg);
    available_block_ids_.clear();
    if (block_reg_) {
        for (uint16_t id = 1; id < block_reg_->blocks.size(); ++id) {
            if (!block_reg_->blocks[id].name.empty()) {
                available_block_ids_.push_back(id);
            }
        }
    }

    auto loaded_reg = vox::BiomeRegistry::load(json_path_);
    registry_ = *loaded_reg;
    registry_.sanitize();
    if (!registry_.transitions.empty()) {
        transition_a_id_ = registry_.transitions.front().biome_a;
        transition_b_id_ = registry_.transitions.front().biome_b;
    }
    ensure_valid_transition_pair();

    day_night_.set_hour(time_of_day_);
    world_ = std::make_unique<vox::WorldManager>(block_reg_, loaded_reg);
    world_->set_fluid_simulation_enabled(false);
    world_->set_render_distance(chunk_radius_, vert_radius_);

    rebuild_preview_world();
    reset_camera_to_slice(false);
    return true;
}

void BiomeEditorApp::update_block_registry(std::shared_ptr<const vox::BlockRegistry> block_reg) {
    block_reg_ = std::move(block_reg);
    available_block_ids_.clear();
    if (block_reg_) {
        for (uint16_t id = 1; id < block_reg_->blocks.size(); ++id) {
            if (!block_reg_->blocks[id].name.empty()) {
                available_block_ids_.push_back(id);
            }
        }
    }
    if (world_) {
        world_->stop_world();
        world_ = std::make_unique<vox::WorldManager>(
            block_reg_,
            active_preview_reg_ ? active_preview_reg_ : std::make_shared<const vox::BiomeRegistry>(registry_));
        world_->set_fluid_simulation_enabled(false);
        world_->set_render_distance(chunk_radius_, vert_radius_);
        schedule_rebuild(true);
    }
}

bool BiomeEditorApp::handle_embedded_event(const SDL_Event& ev, SDL_Window* window, UIInput& input) {
    const float sw = float(R().screen_width());
    const float panel_w = show_panel_ ? std::min(480.0f, std::max(320.0f, (sw - dock_x_) * 0.46f)) : 0.0f;
    const float viewport_left = dock_x_ + panel_w;

    if (ev.type == SDL_EVENT_MOUSE_MOTION) {
        if (rmb_looking_) {
            cam_yaw_ += ev.motion.xrel * 0.0038f;
            cam_pitch_ = std::clamp(cam_pitch_ - ev.motion.yrel * 0.0038f, -1.52f, 1.52f);
            return true;
        }
    } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        if (ev.button.button == SDL_BUTTON_RIGHT) {
            if (popup_kind_ == PopupKind::NONE && ev.button.x >= viewport_left && ev.button.y >= dock_y_) {
                rmb_looking_ = true;
                SDL_SetWindowRelativeMouseMode(window, true);
                return true;
            }
        }
    } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        if (ev.button.button == SDL_BUTTON_RIGHT && rmb_looking_) {
            rmb_looking_ = false;
            SDL_SetWindowRelativeMouseMode(window, false);
            return true;
        }
    } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
        if (popup_kind_ == PopupKind::NONE && input.mx >= viewport_left && input.my >= dock_y_) {
            vox::Vec3 fwd{
                std::cos(cam_pitch_) * std::cos(cam_yaw_),
                std::sin(cam_pitch_),
                std::cos(cam_pitch_) * std::sin(cam_yaw_)
            };
            cam_pos_ += fwd * (ev.wheel.y * 6.0f);
            return true;
        }
    } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
        const SDL_Keycode key = ev.key.key;
        const bool ctrl = (ev.key.mod & SDL_KMOD_CTRL) != 0;
        const bool shift = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
        const bool free_keys = !ui_.is_text_editing() && !renaming_biome_ && popup_kind_ == PopupKind::NONE;
        if (ctrl && key == SDLK_Z && !shift) { undo(); return true; }
        if ((ctrl && key == SDLK_Y) || (ctrl && shift && key == SDLK_Z)) { redo(); return true; }
        if (key == SDLK_TAB && free_keys) { show_panel_ = !show_panel_; return true; }
        if (key == SDLK_F1) { wireframe_ = !wireframe_; return true; }
        if (key == SDLK_F2) { chunk_borders_ = !chunk_borders_; return true; }
        if (key == SDLK_F3 && !ui_.is_text_editing() && popup_kind_ == PopupKind::NONE) {
            if (renaming_biome_) commit_rename_biome();
            else begin_rename_biome();
            return true;
        }
        if (key == SDLK_R && free_keys) { reset_camera_to_slice(false); schedule_rebuild(true); return true; }
        if (free_keys && !ctrl && key >= SDLK_1 && key <= SDLK_7) {
            set_active_tab(static_cast<EditorTab>(key - SDLK_1));
            return true;
        }
    }
    return false;
}

void BiomeEditorApp::tick_and_draw_embedded(const UIInput& input, float dt, float fps, vox::FrameRenderParams& out_fp) {
    if (!ui_.is_text_editing() && !renaming_biome_ && popup_kind_ == PopupKind::NONE) {
        const bool* keys = SDL_GetKeyboardState(nullptr);
        vox::Vec3 fwd{
            std::cos(cam_pitch_) * std::cos(cam_yaw_),
            std::sin(cam_pitch_),
            std::cos(cam_pitch_) * std::sin(cam_yaw_)
        };
        vox::Vec3 flat_fwd = glm::normalize(vox::Vec3(std::cos(cam_yaw_), 0.0f, std::sin(cam_yaw_)));
        vox::Vec3 right = glm::normalize(glm::cross(flat_fwd, vox::Vec3(0.0f, 1.0f, 0.0f)));
        float speed = (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) ? 85.0f : 32.0f;

        if (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP])    cam_pos_ += (rmb_looking_ ? fwd : flat_fwd) * (speed * dt);
        if (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN])  cam_pos_ -= (rmb_looking_ ? fwd : flat_fwd) * (speed * dt);
        if (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]) cam_pos_ += right * (speed * dt);
        if (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT])  cam_pos_ -= right * (speed * dt);
        if (keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_E]) cam_pos_.y += speed * dt;
        if (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_Q]) cam_pos_.y -= speed * dt;
    }

    if (world_dirty_) {
        if (rebuild_timer_ > 0.0f) rebuild_timer_ -= dt;
        if (rebuild_timer_ <= 0.0f) rebuild_preview_world();
    }

    const vox::Vec3 focus = follow_camera_chunks_
                                ? cam_pos_
                                : vox::Vec3(float(pos_x_), std::clamp(cam_pos_.y, -32.0f, 96.0f), float(pos_z_));
    world_->update(
        focus,
        [this](const vox::IVec3& cp, const vox::ChunkMeshData& mesh) {
            R().upload_chunk_mesh(cp, mesh);
        },
        [this](const vox::IVec3& cp) {
            R().remove_chunk_mesh(cp);
        });

    draw_ui(dt, fps, input, false);

    const float aspect = float(R().screen_width()) / std::max(1.0f, float(R().screen_height()));
    vox::Vec3 look_dir{
        std::cos(cam_pitch_) * std::cos(cam_yaw_),
        std::sin(cam_pitch_),
        std::cos(cam_pitch_) * std::sin(cam_yaw_)
    };

    out_fp = {};
    out_fp.view = glm::lookAt(cam_pos_, cam_pos_ + look_dir, vox::Vec3(0.0f, 1.0f, 0.0f));
    out_fp.fov_y_rad = glm::radians(68.0f);
    out_fp.near_z = 0.15f;
    out_fp.far_z = 600.0f;
    out_fp.proj = glm::perspective(out_fp.fov_y_rad, aspect, out_fp.near_z, out_fp.far_z);
    out_fp.camera_pos = cam_pos_;
    out_fp.lighting = day_night_.state();
    out_fp.time = float(SDL_GetTicks()) * 0.001f;
    out_fp.underwater_amount = world_->is_water_at(cam_pos_) ? 1.0f : 0.0f;
    out_fp.fog_start = 1e6f;
    out_fp.fog_end = 1e6f + 1.0f;
    out_fp.render_world = true;
    out_fp.shadows_enabled = shadows_enabled_;
    out_fp.delta_time = dt;
    out_fp.debug_wireframe = wireframe_;
    out_fp.debug_chunk_borders = chunk_borders_;
    out_fp.occlusion_culling = false;
}

void BiomeEditorApp::shutdown_embedded() {
    if (world_) {
        world_->stop_world();
        world_.reset();
    }
    ext_renderer_ = nullptr;
}

// ============================================================
// HEADLESS SELF-TEST (Biomes + Pairwise Transitions + Meshing)
// ============================================================

int BiomeEditorApp::run_self_test(const std::string& json_override_path) {
    std::cout << "=== BIOME STUDIO SELF-TEST ===\n";
    const std::string assets_dir = resolve_dir("assets", "data/block_registry.generated.json", GAME_ASSETS_DIR);
    std::string local_copy;
    const std::string json_path = resolve_editable_json(json_override_path, assets_dir, local_copy);

    auto block_reg = vox::BlockRegistry::load(assets_dir);
    auto orig_reg = vox::BiomeRegistry::load(json_path);
    if (!block_reg || !orig_reg || orig_reg->biomes.empty()) {
        std::cerr << "FAIL: could not load block or biome registry\n";
        return 1;
    }
    std::cout << "[PASS] Loaded " << orig_reg->biomes.size() << " biomes & "
              << orig_reg->transitions.size() << " transitions from " << json_path << "\n";

    // Test edit + add biome + pairwise transition rule + JSON round-trip
    vox::BiomeRegistry edited = *orig_reg;
    edited.world.terrain.frequency = 0.022f;
    edited.world.terrain.octaves = 5;
    edited.world.sea_level = 28;

    const uint16_t new_id = edited.next_free_id();
    auto custom = vox::BiomeRegistry::make_default_biome(new_id, "test_volcanic_peaks", edited.world);
    custom.surface = voxel::block_ids::obsidian;
    custom.soil = voxel::block_ids::terracotta;
    custom.strata.push_back({voxel::block_ids::sandstone, 4, 10, -40, 80});
    custom.caves.enabled = false;
    custom.caves.density = 0.25f;
    custom.caves.connectivity = 0.90f;
    custom.caves.pillar_threshold = 0.65f;
    custom.caves.min_y = -60;
    custom.caves.max_y = 40;
    custom.caves.min_depth = 12;
    vox::TreeProfile pine;
    pine.shape = vox::TreeProfile::Shape::PINE;
    pine.max_per_chunk = 2;
    pine.min_height = 6;
    pine.max_height = 10;
    pine.crown_radius = 3;
    pine.trunk = voxel::block_ids::pine_log;
    pine.leaves = voxel::block_ids::pine_leaves;
    custom.trees.push_back(pine);
    edited.biomes.push_back(custom);

    // Add a pairwise transition rule between biome[0] and the new biome
    vox::BiomeTransitionRule tr = vox::BiomeRegistry::make_default_transition(edited.biomes[0].id, new_id);
    tr.height_curve = vox::TransitionCurve::STEPPED;
    tr.terrace_steps = 5;
    tr.width = 0.14f;
    tr.curve_sharpness = 1.4f;
    tr.elevation_offset = 10.0f;
    tr.border_noise_amp = 0.05f;
    tr.border_patch_scale = 6.0f;
    tr.material_blend_width = 0.08f;
    tr.use_transition_block = true;
    tr.transition_surface = voxel::block_ids::terracotta_orange;
    tr.transition_soil = voxel::block_ids::terracotta;
    tr.transition_block_strength = 0.85f;
    tr.flora_fade = 0.70f;
    edited.transitions.push_back(tr);
    edited.sanitize();

    const auto tmp_path = std::filesystem::temp_directory_path() / "biome_editor_selftest.json";
    if (!edited.save(tmp_path.string(), block_reg.get())) {
        std::cerr << "FAIL: could not save JSON to " << tmp_path.string() << "\n";
        return 1;
    }
    auto reloaded = vox::BiomeRegistry::load(tmp_path.string());
    std::filesystem::remove(tmp_path);

    const auto* rtr = reloaded->find_transition(new_id, edited.biomes[0].id); // symmetric lookup
    if (reloaded->biomes.size() != orig_reg->biomes.size() + 1 ||
        reloaded->world.sea_level != 28 ||
        reloaded->world.terrain.octaves != 5 ||
        reloaded->biomes.back().name != "test_volcanic_peaks" ||
        reloaded->biomes.back().surface != voxel::block_ids::obsidian ||
        reloaded->biomes.back().strata.size() != 1 ||
        reloaded->biomes.back().trees.size() != 2 ||
        !rtr || !rtr->enabled ||
        rtr->height_curve != vox::TransitionCurve::STEPPED ||
        rtr->terrace_steps != 5 ||
        std::abs(rtr->elevation_offset - 10.0f) > 1e-4f ||
        !rtr->use_transition_block ||
        rtr->transition_surface != voxel::block_ids::terracotta_orange ||
        std::abs(rtr->flora_fade - 0.70f) > 1e-4f) {
        std::cerr << "FAIL: JSON round-trip mismatch\n";
        return 1;
    }
    std::cout << "[PASS] JSON round-trip with biomes, strata, caves, multi-trees & pairwise transitions\n";

    // Test Transition Lab preview generation, buffer block & elevation ridge effect, and chunk meshing
    vox::ChunkMeshBuilder mesher(block_reg);
    auto lab_reg = reloaded->make_transition_preview(0, reloaded->biomes.size() - 1);
    vox::WorldGenerator lab_gen;
    lab_gen.configure(4242, lab_reg);

    bool saw_a = false, saw_b = false, saw_buffer = false, saw_rule_active = false;
    for (int32_t wx = -48; wx <= 48; wx += 2) {
        const auto col = lab_gen.sample_column(wx, 0);
        if (col.biome_id == edited.biomes[0].id) saw_a = true;
        if (col.biome_id == new_id) saw_b = true;
        if (col.transition_rule_active) saw_rule_active = true;
        if (voxel::type(col.surface_block) == voxel::block_ids::terracotta_orange) saw_buffer = true;
    }
    if (!saw_a || !saw_b || !saw_rule_active || !saw_buffer) {
        std::cerr << "FAIL: Transition Lab check failed (saw_a=" << saw_a << " saw_b=" << saw_b
                  << " active=" << saw_rule_active << " buffer=" << saw_buffer << ")\n";
        return 1;
    }
    auto lab_chunk = lab_gen.generate_chunk({0, 1, 0});
    auto lab_chunk0 = lab_gen.generate_chunk({0, 0, 0});
    vox::ChunkNeighbors nb_lab{};
    nb_lab.center = lab_chunk0;
    auto lab_mesh = mesher.build(nb_lab);
    if (!lab_chunk || !lab_chunk0 || (lab_mesh.opaque_vertices.empty() && lab_mesh.water_vertices.empty())) {
        std::cerr << "FAIL: empty Transition Lab chunk/mesh\n";
        return 1;
    }
    std::cout << "[PASS] Transition Lab 3D generation, buffer material, curve & meshing verified\n";

    // Test focused preview generation + chunk meshing for every registered biome + added biome
    for (size_t idx = 0; idx < reloaded->biomes.size(); ++idx) {
        auto focus_reg = reloaded->make_focused_preview(idx);
        vox::WorldGenerator gen;
        gen.configure(4242, focus_reg);
        auto chunk = gen.generate_chunk({0, 0, 0});
        vox::ChunkNeighbors nb{};
        nb.center = chunk;
        auto mesh = mesher.build(nb);
        if (!chunk || (mesh.opaque_vertices.empty() && mesh.water_vertices.empty())) {
            std::cerr << "FAIL: empty chunk/mesh for focused biome '" << reloaded->biomes[idx].name << "'\n";
            return 1;
        }
    }
    std::cout << "[PASS] Focused preview & chunk meshing verified for all " << reloaded->biomes.size() << " biomes\n";

    // Test BiomeLocator: exact coordinate biome query parity with WorldGenerator::sample_column
    {
        vox::WorldGenerator real_gen;
        real_gen.configure(1337, orig_reg);
        vox::BiomeLocator locator;
        locator.configure(1337, orig_reg);

        int checked = 0;
        for (int32_t wz = -640; wz <= 640; wz += 37) {
            for (int32_t wx = -640; wx <= 640; wx += 37) {
                const auto col = real_gen.sample_column(wx, wz);
                const auto q = locator.query_biome(wx, wz);
                if (q.biome_id != col.biome_id || q.surface_height != col.surface_height) {
                    std::cerr << "FAIL: BiomeLocator::query_biome mismatch at (" << wx << ", " << wz
                              << "): got id=" << q.biome_id << " y=" << q.surface_height
                              << " expected id=" << col.biome_id << " y=" << col.surface_height << "\n";
                    return 1;
                }
                ++checked;
            }
        }
        std::cout << "[PASS] BiomeLocator::query_biome exact parity verified across " << checked << " coordinates\n";

        // Test finding real transitions between adjacent biomes in biome_registry.json
        auto test_transition_pair = [&](const std::string& name_a, const std::string& name_b, bool expect_found) -> bool {
            const auto* ba = orig_reg->find_biome_by_name(name_a);
            const auto* bb = orig_reg->find_biome_by_name(name_b);
            if (!ba || !bb) return true; // skip if registry doesn't have this pair

            vox::BiomeSearchOptions opts;
            opts.origin_x = 0;
            opts.origin_z = 0;
            opts.max_radius = 6400;
            opts.eval_radius = 40;
            const auto spot = locator.find_transition(ba->id, bb->id, opts);
            if (spot.found != expect_found) {
                std::cerr << "FAIL: BiomeLocator::find_transition(" << name_a << ", " << name_b
                          << ") expected found=" << expect_found << " got " << spot.found << "\n";
                return false;
            }
            if (expect_found) {
                // Verify both biomes actually appear in real WorldGenerator columns around (spot.x, spot.z)
                int seen_a = 0, seen_b = 0;
                for (int dz = -40; dz <= 40; dz += 16) {
                    for (int dx = -40; dx <= 40; dx += 16) {
                        const uint16_t bid = real_gen.sample_column(spot.x + dx, spot.z + dz).biome_id;
                        if (bid == ba->id) ++seen_a;
                        if (bid == bb->id) ++seen_b;
                    }
                }
                if (seen_a == 0 || seen_b == 0) {
                    std::cerr << "FAIL: located spot (" << spot.x << ", " << spot.z << ") for "
                              << name_a << " <-> " << name_b << " missing biome in real world (a="
                              << seen_a << ", b=" << seen_b << ")\n";
                    return false;
                }
                std::cout << "  [OK] Transition " << name_a << " <-> " << name_b
                          << " @ (" << spot.x << ", " << spot.z << ") cov="
                          << int(std::lround(spot.coverage_a * 100.0f)) << "%/"
                          << int(std::lround(spot.coverage_b * 100.0f)) << "% samples="
                          << spot.samples_checked << "\n";
            }
            return true;
        };

        if (!test_transition_pair("forest", "desert", true) ||
            !test_transition_pair("mountains", "highland_plateaus", true) ||
            !test_transition_pair("frozen_plains", "mountains", true) ||
            !test_transition_pair("desert", "badlands", true) ||
            !test_transition_pair("snow", "desert", false)) {
            return 1;
        }

        // Test finding a second distinct border spot using avoid_points
        const auto* b_forest = orig_reg->find_biome_by_name("forest");
        const auto* b_desert = orig_reg->find_biome_by_name("desert");
        if (b_forest && b_desert) {
            vox::BiomeSearchOptions opts;
            const auto spot1 = locator.find_transition(b_forest->id, b_desert->id, opts);
            opts.avoid_points.push_back({spot1.x, spot1.z});
            opts.min_avoid_distance = 144;
            const auto spot2 = locator.find_transition(b_forest->id, b_desert->id, opts);
            const double d = std::hypot(double(spot2.x - spot1.x), double(spot2.z - spot1.z));
            if (!spot2.found || d < 140.0) {
                std::cerr << "FAIL: avoid_points did not find distinct second border (dist=" << d << ")\n";
                return 1;
            }
            std::cout << "[PASS] BiomeLocator multi-spot cycling verified (dist=" << int(d) << " blocks)\n";

            // Test single biome locator
            const auto bspot = locator.find_biome(b_desert->id);
            if (!bspot.found || real_gen.sample_column(bspot.x, bspot.z).biome_id != b_desert->id) {
                std::cerr << "FAIL: BiomeLocator::find_biome(desert) failed\n";
                return 1;
            }
            std::cout << "[PASS] BiomeLocator::find_biome verified @ (" << bspot.x << ", " << bspot.z << ")\n";
        }
    }

    // Test removing biome also cleans up dangling transition rules
    edited.biomes.pop_back();
    edited.sanitize();
    if (edited.biomes.size() != orig_reg->biomes.size() ||
        edited.find_transition(edited.biomes[0].id, new_id) != nullptr) {
        std::cerr << "FAIL: sanitize did not prune transition for removed biome\n";
        return 1;
    }
    std::cout << "[PASS] Add/Remove biome & dangling transition cleanup verified. All checks passed!\n";
    return 0;
}

} // namespace editor
