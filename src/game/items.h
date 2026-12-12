#pragma once

#include "../world/block_registry.h"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace vox {

inline constexpr uint16_t ITEM_ID_BASE = 256;

enum class ItemCategory : uint8_t {
    MATERIAL = 0,
    FOOD = 1,
    TOOL = 2,
    WEAPON = 3,
    ARMOR = 4,
    BLOCK = 5
};

enum class ToolType : uint8_t {
    NONE = 0,
    PICKAXE = 1,
    AXE = 2,
    SHOVEL = 3,
    SWORD = 4
};

enum class ToolTier : uint8_t {
    NONE = 0,
    WOOD = 1,
    STONE = 2,
    IRON = 3,
    DIAMOND = 4
};

struct ItemDef {
    uint16_t id = 0;
    std::string name;
    std::string display_name;
    std::string icon; // filename without .png in assets/textures/items/
    ItemCategory category = ItemCategory::MATERIAL;
    int max_stack = 64;
    ToolType tool_type = ToolType::NONE;
    ToolTier tool_tier = ToolTier::NONE;
    float mining_speed = 1.0f;
    float attack_damage = 1.0f;
    int max_durability = 0;
    int food_points = 0; // >0 for edible food
    int armor_slot = -1; // helmet, chest, legs, boots
    int armor_points = 0;
    float saturation_restore = 0.0f;
    std::string texture_path;
    uint16_t block_id = 0;
};

