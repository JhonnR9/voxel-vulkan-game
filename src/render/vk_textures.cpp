#include "vk_textures.h"
#include "../game/items.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <png.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>

namespace vox {
namespace {

bool load_png_rgba(const std::filesystem::path& path, uint32_t& out_w, uint32_t& out_h, std::vector<uint8_t>& out_pixels) {
#ifdef _WIN32
    FILE* fp = _wfopen(path.c_str(), L"rb");
#else
    FILE* fp = std::fopen(path.c_str(), "rb");
#endif
    if (!fp) return false;

    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (!png) { std::fclose(fp); return false; }
    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, nullptr, nullptr); std::fclose(fp); return false; }

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        std::fclose(fp);
        return false;
    }

    png_init_io(png, fp);
    png_read_info(png, info);

    out_w = png_get_image_width(png, info);
    out_h = png_get_image_height(png, info);
    png_byte color_type = png_get_color_type(png, info);
    png_byte bit_depth = png_get_bit_depth(png, info);

    if (bit_depth == 16) png_set_strip_16(png);
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);

    png_read_update_info(png, info);

    out_pixels.resize(size_t(out_w) * out_h * 4);
    std::vector<png_bytep> rows(out_h);
    for (uint32_t y = 0; y < out_h; ++y) {
        rows[y] = out_pixels.data() + size_t(y) * out_w * 4;
    }
    png_read_image(png, rows.data());
    png_destroy_read_struct(&png, &info, nullptr);
    std::fclose(fp);
    return true;
}

std::vector<uint8_t> resize_nearest(const std::vector<uint8_t>& src, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh) {
    if (sw == dw && sh == dh) return src;
    std::vector<uint8_t> dst(size_t(dw) * dh * 4);
    for (uint32_t y = 0; y < dh; ++y) {
        uint32_t sy = std::min(sh - 1, y * sh / dh);
        for (uint32_t x = 0; x < dw; ++x) {
            uint32_t sx = std::min(sw - 1, x * sw / dw);
            std::memcpy(&dst[(y * dw + x) * 4], &src[(sy * sw + sx) * 4], 4);
        }
    }
    return dst;
}

} // namespace

