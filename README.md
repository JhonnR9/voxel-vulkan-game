# Vulkan Voxel Game (C++20 / SDL3 / Vulkan / CMake)

A standalone C++20, SDL3, and Vulkan implementation of the voxel game, reusing the original assets, block/biome registries, world-generation pipeline, greedy meshing + 27-neighbor AO, day/night cycle, water/underwater shaders, inventory, saves, and audio — supporting both **Linux** and **Windows (Visual Studio)**.

## Build & Run

### Linux (Ninja)

```bash
cmake -B build -G Ninja
cmake --build build
./build/vulkan_voxel_game
```

For a quick headless world-generation & meshing smoke test:

```bash
./build/vulkan_voxel_game --smoke
```

### Windows (Visual Studio + vcpkg)

Requirements:
- **Visual Studio 2022** (or newer) with *Desktop development with C++*
- **Vulkan SDK** (provides `Vulkan::Vulkan` and `glslc.exe`)
- **vcpkg** dependencies:
  ```powershell
  vcpkg install sdl3 sdl3-ttf libpng glm nlohmann-json
  ```

VGenerate the isual Studio solution (`.sln`) and build:

```powershell
cmake -B build-vs -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build-vs --config Release
```

You can also open `build-vs/vulkan_voxel_game.sln` directly in Visual Studio and press **F5** (`vulkan_voxel_game` is configured as the startup project with `VS_DEBUGGER_WORKING_DIRECTORY` pointing to the output folder).

---

## FSR 4 Loader (Linux & Windows)

The upscaler backend in `src/render/fsr4_loader.cpp` (`FSR4Backend::load_library`) loads the AMD FidelityFX FSR 4 Vulkan library dynamically at runtime (no static link dependency):

- **Linux**: loads `amd_fidelityfx_upscaler_vk.so` via `dlopen` / `dlsym` / `dlclose`.
- **Windows**: loads `amd_fidelityfx_upscaler_vk.dll` via `LoadLibraryA` / `GetProcAddress` / `FreeLibrary`.

Both prebuilt libraries are located in `third_party/fsr4/lib/`:
- `third_party/fsr4/lib/amd_fidelityfx_upscaler_vk.so` (Linux)
- `third_party/fsr4/lib/amd_fidelityfx_upscaler_vk.dll` (Windows, from FidelityFX SDK `Kits/FidelityFX/signedbin/`)

During the CMake build, the post-build step automatically copies the matching library (`amd_fidelityfx_upscaler_vk.so` or `amd_fidelityfx_upscaler_vk.dll`), `assets/`, and compiled `shaders/` into the executable's output directory (`$<TARGET_FILE_DIR:vulkan_voxel_game>`).

At startup, `FSR4Backend::load_library()` searches in order:
1. `./amd_fidelityfx_upscaler_vk.dll` (or `.so` on Linux)
2. `amd_fidelityfx_upscaler_vk.dll` (or `.so` on Linux) via OS library search paths
3. `GAME_FSR4_LIB` (fallback path to `third_party/fsr4/lib/...` injected by CMake)

If the library is missing or the GPU/driver does not meet FSR 4 Vulkan requirements, the renderer automatically falls back to the built-in TAAU upscaler without crashing.

## Engine Studio data editors

The Items, Recipes, and Block Registry editors save generated JSONs under `assets/data/studio_output/`. Those files are active overrides: the Studio reloads them and the game loads them ahead of the base JSONs. The Biome editor saves `biome_registry.json` directly and syncs the runtime asset copy. The optional overwrite mode still creates backups before updating the base JSONs.

## Optional NVIDIA DLAA (Windows)

DLAA is an optional Streamline integration and is never required to start the game. On Windows, CMake automatically uses a single `third_party/streamline-sdk-*/` SDK; alternatively, set `-DSTREAMLINE_ROOT=<Streamline SDK directory>`. Matching-architecture runtime DLLs are copied to the build output when present, including the optional `NvLowLatencyVk.dll` helper when the SDK provides it. Otherwise, provide `sl.interposer.dll`, `sl.common.dll`, and `nvngx_dlss.dll` beside the executable, plus `sl.common.dll` and `sl.dlss.dll` in the executable's `plugins` folder; include `NvLowLatencyVk.dll` there if supplied by the SDK, together with any licensed runtime files. Without a compatible SDK/runtime or supported NVIDIA GPU/driver, DLAA is unavailable and the existing built-in AA modes remain usable. The checked-in `streamline-sdk-v2.14.16-aarch64` payload contains ARM64 DLLs and cannot run with the project's x64 Windows build; obtain an x64 Streamline SDK/runtime to test DLAA on this configuration.

The Vulkan integration uses Streamline's manual device-registration path. It creates the native Vulkan instance and device first, then registers the device with `slSetVulkanInfo`; it does not replace `vkCreateDevice` or require proxy DLLs. Supported Streamline device extensions are added only when they are exposed by the selected GPU.

The graphics settings separate antialiasing backend (disabled, FSR 3/TAAU, FSR 4, or DLSS/DLAA) from upscale level (native/DLAA, Quality, Balanced, Performance, Ultra Performance). These choices are saved independently.
