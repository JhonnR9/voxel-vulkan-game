#pragma once

#include "world/block_registry.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace studio {

struct StudioItem {
    uint16_t id = 256;
    std::string name;
    std::string display_name;
    std::string texture;
    int max_stack = 64;
    std::string type = "material"; // category
    std::string tool_type = "none";
    std::string tool_tier = "none";
    float mining_speed = 0.0f;
    float attack_damage = 0.0f;
    int max_durability = 0;
    int food_points = 0;
    int armor_slot = 0;
    int armor_points = 0;
    float saturation_restore = 0.0f;
    bool has_block_id = false;
    uint16_t block_id = 0;
};

struct StudioRecipeCell {
    int x = 0;
    int y = 0;
    uint16_t item_id = 0;
    int count = 1;
};

struct StudioRecipe {
    uint16_t output_item_id = 256;
    int output_count = 1;
    std::vector<StudioRecipeCell> ingredients;
    bool requires_crafting_table = false;
};

struct StudioBlock {
    uint16_t id = 0;
    std::string name;
    std::string display_name;
    std::string category = "terrain";
    std::vector<std::string> flags;
    std::string tex_top;
    std::string tex_bottom;
    std::string tex_side;
    std::string path_top;
    std::string path_bottom;
    std::string path_side;
    std::array<float, 4> tint{1.0f, 1.0f, 1.0f, 1.0f};
    float durability = 1.0f;
    bool drops_when_hand_broken = true;
    uint16_t drop_item_id = 0;
    float drop_chance = 1.0f;
    int drop_min_count = 1;
    int drop_max_count = 1;
    std::string break_sound = "block.stone.break";
    std::string step_sound = "block.stone.step";

    bool has_flag(const std::string& f) const;
    void set_flag(const std::string& f, bool enabled);
};

enum class SaveMode : int {
    GENERATE_NEW = 0,     // Default: writes to fixed studio_output/*.json paths without touching originals
    OVERWRITE_ORIGINALS = 1 // Optional: backs up originals with timestamp and overwrites original JSONs
};

struct StudioPaths {
    std::string orig_items;
    std::string orig_recipes;
    std::string orig_blocks;

    std::string out_items;
    std::string out_recipes;
    std::string out_blocks;

    std::string backup_root;
};

struct ValidationResult {
    bool ok = true;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
};

class StudioDataStore {
public:
    static StudioPaths default_paths(const std::string& assets_dir);

    bool load_all(const std::string& assets_dir, std::string& out_error);
    bool load_from_paths(const StudioPaths& paths, const std::string& assets_dir, std::string& out_error);

    ValidationResult validate_all() const;
    bool save_all(SaveMode mode, std::string& out_summary, std::string& out_error);

    // Asset scanning & dynamic categories
    void refresh_texture_lists(const std::string& assets_dir);
    void rebuild_categories();
    void register_item_category(const std::string& cat);
    void register_block_category(const std::string& cat);

    // Lookup helpers
    const StudioItem* find_item(uint16_t id) const;
    StudioItem* find_item_mut(uint16_t id);
    const StudioBlock* find_block(uint16_t id) const;
    StudioBlock* find_block_mut(uint16_t id);
    uint16_t next_free_item_id() const;
    uint16_t next_free_block_id() const;

    // Build runtime BlockRegistry from current in-memory blocks (used for live icons & Biome Editor sync)
    std::shared_ptr<const vox::BlockRegistry> build_runtime_block_registry(const std::string& assets_dir) const;

    const StudioPaths& paths() const { return paths_; }
    const std::string& assets_dir() const { return assets_dir_; }
    std::vector<StudioItem>& items() { return items_; }
    const std::vector<StudioItem>& items() const { return items_; }
    std::vector<StudioRecipe>& recipes() { return recipes_; }
    const std::vector<StudioRecipe>& recipes() const { return recipes_; }
    std::vector<StudioBlock>& blocks() { return blocks_; }
    const std::vector<StudioBlock>& blocks() const { return blocks_; }

    const std::vector<std::string>& item_categories() const { return item_categories_; }
    const std::vector<std::string>& block_categories() const { return block_categories_; }
    const std::vector<std::string>& available_item_textures() const { return item_textures_; }
    const std::vector<std::string>& available_block_textures() const { return block_textures_; }

    bool dirty_items = false;
    bool dirty_recipes = false;
    bool dirty_blocks = false;
    bool any_dirty() const { return dirty_items || dirty_recipes || dirty_blocks; }

private:
    StudioPaths paths_{};
    std::string assets_dir_;
    std::vector<StudioItem> items_;
    std::vector<StudioRecipe> recipes_;
    std::vector<StudioBlock> blocks_;
    std::vector<std::string> item_categories_;
    std::vector<std::string> block_categories_;
    std::vector<std::string> item_textures_;
    std::vector<std::string> block_textures_;

    static bool write_json_atomic(const std::string& path, const std::string& content, std::string& out_err);
    std::string serialize_items_json() const;
    std::string serialize_recipes_json() const;
    std::string serialize_blocks_json() const;
};

} // namespace studio