namespace item_ids {
inline constexpr uint16_t stick           = ITEM_ID_BASE + 0;
inline constexpr uint16_t coal            = ITEM_ID_BASE + 1;
inline constexpr uint16_t raw_iron        = ITEM_ID_BASE + 2;
inline constexpr uint16_t iron_ingot      = ITEM_ID_BASE + 3;
inline constexpr uint16_t raw_gold        = ITEM_ID_BASE + 4;
inline constexpr uint16_t gold_ingot      = ITEM_ID_BASE + 5;
inline constexpr uint16_t raw_copper      = ITEM_ID_BASE + 6;
inline constexpr uint16_t copper_ingot    = ITEM_ID_BASE + 7;
inline constexpr uint16_t diamond         = ITEM_ID_BASE + 8;
inline constexpr uint16_t flint           = ITEM_ID_BASE + 9;
inline constexpr uint16_t leather         = ITEM_ID_BASE + 10;
inline constexpr uint16_t bone            = ITEM_ID_BASE + 11;
inline constexpr uint16_t string          = ITEM_ID_BASE + 12;
inline constexpr uint16_t spider_eye      = ITEM_ID_BASE + 13;
inline constexpr uint16_t arrow           = ITEM_ID_BASE + 14;

inline constexpr uint16_t apple           = ITEM_ID_BASE + 15;
inline constexpr uint16_t bread           = ITEM_ID_BASE + 16;
inline constexpr uint16_t beef_raw        = ITEM_ID_BASE + 17;
inline constexpr uint16_t beef_cooked     = ITEM_ID_BASE + 18;
inline constexpr uint16_t porkchop_raw    = ITEM_ID_BASE + 19;
inline constexpr uint16_t porkchop_cooked = ITEM_ID_BASE + 20;
inline constexpr uint16_t mutton_raw      = ITEM_ID_BASE + 21;
inline constexpr uint16_t mutton_cooked   = ITEM_ID_BASE + 22;

inline constexpr uint16_t wood_pickaxe    = ITEM_ID_BASE + 23;
inline constexpr uint16_t wood_axe        = ITEM_ID_BASE + 24;
inline constexpr uint16_t wood_shovel     = ITEM_ID_BASE + 25;
inline constexpr uint16_t wood_sword      = ITEM_ID_BASE + 26;

inline constexpr uint16_t stone_pickaxe   = ITEM_ID_BASE + 27;
inline constexpr uint16_t stone_axe       = ITEM_ID_BASE + 28;
inline constexpr uint16_t stone_shovel    = ITEM_ID_BASE + 29;
inline constexpr uint16_t stone_sword     = ITEM_ID_BASE + 30;

inline constexpr uint16_t iron_pickaxe    = ITEM_ID_BASE + 31;
inline constexpr uint16_t iron_axe        = ITEM_ID_BASE + 32;
inline constexpr uint16_t iron_shovel     = ITEM_ID_BASE + 33;
inline constexpr uint16_t iron_sword      = ITEM_ID_BASE + 34;

inline constexpr uint16_t diamond_pickaxe = ITEM_ID_BASE + 35;
inline constexpr uint16_t diamond_axe     = ITEM_ID_BASE + 36;
inline constexpr uint16_t diamond_shovel  = ITEM_ID_BASE + 37;
inline constexpr uint16_t diamond_sword   = ITEM_ID_BASE + 38;
inline constexpr uint16_t leather_helmet = ITEM_ID_BASE + 39;
inline constexpr uint16_t leather_chestplate = ITEM_ID_BASE + 40;
inline constexpr uint16_t leather_leggings = ITEM_ID_BASE + 41;
inline constexpr uint16_t leather_boots = ITEM_ID_BASE + 42;
inline constexpr uint16_t iron_helmet = ITEM_ID_BASE + 43;
inline constexpr uint16_t iron_chestplate = ITEM_ID_BASE + 44;
inline constexpr uint16_t iron_leggings = ITEM_ID_BASE + 45;
inline constexpr uint16_t iron_boots = ITEM_ID_BASE + 46;
inline constexpr uint16_t diamond_helmet = ITEM_ID_BASE + 47;
inline constexpr uint16_t diamond_chestplate = ITEM_ID_BASE + 48;
inline constexpr uint16_t diamond_leggings = ITEM_ID_BASE + 49;
inline constexpr uint16_t diamond_boots = ITEM_ID_BASE + 50;
inline constexpr uint16_t chicken_raw = ITEM_ID_BASE + 51;
inline constexpr uint16_t chicken_cooked = ITEM_ID_BASE + 52;
inline constexpr uint16_t fish_raw = ITEM_ID_BASE + 53;
inline constexpr uint16_t fish_cooked = ITEM_ID_BASE + 54;
inline constexpr uint16_t mushroom_stew = ITEM_ID_BASE + 55;
inline constexpr uint16_t wool = ITEM_ID_BASE + 56;

inline constexpr uint16_t empty_bucket = ITEM_ID_BASE + 57;
inline constexpr uint16_t water_bucket = ITEM_ID_BASE + 58;
inline constexpr uint16_t lava_bucket = ITEM_ID_BASE + 59;
inline constexpr uint16_t COUNT           = 60;
} // namespace item_ids

uint16_t block_item_id(uint16_t block_id);
uint16_t item_placed_block(uint16_t item_id);

const std::vector<ItemDef>& all_items();
bool load_item_registry(const std::string& assets_dir);
bool update_item_texture(uint16_t id, const std::string& texture_path);
void upsert_item_def(const ItemDef& item);
inline bool is_item_id(uint16_t id) {
    if (id >= ITEM_ID_BASE && id < ITEM_ID_BASE + item_ids::COUNT) return true;
    const auto& items = all_items();
    for (const auto& item : items) if (item.id == id) return true;
    return false;
}
const ItemDef& get_item_def(uint16_t id);
std::string item_display_name(uint16_t id, const BlockRegistry& reg);
std::string item_tooltip(uint16_t id, int durability, const BlockRegistry& reg);
int item_max_stack(uint16_t id);

float block_hardness(uint16_t block_id, const BlockRegistry& blocks);
float tool_mining_speed(uint16_t held_id, uint16_t block_id);
float weapon_attack_damage(uint16_t held_id);
std::pair<uint16_t, int> block_survival_drop(uint16_t block_id, uint16_t held_id, uint32_t rng, const BlockRegistry& blocks);

} // namespace vox
