#include "editor_ui.h"
#include "world/terrain_transition.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace editor {

namespace {
constexpr float TEXT_XS = 0.64f;
constexpr float TEXT_SM = 0.72f;
constexpr float TEXT_MD = 0.79f;

// Modern Dark Studio Slate palette
const vox::Vec4 COL_TEXT{0.93f, 0.96f, 0.99f, 1.0f};
const vox::Vec4 COL_TEXT_DIM{0.64f, 0.71f, 0.80f, 1.0f};
const vox::Vec4 COL_TEXT_MUTED{0.48f, 0.56f, 0.66f, 1.0f};
const vox::Vec4 COL_BG_ITEM{0.10f, 0.13f, 0.18f, 0.95f};
const vox::Vec4 COL_BG_HOVER{0.16f, 0.21f, 0.29f, 0.98f};
const vox::Vec4 COL_BG_CARD{0.08f, 0.10f, 0.15f, 0.96f};
const vox::Vec4 COL_BORDER{0.22f, 0.28f, 0.38f, 0.90f};
const vox::Vec4 COL_BORDER_HI{0.48f, 0.74f, 0.98f, 0.98f};
const vox::Vec4 COL_ACCENT{0.20f, 0.56f, 0.90f, 0.98f};
const vox::Vec4 COL_ACCENT_SOFT{0.17f, 0.44f, 0.74f, 0.94f};
const vox::Vec4 COL_TRACK{0.06f, 0.08f, 0.11f, 0.98f};
} // namespace

vox::Vec4 ImmediateUI::block_swatch_color(uint16_t block_id) {
    using namespace voxel::block_ids;
    switch (block_id) {
        case grass:             return {0.34f, 0.68f, 0.30f, 1.0f};
        case dirt:              return {0.52f, 0.36f, 0.24f, 1.0f};
        case stone:             return {0.50f, 0.52f, 0.56f, 1.0f};
        case deepslate:         return {0.30f, 0.32f, 0.38f, 1.0f};
        case sand:              return {0.86f, 0.78f, 0.52f, 1.0f};
        case red_sand:          return {0.80f, 0.44f, 0.24f, 1.0f};
        case sandstone:         return {0.78f, 0.70f, 0.46f, 1.0f};
        case red_sandstone:     return {0.72f, 0.36f, 0.20f, 1.0f};
        case snow:              return {0.90f, 0.95f, 1.00f, 1.0f};
        case ice:               return {0.56f, 0.80f, 0.98f, 1.0f};
        case water:             return {0.20f, 0.48f, 0.86f, 1.0f};
        case podzol:            return {0.48f, 0.34f, 0.20f, 1.0f};
        case mud:               return {0.32f, 0.29f, 0.28f, 1.0f};
        case moss_block:        return {0.32f, 0.58f, 0.24f, 1.0f};
        case terracotta:        return {0.64f, 0.36f, 0.26f, 1.0f};
        case terracotta_orange: return {0.76f, 0.44f, 0.22f, 1.0f};
        case obsidian:          return {0.22f, 0.16f, 0.30f, 1.0f};
        case lava:              return {0.94f, 0.42f, 0.12f, 1.0f};
        case cherry_leaves:     return {0.92f, 0.62f, 0.76f, 1.0f};
        default: {
            // Deterministic vivid pastel fallback for any custom block
            uint32_t h = uint32_t(block_id) * 2654435761u;
            float r = 0.35f + float((h >> 0) & 0x7f) / 255.0f;
            float g = 0.35f + float((h >> 8) & 0x7f) / 255.0f;
            float b = 0.35f + float((h >> 16) & 0x7f) / 255.0f;
            return {r, g, b, 1.0f};
        }
    }
}

void ImmediateUI::begin_frame(vox::Renderer& renderer, const UIInput& input, bool input_blocked_by_popup) {
    renderer_ = &renderer;
    input_ = input;
    block_input_ = input_blocked_by_popup;
    hover_hint_.clear();
    slider_just_released_ = false;
    clip_stack_.clear();
    clip_stack_.push_back({0.0f, 0.0f, float(renderer.screen_width()), float(renderer.screen_height())});

    if (input_.lmb_released || !input_.lmb_down) {
        if (!active_slider_id_.empty()) {
            slider_just_released_ = true;
        }
        active_slider_id_.clear();
        active_range_part_ = 0;
        dragging_scrollbar_ = false;
    }
    if (input_.key_escape) {
        active_text_id_.clear();
        active_slider_id_.clear();
        active_range_part_ = 0;
    }
}

void ImmediateUI::end_frame() {
    renderer_ = nullptr;
}

void ImmediateUI::cancel_text_edit() {
    active_text_id_.clear();
}

void ImmediateUI::register_hint(const Rect& r, const std::string& hint) {
    if (!hint.empty() && is_hovered(r)) {
        hover_hint_ = hint;
    }
}

bool ImmediateUI::is_section_open(const std::string& id, bool default_open) const {
    auto it = section_open_.find(id);
    return (it == section_open_.end()) ? default_open : it->second;
}

Rect ImmediateUI::current_clip() const {
    if (clip_stack_.empty()) return {0, 0, 10000, 10000};
    return clip_stack_.back();
}

void ImmediateUI::push_clip(const Rect& r) {
    Rect p = current_clip();
    float x0 = std::max(p.x, r.x);
    float y0 = std::max(p.y, r.y);
    float x1 = std::min(p.x + p.w, r.x + r.w);
    float y1 = std::min(p.y + p.h, r.y + r.h);
    Rect c{x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0)};
    clip_stack_.push_back(c);
    if (renderer_) renderer_->push_ui_clip(c.x, c.y, c.w, c.h);
}

void ImmediateUI::pop_clip() {
    if (clip_stack_.size() > 1) clip_stack_.pop_back();
    if (renderer_) renderer_->pop_ui_clip();
}

bool ImmediateUI::is_hovered(const Rect& r) const {
    if (block_input_) return false;
    Rect c = current_clip();
    return c.contains(input_.mx, input_.my) && r.contains(input_.mx, input_.my);
}

bool ImmediateUI::is_visible(const Rect& r) const {
    Rect c = current_clip();
    return (r.x + r.w >= c.x) && (r.x <= c.x + c.w) && (r.y + r.h >= c.y) && (r.y <= c.y + c.h);
}

std::string ImmediateUI::format_float(float v, int decimals) const {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", std::clamp(decimals, 0, 6), v);
    return buf;
}

