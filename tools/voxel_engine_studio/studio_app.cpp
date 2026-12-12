#include "studio_app.h"
#include "game/inventory.h"
#include "game/items.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;

namespace studio {

namespace {

std::string resolve_dir_studio(const std::string& local_rel, const std::string& marker_file, const std::string& compile_def) {
    if (fs::exists(local_rel + "/" + marker_file)) return local_rel;
    return compile_def;
}

} // namespace

void StudioApp::show_toast(const std::string& msg, const vox::Vec4& col) {
    toast_msg_ = msg;
    toast_timer_ = 4.0f;
    toast_col_ = col;
}

void StudioApp::sync_runtime_icons() {
    vox::load_item_registry(assets_dir_);
    auto reg = data_.build_runtime_block_registry(assets_dir_);
    renderer_.reload_block_icons(assets_dir_, reg);
    if (biome_ready_) {
        biome_editor_.update_block_registry(reg);
    }
}

void StudioApp::trigger_save() {
    if (active_module_ == StudioModule::BIOMES && biome_ready_) {
        biome_editor_.save_embedded();
    }

    auto res = data_.validate_all();
    if (!res.ok) {
        show_toast("Erro de validacao: " + res.errors.front(), {0.78f, 0.24f, 0.24f, 0.98f});
        return;
    }

    if (save_mode_ == SaveMode::GENERATE_NEW) {
        std::string summary, err;
        if (data_.save_all(SaveMode::GENERATE_NEW, summary, err)) {
            sync_runtime_icons();
            show_toast(summary, {0.18f, 0.58f, 0.38f, 0.98f});
        } else {
            show_toast("Falha ao salvar: " + err, {0.78f, 0.24f, 0.24f, 0.98f});
        }
        return;
    }

    const auto& p = data_.paths();
    pickers_.open_confirm(
        "Substituir JSONs Originais?",
        "Isso ira criar backup automatico em backups/ e sobrescrever:\n" +
            p.orig_items + "\n" + p.orig_recipes + "\n" + p.orig_blocks,
        "Substituir Originais",
        {0.82f, 0.34f, 0.16f, 0.98f},
        [this]() {
            std::string summary, err;
            if (data_.save_all(SaveMode::OVERWRITE_ORIGINALS, summary, err)) {
                show_toast(summary, {0.18f, 0.58f, 0.38f, 0.98f});
            } else {
                show_toast("Falha ao salvar: " + err, {0.78f, 0.24f, 0.24f, 0.98f});
            }
        });
}

void StudioApp::draw_chrome(const editor::UIInput& input, float sw, float sh) {
    const float top_h = 52.0f;
    const float side_w = std::clamp(sw * 0.145f, 178.0f, 224.0f);

    // Top Studio Header Bar
    renderer_.draw_rect(0.0f, 0.0f, sw, top_h, {0.055f, 0.072f, 0.106f, 0.98f});
    renderer_.draw_rect(0.0f, top_h - 1.0f, sw, 2.0f, {0.22f, 0.32f, 0.46f, 0.95f});

    const bool any_dirty = data_.any_dirty() || (biome_ready_ && biome_editor_.has_unsaved_changes());
    renderer_.draw_text(18.0f, 15.0f, any_dirty ? "VOXEL ENGINE *" : "VOXEL ENGINE",
                        any_dirty ? vox::Vec4(1.0f, 0.84f, 0.42f, 1.0f) : vox::Vec4(0.92f, 0.96f, 1.0f, 1.0f),
                        0.96f);

    static const char* MOD_LABELS[] = {"Items Editor", "Recipes Editor", "Block Registry Editor", "Biome Editor"};
    renderer_.draw_text(side_w + 16.0f, 17.0f, MOD_LABELS[int(active_module_)], {0.58f, 0.82f, 1.0f, 1.0f}, 0.82f);

    // Right toolbar controls: Save Mode toggle, Validate, Reload, Save
    float rx = sw - 16.0f;
    const float btn_h = 32.0f;
    const float btn_y = 10.0f;

    rx -= 128.0f;
    if (ui_.button("Salvar (Ctrl+S)", {rx, btn_y, 128.0f, btn_h}, false, {0.16f, 0.58f, 0.36f, 0.98f}, 0.72f,
                   "Salvar os 3 arquivos JSON no modo selecionado")) {
        trigger_save();
    }

    rx -= 104.0f;
    if (ui_.button("Recarregar", {rx, btn_y, 96.0f, btn_h}, false, {0.26f, 0.34f, 0.48f, 0.96f}, 0.70f,
                   "Recarregar os JSONs salvos no disco")) {
        std::string err;
        if (data_.load_all(assets_dir_, err)) {
            sync_runtime_icons();
            show_toast("JSONs salvos recarregados", {0.20f, 0.52f, 0.82f, 0.96f});
        } else {
            show_toast(err, {0.78f, 0.24f, 0.24f, 0.98f});
        }
    }

    rx -= 96.0f;
    if (ui_.button("Validar", {rx, btn_y, 88.0f, btn_h}, false, {0.22f, 0.46f, 0.76f, 0.96f}, 0.70f,
                   "Validar integridade de itens, receitas e blocos")) {
        auto v = data_.validate_all();
        if (v.ok) {
            show_toast("Validacao OK: " + std::to_string(data_.items().size()) + " itens, " +
                           std::to_string(data_.recipes().size()) + " receitas, " +
                           std::to_string(data_.blocks().size()) + " blocos",
                       {0.18f, 0.58f, 0.38f, 0.98f});
        } else {
            show_toast("Erro (" + std::to_string(v.errors.size()) + "): " + v.errors.front(),
                       {0.78f, 0.24f, 0.24f, 0.98f});
        }
    }

    rx -= 252.0f;
    const bool overwrite = (save_mode_ == SaveMode::OVERWRITE_ORIGINALS);
    const std::string mode_lbl = overwrite ? "Modo: Substituir Originais" : "Modo: Gerar Novos JSONs";
    if (ui_.button(mode_lbl, {rx, btn_y, 244.0f, btn_h}, overwrite,
                   overwrite ? vox::Vec4(0.76f, 0.38f, 0.16f, 0.98f) : vox::Vec4(0.20f, 0.48f, 0.78f, 0.98f),
                   0.68f, "Alternar entre gerar novos JSONs ou substituir os originais com backup")) {
        save_mode_ = overwrite ? SaveMode::GENERATE_NEW : SaveMode::OVERWRITE_ORIGINALS;
        show_toast(save_mode_ == SaveMode::GENERATE_NEW
                       ? "Modo Padrao ativo: gera novos arquivos em studio_output/"
                       : "Modo Substituicao ativo: faz backup e substitui os originais",
                   {0.20f, 0.50f, 0.80f, 0.96f});
    }

    // Left Navigation Sidebar
    renderer_.draw_rect(0.0f, top_h, side_w, sh - top_h, {0.052f, 0.068f, 0.100f, 0.98f});
    renderer_.draw_rect(side_w - 1.0f, top_h, 2.0f, sh - top_h, {0.20f, 0.30f, 0.44f, 0.92f});

    float sy = top_h + 16.0f;
    renderer_.draw_text(14.0f, sy, "MODULOS", {0.56f, 0.72f, 0.90f, 1.0f}, 0.64f);
    sy += 24.0f;

    auto nav_btn = [&](StudioModule m, const std::string& label, const std::string& sub, const vox::Vec4& accent) {
        const bool active = (active_module_ == m);
        editor::Rect r{12.0f, sy, side_w - 24.0f, 48.0f};
        const bool hov = ui_.is_hovered(r);
        renderer_.draw_rect(r.x, r.y, r.w, r.h,
                            active ? accent : (hov ? vox::Vec4(0.13f, 0.18f, 0.27f, 0.96f)
                                                   : vox::Vec4(0.08f, 0.105f, 0.155f, 0.94f)));
        renderer_.draw_rect_outline(r.x, r.y, r.w, r.h, active ? 1.5f : 1.0f,
                                    active ? vox::Vec4(0.62f, 0.86f, 1.0f, 0.98f)
                                           : vox::Vec4(0.20f, 0.27f, 0.38f, 0.88f));
        renderer_.draw_text(r.x + 12.0f, r.y + 8.0f, label, {0.96f, 0.98f, 1.0f, 1.0f}, 0.78f);
        renderer_.draw_text(r.x + 12.0f, r.y + 28.0f, sub, {0.72f, 0.82f, 0.94f, 1.0f}, 0.56f);
        if (hov && input.lmb_clicked) {
            active_module_ = m;
        }
        sy += 56.0f;
    };

    nav_btn(StudioModule::ITEMS,   "Itens",    std::to_string(data_.items().size()) + " itens",   {0.18f, 0.44f, 0.74f, 0.98f});
    nav_btn(StudioModule::RECIPES, "Receitas", std::to_string(data_.recipes().size()) + " receitas", {0.24f, 0.46f, 0.68f, 0.98f});
    nav_btn(StudioModule::BLOCKS,  "Blocos",   std::to_string(data_.blocks().size()) + " blocos",  {0.18f, 0.50f, 0.54f, 0.98f});
    nav_btn(StudioModule::BIOMES,  "Biomas",   "Preview 3D Vulkan",                               {0.34f, 0.32f, 0.72f, 0.98f});

    // Fixed path status at bottom of sidebar
    const float info_y = sh - 104.0f;
    renderer_.draw_rect(10.0f, info_y, side_w - 20.0f, 92.0f, {0.042f, 0.056f, 0.084f, 0.95f});
    renderer_.draw_rect_outline(10.0f, info_y, side_w - 20.0f, 92.0f, 1.0f, {0.18f, 0.25f, 0.36f, 0.88f});
    renderer_.draw_text(18.0f, info_y + 8.0f, "SAIDA FIXA:", {0.62f, 0.80f, 0.96f, 1.0f}, 0.58f);
    renderer_.draw_text(18.0f, info_y + 26.0f,
                        save_mode_ == SaveMode::GENERATE_NEW ? "data/studio_output/" : "data/ (Originais)",
                        {0.88f, 0.94f, 1.0f, 1.0f}, 0.58f);
    renderer_.draw_text(18.0f, info_y + 46.0f, "items.json", {0.66f, 0.74f, 0.84f, 1.0f}, 0.54f);
    renderer_.draw_text(18.0f, info_y + 60.0f, "recipes.json", {0.66f, 0.74f, 0.84f, 1.0f}, 0.54f);
    renderer_.draw_text(18.0f, info_y + 74.0f, "block_registry.json", {0.66f, 0.74f, 0.84f, 1.0f}, 0.54f);

    if (toast_timer_ > 0.0f && !toast_msg_.empty()) {
        const float alpha = std::clamp(toast_timer_, 0.0f, 1.0f);
        const float tw = std::min(sw - side_w - 40.0f, renderer_.measure_text(toast_msg_, 0.74f) + 28.0f);
        const float th = 32.0f;
        const float tx = sw - tw - 18.0f;
        const float ty = sh - th - 16.0f;
        vox::Vec4 bg = toast_col_;
        bg.w *= alpha;
        renderer_.draw_rect(tx, ty, tw, th, bg);
        renderer_.draw_rect_outline(tx, ty, tw, th, 1.0f, {0.92f, 0.96f, 1.0f, 0.85f * alpha});
        renderer_.draw_text(tx + 14.0f, ty + 7.0f, toast_msg_, {1.0f, 1.0f, 1.0f, alpha}, 0.74f);
    }
}

int StudioApp::run() {
    assets_dir_ = resolve_dir_studio("assets", "data/block_registry.generated.json", GAME_ASSETS_DIR);
    shaders_dir_ = resolve_dir_studio("shaders", "chunk.vert.spv", GAME_SHADERS_DIR);

    std::string load_err;
    if (!data_.load_all(assets_dir_, load_err)) {
        std::cerr << "Error loading Studio JSONs: " << load_err << "\n";
        return 1;
    }

    // Load engine item registry so BlockIconArray builds 2D icons for all items too
    vox::load_item_registry(assets_dir_);
    auto runtime_block_reg = data_.build_runtime_block_registry(assets_dir_);

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }

