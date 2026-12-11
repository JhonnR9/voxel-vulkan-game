# Game data registries

The game reads these files from `assets/data` at startup. Keep IDs stable once a save uses them.

## `block_registry.json`

Each entry in `blocks` describes a world block. `id` is the world ID; `durability` controls mining time; `texture_paths` accepts `side`, `top`, and `bottom` PNG paths; `drops_when_hand_broken` controls hand drops; `drop_item_id`, `drop_chance`, `drop_min_count`, and `drop_max_count` describe its drop; and `break_sound` / `step_sound` select sound families. Existing sound families are `grass`, `gravel`, `sand`, `snow`, `wood`, and `stone`.

## `items.json`

Each entry in `items` describes an inventory item with `id`, `name`, `display_name`, `texture`, `max_stack`, `type`, `max_durability`, and `block_id` when it places a block. Item IDs 256–315 are reserved for the existing materials, tools, food, and armor. Placeable block item IDs use `1024 + block_id`; retain those IDs to preserve saves. New item IDs can use another unused value through 4095.

## `recipes.json`

Each recipe has `output_item_id`, `output_count`, and an `ingredients` list. Each ingredient has an `item_id`, zero-based `x` and `y` coordinates in the 3×3 grid, and a `count`. Recipe ingredients and outputs always use inventory item IDs. `requires_crafting_table` is derived at load time: a pattern extending beyond the 2×2 grid requires a table.
