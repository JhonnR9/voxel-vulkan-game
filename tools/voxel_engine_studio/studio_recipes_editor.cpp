#include "studio_recipes_editor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <unordered_map>

namespace studio {

namespace {

std::string lower_str(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

StudioRecipeCell* find_cell_mut(StudioRecipe& r, int x, int y) {
    for (auto& c : r.ingredients) {
        if (c.x == x && c.y == y) return &c;
    }
    return nullptr;
}

const StudioRecipeCell* find_cell(const StudioRecipe& r, int x, int y) {
    for (const auto& c : r.ingredients) {
        if (c.x == x && c.y == y) return &c;
    }
    return nullptr;
}

void remove_cell(StudioRecipe& r, int x, int y) {
    r.ingredients.erase(
        std::remove_if(r.ingredients.begin(), r.ingredients.end(),
                       [x, y](const StudioRecipeCell& c) { return c.x == x && c.y == y; }),
        r.ingredients.end());
}

void set_cell(StudioRecipe& r, int x, int y, uint16_t item_id, int count) {
    if (auto* c = find_cell_mut(r, x, y)) {
        c->item_id = item_id;
        c->count = std::max(1, count);
    } else {
        r.ingredients.push_back({x, y, item_id, std::max(1, count)});
    }
    if (x > 1 || y > 1) r.requires_crafting_table = true;
}

} // namespace

void RecipesEditorPanel::draw(vox::Renderer& renderer, editor::ImmediateUI& ui, StudioDataStore& data,
                              StudioPickers& pickers, const editor::UIInput& input,
                              const editor::Rect& area, const ToastFn& toast) {
    auto& recipes = data.recipes();
    if (!recipes.empty() && selected_idx_ >= recipes.size()) selected_idx_ = recipes.size() - 1;

    const float gap = 14.0f;
    const float list_w = std::clamp(area.w * 0.34f, 270.0f, 380.0f);
    const editor::Rect list_panel{area.x, area.y, list_w, area.h};
    const editor::Rect detail_panel{area.x + list_w + gap, area.y, area.w - list_w - gap, area.h};

    // ==================== LEFT RECIPE LIST ====================
    renderer.draw_rect(list_panel.x, list_panel.y, list_panel.w, list_panel.h, {0.068f, 0.088f, 0.128f, 0.96f});
    renderer.draw_rect_outline(list_panel.x, list_panel.y, list_panel.w, list_panel.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.92f});

    float lx = list_panel.x + 12.0f;
    float ly = list_panel.y + 12.0f;
    float lw = list_panel.w - 24.0f;

    renderer.draw_text(lx, ly, "RECEITAS (" + std::to_string(recipes.size()) + ")", {0.90f, 0.95f, 1.0f, 1.0f}, 0.82f);
    ly += 28.0f;

    {
        const float bw = (lw - 8.0f) / 3.0f;
        if (ui.button("+ Nova", {lx, ly, bw, 28.0f}, false, {0.16f, 0.58f, 0.36f, 0.96f}, 0.70f,
                      "Criar uma nova receita")) {
            StudioRecipe nr;
            nr.output_item_id = data.items().empty() ? 256 : data.items().front().id;
            nr.output_count = 1;
            nr.ingredients.push_back({0, 0, nr.output_item_id, 1});
            recipes.push_back(std::move(nr));
            selected_idx_ = recipes.size() - 1;
            data.dirty_recipes = true;
            toast("Nova receita criada (#" + std::to_string(selected_idx_ + 1) + ")", {0.18f, 0.58f, 0.38f, 0.96f});
        }
        if (ui.button("Duplicar", {lx + bw + 4.0f, ly, bw, 28.0f}, false, {0.22f, 0.48f, 0.78f, 0.96f}, 0.68f,
                      "Duplicar receita selecionada") && !recipes.empty()) {
            StudioRecipe copy = recipes[selected_idx_];
            recipes.push_back(std::move(copy));
            selected_idx_ = recipes.size() - 1;
            data.dirty_recipes = true;
            toast("Receita duplicada", {0.22f, 0.50f, 0.78f, 0.96f});
        }
        if (ui.button("Excluir", {lx + (bw + 4.0f) * 2.0f, ly, bw, 28.0f}, false, {0.70f, 0.22f, 0.24f, 0.96f}, 0.68f,
                      "Excluir receita selecionada") && !recipes.empty()) {
            const size_t del_idx = selected_idx_;
            const auto* out_it = data.find_item(recipes[del_idx].output_item_id);
            const std::string oname = out_it ? out_it->display_name : ("#" + std::to_string(recipes[del_idx].output_item_id));
            pickers.open_confirm("Excluir Receita",
                                 "Deseja excluir a receita #" + std::to_string(del_idx + 1) + " (" + oname + ")?",
                                 "Excluir", {0.76f, 0.22f, 0.22f, 0.98f},
                                 [this, &data, del_idx, oname, toast]() {
                                     if (del_idx < data.recipes().size()) {
                                         data.recipes().erase(data.recipes().begin() + ptrdiff_t(del_idx));
                                         if (selected_idx_ >= data.recipes().size() && !data.recipes().empty()) {
                                             selected_idx_ = data.recipes().size() - 1;
                                         }
                                         data.dirty_recipes = true;
                                         toast("Receita de '" + oname + "' excluida", {0.72f, 0.34f, 0.22f, 0.96f});
                                     }
                                 });
        }
        ly += 34.0f;
    }

