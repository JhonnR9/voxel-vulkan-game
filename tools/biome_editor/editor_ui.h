#pragma once

#include "render/renderer.h"
#include "world/biome_registry.h"
#include "world/block_registry.h"
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace editor {

struct UIInput {
    float mx = 0.0f;
    float my = 0.0f;
    bool lmb_down = false;
    bool lmb_clicked = false;
    bool lmb_released = false;
    bool shift_down = false;
    float scroll_y = 0.0f;
    std::string typed_text;
    bool key_backspace = false;
    bool key_enter = false;
    bool key_escape = false;
};

struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool contains(float px, float py) const {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }
};

class ImmediateUI {
public:
    void begin_frame(vox::Renderer& renderer, const UIInput& input, bool input_blocked_by_popup);
    void end_frame();

    // Clip / hit-test gate for scrollable regions
    void push_clip(const Rect& r);
    void pop_clip();
    bool is_hovered(const Rect& r) const;
    bool is_visible(const Rect& r) const;

    bool is_text_editing() const { return !active_text_id_.empty(); }
    bool is_slider_active() const { return !active_slider_id_.empty(); }
    bool slider_just_released() const { return slider_just_released_; }
    void cancel_text_edit();

    // Hover help hint (rendered in contextual footer)
    void register_hint(const Rect& r, const std::string& hint);
    const std::string& hover_hint() const { return hover_hint_; }

    // Collapsible section state control
    void set_section_open(const std::string& id, bool open) { section_open_[id] = open; }
    bool is_section_open(const std::string& id, bool default_open = true) const;

    // Drawing primitives / widgets
    bool button(const std::string& label, const Rect& r, bool active = false,
                const vox::Vec4& accent = {0.20f, 0.52f, 0.86f, 0.96f}, float text_scale = 0.76f,
                const std::string& hint = "");

    void section_header(const std::string& title, float x, float& y, float w);
    bool collapsible_section(const std::string& id, const std::string& title, const std::string& badge,
                             float x, float& y, float w, bool default_open = true,
                             const vox::Vec4& accent = {0.24f, 0.62f, 0.94f, 1.0f},
                             const std::string& hint = "");

    void status_banner(const std::string& text, const vox::Vec4& accent, float x, float& y, float w);
    void label_row(const std::string& left, const std::string& right, float x, float& y, float w);

    bool toggle(const std::string& label, bool& value, float x, float& y, float w,
                const std::string& hint = "");

    // Float slider with log-scale, Shift fine-precision drag, and click-value-to-type
    bool slider_float(const std::string& id, const std::string& label, float& value,
                      float min_v, float max_v, float step, int decimals,
                      float x, float& y, float w, bool log_scale = false,
                      const std::string& hint = "");

    bool slider_int(const std::string& id, const std::string& label, int& value,
                    int min_v, int max_v, float x, float& y, float w,
                    const std::string& hint = "");

    // Dual-handle range slider (drag min, max, or center span)
    bool range_slider_float(const std::string& id, const std::string& label,
                            float& lo_val, float& hi_val,
                            float min_v, float max_v, float step, int decimals,
                            float x, float& y, float w,
                            const std::string& hint = "");

    bool range_slider_int(const std::string& id, const std::string& label,
                          int& lo_val, int& hi_val,
                          int min_v, int max_v,
                          float x, float& y, float w,
                          const std::string& hint = "");

    bool int_field(const std::string& id, const std::string& label, int32_t& value,
                   int32_t step, int32_t min_v, int32_t max_v, const Rect& r,
                   const std::string& hint = "");

    bool text_field(const std::string& id, const std::string& label, std::string& value,
                    float x, float& y, float w, const std::string& hint = "", bool allow_spaces = false);

    bool enum_row(const std::string& label, int& selected,
                  const std::vector<std::string>& options, float x, float& y, float w,
                  const std::string& hint = "");

    // Block picker button (triggers popup externally when returning true)
    bool block_button(const std::string& label, uint16_t block_id,
                      const vox::BlockRegistry& block_reg, float x, float& y, float w,
                      const std::string& hint = "");

    // Interactive Climate Spectrum Visualizer: returns clicked biome index or -1
    int climate_spectrum_bar(const std::vector<vox::BiomeDefinition>& biomes,
                             size_t selected_idx, float x, float& y, float w);

    // Live 2D Transition Curve + Elevation Cross-Section + Surface Dither Strip
    void transition_preview_graph(const vox::BiomeDefinition& biome_a,
                                  const vox::BiomeDefinition& biome_b,
                                  const vox::BiomeTransitionRule* rule,
                                  float x, float& y, float w);

    // Scrollbar rendering and interaction
    void draw_scrollbar(const Rect& view_rect, float content_height, float& scroll_offset);

    // Helper: deterministic vivid swatch color from block ID for graphs/bars
    static vox::Vec4 block_swatch_color(uint16_t block_id);

    vox::Renderer* renderer() const { return renderer_; }
    const UIInput& input() const { return input_; }

private:
    vox::Renderer* renderer_ = nullptr;
    UIInput input_{};
    bool block_input_ = false;
    std::vector<Rect> clip_stack_;

    std::string active_slider_id_;
    int active_range_part_ = 0; // 0=none, 1=min, 2=max, 3=span
    float range_drag_anchor_mx_ = 0.0f;
    float range_drag_start_lo_ = 0.0f;
    float range_drag_start_hi_ = 0.0f;
    float slider_drag_anchor_mx_ = 0.0f;
    float slider_drag_start_val_ = 0.0f;
    bool slider_just_released_ = false;

    std::string active_text_id_;
    std::string text_buffer_;
    bool dragging_scrollbar_ = false;
    float scrollbar_drag_offset_ = 0.0f;

    std::string hover_hint_;
    std::unordered_map<std::string, bool> section_open_;

    Rect current_clip() const;
    std::string format_float(float v, int decimals) const;
};

} // namespace editor