bool ImmediateUI::button(const std::string& label, const Rect& r, bool active,
                         const vox::Vec4& accent, float text_scale, const std::string& hint) {
    if (!renderer_) return false;
    const bool hover = is_hovered(r);
    if (hover && !hint.empty()) hover_hint_ = hint;
    if (is_visible(r)) {
        vox::Vec4 bg = active ? accent : (hover ? COL_BG_HOVER : COL_BG_ITEM);
        if (active && hover) {
            bg.x = std::min(1.0f, bg.x + 0.08f);
            bg.y = std::min(1.0f, bg.y + 0.08f);
            bg.z = std::min(1.0f, bg.z + 0.08f);
        }
        const vox::Vec4 border = (hover || active) ? COL_BORDER_HI : COL_BORDER;
        renderer_->draw_rect(r.x, r.y, r.w, r.h, bg);
        renderer_->draw_rect_outline(r.x, r.y, r.w, r.h, 1.0f, border);

        const float tw = renderer_->measure_text(label, text_scale);
        const float th = renderer_->font_line_height(text_scale);
        renderer_->draw_text(r.x + std::max(4.0f, (r.w - tw) * 0.5f),
                             r.y + (r.h - th) * 0.5f, label, COL_TEXT, text_scale);
    }
    return hover && input_.lmb_clicked;
}

void ImmediateUI::section_header(const std::string& title, float x, float& y, float w) {
    const float h = 24.0f;
    Rect r{x, y, w, h};
    if (renderer_ && is_visible(r)) {
        renderer_->draw_rect(x, y, w, h, {0.13f, 0.18f, 0.26f, 0.94f});
        renderer_->draw_rect(x, y, 3.0f, h, COL_ACCENT);
        const float th = renderer_->font_line_height(TEXT_MD);
        renderer_->draw_text(x + 9.0f, y + (h - th) * 0.5f, title, {0.86f, 0.94f, 1.0f, 1.0f}, TEXT_MD);
    }
    y += h + 6.0f;
}

bool ImmediateUI::collapsible_section(const std::string& id, const std::string& title, const std::string& badge,
                                      float x, float& y, float w, bool default_open,
                                      const vox::Vec4& accent, const std::string& hint) {
    auto it = section_open_.find(id);
    bool open = (it == section_open_.end()) ? default_open : it->second;

    const float h = 26.0f;
    Rect r{x, y, w, h};
    const bool hover = is_hovered(r);
    if (hover) {
        if (!hint.empty()) hover_hint_ = hint;
        else hover_hint_ = std::string(open ? "Click to collapse " : "Click to expand ") + title;
    }
    if (hover && input_.lmb_clicked) {
        open = !open;
        section_open_[id] = open;
    }

    if (renderer_ && is_visible(r)) {
        const vox::Vec4 bg = hover ? vox::Vec4(0.16f, 0.22f, 0.31f, 0.96f)
                                   : (open ? vox::Vec4(0.12f, 0.16f, 0.24f, 0.94f)
                                           : vox::Vec4(0.10f, 0.12f, 0.18f, 0.90f));
        renderer_->draw_rect(x, y, w, h, bg);
        renderer_->draw_rect(x, y, 3.0f, h, open ? accent : vox::Vec4(accent.x * 0.55f, accent.y * 0.55f, accent.z * 0.55f, 0.85f));
        renderer_->draw_rect_outline(x, y, w, h, 1.0f, hover ? COL_BORDER_HI : COL_BORDER);

        const float th = renderer_->font_line_height(TEXT_MD);
        const char* chev = open ? "v" : ">";
        renderer_->draw_text(x + 8.0f, y + (h - th) * 0.5f, chev, open ? accent : COL_TEXT_DIM, TEXT_SM);
        renderer_->draw_text(x + 21.0f, y + (h - th) * 0.5f, title,
                             open ? vox::Vec4(0.92f, 0.96f, 1.0f, 1.0f) : COL_TEXT_DIM, TEXT_MD);

        if (!badge.empty()) {
            const float bw = renderer_->measure_text(badge, TEXT_XS);
            const float bh = renderer_->font_line_height(TEXT_XS);
            const float pill_w = bw + 10.0f;
            const float pill_x = x + w - pill_w - 6.0f;
            const float pill_y = y + 4.0f;
            renderer_->draw_rect(pill_x, pill_y, pill_w, h - 8.0f, {0.07f, 0.09f, 0.13f, 0.88f});
            renderer_->draw_text(pill_x + 5.0f, y + (h - bh) * 0.5f, badge, COL_TEXT_DIM, TEXT_XS);
        }
    }

    y += h + (open ? 6.0f : 4.0f);
    return open;
}

void ImmediateUI::status_banner(const std::string& text, const vox::Vec4& accent, float x, float& y, float w) {
    const float h = 24.0f;
    Rect r{x, y, w, h};
    if (renderer_ && is_visible(r)) {
        renderer_->draw_rect(x, y, w, h, {accent.x * 0.22f, accent.y * 0.22f, accent.z * 0.22f, 0.92f});
        renderer_->draw_rect(x, y, 3.0f, h, accent);
        renderer_->draw_rect_outline(x, y, w, h, 1.0f, {accent.x * 0.65f, accent.y * 0.65f, accent.z * 0.65f, 0.90f});
        const float th = renderer_->font_line_height(TEXT_XS);
        renderer_->draw_text(x + 9.0f, y + (h - th) * 0.5f, text, {0.94f, 0.97f, 1.0f, 1.0f}, TEXT_XS);
    }
    y += h + 6.0f;
}

void ImmediateUI::label_row(const std::string& left, const std::string& right, float x, float& y, float w) {
    const float h = 20.0f;
    Rect r{x, y, w, h};
    if (renderer_ && is_visible(r)) {
        const float th = renderer_->font_line_height(TEXT_SM);
        renderer_->draw_text(x + 2.0f, y + (h - th) * 0.5f, left, COL_TEXT_DIM, TEXT_SM);
        if (!right.empty()) {
            const float rw = renderer_->measure_text(right, TEXT_SM);
            renderer_->draw_text(x + w - rw - 2.0f, y + (h - th) * 0.5f, right, COL_TEXT, TEXT_SM);
        }
    }
    y += h + 2.0f;
}

bool ImmediateUI::toggle(const std::string& label, bool& value, float x, float& y, float w, const std::string& hint) {
    const float h = 26.0f;
    Rect r{x, y, w, h};
    const bool hover = is_hovered(r);
    if (hover && !hint.empty()) hover_hint_ = hint;
    bool changed = false;
    if (hover && input_.lmb_clicked) {
        value = !value;
        changed = true;
    }
    if (renderer_ && is_visible(r)) {
        renderer_->draw_rect(x, y, w, h, hover ? COL_BG_HOVER : COL_BG_ITEM);
        renderer_->draw_rect_outline(x, y, w, h, 1.0f, hover ? COL_BORDER_HI : COL_BORDER);
        const float th = renderer_->font_line_height(TEXT_SM);
        renderer_->draw_text(x + 8.0f, y + (h - th) * 0.5f, label, COL_TEXT, TEXT_SM);

        const float pill_w = 44.0f;
        const float pill_h = 18.0f;
        const float px = x + w - pill_w - 6.0f;
        const float py = y + (h - pill_h) * 0.5f;
        renderer_->draw_rect(px, py, pill_w, pill_h,
                             value ? vox::Vec4(0.16f, 0.56f, 0.36f, 0.96f) : vox::Vec4(0.20f, 0.23f, 0.29f, 0.96f));
        renderer_->draw_rect_outline(px, py, pill_w, pill_h, 1.0f,
                                     value ? vox::Vec4(0.32f, 0.80f, 0.54f, 0.95f) : COL_BORDER);
        const float knob_x = value ? (px + pill_w - 14.0f) : (px + 2.0f);
        renderer_->draw_rect(knob_x, py + 2.0f, 12.0f, pill_h - 4.0f, {0.95f, 0.98f, 1.0f, 1.0f});
    }
    y += h + 4.0f;
    return changed;
}

