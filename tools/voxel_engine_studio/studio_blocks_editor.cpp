#include "studio_blocks_editor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>

namespace studio {

namespace {

std::string lower_b(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string stem_of(const std::string& p) {
    if (p.empty()) return "";
    return std::filesystem::path(p).stem().string();
}

} // namespace

void BlocksEditorPanel::draw(vox::Renderer& renderer, editor::ImmediateUI& ui, StudioDataStore& data,
                             StudioPickers& pickers, const editor::UIInput& input,
                             const editor::Rect& area, const ToastFn& toast, const SyncIconsFn& sync_icons) {
    auto& blocks = data.blocks();
    if (!blocks.empty() && selected_idx_ >= blocks.size()) selected_idx_ = blocks.size() - 1;

    const float gap = 14.0f;
    const float list_w = std::clamp(area.w * 0.34f, 270.0f, 380.0f);
    const editor::Rect list_panel{area.x, area.y, list_w, area.h};
    const editor::Rect detail_panel{area.x + list_w + gap, area.y, area.w - list_w - gap, area.h};

    // ==================== LEFT BLOCK LIST ====================
    renderer.draw_rect(list_panel.x, list_panel.y, list_panel.w, list_panel.h, {0.068f, 0.088f, 0.128f, 0.96f});
    renderer.draw_rect_outline(list_panel.x, list_panel.y, list_panel.w, list_panel.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.92f});

    float lx = list_panel.x + 12.0f;
    float ly = list_panel.y + 12.0f;
    float lw = list_panel.w - 24.0f;

    renderer.draw_text(lx, ly, "BLOCOS (" + std::to_string(blocks.size()) + ")", {0.90f, 0.95f, 1.0f, 1.0f}, 0.82f);
    if (ui.button("Grade Visual", {lx + lw - 110.0f, ly - 3.0f, 110.0f, 24.0f}, false,
                  {0.20f, 0.48f, 0.80f, 0.96f}, 0.62f, "Abrir seletor visual com todos os blocos")) {
        const uint16_t cur_id = blocks.empty() ? 0 : blocks[selected_idx_].id;
        pickers.open_block_picker("Seletor Visual de Blocos", cur_id, false,
                                  [this, &data](bool has_val, uint16_t bid) {
                                      if (!has_val) return;
                                      for (size_t i = 0; i < data.blocks().size(); ++i) {
                                          if (data.blocks()[i].id == bid) {
                                              selected_idx_ = i;
                                              break;
                                          }
                                      }
                                  });
    }
    ly += 28.0f;

