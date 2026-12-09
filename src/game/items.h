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
    WEAPON = 3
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
    int heal_hp = 0; // >0 for edible food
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

inline constexpr uint16_t COUNT           = 39;
} // namespace item_ids

inline bool is_item_id(uint16_t id) {
    return id >= ITEM_ID_BASE && id < ITEM_ID_BASE + item_ids::COUNT;
}

const std::vector<ItemDef>& all_items();
const ItemDef& get_item_def(uint16_t id);
std::string item_display_name(uint16_t id, const BlockRegistry& reg);
std::string item_tooltip(uint16_t id, int durability, const BlockRegistry& reg);
int item_max_stack(uint16_t id);

float block_hardness(uint16_t block_id);
float tool_mining_speed(uint16_t held_id, uint16_t block_id);
float weapon_attack_damage(uint16_t held_id);
std::pair<uint16_t, int> block_survival_drop(uint16_t block_id, uint16_t held_id, uint32_t rng);

} // namespace vox