    ui.text_field("recipes_search", "Buscar", search_, lx, ly, lw, "Pesquisar por nome ou ID do item resultante", true);

    // Station filter tabs
    {
        const float fw = (lw - 8.0f) / 3.0f;
        if (ui.button("Todas", {lx, ly, fw, 24.0f}, station_filter_ == 0, {0.20f, 0.52f, 0.84f, 0.96f}, 0.64f)) station_filter_ = 0;
        if (ui.button("2x2 Bolso", {lx + fw + 4.0f, ly, fw, 24.0f}, station_filter_ == 1, {0.18f, 0.54f, 0.44f, 0.96f}, 0.62f)) station_filter_ = 1;
        if (ui.button("3x3 Bancada", {lx + (fw + 4.0f) * 2.0f, ly, fw, 24.0f}, station_filter_ == 2, {0.46f, 0.36f, 0.80f, 0.96f}, 0.62f)) station_filter_ = 2;
        ly += 30.0f;
    }

    const editor::Rect list_view{lx, ly, lw, std::max(80.0f, list_panel.y + list_panel.h - ly - 12.0f)};
    if (list_view.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) {
        list_scroll_ -= input.scroll_y * 40.0f;
    }
    renderer.draw_rect(list_view.x, list_view.y, list_view.w, list_view.h, {0.045f, 0.060f, 0.090f, 0.92f});
    renderer.draw_rect_outline(list_view.x, list_view.y, list_view.w, list_view.h, 1.0f, {0.18f, 0.24f, 0.34f, 0.88f});

