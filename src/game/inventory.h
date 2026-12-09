#pragma once

#include "../world/block_registry.h"
#include "../world/world_save.h"
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace vox {

struct InventorySlot {
    uint16_t item_id = 0;
    int count = 0;

    bool empty() const { return item_id == 0 || count <= 0; }
    void clear() { item_id = 0; count = 0; }
};

enum class CreativeTab : int {
    BUILDING = 0,
    NATURAL = 1,
    FUNCTIONAL = 2,
    SEARCH = 3,
    SURVIVAL_INV = 4
};

struct CraftingResult {
    uint16_t item_id = 0;
    int count = 0;
};

class Inventory {
public:
    static constexpr int HOTBAR_SIZE = 9;
    static constexpr int BACKPACK_SIZE = 27;
    static constexpr int MAX_STACK = 64;

    explicit Inventory(std::shared_ptr<const BlockRegistry> reg);

    void reset_defaults();
    void load_from_save(WorldSaveService& save);
    void save_to(WorldSaveService& save) const;

    int selected_hotbar = 0;
    uint16_t selected_block_id() const;

    bool add_item(uint16_t id, int count = 1);
    void set_slot(bool is_hotbar, int idx, uint16_t id, int count);
    void swap_or_merge(bool a_hotbar, int a_idx, bool b_hotbar, int b_idx);
    bool quick_move(bool from_hotbar, int idx);
    void clear_all();

    const std::array<InventorySlot, HOTBAR_SIZE>& hotbar() const { return hotbar_; }
    const std::array<InventorySlot, BACKPACK_SIZE>& backpack() const { return backpack_; }
    const std::vector<uint16_t>& creative_catalog() const { return reg_->placeable_ids; }

    std::vector<uint16_t> creative_items_for_tab(CreativeTab tab, const std::string& search = "") const;
    CraftingResult evaluate_crafting(const std::array<InventorySlot, 4>& grid) const;

    InventorySlot& slot_mut(bool is_hotbar, int idx);
    const BlockRegistry& registry() const { return *reg_; }

private:
    std::shared_ptr<const BlockRegistry> reg_;
    std::array<InventorySlot, HOTBAR_SIZE> hotbar_{};
    std::array<InventorySlot, BACKPACK_SIZE> backpack_{};
};

} // namespace vox