bool TextureArray::load(const VkContext& ctx, const std::string& assets_dir, const BlockRegistry& reg) {
    layers = std::max<uint32_t>(1, uint32_t(reg.texture_names.size()));
    width = 32;
    height = 32;
    mip_levels = 1 + uint32_t(std::floor(std::log2(std::max(width, height))));

    const VkDeviceSize layer_bytes = VkDeviceSize(width) * height * 4;
    const VkDeviceSize total_bytes = layer_bytes * layers;
    VkBufferAlloc staging = ctx.create_buffer(
        total_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

    uint8_t* mapped = nullptr;
    vkMapMemory(ctx.device, staging.memory, 0, total_bytes, 0, reinterpret_cast<void**>(&mapped));

    for (uint32_t i = 0; i < layers; ++i) {
        uint8_t* dst = mapped + layer_bytes * i;
        std::string name = i < reg.texture_names.size() ? reg.texture_names[i] : "";
        std::string texture_path = i < reg.texture_paths.size() ? reg.texture_paths[i] : "";
        if (texture_path.empty() && !name.empty()) texture_path = "textures/blocks/" + name + ".png";
        if (texture_path.rfind("assets/", 0) == 0) texture_path.erase(0, 7);
        const bool texture_absolute = (!texture_path.empty() && texture_path.front() == '/') ||
            (texture_path.size() > 2 && texture_path[1] == ':') || texture_path.rfind("\\\\", 0) == 0;
        if (!texture_absolute) texture_path = assets_dir + "/" + texture_path;
        std::vector<uint8_t> pixels;
        uint32_t pw = 0, ph = 0;
        if (!name.empty() && load_png_rgba(std::filesystem::u8path(texture_path), pw, ph, pixels)) {
            auto scaled = resize_nearest(pixels, pw, ph, width, height);
            std::memcpy(dst, scaled.data(), layer_bytes);
        } else {
            // Magenta fallback
            for (size_t p = 0; p < width * height; ++p) {
                dst[p * 4 + 0] = 255;
                dst[p * 4 + 1] = 0;
                dst[p * 4 + 2] = 255;
                dst[p * 4 + 3] = 255;
            }
        }
    }
    vkUnmapMemory(ctx.device, staging.memory);

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {width, height, 1};
    ici.mipLevels = mip_levels;
    ici.arrayLayers = layers;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device, &ici, nullptr, &image) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(ctx.device, image, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = ctx.find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkAllocateMemory(ctx.device, &mai, nullptr, &memory);
    vkBindImageMemory(ctx.device, image, memory, 0);

    ctx.transition_image_layout(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mip_levels, layers);

    {
        VkCommandBuffer cmd = ctx.begin_single_time_commands();
        std::vector<VkBufferImageCopy> regions(layers);
        for (uint32_t i = 0; i < layers; ++i) {
            regions[i].bufferOffset = layer_bytes * i;
            regions[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, i, 1};
            regions[i].imageExtent = {width, height, 1};
        }
        vkCmdCopyBufferToImage(cmd, staging.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers, regions.data());
        ctx.end_single_time_commands(cmd);
    }

    ctx.destroy_buffer(staging);

    // Generate mipmaps per layer
    {
        VkCommandBuffer cmd = ctx.begin_single_time_commands();
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.image = image;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = layers;
        barrier.subresourceRange.levelCount = 1;

        int32_t mw = int32_t(width);
        int32_t mh = int32_t(height);
        for (uint32_t m = 1; m < mip_levels; ++m) {
            barrier.subresourceRange.baseMipLevel = m - 1;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                 0, nullptr, 0, nullptr, 1, &barrier);

            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, layers};
            blit.srcOffsets[1] = {mw, mh, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, layers};
            blit.dstOffsets[1] = {std::max(1, mw / 2), std::max(1, mh / 2), 1};
            vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                                 0, nullptr, 0, nullptr, 1, &barrier);

            mw = std::max(1, mw / 2);
            mh = std::max(1, mh / 2);
        }
        barrier.subresourceRange.baseMipLevel = mip_levels - 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &barrier);
        ctx.end_single_time_commands(cmd);
    }

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mip_levels, 0, layers};
    if (vkCreateImageView(ctx.device, &ivci, nullptr, &view) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = float(mip_levels);
    sci.anisotropyEnable = VK_TRUE;
    sci.maxAnisotropy = 8.0f;
    return vkCreateSampler(ctx.device, &sci, nullptr, &sampler) == VK_SUCCESS;
}