    ui.push_clip(list_view);
    const std::string q = lower_str(search_);
    float iy = list_view.y + 6.0f - list_scroll_;
    int visible_count = 0;
    for (size_t i = 0; i < recipes.size(); ++i) {
        const auto& r = recipes[i];
        if (station_filter_ == 1 && r.requires_crafting_table) continue;
        if (station_filter_ == 2 && !r.requires_crafting_table) continue;
        const auto* out_it = data.find_item(r.output_item_id);
        const std::string dname = out_it ? out_it->display_name : ("Item #" + std::to_string(r.output_item_id));
        const std::string iname = out_it ? out_it->name : "";
        if (!q.empty()) {
            if (std::to_string(r.output_item_id).find(q) == std::string::npos &&
                lower_str(dname).find(q) == std::string::npos &&
                lower_str(iname).find(q) == std::string::npos) {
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
            renderer.draw_block_icon(row.x + 6.0f, row.y + 6.0f, 32.0f, r.output_item_id);
            renderer.draw_text(row.x + 44.0f, row.y + 6.0f,
                               dname + " x" + std::to_string(r.output_count),
                               {0.95f, 0.97f, 1.0f, 1.0f}, 0.70f);
            renderer.draw_text(row.x + 44.0f, row.y + 24.0f,
                               std::string(r.requires_crafting_table ? "Bancada 3x3" : "Bolso 2x2") +
                                   "  |  " + std::to_string(r.ingredients.size()) + " celulas",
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

    // ==================== RIGHT CRAFTING GRID & PREVIEW ====================
    renderer.draw_rect(detail_panel.x, detail_panel.y, detail_panel.w, detail_panel.h, {0.068f, 0.088f, 0.128f, 0.96f});
    renderer.draw_rect_outline(detail_panel.x, detail_panel.y, detail_panel.w, detail_panel.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.92f});

    if (recipes.empty()) {
        renderer.draw_text(detail_panel.x + 24.0f, detail_panel.y + 24.0f, "Nenhuma receita cadastrada.", {0.7f, 0.75f, 0.82f, 1.0f}, 0.82f);
        return;
    }

    StudioRecipe& cur = recipes[selected_idx_];
    const editor::Rect dview{detail_panel.x + 14.0f, detail_panel.y + 14.0f, detail_panel.w - 28.0f, detail_panel.h - 28.0f};
    if (dview.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) {
        detail_scroll_ -= input.scroll_y * 40.0f;
    }

    ui.push_clip(dview);
    const float dx = dview.x + 8.0f;
    const float dw = dview.w - 26.0f;
    float dy = dview.y + 6.0f - detail_scroll_;
    const float dy0 = dy;

    const auto* out_item = data.find_item(cur.output_item_id);
    const std::string out_name = out_item ? out_item->display_name : ("Item #" + std::to_string(cur.output_item_id));
    renderer.draw_text(dx, dy, "BANCADA DE CRIACAO 3x3 — RECEITA #" + std::to_string(selected_idx_ + 1),
                       {0.92f, 0.96f, 1.0f, 1.0f}, 0.86f);
    dy += 28.0f;
    renderer.draw_text(dx, dy, "Clique em qualquer celula da grade para escolher/substituir o item. Botao Limpar remove da celula.",
                       {0.62f, 0.72f, 0.84f, 1.0f}, 0.64f);
    dy += 26.0f;

    // Interactive 3x3 Crafting Grid + Arrow + Output Slot Card
    const float cell_sz = 82.0f;
    const float cell_gap = 8.0f;
    const float grid_w = cell_sz * 3.0f + cell_gap * 2.0f;
    const float card_h = cell_sz * 3.0f + cell_gap * 2.0f + 36.0f;
    renderer.draw_rect(dx, dy, dw, card_h, {0.048f, 0.064f, 0.098f, 0.95f});
    renderer.draw_rect_outline(dx, dy, dw, card_h, 1.0f, {0.22f, 0.30f, 0.44f, 0.92f});

    const float gx0 = dx + 22.0f;
    const float gy0 = dy + 18.0f;

    for (int cy = 0; cy < 3; ++cy) {
        for (int cx = 0; cx < 3; ++cx) {
            const float rx = gx0 + float(cx) * (cell_sz + cell_gap);
            const float ry = gy0 + float(cy) * (cell_sz + cell_gap);
            const editor::Rect cr{rx, ry, cell_sz, cell_sz};
            const bool is_sel = (selected_cell_x_ == cx && selected_cell_y_ == cy);
            const bool hov = ui.is_hovered(cr);
            const StudioRecipeCell* cell = find_cell(cur, cx, cy);

            vox::Vec4 bg = is_sel ? vox::Vec4(0.14f, 0.24f, 0.40f, 0.98f)
                                  : (hov ? vox::Vec4(0.12f, 0.17f, 0.26f, 0.96f)
                                         : vox::Vec4(0.08f, 0.11f, 0.16f, 0.96f));
            vox::Vec4 brd = is_sel ? vox::Vec4(0.46f, 0.82f, 1.0f, 1.0f)
                                   : (hov ? vox::Vec4(0.38f, 0.60f, 0.88f, 0.96f)
                                          : vox::Vec4(0.24f, 0.32f, 0.44f, 0.90f));
            renderer.draw_rect(cr.x, cr.y, cr.w, cr.h, bg);
            renderer.draw_rect_outline(cr.x, cr.y, cr.w, cr.h, is_sel ? 2.0f : 1.0f, brd);

            if (cell && cell->item_id != 0) {
                renderer.draw_block_icon(rx + (cell_sz - 46.0f) * 0.5f, ry + 8.0f, 46.0f, cell->item_id);
                const auto* ci = data.find_item(cell->item_id);
                std::string nm = ci ? ci->display_name : ("#" + std::to_string(cell->item_id));
                if (nm.size() > 11) nm = nm.substr(0, 10) + "..";
                renderer.draw_text(rx + 6.0f, ry + 58.0f, nm, {0.90f, 0.95f, 1.0f, 1.0f}, 0.54f);
                if (cell->count > 1) {
                    renderer.draw_text(rx + cell_sz - 24.0f, ry + 6.0f, "x" + std::to_string(cell->count),
                                       {1.0f, 0.88f, 0.44f, 1.0f}, 0.64f);
                }
            } else {
                renderer.draw_text(rx + 26.0f, ry + 32.0f, "+", {0.36f, 0.46f, 0.60f, 0.85f}, 0.92f);
            }

            if (hov && input.lmb_clicked) {
                selected_cell_x_ = cx;
                selected_cell_y_ = cy;
                const uint16_t cur_cid = cell ? cell->item_id : 0;
                const int cur_cnt = cell ? cell->count : 1;
                pickers.open_item_picker("Selecionar Item para Celula (" + std::to_string(cx) + ", " + std::to_string(cy) + ")",
                                         cur_cid, true,
                                         [&cur, &data, cx, cy, cur_cnt, toast](bool has_val, uint16_t chosen_id) {
                                             if (!has_val) {
                                                 remove_cell(cur, cx, cy);
                                                 toast("Celula (" + std::to_string(cx) + "," + std::to_string(cy) + ") limpa",
                                                       {0.58f, 0.42f, 0.22f, 0.96f});
                                             } else {
                                                 set_cell(cur, cx, cy, chosen_id, cur_cnt);
                                                 toast("Item #" + std::to_string(chosen_id) + " definido na grade",
                                                       {0.20f, 0.56f, 0.38f, 0.96f});
                                             }
                                             data.dirty_recipes = true;
                                         });
            }
        }
    }

    // Arrow & Result Slot
    const float arrow_x = gx0 + grid_w + 22.0f;
    const float arrow_y = gy0 + cell_sz + cell_gap + 28.0f;
    renderer.draw_text(arrow_x, arrow_y, "==>", {0.58f, 0.84f, 1.0f, 1.0f}, 1.05f);

    const float out_x = arrow_x + 56.0f;
    const float out_y = gy0 + cell_sz * 0.5f + 16.0f;
    const float out_sz = 104.0f;
    const editor::Rect out_rect{out_x, out_y, out_sz, out_sz};
    const bool out_hov = ui.is_hovered(out_rect);
    renderer.draw_rect(out_rect.x, out_rect.y, out_rect.w, out_rect.h,
                       out_hov ? vox::Vec4(0.16f, 0.28f, 0.44f, 0.98f) : vox::Vec4(0.10f, 0.16f, 0.24f, 0.96f));
    renderer.draw_rect_outline(out_rect.x, out_rect.y, out_rect.w, out_rect.h, 2.0f,
                               out_hov ? vox::Vec4(0.56f, 0.88f, 1.0f, 1.0f) : vox::Vec4(0.32f, 0.58f, 0.88f, 0.96f));
    renderer.draw_block_icon(out_x + (out_sz - 60.0f) * 0.5f, out_y + 10.0f, 60.0f, cur.output_item_id);
    std::string out_short = out_name;
    if (out_short.size() > 14) out_short = out_short.substr(0, 13) + "..";
    renderer.draw_text(out_x + 8.0f, out_y + 76.0f, out_short, {0.95f, 0.98f, 1.0f, 1.0f}, 0.60f);
    renderer.draw_text(out_x + out_sz - 28.0f, out_y + 8.0f, "x" + std::to_string(cur.output_count),
                       {0.48f, 0.96f, 0.68f, 1.0f}, 0.78f);

    if (out_hov && input.lmb_clicked) {
        pickers.open_item_picker("Selecionar Item Resultante da Receita", cur.output_item_id, false,
                                 [&cur, &data, toast](bool has_val, uint16_t chosen_id) {
                                     if (has_val) {
                                         cur.output_item_id = chosen_id;
                                         data.dirty_recipes = true;
                                         toast("Resultado alterado para #" + std::to_string(chosen_id), {0.20f, 0.54f, 0.84f, 0.96f});
                                     }
                                 });
    }

    // Output count & station controls right of output slot or below
    const float ctrl_x = out_x;
    const float ctrl_y = out_y + out_sz + 10.0f;
    if (ui.int_field("rec_out_cnt", "Qtd", cur.output_count, 1, 1, 64, {ctrl_x, ctrl_y, 130.0f, 26.0f},
                     "Quantidade produzida pela receita")) {
        data.dirty_recipes = true;
    }

    dy += card_h + 14.0f;

    // Cell actions & recipe settings
    ui.section_header("CONTROLES DA GRADE & ESTACAO", dx, dy, dw);
    {
        auto* sel_cell = find_cell_mut(cur, selected_cell_x_, selected_cell_y_);
        const float bw = (dw - 12.0f) / 3.0f;
        if (ui.button("Limpar Celula (" + std::to_string(selected_cell_x_) + "," + std::to_string(selected_cell_y_) + ")",
                      {dx, dy, bw, 28.0f}, false, {0.64f, 0.36f, 0.18f, 0.96f}, 0.64f) && sel_cell) {
            remove_cell(cur, selected_cell_x_, selected_cell_y_);
            data.dirty_recipes = true;
        }
        if (ui.button("Limpar Grade Toda", {dx + bw + 6.0f, dy, bw, 28.0f}, false,
                      {0.68f, 0.22f, 0.24f, 0.96f}, 0.64f) && !cur.ingredients.empty()) {
            cur.ingredients.clear();
            data.dirty_recipes = true;
        }
        if (sel_cell) {
            if (ui.int_field("rec_cell_cnt", "Qtd Celula", sel_cell->count, 1, 1, 64,
                             {dx + (bw + 6.0f) * 2.0f, dy, bw, 28.0f}, "Quantidade na celula selecionada")) {
                data.dirty_recipes = true;
            }
        }
        dy += 34.0f;
    }

    if (ui.toggle("Requer Bancada de Trabalho (3x3)", cur.requires_crafting_table, dx, dy, dw,
                  "Se desligado, a receita tambem pode ser feita no inventario 2x2")) {
        data.dirty_recipes = true;
    }

    // Visual Recipe Preview Card before saving
    dy += 8.0f;
    ui.section_header("PREVIA VISUAL DA RECEITA", dx, dy, dw);

    std::unordered_map<uint16_t, int> totals;
    for (const auto& c : cur.ingredients) totals[c.item_id] += c.count;

    const float prev_h = 84.0f + float(std::max<size_t>(1, totals.size())) * 28.0f;
    renderer.draw_rect(dx, dy, dw, prev_h, {0.052f, 0.072f, 0.108f, 0.96f});
    renderer.draw_rect_outline(dx, dy, dw, prev_h, 1.0f, {0.24f, 0.42f, 0.66f, 0.92f});

    float py = dy + 10.0f;
    renderer.draw_text(dx + 12.0f, py,
                       "Resultado: " + out_name + " (x" + std::to_string(cur.output_count) + ")   |   Estacao: " +
                           (cur.requires_crafting_table ? "Bancada 3x3" : "Inventario 2x2 ou Bancada"),
                       {0.68f, 0.94f, 0.78f, 1.0f}, 0.72f);
    py += 26.0f;
    renderer.draw_text(dx + 12.0f, py, "Ingredientes necessarios:", {0.78f, 0.86f, 0.95f, 1.0f}, 0.68f);
    py += 22.0f;

    if (totals.empty()) {
        renderer.draw_text(dx + 18.0f, py, "[Aviso] Adicione pelo menos 1 ingrediente na grade acima.",
                           {0.98f, 0.62f, 0.36f, 1.0f}, 0.68f);
    } else {
        for (const auto& [iid, cnt] : totals) {
            const auto* ii = data.find_item(iid);
            renderer.draw_block_icon(dx + 16.0f, py - 2.0f, 22.0f, iid);
            renderer.draw_text(dx + 44.0f, py + 2.0f,
                               (ii ? ii->display_name : ("#" + std::to_string(iid))) + "  [#" + std::to_string(iid) + "]  x" + std::to_string(cnt),
                               {0.92f, 0.95f, 1.0f, 1.0f}, 0.66f);
            py += 26.0f;
        }
    }

    dy += prev_h + 12.0f;
    const float total_h = (dy - dy0) + 18.0f;
    ui.pop_clip();
    ui.draw_scrollbar(dview, total_h, detail_scroll_);
}

} // namespace studio
