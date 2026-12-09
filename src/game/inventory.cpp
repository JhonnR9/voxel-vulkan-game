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
        hotbar_[i] = {defaults[i], 64};
    }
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
    for (int i = 0; i < HOTBAR_SIZE; ++i) hotbar_[i] = {hb[i].item_id, std::min(hb[i].count, MAX_STACK)};
    for (int i = 0; i < BACKPACK_SIZE; ++i) backpack_[i] = {bp[i].item_id, std::min(bp[i].count, MAX_STACK)};
}

void Inventory::save_to(WorldSaveService& save) const {
    std::vector<SavedInventorySlot> hb(HOTBAR_SIZE), bp(BACKPACK_SIZE);
    for (int i = 0; i < HOTBAR_SIZE; ++i) hb[i] = {hotbar_[i].item_id, hotbar_[i].count};
    for (int i = 0; i < BACKPACK_SIZE; ++i) bp[i] = {backpack_[i].item_id, backpack_[i].count};
    save.save_inventory(hb, bp);
}

uint16_t Inventory::selected_block_id() const {
    if (selected_hotbar < 0 || selected_hotbar >= HOTBAR_SIZE) return 0;
    const auto& s = hotbar_[selected_hotbar];
    return s.empty() ? 0 : s.item_id;
}

bool Inventory::add_item(uint16_t id, int count) {
    if (id == 0 || count <= 0) return false;
    int remaining = count;

    auto try_merge = [&](auto& arr) {
        for (auto& s : arr) {
            if (s.item_id == id && s.count < MAX_STACK) {
                int add = std::min(remaining, MAX_STACK - s.count);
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
                int add = std::min(remaining, MAX_STACK);
                s.item_id = id;
                s.count = add;
                remaining -= add;
                if (remaining == 0) return true;
            }
        }
        return false;
    };

    if (try_merge(hotbar_)) return true;
    if (try_merge(backpack_)) return true;
    if (try_empty(hotbar_)) return true;
    if (try_empty(backpack_)) return true;
    return remaining < count;
}

InventorySlot& Inventory::slot_mut(bool is_hotbar, int idx) {
    if (is_hotbar) return hotbar_[std::clamp(idx, 0, HOTBAR_SIZE - 1)];
    return backpack_[std::clamp(idx, 0, BACKPACK_SIZE - 1)];
}

void Inventory::set_slot(bool is_hotbar, int idx, uint16_t id, int count) {
    auto& s = slot_mut(is_hotbar, idx);
    if (id == 0 || count <= 0) s.clear();
    else {
        s.item_id = id;
        s.count = std::min(count, MAX_STACK);
    }
}

void Inventory::swap_or_merge(bool a_hotbar, int a_idx, bool b_hotbar, int b_idx) {
    if (a_hotbar == b_hotbar && a_idx == b_idx) return;
    InventorySlot& a = slot_mut(a_hotbar, a_idx);
    InventorySlot& b = slot_mut(b_hotbar, b_idx);
    if (a.empty()) return;

    if (!b.empty() && b.item_id == a.item_id && b.count < MAX_STACK) {
        int move = std::min(a.count, MAX_STACK - b.count);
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

    auto move_into = [&](auto& dst) {
        for (auto& s : dst) {
            if (!s.empty() && s.item_id == src.item_id && s.count < MAX_STACK) {
                int m = std::min(src.count, MAX_STACK - s.count);
                s.count += m;
                src.count -= m;
                if (src.count <= 0) {
                    src.clear();
                    return true;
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
    return out;
}

CraftingResult Inventory::evaluate_crafting(const std::array<InventorySlot, 4>& grid) const {
    int non_empty = 0;
    uint16_t single_id = 0;
    for (const auto& s : grid) {
        if (!s.empty()) {
            ++non_empty;
            single_id = s.item_id;
        }
    }
    if (non_empty == 0) return {};

    // 1 log -> 4 planks
    if (non_empty == 1) {
        if (single_id == voxel::block_ids::oak_log || single_id == voxel::block_ids::birch_log ||
            single_id == voxel::block_ids::acacia_log || single_id == voxel::block_ids::jungle_log ||
            single_id == voxel::block_ids::cherry_log) {
            return {voxel::block_ids::oak_planks, 4};
        }
        if (single_id == voxel::block_ids::palm_log) return {voxel::block_ids::palm_planks, 4};
        if (single_id == voxel::block_ids::pine_log) return {voxel::block_ids::pine_planks, 4};
    }

    // 2x2 same block recipes
    if (non_empty == 4 &&
        grid[0].item_id == grid[1].item_id &&
        grid[0].item_id == grid[2].item_id &&
        grid[0].item_id == grid[3].item_id) {
        if (single_id == voxel::block_ids::sand) return {voxel::block_ids::sandstone, 1};
        if (single_id == voxel::block_ids::red_sand) return {voxel::block_ids::red_sandstone, 1};
        if (single_id == voxel::block_ids::oak_planks || single_id == voxel::block_ids::palm_planks ||
            single_id == voxel::block_ids::pine_planks) {
            return {voxel::block_ids::oak_wood, 3};
        }
        if (single_id == voxel::block_ids::snow) return {voxel::block_ids::ice, 1};
    }

    // Coal ore + planks (vertical) -> 4 torches
    if (non_empty == 2) {
        auto is_plank = [](uint16_t id) {
            return id == voxel::block_ids::oak_planks ||
                   id == voxel::block_ids::palm_planks ||
                   id == voxel::block_ids::pine_planks;
        };
        if ((grid[0].item_id == voxel::block_ids::coal_ore && is_plank(grid[2].item_id)) ||
            (grid[1].item_id == voxel::block_ids::coal_ore && is_plank(grid[3].item_id))) {
            return {voxel::block_ids::torch, 4};
        }
    }

    return {};
}

} // namespace vox