    {
        const float bw = (lw - 8.0f) / 3.0f;
        if (ui.button("+ Novo", {lx, ly, bw, 28.0f}, false, {0.16f, 0.58f, 0.36f, 0.96f}, 0.70f,
                      "Criar um novo bloco")) {
            StudioBlock nb;
            nb.id = data.next_free_block_id();
            nb.name = "custom_block_" + std::to_string(nb.id);
            nb.display_name = "Custom Block " + std::to_string(nb.id);
            nb.category = cat_filter_.empty() ? "building" : cat_filter_;
            nb.flags = {"solid"};
            nb.tex_side = "stone";
            nb.path_side = "assets/textures/blocks/stone.png";
            nb.drop_item_id = 1027;
            blocks.push_back(std::move(nb));
            selected_idx_ = blocks.size() - 1;
            data.dirty_blocks = true;
            if (sync_icons) sync_icons();
            toast("Bloco #" + std::to_string(blocks[selected_idx_].id) + " criado", {0.18f, 0.58f, 0.38f, 0.96f});
        }
        if (ui.button("Duplicar", {lx + bw + 4.0f, ly, bw, 28.0f}, false, {0.22f, 0.48f, 0.78f, 0.96f}, 0.68f,
                      "Duplicar bloco selecionado") && !blocks.empty()) {
            StudioBlock copy = blocks[selected_idx_];
            copy.id = data.next_free_block_id();
            copy.name += "_copy";
            copy.display_name += " (Copy)";
            blocks.push_back(std::move(copy));
            selected_idx_ = blocks.size() - 1;
            data.dirty_blocks = true;
            if (sync_icons) sync_icons();
            toast("Bloco duplicado (#" + std::to_string(blocks[selected_idx_].id) + ")", {0.22f, 0.50f, 0.78f, 0.96f});
        }
        if (ui.button("Excluir", {lx + (bw + 4.0f) * 2.0f, ly, bw, 28.0f}, false, {0.70f, 0.22f, 0.24f, 0.96f}, 0.68f,
                      "Excluir bloco selecionado") && !blocks.empty()) {
            const size_t del_idx = selected_idx_;
            const uint16_t del_id = blocks[del_idx].id;
            const std::string del_name = blocks[del_idx].display_name;
            if (del_id == 0) {
                toast("Bloco #0 (Air) nao deve ser excluido", {0.74f, 0.44f, 0.18f, 0.96f});
            } else {
                pickers.open_confirm("Excluir Bloco",
                                     "Deseja realmente excluir o bloco #" + std::to_string(del_id) + " (" + del_name + ")?",
                                     "Excluir", {0.76f, 0.22f, 0.22f, 0.98f},
                                     [this, &data, del_idx, del_name, toast, sync_icons]() {
                                         if (del_idx < data.blocks().size()) {
                                             data.blocks().erase(data.blocks().begin() + ptrdiff_t(del_idx));
                                             if (selected_idx_ >= data.blocks().size() && !data.blocks().empty()) {
                                                 selected_idx_ = data.blocks().size() - 1;
                                             }
                                             data.dirty_blocks = true;
                                             if (sync_icons) sync_icons();
                                             toast("Bloco '" + del_name + "' excluido", {0.72f, 0.34f, 0.22f, 0.96f});
                                         }
                                     });
            }
        }
        ly += 34.0f;
    }

    ui.text_field("blocks_search", "Buscar", search_, lx, ly, lw, "Pesquisar por ID ou nome do bloco", true);
    {
        const std::string cat_lbl = cat_filter_.empty() ? "Filtro: Todas categorias" : ("Filtro: " + cat_filter_);
        if (ui.button(cat_lbl, {lx, ly, lw, 26.0f}, !cat_filter_.empty(), {0.20f, 0.44f, 0.72f, 0.95f}, 0.66f,
                      "Filtrar blocos por categoria")) {
            if (!cat_filter_.empty()) {
                cat_filter_.clear();
            } else {
                pickers.open_category_picker("Filtrar Categoria de Blocos", true, cat_filter_,
                                             [this](const std::string& c) { cat_filter_ = c; });
            }
        }
        ly += 32.0f;
    }

    const editor::Rect list_view{lx, ly, lw, std::max(80.0f, list_panel.y + list_panel.h - ly - 12.0f)};
    if (list_view.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) {
        list_scroll_ -= input.scroll_y * 40.0f;
    }
    renderer.draw_rect(list_view.x, list_view.y, list_view.w, list_view.h, {0.045f, 0.060f, 0.090f, 0.92f});
    renderer.draw_rect_outline(list_view.x, list_view.y, list_view.w, list_view.h, 1.0f, {0.18f, 0.24f, 0.34f, 0.88f});

