#include "items.h"
#include "game/data_paths.h"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace vox {

static std::vector<ItemDef>& item_storage() {
    static std::vector<ItemDef> items = {
        {item_ids::stick,           "stick",           "Stick",           "stick",           ItemCategory::MATERIAL, 64},
        {item_ids::coal,            "coal",            "Coal",            "coal",            ItemCategory::MATERIAL, 64},
        {item_ids::raw_iron,        "raw_iron",        "Raw Iron",        "raw_iron",        ItemCategory::MATERIAL, 64},
        {item_ids::iron_ingot,      "iron_ingot",      "Iron Ingot",      "iron_ingot",      ItemCategory::MATERIAL, 64},
        {item_ids::raw_gold,        "raw_gold",        "Raw Gold",        "raw_gold",        ItemCategory::MATERIAL, 64},
        {item_ids::gold_ingot,      "gold_ingot",      "Gold Ingot",      "gold_ingot",      ItemCategory::MATERIAL, 64},
        {item_ids::raw_copper,      "raw_copper",      "Raw Copper",      "raw_copper",      ItemCategory::MATERIAL, 64},
        {item_ids::copper_ingot,    "copper_ingot",    "Copper Ingot",    "copper_ingot",    ItemCategory::MATERIAL, 64},
        {item_ids::diamond,         "diamond",         "Diamond",         "diamond",         ItemCategory::MATERIAL, 64},
        {item_ids::flint,           "flint",           "Flint",           "flint",           ItemCategory::MATERIAL, 64},
        {item_ids::leather,         "leather",         "Leather",         "leather",         ItemCategory::MATERIAL, 64},
        {item_ids::bone,            "bone",            "Bone",            "bone",            ItemCategory::MATERIAL, 64},
        {item_ids::string,          "string",          "String",          "string",          ItemCategory::MATERIAL, 64},
        {item_ids::spider_eye,      "spider_eye",      "Spider Eye",      "spider_eye",      ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 2, -1, 0, 3.2f},
        {item_ids::arrow,           "arrow",           "Arrow",           "arrow",           ItemCategory::MATERIAL, 64},

        {item_ids::apple,           "apple",           "Apple",           "apple",           ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 4, -1, 0, 2.4f},
        {item_ids::bread,           "bread",           "Bread",           "bread",           ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 5, -1, 0, 6.0f},
        {item_ids::beef_raw,        "beef_raw",        "Raw Beef",        "beef_raw",        ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 3, -1, 0, 1.8f},
        {item_ids::beef_cooked,     "beef_cooked",     "Steak",           "beef_cooked",     ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 8, -1, 0, 12.8f},
        {item_ids::porkchop_raw,    "porkchop_raw",    "Raw Porkchop",    "porkchop_raw",    ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 3, -1, 0, 1.8f},
        {item_ids::porkchop_cooked, "porkchop_cooked", "Cooked Porkchop", "porkchop_cooked", ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 8, -1, 0, 12.8f},
        {item_ids::mutton_raw,      "mutton_raw",      "Raw Mutton",      "mutton_raw",      ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 2, -1, 0, 1.2f},
        {item_ids::mutton_cooked,   "mutton_cooked",   "Cooked Mutton",   "mutton_cooked",   ItemCategory::FOOD,     64, ToolType::NONE, ToolTier::NONE, 1.0f, 1.0f, 0, 6, -1, 0, 9.6f},

        {item_ids::wood_pickaxe,    "wood_pickaxe",    "Wooden Pickaxe",  "wood_pickaxe",    ItemCategory::TOOL,   1, ToolType::PICKAXE, ToolTier::WOOD,    2.5f, 2.5f, 60},
        {item_ids::wood_axe,        "wood_axe",        "Wooden Axe",      "wood_axe",        ItemCategory::TOOL,   1, ToolType::AXE,     ToolTier::WOOD,    2.5f, 3.5f, 60},
        {item_ids::wood_shovel,     "wood_shovel",     "Wooden Shovel",   "wood_shovel",     ItemCategory::TOOL,   1, ToolType::SHOVEL,  ToolTier::WOOD,    2.5f, 2.0f, 60},
        {item_ids::wood_sword,      "wood_sword",      "Wooden Sword",    "wood_sword",      ItemCategory::WEAPON, 1, ToolType::SWORD,   ToolTier::WOOD,    1.5f, 4.5f, 60},

        {item_ids::stone_pickaxe,   "stone_pickaxe",   "Stone Pickaxe",   "stone_pickaxe",   ItemCategory::TOOL,   1, ToolType::PICKAXE, ToolTier::STONE,   4.0f, 3.0f, 132},
        {item_ids::stone_axe,       "stone_axe",       "Stone Axe",       "stone_axe",       ItemCategory::TOOL,   1, ToolType::AXE,     ToolTier::STONE,   4.0f, 4.5f, 132},
        {item_ids::stone_shovel,    "stone_shovel",    "Stone Shovel",    "stone_shovel",    ItemCategory::TOOL,   1, ToolType::SHOVEL,  ToolTier::STONE,   4.0f, 2.5f, 132},
        {item_ids::stone_sword,     "stone_sword",     "Stone Sword",     "stone_sword",     ItemCategory::WEAPON, 1, ToolType::SWORD,   ToolTier::STONE,   1.5f, 5.5f, 132},

        {item_ids::iron_pickaxe,    "iron_pickaxe",    "Iron Pickaxe",    "iron_pickaxe",    ItemCategory::TOOL,   1, ToolType::PICKAXE, ToolTier::IRON,    6.0f, 3.5f, 251},
        {item_ids::iron_axe,        "iron_axe",        "Iron Axe",        "iron_axe",        ItemCategory::TOOL,   1, ToolType::AXE,     ToolTier::IRON,    6.0f, 5.5f, 251},
        {item_ids::iron_shovel,     "iron_shovel",     "Iron Shovel",     "iron_shovel",     ItemCategory::TOOL,   1, ToolType::SHOVEL,  ToolTier::IRON,    6.0f, 3.0f, 251},
        {item_ids::iron_sword,      "iron_sword",      "Iron Sword",      "iron_sword",      ItemCategory::WEAPON, 1, ToolType::SWORD,   ToolTier::IRON,    1.5f, 6.5f, 251},

        {item_ids::diamond_pickaxe, "diamond_pickaxe", "Diamond Pickaxe", "diamond_pickaxe", ItemCategory::TOOL,   1, ToolType::PICKAXE, ToolTier::DIAMOND, 8.5f, 4.5f, 1562},
        {item_ids::diamond_axe,     "diamond_axe",     "Diamond Axe",     "diamond_axe",     ItemCategory::TOOL,   1, ToolType::AXE,     ToolTier::DIAMOND, 8.5f, 6.5f, 1562},
        {item_ids::diamond_shovel,  "diamond_shovel",  "Diamond Shovel",  "diamond_shovel",  ItemCategory::TOOL,   1, ToolType::SHOVEL,  ToolTier::DIAMOND, 8.5f, 3.5f, 1562},
        {item_ids::diamond_sword,   "diamond_sword",   "Diamond Sword",   "diamond_sword",   ItemCategory::WEAPON, 1, ToolType::SWORD,   ToolTier::DIAMOND, 1.5f, 8.0f, 1562},
        {item_ids::leather_helmet,"leather_helmet","Leather Helmet","leather",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,55,0,0,1},
        {item_ids::leather_chestplate,"leather_chestplate","Leather Chestplate","leather",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,80,0,1,3},
        {item_ids::leather_leggings,"leather_leggings","Leather Leggings","leather",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,75,0,2,2},
        {item_ids::leather_boots,"leather_boots","Leather Boots","leather",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,65,0,3,1},
        {item_ids::iron_helmet,"iron_helmet","Iron Helmet","iron_ingot",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,165,0,0,2},
        {item_ids::iron_chestplate,"iron_chestplate","Iron Chestplate","iron_ingot",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,240,0,1,6},
        {item_ids::iron_leggings,"iron_leggings","Iron Leggings","iron_ingot",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,225,0,2,5},
        {item_ids::iron_boots,"iron_boots","Iron Boots","iron_ingot",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,195,0,3,2},
        {item_ids::diamond_helmet,"diamond_helmet","Diamond Helmet","diamond",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,363,0,0,3},
        {item_ids::diamond_chestplate,"diamond_chestplate","Diamond Chestplate","diamond",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,528,0,1,8},
        {item_ids::diamond_leggings,"diamond_leggings","Diamond Leggings","diamond",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,495,0,2,6},
        {item_ids::diamond_boots,"diamond_boots","Diamond Boots","diamond",ItemCategory::ARMOR,1,ToolType::NONE,ToolTier::NONE,1,1,429,0,3,3},
        {item_ids::chicken_raw,"chicken_raw","Raw Chicken","porkchop_raw",ItemCategory::FOOD,64,ToolType::NONE,ToolTier::NONE,1,1,0,2,-1,0,1.2f},
        {item_ids::chicken_cooked,"chicken_cooked","Cooked Chicken","porkchop_cooked",ItemCategory::FOOD,64,ToolType::NONE,ToolTier::NONE,1,1,0,6,-1,0,7.2f},
        {item_ids::fish_raw,"fish_raw","Raw Fish","mutton_raw",ItemCategory::FOOD,64,ToolType::NONE,ToolTier::NONE,1,1,0,2,-1,0,0.4f},
        {item_ids::fish_cooked,"fish_cooked","Cooked Fish","mutton_cooked",ItemCategory::FOOD,64,ToolType::NONE,ToolTier::NONE,1,1,0,5,-1,0,6.0f},
        {item_ids::mushroom_stew,"mushroom_stew","Mushroom Stew","mutton_cooked",ItemCategory::FOOD,1,ToolType::NONE,ToolTier::NONE,1,1,0,6,-1,0,7.2f},
        {item_ids::wool,"wool","Wool","mutton_raw",ItemCategory::MATERIAL,64},
        {item_ids::empty_bucket,"empty_bucket","Bucket","iron_ingot",ItemCategory::MATERIAL,16},
        {item_ids::water_bucket,"water_bucket","Water Bucket","iron_ingot",ItemCategory::MATERIAL,1},
        {item_ids::lava_bucket,"lava_bucket","Lava Bucket","iron_ingot",ItemCategory::MATERIAL,1},
    };
    return items;
}

