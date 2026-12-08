#pragma once

#include "../world/block_registry.h"
#include "../world/world_save.h"
#include <array>
#include <memory>
#include <vector>

namespace vox {

struct InventorySlot {
    uint16_t item_id = 0;
    int count = 0;

    bool empty() const { return item_id == 0 || count <= 0; }
    void clear() { item_id = 0; count = 0; }
};

class Inventory {
public:
    static constexpr int HOTBAR_SIZE = 9;
    static constexpr int BACKPACK_SIZE = 27;
    static constexpr int MAX_STACK = 99;

    explicit Inventory(std::shared_ptr<const BlockRegistry> reg);

    void reset_defaults();
    void load_from_save(WorldSaveService& save);
    void save_to(WorldSaveService& save) const;

    int selected_hotbar = 0;
    uint16_t selected_block_id() const;

    bool add_item(uint16_t id, int count = 1);
    void set_slot(bool is_hotbar, int idx, uint16_t id, int count);
    void swap_or_merge(bool a_hotbar, int a_idx, bool b_hotbar, int b_idx);

    const std::array<InventorySlot, HOTBAR_SIZE>& hotbar() const { return hotbar_; }
    const std::array<InventorySlot, BACKPACK_SIZE>& backpack() const { return backpack_; }
    const std::vector<uint16_t>& creative_catalog() const { return reg_->placeable_ids; }

    InventorySlot& slot_mut(bool is_hotbar, int idx);

private:
    std::shared_ptr<const BlockRegistry> reg_;
    std::array<InventorySlot, HOTBAR_SIZE> hotbar_{};
    std::array<InventorySlot, BACKPACK_SIZE> backpack_{};
};

} // namespace vox
