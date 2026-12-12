#pragma once

#include "../world/block_registry.h"
#include "vk_context.h"
#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace vox {

struct TextureArray {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    uint32_t width = 32;
    uint32_t height = 32;
    uint32_t layers = 1;
    uint32_t mip_levels = 1;

    bool load(const VkContext& ctx, const std::string& assets_dir, const BlockRegistry& reg);
    void destroy(const VkContext& ctx);
};

struct BlockIconArray {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    uint32_t size = 64;
    uint32_t layers = 64;

    bool build(const VkContext& ctx, const std::string& assets_dir, const BlockRegistry& reg);
    void destroy(const VkContext& ctx);
};

struct GlyphInfo {
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    float w = 0, h = 0;
    float advance = 0;
    bool valid = false;
};

struct FontAtlas {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    float line_height = 20.0f;
    std::array<GlyphInfo, 256> glyphs{};

    bool load(const VkContext& ctx, const std::string& font_path, float pt_size = 20.0f);
    void destroy(const VkContext& ctx);
    float measure_width(const std::string& text, float scale = 1.0f) const;
};

struct EntityTexture {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;

    bool load(const VkContext& ctx, const std::string& png_path);
    bool load_path(const VkContext& ctx, const std::filesystem::path& png_path);
    void destroy(const VkContext& ctx);
};

} // namespace vox
