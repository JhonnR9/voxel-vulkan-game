#pragma once

#include "studio_blocks_editor.h"
#include "studio_data.h"
#include "studio_items_editor.h"
#include "studio_pickers.h"
#include "studio_recipes_editor.h"
#include "studio_mobs.h"
#include "../biome_editor/editor_app.h"
#include "../biome_editor/editor_ui.h"
#include "render/renderer.h"

#include <SDL3/SDL.h>
#include <string>

namespace studio {

enum class StudioModule : int {
    ITEMS = 0,
    RECIPES = 1,
    BLOCKS = 2,
    BIOMES = 3,
    MOBS = 4
};

class StudioApp {
public:
    int run();
    static int run_self_test();

private:
    std::string assets_dir_;
    std::string shaders_dir_;
    vox::Renderer renderer_;
    editor::ImmediateUI ui_;
    StudioDataStore data_;
    MobDataStore mob_data_;
    StudioPickers pickers_;

    ItemsEditorPanel items_editor_;
    RecipesEditorPanel recipes_editor_;
    BlocksEditorPanel blocks_editor_;
    MobsEditorPanel mobs_editor_;
    editor::BiomeEditorApp biome_editor_;
    bool biome_ready_ = false;

    StudioModule active_module_ = StudioModule::ITEMS;
    SaveMode save_mode_ = SaveMode::GENERATE_NEW;

    std::string toast_msg_;
    float toast_timer_ = 0.0f;
    vox::Vec4 toast_col_{0.18f, 0.56f, 0.38f, 0.96f};

    void show_toast(const std::string& msg, const vox::Vec4& col = {0.18f, 0.56f, 0.38f, 0.96f});
    void sync_runtime_icons();
    void trigger_save();
    void draw_chrome(const editor::UIInput& input, float sw, float sh);
};

} // namespace studio
