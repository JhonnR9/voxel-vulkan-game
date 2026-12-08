# Vulkan Voxel Game (Godot-free C++20 / SDL3 / Vulkan / CMake)

A standalone C++20, SDL3, and Vulkan implementation of the voxel game, reusing the original assets, block/biome registries, world-generation pipeline, greedy meshing + 27-neighbor AO, day/night cycle, water/underwater shaders, inventory, saves, and audio without any dependency on Godot.

## Build & Run

```bash
cmake -B build -G Ninja
cmake --build build
./build/vulkan_voxel_game
```

For a quick headless world-generation & meshing smoke test:

```bash
./build/vulkan_voxel_game --smoke
```