    if (!renderer_.prepare_vulkan()) {
        std::cerr << "Vulkan initialization failed\n";
        SDL_Quit();
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow("Voxel Engine", 1600, 920, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::cerr << "SDL_CreateWindow failed: " << SDL_GetError() << "\n";
        renderer_.shutdown();
        SDL_Quit();
        return 1;
    }

    if (!renderer_.init(window, assets_dir_, shaders_dir_, runtime_block_reg, true)) {
        std::cerr << "Renderer init failed\n";
        renderer_.shutdown();
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    biome_ready_ = biome_editor_.init_embedded(&renderer_, assets_dir_, shaders_dir_, runtime_block_reg);
    SDL_StartTextInput(window);

    show_toast("Voxel Engine carregado: " + std::to_string(data_.items().size()) + " itens, " +
                   std::to_string(data_.recipes().size()) + " receitas, " +
                   std::to_string(data_.blocks().size()) + " blocos",
               {0.20f, 0.50f, 0.78f, 0.96f});

    bool running = true;
    editor::UIInput input{};
    auto last_t = std::chrono::steady_clock::now();
    float fps_smooth = 60.0f;

    while (running) {
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::clamp(std::chrono::duration<float>(now - last_t).count(), 0.0005f, 0.1f);
        last_t = now;
        fps_smooth = fps_smooth * 0.92f + (1.0f / std::max(0.001f, dt)) * 0.08f;
        if (toast_timer_ > 0.0f) toast_timer_ = std::max(0.0f, toast_timer_ - dt);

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
                renderer_.on_window_resized();
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                input.mx = ev.motion.x;
                input.my = ev.motion.y;
                if (active_module_ == StudioModule::BIOMES && biome_ready_ && !pickers_.is_open()) {
                    biome_editor_.handle_embedded_event(ev, window, input);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                input.mx = ev.button.x;
                input.my = ev.button.y;
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    input.lmb_down = true;
                    input.lmb_clicked = true;
                } else if (active_module_ == StudioModule::BIOMES && biome_ready_ && !pickers_.is_open()) {
                    biome_editor_.handle_embedded_event(ev, window, input);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                input.mx = ev.button.x;
                input.my = ev.button.y;
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    input.lmb_down = false;
                    input.lmb_released = true;
                } else if (active_module_ == StudioModule::BIOMES && biome_ready_ && !pickers_.is_open()) {
                    biome_editor_.handle_embedded_event(ev, window, input);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                input.scroll_y += ev.wheel.y;
                if (active_module_ == StudioModule::BIOMES && biome_ready_ && !pickers_.is_open()) {
                    biome_editor_.handle_embedded_event(ev, window, input);
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                if (ui_.is_text_editing() || pickers_.wants_text_input() ||
                    (active_module_ == StudioModule::BIOMES && biome_ready_ && biome_editor_.wants_text_input())) {
                    input.typed_text += ev.text.text;
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                const SDL_Keycode key = ev.key.key;
                const bool ctrl = (ev.key.mod & SDL_KMOD_CTRL) != 0;
                if (key == SDLK_BACKSPACE) input.key_backspace = true;
                if (key == SDLK_RETURN || key == SDLK_KP_ENTER) input.key_enter = true;
                if (key == SDLK_ESCAPE) input.key_escape = true;

                if (!ev.key.repeat && ctrl && key == SDLK_S) {
                    trigger_save();
                } else if (active_module_ == StudioModule::BIOMES && biome_ready_ && !pickers_.is_open()) {
                    biome_editor_.handle_embedded_event(ev, window, input);
                }
            }
        }

        const float sw = float(renderer_.screen_width());
        const float sh = float(renderer_.screen_height());
        const float top_h = 52.0f;
        const float side_w = std::clamp(sw * 0.145f, 178.0f, 224.0f);
        const editor::Rect workspace{side_w + 12.0f, top_h + 12.0f, sw - side_w - 24.0f, sh - top_h - 24.0f};

        renderer_.begin_ui();
        if (active_module_ != StudioModule::BIOMES) {
            renderer_.draw_rect(0.0f, 0.0f, sw, sh, {0.036f, 0.048f, 0.072f, 1.0f});
        }

        const bool popup_open = pickers_.is_open();
        ui_.begin_frame(renderer_, input, popup_open);
        draw_chrome(input, sw, sh);

        auto toast_cb = [this](const std::string& m, const vox::Vec4& c) { show_toast(m, c); };
        auto icons_cb = [this]() { sync_runtime_icons(); };

        vox::FrameRenderParams fp{};
        fp.render_world = false;
        fp.delta_time = dt;

        if (active_module_ == StudioModule::ITEMS) {
            items_editor_.draw(renderer_, ui_, data_, pickers_, input, workspace, toast_cb);
            ui_.end_frame();
        } else if (active_module_ == StudioModule::RECIPES) {
            recipes_editor_.draw(renderer_, ui_, data_, pickers_, input, workspace, toast_cb);
            ui_.end_frame();
        } else if (active_module_ == StudioModule::BLOCKS) {
            blocks_editor_.draw(renderer_, ui_, data_, pickers_, input, workspace, toast_cb, icons_cb);
            ui_.end_frame();
        } else if (active_module_ == StudioModule::BIOMES && biome_ready_) {
            ui_.end_frame();
            biome_editor_.set_embedded_dock(side_w, top_h);
            biome_editor_.tick_and_draw_embedded(input, dt, fps_smooth, fp);
        } else {
            ui_.end_frame();
        }

        if (popup_open) {
            pickers_.draw(renderer_, ui_, data_, input, sw, sh);
        }

        renderer_.render_frame(fp);
    }

    if (biome_ready_) biome_editor_.shutdown_embedded();
    SDL_StopTextInput(window);
    renderer_.shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

int StudioApp::run_self_test() {
    std::cout << "=== VOXEL ENGINE STUDIO SELF-TEST ===\n";
    const std::string assets_dir = resolve_dir_studio("assets", "data/block_registry.generated.json", GAME_ASSETS_DIR);
    StudioDataStore store;
    std::string err;
    if (!store.load_all(assets_dir, err)) {
        std::cerr << "FAIL load_all: " << err << "\n";
        return 1;
    }
    auto val = store.validate_all();
    if (!val.ok) {
        std::cerr << "FAIL initial validate_all: " << val.errors.front() << "\n";
        return 1;
    }
    std::cout << "[PASS] Loaded & validated " << store.items().size() << " items, "
              << store.recipes().size() << " recipes, "
              << store.blocks().size() << " blocks\n";

    // Test isolated temp paths for both GENERATE_NEW and OVERWRITE_ORIGINALS (with backup)
    const fs::path tmp_root = fs::temp_directory_path() / "voxel_engine_studio_selftest";
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    fs::create_directories(tmp_root / "orig", ec);

    StudioPaths tp;
    tp.orig_items   = (tmp_root / "orig/items.json").string();
    tp.orig_recipes = (tmp_root / "orig/recipes.json").string();
    tp.orig_blocks  = (tmp_root / "orig/block_registry.json").string();
    tp.out_items    = (tmp_root / "out/items.json").string();
    tp.out_recipes  = (tmp_root / "out/recipes.json").string();
    tp.out_blocks   = (tmp_root / "out/block_registry.json").string();
    tp.backup_root  = (tmp_root / "backups").string();

    auto active_path = [](const std::string& generated, const std::string& original) {
        return fs::exists(generated) ? generated : original;
    };
    fs::copy_file(active_path(store.paths().out_items, store.paths().orig_items), tp.orig_items,
                  fs::copy_options::overwrite_existing);
    fs::copy_file(active_path(store.paths().out_recipes, store.paths().orig_recipes), tp.orig_recipes,
                  fs::copy_options::overwrite_existing);
    fs::copy_file(active_path(store.paths().out_blocks, store.paths().orig_blocks), tp.orig_blocks,
                  fs::copy_options::overwrite_existing);

    const fs::path test_assets = tmp_root / "runtime_assets";
    fs::create_directories(test_assets / "data", ec);
    StudioDataStore test_store;
    if (!test_store.load_from_paths(tp, test_assets.string(), err)) {
        std::cerr << "FAIL load_from_paths: " << err << "\n";
        return 1;
    }

    // Add custom category, block, item, and 3x3 recipe
    test_store.register_block_category("obsidian_tech");
    StudioBlock nb;
    nb.id = test_store.next_free_block_id();
    nb.name = "test_tech_block";
    nb.display_name = "Test Tech Block";
    nb.category = "obsidian_tech";
    nb.flags = {"solid"};
    nb.tex_side = "stone";
    nb.path_side = "assets/textures/blocks/stone.png";
    test_store.blocks().push_back(nb);

    test_store.register_item_category("relic");
    StudioItem ni;
    ni.id = test_store.next_free_item_id();
    ni.name = "test_tech_item";
    ni.display_name = "Test Tech Item";
    ni.type = "relic";
    ni.has_block_id = true;
    ni.block_id = nb.id;
    test_store.items().push_back(ni);

    StudioRecipe nr;
    nr.output_item_id = ni.id;
    nr.output_count = 2;
    nr.requires_crafting_table = true;
    nr.ingredients.push_back({0, 0, 256, 1});
    nr.ingredients.push_back({2, 2, 256, 1});
    test_store.recipes().push_back(nr);

    std::string summary;
    if (!test_store.save_all(SaveMode::GENERATE_NEW, summary, err)) {
        std::cerr << "FAIL save_all GENERATE_NEW: " << err << "\n";
        return 1;
    }
    if (!fs::exists(tp.out_items) || !fs::exists(tp.out_recipes) || !fs::exists(tp.out_blocks) ||
        !fs::exists(test_assets / "data/studio_output/items.json") ||
        !fs::exists(test_assets / "data/studio_output/recipes.json") ||
        !fs::exists(test_assets / "data/studio_output/block_registry.json")) {
        std::cerr << "FAIL output files missing after GENERATE_NEW\n";
        return 1;
    }
    std::cout << "[PASS] GENERATE_NEW -> " << summary << "\n";

    StudioDataStore output_reloaded;
    if (!output_reloaded.load_from_paths(tp, test_assets.string(), err) ||
        output_reloaded.items().size() != test_store.items().size() ||
        output_reloaded.recipes().size() != test_store.recipes().size() ||
        output_reloaded.blocks().size() != test_store.blocks().size()) {
        std::cerr << "FAIL generated JSONs did not survive Studio reload: " << err << "\n";
        return 1;
    }
    if (!vox::load_item_registry(test_assets.string()) || !vox::load_recipe_registry(test_assets.string())) {
        std::cerr << "FAIL game could not load Studio-generated item/recipe JSONs\n";
        return 1;
    }
    auto runtime_blocks = vox::BlockRegistry::load(test_assets.string());
    if (!runtime_blocks || runtime_blocks->get(nb.id).name != nb.name) {
        std::cerr << "FAIL game could not load Studio-generated block registry\n";
        return 1;
    }
    vox::Inventory runtime_inventory(runtime_blocks);
    if (std::none_of(runtime_inventory.all_recipes().begin(), runtime_inventory.all_recipes().end(),
                     [&](const vox::RecipeInfo& recipe) { return recipe.output_id == ni.id; })) {
        std::cerr << "FAIL game did not load the newly saved recipe\n";
        return 1;
    }
    std::cout << "[PASS] Studio reload and game runtime use generated items, recipes, and blocks\n";

    if (!test_store.save_all(SaveMode::OVERWRITE_ORIGINALS, summary, err)) {
        std::cerr << "FAIL save_all OVERWRITE_ORIGINALS: " << err << "\n";
        return 1;
    }
    std::cout << "[PASS] OVERWRITE_ORIGINALS -> " << summary << "\n";

    StudioDataStore reloaded;
    if (!reloaded.load_from_paths(tp, test_assets.string(), err)) {
        std::cerr << "FAIL reload: " << err << "\n";
        return 1;
    }
    if (reloaded.items().size() != store.items().size() + 1 ||
        reloaded.recipes().size() != store.recipes().size() + 1 ||
        reloaded.blocks().size() != store.blocks().size() + 1) {
        std::cerr << "FAIL reloaded counts mismatch\n";
        return 1;
    }

    fs::remove_all(tmp_root, ec);
    std::cout << "[PASS] All Voxel Engine Studio self-tests passed!\n";
    return 0;
}

} // namespace studio