const std::vector<ItemDef>& all_items() { return item_storage(); }

bool load_item_registry(const std::string& assets_dir) {
    std::ifstream file(runtime_data_file(assets_dir, "items.json"));
    if (!file) { std::cerr << "Warning: items.json missing; using built-in item defaults\n"; return false; }
    auto root = nlohmann::json::parse(file, nullptr, false);
    if (!root.is_object() || !root.contains("items") || !root["items"].is_array()) {
        std::cerr << "Warning: invalid items.json; using built-in item defaults\n"; return false;
    }
    std::vector<ItemDef> loaded;
    for (const auto& row : root["items"]) {
        if (!row.is_object()) continue;
        ItemDef d;
        const int id = row.value("id", 0);
        if (id < ITEM_ID_BASE || id > 4095) continue;
        d.id = static_cast<uint16_t>(id);
        d.name = row.value("name", std::string{});
        d.display_name = row.value("display_name", d.name);
        d.texture_path = row.value("texture", std::string{});
        d.icon = row.value("icon", std::string{});
        d.category = row.value("type", std::string("material")) == "food" ? ItemCategory::FOOD :
                     row.value("type", std::string("material")) == "tool" ? ItemCategory::TOOL :
                     row.value("type", std::string("material")) == "weapon" ? ItemCategory::WEAPON :
                     row.value("type", std::string("material")) == "armor" ? ItemCategory::ARMOR :
                     row.value("type", std::string("material")) == "block" ? ItemCategory::BLOCK : ItemCategory::MATERIAL;
        auto tool = row.value("tool_type", std::string("none"));
        d.tool_type = tool == "pickaxe" ? ToolType::PICKAXE : tool == "axe" ? ToolType::AXE : tool == "shovel" ? ToolType::SHOVEL : tool == "sword" ? ToolType::SWORD : ToolType::NONE;
        auto tier = row.value("tool_tier", std::string("none"));
        d.tool_tier = tier == "wood" ? ToolTier::WOOD : tier == "stone" ? ToolTier::STONE : tier == "iron" ? ToolTier::IRON : tier == "diamond" ? ToolTier::DIAMOND : ToolTier::NONE;
        d.max_stack = row.value("max_stack", 64);
        d.mining_speed = row.value("mining_speed", 1.0f);
        d.attack_damage = row.value("attack_damage", 1.0f);
        d.max_durability = row.value("max_durability", 0);
        d.food_points = row.value("food_points", 0);
        d.armor_slot = row.value("armor_slot", -1);
        d.armor_points = row.value("armor_points", 0);
        d.saturation_restore = row.value("saturation_restore", 0.0f);
        d.block_id = row.contains("block_id") && row["block_id"].is_number_integer()
            ? static_cast<uint16_t>(row["block_id"].get<int>()) : 0;
        if (!d.name.empty()) loaded.push_back(std::move(d));
    }
    std::sort(loaded.begin(), loaded.end(), [](const ItemDef& a, const ItemDef& b) { return a.id < b.id; });
    for (size_t i = 1; i < loaded.size(); ++i) {
        if (loaded[i - 1].id == loaded[i].id) {
            std::cerr << "Warning: duplicate item ID in items.json; keeping previous registry\n";
            return false;
        }
    }

    // A missing built-in must not discard all custom definitions (especially food).
    static const std::vector<ItemDef> builtin_defaults = item_storage();
    for (const auto& builtin : builtin_defaults) {
        if (builtin.id < ITEM_ID_BASE || builtin.id >= ITEM_ID_BASE + item_ids::COUNT) continue;
        const bool present = std::any_of(loaded.begin(), loaded.end(), [&builtin](const ItemDef& d) {
            return d.id == builtin.id;
        });
        if (!present) loaded.push_back(builtin);
    }
    std::sort(loaded.begin(), loaded.end(), [](const ItemDef& a, const ItemDef& b) { return a.id < b.id; });
    item_storage() = std::move(loaded);
    return true;
}