bool ImmediateUI::slider_float(const std::string& id, const std::string& label, float& value,
                               float min_v, float max_v, float step, int decimals,
                               float x, float& y, float w, bool log_scale,
                               const std::string& hint) {
    const float h = 36.0f;
    Rect full{x, y, w, h};
    const float btn_w = 19.0f;
    const float track_y = y + 19.0f;
    const float track_h = 11.0f;
    Rect minus_r{x, track_y - 2.0f, btn_w, track_h + 4.0f};
    Rect plus_r{x + w - btn_w, track_y - 2.0f, btn_w, track_h + 4.0f};
    Rect track_r{x + btn_w + 5.0f, track_y - 2.0f, w - 2.0f * (btn_w + 5.0f), track_h + 4.0f};

    const std::string val_str = format_float(value, decimals);
    const float val_box_w = std::max(54.0f, renderer_ ? (renderer_->measure_text(val_str, TEXT_SM) + 12.0f) : 60.0f);
    Rect val_r{x + w - val_box_w, y - 1.0f, val_box_w, 16.0f};

    if (is_hovered(full)) {
        if (!hint.empty()) hover_hint_ = hint;
        else hover_hint_ = "Drag to adjust | Shift+Drag: fine tune | Click value to type";
    }

    bool changed = false;
    const float prev = value;

    const bool use_log = log_scale && min_v > 0.0f && max_v > min_v;
    auto val_to_t = [&](float v) -> float {
        float cl = std::clamp(v, min_v, max_v);
        if (use_log) {
            return std::clamp((std::log(cl) - std::log(min_v)) / (std::log(max_v) - std::log(min_v)), 0.0f, 1.0f);
        }
        return std::clamp((cl - min_v) / std::max(1e-7f, max_v - min_v), 0.0f, 1.0f);
    };
    auto t_to_val = [&](float t) -> float {
        t = std::clamp(t, 0.0f, 1.0f);
        float v = use_log ? std::exp(std::log(min_v) + t * (std::log(max_v) - std::log(min_v)))
                          : (min_v + t * (max_v - min_v));
        if (step > 0.0f && !input_.shift_down) {
            v = std::round(v / step) * step;
        }
        return std::clamp(v, min_v, max_v);
    };

    // Click-value-to-type exact number
    const std::string text_id = "sv_" + id;
    const bool val_hover = is_hovered(val_r);
    auto commit_text_val = [&]() {
        try {
            if (!text_buffer_.empty() && text_buffer_ != "-" && text_buffer_ != ".") {
                float parsed = std::stof(text_buffer_);
                value = std::clamp(parsed, min_v, max_v);
            }
        } catch (...) {}
        active_text_id_.clear();
    };
    if (input_.lmb_clicked) {
        if (val_hover) {
            active_text_id_ = text_id;
            text_buffer_ = val_str;
            active_slider_id_.clear();
        } else if (active_text_id_ == text_id) {
            commit_text_val();
        }
    }
    const bool editing_val = (active_text_id_ == text_id);
    if (editing_val) {
        for (char c : input_.typed_text) {
            if ((c >= '0' && c <= '9') || c == '.' || (c == '-' && text_buffer_.empty())) {
                if (text_buffer_.size() < 14) text_buffer_.push_back(c);
            }
        }
        if (input_.key_backspace && !text_buffer_.empty()) text_buffer_.pop_back();
        if (input_.key_enter) commit_text_val();
    }

    if (is_hovered(minus_r) && input_.lmb_clicked) {
        float delta = step > 0.0f ? step : (max_v - min_v) * 0.02f;
        if (input_.shift_down) delta *= 0.25f;
        value = std::clamp(value - delta, min_v, max_v);
    } else if (is_hovered(plus_r) && input_.lmb_clicked) {
        float delta = step > 0.0f ? step : (max_v - min_v) * 0.02f;
        if (input_.shift_down) delta *= 0.25f;
        value = std::clamp(value + delta, min_v, max_v);
    }

    const bool track_hover = is_hovered(track_r);
    if (track_hover && input_.lmb_clicked) {
        active_slider_id_ = id;
        active_text_id_.clear();
        slider_drag_anchor_mx_ = input_.mx;
        slider_drag_start_val_ = value;
    }
    if (!block_input_ && input_.lmb_down && active_slider_id_ == id) {
        if (input_.shift_down) {
            // Fine-precision relative drag
            float dt = (input_.mx - slider_drag_anchor_mx_) / std::max(1.0f, track_r.w) * 0.20f;
            float base_t = val_to_t(slider_drag_start_val_);
            value = t_to_val(base_t + dt);
        } else {
            float t = (input_.mx - track_r.x) / std::max(1.0f, track_r.w);
            value = t_to_val(t);
            slider_drag_anchor_mx_ = input_.mx;
            slider_drag_start_val_ = value;
        }
    }

    if (std::abs(value - prev) > 1e-7f) changed = true;

    if (renderer_ && is_visible(full)) {
        const bool active = (active_slider_id_ == id);
        renderer_->draw_text(x + 1.0f, y, label, (active || editing_val) ? COL_TEXT : COL_TEXT_DIM, TEXT_SM);

        if (editing_val || val_hover) {
            renderer_->draw_rect(val_r.x, val_r.y, val_r.w, val_r.h,
                                 editing_val ? vox::Vec4(0.14f, 0.24f, 0.38f, 0.98f) : vox::Vec4(0.14f, 0.18f, 0.25f, 0.90f));
            renderer_->draw_rect_outline(val_r.x, val_r.y, val_r.w, val_r.h, 1.0f, COL_BORDER_HI);
        }
        const std::string shown_val = editing_val ? (text_buffer_ + "|") : format_float(value, decimals);
        const float vw = renderer_->measure_text(shown_val, TEXT_SM);
        renderer_->draw_text(x + w - vw - 4.0f, y, shown_val,
                             editing_val ? vox::Vec4(0.95f, 0.99f, 1.0f, 1.0f) : COL_TEXT, TEXT_SM);

        auto draw_mini_btn = [&](const Rect& br, const char* sym) {
            bool bh = is_hovered(br);
            renderer_->draw_rect(br.x, br.y, br.w, br.h, bh ? COL_BG_HOVER : COL_BG_ITEM);
            renderer_->draw_rect_outline(br.x, br.y, br.w, br.h, 1.0f, bh ? COL_BORDER_HI : COL_BORDER);
            float sw = renderer_->measure_text(sym, 0.70f);
            float sh = renderer_->font_line_height(0.70f);
            renderer_->draw_text(br.x + (br.w - sw) * 0.5f, br.y + (br.h - sh) * 0.5f, sym, COL_TEXT, 0.70f);
        };
        draw_mini_btn(minus_r, "-");
        draw_mini_btn(plus_r, "+");

        // Track
        renderer_->draw_rect(track_r.x, track_y, track_r.w, track_h, COL_TRACK);
        const float t = val_to_t(value);
        const float fill_w = t * track_r.w;
        if (fill_w > 0.5f) {
            renderer_->draw_rect(track_r.x, track_y, fill_w, track_h, active ? COL_ACCENT : COL_ACCENT_SOFT);
        }
        renderer_->draw_rect_outline(track_r.x, track_y, track_r.w, track_h, 1.0f,
                                     (active || track_hover) ? COL_BORDER_HI : COL_BORDER);

        // Knob
        const float knob_w = 8.0f;
        const float kx = std::clamp(track_r.x + fill_w - knob_w * 0.5f, track_r.x, track_r.x + track_r.w - knob_w);
        renderer_->draw_rect(kx, track_y - 2.0f, knob_w, track_h + 4.0f,
                             active ? vox::Vec4(0.96f, 0.99f, 1.0f, 1.0f) : vox::Vec4(0.78f, 0.87f, 0.97f, 1.0f));
    }

    y += h + 3.0f;
    return changed;
}

