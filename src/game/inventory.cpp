#include "inventory.h"
#include <algorithm>
#include <cctype>

namespace vox {

Inventory::Inventory(std::shared_ptr<const BlockRegistry> reg) : reg_(std::move(reg)) {
    reset_defaults();
}

void Inventory::reset_defaults() {
    clear_all();

    const uint16_t defaults[HOTBAR_SIZE] = {
        voxel::block_ids::grass,
        voxel::block_ids::dirt,
        voxel::block_ids::stone,
        voxel::block_ids::oak_log,
        voxel::block_ids::oak_planks,
        voxel::block_ids::sand,
        voxel::block_ids::oak_leaves,
        voxel::block_ids::torch,
        voxel::block_ids::water
    };
    for (int i = 0; i < HOTBAR_SIZE; ++i) {
        hotbar_[i] = {defaults[i], 64, -1};
    }
    selected_hotbar = 0;
}

void Inventory::reset_survival_defaults() {
    clear_all();
    hotbar_[0] = {item_ids::apple, 3, -1};
    hotbar_[1] = {voxel::block_ids::torch, 4, -1};
    selected_hotbar = 0;
}

void Inventory::clear_all() {
    for (auto& s : hotbar_) s.clear();
    for (auto& s : backpack_) s.clear();
}

void Inventory::load_from_save(WorldSaveService& save) {
    std::vector<SavedInventorySlot> hb(HOTBAR_SIZE), bp(BACKPACK_SIZE);
    if (!save.load_inventory(hb, bp)) {
        reset_defaults();
        return;
    }
    for (int i = 0; i < HOTBAR_SIZE; ++i) {
        int dur = -1;
        if (is_item_id(hb[i].item_id) && get_item_def(hb[i].item_id).max_durability > 0) {
            const int max_dur = get_item_def(hb[i].item_id).max_durability;
            dur = hb[i].durability > 0 ? std::clamp(hb[i].durability, 1, max_dur) : max_dur;
        }
        hotbar_[i] = {hb[i].item_id, std::min(hb[i].count, item_max_stack(hb[i].item_id)), dur};
    }
    for (int i = 0; i < BACKPACK_SIZE; ++i) {
        int dur = -1;
        if (is_item_id(bp[i].item_id) && get_item_def(bp[i].item_id).max_durability > 0) {
            const int max_dur = get_item_def(bp[i].item_id).max_durability;
            dur = bp[i].durability > 0 ? std::clamp(bp[i].durability, 1, max_dur) : max_dur;
        }
        backpack_[i] = {bp[i].item_id, std::min(bp[i].count, item_max_stack(bp[i].item_id)), dur};
    }
}

void Inventory::save_to(WorldSaveService& save) const {
    std::vector<SavedInventorySlot> hb(HOTBAR_SIZE), bp(BACKPACK_SIZE);
    for (int i = 0; i < HOTBAR_SIZE; ++i) hb[i] = {hotbar_[i].item_id, hotbar_[i].count, hotbar_[i].durability};
    for (int i = 0; i < BACKPACK_SIZE; ++i) bp[i] = {backpack_[i].item_id, backpack_[i].count, backpack_[i].durability};
    save.save_inventory(hb, bp);
}

uint16_t Inventory::selected_block_id() const {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return 0;
    const auto& s = hotbar_[selected_hotbar];
    return s.empty() ? 0 : s.item_id;
}

int Inventory::selected_durability() const {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return -1;
    const auto& slot = hotbar_[selected_hotbar];
    return slot.empty() ? -1 : slot.durability;
}

bool Inventory::add_item(uint16_t id, int count, int durability) {
    if (id == 0 || count <= 0) return false;
    const auto hotbar_before = hotbar_;
    const auto backpack_before = backpack_;
    if (add_item_count(id, count, durability) == count) return true;
    hotbar_ = hotbar_before;
    backpack_ = backpack_before;
    return false;
}

int Inventory::add_item_count(uint16_t id, int count, int durability) {
    if (id == 0 || count <= 0) return 0;
    const int max_st = std::max(1, item_max_stack(id));
    int default_dur = -1;
    if (is_item_id(id) && get_item_def(id).max_durability > 0) {
        default_dur = (durability >= 0) ? durability : get_item_def(id).max_durability;
    }

    int remaining = count;

    auto try_merge = [&](auto& arr) {
        if (max_st <= 1) return false;
        for (auto& s : arr) {
            if (s.item_id == id && s.count < max_st) {
                int add = std::min(remaining, max_st - s.count);
                s.count += add;
                remaining -= add;
                if (remaining == 0) return true;
            }
        }
        return false;
    };

    auto try_empty = [&](auto& arr) {
        for (auto& s : arr) {
            if (s.empty()) {
                int add = std::min(remaining, max_st);
                s.item_id = id;
                s.count = add;
                s.durability = default_dur;
                remaining -= add;
                if (remaining == 0) return true;
            }
        }
        return false;
    };

    if (try_merge(hotbar_)) return count - remaining;
    if (try_merge(backpack_)) return count - remaining;
    if (try_empty(hotbar_)) return count - remaining;
    if (try_empty(backpack_)) return count - remaining;
    return count - remaining;
}

InventorySlot& Inventory::slot_mut(bool is_hotbar, int idx) {
    if (is_hotbar) return hotbar_[std::clamp(idx, 0, HOTBAR_SIZE - 1)];
    return backpack_[std::clamp(idx, 0, BACKPACK_SIZE - 1)];
}

void Inventory::set_slot(bool is_hotbar, int idx, uint16_t id, int count, int durability) {
    auto& s = slot_mut(is_hotbar, idx);
    if (id == 0 || count <= 0) s.clear();
    else {
        int max_st = std::max(1, item_max_stack(id));
        s.item_id = id;
        s.count = std::min(count, max_st);
        if (is_item_id(id) && get_item_def(id).max_durability > 0) {
            s.durability = (durability >= 0) ? durability : get_item_def(id).max_durability;
        } else {
            s.durability = -1;
        }
    }
}

void Inventory::swap_or_merge(bool a_hotbar, int a_idx, bool b_hotbar, int b_idx) {
    if (a_hotbar == b_hotbar && a_idx == b_idx) return;
    InventorySlot& a = slot_mut(a_hotbar, a_idx);
    InventorySlot& b = slot_mut(b_hotbar, b_idx);
    if (a.empty()) return;

    int max_st = item_max_stack(a.item_id);
    if (!b.empty() && b.item_id == a.item_id && b.count < max_st) {
        int move = std::min(a.count, max_st - b.count);
        b.count += move;
        a.count -= move;
        if (a.count <= 0) a.clear();
        return;
    }
    std::swap(a, b);
}

bool Inventory::quick_move(bool from_hotbar, int idx) {
    InventorySlot& src = slot_mut(from_hotbar, idx);
    if (src.empty()) return false;
    int max_st = item_max_stack(src.item_id);

    auto move_into = [&](auto& dst) {
        if (max_st > 1) {
            for (auto& s : dst) {
                if (!s.empty() && s.item_id == src.item_id && s.count < max_st) {
                    int m = std::min(src.count, max_st - s.count);
                    s.count += m;
                    src.count -= m;
                    if (src.count <= 0) {
                        src.clear();
                        return true;
                    }
                }
            }
        }
        for (auto& s : dst) {
            if (s.empty()) {
                s = src;
                src.clear();
                return true;
            }
        }
        return false;
    };

    if (from_hotbar) return move_into(backpack_);
    return move_into(hotbar_);
}

bool Inventory::damage_selected_tool() {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return false;
    auto& s = hotbar_[selected_hotbar];
    if (s.empty() || !is_item_id(s.item_id)) return false;
    const auto& def = get_item_def(s.item_id);
    if (def.max_durability <= 0 || def.category == ItemCategory::ARMOR) return false;
    if (s.durability < 0) s.durability = def.max_durability;
    --s.durability;
    if (s.durability <= 0) {
        s.clear();
        return true;
    }
    return false;
}

void Inventory::consume_selected_one() {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return;
    auto& s = hotbar_[selected_hotbar];
    if (s.empty()) return;
    --s.count;
    if (s.count <= 0) s.clear();
}

int Inventory::count_item(uint16_t id) const {
    if (id == 0) return 0;
    int total = 0;
    for (const auto& s : hotbar_) if (s.item_id == id) total += s.count;
    for (const auto& s : backpack_) if (s.item_id == id) total += s.count;
    return total;
}

bool Inventory::consume_item(uint16_t id, int count) {
    if (count_item(id) < count) return false;
    int rem = count;
    for (auto& s : backpack_) {
        if (s.item_id == id) {
            int take = std::min(rem, s.count);
            s.count -= take;
            rem -= take;
            if (s.count <= 0) s.clear();
            if (rem == 0) return true;
        }
    }
    for (auto& s : hotbar_) {
        if (s.item_id == id) {
            int take = std::min(rem, s.count);
            s.count -= take;
            rem -= take;
            if (s.count <= 0) s.clear();
            if (rem == 0) return true;
        }
    }
    return true;
}

std::vector<uint16_t> Inventory::creative_items_for_tab(CreativeTab tab, const std::string& search) const {
    std::vector<uint16_t> out;
    if (tab == CreativeTab::SURVIVAL_INV) return out;

    std::string needle;
    needle.reserve(search.size());
    for (char c : search) needle.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    for (size_t id = 1; id < reg_->blocks.size(); ++id) {
        const auto& def = reg_->blocks[id];
        if (def.id == 0 || def.name.empty()) continue;

        const std::string& cat = def.category;
        bool match = false;
        if (tab == CreativeTab::SEARCH) {
            if (needle.empty()) {
                match = true;
            } else {
                std::string hay;
                for (char c : def.display_name) hay.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                std::string hay_id;
                for (char c : def.name) hay_id.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                match = (hay.find(needle) != std::string::npos) || (hay_id.find(needle) != std::string::npos);
            }
        } else if (tab == CreativeTab::BUILDING) {
            match = (cat == "terrain" || cat == "building" || cat == "wood" || cat == "stone" ||
                     def.name.find("planks") != std::string::npos ||
                     def.name.find("terracotta") != std::string::npos ||
                     def.name.find("sandstone") != std::string::npos ||
                     def.name == "oak_wood" || def.name == "obsidian" || def.name == "deepslate" ||
                     def.name == "stone" || def.name == "dirt" || def.name == "sand" ||
                     def.name == "red_sand" || def.name == "snow" || def.name == "ice" ||
                     def.name == "podzol" || def.name == "mud" || def.name == "moss_block");
        } else if (tab == CreativeTab::NATURAL) {
            match = (cat == "foliage" || cat == "plants" || cat == "ore" || cat == "liquid" ||
                     def.name == "grass" || def.name == "cactus" || def.name == "bedrock");
        } else if (tab == CreativeTab::FUNCTIONAL) {
            match = (def.emissive || cat == "lighting" || cat == "utility" ||
                     def.name == "torch" || def.name == "water" || def.name == "lava" ||
                     def.name == "bedrock" || def.name == "obsidian");
        }

        if (match) out.push_back(static_cast<uint16_t>(id));
    }

    // Also include essential items in Functional/Misc and Search tabs
    if (tab == CreativeTab::FUNCTIONAL || tab == CreativeTab::SEARCH) {
        for (const auto& idef : all_items()) {
            if (tab == CreativeTab::SEARCH && !needle.empty()) {
                std::string hay;
                for (char c : idef.display_name) hay.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                if (hay.find(needle) == std::string::npos && idef.name.find(needle) == std::string::npos) continue;
            }
            out.push_back(idef.id);
        }
    }
    return out;
}

CraftingResult Inventory::evaluate_crafting(const std::array<InventorySlot, 9>& grid) const {
    auto is_plank = [](uint16_t id) {
        return id == voxel::block_ids::oak_planks ||
               id == voxel::block_ids::palm_planks ||
               id == voxel::block_ids::pine_planks;
    };
    auto is_log = [](uint16_t id) {
        return id == voxel::block_ids::oak_log || id == voxel::block_ids::birch_log ||
               id == voxel::block_ids::acacia_log || id == voxel::block_ids::jungle_log ||
               id == voxel::block_ids::cherry_log || id == voxel::block_ids::palm_log ||
               id == voxel::block_ids::pine_log;
    };
    // Compute bounding box of non-empty slots in 3x3
    int min_r = 3, max_r = -1, min_c = 3, max_c = -1;
    int non_empty = 0;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            if (!grid[r * 3 + c].empty()) {
                ++non_empty;
                min_r = std::min(min_r, r);
                max_r = std::max(max_r, r);
                min_c = std::min(min_c, c);
                max_c = std::max(max_c, c);
            }
        }
    }
    if (non_empty == 0) return {};

    const int bw = max_c - min_c + 1;
    const int bh = max_r - min_r + 1;
    auto at = [&](int r, int c) -> uint16_t {
        int gr = min_r + r, gc = min_c + c;
        if (gr < 0 || gr >= 3 || gc < 0 || gc >= 3) return 0;
        return grid[gr * 3 + gc].item_id;
    };

    // 1x1 recipes
    if (non_empty == 1) {
        uint16_t id = at(0, 0);
        if (is_log(id)) {
            if (id == voxel::block_ids::palm_log) return {voxel::block_ids::palm_planks, 4};
            if (id == voxel::block_ids::pine_log) return {voxel::block_ids::pine_planks, 4};
            return {voxel::block_ids::oak_planks, 4};
        }
        if (id == voxel::block_ids::coal_ore) return {item_ids::coal, 2};
    }

    // 1x2 vertical recipes
    if (bw == 1 && bh == 2 && non_empty == 2) {
        uint16_t top = at(0, 0), bot = at(1, 0);
        if (is_plank(top) && is_plank(bot)) return {item_ids::stick, 4};
        if ((top == item_ids::coal || top == voxel::block_ids::coal_ore) && bot == item_ids::stick) {
            return {voxel::block_ids::torch, 4};
        }
        if ((top == item_ids::coal || top == voxel::block_ids::coal_ore) && is_plank(bot)) {
            return {voxel::block_ids::torch, 4};
        }
    }

    // 2x2 recipes
    if (bw == 2 && bh == 2 && non_empty == 4) {
        uint16_t a = at(0, 0), b = at(0, 1), c = at(1, 0), d = at(1, 1);
        if (a == b && a == c && a == d) {
            if (a == voxel::block_ids::sand) return {voxel::block_ids::sandstone, 1};
            if (a == voxel::block_ids::red_sand) return {voxel::block_ids::red_sandstone, 1};
            if (is_plank(a)) return {voxel::block_ids::oak_wood, 3};
            if (a == voxel::block_ids::snow) return {voxel::block_ids::ice, 1};
        }
    }

    // Tool & Weapon recipes (using material tiers)
    auto tier_of = [&](uint16_t id) -> int {
        if (is_plank(id)) return 1;
        if (id == voxel::block_ids::stone || id == voxel::block_ids::deepslate) return 2;
        if (id == item_ids::iron_ingot) return 3;
        if (id == item_ids::diamond) return 4;
        return 0;
    };

    // Pickaxe: 3x3 (top row = mat, center = stick, bottom-center = stick)
    if (bw == 3 && bh == 3 && non_empty == 5) {
        int t = tier_of(at(0, 0));
        if (t > 0 && tier_of(at(0, 1)) == t && tier_of(at(0, 2)) == t &&
            at(1, 1) == item_ids::stick && at(2, 1) == item_ids::stick) {
            constexpr uint16_t picks[5] = {0, item_ids::wood_pickaxe, item_ids::stone_pickaxe, item_ids::iron_pickaxe, item_ids::diamond_pickaxe};
            return {picks[t], 1};
        }
    }

    // Axe: 2x3 (MM / MS / _S)
    if (bw == 2 && bh == 3 && non_empty == 5) {
        int t = tier_of(at(0, 0));
        if (t > 0 && tier_of(at(0, 1)) == t && tier_of(at(1, 0)) == t &&
            at(1, 1) == item_ids::stick && at(2, 1) == item_ids::stick) {
            constexpr uint16_t axes[5] = {0, item_ids::wood_axe, item_ids::stone_axe, item_ids::iron_axe, item_ids::diamond_axe};
            return {axes[t], 1};
        }
        // Mirrored axe
        t = tier_of(at(0, 1));
        if (t > 0 && tier_of(at(0, 0)) == t && tier_of(at(1, 1)) == t &&
            at(1, 0) == item_ids::stick && at(2, 0) == item_ids::stick) {
            constexpr uint16_t axes[5] = {0, item_ids::wood_axe, item_ids::stone_axe, item_ids::iron_axe, item_ids::diamond_axe};
            return {axes[t], 1};
        }
    }

    // Shovel: 1x3 (M / S / S)
    if (bw == 1 && bh == 3 && non_empty == 3) {
        int t = tier_of(at(0, 0));
        if (t > 0 && at(1, 0) == item_ids::stick && at(2, 0) == item_ids::stick) {
            constexpr uint16_t shovels[5] = {0, item_ids::wood_shovel, item_ids::stone_shovel, item_ids::iron_shovel, item_ids::diamond_shovel};
            return {shovels[t], 1};
        }
    }

    // Sword: 1x3 (M / M / S)
    if (bw == 1 && bh == 3 && non_empty == 3) {
        int t = tier_of(at(0, 0));
        if (t > 0 && tier_of(at(1, 0)) == t && at(2, 0) == item_ids::stick) {
            constexpr uint16_t swords[5] = {0, item_ids::wood_sword, item_ids::stone_sword, item_ids::iron_sword, item_ids::diamond_sword};
            return {swords[t], 1};
        }
    }

    return {};
}