bool update_item_texture(uint16_t id, const std::string& texture_path) {
    auto& items = item_storage();
    auto it = std::find_if(items.begin(), items.end(), [id](const ItemDef& item) { return item.id == id; });
    if (it == items.end()) return false;
    it->texture_path = texture_path;
    it->icon.clear();
    return true;
}

void upsert_item_def(const ItemDef& item) {
    if (item.id < ITEM_ID_BASE || item.id > 4095 || item.name.empty()) return;
    auto& items = item_storage();
    auto it = std::find_if(items.begin(), items.end(), [&item](const ItemDef& current) {
        return current.id == item.id;
    });
    if (it == items.end()) items.push_back(item);
    else *it = item;
    std::sort(items.begin(), items.end(), [](const ItemDef& a, const ItemDef& b) { return a.id < b.id; });
}

uint16_t block_item_id(uint16_t block_id) {
    for (const auto& item : all_items()) if (item.block_id == block_id && block_id != 0) return item.id;
    return block_id; // legacy saves and unregistered blocks remain readable
}

uint16_t item_placed_block(uint16_t item_id) {
    if (!is_item_id(item_id)) return 0;
    return get_item_def(item_id).block_id;
}

const ItemDef& get_item_def(uint16_t id) {
    static const ItemDef empty{};
    if (!is_item_id(id)) return empty;
    const auto& items = all_items();
    auto it = std::find_if(items.begin(), items.end(), [id](const ItemDef& d) { return d.id == id; });
    return it == items.end() ? empty : *it;
}