bool ImmediateUI::slider_int(const std::string& id, const std::string& label, int& value,
                             int min_v, int max_v, float x, float& y, float w, const std::string& hint) {
    float fv = float(value);
    bool changed = slider_float(id, label, fv, float(min_v), float(max_v), 1.0f, 0, x, y, w, false, hint);
    int iv = std::clamp(int(std::lround(fv)), min_v, max_v);
    if (iv != value) {
        value = iv;
        return true;
    }
    return changed;
}

bool ImmediateUI::range_slider_float(const std::string& id, const std::string& label,
                                     float& lo_val, float& hi_val,
                                     float min_v, float max_v, float step, int decimals,
                                     float x, float& y, float w,
                                     const std::string& hint) {
    const float h = 38.0f;
    Rect full{x, y, w, h};
    const float track_y = y + 20.0f;
    const float track_h = 12.0f;
    Rect track_r{x, track_y - 2.0f, w, track_h + 4.0f};

    if (is_hovered(full)) {
        if (!hint.empty()) hover_hint_ = hint;
        else hover_hint_ = "Drag left/right handle to resize range, or drag middle bar to shift";
    }

    const float prev_lo = lo_val;
    const float prev_hi = hi_val;
    const float span_all = std::max(1e-6f, max_v - min_v);
    auto val_to_x = [&](float v) {
        float t = std::clamp((v - min_v) / span_all, 0.0f, 1.0f);
        return x + t * w;
    };
    auto snap = [&](float v) {
        if (step > 0.0f && !input_.shift_down) v = std::round(v / step) * step;
        return std::clamp(v, min_v, max_v);
    };

    const float lx = val_to_x(lo_val);
    const float hx = val_to_x(hi_val);
    const float handle_w = 10.0f;

    const bool track_hover = is_hovered(track_r);
    if (track_hover && input_.lmb_clicked) {
        active_slider_id_ = id;
        active_text_id_.clear();
        range_drag_anchor_mx_ = input_.mx;
        range_drag_start_lo_ = lo_val;
        range_drag_start_hi_ = hi_val;

        const float d_lo = std::abs(input_.mx - lx);
        const float d_hi = std::abs(input_.mx - hx);
        if (input_.mx > lx + 6.0f && input_.mx < hx - 6.0f && (hx - lx) > 22.0f) {
            active_range_part_ = 3; // drag whole span
        } else if (d_lo <= d_hi) {
            active_range_part_ = 1; // min handle
        } else {
            active_range_part_ = 2; // max handle
        }
    }

    if (!block_input_ && input_.lmb_down && active_slider_id_ == id) {
        const float scale = input_.shift_down ? 0.25f : 1.0f;
        const float delta_val = ((input_.mx - range_drag_anchor_mx_) / std::max(1.0f, w)) * span_all * scale;
        if (active_range_part_ == 1) {
            lo_val = snap(range_drag_start_lo_ + delta_val);
            if (lo_val > hi_val) lo_val = hi_val;
        } else if (active_range_part_ == 2) {
            hi_val = snap(range_drag_start_hi_ + delta_val);
            if (hi_val < lo_val) hi_val = lo_val;
        } else if (active_range_part_ == 3) {
            const float width = range_drag_start_hi_ - range_drag_start_lo_;
            float new_lo = std::clamp(range_drag_start_lo_ + delta_val, min_v, max_v - width);
            if (step > 0.0f && !input_.shift_down) new_lo = std::round(new_lo / step) * step;
            new_lo = std::clamp(new_lo, min_v, max_v - width);
            lo_val = new_lo;
            hi_val = std::clamp(new_lo + width, min_v, max_v);
        }
    }

    if (renderer_ && is_visible(full)) {
        const bool active = (active_slider_id_ == id);
        renderer_->draw_text(x + 1.0f, y, label, active ? COL_TEXT : COL_TEXT_DIM, TEXT_SM);
        const std::string readout = format_float(lo_val, decimals) + " .. " + format_float(hi_val, decimals);
        const float rw = renderer_->measure_text(readout, TEXT_SM);
        renderer_->draw_text(x + w - rw - 1.0f, y, readout, COL_TEXT, TEXT_SM);

        renderer_->draw_rect(x, track_y, w, track_h, COL_TRACK);
        const float x0 = val_to_x(lo_val);
        const float x1 = val_to_x(hi_val);
        renderer_->draw_rect(x0, track_y, std::max(2.0f, x1 - x0), track_h,
                             (active && active_range_part_ == 3) ? vox::Vec4(0.28f, 0.68f, 0.98f, 0.98f)
                                                                 : vox::Vec4(0.20f, 0.52f, 0.84f, 0.92f));
        renderer_->draw_rect_outline(x, track_y, w, track_h, 1.0f,
                                     (active || track_hover) ? COL_BORDER_HI : COL_BORDER);

        const float lh_x = std::clamp(x0 - handle_w * 0.5f, x, x + w - handle_w);
        const float hh_x = std::clamp(x1 - handle_w * 0.5f, x, x + w - handle_w);
        renderer_->draw_rect(lh_x, track_y - 2.0f, handle_w, track_h + 4.0f,
                             (active && active_range_part_ == 1) ? vox::Vec4(1.0f, 0.94f, 0.68f, 1.0f)
                                                                 : vox::Vec4(0.84f, 0.92f, 1.0f, 1.0f));
        renderer_->draw_rect(hh_x, track_y - 2.0f, handle_w, track_h + 4.0f,
                             (active && active_range_part_ == 2) ? vox::Vec4(1.0f, 0.94f, 0.68f, 1.0f)
                                                                 : vox::Vec4(0.84f, 0.92f, 1.0f, 1.0f));
    }

    y += h + 4.0f;
    return (std::abs(lo_val - prev_lo) > 1e-6f) || (std::abs(hi_val - prev_hi) > 1e-6f);
}

