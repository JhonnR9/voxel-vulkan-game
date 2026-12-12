#include "studio_pickers.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif

namespace studio {

namespace {

std::string to_lower_str(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool matches_query(const std::string& q_lower, uint16_t id, const std::string& a, const std::string& b = "") {
    if (q_lower.empty()) return true;
    if (std::to_string(id).find(q_lower) != std::string::npos) return true;
    if (to_lower_str(a).find(q_lower) != std::string::npos) return true;
    if (!b.empty() && to_lower_str(b).find(q_lower) != std::string::npos) return true;
    return false;
}

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string encoded = path.generic_u8string();
    return std::string(encoded.begin(), encoded.end());
}

std::string choose_png_file() {
#ifdef _WIN32
    wchar_t file_name[32768] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFile = file_name;
    ofn.lpstrTitle = L"Selecionar textura PNG";
    ofn.nMaxFile = static_cast<DWORD>(sizeof(file_name) / sizeof(file_name[0]));
    ofn.lpstrFilter = L"Imagens PNG (*.png)\0*.png\0Todos os arquivos (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, file_name, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string result(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, file_name, -1, result.data(), bytes, nullptr, nullptr);
    result.pop_back();
    return result;
#else
    return {};
#endif
}

} // namespace

bool StudioPickers::import_mob_texture(const std::string& assets_dir, const std::string& mob_id,
                                       std::string& out_relative_path, std::string& out_error) {
    namespace fs = std::filesystem;
    out_relative_path.clear();
    out_error.clear();
    if (mob_id.empty() || !std::all_of(mob_id.begin(), mob_id.end(), [](unsigned char ch) {
            return std::isalnum(ch) || ch == '_' || ch == '-';
        })) {
        out_error = "Invalid mob ID for texture import";
        return false;
    }
    const std::string selected = choose_png_file();
    if (selected.empty()) return false;
    const fs::path source = fs::u8path(selected);
    std::string extension = source.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (extension != ".png") {
        out_error = "Only PNG textures can be imported";
        return false;
    }
    const fs::path texture_dir = fs::path(assets_dir) / "textures" / "entities" / "mobs" / mob_id;
    std::error_code ec;
    fs::create_directories(texture_dir, ec);
    if (ec) {
        out_error = "Could not create mob texture directory: " + ec.message();
        return false;
    }
    fs::path destination = texture_dir / source.filename();
    const std::string stem = source.stem().string();
    const std::string ext = source.extension().string();
    for (unsigned suffix = 1; fs::exists(destination, ec) && !ec; ++suffix)
        destination = texture_dir / (stem + "_" + std::to_string(suffix) + ext);
    if (ec || !fs::copy_file(source, destination, fs::copy_options::none, ec) || ec) {
        out_error = "Could not copy mob texture: " + ec.message();
        return false;
    }
    out_relative_path = path_to_utf8(fs::path("textures") / "entities" / "mobs" / mob_id / destination.filename());
    return true;
}

void StudioPickers::close() {
    kind_ = StudioPopupKind::NONE;
    filter_.clear();
    new_cat_input_.clear();
    scroll_ = 0.0f;
}

void StudioPickers::open_block_picker(const std::string& title, uint16_t current_id, bool allow_none,
                                      std::function<void(bool, uint16_t)> on_select) {
    kind_ = StudioPopupKind::BLOCK_PICKER;
    title_ = title;
    current_id_ = current_id;
    allow_none_ = allow_none;
    filter_.clear();
    scroll_ = 0.0f;
    on_select_id_ = std::move(on_select);
}

void StudioPickers::open_item_picker(const std::string& title, uint16_t current_id, bool allow_clear,
                                     std::function<void(bool, uint16_t)> on_select) {
    kind_ = StudioPopupKind::ITEM_PICKER;
    title_ = title;
    current_id_ = current_id;
    allow_none_ = allow_clear;
    filter_.clear();
    scroll_ = 0.0f;
    on_select_id_ = std::move(on_select);
}

void StudioPickers::open_category_picker(const std::string& title, bool is_block_categories,
                                         const std::string& current_cat,
                                         std::function<void(const std::string&)> on_select) {
    kind_ = StudioPopupKind::CATEGORY_PICKER;
    title_ = title;
    is_block_cat_ = is_block_categories;
    current_str_ = current_cat;
    filter_.clear();
    new_cat_input_.clear();
    scroll_ = 0.0f;
    on_select_str_ = std::move(on_select);
}

void StudioPickers::open_texture_picker(const std::string& title, bool is_block_textures,
                                        const std::string& current_path,
                                        std::function<void(const std::string&)> on_select) {
    kind_ = StudioPopupKind::TEXTURE_PICKER;
    title_ = title;
    is_block_tex_ = is_block_textures;
    current_str_ = current_path;
    filter_.clear();
    scroll_ = 0.0f;
    on_select_str_ = std::move(on_select);
}

void StudioPickers::open_confirm(const std::string& title, const std::string& message,
                                 const std::string& confirm_label, const vox::Vec4& confirm_accent,
                                 std::function<void()> on_confirm) {
    kind_ = StudioPopupKind::CONFIRM;
    title_ = title;
    message_ = message;
    confirm_label_ = confirm_label;
    confirm_accent_ = confirm_accent;
    on_confirm_ = std::move(on_confirm);
}

void StudioPickers::draw(vox::Renderer& renderer, editor::ImmediateUI& ui, StudioDataStore& data,
                         const editor::UIInput& input, float sw, float sh) {
    if (kind_ == StudioPopupKind::NONE) return;

    if (input.key_escape) {
        close();
        return;
    }

    // Dim backdrop
    renderer.draw_rect(0.0f, 0.0f, sw, sh, {0.01f, 0.02f, 0.04f, 0.72f});

    ui.begin_frame(renderer, input, false);

    if (kind_ == StudioPopupKind::CONFIRM) {
        const float mw = std::min(560.0f, sw - 40.0f);
        const float mh = 210.0f;
        const float mx = (sw - mw) * 0.5f;
        const float my = (sh - mh) * 0.5f;

        renderer.draw_rect(mx, my, mw, mh, {0.085f, 0.11f, 0.16f, 0.98f});
        renderer.draw_rect_outline(mx, my, mw, mh, 1.5f, {0.36f, 0.54f, 0.78f, 0.96f});
        renderer.draw_rect(mx, my, mw, 40.0f, {0.11f, 0.15f, 0.22f, 0.98f});
        renderer.draw_text(mx + 16.0f, my + 11.0f, title_, {0.96f, 0.98f, 1.0f, 1.0f}, 0.86f);

        // Word-wrap / multi-line message display
        float ty = my + 56.0f;
        std::string rem = message_;
        while (!rem.empty() && ty < my + mh - 58.0f) {
            size_t nl = rem.find('\n');
            std::string line = (nl == std::string::npos) ? rem : rem.substr(0, nl);
            rem = (nl == std::string::npos) ? "" : rem.substr(nl + 1);
            if (line.size() > 68) {
                rem = line.substr(68) + (rem.empty() ? "" : "\n" + rem);
                line = line.substr(0, 68);
            }
            renderer.draw_text(mx + 18.0f, ty, line, {0.84f, 0.90f, 0.97f, 1.0f}, 0.72f);
            ty += 22.0f;
        }

        const float bw = 136.0f;
        const float by = my + mh - 48.0f;
        if (ui.button("Cancelar", {mx + mw - bw * 2.0f - 28.0f, by, bw, 32.0f}, false,
                      {0.24f, 0.29f, 0.38f, 0.96f}, 0.74f)) {
            close();
            ui.end_frame();
            return;
        }
        if (ui.button(confirm_label_, {mx + mw - bw - 16.0f, by, bw, 32.0f}, false, confirm_accent_, 0.74f)) {
            auto cb = std::move(on_confirm_);
            close();
            if (cb) cb();
            ui.end_frame();
            return;
        }
        ui.end_frame();
        return;
    }

    // Standard modal sizing for visual pickers
    const float mw = std::min(920.0f, sw - 60.0f);
    const float mh = std::min(660.0f, sh - 60.0f);
    const float mx = (sw - mw) * 0.5f;
    const float my = (sh - mh) * 0.5f;

    renderer.draw_rect(mx, my, mw, mh, {0.075f, 0.098f, 0.145f, 0.98f});
    renderer.draw_rect_outline(mx, my, mw, mh, 1.5f, {0.34f, 0.54f, 0.80f, 0.96f});
    renderer.draw_rect(mx, my, mw, 42.0f, {0.10f, 0.14f, 0.21f, 0.98f});
    renderer.draw_text(mx + 16.0f, my + 12.0f, title_, {0.95f, 0.98f, 1.0f, 1.0f}, 0.86f);

    if (ui.button("Fechar (Esc)", {mx + mw - 122.0f, my + 7.0f, 110.0f, 28.0f}, false,
                  {0.56f, 0.24f, 0.26f, 0.96f}, 0.68f)) {
        close();
        ui.end_frame();
        return;
    }

    // Search input handling (always active while picker is open unless creating a new category)
    float y = my + 52.0f;
    if (kind_ == StudioPopupKind::CATEGORY_PICKER) {
        // New category creator bar at top
        const float create_btn_w = 156.0f;
        float ty = y;
        ui.text_field("cat_new_input", "Nova categoria", new_cat_input_, mx + 16.0f, ty, mw - create_btn_w - 42.0f,
                      "Digite o nome da nova categoria e clique em Criar");
        if (ui.button("Criar e Selecionar", {mx + mw - create_btn_w - 16.0f, y, create_btn_w, 26.0f}, false,
                      {0.18f, 0.58f, 0.36f, 0.98f}, 0.68f) && !new_cat_input_.empty()) {
            std::string created = to_lower_str(new_cat_input_);
            if (is_block_cat_) data.register_block_category(created);
            else data.register_item_category(created);
            auto cb = std::move(on_select_str_);
            close();
            if (cb) cb(created);
            ui.end_frame();
            return;
        }
        y += 38.0f;
    } else {
        if (!input.typed_text.empty()) filter_ += input.typed_text;
        if (input.key_backspace && !filter_.empty()) filter_.pop_back();

        const float clear_w = allow_none_ ? 148.0f : 0.0f;
        const float search_w = mw - 32.0f - (allow_none_ ? (clear_w + 10.0f) : 0.0f);
        renderer.draw_rect(mx + 16.0f, y, search_w, 30.0f, {0.045f, 0.062f, 0.095f, 0.98f});
        renderer.draw_rect_outline(mx + 16.0f, y, search_w, 30.0f, 1.0f, {0.28f, 0.44f, 0.68f, 0.95f});
        std::string search_lbl = filter_.empty() ? "Pesquisar por ID ou nome..." : ("Busca: " + filter_ + "|");
        renderer.draw_text(mx + 26.0f, y + 7.0f, search_lbl,
                           filter_.empty() ? vox::Vec4(0.54f, 0.62f, 0.74f, 1.0f)
                                           : vox::Vec4(0.95f, 0.98f, 1.0f, 1.0f),
                           0.72f);

        if (allow_none_) {
            if (ui.button("Nenhum / Limpar", {mx + 16.0f + search_w + 10.0f, y, clear_w, 30.0f}, false,
                          {0.58f, 0.34f, 0.20f, 0.96f}, 0.68f)) {
                auto cb = std::move(on_select_id_);
                close();
                if (cb) cb(false, 0);
                ui.end_frame();
                return;
            }
        }
        y += 40.0f;
    }

    const editor::Rect view{mx + 14.0f, y, mw - 28.0f, mh - (y - my) - 14.0f};
    if (view.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) {
        scroll_ -= input.scroll_y * 44.0f;
    }

    renderer.draw_rect(view.x, view.y, view.w, view.h, {0.048f, 0.064f, 0.098f, 0.95f});
    renderer.draw_rect_outline(view.x, view.y, view.w, view.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.90f});

