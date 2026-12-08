#include "inventory.h"
#include <algorithm>

namespace vox {

Inventory::Inventory(std::shared_ptr<const BlockRegistry> reg) : reg_(std::move(reg)) {
    reset_defaults();
}

void Inventory::reset_defaults() {
    for (auto& s : hotbar_) s.clear();
    for (auto& s : backpack_) s.clear();

    const uint16_t defaults[HOTBAR_SIZE] = {
        voxel::block_ids::grass,
        voxel::block_ids::dirt,
        voxel::block_ids::stone,
        voxel::block_ids::oak_log,
        voxel::block_ids::oak_planks,
        voxel::block_ids::sand,
        voxel::block_ids::oak_leaves,
        voxel::block_ids::torch,
        voxel::block_ids::pine_planks
    };
    for (int i = 0; i < HOTBAR_SIZE; ++i) {
        hotbar_[i] = {defaults[i], 64};
    }
    selected_hotbar = 0;
}

void Inventory::load_from_save(WorldSaveService& save) {
    std::vector<SavedInventorySlot> hb(HOTBAR_SIZE), bp(BACKPACK_SIZE);
    if (!save.load_inventory(hb, bp)) {
        reset_defaults();
        return;
    }
    for (int i = 0; i < HOTBAR_SIZE; ++i) hotbar_[i] = {hb[i].item_id, hb[i].count};
    for (int i = 0; i < BACKPACK_SIZE; ++i) backpack_[i] = {bp[i].item_id, bp[i].count};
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

} // namespace vox