bool ImmediateUI::range_slider_int(const std::string& id, const std::string& label,
                                   int& lo_val, int& hi_val,
                                   int min_v, int max_v,
                                   float x, float& y, float w,
                                   const std::string& hint) {
    float flo = float(lo_val);
    float fhi = float(hi_val);
    bool changed = range_slider_float(id, label, flo, fhi, float(min_v), float(max_v), 1.0f, 0, x, y, w, hint);
    int ilo = std::clamp(int(std::lround(flo)), min_v, max_v);
    int ihi = std::clamp(int(std::lround(fhi)), ilo, max_v);
    if (ilo != lo_val || ihi != hi_val) {
        lo_val = ilo;
        hi_val = ihi;
        return true;
    }
    return changed;
}

bool ImmediateUI::int_field(const std::string& id, const std::string& label, int32_t& value,
                            int32_t step, int32_t min_v, int32_t max_v, const Rect& r,
                            const std::string& hint) {
    if (!renderer_) return false;
    if (is_hovered(r) && !hint.empty()) hover_hint_ = hint;
    bool changed = false;
    const float lbl_w = label.empty() ? 0.0f : std::min(r.w * 0.36f, renderer_->measure_text(label, TEXT_SM) + 8.0f);
    const float btn_w = 21.0f;
    Rect minus_r{r.x + lbl_w, r.y, btn_w, r.h};
    Rect plus_r{r.x + r.w - btn_w, r.y, btn_w, r.h};
    Rect box_r{minus_r.x + btn_w + 2.0f, r.y, std::max(28.0f, plus_r.x - (minus_r.x + btn_w) - 4.0f), r.h};

    if (is_hovered(minus_r) && input_.lmb_clicked) {
        value = std::clamp<int32_t>(value - step, min_v, max_v);
        if (active_text_id_ == id) text_buffer_ = std::to_string(value);
        changed = true;
    }
    if (is_hovered(plus_r) && input_.lmb_clicked) {
        value = std::clamp<int32_t>(value + step, min_v, max_v);
        if (active_text_id_ == id) text_buffer_ = std::to_string(value);
        changed = true;
    }

    const bool box_hover = is_hovered(box_r);
    if (input_.lmb_clicked) {
        if (box_hover) {
            active_text_id_ = id;
            text_buffer_ = std::to_string(value);
        } else if (active_text_id_ == id) {
            try {
                if (!text_buffer_.empty() && text_buffer_ != "-") {
                    int64_t parsed = std::stoll(text_buffer_);
                    int32_t cl = static_cast<int32_t>(std::clamp<int64_t>(parsed, min_v, max_v));
                    if (cl != value) {
                        value = cl;
                        changed = true;
                    }
                }
            } catch (...) {}
            active_text_id_.clear();
        }
    }

    const bool editing = (active_text_id_ == id);
    if (editing) {
        for (char c : input_.typed_text) {
            if ((c >= '0' && c <= '9') || (c == '-' && text_buffer_.empty())) {
                if (text_buffer_.size() < 12) text_buffer_.push_back(c);
            }
        }
        try {
            if (!text_buffer_.empty()) {
                value = std::stoi(text_buffer_);
            }
        } catch (const std::invalid_argument&) {
            // Mantém o último valor válido enquanto o usuário digita.
        } catch (const std::out_of_range&) {
            // Ignora valores fora do limite do tipo.
        }
        if (input_.key_enter) {
            try {
                if (!text_buffer_.empty() && text_buffer_ != "-") {
                    int64_t parsed = std::stoll(text_buffer_);
                    int32_t cl = static_cast<int32_t>(std::clamp<int64_t>(parsed, min_v, max_v));
                    if (cl != value) {
                        value = cl;
                        changed = true;
                    }
                }
            } catch (...) {}
            active_text_id_.clear();
        }
    }

    if (is_visible(r)) {
        const float th = renderer_->font_line_height(TEXT_SM);
        if (!label.empty()) {
            renderer_->draw_text(r.x, r.y + (r.h - th) * 0.5f, label, COL_TEXT_DIM, TEXT_SM);
        }
        auto draw_step_btn = [&](const Rect& br, const char* sym) {
            bool bh = is_hovered(br);
            renderer_->draw_rect(br.x, br.y, br.w, br.h, bh ? COL_BG_HOVER : COL_BG_ITEM);
            renderer_->draw_rect_outline(br.x, br.y, br.w, br.h, 1.0f, bh ? COL_BORDER_HI : COL_BORDER);
            float sw = renderer_->measure_text(sym, TEXT_SM);
            renderer_->draw_text(br.x + (br.w - sw) * 0.5f, br.y + (br.h - th) * 0.5f, sym, COL_TEXT, TEXT_SM);
        };
        draw_step_btn(minus_r, "-");
        draw_step_btn(plus_r, "+");

        renderer_->draw_rect(box_r.x, box_r.y, box_r.w, box_r.h, editing ? vox::Vec4(0.14f, 0.22f, 0.34f, 0.98f) : COL_TRACK);
        renderer_->draw_rect_outline(box_r.x, box_r.y, box_r.w, box_r.h, 1.0f,
                                     (editing || box_hover) ? COL_BORDER_HI : COL_BORDER);
        std::string shown = editing ? (text_buffer_ + "|") : std::to_string(value);
        float sw = renderer_->measure_text(shown, TEXT_SM);
        renderer_->draw_text(box_r.x + std::max(4.0f, (box_r.w - sw) * 0.5f),
                             box_r.y + (box_r.h - th) * 0.5f, shown, COL_TEXT, TEXT_SM);
    }

    return changed;
}

bool ImmediateUI::text_field(const std::string& id, const std::string& label, std::string& value,
                             float x, float& y, float w, const std::string& hint, bool allow_spaces) {
    const float h = 26.0f;
    const float lbl_w = 88.0f;
    Rect box{x + lbl_w, y, std::max(60.0f, w - lbl_w), h};
    Rect full{x, y, w, h};
    if (is_hovered(full) && !hint.empty()) hover_hint_ = hint;
    bool changed = false;

    const bool hover = is_hovered(box);
    if (input_.lmb_clicked) {
        if (hover) {
            active_text_id_ = id;
            text_buffer_ = value;
        } else if (active_text_id_ == id) {
            if (text_buffer_ != value) {
                value = text_buffer_;
                changed = true;
            }
            active_text_id_.clear();
        }
    }

    const bool editing = (active_text_id_ == id);
    if (editing) {
        for (char c : input_.typed_text) {
            char out = c;
            if (out == ' ' && !allow_spaces) out = '_';
            if ((out >= 'a' && out <= 'z') || (out >= 'A' && out <= 'Z') ||
                (out >= '0' && out <= '9') || out == '_' || out == '-' ||
                (allow_spaces && out == ' ')) {
                if (text_buffer_.size() < 80) {
                    text_buffer_.push_back(out);
                    if (text_buffer_ != value) {
                        value = text_buffer_;
                        changed = true;
                    }
                }
            }
        }
        if (input_.key_backspace && !text_buffer_.empty()) {
            text_buffer_.pop_back();
            if (text_buffer_ != value) {
                value = text_buffer_;
                changed = true;
            }
        }
        if (input_.key_enter) {
            if (text_buffer_ != value) {
                value = text_buffer_;
                changed = true;
            }
            active_text_id_.clear();
        }
    }

    if (renderer_ && is_visible(full)) {
        const float th = renderer_->font_line_height(TEXT_SM);
        renderer_->draw_text(x + 1.0f, y + (h - th) * 0.5f, label, COL_TEXT_DIM, TEXT_SM);
        renderer_->draw_rect(box.x, box.y, box.w, box.h, editing ? vox::Vec4(0.14f, 0.22f, 0.34f, 0.98f) : COL_TRACK);
        renderer_->draw_rect_outline(box.x, box.y, box.w, box.h, 1.0f, (editing || hover) ? COL_BORDER_HI : COL_BORDER);
        std::string shown = editing ? (text_buffer_ + "|") : value;
        renderer_->draw_text(box.x + 6.0f, box.y + (box.h - th) * 0.5f, shown, COL_TEXT, TEXT_SM);
    }

    y += h + 5.0f;
    return changed;
}