std::string item_display_name(uint16_t id, const BlockRegistry& reg) {
    if (id == 0) return "";
    if (is_item_id(id)) return get_item_def(id).display_name;
    return reg.get(id).display_name;
}

std::string item_tooltip(uint16_t id, int durability, const BlockRegistry& reg) {
    if (id == 0) return "";
    if (!is_item_id(id)) return reg.get(id).display_name;
    const auto& def = get_item_def(id);
    std::string tip = def.display_name;
    if (def.category == ItemCategory::FOOD) {
        tip += def.food_points > 0
            ? " (+" + std::to_string(def.food_points) + " hunger, RMB to eat)"
            : " (poisonous, RMB to eat)";
    } else if (def.category == ItemCategory::ARMOR) {
        tip += " (" + std::to_string(def.armor_points) + " armor points, RMB to equip)";
    } else if (def.tool_type == ToolType::SWORD) {
        tip += " (" + std::to_string(int(def.attack_damage)) + " DMG)";
    } else if (def.tool_type != ToolType::NONE) {
        tip += " (" + std::to_string(int(def.mining_speed)) + "x Speed)";
    }
    if (def.max_durability > 0 && durability >= 0) {
        tip += " [" + std::to_string(durability) + "/" + std::to_string(def.max_durability) + "]";
    }
    return tip;
}