const std::vector<RecipeInfo>& Inventory::all_recipes() const {
    static const std::vector<RecipeInfo> recipes = {
        {voxel::block_ids::oak_planks, 4, {{voxel::block_ids::oak_log, 1}}},
        {item_ids::stick,              4, {{voxel::block_ids::oak_planks, 2}}},
        {voxel::block_ids::torch,      4, {{item_ids::coal, 1}, {item_ids::stick, 1}}},
        {item_ids::wood_pickaxe,       1, {{voxel::block_ids::oak_planks, 3}, {item_ids::stick, 2}}},
        {item_ids::wood_axe,           1, {{voxel::block_ids::oak_planks, 3}, {item_ids::stick, 2}}},
        {item_ids::wood_shovel,        1, {{voxel::block_ids::oak_planks, 1}, {item_ids::stick, 2}}},
        {item_ids::wood_sword,         1, {{voxel::block_ids::oak_planks, 2}, {item_ids::stick, 1}}},
        {item_ids::stone_pickaxe,      1, {{voxel::block_ids::stone, 3}, {item_ids::stick, 2}}},
        {item_ids::stone_axe,          1, {{voxel::block_ids::stone, 3}, {item_ids::stick, 2}}},
        {item_ids::stone_shovel,       1, {{voxel::block_ids::stone, 1}, {item_ids::stick, 2}}},
        {item_ids::stone_sword,        1, {{voxel::block_ids::stone, 2}, {item_ids::stick, 1}}},
        {item_ids::iron_pickaxe,       1, {{item_ids::iron_ingot, 3}, {item_ids::stick, 2}}},
        {item_ids::iron_axe,           1, {{item_ids::iron_ingot, 3}, {item_ids::stick, 2}}},
        {item_ids::iron_shovel,        1, {{item_ids::iron_ingot, 1}, {item_ids::stick, 2}}},
        {item_ids::iron_sword,         1, {{item_ids::iron_ingot, 2}, {item_ids::stick, 1}}},
        {item_ids::diamond_pickaxe,    1, {{item_ids::diamond, 3}, {item_ids::stick, 2}}},
        {item_ids::diamond_sword,      1, {{item_ids::diamond, 2}, {item_ids::stick, 1}}},
        {item_ids::leather_helmet,1,{{item_ids::leather,5}}}, {item_ids::leather_chestplate,1,{{item_ids::leather,8}}},
        {item_ids::leather_leggings,1,{{item_ids::leather,7}}}, {item_ids::leather_boots,1,{{item_ids::leather,4}}},
        {item_ids::iron_helmet,1,{{item_ids::iron_ingot,5}}}, {item_ids::iron_chestplate,1,{{item_ids::iron_ingot,8}}},
        {item_ids::iron_leggings,1,{{item_ids::iron_ingot,7}}}, {item_ids::iron_boots,1,{{item_ids::iron_ingot,4}}},
        {item_ids::diamond_helmet,1,{{item_ids::diamond,5}}}, {item_ids::diamond_chestplate,1,{{item_ids::diamond,8}}},
        {item_ids::diamond_leggings,1,{{item_ids::diamond,7}}}, {item_ids::diamond_boots,1,{{item_ids::diamond,4}}},
        {item_ids::mushroom_stew,1,{{voxel::block_ids::mushroom_red,1},{voxel::block_ids::mushroom_brown,1}}},
        {voxel::block_ids::bed,1,{{item_ids::wool,3},{voxel::block_ids::oak_planks,3}}},
        {voxel::block_ids::chest,1,{{voxel::block_ids::oak_planks,8}}},
        {voxel::block_ids::furnace,1,{{voxel::block_ids::stone,8}}},
        {voxel::block_ids::crafting_table,1,{{voxel::block_ids::oak_planks,4}}},
        {item_ids::empty_bucket,1,{{item_ids::iron_ingot,3}}},
    };
    return recipes;
}

bool Inventory::can_craft_recipe(const RecipeInfo& r) const {
    for (const auto& [ing_id, req] : r.ingredients) {
        if (count_item(ing_id) < req) return false;
    }
    return true;
}

bool Inventory::craft_recipe(const RecipeInfo& r) {
    if (!can_craft_recipe(r)) return false;
    const auto hotbar_before = hotbar_;
    const auto backpack_before = backpack_;
    for (const auto& [ing_id, req] : r.ingredients) {
        consume_item(ing_id, req);
    }
    if (!add_item(r.output_id, r.output_count)) {
        hotbar_ = hotbar_before;
        backpack_ = backpack_before;
        return false;
    }
    return true;
}

} // namespace vox
