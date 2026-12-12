#pragma once

#include "studio_data.h"
#include "studio_pickers.h"
#include "../biome_editor/editor_ui.h"
#include "render/renderer.h"

#include <functional>
#include <string>

namespace studio {

class RecipesEditorPanel {
public:
    using ToastFn = std::function<void(const std::string&, const vox::Vec4&)>;

    void draw(vox::Renderer& renderer, editor::ImmediateUI& ui, StudioDataStore& data,
              StudioPickers& pickers, const editor::UIInput& input,
              const editor::Rect& area, const ToastFn& toast);

private:
    size_t selected_idx_ = 0;
    int selected_cell_x_ = 0;
    int selected_cell_y_ = 0;
    int station_filter_ = 0; // 0=All, 1=2x2, 2=3x3
    std::string search_;
    float list_scroll_ = 0.0f;
    float detail_scroll_ = 0.0f;
};

} // namespace studio