    ui.push_clip(list_view);
    const std::string q = lower_b(search_);
    float iy = list_view.y + 6.0f - list_scroll_;
    int visible_count = 0;
    for (size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks[i];
        if (!cat_filter_.empty() && b.category != cat_filter_) continue;
        if (!q.empty()) {
            if (std::to_string(b.id).find(q) == std::string::npos &&
                lower_b(b.name).find(q) == std::string::npos &&
                lower_b(b.display_name).find(q) == std::string::npos) {
                continue;
            }
        }
        editor::Rect row{list_view.x + 6.0f, iy, list_view.w - 22.0f, 44.0f};
        const bool sel = (i == selected_idx_);
        const bool hov = ui.is_hovered(row);
        if (ui.is_visible(row)) {
            renderer.draw_rect(row.x, row.y, row.w, row.h,
                               sel ? vox::Vec4(0.16f, 0.34f, 0.58f, 0.98f)
                                   : (hov ? vox::Vec4(0.13f, 0.18f, 0.26f, 0.96f)
                                          : vox::Vec4(0.08f, 0.11f, 0.16f, 0.92f)));
            renderer.draw_rect_outline(row.x, row.y, row.w, row.h, sel ? 1.5f : 1.0f,
                                       sel ? vox::Vec4(0.46f, 0.80f, 1.0f, 0.98f)
                                           : vox::Vec4(0.18f, 0.24f, 0.34f, 0.80f));
            if (b.id > 0) renderer.draw_block_icon(row.x + 6.0f, row.y + 6.0f, 32.0f, b.id);
            renderer.draw_text(row.x + 44.0f, row.y + 6.0f, b.display_name, {0.95f, 0.97f, 1.0f, 1.0f}, 0.70f);
            renderer.draw_text(row.x + 44.0f, row.y + 24.0f,
                               "#" + std::to_string(b.id) + "  |  " + b.category + "  |  " + b.name,
                               {0.62f, 0.74f, 0.88f, 1.0f}, 0.56f);
        }
        if (hov && input.lmb_clicked) {
            selected_idx_ = i;
        }
        iy += 48.0f;
        ++visible_count;
    }
    ui.pop_clip();
    ui.draw_scrollbar(list_view, float(visible_count) * 48.0f + 16.0f, list_scroll_);

    // ==================== RIGHT DETAIL & VISUAL PREVIEW ====================
    renderer.draw_rect(detail_panel.x, detail_panel.y, detail_panel.w, detail_panel.h, {0.068f, 0.088f, 0.128f, 0.96f});
    renderer.draw_rect_outline(detail_panel.x, detail_panel.y, detail_panel.w, detail_panel.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.92f});

    if (blocks.empty()) {
        renderer.draw_text(detail_panel.x + 24.0f, detail_panel.y + 24.0f, "Nenhum bloco cadastrado.", {0.7f, 0.75f, 0.82f, 1.0f}, 0.82f);
        return;
    }

    StudioBlock& cur = blocks[selected_idx_];

    // Visual preview header card
    const float hdr_h = 90.0f;
    renderer.draw_rect(detail_panel.x + 14.0f, detail_panel.y + 12.0f, detail_panel.w - 28.0f, hdr_h, {0.09f, 0.12f, 0.18f, 0.96f});
    renderer.draw_rect_outline(detail_panel.x + 14.0f, detail_panel.y + 12.0f, detail_panel.w - 28.0f, hdr_h, 1.0f, {0.26f, 0.38f, 0.56f, 0.92f});
    if (cur.id > 0) {
        renderer.draw_block_icon(detail_panel.x + 26.0f, detail_panel.y + 24.0f, 64.0f, cur.id);
    } else {
        renderer.draw_rect_outline(detail_panel.x + 26.0f, detail_panel.y + 24.0f, 64.0f, 64.0f, 1.0f, {0.4f, 0.48f, 0.6f, 0.7f});
    }
    renderer.draw_text(detail_panel.x + 104.0f, detail_panel.y + 22.0f,
                       cur.display_name + "  [#" + std::to_string(cur.id) + "]",
                       {0.96f, 0.98f, 1.0f, 1.0f}, 0.94f);
    renderer.draw_text(detail_panel.x + 104.0f, detail_panel.y + 48.0f,
                       "ID interno: " + cur.name + "   |   Categoria: " + cur.category,
                       {0.66f, 0.80f, 0.94f, 1.0f}, 0.70f);
    renderer.draw_text(detail_panel.x + 104.0f, detail_panel.y + 68.0f,
                       "Textura Lado: " + (cur.tex_side.empty() ? "(nenhuma)" : cur.tex_side) +
                           "  |  Topo: " + (cur.tex_top.empty() ? "(mesma)" : cur.tex_top),
                       {0.58f, 0.72f, 0.86f, 1.0f}, 0.64f);

