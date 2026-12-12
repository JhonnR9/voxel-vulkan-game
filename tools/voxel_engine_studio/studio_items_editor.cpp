#include "studio_items_editor.h"
#include "game/items.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <vector>

namespace studio {

namespace {

std::string lower_s(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

int find_option_idx(const std::vector<std::string>& opts, const std::string& val) {
    for (size_t i = 0; i < opts.size(); ++i) if (opts[i] == val) return int(i);
    return 0;
}

} // namespace

void ItemsEditorPanel::draw(vox::Renderer& renderer, editor::ImmediateUI& ui, StudioDataStore& data,
                            StudioPickers& pickers, const editor::UIInput& input,
                            const editor::Rect& area, const ToastFn& toast) {
    auto& items = data.items();
    if (!items.empty() && selected_idx_ >= items.size()) selected_idx_ = items.size() - 1;

    const float gap = 14.0f;
    const float list_w = std::clamp(area.w * 0.34f, 270.0f, 380.0f);
    const editor::Rect list_panel{area.x, area.y, list_w, area.h};
    const editor::Rect detail_panel{area.x + list_w + gap, area.y, area.w - list_w - gap, area.h};

    // ==================== LEFT LIST PANEL ====================
    renderer.draw_rect(list_panel.x, list_panel.y, list_panel.w, list_panel.h, {0.068f, 0.088f, 0.128f, 0.96f});
    renderer.draw_rect_outline(list_panel.x, list_panel.y, list_panel.w, list_panel.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.92f});

    float lx = list_panel.x + 12.0f;
    float ly = list_panel.y + 12.0f;
    float lw = list_panel.w - 24.0f;

    renderer.draw_text(lx, ly, "ITENS (" + std::to_string(items.size()) + ")", {0.90f, 0.95f, 1.0f, 1.0f}, 0.82f);
    ly += 28.0f;

    // CRUD toolbar
    {
        const float bw = (lw - 8.0f) / 3.0f;
        if (ui.button("+ Novo", {lx, ly, bw, 28.0f}, false, {0.16f, 0.58f, 0.36f, 0.96f}, 0.70f,
                      "Criar um novo item")) {
            StudioItem ni;
            ni.id = data.next_free_item_id();
            ni.name = "custom_item_" + std::to_string(ni.id);
            ni.display_name = "Custom Item " + std::to_string(ni.id);
            ni.type = cat_filter_.empty() ? "material" : cat_filter_;
            if (ni.type == "food") {
                ni.food_points = 4;
                ni.saturation_restore = 2.4f;
            } else if (ni.type == "tool" || ni.type == "weapon" || ni.type == "armor") {
                ni.max_stack = 1;
                ni.max_durability = 60;
            }
            items.push_back(ni);
            selected_idx_ = items.size() - 1;
            data.dirty_items = true;
            toast("Item #" + std::to_string(ni.id) + " criado", {0.18f, 0.58f, 0.38f, 0.96f});
        }
        if (ui.button("Duplicar", {lx + bw + 4.0f, ly, bw, 28.0f}, false, {0.22f, 0.48f, 0.78f, 0.96f}, 0.68f,
                      "Duplicar item selecionado") && !items.empty()) {
            StudioItem copy = items[selected_idx_];
            copy.id = data.next_free_item_id();
            copy.name += "_copy";
            copy.display_name += " (Copy)";
            items.push_back(std::move(copy));
            selected_idx_ = items.size() - 1;
            data.dirty_items = true;
            toast("Item duplicado (#" + std::to_string(items[selected_idx_].id) + ")", {0.22f, 0.50f, 0.78f, 0.96f});
        }
        if (ui.button("Excluir", {lx + (bw + 4.0f) * 2.0f, ly, bw, 28.0f}, false, {0.70f, 0.22f, 0.24f, 0.96f}, 0.68f,
                      "Excluir item selecionado") && !items.empty()) {
            const size_t del_idx = selected_idx_;
            const std::string del_name = items[del_idx].display_name;
            const uint16_t del_id = items[del_idx].id;
            pickers.open_confirm("Excluir Item",
                                 "Deseja realmente excluir o item #" + std::to_string(del_id) + " (" + del_name + ")?\n"
                                 "Receitas que usam este item serao sinalizadas na validacao.",
                                 "Excluir", {0.76f, 0.22f, 0.22f, 0.98f},
                                 [this, &data, del_idx, del_name, toast]() {
                                     if (del_idx < data.items().size()) {
                                         data.items().erase(data.items().begin() + ptrdiff_t(del_idx));
                                         if (selected_idx_ >= data.items().size() && !data.items().empty()) {
                                             selected_idx_ = data.items().size() - 1;
                                         }
                                         data.dirty_items = true;
                                         toast("Item '" + del_name + "' excluido", {0.72f, 0.34f, 0.22f, 0.96f});
                                     }
                                 });
        }
        ly += 34.0f;
    }

