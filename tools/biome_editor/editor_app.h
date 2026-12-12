#pragma once

#include "editor_ui.h"
#include "game/day_night.h"
#include "render/renderer.h"
#include "world/biome_locator.h"
#include "world/biome_registry.h"
#include "world/block_registry.h"
#include "world/world_manager.h"

#include <SDL3/SDL.h>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace editor {

enum class EditorTab : int {
    BIOME = 0,
    TRANSITIONS = 1,
    MATERIALS = 2,
    FLORA = 3,
    CAVES = 4,
    WORLD = 5,
    NOISES = 6,
    COUNT = 7
};

enum class PreviewMode : int {
    BIOME_FOCUS = 0,
    TRANSITION_LAB = 1,
    FULL_WORLD = 2
};

class BiomeEditorApp {
public:
    int run(const std::string& json_override_path);
    static int run_self_test(const std::string& json_override_path);

    // Embedded host integration (used by Voxel Engine Studio)
    bool init_embedded(vox::Renderer* shared_renderer,
                       const std::string& assets_dir,
                       const std::string& shaders_dir,
                       std::shared_ptr<const vox::BlockRegistry> block_reg,
                       const std::string& json_override_path = "");
    void update_block_registry(std::shared_ptr<const vox::BlockRegistry> block_reg);
    void set_embedded_dock(float x, float y) { dock_x_ = x; dock_y_ = y; }
    bool wants_text_input() const { return ui_.is_text_editing() || renaming_biome_ || popup_kind_ != PopupKind::NONE; }
    bool has_modal_popup() const { return popup_kind_ != PopupKind::NONE; }
    bool has_unsaved_changes() const { return unsaved_changes_; }
    void save_embedded() { save_json_to_disk(); }
    bool handle_embedded_event(const SDL_Event& ev, SDL_Window* window, UIInput& input);
    void tick_and_draw_embedded(const UIInput& input, float dt, float fps, vox::FrameRenderParams& out_fp);
    void shutdown_embedded();

private:
    vox::Renderer& R() { return ext_renderer_ ? *ext_renderer_ : renderer_; }
    const vox::Renderer& R() const { return ext_renderer_ ? *ext_renderer_ : renderer_; }
    enum class PopupKind { NONE, BIOME_LIST, BLOCK_PICKER };
    enum class BiomePickTarget { MAIN, TRANSITION_A, TRANSITION_B };

    struct UndoSnapshot {
        vox::BiomeRegistry registry;
        size_t selected_biome_idx = 0;
        uint16_t transition_a_id = 0;
        uint16_t transition_b_id = 1;
    };

    std::string assets_dir_;
    std::string shaders_dir_;
    std::string json_path_;
    std::string local_json_copy_path_;

    std::shared_ptr<const vox::BlockRegistry> block_reg_;
    vox::BiomeRegistry registry_;
    std::shared_ptr<const vox::BiomeRegistry> active_preview_reg_;
    std::unique_ptr<vox::WorldManager> world_;
    vox::Renderer renderer_;
    vox::Renderer* ext_renderer_ = nullptr;
    float dock_x_ = 0.0f;
    float dock_y_ = 0.0f;
    vox::DayNightCycle day_night_;
    ImmediateUI ui_;

    // Editor state
    size_t selected_biome_idx_ = 0;
    uint16_t transition_a_id_ = 0;
    uint16_t transition_b_id_ = 1;
    EditorTab active_tab_ = EditorTab::BIOME;
    PreviewMode preview_mode_ = PreviewMode::BIOME_FOCUS;
    bool auto_locate_in_world_ = true;
    bool follow_camera_chunks_ = false;
    bool show_panel_ = true;
    bool show_viewport_controls_ = false;
    bool unsaved_changes_ = false;

    // Undo / Redo history
    static constexpr size_t MAX_UNDO_HISTORY = 64;
    std::vector<UndoSnapshot> undo_stack_;
    std::vector<UndoSnapshot> redo_stack_;
    bool slider_snapshot_armed_ = false;
    UndoSnapshot pending_slider_snapshot_{};