bool ImmediateUI::enum_row(const std::string& label, int& selected,
                           const std::vector<std::string>& options, float x, float& y, float w,
                           const std::string& hint) {
    if (options.empty()) return false;
    const float h = 24.0f;
    const float lbl_h = label.empty() ? 0.0f : 17.0f;
    if (is_hovered({x, y, w, lbl_h + h}) && !hint.empty()) hover_hint_ = hint;
    if (renderer_ && !label.empty() && is_visible({x, y, w, lbl_h})) {
        renderer_->draw_text(x + 1.0f, y, label, COL_TEXT_DIM, TEXT_SM);
    }
    const float by = y + lbl_h;
    const float gap = 3.0f;
    const float bw = (w - gap * float(options.size() - 1)) / float(options.size());
    bool changed = false;
    const float tscale = options.size() >= 5 ? 0.62f : 0.70f;
    for (int i = 0; i < int(options.size()); ++i) {
        Rect br{x + float(i) * (bw + gap), by, bw, h};
        if (button(options[i], br, selected == i, COL_ACCENT, tscale, hint)) {
            if (selected != i) {
                selected = i;
                changed = true;
            }
        }
    }
    y = by + h + 6.0f;
    return changed;
}

bool ImmediateUI::block_button(const std::string& label, uint16_t block_id,
                               const vox::BlockRegistry& block_reg, float x, float& y, float w,
                               const std::string& hint) {
    const float h = 28.0f;
    const float lbl_w = 112.0f;
    Rect btn{x + lbl_w, y, std::max(80.0f, w - lbl_w), h};
    Rect full{x, y, w, h};
    const bool hover = is_hovered(btn);
    if (is_hovered(full)) {
        hover_hint_ = !hint.empty() ? hint : "Click to open visual block picker";
    }

    if (renderer_ && is_visible(full)) {
        const float th = renderer_->font_line_height(TEXT_SM);
        renderer_->draw_text(x + 1.0f, y + (h - th) * 0.5f, label, COL_TEXT_DIM, TEXT_SM);
        renderer_->draw_rect(btn.x, btn.y, btn.w, btn.h, hover ? COL_BG_HOVER : COL_BG_ITEM);
        renderer_->draw_rect_outline(btn.x, btn.y, btn.w, btn.h, 1.0f, hover ? COL_BORDER_HI : COL_BORDER);

        const float icon_sz = 20.0f;
        renderer_->draw_block_icon(btn.x + 5.0f, btn.y + (btn.h - icon_sz) * 0.5f, icon_sz, block_id);
        const auto& def = block_reg.get(block_id);
        const std::string bname = def.name.empty() ? ("id:" + std::to_string(block_id)) : def.name;
        renderer_->draw_text(btn.x + 30.0f, btn.y + (btn.h - th) * 0.5f, bname, COL_TEXT, TEXT_SM);
        const float aw = renderer_->measure_text("v", 0.68f);
        renderer_->draw_text(btn.x + btn.w - aw - 7.0f, btn.y + (btn.h - th) * 0.5f, "v", COL_TEXT_DIM, 0.68f);
    }

    y += h + 4.0f;
    return hover && input_.lmb_clicked;
}