    // Search field & category filter button
    ui.text_field("items_search", "Buscar", search_, lx, ly, lw, "Pesquisar por ID ou nome do item", true);
    {
        const std::string cat_lbl = cat_filter_.empty() ? "Filtro: Todas categorias" : ("Filtro: " + cat_filter_);
        if (ui.button(cat_lbl, {lx, ly, lw, 26.0f}, !cat_filter_.empty(), {0.20f, 0.44f, 0.72f, 0.95f}, 0.66f,
                      "Filtrar lista por categoria (clique para escolher ou limpar)")) {
            if (!cat_filter_.empty()) {
                cat_filter_.clear();
            } else {
                pickers.open_category_picker("Filtrar Categoria de Itens", false, cat_filter_,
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
    const std::string q = lower_s(search_);
    float iy = list_view.y + 6.0f - list_scroll_;
    int visible_count = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& it = items[i];
        if (!cat_filter_.empty() && it.type != cat_filter_) continue;
        if (!q.empty()) {
            if (std::to_string(it.id).find(q) == std::string::npos &&
                lower_s(it.name).find(q) == std::string::npos &&
                lower_s(it.display_name).find(q) == std::string::npos) {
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
            renderer.draw_block_icon(row.x + 6.0f, row.y + 6.0f, 32.0f, it.id);
            renderer.draw_text(row.x + 44.0f, row.y + 6.0f, it.display_name, {0.95f, 0.97f, 1.0f, 1.0f}, 0.70f);
            renderer.draw_text(row.x + 44.0f, row.y + 24.0f,
                               "#" + std::to_string(it.id) + "  |  " + it.type +
                                   (it.has_block_id ? ("  |  blk:" + std::to_string(it.block_id)) : ""),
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

    // ==================== RIGHT DETAIL PANEL ====================
    renderer.draw_rect(detail_panel.x, detail_panel.y, detail_panel.w, detail_panel.h, {0.068f, 0.088f, 0.128f, 0.96f});
    renderer.draw_rect_outline(detail_panel.x, detail_panel.y, detail_panel.w, detail_panel.h, 1.0f, {0.20f, 0.28f, 0.40f, 0.92f});

    if (items.empty()) {
        renderer.draw_text(detail_panel.x + 24.0f, detail_panel.y + 24.0f, "Nenhum item cadastrado.", {0.7f, 0.75f, 0.82f, 1.0f}, 0.82f);
        return;
    }

    StudioItem& cur = items[selected_idx_];

    // Summary header card
    const float hdr_h = 84.0f;
    renderer.draw_rect(detail_panel.x + 14.0f, detail_panel.y + 12.0f, detail_panel.w - 28.0f, hdr_h, {0.09f, 0.12f, 0.18f, 0.96f});
    renderer.draw_rect_outline(detail_panel.x + 14.0f, detail_panel.y + 12.0f, detail_panel.w - 28.0f, hdr_h, 1.0f, {0.26f, 0.38f, 0.56f, 0.92f});
    renderer.draw_block_icon(detail_panel.x + 26.0f, detail_panel.y + 22.0f, 62.0f, cur.id);
    renderer.draw_text(detail_panel.x + 102.0f, detail_panel.y + 22.0f,
                       cur.display_name + "  [#" + std::to_string(cur.id) + "]",
                       {0.96f, 0.98f, 1.0f, 1.0f}, 0.94f);
    renderer.draw_text(detail_panel.x + 102.0f, detail_panel.y + 48.0f,
                       "ID interno: " + cur.name + "   |   Categoria: " + cur.type,
                       {0.66f, 0.80f, 0.94f, 1.0f}, 0.70f);
    renderer.draw_text(detail_panel.x + 102.0f, detail_panel.y + 68.0f,
                       cur.has_block_id ? ("Bloco associado: #" + std::to_string(cur.block_id)) : "Item sem bloco associado (null)",
                       {0.58f, 0.72f, 0.86f, 1.0f}, 0.64f);

    const editor::Rect dview{detail_panel.x + 14.0f, detail_panel.y + 108.0f, detail_panel.w - 28.0f, detail_panel.h - 122.0f};
    if (dview.contains(input.mx, input.my) && std::abs(input.scroll_y) > 0.001f) {
        detail_scroll_ -= input.scroll_y * 42.0f;
    }

    ui.push_clip(dview);
    const float dx = dview.x + 8.0f;
    const float dw = dview.w - 26.0f;
    float dy = dview.y + 6.0f - detail_scroll_;
    const float dy0 = dy;
    bool mod = false;

    ui.section_header("IDENTIFICACAO & CATEGORIA", dx, dy, dw);
    {
        int32_t id_val = cur.id;
        if (ui.int_field("item_id", "ID do Item", id_val, 1, 256, 4095, {dx, dy, dw, 28.0f}, "ID unico (256..4095)")) {
            cur.id = static_cast<uint16_t>(id_val);
            mod = true;
        }
        dy += 34.0f;
    }
    mod |= ui.text_field("item_name", "Nome Interno", cur.name, dx, dy, dw, "Identificador usado nos JSONs (ex: iron_ingot)");
    mod |= ui.text_field("item_disp", "Nome Exibicao", cur.display_name, dx, dy, dw, "Nome mostrado ao jogador", true);

    // Clickable Category button (opens Category Picker + Creator)
    {
        renderer.draw_text(dx, dy + 6.0f, "Categoria", {0.82f, 0.88f, 0.96f, 1.0f}, 0.72f);
        const float bw = std::max(180.0f, dw * 0.56f);
        if (ui.button(cur.type + "  (Escolher / Nova)", {dx + dw - bw, dy, bw, 28.0f}, false,
                      {0.20f, 0.48f, 0.80f, 0.96f}, 0.70f,
                      "Clique para escolher uma categoria existente ou criar nova")) {
            pickers.open_category_picker("Selecionar ou Criar Categoria", false, cur.type,
                                         [&cur, &data, toast](const std::string& chosen) {
                                             cur.type = chosen;
                                             if (chosen == "food" && cur.food_points <= 0) {
                                                 cur.food_points = 4;
                                                 cur.saturation_restore = 2.4f;
                                             }
                                             if (chosen == "tool" && cur.max_stack > 1) cur.max_stack = 1;
                                             if (chosen == "armor") {
                                                 cur.max_stack = 1;
                                                 if (cur.max_durability <= 0) cur.max_durability = 165;
                                             }
                                             data.dirty_items = true;
                                             toast("Categoria alterada para '" + chosen + "'", {0.20f, 0.52f, 0.82f, 0.96f});
                                         });
        }
        dy += 34.0f;
    }

    // Clickable Block ID field -> opens visual Block Picker with all blocks!
    {
        renderer.draw_text(dx, dy + 6.0f, "ID do Bloco", {0.82f, 0.88f, 0.96f, 1.0f}, 0.72f);
        const float bw = std::max(180.0f, dw * 0.56f);
        const auto* blk = cur.has_block_id ? data.find_block(cur.block_id) : nullptr;
        std::string blk_lbl = cur.has_block_id
                                  ? ("#" + std::to_string(cur.block_id) + " " + (blk ? blk->display_name : "?"))
                                  : "Nenhum (null) — Clique para selecionar";
        const editor::Rect bbtn{dx + dw - bw, dy, bw, 30.0f};
        if (ui.button("      " + blk_lbl, bbtn, cur.has_block_id, {0.18f, 0.46f, 0.74f, 0.96f}, 0.68f,
                      "Abrir janela visual com todos os blocos registrados")) {
            pickers.open_block_picker("Selecionar Bloco Associado ao Item",
                                      cur.has_block_id ? cur.block_id : 0, true,
                                      [&cur, &data, toast](bool has_val, uint16_t bid) {
                                          cur.has_block_id = has_val;
                                          cur.block_id = has_val ? bid : 0;
                                          if (has_val && cur.type == "material") cur.type = "block";
                                          data.dirty_items = true;
                                          toast(has_val ? ("Bloco #" + std::to_string(bid) + " associado")
                                                        : "Bloco associado removido (null)",
                                                {0.20f, 0.52f, 0.82f, 0.96f});
                                      });
        }
        if (cur.has_block_id) {
            renderer.draw_block_icon(bbtn.x + 6.0f, bbtn.y + 4.0f, 22.0f, cur.block_id);
        }
        dy += 36.0f;
    }

    // Clickable Texture picker
    {
        renderer.draw_text(dx, dy + 6.0f, "Textura", {0.82f, 0.88f, 0.96f, 1.0f}, 0.72f);
        const float bw = std::max(180.0f, dw * 0.56f);
        std::string tlbl = cur.texture.empty() ? "(Nenhuma) — Escolher PNG" : cur.texture;
        if (ui.button(tlbl, {dx + dw - bw, dy, bw, 28.0f}, false, {0.22f, 0.36f, 0.56f, 0.96f}, 0.64f,
                      "Selecionar textura PNG de assets/textures/items")) {
            pickers.open_texture_picker("Selecionar Textura do Item", false, cur.texture,
                                        [&cur, &data, &renderer](const std::string& p) {
                                            cur.texture = p;
                                            data.dirty_items = true;
                                            vox::ItemDef runtime_item;
                                            runtime_item.id = cur.id;
                                            runtime_item.name = cur.name;
                                            runtime_item.display_name = cur.display_name;
                                            runtime_item.texture_path = p;
                                            runtime_item.max_stack = cur.max_stack;
                                            runtime_item.category = cur.type == "food" ? vox::ItemCategory::FOOD :
                                                cur.type == "tool" ? vox::ItemCategory::TOOL :
                                                cur.type == "weapon" ? vox::ItemCategory::WEAPON :
                                                cur.type == "armor" ? vox::ItemCategory::ARMOR :
                                                cur.type == "block" ? vox::ItemCategory::BLOCK : vox::ItemCategory::MATERIAL;
                                            runtime_item.tool_type = cur.tool_type == "pickaxe" ? vox::ToolType::PICKAXE :
                                                cur.tool_type == "axe" ? vox::ToolType::AXE :
                                                cur.tool_type == "shovel" ? vox::ToolType::SHOVEL :
                                                cur.tool_type == "sword" ? vox::ToolType::SWORD : vox::ToolType::NONE;
                                            runtime_item.tool_tier = cur.tool_tier == "wood" ? vox::ToolTier::WOOD :
                                                cur.tool_tier == "stone" ? vox::ToolTier::STONE :
                                                cur.tool_tier == "iron" ? vox::ToolTier::IRON :
                                                cur.tool_tier == "diamond" ? vox::ToolTier::DIAMOND : vox::ToolTier::NONE;
                                            runtime_item.mining_speed = cur.mining_speed;
                                            runtime_item.attack_damage = cur.attack_damage;
                                            runtime_item.max_durability = cur.max_durability;
                                            runtime_item.food_points = cur.food_points;
                                            runtime_item.armor_slot = cur.armor_slot;
                                            runtime_item.armor_points = cur.armor_points;
                                            runtime_item.saturation_restore = cur.saturation_restore;
                                            runtime_item.block_id = cur.has_block_id ? cur.block_id : 0;
                                            vox::upsert_item_def(runtime_item);
                                            const auto runtime_registry = data.build_runtime_block_registry(data.assets_dir());
                                            renderer.reload_block_icons(data.assets_dir(), runtime_registry);
                                        });
        }
        dy += 36.0f;
    }

    ui.section_header("PROPRIEDADES DO ITEM", dx, dy, dw);
    mod |= ui.slider_int("item_stack", "Max Stack", cur.max_stack, 1, 64, dx, dy, dw,
                         "Quantidade maxima por slot");

    if (cur.type == "tool" || cur.type == "weapon") {
        if (cur.type == "tool") {
            {
                static const std::vector<std::string> tool_types = {"none", "pickaxe", "axe", "shovel"};
                int tt = find_option_idx(tool_types, cur.tool_type);
                if (ui.enum_row("Tipo Ferramenta", tt, tool_types, dx, dy, dw, "Tipo de ferramenta")) {
                    cur.tool_type = tool_types[size_t(tt)];
                    mod = true;
                }
            }
            {
                static const std::vector<std::string> tool_tiers = {"none", "wood", "stone", "iron", "diamond"};
                int tr = find_option_idx(tool_tiers, cur.tool_tier);
                if (ui.enum_row("Tier Ferramenta", tr, tool_tiers, dx, dy, dw, "Material / nivel da ferramenta")) {
                    cur.tool_tier = tool_tiers[size_t(tr)];
                    mod = true;
                }
            }
            mod |= ui.slider_float("item_mspeed", "Mining Speed", cur.mining_speed, 0.0f, 20.0f, 0.5f, 1, dx, dy, dw);
        }
        mod |= ui.slider_float("item_dmg", "Attack Damage", cur.attack_damage, 0.0f, 25.0f, 0.5f, 1, dx, dy, dw);
        mod |= ui.slider_int("item_dur", "Max Durability", cur.max_durability, 0, 2500, dx, dy, dw);
    }

    if (cur.type == "food") {
        if (cur.food_points <= 0) {
            cur.food_points = 4;
            if (cur.saturation_restore <= 0.0f) cur.saturation_restore = 2.4f;
            mod = true;
        }
        ui.section_header("ALIMENTO", dx, dy, dw);
        mod |= ui.slider_int("item_food", "Food Points", cur.food_points, 1, 20, dx, dy, dw,
                             "Pontos de fome restaurados ao consumir");
        mod |= ui.slider_float("item_sat", "Saturation", cur.saturation_restore, 0.0f, 20.0f, 0.2f, 1, dx, dy, dw);
    }

    if (cur.type == "armor") {
        ui.section_header("ARMADURA", dx, dy, dw);
        mod |= ui.slider_int("item_aslot", "Armor Slot (0..3)", cur.armor_slot, 0, 3, dx, dy, dw);
        mod |= ui.slider_int("item_apts", "Armor Points", cur.armor_points, 0, 20, dx, dy, dw);
        mod |= ui.slider_int("item_dur", "Max Durability", cur.max_durability, 0, 2500, dx, dy, dw);
    }

    if (mod) data.dirty_items = true;

    const float total_h = (dy - dy0) + 24.0f;
    ui.pop_clip();
    ui.draw_scrollbar(dview, total_h, detail_scroll_);
}

} // namespace studio
