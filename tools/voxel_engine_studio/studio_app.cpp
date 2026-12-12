#include "studio_app.h"
#include "game/entities.h"
#include "game/inventory.h"
#include "game/items.h"
#include "world/biome_registry.h"
#include "world/block_registry.h"
#include "world/world_manager.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>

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
    if (active_module_ == StudioModule::MOBS) {
        std::string err;
        if (mob_data_.save(err)) show_toast("Mobs salvos em data/mobs/", {0.18f, 0.58f, 0.38f, 0.98f});
        else show_toast("Falha ao salvar mobs: " + err, {0.78f, 0.24f, 0.24f, 0.98f});
        return;
    }

    auto res = data_.validate_all();
    if (!res.ok) {
        show_toast("Erro de validacao: " + res.errors.front(), {0.78f, 0.24f, 0.24f, 0.98f});
        return;
    }
    if (save_mode_ == SaveMode::GENERATE_NEW) {
        std::string summary, err;
        if (data_.save_all(SaveMode::GENERATE_NEW, summary, err)) {
            if (mob_data_.dirty() && !mob_data_.save(err)) {
                show_toast("JSONs salvos; falha ao salvar mobs: " + err, {0.78f, 0.24f, 0.24f, 0.98f});
                return;
            }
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
            if (!data_.save_all(SaveMode::OVERWRITE_ORIGINALS, summary, err)) {
                show_toast("Falha ao salvar: " + err, {0.78f, 0.24f, 0.24f, 0.98f});
                return;
            }
            if (mob_data_.dirty() && !mob_data_.save(err)) {
                show_toast("JSONs salvos; falha ao salvar mobs: " + err, {0.78f, 0.24f, 0.24f, 0.98f});
                return;
            }
            show_toast(summary, {0.18f, 0.58f, 0.38f, 0.98f});
        });
}

