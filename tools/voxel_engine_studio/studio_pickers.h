#pragma once

#include "studio_data.h"
#include "../biome_editor/editor_ui.h"
#include "render/renderer.h"

#include <cstdint>
#include <functional>
#include <string>

namespace studio {

enum class StudioPopupKind {
    NONE = 0,
    BLOCK_PICKER,
    ITEM_PICKER,
    CATEGORY_PICKER,
    TEXTURE_PICKER,
    CONFIRM
};

class StudioPickers {
public:
    bool is_open() const { return kind_ != StudioPopupKind::NONE; }
    bool wants_text_input() const { return kind_ != StudioPopupKind::NONE && kind_ != StudioPopupKind::CONFIRM; }
    StudioPopupKind kind() const { return kind_; }

    void close();

    void open_block_picker(const std::string& title, uint16_t current_id, bool allow_none,
                           std::function<void(bool has_value, uint16_t block_id)> on_select);

    void open_item_picker(const std::string& title, uint16_t current_id, bool allow_clear,
                          std::function<void(bool has_value, uint16_t item_id)> on_select);

    void open_category_picker(const std::string& title, bool is_block_categories,
                              const std::string& current_cat,
                              std::function<void(const std::string&)> on_select);

    void open_texture_picker(const std::string& title, bool is_block_textures,
                             const std::string& current_path,
                             std::function<void(const std::string&)> on_select);
    bool import_mob_texture(const std::string& assets_dir, const std::string& mob_id,
                            std::string& out_relative_path, std::string& out_error);

    void open_confirm(const std::string& title, const std::string& message,
                      const std::string& confirm_label, const vox::Vec4& confirm_accent,
                      std::function<void()> on_confirm);

    // Draws popup overlay on top of the Studio UI. Returns true if an action closed it this frame.
    void draw(vox::Renderer& renderer, editor::ImmediateUI& ui, StudioDataStore& data,
              const editor::UIInput& input, float sw, float sh);

private:
    StudioPopupKind kind_ = StudioPopupKind::NONE;
    std::string title_;
    std::string message_;
    std::string filter_;
    std::string new_cat_input_;
    std::string current_str_;
    std::string confirm_label_ = "Confirmar";
    vox::Vec4 confirm_accent_{0.78f, 0.24f, 0.24f, 0.98f};
    uint16_t current_id_ = 0;
    bool allow_none_ = false;
    bool is_block_cat_ = false;
    bool is_block_tex_ = false;
    float scroll_ = 0.0f;

    std::function<void(bool, uint16_t)> on_select_id_;
    std::function<void(const std::string&)> on_select_str_;
    std::function<void()> on_confirm_;
};

} // namespace studio
