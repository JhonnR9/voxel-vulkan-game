#pragma once

#include "../world/block_registry.h"
#include "../world/world_save.h"
#include "items.h"
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace vox {

struct InventorySlot {
    uint16_t item_id = 0;
    int count = 0;
    int durability = -1; // -1 for stackables, >=0 for tools/weapons

    bool empty() const { return item_id == 0 || count <= 0; }
    void clear() { item_id = 0; count = 0; durability = -1; }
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

struct RecipeInfo {
    uint16_t output_id = 0;
    int output_count = 1;
    std::vector<std::pair<uint16_t, int>> ingredients;
    struct Cell { int x = 0; int y = 0; uint16_t item_id = 0; int count = 1; };
    std::vector<Cell> cells;
    bool requires_crafting_table = false;
};

bool load_recipe_registry(const std::string& assets_dir);

class Inventory {
public:
    static constexpr int HOTBAR_SIZE = 9;
    static constexpr int BACKPACK_SIZE = 27;
    static constexpr int MAX_STACK = 64;

    explicit Inventory(std::shared_ptr<const BlockRegistry> reg);

    void reset_defaults();
    void reset_survival_defaults();
    void load_from_save(WorldSaveService& save);
    void save_to(WorldSaveService& save) const;

    int selected_hotbar = 0;
    uint16_t selected_block_id() const;
    uint16_t selected_placed_block_id() const;
    int selected_durability() const;

    bool add_item(uint16_t id, int count = 1, int durability = -1);
    int add_item_count(uint16_t id, int count = 1, int durability = -1);
    void set_slot(bool is_hotbar, int idx, uint16_t id, int count, int durability = -1);
    void swap_or_merge(bool a_hotbar, int a_idx, bool b_hotbar, int b_idx);
    bool quick_move(bool from_hotbar, int idx);
    bool damage_selected_tool();
    void consume_selected_one();
    void clear_all();

    int count_item(uint16_t id) const;
    bool consume_item(uint16_t id, int count);

    const std::array<InventorySlot, HOTBAR_SIZE>& hotbar() const { return hotbar_; }
    const std::array<InventorySlot, BACKPACK_SIZE>& backpack() const { return backpack_; }
    const std::vector<uint16_t>& creative_catalog() const { return reg_->placeable_ids; }

    std::vector<uint16_t> creative_items_for_tab(CreativeTab tab, const std::string& search = "") const;
    CraftingResult evaluate_crafting(const std::array<InventorySlot, 9>& grid) const;
    const std::vector<RecipeInfo>& all_recipes() const;
    bool can_craft_recipe(const RecipeInfo& r) const;
    bool craft_recipe(const RecipeInfo& r);

    InventorySlot& slot_mut(bool is_hotbar, int idx);
    const BlockRegistry& registry() const { return *reg_; }

private:
    std::shared_ptr<const BlockRegistry> reg_;
    std::array<InventorySlot, HOTBAR_SIZE> hotbar_{};
    std::array<InventorySlot, BACKPACK_SIZE> backpack_{};
};

} // namespace vox