int ImmediateUI::climate_spectrum_bar(const std::vector<vox::BiomeDefinition>& biomes,
                                      size_t selected_idx, float x, float& y, float w) {
    const float header_h = 16.0f;
    const float lane_h = 18.0f;
    const float lane_gap = 4.0f;
    const float box_h = header_h + lane_h * 2.0f + lane_gap + 16.0f;
    Rect box{x, y, w, box_h};
    int clicked_idx = -1;

    if (!renderer_ || !is_visible(box)) {
        y += box_h + 6.0f;
        return -1;
    }

    renderer_->draw_rect(x, y, w, box_h, COL_BG_CARD);
    renderer_->draw_rect_outline(x, y, w, box_h, 1.0f, COL_BORDER);

    const float pad = 6.0f;
    const float bx = x + pad;
    const float bw = w - pad * 2.0f;
    const float lane0_y = y + header_h + 2.0f; // Common LAND biomes
    const float lane1_y = lane0_y + lane_h + lane_gap; // Rare LAND biomes

    std::string hovered_info;
    // Background tracks
    renderer_->draw_rect(bx, lane0_y, bw, lane_h, COL_TRACK);
    renderer_->draw_rect(bx, lane1_y, bw, lane_h, COL_TRACK);

    // Subtle 0.25 / 0.50 / 0.75 grid ticks
    for (int t = 1; t <= 3; ++t) {
        const float gx = bx + bw * (float(t) * 0.25f);
        renderer_->draw_rect(gx, lane0_y, 1.0f, lane_h * 2.0f + lane_gap, {0.20f, 0.26f, 0.36f, 0.60f});
    }

    // Draw common biomes on top lane, rare biomes on bottom lane (selected last so highlight is on top)
    auto draw_band = [&](size_t idx, bool is_selected) {
        const auto& b = biomes[idx];
        if (b.kind != vox::BiomeKind::LAND) return;
        const float ly = (b.rarity <= 1) ? lane0_y : lane1_y;
        const float x0 = bx + std::clamp(b.climate_min, 0.0f, 1.0f) * bw;
        const float x1 = bx + std::clamp(b.climate_max, 0.0f, 1.0f) * bw;
        const float seg_w = std::max(4.0f, x1 - x0);
        Rect seg{x0, ly, seg_w, lane_h};
        const bool hov = is_hovered(seg);

        vox::Vec4 col = block_swatch_color(b.surface);
        col.w = is_selected ? 0.96f : (hov ? 0.85f : 0.60f);
        renderer_->draw_rect(seg.x, seg.y + 1.0f, seg.w, seg.h - 2.0f, col);
        renderer_->draw_rect_outline(seg.x, seg.y, seg.w, seg.h, is_selected ? 2.0f : 1.0f,
                                     is_selected ? vox::Vec4(1.0f, 0.96f, 0.55f, 1.0f)
                                                 : (hov ? COL_BORDER_HI : vox::Vec4(0.08f, 0.10f, 0.14f, 0.85f)));

        // Draw relief anchor pin for selected biome
        if (is_selected) {
            const float ax = bx + std::clamp(b.height_anchor, 0.0f, 1.0f) * bw;
            renderer_->draw_rect(ax - 1.5f, lane0_y - 2.0f, 3.0f, lane_h * 2.0f + lane_gap + 4.0f,
                                 {1.0f, 0.94f, 0.48f, 0.95f});
        }

        if (hov) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%s [%.2f..%.2f]%s",
                          b.name.c_str(), b.climate_min, b.climate_max,
                          b.rarity > 1 ? " (rare)" : "");
            hovered_info = buf;
            hover_hint_ = std::string("Click to select biome '") + b.name + "' (yellow pin = relief anchor)";
            if (input_.lmb_clicked) {
                clicked_idx = int(idx);
            }
        }
    };

    for (size_t i = 0; i < biomes.size(); ++i) {
        if (i != selected_idx) draw_band(i, false);
    }
    if (selected_idx < biomes.size()) {
        draw_band(selected_idx, true);
    }

    // Header label + hover readout
    renderer_->draw_text(bx, y + 3.0f, "Climate Spectrum (Common / Rare)", COL_TEXT_DIM, TEXT_XS);
    if (!hovered_info.empty()) {
        const float hw = renderer_->measure_text(hovered_info, TEXT_XS);
        renderer_->draw_text(bx + bw - hw, y + 3.0f, hovered_info, {0.96f, 0.92f, 0.58f, 1.0f}, TEXT_XS);
    } else if (selected_idx < biomes.size()) {
        const auto& sb = biomes[selected_idx];
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Anchor %.2f", sb.height_anchor);
        const float hw = renderer_->measure_text(buf, TEXT_XS);
        renderer_->draw_text(bx + bw - hw, y + 3.0f, buf, {0.72f, 0.88f, 1.0f, 1.0f}, TEXT_XS);
    }

    // Axis ticks footer
    const float fy = lane1_y + lane_h + 2.0f;
    renderer_->draw_text(bx, fy, "0.0 Cold", COL_TEXT_MUTED, 0.58f);
    const std::string mid_lbl = "0.5 Temperate";
    renderer_->draw_text(bx + (bw - renderer_->measure_text(mid_lbl, 0.58f)) * 0.5f, fy, mid_lbl, COL_TEXT_MUTED, 0.58f);
    const std::string hi_lbl = "Hot 1.0";
    renderer_->draw_text(bx + bw - renderer_->measure_text(hi_lbl, 0.58f), fy, hi_lbl, COL_TEXT_MUTED, 0.58f);

    y += box_h + 6.0f;
    return clicked_idx;
}