    // Tint swatch
    renderer.draw_rect(detail_panel.x + detail_panel.w - 62.0f, detail_panel.y + 26.0f, 34.0f, 34.0f,
                       {cur.tint[0], cur.tint[1], cur.tint[2], cur.tint[3]});
    renderer.draw_rect_outline(detail_panel.x + detail_panel.w - 62.0f, detail_panel.y + 26.0f, 34.0f, 34.0f, 1.5f,
                               {0.82f, 0.90f, 1.0f, 0.92f});

    const editor::Rect dview{detail_panel.x + 14.0f, detail_panel.y + 114.0f, detail_panel.w - 28.0f, detail_panel.h - 128.0f};
    if (dview.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) {
        detail_scroll_ -= input.scroll_y * 42.0f;
    }

    ui.push_clip(dview);
    const float dx = dview.x + 8.0f;
    const float dw = dview.w - 26.0f;
    float dy = dview.y + 6.0f - detail_scroll_;
    const float dy0 = dy;
    bool mod = false;
    bool visual_mod = false;

    ui.section_header("IDENTIFICACAO & CATEGORIA", dx, dy, dw);
    {
        int32_t bid = cur.id;
        if (ui.int_field("blk_id", "ID do Bloco", bid, 1, 0, 1023, {dx, dy, dw, 28.0f}, "ID unico do bloco (0..1023)")) {
            cur.id = static_cast<uint16_t>(bid);
            mod = true;
            visual_mod = true;
        }
        dy += 34.0f;
    }
    mod |= ui.text_field("blk_name", "Nome Interno", cur.name, dx, dy, dw);
    mod |= ui.text_field("blk_disp", "Nome Exibicao", cur.display_name, dx, dy, dw, "", true);

    {
        renderer.draw_text(dx, dy + 6.0f, "Categoria", {0.82f, 0.88f, 0.96f, 1.0f}, 0.72f);
        const float bw = std::max(180.0f, dw * 0.56f);
        if (ui.button(cur.category + "  (Escolher / Nova)", {dx + dw - bw, dy, bw, 28.0f}, false,
                      {0.20f, 0.48f, 0.80f, 0.96f}, 0.70f,
                      "Selecionar categoria existente ou criar nova")) {
            pickers.open_category_picker("Categoria do Bloco", true, cur.category,
                                         [&cur, &data, toast](const std::string& chosen) {
                                             cur.category = chosen;
                                             data.dirty_blocks = true;
                                             toast("Categoria alterada para '" + chosen + "'", {0.20f, 0.52f, 0.82f, 0.96f});
                                         });
        }
        dy += 34.0f;
    }

    ui.section_header("TEXTURAS DAS FACES & COR (TINT)", dx, dy, dw);
    auto face_picker_row = [&](const char* label, std::string& tex_name, std::string& tex_path) {
        renderer.draw_text(dx, dy + 6.0f, label, {0.82f, 0.88f, 0.96f, 1.0f}, 0.72f);
        const float bw = std::max(180.0f, dw * 0.56f);
        std::string lbl = !tex_path.empty() ? tex_path : (!tex_name.empty() ? tex_name : "(Nenhuma) — Escolher");
        if (ui.button(lbl, {dx + dw - bw, dy, bw, 28.0f}, false, {0.20f, 0.40f, 0.64f, 0.96f}, 0.64f,
                      "Selecionar PNG em assets/textures/blocks")) {
            pickers.open_texture_picker(std::string("Textura: ") + label, true, tex_path,
                                        [&tex_name, &tex_path, &data, sync_icons](const std::string& p) {
                                            tex_path = p;
                                            tex_name = stem_of(p);
                                            data.dirty_blocks = true;
                                            if (sync_icons) sync_icons();
                                        });
        }
        dy += 32.0f;
    };
    face_picker_row("Textura Topo", cur.tex_top, cur.path_top);
    face_picker_row("Textura Lado", cur.tex_side, cur.path_side);
    face_picker_row("Textura Base", cur.tex_bottom, cur.path_bottom);