    ui.push_clip(view);
    const std::string q_lower = to_lower_str(filter_);
    float content_h = 20.0f;

    if (kind_ == StudioPopupKind::BLOCK_PICKER || kind_ == StudioPopupKind::ITEM_PICKER) {
        const float cell_w = 136.0f;
        const float cell_h = 104.0f;
        const float gap = 8.0f;
        const int cols = std::max(1, int((view.w - 22.0f) / (cell_w + gap)));

        if (kind_ == StudioPopupKind::BLOCK_PICKER) {
            int idx = 0;
            for (const auto& b : data.blocks()) {
                if (!matches_query(q_lower, b.id, b.name, b.display_name)) continue;
                const int col = idx % cols;
                const int row = idx / cols;
                const float cx = view.x + 10.0f + float(col) * (cell_w + gap);
                const float cy = view.y + 10.0f + float(row) * (cell_h + gap) - scroll_;
                editor::Rect r{cx, cy, cell_w, cell_h};
                const bool selected = (b.id == current_id_);
                const bool hov = ui.is_hovered(r);

                if (ui.is_visible(r)) {
                    vox::Vec4 bg = selected ? vox::Vec4(0.16f, 0.34f, 0.56f, 0.98f)
                                            : (hov ? vox::Vec4(0.14f, 0.20f, 0.30f, 0.96f)
                                                   : vox::Vec4(0.09f, 0.12f, 0.18f, 0.95f));
                    vox::Vec4 brd = selected ? vox::Vec4(0.46f, 0.82f, 1.0f, 1.0f)
                                             : (hov ? vox::Vec4(0.38f, 0.58f, 0.86f, 0.95f)
                                                    : vox::Vec4(0.20f, 0.26f, 0.36f, 0.85f));
                    renderer.draw_rect(r.x, r.y, r.w, r.h, bg);
                    renderer.draw_rect_outline(r.x, r.y, r.w, r.h, selected ? 2.0f : 1.0f, brd);

                    if (b.id > 0) renderer.draw_block_icon(cx + (cell_w - 46.0f) * 0.5f, cy + 8.0f, 46.0f, b.id);
                    else renderer.draw_rect_outline(cx + (cell_w - 42.0f) * 0.5f, cy + 10.0f, 42.0f, 42.0f, 1.0f, {0.4f, 0.45f, 0.55f, 0.7f});

                    renderer.draw_text(cx + 6.0f, cy + 6.0f, "#" + std::to_string(b.id), {0.64f, 0.80f, 0.96f, 1.0f}, 0.56f);
                    std::string label = b.display_name.empty() ? b.name : b.display_name;
                    if (label.size() > 16) label = label.substr(0, 15) + "..";
                    renderer.draw_text(cx + 6.0f, cy + 62.0f, label, {0.95f, 0.97f, 1.0f, 1.0f}, 0.62f);
                    renderer.draw_text(cx + 6.0f, cy + 80.0f, b.category, {0.56f, 0.68f, 0.82f, 1.0f}, 0.54f);
                }
                if (hov && input.lmb_clicked) {
                    auto cb = std::move(on_select_id_);
                    uint16_t chosen = b.id;
                    close();
                    if (cb) cb(true, chosen);
                    ui.pop_clip();
                    ui.end_frame();
                    return;
                }
                ++idx;
            }
            const int rows = (idx + cols - 1) / cols;
            content_h = float(rows) * (cell_h + gap) + 20.0f;
        } else {
            int idx = 0;
            for (const auto& it : data.items()) {
                if (!matches_query(q_lower, it.id, it.name, it.display_name)) continue;
                const int col = idx % cols;
                const int row = idx / cols;
                const float cx = view.x + 10.0f + float(col) * (cell_w + gap);
                const float cy = view.y + 10.0f + float(row) * (cell_h + gap) - scroll_;
                editor::Rect r{cx, cy, cell_w, cell_h};
                const bool selected = (it.id == current_id_);
                const bool hov = ui.is_hovered(r);

                if (ui.is_visible(r)) {
                    vox::Vec4 bg = selected ? vox::Vec4(0.16f, 0.34f, 0.56f, 0.98f)
                                            : (hov ? vox::Vec4(0.14f, 0.20f, 0.30f, 0.96f)
                                                   : vox::Vec4(0.09f, 0.12f, 0.18f, 0.95f));
                    vox::Vec4 brd = selected ? vox::Vec4(0.46f, 0.82f, 1.0f, 1.0f)
                                             : (hov ? vox::Vec4(0.38f, 0.58f, 0.86f, 0.95f)
                                                    : vox::Vec4(0.20f, 0.26f, 0.36f, 0.85f));
                    renderer.draw_rect(r.x, r.y, r.w, r.h, bg);
                    renderer.draw_rect_outline(r.x, r.y, r.w, r.h, selected ? 2.0f : 1.0f, brd);

                    renderer.draw_block_icon(cx + (cell_w - 46.0f) * 0.5f, cy + 8.0f, 46.0f, it.id);
                    renderer.draw_text(cx + 6.0f, cy + 6.0f, "#" + std::to_string(it.id), {0.64f, 0.80f, 0.96f, 1.0f}, 0.56f);
                    std::string label = it.display_name.empty() ? it.name : it.display_name;
                    if (label.size() > 16) label = label.substr(0, 15) + "..";
                    renderer.draw_text(cx + 6.0f, cy + 62.0f, label, {0.95f, 0.97f, 1.0f, 1.0f}, 0.62f);
                    renderer.draw_text(cx + 6.0f, cy + 80.0f, it.type, {0.56f, 0.68f, 0.82f, 1.0f}, 0.54f);
                }
                if (hov && input.lmb_clicked) {
                    auto cb = std::move(on_select_id_);
                    uint16_t chosen = it.id;
                    close();
                    if (cb) cb(true, chosen);
                    ui.pop_clip();
                    ui.end_frame();
                    return;
                }
                ++idx;
            }
            const int rows = (idx + cols - 1) / cols;
            content_h = float(rows) * (cell_h + gap) + 20.0f;
        }
    } else if (kind_ == StudioPopupKind::CATEGORY_PICKER) {
        const auto& cats = is_block_cat_ ? data.block_categories() : data.item_categories();
        float cy = view.y + 12.0f - scroll_;
        for (const auto& c : cats) {
            editor::Rect row{view.x + 12.0f, cy, view.w - 38.0f, 34.0f};
            const bool active = (c == current_str_);
            if (ui.button((active ? "[Atual] " : "") + c, row, active, {0.20f, 0.54f, 0.88f, 0.96f}, 0.76f)) {
                auto cb = std::move(on_select_str_);
                close();
                if (cb) cb(c);
                ui.pop_clip();
                ui.end_frame();
                return;
            }
            cy += 40.0f;
        }
        content_h = float(cats.size()) * 40.0f + 24.0f;
    } else if (kind_ == StudioPopupKind::TEXTURE_PICKER) {
        const auto& texs = is_block_tex_ ? data.available_block_textures() : data.available_item_textures();
        float cy = view.y + 12.0f - scroll_;
        int count = 0;
        {
            editor::Rect import_btn{view.x + 12.0f, cy, view.w - 38.0f, 32.0f};
            if (ui.button("+ Importar PNG do computador...", import_btn, false,
                          {0.16f, 0.48f, 0.34f, 0.98f}, 0.70f,
                          "Copiar uma imagem PNG para a pasta de texturas do jogo")) {
                const std::string source = choose_png_file();
                if (!source.empty()) {
                    namespace fs = std::filesystem;
                    const fs::path source_path = fs::u8path(source);
                    std::string selected_ext = source_path.extension().string();
                    std::transform(selected_ext.begin(), selected_ext.end(), selected_ext.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (selected_ext != ".png") {
                        ui.pop_clip();
                        ui.end_frame();
                        return;
                    }
                    const fs::path texture_dir = fs::path(data.assets_dir()) / "textures" /
                                                 (is_block_tex_ ? "blocks" : "items");
                    std::error_code ec;
                    fs::create_directories(texture_dir, ec);
                    fs::path destination = texture_dir / source_path.filename();
                    if (!ec) {
                        const std::string stem = source_path.stem().string();
                        const std::string ext = source_path.extension().string();
                        for (int suffix = 1; fs::exists(destination, ec) && !ec; ++suffix)
                            destination = texture_dir / (stem + "_" + std::to_string(suffix) + ext);
                        fs::copy_file(source_path, destination, fs::copy_options::none, ec);
                    }
                    if (!ec) {
                        data.refresh_texture_lists(data.assets_dir());
                        const std::string relative = "assets/textures/" +
                            std::string(is_block_tex_ ? "blocks/" : "items/") + destination.filename().string();
                        auto cb = std::move(on_select_str_);
                        close();
                        if (cb) cb(relative);
                        ui.pop_clip();
                        ui.end_frame();
                        return;
                    }
                }
            }
            cy += 38.0f;
            ++count;
        }
        {
            editor::Rect clr{view.x + 12.0f, cy, view.w - 38.0f, 30.0f};
            if (ui.button("[Limpar textura]", clr, current_str_.empty(), {0.52f, 0.30f, 0.22f, 0.96f}, 0.70f)) {
                auto cb = std::move(on_select_str_);
                close();
                if (cb) cb("");
                ui.pop_clip();
                ui.end_frame();
                return;
            }
            cy += 36.0f;
            ++count;
        }
        for (const auto& t : texs) {
            if (!q_lower.empty() && to_lower_str(t).find(q_lower) == std::string::npos) continue;
            editor::Rect row{view.x + 12.0f, cy, view.w - 38.0f, 30.0f};
            const bool active = (t == current_str_);
            if (ui.button(t, row, active, {0.20f, 0.54f, 0.88f, 0.96f}, 0.68f)) {
                auto cb = std::move(on_select_str_);
                close();
                if (cb) cb(t);
                ui.pop_clip();
                ui.end_frame();
                return;
            }
            cy += 34.0f;
            ++count;
        }
        content_h = float(count) * 35.0f + 24.0f;
    }

    ui.pop_clip();
    ui.draw_scrollbar(view, content_h, scroll_);
    ui.end_frame();
}

} // namespace studio