int item_max_stack(uint16_t id) {
    if (id == 0) return 0;
    if (is_item_id(id)) return get_item_def(id).max_stack;
    return 64;
}

static bool is_stone_like(uint16_t b) {
    using namespace voxel::block_ids;
    return b == stone || b == deepslate || b == sandstone || b == red_sandstone ||
           b == coal_ore || b == iron_ore || b == gold_ore || b == copper_ore ||
           b == diamond_ore || b == terracotta || b == terracotta_orange ||
           b == ice || b == obsidian;
}

static bool is_wood_like(uint16_t b) {
    using namespace voxel::block_ids;
    return b == oak_log || b == palm_log || b == pine_log || b == birch_log ||
           b == acacia_log || b == jungle_log || b == cherry_log ||
           b == oak_planks || b == palm_planks || b == pine_planks || b == oak_wood;
}

static bool is_dirt_like(uint16_t b) {
    using namespace voxel::block_ids;
    return b == grass || b == dirt || b == sand || b == red_sand ||
           b == snow || b == podzol || b == mud || b == moss_block;
}

float block_hardness(uint16_t block_id, const BlockRegistry& blocks) {
    if (block_id >= blocks.blocks.size() || blocks.get(block_id).name.empty()) return 9999.0f;
    return std::max(0.01f, blocks.get(block_id).hardness);
}

float tool_mining_speed(uint16_t held_id, uint16_t block_id) {
    if (!is_item_id(held_id)) return 1.0f;
    const auto& def = get_item_def(held_id);
    if (def.tool_type == ToolType::PICKAXE && is_stone_like(block_id)) return def.mining_speed;
    if (def.tool_type == ToolType::AXE && is_wood_like(block_id)) return def.mining_speed;
    if (def.tool_type == ToolType::SHOVEL && is_dirt_like(block_id)) return def.mining_speed;
    if (def.tool_type == ToolType::SWORD && (block_id == voxel::block_ids::oak_leaves ||
                                             block_id == voxel::block_ids::tall_grass)) {
        return 2.0f;
    }
    return 1.0f;
}

float weapon_attack_damage(uint16_t held_id) {
    if (!is_item_id(held_id)) return 1.5f;
    return std::max(1.5f, get_item_def(held_id).attack_damage);
}

std::pair<uint16_t, int> block_survival_drop(uint16_t block_id, uint16_t held_id, uint32_t rng, const BlockRegistry& blocks) {
    const BlockDef& def = blocks.get(block_id);
    if (def.name.empty()) return {0, 0};
    const bool hand = !is_item_id(held_id) || get_item_def(held_id).tool_type == ToolType::NONE;
    if (hand && !def.drops_when_hand_broken) return {0, 0};
    const uint32_t chance = static_cast<uint32_t>(std::clamp(def.drop_chance, 0.0f, 1.0f) * 10000.0f);
    if (chance == 0 || (rng % 10000u) >= chance || def.drop_item_id == 0) return {0, 0};
    const int count = def.drop_min_count + static_cast<int>(rng % static_cast<uint32_t>(std::max(1, def.drop_max_count - def.drop_min_count + 1)));
    return {def.drop_item_id, std::max(1, count)};
}

} // namespace vox