void StudioApp::draw_chrome(const editor::UIInput& input, float sw, float sh) {
    const float top_h = 52.0f;
    const float side_w = std::clamp(sw * 0.145f, 178.0f, 224.0f);

    // Top Studio Header Bar
    renderer_.draw_rect(0.0f, 0.0f, sw, top_h, {0.055f, 0.072f, 0.106f, 0.98f});
    renderer_.draw_rect(0.0f, top_h - 1.0f, sw, 2.0f, {0.22f, 0.32f, 0.46f, 0.95f});

    const bool any_dirty = data_.any_dirty() || mob_data_.dirty() || (biome_ready_ && biome_editor_.has_unsaved_changes());
    renderer_.draw_text(18.0f, 15.0f, any_dirty ? "VOXEL ENGINE *" : "VOXEL ENGINE",
                        any_dirty ? vox::Vec4(1.0f, 0.84f, 0.42f, 1.0f) : vox::Vec4(0.92f, 0.96f, 1.0f, 1.0f),
                        0.96f);

    static const char* MOD_LABELS[] = {"Items Editor", "Recipes Editor", "Block Registry Editor", "Biome Editor", "Mob Editor"};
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
        const auto reload_saved_data = [this]() {
            std::string err;
            if (data_.load_all(assets_dir_, err) && mob_data_.load(assets_dir_, err)) {
                sync_runtime_icons();
                show_toast("JSONs salvos recarregados", {0.20f, 0.52f, 0.82f, 0.96f});
            } else {
                show_toast(err, {0.78f, 0.24f, 0.24f, 0.98f});
            }
        };
        const bool has_unsaved_changes = data_.any_dirty() || mob_data_.dirty() ||
            (biome_ready_ && biome_editor_.has_unsaved_changes());
        if (has_unsaved_changes) {
            pickers_.open_confirm("Descartar alteracoes?", "Recarregar descartara todas as alteracoes ainda nao salvas.",
                                  "Recarregar", {0.76f, 0.30f, 0.20f, 0.98f}, reload_saved_data);
        } else {
            reload_saved_data();
        }
    }

    rx -= 96.0f;
    if (ui_.button("Validar", {rx, btn_y, 88.0f, btn_h}, false, {0.22f, 0.46f, 0.76f, 0.96f}, 0.70f,
                   "Validar dados e configuracoes de mobs")) {
        auto v = active_module_ == StudioModule::MOBS ? mob_data_.validate() : data_.validate_all();
        if (v.ok) {
            const std::string summary = active_module_ == StudioModule::MOBS
                ? "Validacao OK: " + std::to_string(mob_data_.mobs().size()) + " mobs"
                : "Validacao OK: " + std::to_string(data_.items().size()) + " itens, " +
                    std::to_string(data_.recipes().size()) + " receitas, " + std::to_string(data_.blocks().size()) + " blocos";
            show_toast(summary, {0.18f, 0.58f, 0.38f, 0.98f});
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
    nav_btn(StudioModule::MOBS,    "Mobs",     std::to_string(mob_data_.mobs().size()) + " entidades", {0.52f, 0.34f, 0.62f, 0.98f});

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
    if (!mob_data_.load(assets_dir_, load_err)) {
        std::cerr << "Error loading mob definitions: " << load_err << "\n";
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
        } else if (active_module_ == StudioModule::MOBS) {
            mobs_editor_.draw(renderer_, ui_, mob_data_, data_, pickers_, input, workspace, toast_cb);
            ui_.end_frame();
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

    const char* previous_local_app_data = std::getenv("LOCALAPPDATA");
    const std::string saved_local_app_data = previous_local_app_data ? previous_local_app_data : "";
    const fs::path test_local_app_data = tmp_root / "local_data";
    fs::create_directories(test_local_app_data, ec);
#ifdef _WIN32
    if (_putenv_s("LOCALAPPDATA", test_local_app_data.string().c_str()) != 0) {
#else
    if (setenv("LOCALAPPDATA", test_local_app_data.string().c_str(), 1) != 0) {
#endif
        std::cerr << "FAIL configure isolated entity save path\n";
        return 1;
    }
    constexpr uint8_t test_saved_type = 1;
    const std::string test_world_id = "mob_health_roundtrip";
    vox::WorldSaveService entity_save_test(test_world_id);
    vox::SavedEntity saved_entity;
    saved_entity.type = test_saved_type;
    saved_entity.position = vox::Vec3(3.0f, 4.0f, 5.0f);
    saved_entity.yaw = 0.75f;
    saved_entity.health = 7.25f;
    saved_entity.age_seconds = 321.5f;
    saved_entity.active_behavior_type = "wander";
    saved_entity.active_behavior_elapsed = 4.25f;
    saved_entity.has_remembered_target = true;
    saved_entity.remembered_target_position = vox::Vec3(10.0f, 20.0f, 30.0f);
    saved_entity.target_memory_remaining = 6.5f;
    std::string entity_save_error;
    if (!entity_save_test.save_entities({saved_entity}, entity_save_error)) {
        std::cerr << "FAIL ENT6 entity save: " << entity_save_error << "\n";
        return 1;
    }
    std::vector<vox::SavedEntity> loaded_entities;
    if (!entity_save_test.load_entities(loaded_entities) || loaded_entities.size() != 1 ||
        std::abs(loaded_entities[0].health - saved_entity.health) > 0.001f ||
        std::abs(loaded_entities[0].age_seconds - saved_entity.age_seconds) > 0.001f ||
        loaded_entities[0].active_behavior_type != saved_entity.active_behavior_type ||
        std::abs(loaded_entities[0].active_behavior_elapsed - saved_entity.active_behavior_elapsed) > 0.001f ||
        loaded_entities[0].has_remembered_target != saved_entity.has_remembered_target ||
        loaded_entities[0].remembered_target_position != saved_entity.remembered_target_position ||
        std::abs(loaded_entities[0].target_memory_remaining - saved_entity.target_memory_remaining) > 0.001f ||
        loaded_entities[0].type != saved_entity.type || loaded_entities[0].position != saved_entity.position) {
        std::cerr << "FAIL ENT6 entity health/age/AI save/load round trip\n";
        return 1;
    }
    vox::SavedEntity invalid_saved_entity = saved_entity;
    invalid_saved_entity.position.x = std::numeric_limits<float>::quiet_NaN();
    if (entity_save_test.save_entities({invalid_saved_entity}, entity_save_error) ||
        !entity_save_test.load_entities(loaded_entities) || loaded_entities.size() != 1 ||
        std::abs(loaded_entities[0].age_seconds - saved_entity.age_seconds) > 0.001f) {
        std::cerr << "FAIL invalid entity data must not replace the previous save\n";
        return 1;
    }
    const fs::path legacy_entity_file = fs::path(vox::WorldSaveService::saves_root()) / test_world_id / "entities.dat";
    const fs::path temporary_entity_path = legacy_entity_file.string() + ".tmp";
    std::error_code entity_test_error;
    if (!fs::create_directory(temporary_entity_path, entity_test_error) || entity_test_error) {
        std::cerr << "FAIL prepare entity atomic-save test: " << entity_test_error.message() << "\n";
        return 1;
    }
    const bool rejected_blocked_save = !entity_save_test.save_entities({}, entity_save_error);
    fs::remove(temporary_entity_path, entity_test_error);
    if (!rejected_blocked_save || !entity_save_test.load_entities(loaded_entities) || loaded_entities.size() != 1 ||
        std::abs(loaded_entities[0].age_seconds - saved_entity.age_seconds) > 0.001f) {
        std::cerr << "FAIL entity save failure must preserve previous save\n";
        return 1;
    }
    const auto test_legacy_entity_format = [&](uint32_t magic, bool has_item_fields, bool has_health, bool has_age,
                                               bool has_ai_state, bool has_target_memory) {
        std::ofstream legacy_stream(legacy_entity_file, std::ios::binary | std::ios::trunc);
        const uint32_t count = 1;
        const float legacy_yaw = 0.25f, zero_elapsed = 0.0f;
        const vox::Vec4 tint(1.0f);
        const vox::Vec3 zero_target(0.0f);
        const uint16_t item_id = 0, item_count = 0, behavior_length = 0;
        const uint8_t no_target = 0;
        legacy_stream.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        legacy_stream.write(reinterpret_cast<const char*>(&count), sizeof(count));
        legacy_stream.write(reinterpret_cast<const char*>(&test_saved_type), sizeof(test_saved_type));
        legacy_stream.write(reinterpret_cast<const char*>(&saved_entity.position), sizeof(saved_entity.position));
        legacy_stream.write(reinterpret_cast<const char*>(&legacy_yaw), sizeof(legacy_yaw));
        legacy_stream.write(reinterpret_cast<const char*>(&tint), sizeof(tint));
        if (has_item_fields) {
            legacy_stream.write(reinterpret_cast<const char*>(&item_id), sizeof(item_id));
            legacy_stream.write(reinterpret_cast<const char*>(&item_count), sizeof(item_count));
        }
        if (has_health) legacy_stream.write(reinterpret_cast<const char*>(&saved_entity.health), sizeof(saved_entity.health));
        if (has_age) legacy_stream.write(reinterpret_cast<const char*>(&saved_entity.age_seconds), sizeof(saved_entity.age_seconds));
        if (has_ai_state) {
            legacy_stream.write(reinterpret_cast<const char*>(&behavior_length), sizeof(behavior_length));
            legacy_stream.write(reinterpret_cast<const char*>(&zero_elapsed), sizeof(zero_elapsed));
        }
        if (has_target_memory) {
            legacy_stream.write(reinterpret_cast<const char*>(&no_target), sizeof(no_target));
            legacy_stream.write(reinterpret_cast<const char*>(&zero_target), sizeof(zero_target));
            legacy_stream.write(reinterpret_cast<const char*>(&zero_elapsed), sizeof(zero_elapsed));
        }
        legacy_stream.close();
        return legacy_stream.good() && entity_save_test.load_entities(loaded_entities) && loaded_entities.size() == 1 &&
            std::abs(loaded_entities[0].health - (has_health ? saved_entity.health : 0.0f)) < 0.001f &&
            std::abs(loaded_entities[0].age_seconds - (has_age ? saved_entity.age_seconds : 0.0f)) < 0.001f &&
            loaded_entities[0].active_behavior_type.empty() && !loaded_entities[0].has_remembered_target &&
                loaded_entities[0].type == test_saved_type;
    };
    if (!test_legacy_entity_format(0x31544E45u, false, false, false, false, false) ||
        !test_legacy_entity_format(0x32544E45u, true, false, false, false, false) ||
        !test_legacy_entity_format(0x33544E45u, true, true, false, false, false) ||
        !test_legacy_entity_format(0x34544E45u, true, true, true, false, false) ||
        !test_legacy_entity_format(0x35544E45u, true, true, true, true, false) ||
        !test_legacy_entity_format(0x36544E45u, true, true, true, true, true)) {
        std::cerr << "FAIL ENT1-ENT5 backward-compatible entity loading\n";
        return 1;
    }
    {
        std::ofstream truncated_stream(legacy_entity_file, std::ios::binary | std::ios::trunc);
        const uint32_t magic = 0x35544E45u, count = 1;
        truncated_stream.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
        truncated_stream.write(reinterpret_cast<const char*>(&count), sizeof(count));
        truncated_stream.write(reinterpret_cast<const char*>(&test_saved_type), sizeof(test_saved_type));
    }
    if (entity_save_test.load_entities(loaded_entities) || !loaded_entities.empty()) {
        std::cerr << "FAIL truncated ENT5 entity save must be rejected\n";
        return 1;
    }
#ifdef _WIN32
    _putenv_s("LOCALAPPDATA", saved_local_app_data.c_str());
#else
    if (saved_local_app_data.empty()) unsetenv("LOCALAPPDATA");
    else setenv("LOCALAPPDATA", saved_local_app_data.c_str(), 1);
#endif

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
    MobDataStore mob_test;
    if (!mob_test.load(test_assets.string(), err) || !mob_test.create("self_test_mob", err)) {
        std::cerr << "FAIL mob registry setup: " << err << "\n";
        return 1;
    }
    StudioMob* test_mob = mob_test.find("self_test_mob");
    if (!test_mob) {
        std::cerr << "FAIL created mob not found\n";
        return 1;
    }
    test_mob->data["extension_field"] = "preserved";
    test_mob->data["model"]["builtin_type"] = "pig";
    StudioMob animation_test;
    animation_test.id = "animation_schema_test";
    animation_test.data = MobDataStore::make_default(animation_test.id);
    animation_test.data["model"]["builtin_type"] = "pig";
    animation_test.data["animations"]["clips"] = MobJson::array({MobJson{{"name", "walk"}, {"fps", 20},
        {"duration_frames", 12}, {"loop", true}, {"interpolation", "ease_in_out"},
        {"keyframes", MobJson::array({MobJson{{"part", "leg_rf"}, {"frame", 0}, {"position", MobJson::array({0, 0, 0})},
            {"rotation", MobJson::array({0, 0, 0})}, {"scale", MobJson::array({1, 1, 1})}, {"interpolation", "linear"}}})}}});
    const auto valid_animation_result = MobDataStore::validate_definition(animation_test);
    if (!valid_animation_result.ok) {
        std::cerr << "FAIL valid mob animation keyframe schema rejected\n";
        for (const auto& validation_error : valid_animation_result.errors) std::cerr << "  " << validation_error << "\n";
        return 1;
    }
    animation_test.data["animations"]["clips"][0]["keyframes"][0]["frame"] = 13;
    if (MobDataStore::validate_definition(animation_test).ok) {
        std::cerr << "FAIL animation keyframe beyond clip duration accepted\n";
        return 1;
    }
    MobJson cube_model = MobJson{{"format", "cubes_v1"}, {"builtin_type", "pig"}, {"texture_size", MobJson::array({64, 32})},
        {"parts", MobJson::array({MobJson{{"name", "body"}, {"parent", -1}, {"pivot", MobJson::array({0, 0, 0})},
            {"rotation", MobJson::array({0, 0, 0})}, {"cubes", MobJson::array({MobJson{{"origin", MobJson::array({-4, 0, -4})},
                {"size", MobJson::array({8, 8, 8})}, {"uv", MobJson::array({0, 0})},
                {"faces", MobJson{{"front", MobJson{{"uv", MobJson::array({8, 8})}, {"size", MobJson::array({4, 4})}, {"rotation", 1}}}}}}})}}})}};
    vox::EntityModelMesh custom_mesh;
    if (!vox::build_cuboid_entity_model_from_json(vox::EntityModelType::PIG, cube_model, custom_mesh, err) ||
        custom_mesh.parts.size() != 1 || custom_mesh.indices.size() != 36 || custom_mesh.vertices.size() != 24 ||
        std::abs(custom_mesh.vertices[0].uv.x - 12.0f / 64.0f) > 0.0001f ||
        std::abs(custom_mesh.vertices[0].uv.y - 8.0f / 32.0f) > 0.0001f) {
        std::cerr << "FAIL custom cube model mesh generation: " << err << "\n";
        return 1;
    }
    MobJson invalid_cube_model = cube_model;
    invalid_cube_model["parts"][0]["cubes"][0]["size"][1] = 0;
    if (vox::build_cuboid_entity_model_from_json(vox::EntityModelType::PIG, invalid_cube_model, custom_mesh, err)) {
        std::cerr << "FAIL invalid custom cube model accepted\n";
        return 1;
    }
    invalid_cube_model = cube_model;
    invalid_cube_model["parts"][0]["cubes"][0]["faces"]["front"]["rotation"] = 4;
    if (vox::build_cuboid_entity_model_from_json(vox::EntityModelType::PIG, invalid_cube_model, custom_mesh, err)) {
        std::cerr << "FAIL invalid custom face UV rotation accepted\n";
        return 1;
    }
    const fs::path original_texture_dir = test_assets / "textures/entities/mobs/self_test_mob";
    fs::create_directories(original_texture_dir, ec);
    {
        std::ofstream original_texture(original_texture_dir / "test.png", std::ios::binary);
        if (!original_texture || !(original_texture << "self-test-texture")) {
            std::cerr << "FAIL mob texture fixture write\n";
            return 1;
        }
    }
    cube_model["texture"] = "textures/entities/mobs/self_test_mob/test.png";
    test_mob->data["model"] = cube_model;
    test_mob->data["attributes"]["health"]["max"] = 31.0;
    test_mob->data["attributes"]["health"]["initial"] = 24.5;
    test_mob->data["attributes"]["health"]["regeneration"] = 2.5;
    test_mob->data["attributes"]["health"]["regeneration_interval"] = 4.0;
    test_mob->data["physics"]["hitbox"]["width"] = 1.2;
    test_mob->data["physics"]["hitbox"]["height"] = 1.4;
    test_mob->data["physics"]["hitbox"]["depth"] = 1.0;
    test_mob->data["physics"]["hitbox"]["offset"] = MobJson::array({0.2, 0.1, -0.15});
    test_mob->data["movement"]["walk_speed"] = 2.7;
    test_mob->data["movement"]["run_speed"] = 4.2;
    test_mob->data["movement"]["chase_speed"] = 5.3;
    test_mob->data["movement"]["can_walk"] = false;
    test_mob->data["movement"]["can_run"] = true;
    test_mob->data["movement"]["can_jump"] = true;
    test_mob->data["movement"]["jump_force"] = 8.5;
    test_mob->data["movement"]["can_swim"] = true;
    test_mob->data["movement"]["can_float"] = false;
    test_mob->data["movement"]["rotation_speed"] = 240.0;
    test_mob->data["movement"]["acceleration"] = 3.5;
    test_mob->data["movement"]["deceleration"] = 4.0;
    test_mob->data["physics"]["gravity"] = 0.65;
    test_mob->data["physics"]["push_resistance"] = 0.25;
    test_mob->data["physics"]["pushable"] = false;
    test_mob->data["physics"]["block_collision"] = false;
    test_mob->data["physics"]["entity_collision"] = true;
    test_mob->data["physics"]["step_height"] = 0.3;
    test_mob->data["attributes"]["resistances"]["damage"] = 0.2;
    test_mob->data["attributes"]["resistances"]["knockback"] = 0.3;
    test_mob->data["attributes"]["experience"] = 14;
    test_mob->data["combat"]["can_attack"] = true;
    test_mob->data["combat"]["can_receive_damage"] = true;
    test_mob->data["combat"]["base_damage"] = 6.0;
    test_mob->data["combat"]["attack_range"] = 2.4;
    test_mob->data["combat"]["attack_interval"] = 1.8;
    test_mob->data["combat"]["windup"] = 0.3;
    test_mob->data["combat"]["recovery"] = 0.45;
    test_mob->data["combat"]["attack_chance"] = 0.7;
    test_mob->data["combat"]["target_detection_range"] = 14.0;
    test_mob->data["combat"]["damage_received_multiplier"] = 0.4;
    test_mob->data["environment"]["breathing"] = "water";
    test_mob->data["environment"]["max_submerged_seconds"] = 2.5;
    test_mob->data["environment"]["max_air_seconds"] = 6.0;
    test_mob->data["environment"]["drowning_damage"] = 3.5;
    test_mob->data["environment"]["survives_water"] = false;
    test_mob->data["environment"]["lava_resistant"] = true;
    test_mob->data["environment"]["survives_lava"] = false;
    test_mob->data["environment"]["fall_damage_multiplier"] = 0.75;
    test_mob->data["persistence"]["persistent"] = false;
    test_mob->data["persistence"]["despawn_enabled"] = false;
    test_mob->data["persistence"]["despawn_distance"] = 42.0;
    test_mob->data["persistence"]["max_lifetime_seconds"] = 900.0;
    test_mob->data["persistence"]["save_ai_state"] = false;
    test_mob->data["ai"]["perception"]["vision_radius"] = 19.0;
    test_mob->data["ai"]["perception"]["field_of_view_degrees"] = 95.0;
    test_mob->data["ai"]["perception"]["aggression_distance"] = 7.5;
    test_mob->data["ai"]["perception"]["target_memory_seconds"] = 27.0;
    test_mob->data["ai"]["perception"]["requires_line_of_sight"] = true;
    test_mob->data["ai"]["perception"]["detect_players"] = false;
    MobJson nested_health_condition{{"type", "health_below"}, {"value", 0.35}};
    MobJson nested_not_condition{{"operator", "NOT"}, {"rules", MobJson::array({MobJson{{"type", "is_hurt"}}})}};
    MobJson nested_or_condition{{"operator", "OR"}, {"rules", MobJson::array({nested_health_condition, nested_not_condition})}};
    MobJson chase_conditions{{"operator", "AND"}, {"rules", MobJson::array({MobJson{{"type", "target_visible"}}, nested_or_condition})}};
    MobJson chase_behavior{{"type", "chase_target"}, {"enabled", true}, {"priority", 8}, {"speed", 1.5},
                           {"activation_distance", 12.0}, {"interrupt_distance", 18.0}, {"max_duration", 25.0},
                           {"conditions", chase_conditions}};
    test_mob->data["ai"]["behaviors"] = MobJson::array({
        MobJson{{"type", "wander"}, {"enabled", true}, {"priority", 2}, {"speed", 0.8}},
        chase_behavior,
        MobJson{{"type", "attack_target"}, {"enabled", true}, {"priority", 8}, {"speed", 1.0}},
        MobJson{{"type", "look_around"}, {"enabled", true}, {"priority", 1}, {"speed", 1.0}},
        MobJson{{"type", "flee"}, {"enabled", true}, {"priority", 9}, {"speed", 2.0}},
        MobJson{{"type", "avoid_water"}, {"enabled", true}, {"priority", 2}, {"speed", 1.0}},
        MobJson{{"type", "panic"}, {"enabled", false}, {"priority", 10}, {"speed", 1.0}}
    });
    test_mob->data["interaction"]["feedable"] = true;
    test_mob->data["interaction"]["breedable"] = true;
    test_mob->data["interaction"]["breeding_items"] = MobJson::array({vox::item_ids::apple});
    test_mob->data["interaction"]["favorite_foods"] = MobJson::array({vox::item_ids::bread});
    test_mob->data["reproduction"]["enabled"] = true;
    test_mob->data["reproduction"]["breeding_cooldown_seconds"] = 75.0;
    test_mob->data["reproduction"]["offspring_min"] = 2;
    test_mob->data["reproduction"]["offspring_max"] = 3;
    test_mob->data["spawn"]["natural"]["enabled"] = true;
    test_mob->data["spawn"]["time_of_day"] = MobJson::array({"day"});
    test_mob->data["spawn"]["natural"]["chance"] = 0.65;
    test_mob->data["spawn"]["natural"]["group_min"] = 2;
    test_mob->data["spawn"]["natural"]["group_max"] = 5;
    test_mob->data["spawn"]["natural"]["population_limit"] = 9;
    test_mob->data["spawn"]["natural"]["attempt_interval_seconds"] = 18.0;
    test_mob->data["spawn"]["natural"]["min_player_distance"] = 12.0;
    test_mob->data["spawn"]["natural"]["max_player_distance"] = 48.0;
    test_mob->data["spawn"]["altitude"]["min"] = 12;
    test_mob->data["spawn"]["altitude"]["max"] = 180;
    test_mob->data["spawn"]["altitude"]["allow_caves"] = true;
    test_mob->data["spawn"]["altitude"]["surface"] = false;
    test_mob->data["spawn"]["biomes"] = MobJson::array({"plains", 7});
    test_mob->data["spawn"]["surface"]["solid_required"] = false;
    test_mob->data["spawn"]["surface"]["free_space_above"] = false;
    test_mob->data["spawn"]["surface"]["allow_water"] = true;
    test_mob->data["spawn"]["surface"]["allow_lava"] = false;
    test_mob->data["spawn"]["surface"]["allowed_blocks"] = MobJson::array({voxel::block_ids::grass});
    test_mob->data["spawn"]["surface"]["forbidden_blocks"] = MobJson::array({voxel::block_ids::stone});
    test_mob->data["drops"]["tables"][0]["entries"] = MobJson::array({
        MobJson{{"item_id", vox::item_ids::apple}, {"min_count", 2}, {"max_count", 4}, {"chance", 1.0}},
        MobJson{{"item_id", vox::item_ids::bread}, {"min_count", 1}, {"max_count", 1}, {"chance", 0.25}}
    });
    test_mob->data["drops"]["tables"].push_back(MobJson{{"name", "bonus"}, {"entries", MobJson::array({
        MobJson{{"item_id", vox::item_ids::diamond}, {"min_count", 1}, {"max_count", 2}, {"chance", 0.5}}
    })}});
    const fs::path original_sound_dir = test_assets / "audio/mobs/self_test_mob";
    fs::create_directories(original_sound_dir, ec);
    {
        std::ofstream original_sound(original_sound_dir / "test_ambient.wav", std::ios::binary);
        if (!original_sound || !(original_sound << "self-test-audio")) {
            std::cerr << "FAIL mob audio fixture write\n";
            return 1;
        }
    }
    test_mob->data["sounds"] = MobJson{{"ambient", "audio/mobs/self_test_mob/test_ambient.wav"}, {"step", "audio/test_step.wav"},
                                        {"hurt", "audio/test_hurt.wav"}, {"attack", "audio/test_attack.wav"},
                                        {"death", "audio/test_death.wav"}, {"interaction", "audio/test_interaction.wav"},
                                        {"ambient_settings", MobJson{{"volume", 0.7}, {"audibility_distance", 32.0},
                                            {"interval_min_seconds", 4.0}, {"interval_max_seconds", 9.0}, {"chance", 0.6}}}};
    mob_test.mark_dirty(*test_mob);
    if (!mob_test.duplicate("self_test_mob", "self_test_mob_copy", err)) {
        std::cerr << "FAIL mob duplicate: " << err << "\n";
        return 1;
    }
    StudioMob* test_copy = mob_test.find("self_test_mob_copy");
    if (!test_copy || test_copy->data["sounds"]["ambient"] != "audio/mobs/self_test_mob_copy/test_ambient.wav" ||
        !fs::exists(test_assets / "audio/mobs/self_test_mob_copy/test_ambient.wav") ||
        test_copy->data["model"]["texture"] != "textures/entities/mobs/self_test_mob_copy/test.png" ||
        !fs::exists(test_assets / "textures/entities/mobs/self_test_mob_copy/test.png")) {
        std::cerr << "FAIL duplicated mob audio or texture path/resource copy\n";
        return 1;
    }
    test_copy->data["extension_field"] = "copy-only";
    mob_test.mark_dirty(*test_copy);
    test_mob = mob_test.find("self_test_mob");
    if (!test_mob || test_mob->data["extension_field"] != "preserved" || !mob_test.save(err)) {
        std::cerr << "FAIL mob independent copy or save: " << err << "\n";
        return 1;
    }
    MobDataStore mob_reload;
    if (!mob_reload.load(test_assets.string(), err) || !mob_reload.find("self_test_mob") ||
        mob_reload.find("self_test_mob")->data.value("extension_field", std::string{}) != "preserved" ||
        mob_reload.find("self_test_mob")->data["sounds"]["ambient"] != "audio/mobs/self_test_mob/test_ambient.wav" ||
        mob_reload.find("self_test_mob")->data["model"]["texture"] != "textures/entities/mobs/self_test_mob/test.png" ||
        !mob_reload.find("self_test_mob_copy") ||
        mob_reload.find("self_test_mob_copy")->data.value("extension_field", std::string{}) != "copy-only") {
        std::cerr << "FAIL mob JSON reload, independent audio copy, or unknown-field preservation: " << err << "\n";
        return 1;
    }
    MobJson invalid_item_mob = mob_reload.find("self_test_mob")->data;
    invalid_item_mob["id"] = "invalid_item_test";
    invalid_item_mob["model"]["builtin_type"] = "cow";
    invalid_item_mob["interaction"]["breeding_items"] = MobJson::array({65535});
    const fs::path invalid_item_file = test_assets / "data/mobs/invalid_item_test/mob.json";
    fs::create_directories(invalid_item_file.parent_path(), ec);
    {
        std::ofstream invalid_item_stream(invalid_item_file);
        if (!invalid_item_stream || !(invalid_item_stream << invalid_item_mob.dump(2))) {
            std::cerr << "FAIL invalid-item test fixture write\n";
            return 1;
        }
    }
    MobJson invalid_behavior_mob = mob_reload.find("self_test_mob")->data;
    invalid_behavior_mob["id"] = "invalid_behavior_test";
    invalid_behavior_mob["model"]["builtin_type"] = "cow";
    invalid_behavior_mob["ai"]["behaviors"] = MobJson::array({
        MobJson{{"type", "wander"}, {"enabled", true}, {"priority", 101}, {"speed", 1.0}}
    });
    const fs::path invalid_behavior_file = test_assets / "data/mobs/invalid_behavior_test/mob.json";
    fs::create_directories(invalid_behavior_file.parent_path(), ec);
    {
        std::ofstream invalid_behavior_stream(invalid_behavior_file);
        if (!invalid_behavior_stream || !(invalid_behavior_stream << invalid_behavior_mob.dump(2))) {
            std::cerr << "FAIL invalid-behavior test fixture write\n";
            return 1;
        }
    }
    MobJson invalid_gravity_mob = mob_reload.find("self_test_mob")->data;
    invalid_gravity_mob["id"] = "invalid_gravity_test";
    invalid_gravity_mob["model"]["builtin_type"] = "cow";
    invalid_gravity_mob["physics"]["gravity"] = -0.1;
    const fs::path invalid_gravity_file = test_assets / "data/mobs/invalid_gravity_test/mob.json";
    fs::create_directories(invalid_gravity_file.parent_path(), ec);
    {
        std::ofstream invalid_gravity_stream(invalid_gravity_file);
        if (!invalid_gravity_stream || !(invalid_gravity_stream << invalid_gravity_mob.dump(2))) {
            std::cerr << "FAIL invalid-gravity test fixture write\n";
            return 1;
        }
    }
    MobJson invalid_movement_mob = mob_reload.find("self_test_mob")->data;
    invalid_movement_mob["id"] = "invalid_movement_test";
    invalid_movement_mob["model"]["builtin_type"] = "skeleton";
    invalid_movement_mob["movement"]["acceleration"] = -0.1;
    invalid_movement_mob["physics"]["push_resistance"] = -0.1;
    const fs::path invalid_movement_file = test_assets / "data/mobs/invalid_movement_test/mob.json";
    fs::create_directories(invalid_movement_file.parent_path(), ec);
    {
        std::ofstream invalid_movement_stream(invalid_movement_file);
        if (!invalid_movement_stream || !(invalid_movement_stream << invalid_movement_mob.dump(2))) {
            std::cerr << "FAIL invalid-movement test fixture write\n";
            return 1;
        }
    }
    MobJson invalid_environment_mob = mob_reload.find("self_test_mob")->data;
    invalid_environment_mob["id"] = "invalid_environment_test";
    invalid_environment_mob["model"]["builtin_type"] = "cow";
    invalid_environment_mob["environment"]["max_air_seconds"] = -1.0;
    MobJson invalid_experience_mob = mob_reload.find("self_test_mob")->data;
    invalid_experience_mob["id"] = "invalid_experience_test";
    invalid_experience_mob["model"]["builtin_type"] = "cow";
    invalid_experience_mob["attributes"]["experience"] = 1.5;
    const fs::path invalid_environment_file = test_assets / "data/mobs/invalid_environment_test/mob.json";
    fs::create_directories(invalid_environment_file.parent_path(), ec);
    {
        std::ofstream invalid_environment_stream(invalid_environment_file);
        if (!invalid_environment_stream || !(invalid_environment_stream << invalid_environment_mob.dump(2))) {
            std::cerr << "FAIL invalid-environment test fixture write\n";
            return 1;
        }
    }
    const fs::path invalid_experience_file = test_assets / "data/mobs/invalid_experience_test/mob.json";
    fs::create_directories(invalid_experience_file.parent_path(), ec);
    {
        std::ofstream invalid_experience_stream(invalid_experience_file);
        if (!invalid_experience_stream || !(invalid_experience_stream << invalid_experience_mob.dump(2))) {
            std::cerr << "FAIL invalid-experience test fixture write\n";
            return 1;
        }
    }
    vox::EntityManager runtime_mobs;
    std::vector<std::string> runtime_warnings;
    if (!runtime_mobs.load_mob_definitions(test_assets.string(), runtime_warnings, err) ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).configured ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).max_health - 31.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).initial_health - 24.5f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).health_regeneration - 2.5f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).health_regeneration_interval - 4.0f) > 0.001f ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).save_health ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).height - 1.4f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).radius - 0.6f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).hitbox_offset.x - 0.2f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).hitbox_offset.y - 0.1f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).hitbox_offset.z + 0.15f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).walk_speed - 2.7f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).run_speed - 4.2f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).chase_speed - 5.3f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).can_walk ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).can_run ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).can_jump ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).jump_force - 8.5f) > 0.001f ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).can_swim ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).can_float ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).gravity_multiplier - 0.65f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).push_resistance - 0.25f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).pushable ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).block_collision ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).entity_collision ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).step_height - 0.3f) > 0.001f ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).has_step_height ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).rotation_speed_degrees - 240.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).acceleration - 3.5f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).deceleration - 4.0f) > 0.001f ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).has_rotation_speed ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).has_acceleration ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).has_deceleration ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_ambient != "audio/mobs/self_test_mob/test_ambient.wav" ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_ambient_volume - 0.7f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_ambient_distance - 32.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_ambient_interval_min - 4.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_ambient_interval_max - 9.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_ambient_chance - 0.6f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_step != "audio/test_step.wav" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_hurt != "audio/test_hurt.wav" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_attack != "audio/test_attack.wav" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_death != "audio/test_death.wav" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).sound_interaction != "audio/test_interaction.wav" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).experience_reward != 14 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).can_attack != true ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).can_receive_damage != true ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).base_damage - 6.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).attack_range - 2.4f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).attack_interval - 1.8f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).attack_windup - 0.3f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).attack_recovery - 0.45f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).attack_chance - 0.7f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).target_detection_range - 14.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).damage_received_multiplier - 0.4f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).vision_radius - 19.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).field_of_view_degrees - 95.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).aggression_distance - 7.5f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).target_memory_seconds - 27.0f) > 0.001f ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).requires_line_of_sight ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).detect_players ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors_configured ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors.size() != 6 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].type != "chase_target" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].priority != 8 ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].speed - 1.5f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].activation_distance - 12.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].interrupt_distance - 18.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].max_duration - 25.0f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].conditions.rules.size() != 2 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].conditions.rules[1].operation != "OR" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].conditions.rules[1].rules.size() != 2 ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].conditions.rules[1].rules[0].value - 0.35f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].conditions.rules[1].rules[1].operation != "NOT" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors[1].conditions.rules[1].rules[1].rules[0].type != "is_hurt" ||
        std::none_of(runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors.begin(), runtime_mobs.mob_definition(vox::EntityModelType::PIG).ai_behaviors.end(), [](const vox::MobRuntimeBehavior& behavior) {
            return behavior.type == "flee" && behavior.priority == 9 && std::abs(behavior.speed - 2.0f) < 0.001f;
        }) ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).feedable ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).breedable ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).reproduction_enabled ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).breeding_cooldown_seconds - 75.0f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).offspring_min != 2 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).offspring_max != 3 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).breeding_item_ids != std::vector<uint16_t>{vox::item_ids::apple} ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).favorite_food_ids != std::vector<uint16_t>{vox::item_ids::bread} ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).natural_spawn_enabled ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_times_configured ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_times != std::vector<std::string>{"day"} ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_chance - 0.65f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_group_min != 2 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_group_max != 5 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_population_limit != 9 ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_attempt_interval - 18.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_min_player_distance - 12.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_max_player_distance - 48.0f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_min_altitude != 12 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_max_altitude != 180 ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_allow_caves ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_surface ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_solid_required ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_free_space_above ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_allow_water ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_allow_lava ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_biome_names.size() != 1 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_biome_names[0] != "plains" ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_biome_ids.size() != 1 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_biome_ids[0] != 7 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_allowed_blocks != std::vector<uint16_t>{voxel::block_ids::grass} ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).spawn_forbidden_blocks != std::vector<uint16_t>{voxel::block_ids::stone} ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).drops_configured ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).drops.size() != 3 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).drops[0].item_id != vox::item_ids::apple ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).drops[0].min_count != 2 ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).drops[0].max_count != 4 ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).drops[1].chance - 0.25f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).drops[2].item_id != vox::item_ids::diamond ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).damage_resistance - 0.2f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).breathes_air ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).breathes_water ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).max_submerged_seconds - 2.5f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).max_air_seconds - 6.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).drowning_damage - 3.5f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).survives_water ||
        !runtime_mobs.mob_definition(vox::EntityModelType::PIG).lava_resistant ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).survives_lava ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).fall_damage_multiplier - 0.75f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).persistent ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).despawn_enabled ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).despawn_distance - 42.0f) > 0.001f ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).max_lifetime_seconds - 900.0f) > 0.001f ||
        runtime_mobs.mob_definition(vox::EntityModelType::PIG).save_ai_state ||
        runtime_mobs.mob_definition(vox::EntityModelType::COW).configured ||
        std::none_of(runtime_warnings.begin(), runtime_warnings.end(), [](const std::string& warning) {
            return warning.find("invalid_item_test") != std::string::npos && warning.find("campos de runtime invalidos") != std::string::npos;
        }) ||
        std::none_of(runtime_warnings.begin(), runtime_warnings.end(), [](const std::string& warning) {
            return warning.find("invalid_behavior_test") != std::string::npos && warning.find("campos de runtime invalidos") != std::string::npos;
        }) ||
        std::none_of(runtime_warnings.begin(), runtime_warnings.end(), [](const std::string& warning) {
            return warning.find("invalid_gravity_test") != std::string::npos && warning.find("campos de runtime invalidos") != std::string::npos;
        }) ||
        std::none_of(runtime_warnings.begin(), runtime_warnings.end(), [](const std::string& warning) {
            return warning.find("invalid_movement_test") != std::string::npos && warning.find("campos de runtime invalidos") != std::string::npos;
        }) ||
        std::none_of(runtime_warnings.begin(), runtime_warnings.end(), [](const std::string& warning) {
            return warning.find("invalid_environment_test") != std::string::npos && warning.find("campos de runtime invalidos") != std::string::npos;
        }) ||
        std::none_of(runtime_warnings.begin(), runtime_warnings.end(), [](const std::string& warning) {
            return warning.find("invalid_experience_test") != std::string::npos && warning.find("campos de runtime invalidos") != std::string::npos;
        }) ||
        std::abs(runtime_mobs.mob_definition(vox::EntityModelType::PIG).knockback_resistance - 0.3f) > 0.001f) {
            std::cerr << "FAIL runtime mob definition loading: " << err << "\n";
            return 1;
        }
        StudioMob invalid_environment_definition = *mob_reload.find("self_test_mob");
        invalid_environment_definition.data["environment"]["breathing"] = "steam";
        if (MobDataStore::validate_definition(invalid_environment_definition).ok) {
            std::cerr << "FAIL invalid breathing mode passed Studio validation\n";
            return 1;
        }
        StudioMob invalid_experience_definition = *mob_reload.find("self_test_mob");
        invalid_experience_definition.data["drops"]["experience"] = -1;
        if (MobDataStore::validate_definition(invalid_experience_definition).ok) {
            std::cerr << "FAIL invalid XP reward passed Studio validation\n";
            return 1;
        }
        vox::WorldManager reward_world(std::make_shared<vox::BlockRegistry>(), std::make_shared<vox::BiomeRegistry>());
        vox::EntityManager reward_entities;
        std::vector<std::string> reward_warnings;
        if (!reward_entities.load_mob_definitions(test_assets.string(), reward_warnings, err)) {
            std::cerr << "FAIL load mob definitions for XP reward test: " << err << "\n";
            return 1;
        }
        vox::SavedEntity saved_pig;
        saved_pig.type = static_cast<uint8_t>(vox::EntityModelType::PIG);
        saved_pig.position = vox::Vec3(0.0f, 10.0f, 0.0f);
        saved_pig.health = 24.5f;
        reward_entities.import_saved({saved_pig}, reward_world, 1337);
        const auto spawned_pigs = reward_entities.export_net_mobs();
        vox::NetAttackMobResult attack_result;
        vox::AudioSystem silent_audio;
        if (spawned_pigs.size() != 1 ||
            !reward_entities.apply_remote_attack(spawned_pigs[0].id, vox::Vec3(0.0f, 0.0f, 1.0f), 1000.0f, attack_result, silent_audio) ||
            !attack_result.killed || attack_result.experience != 14) {
            std::cerr << "FAIL configured mob XP reward was not returned by runtime kill\n";
            return 1;
        }

        const fs::path ai_fixture_root = test_assets / "ai_state_runtime";
        const fs::path ai_fixture_file = ai_fixture_root / "data/mobs/ai_state_test/mob.json";
        MobJson ai_fixture = mob_reload.find("self_test_mob")->data;
        ai_fixture["id"] = "ai_state_test";
        ai_fixture["model"]["builtin_type"] = "cow";
        ai_fixture["persistence"]["persistent"] = true;
        ai_fixture["persistence"]["save_ai_state"] = true;
        fs::create_directories(ai_fixture_file.parent_path(), ec);
        {
            std::ofstream ai_fixture_stream(ai_fixture_file);
            if (!ai_fixture_stream || !(ai_fixture_stream << ai_fixture.dump(2))) {
                std::cerr << "FAIL write AI-state runtime fixture\n";
                return 1;
            }
        }
        vox::EntityManager ai_state_entities;
        std::vector<std::string> ai_state_warnings;
        if (!ai_state_entities.load_mob_definitions(ai_fixture_root.string(), ai_state_warnings, err)) {
            std::cerr << "FAIL load AI-state runtime fixture: " << err << "\n";
            return 1;
        }
        vox::SavedEntity saved_ai_mob;
        saved_ai_mob.type = static_cast<uint8_t>(vox::EntityModelType::COW);
        saved_ai_mob.position = vox::Vec3(1.0f, 10.0f, 1.0f);
        saved_ai_mob.health = 20.0f;
        saved_ai_mob.active_behavior_type = "wander";
        saved_ai_mob.active_behavior_elapsed = 4.25f;
        saved_ai_mob.has_remembered_target = true;
        saved_ai_mob.remembered_target_position = vox::Vec3(10.0f, 20.0f, 30.0f);
        saved_ai_mob.target_memory_remaining = 6.5f;
        ai_state_entities.import_saved({saved_ai_mob}, reward_world, 1337);
        auto ai_roundtrip = ai_state_entities.export_saved(saved_ai_mob.position, 16.0f);
        if (ai_roundtrip.size() != 1 || ai_roundtrip[0].active_behavior_type != "wander" ||
            std::abs(ai_roundtrip[0].active_behavior_elapsed - 4.25f) > 0.001f ||
            !ai_roundtrip[0].has_remembered_target ||
            ai_roundtrip[0].remembered_target_position != saved_ai_mob.remembered_target_position ||
            std::abs(ai_roundtrip[0].target_memory_remaining - 6.5f) > 0.001f) {
            std::cerr << "FAIL enabled AI persistence did not restore active behavior and target memory\n";
            return 1;
        }
        ai_fixture["persistence"]["save_ai_state"] = false;
        {
            std::ofstream ai_fixture_stream(ai_fixture_file, std::ios::trunc);
            if (!ai_fixture_stream || !(ai_fixture_stream << ai_fixture.dump(2))) {
                std::cerr << "FAIL update AI-state runtime fixture\n";
                return 1;
            }
        }
        if (!ai_state_entities.load_mob_definitions(ai_fixture_root.string(), ai_state_warnings, err)) {
            std::cerr << "FAIL reload AI-state runtime fixture: " << err << "\n";
            return 1;
        }
        ai_state_entities.import_saved({saved_ai_mob}, reward_world, 1337);
        ai_roundtrip = ai_state_entities.export_saved(saved_ai_mob.position, 16.0f);
        if (ai_roundtrip.size() != 1 || !ai_roundtrip[0].active_behavior_type.empty() ||
            ai_roundtrip[0].active_behavior_elapsed != 0.0f || ai_roundtrip[0].has_remembered_target) {
            std::cerr << "FAIL disabled AI persistence restored transient AI state\n";
            return 1;
        }

        if (!mob_reload.erase("self_test_mob_copy", err) || !mob_reload.save(err) ||
         fs::exists(test_assets / "data/mobs/self_test_mob_copy/mob.json") ||
         fs::exists(test_assets / "audio/mobs/self_test_mob_copy") ||
         !fs::exists(test_assets / "audio/mobs/self_test_mob/test_ambient.wav") ||
         fs::exists(test_assets / "textures/entities/mobs/self_test_mob_copy") ||
         !fs::exists(test_assets / "textures/entities/mobs/self_test_mob/test.png")) {
        std::cerr << "FAIL mob deletion persistence or independent resource cleanup: " << err << "\n";
        return 1;
    }
    std::cout << "[PASS] Mob definitions persist independently; runtime validates movement physics, gravity, AI priorities and registered feed items, and loads combat, behavior, breeding, spawn filters, and drops\n";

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
