#pragma once

#include "studio_data.h"
#include "studio_pickers.h"
#include "../biome_editor/editor_ui.h"
#include "render/renderer.h"

#include <functional>
#include <string>

namespace studio {

class BlocksEditorPanel {
public:
    using ToastFn = std::function<void(const std::string&, const vox::Vec4&)>;
    using SyncIconsFn = std::function<void()>;

    void draw(vox::Renderer& renderer, editor::ImmediateUI& ui, StudioDataStore& data,
              StudioPickers& pickers, const editor::UIInput& input,
              const editor::Rect& area, const ToastFn& toast, const SyncIconsFn& sync_icons);

private:
    size_t selected_idx_ = 0;
    std::string search_;
    std::string cat_filter_;
    float list_scroll_ = 0.0f;
    float detail_scroll_ = 0.0f;
};

} // namespace studio