    // World slice parameters
    int32_t seed_ = 1337;
    int32_t pos_x_ = 0;
    int32_t pos_z_ = 0;
    int32_t solo_pos_x_ = 0;
    int32_t solo_pos_z_ = 0;
    int chunk_radius_ = 4;
    int vert_radius_ = 3;
    float time_of_day_ = 10.5f;

    // Transition locator state (real-world transition rendering)
    bool transition_world_spot_active_ = false;
    vox::BiomeTransitionSpot active_transition_spot_{};
    std::vector<vox::IVec2> visited_transition_spots_;

    // Render debug flags
    bool shadows_enabled_ = true;
    bool wireframe_ = false;
    bool chunk_borders_ = false;

    // Camera state (free-fly / overview)
    vox::Vec3 cam_pos_{0.0f, 68.0f, 44.0f};
    float cam_yaw_ = -1.5707963f; // looking toward -Z
    float cam_pitch_ = -0.52f;
    bool rmb_looking_ = false;

    // Rebuild debounce
    bool world_dirty_ = true;
    float rebuild_timer_ = 0.0f;

    // Per-tab scroll offsets
    std::array<float, size_t(EditorTab::COUNT)> tab_scroll_{};

    // Inline biome rename state
    bool renaming_biome_ = false;
    std::string rename_buffer_;

    // Popups
    PopupKind popup_kind_ = PopupKind::NONE;
    BiomePickTarget biome_pick_target_ = BiomePickTarget::MAIN;
    int biome_kind_filter_ = -1; // -1=All, 0=land, 1=ocean, 2=river, 3=beach
    float popup_scroll_ = 0.0f;
    std::string popup_filter_;
    std::string block_picker_title_;
    std::function<void(uint16_t)> block_picker_on_select_;
    std::vector<uint16_t> available_block_ids_;

    // Toast feedback
    std::string toast_msg_;
    float toast_timer_ = 0.0f;
    vox::Vec4 toast_color_{0.22f, 0.62f, 0.40f, 0.95f};

    // History methods
    UndoSnapshot capture_snapshot() const;
    void push_undo_snapshot();
    void push_undo_snapshot(UndoSnapshot snap);
    void undo();
    void redo();

    // Registry & Transition helpers
    void ensure_valid_transition_pair();
    size_t biome_index_by_id(uint16_t id) const;
    void open_biome_picker(BiomePickTarget target);

    // Core methods
    void set_active_tab(EditorTab new_tab);
    void enter_solo_biome_preview();
    void enter_transition_preview(bool find_next = false);
    void load_json_from_disk();
    void save_json_to_disk();
    void reset_to_defaults();
    void schedule_rebuild(bool immediate);
    void rebuild_preview_world();
    void select_biome(size_t new_index);
    void add_new_biome();
    void duplicate_selected_biome();
    void remove_selected_biome();
    void begin_rename_biome();
    void commit_rename_biome();
    bool locate_selected_biome_in_world(int32_t& out_x, int32_t& out_z) const;
    bool locate_transition_border_in_world(uint16_t id_a, uint16_t id_b,
                                           vox::BiomeTransitionSpot& out_spot,
                                           bool avoid_visited = false) const;
    void reset_camera_to_slice(bool underground = false);
    void show_toast(const std::string& msg, const vox::Vec4& col = {0.18f, 0.56f, 0.38f, 0.96f});

    void open_block_picker(const std::string& title, std::function<void(uint16_t)> on_select);
    void draw_ui(float dt, float fps, const UIInput& input, bool manage_ui_frame = true);
    void draw_tab_biome(vox::BiomeDefinition& b, float x, float& y, float w, bool& changed);
    void draw_tab_transitions(float x, float& y, float w, bool& changed);
    void draw_tab_materials(vox::BiomeDefinition& b, float x, float& y, float w, bool& changed);
    void draw_tab_flora(vox::BiomeDefinition& b, float x, float& y, float w, bool& changed);
    void draw_tab_caves(vox::BiomeDefinition& b, float x, float& y, float w, bool& changed);
    void draw_tab_world(float x, float& y, float w, bool& changed);
    void draw_tab_noises(float x, float& y, float w, bool& changed);
    void draw_popup(const UIInput& input, float sw, float sh);
    void draw_hud(float sw, float sh, float fps, const UIInput& input);
};

} // namespace editor