    visual_mod |= ui.slider_float("blk_tr", "Tint Red", cur.tint[0], 0.0f, 1.5f, 0.02f, 2, dx, dy, dw);
    visual_mod |= ui.slider_float("blk_tg", "Tint Green", cur.tint[1], 0.0f, 1.5f, 0.02f, 2, dx, dy, dw);
    visual_mod |= ui.slider_float("blk_tb", "Tint Blue", cur.tint[2], 0.0f, 1.5f, 0.02f, 2, dx, dy, dw);
    visual_mod |= ui.slider_float("blk_ta", "Tint Alpha", cur.tint[3], 0.0f, 1.0f, 0.02f, 2, dx, dy, dw);
    mod |= visual_mod;

    ui.section_header("FLAGS DE COMPORTAMENTO", dx, dy, dw);
    static const char* ALL_FLAGS[] = {"solid", "transparent", "cutout", "crossed", "emissive", "ocean"};
    for (const char* fl : ALL_FLAGS) {
        bool v = cur.has_flag(fl);
        if (ui.toggle(std::string("Flag: ") + fl, v, dx, dy, dw)) {
            cur.set_flag(fl, v);
            mod = true;
            if (std::string(fl) == "crossed") visual_mod = true;
        }
    }

    ui.section_header("QUEBRA, DROPS & SONS", dx, dy, dw);
    mod |= ui.slider_float("blk_dur", "Durability (Hardness)", cur.durability, 0.0f, 100.0f, 0.25f, 2, dx, dy, dw);
    mod |= ui.toggle("Drops When Hand Broken", cur.drops_when_hand_broken, dx, dy, dw);

    {
        renderer.draw_text(dx, dy + 6.0f, "Drop Item ID", {0.82f, 0.88f, 0.96f, 1.0f}, 0.72f);
        const float bw = std::max(180.0f, dw * 0.56f);
        const auto* di = data.find_item(cur.drop_item_id);
        std::string dlbl = cur.drop_item_id == 0
                               ? "Nenhum (0)"
                               : ("#" + std::to_string(cur.drop_item_id) + " " + (di ? di->display_name : ""));
        const editor::Rect dbtn{dx + dw - bw, dy, bw, 30.0f};
        if (ui.button("      " + dlbl, dbtn, cur.drop_item_id != 0, {0.18f, 0.46f, 0.74f, 0.96f}, 0.68f,
                      "Selecionar visualmente o item dropado ao quebrar")) {
            pickers.open_item_picker("Selecionar Drop Item", cur.drop_item_id, true,
                                     [&cur, &data](bool has_val, uint16_t iid) {
                                         cur.drop_item_id = has_val ? iid : 0;
                                         data.dirty_blocks = true;
                                     });
        }
        if (cur.drop_item_id > 0) renderer.draw_block_icon(dbtn.x + 6.0f, dbtn.y + 4.0f, 22.0f, cur.drop_item_id);
        dy += 36.0f;
    }

    mod |= ui.slider_float("blk_dchance", "Drop Chance", cur.drop_chance, 0.0f, 1.0f, 0.05f, 2, dx, dy, dw);
    mod |= ui.slider_int("blk_dmin", "Drop Min Count", cur.drop_min_count, 0, 16, dx, dy, dw);
    mod |= ui.slider_int("blk_dmax", "Drop Max Count", cur.drop_max_count, 0, 16, dx, dy, dw);
    if (cur.drop_max_count < cur.drop_min_count) cur.drop_max_count = cur.drop_min_count;
    mod |= ui.text_field("blk_bsnd", "Break Sound", cur.break_sound, dx, dy, dw);
    mod |= ui.text_field("blk_ssnd", "Step Sound", cur.step_sound, dx, dy, dw);

    if (mod) data.dirty_blocks = true;
    if (visual_mod && ui.slider_just_released() && sync_icons) {
        sync_icons();
    }

    const float total_h = (dy - dy0) + 24.0f;
    ui.pop_clip();
    ui.draw_scrollbar(dview, total_h, detail_scroll_);
}

} // namespace studio