void ImmediateUI::transition_preview_graph(const vox::BiomeDefinition& biome_a,
                                           const vox::BiomeDefinition& biome_b,
                                           const vox::BiomeTransitionRule* rule,
                                           float x, float& y, float w) {
    const float box_h = 138.0f;
    Rect box{x, y, w, box_h};
    if (!renderer_ || !is_visible(box)) {
        y += box_h + 6.0f;
        return;
    }

    if (is_hovered(box)) {
        hover_hint_ = "Live 2D cross-section: elevation curve (top), surface material mix (middle), flora density (bottom)";
    }

    renderer_->draw_rect(x, y, w, box_h, COL_BG_CARD);
    renderer_->draw_rect_outline(x, y, w, box_h, 1.0f, COL_BORDER);

    const float pad = 8.0f;
    const float gx = x + pad;
    const float gw = w - pad * 2.0f;

    // Top legend: [icon] A  --->  B [icon]
    renderer_->draw_block_icon(gx, y + 5.0f, 15.0f, biome_a.surface);
    renderer_->draw_text(gx + 19.0f, y + 6.0f, biome_a.name, {0.82f, 0.94f, 1.0f, 1.0f}, TEXT_XS);

    const std::string b_lbl = biome_b.name;
    const float b_lw = renderer_->measure_text(b_lbl, TEXT_XS);
    renderer_->draw_block_icon(gx + gw - 15.0f, y + 5.0f, 15.0f, biome_b.surface);
    renderer_->draw_text(gx + gw - 19.0f - b_lw, y + 6.0f, b_lbl, {0.98f, 0.88f, 0.72f, 1.0f}, TEXT_XS);

    // Elevation plot area
    const float plot_y = y + 24.0f;
    const float plot_h = 74.0f;
    renderer_->draw_rect(gx, plot_y, gw, plot_h, {0.05f, 0.07f, 0.11f, 0.98f});

    // Horizontal guide lines & vertical 50% seam line
    for (int i = 1; i <= 3; ++i) {
        const float gy = plot_y + plot_h * (float(i) * 0.25f);
        renderer_->draw_rect(gx, gy, gw, 1.0f, {0.14f, 0.18f, 0.25f, 0.75f});
    }
    renderer_->draw_rect(gx + gw * 0.5f, plot_y, 1.0f, plot_h, {0.95f, 0.80f, 0.36f, 0.55f});

    // Representative biome heights
    const float ha = biome_a.base_height + biome_a.height_bias + biome_a.ridge_amplitude * 0.28f;
    const float hb = biome_b.base_height + biome_b.height_bias + biome_b.ridge_amplitude * 0.28f;
    const float elev_off = (rule && rule->enabled) ? rule->elevation_offset : 0.0f;

    float min_h = std::min(ha, hb) + std::min(0.0f, elev_off) - 6.0f;
    float max_h = std::max(ha, hb) + std::max(0.0f, elev_off) + 6.0f;
    if (max_h - min_h < 16.0f) {
        const float mid = 0.5f * (min_h + max_h);
        min_h = mid - 8.0f;
        max_h = mid + 8.0f;
    }

    const int cols = std::clamp(int(gw / 3.0f), 32, 120);
    const float col_w = gw / float(cols);
    const vox::Vec4 col_a = block_swatch_color(biome_a.surface);
    const vox::Vec4 col_b = block_swatch_color(biome_b.surface);
    const vox::Vec4 col_buf = (rule && rule->use_transition_block)
                                  ? block_swatch_color(rule->transition_surface)
                                  : vox::Vec4(0.55f, 0.55f, 0.55f, 1.0f);

    const float mat_y = plot_y + plot_h + 5.0f;
    const float mat_h = 14.0f;
    const float flora_y = mat_y + mat_h + 4.0f;
    const float flora_h = 8.0f;

    // Highlight transition width corridor on plot
    const float rule_w = (rule && rule->enabled) ? rule->width : 0.12f;
    const float half_w_norm = std::clamp(rule_w / 0.50f, 0.04f, 0.50f);
    renderer_->draw_rect(gx + (0.5f - half_w_norm) * gw, plot_y,
                         2.0f * half_w_norm * gw, plot_h, {0.26f, 0.44f, 0.78f, 0.12f});

    for (int i = 0; i < cols; ++i) {
        const float u = (float(i) + 0.5f) / float(cols); // 0..1 across preview
        float blend = 0.0f;
        float bump = 0.0f;
        if (rule && rule->enabled) {
            const float t_loc = std::clamp((u - (0.5f - half_w_norm)) / std::max(1e-4f, 2.0f * half_w_norm), 0.0f, 1.0f);
            blend = voxel::eval_transition_curve(t_loc, int(rule->height_curve), rule->curve_sharpness, rule->terrace_steps);
            bump = rule->elevation_offset * voxel::transition_bump(blend);
        } else {
            const float s1 = voxel::transition_smooth(u);
            blend = voxel::transition_smooth(s1);
        }

        const float h_val = ha + (hb - ha) * blend + bump;
        const float norm_y = std::clamp((h_val - min_h) / std::max(1e-4f, max_h - min_h), 0.03f, 0.97f);
        const float top_y = plot_y + plot_h * (1.0f - norm_y);
        const float cx = gx + float(i) * col_w;

        // Terrain silhouette column
        vox::Vec4 fill_col{
            col_a.x + (col_b.x - col_a.x) * blend,
            col_a.y + (col_b.y - col_a.y) * blend,
            col_a.z + (col_b.z - col_a.z) * blend,
            0.34f
        };
        renderer_->draw_rect(cx, top_y, col_w + 0.5f, (plot_y + plot_h) - top_y, fill_col);
        // Bright elevation crest pixel
        renderer_->draw_rect(cx, top_y - 1.5f, col_w + 0.6f, 3.0f, {0.56f, 0.88f, 1.0f, 0.98f});

        // Surface material dither strip
        const float mat_half = (rule && rule->enabled) ? std::clamp(rule->material_blend_width / 0.50f, 0.01f, 0.50f) : 0.04f;
        const float jitter_amp = (rule && rule->enabled) ? rule->border_noise_amp : 0.02f;
        // Deterministic pseudo-patch for visual preview
        const float wave = std::sin(float(i) * (12.0f / std::max(2.0f, (rule ? rule->border_patch_scale : 8.0f)))) * 0.5f + 0.5f;
        const float t_mat = std::clamp(0.5f + (u - 0.5f + (wave - 0.5f) * jitter_amp * 1.4f) / std::max(0.01f, 2.0f * mat_half), 0.0f, 1.0f);
        const float edge_prox = std::clamp(1.0f - std::abs(t_mat - 0.5f) * 2.0f, 0.0f, 1.0f);

        // Deterministic hash per column for organic dithering visualization
        const float dither_hash = float(((i * 2654435761u) >> 16) & 0xff) / 255.0f;
        vox::Vec4 mcol = (t_mat < dither_hash) ? col_a : col_b;
        if (rule && rule->enabled && rule->use_transition_block && edge_prox > 0.0f) {
            const float bprob = voxel::transition_smooth(edge_prox) * rule->transition_block_strength;
            const float buf_hash = float((((i + 37) * 2246822519u) >> 16) & 0xff) / 255.0f;
            if (buf_hash < bprob) mcol = col_buf;
        }
        mcol.w = 0.95f;
        renderer_->draw_rect(cx, mat_y, col_w + 0.5f, mat_h, mcol);

        // Flora density bar
        const float fade = (rule && rule->enabled) ? rule->flora_fade : 0.0f;
        const float fscale = std::clamp(1.0f - edge_prox * fade, 0.0f, 1.0f);
        renderer_->draw_rect(cx, flora_y, col_w + 0.5f, flora_h, {0.22f, 0.68f, 0.40f, 0.18f + 0.72f * fscale});
    }

    renderer_->draw_rect_outline(gx, plot_y, gw, plot_h, 1.0f, COL_BORDER);
    renderer_->draw_rect_outline(gx, mat_y, gw, mat_h, 1.0f, COL_BORDER);
    renderer_->draw_rect_outline(gx, flora_y, gw, flora_h, 1.0f, {0.20f, 0.30f, 0.26f, 0.85f});

    // Small labels inside graph corners
    char h_lbl[48];
    std::snprintf(h_lbl, sizeof(h_lbl), "Y %.0f -> %.0f", ha, hb);
    renderer_->draw_text(gx + 5.0f, plot_y + 3.0f, h_lbl, COL_TEXT_DIM, 0.58f);
    renderer_->draw_text(gx + 5.0f, mat_y + 1.0f, "Surface", {0.06f, 0.08f, 0.12f, 0.92f}, 0.56f);

    y += box_h + 6.0f;
}

void ImmediateUI::draw_scrollbar(const Rect& view_rect, float content_height, float& scroll_offset) {
    const float max_scroll = std::max(0.0f, content_height - view_rect.h);
    scroll_offset = std::clamp(scroll_offset, 0.0f, max_scroll);
    if (max_scroll <= 1.0f || !renderer_) return;

    const float bar_w = 8.0f;
    const float bar_x = view_rect.x + view_rect.w - bar_w - 2.0f;
    const float bar_y = view_rect.y + 2.0f;
    const float bar_h = view_rect.h - 4.0f;

    const float ratio = std::clamp(view_rect.h / content_height, 0.08f, 1.0f);
    const float thumb_h = std::max(24.0f, bar_h * ratio);
    const float thumb_y = bar_y + (scroll_offset / max_scroll) * (bar_h - thumb_h);

    Rect track{bar_x - 3.0f, bar_y, bar_w + 6.0f, bar_h};
    Rect thumb{bar_x, thumb_y, bar_w, thumb_h};

    if (!block_input_ && input_.lmb_clicked && thumb.contains(input_.mx, input_.my)) {
        dragging_scrollbar_ = true;
        scrollbar_drag_offset_ = input_.my - thumb_y;
    } else if (!block_input_ && input_.lmb_clicked && track.contains(input_.mx, input_.my)) {
        float target_y = input_.my - thumb_h * 0.5f;
        float t = std::clamp((target_y - bar_y) / std::max(1.0f, bar_h - thumb_h), 0.0f, 1.0f);
        scroll_offset = t * max_scroll;
        dragging_scrollbar_ = true;
        scrollbar_drag_offset_ = thumb_h * 0.5f;
    }

    if (dragging_scrollbar_ && input_.lmb_down) {
        float target_y = input_.my - scrollbar_drag_offset_;
        float t = std::clamp((target_y - bar_y) / std::max(1.0f, bar_h - thumb_h), 0.0f, 1.0f);
        scroll_offset = t * max_scroll;
    }

    renderer_->draw_rect(bar_x, bar_y, bar_w, bar_h, {0.06f, 0.08f, 0.11f, 0.85f});
    const bool hover = thumb.contains(input_.mx, input_.my) || dragging_scrollbar_;
    renderer_->draw_rect(bar_x, thumb_y, bar_w, thumb_h,
                         hover ? vox::Vec4(0.42f, 0.68f, 0.96f, 0.96f) : vox::Vec4(0.26f, 0.35f, 0.48f, 0.90f));
}

} // namespace editor