void TextureArray::destroy(const VkContext& ctx) {
    if (sampler != VK_NULL_HANDLE) vkDestroySampler(ctx.device, sampler, nullptr);
    if (view != VK_NULL_HANDLE) vkDestroyImageView(ctx.device, view, nullptr);
    if (image != VK_NULL_HANDLE) vkDestroyImage(ctx.device, image, nullptr);
    if (memory != VK_NULL_HANDLE) vkFreeMemory(ctx.device, memory, nullptr);
    sampler = VK_NULL_HANDLE;
    view = VK_NULL_HANDLE;
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

bool BlockIconArray::build(const VkContext& ctx, const std::string& assets_dir, const BlockRegistry& reg) {
    // Load raw block textures keyed by layer index
    struct Img {
        uint32_t w = 1, h = 1;
        std::vector<uint8_t> px{255, 0, 255, 255};
    };
    std::vector<Img> src_imgs(reg.texture_names.size());
    for (size_t i = 0; i < reg.texture_names.size(); ++i) {
        if (reg.texture_names[i].empty()) continue;
        std::string texture_path = i < reg.texture_paths.size() ? reg.texture_paths[i] : "";
        if (texture_path.empty()) texture_path = "textures/blocks/" + reg.texture_names[i] + ".png";
        if (texture_path.rfind("assets/", 0) == 0) texture_path.erase(0, 7);
        const bool texture_absolute = (!texture_path.empty() && texture_path.front() == '/') ||
            (texture_path.size() > 2 && texture_path[1] == ':') || texture_path.rfind("\\\\", 0) == 0;
        if (!texture_absolute) texture_path = assets_dir + "/" + texture_path;
        uint32_t pw = 0, ph = 0;
        std::vector<uint8_t> pix;
        if (load_png_rgba(std::filesystem::u8path(texture_path), pw, ph, pix)) {
            src_imgs[i] = {pw, ph, std::move(pix)};
        }
    }

    uint16_t max_id = 0;
    for (const auto& b : reg.blocks) {
        if (b.id > max_id && !b.name.empty()) max_id = b.id;
    }
    uint32_t max_item_id = ITEM_ID_BASE + item_ids::COUNT - 1;
    for (const auto& item : all_items()) max_item_id = std::max(max_item_id, uint32_t(item.id));
    layers = std::max<uint32_t>({64u, uint32_t(max_id) + 1u, max_item_id + 1u});
    size = 64;

    const VkDeviceSize layer_bytes = VkDeviceSize(size) * size * 4;
    const VkDeviceSize total_bytes = layer_bytes * layers;
    VkBufferAlloc staging = ctx.create_buffer(
        total_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

    uint8_t* mapped = nullptr;
    vkMapMemory(ctx.device, staging.memory, 0, total_bytes, 0, reinterpret_cast<void**>(&mapped));
    std::memset(mapped, 0, total_bytes);

    auto paint_face = [&](uint8_t* dst, const Img& src, Vec2 origin, Vec2 u_axis, Vec2 v_axis, Color tint, float shade) {
        float det = u_axis.x * v_axis.y - u_axis.y * v_axis.x;
        if (std::abs(det) < 1e-6f) return;
        for (uint32_t y = 0; y < size; ++y) {
            for (uint32_t x = 0; x < size; ++x) {
                Vec2 off(float(x) + 0.5f - origin.x, float(y) + 0.5f - origin.y);
                float u = (off.x * v_axis.y - off.y * v_axis.x) / det;
                float v = (u_axis.x * off.y - u_axis.y * off.x) / det;
                if (u < 0.0f || u >= 1.0f || v < 0.0f || v >= 1.0f) continue;
                uint32_t sx = std::min(uint32_t(u * src.w), src.w - 1);
                uint32_t sy = std::min(uint32_t(v * src.h), src.h - 1);
                const uint8_t* sp = &src.px[(sy * src.w + sx) * 4];
                float sa = (sp[3] / 255.0f) * tint.a;
                if (sa <= 0.0f) continue;
                float sr = (sp[0] / 255.0f) * tint.r * shade;
                float sg = (sp[1] / 255.0f) * tint.g * shade;
                float sb = (sp[2] / 255.0f) * tint.b * shade;

                uint8_t* dp = &dst[(y * size + x) * 4];
                float da = dp[3] / 255.0f;
                float dr = dp[0] / 255.0f;
                float dg = dp[1] / 255.0f;
                float db = dp[2] / 255.0f;

                float out_a = sa + da * (1.0f - sa);
                if (out_a > 0.0f) {
                    float out_r = (sr * sa + dr * da * (1.0f - sa)) / out_a;
                    float out_g = (sg * sa + dg * da * (1.0f - sa)) / out_a;
                    float out_b = (sb * sa + db * da * (1.0f - sa)) / out_a;
                    dp[0] = uint8_t(std::clamp(out_r, 0.0f, 1.0f) * 255.0f);
                    dp[1] = uint8_t(std::clamp(out_g, 0.0f, 1.0f) * 255.0f);
                    dp[2] = uint8_t(std::clamp(out_b, 0.0f, 1.0f) * 255.0f);
                    dp[3] = uint8_t(std::clamp(out_a, 0.0f, 1.0f) * 255.0f);
                }
            }
        }
    };

    for (uint32_t id = 1; id < layers; ++id) {
        const BlockDef& b = reg.get(uint16_t(id));
        if (b.name.empty()) continue;
        uint8_t* dst = mapped + layer_bytes * id;

        int side_l = b.tex_layers[static_cast<size_t>(CubeFace::F)];
        int top_l = b.tex_layers[static_cast<size_t>(CubeFace::U)];
        const Img& side_img = (side_l >= 0 && side_l < int(src_imgs.size())) ? src_imgs[side_l] : Img{};
        const Img& top_img = (top_l >= 0 && top_l < int(src_imgs.size())) ? src_imgs[top_l] : side_img;

        if (b.crossed) {
            paint_face(dst, side_img, {8.0f, 8.0f}, {48.0f, 0.0f}, {0.0f, 48.0f}, b.tint, 1.0f);
        } else {
            // Exact isometric 3D cube projection from block_icon_cache.gd
            paint_face(dst, top_img, {30.0f, 5.0f}, {28.0f, 12.0f}, {-23.0f, 13.0f}, b.tint, 1.0f);
            paint_face(dst, side_img, {7.0f, 18.0f}, {28.0f, 12.0f}, {0.0f, 29.0f}, b.tint, 0.72f);
            paint_face(dst, side_img, {35.0f, 30.0f}, {23.0f, -13.0f}, {0.0f, 29.0f}, b.tint, 0.90f);
        }
    }

    // Copy 3D isometric cube icons for block items, and paint 2D item icons for non-block items
    for (const auto& idef : all_items()) {
        if (idef.id >= layers) continue;
        if (idef.category == ItemCategory::BLOCK && idef.block_id != 0 && idef.block_id < layers) {
            std::memcpy(mapped + layer_bytes * idef.id, mapped + layer_bytes * idef.block_id, layer_bytes);
            continue;
        }
        uint32_t iw = 0, ih = 0;
        std::vector<uint8_t> ipix;
        const std::string item_texture = !idef.texture_path.empty() ? idef.texture_path : ("textures/items/" + idef.icon + ".png");
        std::string item_texture_path = item_texture;
        if (item_texture_path.rfind("assets/", 0) == 0) item_texture_path.erase(0, 7);
        const bool item_texture_absolute = (!item_texture_path.empty() && item_texture_path.front() == '/') ||
            (item_texture_path.size() > 2 && item_texture_path[1] == ':') || item_texture_path.rfind("\\\\", 0) == 0;
        if (!item_texture_absolute) item_texture_path = assets_dir + "/" + item_texture_path;
        if (load_png_rgba(std::filesystem::u8path(item_texture_path), iw, ih, ipix) && iw > 0 && ih > 0) {
            Img item_img{iw, ih, std::move(ipix)};
            uint8_t* dst = mapped + layer_bytes * idef.id;
            paint_face(dst, item_img, {4.0f, 4.0f}, {56.0f, 0.0f}, {0.0f, 56.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, 1.0f);
        }
    }
    vkUnmapMemory(ctx.device, staging.memory);

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {size, size, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = layers;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device, &ici, nullptr, &image) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(ctx.device, image, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = ctx.find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkAllocateMemory(ctx.device, &mai, nullptr, &memory);
    vkBindImageMemory(ctx.device, image, memory, 0);

    ctx.transition_image_layout(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, layers);
    {
        VkCommandBuffer cmd = ctx.begin_single_time_commands();
        std::vector<VkBufferImageCopy> regions(layers);
        for (uint32_t i = 0; i < layers; ++i) {
            regions[i].bufferOffset = layer_bytes * i;
            regions[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, i, 1};
            regions[i].imageExtent = {size, size, 1};
        }
        vkCmdCopyBufferToImage(cmd, staging.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layers, regions.data());
        ctx.end_single_time_commands(cmd);
    }
    ctx.transition_image_layout(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, layers);
    ctx.destroy_buffer(staging);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
    if (vkCreateImageView(ctx.device, &ivci, nullptr, &view) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return vkCreateSampler(ctx.device, &sci, nullptr, &sampler) == VK_SUCCESS;
}

void BlockIconArray::destroy(const VkContext& ctx) {
    if (sampler != VK_NULL_HANDLE) vkDestroySampler(ctx.device, sampler, nullptr);
    if (view != VK_NULL_HANDLE) vkDestroyImageView(ctx.device, view, nullptr);
    if (image != VK_NULL_HANDLE) vkDestroyImage(ctx.device, image, nullptr);
    if (memory != VK_NULL_HANDLE) vkFreeMemory(ctx.device, memory, nullptr);
    sampler = VK_NULL_HANDLE;
    view = VK_NULL_HANDLE;
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

bool FontAtlas::load(const VkContext& ctx, const std::string& font_path, float pt_size) {
    if (!TTF_WasInit() && !TTF_Init()) {
        std::cerr << "TTF_Init failed: " << SDL_GetError() << "\n";
        return false;
    }
    constexpr float OVERSAMPLE = 2.0f;
    TTF_Font* font = TTF_OpenFont(font_path.c_str(), pt_size * OVERSAMPLE);
    if (!font) {
        std::cerr << "TTF_OpenFont failed (" << font_path << "): " << SDL_GetError() << "\n";
        return false;
    }

    glyphs = {};
    line_height = float(TTF_GetFontHeight(font)) / OVERSAMPLE;
    constexpr uint32_t ATLAS_W = 1024;
    constexpr uint32_t ATLAS_H = 512;
    constexpr uint32_t MIP_LEVELS = 3;
    constexpr uint32_t PAD = 8;

    // Fill RGB with white and alpha=0 so linear/mipmap filtering never introduces dark halos.
    std::vector<uint8_t> atlas(size_t(ATLAS_W) * ATLAS_H * 4);
    for (size_t i = 0; i < atlas.size(); i += 4) {
        atlas[i + 0] = 255;
        atlas[i + 1] = 255;
        atlas[i + 2] = 255;
        atlas[i + 3] = 0;
    }

    uint32_t pen_x = PAD, pen_y = PAD, row_h = 0;
    SDL_Color white{255, 255, 255, 255};

    for (int ch = 32; ch < 256; ++ch) {
        if (ch >= 127 && ch < 160) continue;
        SDL_Surface* surf = TTF_RenderGlyph_Blended(font, Uint32(ch), white);
        if (!surf) continue;
        SDL_Surface* rgba = SDL_ConvertSurface(surf, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(surf);
        if (!rgba) continue;

        uint32_t gw = uint32_t(rgba->w);
        uint32_t gh = uint32_t(rgba->h);
        if (pen_x + gw + PAD >= ATLAS_W) {
            pen_x = PAD;
            pen_y += row_h + PAD;
            row_h = 0;
        }
        if (pen_y + gh + PAD < ATLAS_H) {
            const uint8_t* src = static_cast<const uint8_t*>(rgba->pixels);
            for (uint32_t y = 0; y < gh; ++y) {
                const uint8_t* src_row = src + y * rgba->pitch;
                uint8_t* dst_row = &atlas[((pen_y + y) * ATLAS_W + pen_x) * 4];
                for (uint32_t x = 0; x < gw; ++x) {
                    dst_row[x * 4 + 0] = 255;
                    dst_row[x * 4 + 1] = 255;
                    dst_row[x * 4 + 2] = 255;
                    dst_row[x * 4 + 3] = src_row[x * 4 + 3];
                }
            }
            GlyphInfo& g = glyphs[size_t(ch)];
            g.u0 = float(pen_x) / ATLAS_W;
            g.v0 = float(pen_y) / ATLAS_H;
            g.u1 = float(pen_x + gw) / ATLAS_W;
            g.v1 = float(pen_y + gh) / ATLAS_H;
            g.w = float(gw) / OVERSAMPLE;
            g.h = float(gh) / OVERSAMPLE;
            g.advance = float(gw) / OVERSAMPLE;
            g.valid = true;

            pen_x += gw + PAD;
            row_h = std::max(row_h, gh);
        }
        SDL_DestroySurface(rgba);
    }
    TTF_CloseFont(font);

    const VkDeviceSize size = VkDeviceSize(ATLAS_W) * ATLAS_H * 4;
    VkBufferAlloc staging = ctx.create_buffer(
        size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    vkMapMemory(ctx.device, staging.memory, 0, size, 0, &mapped);
    std::memcpy(mapped, atlas.data(), size);
    vkUnmapMemory(ctx.device, staging.memory);

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {ATLAS_W, ATLAS_H, 1};
    ici.mipLevels = MIP_LEVELS;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device, &ici, nullptr, &image) != VK_SUCCESS) {
        ctx.destroy_buffer(staging);
        return false;
    }

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(ctx.device, image, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = ctx.find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vkAllocateMemory(ctx.device, &mai, nullptr, &memory);
    vkBindImageMemory(ctx.device, image, memory, 0);

    ctx.transition_image_layout(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, MIP_LEVELS, 1);
    {
        VkCommandBuffer cmd = ctx.begin_single_time_commands();
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {ATLAS_W, ATLAS_H, 1};
        vkCmdCopyBufferToImage(cmd, staging.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        ctx.end_single_time_commands(cmd);
    }
    ctx.destroy_buffer(staging);

    // Generate mipmaps for smooth downscaling at smaller UI text scales
    {
        VkCommandBuffer cmd = ctx.begin_single_time_commands();
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.image = image;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = 1;
        barrier.subresourceRange.levelCount = 1;

        int32_t mw = int32_t(ATLAS_W);
        int32_t mh = int32_t(ATLAS_H);
        for (uint32_t m = 1; m < MIP_LEVELS; ++m) {
            barrier.subresourceRange.baseMipLevel = m - 1;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                 0, nullptr, 0, nullptr, 1, &barrier);

            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1};
            blit.srcOffsets[1] = {mw, mh, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
            blit.dstOffsets[1] = {std::max(1, mw / 2), std::max(1, mh / 2), 1};
            vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                                 0, nullptr, 0, nullptr, 1, &barrier);

            mw = std::max(1, mw / 2);
            mh = std::max(1, mh / 2);
        }
        barrier.subresourceRange.baseMipLevel = MIP_LEVELS - 1;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &barrier);
        ctx.end_single_time_commands(cmd);
    }

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, MIP_LEVELS, 0, 1};
    if (vkCreateImageView(ctx.device, &ivci, nullptr, &view) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.minLod = 0.0f;
    sci.maxLod = float(MIP_LEVELS - 1);
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return vkCreateSampler(ctx.device, &sci, nullptr, &sampler) == VK_SUCCESS;
}

void FontAtlas::destroy(const VkContext& ctx) {
    if (sampler != VK_NULL_HANDLE) vkDestroySampler(ctx.device, sampler, nullptr);
    if (view != VK_NULL_HANDLE) vkDestroyImageView(ctx.device, view, nullptr);
    if (image != VK_NULL_HANDLE) vkDestroyImage(ctx.device, image, nullptr);
    if (memory != VK_NULL_HANDLE) vkFreeMemory(ctx.device, memory, nullptr);
    sampler = VK_NULL_HANDLE;
    view = VK_NULL_HANDLE;
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

float FontAtlas::measure_width(const std::string& text, float scale) const {
    float width = 0.0f;
    for (size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        uint32_t codepoint = '?';
        size_t length = 1;
        if (lead < 0x80) codepoint = lead;
        else if ((lead & 0xE0) == 0xC0 && i + 1 < text.size()) {
            codepoint = ((lead & 0x1F) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3F);
            length = 2;
        } else if ((lead & 0xF0) == 0xE0 && i + 2 < text.size()) {
            codepoint = ((lead & 0x0F) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3F) << 6) |
                (static_cast<unsigned char>(text[i + 2]) & 0x3F);
            length = 3;
        } else if ((lead & 0xF8) == 0xF0 && i + 3 < text.size()) {
            codepoint = ((lead & 0x07) << 18) | ((static_cast<unsigned char>(text[i + 1]) & 0x3F) << 12) |
                ((static_cast<unsigned char>(text[i + 2]) & 0x3F) << 6) | (static_cast<unsigned char>(text[i + 3]) & 0x3F);
            length = 4;
        }
        i += length;
        if (codepoint < glyphs.size() && glyphs[codepoint].valid) width += glyphs[codepoint].advance * scale;
        else width += glyphs['?'].valid ? glyphs['?'].advance * scale : 8.0f * scale;
    }
    return width;
}

bool EntityTexture::load(const VkContext& ctx, const std::string& png_path) {
    return load_path(ctx, std::filesystem::u8path(png_path));
}

bool EntityTexture::load_path(const VkContext& ctx, const std::filesystem::path& png_path) {
    std::vector<uint8_t> pixels;
    if (!load_png_rgba(png_path, width, height, pixels)) {
        width = 2;
        height = 2;
        pixels = {255, 0, 255, 255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 0, 255, 255};
    }

    const VkDeviceSize byte_size = VkDeviceSize(width) * height * 4;
    VkBufferAlloc staging = ctx.create_buffer(
        byte_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    vkMapMemory(ctx.device, staging.memory, 0, byte_size, 0, &mapped);
    std::memcpy(mapped, pixels.data(), size_t(byte_size));
    vkUnmapMemory(ctx.device, staging.memory);

    VkImageCreateInfo ici{};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {width, height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device, &ici, nullptr, &image) != VK_SUCCESS) {
        ctx.destroy_buffer(staging);
        return false;
    }

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(ctx.device, image, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = ctx.find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx.device, &mai, nullptr, &memory) != VK_SUCCESS) {
        ctx.destroy_buffer(staging);
        return false;
    }
    vkBindImageMemory(ctx.device, image, memory, 0);

    ctx.transition_image_layout(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, 1);
    {
        VkCommandBuffer cmd = ctx.begin_single_time_commands();
        VkBufferImageCopy reg{};
        reg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        reg.imageExtent = {width, height, 1};
        vkCmdCopyBufferToImage(cmd, staging.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &reg);
        ctx.end_single_time_commands(cmd);
    }
    ctx.transition_image_layout(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
    ctx.destroy_buffer(staging);

    VkImageViewCreateInfo ivci{};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(ctx.device, &ivci, nullptr, &view) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_NEAREST;
    sci.minFilter = VK_FILTER_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return vkCreateSampler(ctx.device, &sci, nullptr, &sampler) == VK_SUCCESS;
}

void EntityTexture::destroy(const VkContext& ctx) {
    if (sampler != VK_NULL_HANDLE) vkDestroySampler(ctx.device, sampler, nullptr);
    if (view != VK_NULL_HANDLE) vkDestroyImageView(ctx.device, view, nullptr);
    if (image != VK_NULL_HANDLE) vkDestroyImage(ctx.device, image, nullptr);
    if (memory != VK_NULL_HANDLE) vkFreeMemory(ctx.device, memory, nullptr);
    sampler = VK_NULL_HANDLE;
    view = VK_NULL_HANDLE;
    image = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

} // namespace vox
