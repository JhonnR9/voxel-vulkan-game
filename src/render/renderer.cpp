#include "renderer.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <filesystem>
#include <nlohmann/json.hpp>

namespace vox {
namespace {

std::vector<char> read_spv(const std::string& path) {
    std::ifstream f(path, std::ios::ate | std::ios::binary);
    if (!f.is_open()) {
        std::cerr << "Failed to open shader: " << path << "\n";
        return {};
    }
    size_t sz = size_t(f.tellg());
    std::vector<char> buf(sz);
    f.seekg(0);
    f.read(buf.data(), sz);
    return buf;
}

bool path_is_inside(const std::filesystem::path& root, const std::filesystem::path& child) {
    const auto relative = child.lexically_relative(root);
    if (relative.empty() || relative.is_absolute()) return false;
    auto first = relative.begin();
    return first != relative.end() && *first != "..";
}

bool try_load_cuboid_model(const std::string& assets_dir, EntityModelType type, EntityModelMesh& out_mesh,
                           std::filesystem::path& out_texture_path) {
    namespace fs = std::filesystem;
    const char* type_names[] = {"steve", "pig", "cow", "sheep", "spider", "skeleton"};
    out_texture_path.clear();
    const fs::path assets_root = fs::path(assets_dir);
    const fs::path root = assets_root / "data" / "mobs";
    std::error_code ec;
    if (!fs::is_directory(root, ec) || ec) return false;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec) || ec) continue;
        const fs::path candidate = it->path() / "mob.json";
        if (fs::is_regular_file(candidate, ec) && !ec) files.push_back(candidate);
        ec.clear();
    }
    if (ec) {
        std::cerr << "Could not scan mob models: " << ec.message() << "\n";
        return false;
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        try {
            std::ifstream stream(file);
            if (!stream) continue;
            nlohmann::json data;
            stream >> data;
            if (!data.is_object() || !data.contains("model") || !data["model"].is_object()) continue;
            const auto& model = data["model"];
            if (model.value("builtin_type", std::string{}) != type_names[static_cast<size_t>(type)]) continue;
            const std::string format = model.value("format", std::string{});
            if (format == "builtin") return false;
            if (format != "cubes_v1") continue;
            std::string error;
            if (!build_cuboid_entity_model_from_json(type, model, out_mesh, error)) {
                std::cerr << file.string() << ": invalid custom model: " << error << "; keeping built-in mesh\n";
                continue;
            }
            if (model.contains("texture") && model["texture"].is_string() && !model["texture"].get<std::string>().empty()) {
                std::string texture_rel = model["texture"].get<std::string>();
                if (texture_rel.rfind("assets/", 0) == 0) texture_rel.erase(0, 7);
                fs::path relative = fs::u8path(texture_rel);
                bool safe_relative = !relative.empty() && !relative.is_absolute() && !relative.has_root_name() &&
                    std::all_of(relative.begin(), relative.end(), [](const fs::path& component) { return component != ".."; });
                std::string extension = relative.extension().string();
                std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
                    return static_cast<char>(std::tolower(ch));
                });
                fs::path canonical_assets = fs::canonical(assets_root, ec);
                fs::path canonical_texture;
                if (safe_relative && extension == ".png" && !ec)
                    canonical_texture = fs::canonical(canonical_assets / relative, ec);
                if (!ec && safe_relative && extension == ".png" && fs::is_regular_file(canonical_texture, ec) && !ec &&
                    path_is_inside(canonical_assets, canonical_texture)) {
                    out_texture_path = std::move(canonical_texture);
                } else {
                    std::cerr << file.string() << ": custom texture path is invalid or outside assets; using built-in texture\n";
                    ec.clear();
                }
            }
            return true;
        } catch (const std::exception& exception) {
            std::cerr << file.string() << ": could not load custom model: " << exception.what() << "; keeping built-in mesh\n";
            continue;
        }
    }
    return false;
}

} // namespace

bool Renderer::init(SDL_Window* window, const std::string& assets_dir, const std::string& shaders_dir,
                    std::shared_ptr<const BlockRegistry> block_reg, bool vsync) {
    block_reg_ = std::move(block_reg);
    if (!ctx_.init(window, vsync)) return false;
    fsr4_.load_library();
    if (!tex_array_.load(ctx_, assets_dir, *block_reg_)) return false;
    if (!block_icons_.build(ctx_, assets_dir, *block_reg_)) return false;
    const std::string font_path = assets_dir + "/fonts/inter/Inter-Variable.ttf";
    constexpr float font_pt_size = 16.5f;
    if (!font_.load(ctx_, font_path, font_pt_size)) return false;
    if (!create_descriptors()) return false;
    if (!create_pipelines(shaders_dir)) return false;
    init_entity_models(assets_dir);
    create_outline_mesh();

    for (int i = 0; i < VkContext::MAX_FRAMES_IN_FLIGHT; ++i) {
        ui_vbs_[i] = ctx_.create_buffer(
            MAX_UI_VERTS * sizeof(UIVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkMapMemory(ctx_.device, ui_vbs_[i].memory, 0, MAX_UI_VERTS * sizeof(UIVertex), 0, &ui_vb_mapped_[i]);
        ui_ibs_[i] = ctx_.create_buffer(
            MAX_UI_INDICES * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkMapMemory(ctx_.device, ui_ibs_[i].memory, 0, MAX_UI_INDICES * sizeof(uint32_t), 0, &ui_ib_mapped_[i]);
    }
    return true;
}

void Renderer::shutdown() {
    if (ctx_.device != VK_NULL_HANDLE) ctx_.dlss.wait_idle(ctx_.device);

    fsr4_.shutdown();
    for (auto& pu : pending_uploads_) {
        ctx_.destroy_buffer(pu.staging);
    }
    pending_uploads_.clear();
    clear_all_chunks();
    for (auto& pd : pending_deletes_) {
        if (pd.as != VK_NULL_HANDLE && ctx_.pfnDestroyAccelerationStructureKHR) {
            ctx_.pfnDestroyAccelerationStructureKHR(ctx_.device, pd.as, nullptr);
        }
        ctx_.destroy_buffer(pd.buf);
    }
    pending_deletes_.clear();

    if (tlas_ != VK_NULL_HANDLE && ctx_.pfnDestroyAccelerationStructureKHR) {
        ctx_.pfnDestroyAccelerationStructureKHR(ctx_.device, tlas_, nullptr);
        tlas_ = VK_NULL_HANDLE;
    }
    ctx_.destroy_buffer(tlas_buf_);
    ctx_.destroy_buffer(tlas_inst_buf_);
    ctx_.destroy_buffer(tlas_scratch_buf_);
    ctx_.destroy_buffer(tlas_addr_buf_);
    ctx_.destroy_buffer(blas_scratch_buf_);

    destroy_entity_models();
    ctx_.destroy_buffer(outline_vb_);
    ctx_.destroy_buffer(outline_ib_);
    ctx_.destroy_buffer(chunk_border_vb_);
    ctx_.destroy_buffer(chunk_box_vb_);
    for (int i = 0; i < VkContext::MAX_FRAMES_IN_FLIGHT; ++i) {
        if (ui_vb_mapped_[i]) {
            vkUnmapMemory(ctx_.device, ui_vbs_[i].memory);
            ui_vb_mapped_[i] = nullptr;
        }
        if (ui_ib_mapped_[i]) {
            vkUnmapMemory(ctx_.device, ui_ibs_[i].memory);
            ui_ib_mapped_[i] = nullptr;
        }
        ctx_.destroy_buffer(ui_vbs_[i]);
        ctx_.destroy_buffer(ui_ibs_[i]);
        if (ubo_mapped_[i]) vkUnmapMemory(ctx_.device, ubo_buffers_[i].memory);
        ctx_.destroy_buffer(ubo_buffers_[i]);
        if (hiz_mapped_[i]) {
            vkUnmapMemory(ctx_.device, hiz_readback_bufs_[i].memory);
            hiz_mapped_[i] = nullptr;
        }
        ctx_.destroy_buffer(hiz_readback_bufs_[i]);
    }

    auto destroy_pipe = [&](VkPipeline& p) {
        if (p != VK_NULL_HANDLE) vkDestroyPipeline(ctx_.device, p, nullptr);
        p = VK_NULL_HANDLE;
    };
    destroy_pipe(shadow_pipeline_);
    destroy_pipe(sky_pipeline_);
    destroy_pipe(chunk_pipeline_);
    destroy_pipe(chunk_rt_pipeline_);
    destroy_pipe(water_pipeline_);
    destroy_pipe(water_rt_pipeline_);
    destroy_pipe(wireframe_overlay_pipeline_);
    destroy_pipe(outline_pipeline_);
    destroy_pipe(taau_pipeline_);
    destroy_pipe(post_pipeline_);
    destroy_pipe(fg_pipeline_);
    destroy_pipe(hiz_pipeline_);
    destroy_pipe(ui_pipeline_);
    destroy_pipe(entity_pipeline_);

    auto destroy_pl = [&](VkPipelineLayout& l) {
        if (l != VK_NULL_HANDLE) vkDestroyPipelineLayout(ctx_.device, l, nullptr);
        l = VK_NULL_HANDLE;
    };
    destroy_pl(scene_pipe_layout_);
    destroy_pl(outline_pipe_layout_);
    destroy_pl(taau_pipe_layout_);
    destroy_pl(post_pipe_layout_);
    destroy_pl(fg_pipe_layout_);
    destroy_pl(hiz_pipe_layout_);
    destroy_pl(ui_pipe_layout_);
    destroy_pl(entity_pipe_layout_);

    if (desc_pool_ != VK_NULL_HANDLE) vkDestroyDescriptorPool(ctx_.device, desc_pool_, nullptr);
    if (scene_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx_.device, scene_set_layout_, nullptr);
    if (taau_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx_.device, taau_set_layout_, nullptr);
    if (post_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx_.device, post_set_layout_, nullptr);
    if (fg_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx_.device, fg_set_layout_, nullptr);
    if (hiz_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx_.device, hiz_set_layout_, nullptr);
    if (ui_set_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx_.device, ui_set_layout_, nullptr);
    if (entity_tex_layout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(ctx_.device, entity_tex_layout_, nullptr);

    font_.destroy(ctx_);
    block_icons_.destroy(ctx_);
    tex_array_.destroy(ctx_);
    ctx_.shutdown();
}

void Renderer::set_vsync(bool vsync) {
    ctx_.set_vsync(vsync);
    update_post_descriptor();
}

bool Renderer::reload_block_icons(const std::string& assets_dir, std::shared_ptr<const BlockRegistry> block_reg) {
    if (ctx_.device == VK_NULL_HANDLE || !block_reg) return false;
    vkDeviceWaitIdle(ctx_.device);
    block_reg_ = std::move(block_reg);
    block_icons_.destroy(ctx_);
    if (!block_icons_.build(ctx_, assets_dir, *block_reg_)) return false;
    if (ui_set_ != VK_NULL_HANDLE) {
        VkDescriptorImageInfo ti{block_icons_.sampler, block_icons_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ui_set_, 1, 0, 1,
                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ti, nullptr, nullptr};
        vkUpdateDescriptorSets(ctx_.device, 1, &w, 0, nullptr);
    }
    return true;
}

bool Renderer::create_descriptors() {
    // Layouts
    {
        VkDescriptorSetLayoutBinding b[5]{};
        b[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[3] = {3, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[4] = {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0,
                                          ctx_.rt_supported ? 5u : 3u, b};
        if (vkCreateDescriptorSetLayout(ctx_.device, &ci, nullptr, &scene_set_layout_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding b[3]{};
        b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, b};
        if (vkCreateDescriptorSetLayout(ctx_.device, &ci, nullptr, &taau_set_layout_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &b};
        if (vkCreateDescriptorSetLayout(ctx_.device, &ci, nullptr, &post_set_layout_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding b[5]{};
        b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[2] = {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[3] = {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[4] = {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 5, b};
        if (vkCreateDescriptorSetLayout(ctx_.device, &ci, nullptr, &fg_set_layout_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding b[2]{};
        b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        b[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, b};
        if (vkCreateDescriptorSetLayout(ctx_.device, &ci, nullptr, &hiz_set_layout_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding b[2]{};
        b[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, b};
        if (vkCreateDescriptorSetLayout(ctx_.device, &ci, nullptr, &ui_set_layout_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &b};
        if (vkCreateDescriptorSetLayout(ctx_.device, &ci, nullptr, &entity_tex_layout_) != VK_SUCCESS) return false;
    }

    VkDescriptorPoolSize sizes[5]{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8},
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 4}
    };
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 32,
                                   ctx_.rt_supported ? 5u : 4u, sizes};
    if (vkCreateDescriptorPool(ctx_.device, &pci, nullptr, &desc_pool_) != VK_SUCCESS) return false;

    for (int i = 0; i < VkContext::MAX_FRAMES_IN_FLIGHT; ++i) {
        ubo_buffers_[i] = ctx_.create_buffer(
            sizeof(SceneUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkMapMemory(ctx_.device, ubo_buffers_[i].memory, 0, sizeof(SceneUBO), 0, &ubo_mapped_[i]);

        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, desc_pool_, 1, &scene_set_layout_};
        vkAllocateDescriptorSets(ctx_.device, &ai, &scene_sets_[i]);

        VkDescriptorBufferInfo bi{ubo_buffers_[i].buffer, 0, sizeof(SceneUBO)};
        VkDescriptorImageInfo ii{tex_array_.sampler, tex_array_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo si{ctx_.shadow_sampler, ctx_.shadow_depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet writes[3]{};
        writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, scene_sets_[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &bi, nullptr};
        writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, scene_sets_[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr};
        writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, scene_sets_[i], 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &si, nullptr, nullptr};
        vkUpdateDescriptorSets(ctx_.device, 3, writes, 0, nullptr);
    }

    {
        VkDescriptorSetAllocateInfo tai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, desc_pool_, 1, &taau_set_layout_};
        vkAllocateDescriptorSets(ctx_.device, &tai, &taau_set_);
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, desc_pool_, 1, &post_set_layout_};
        vkAllocateDescriptorSets(ctx_.device, &ai, &post_set_);
        vkAllocateDescriptorSets(ctx_.device, &ai, &fg_post_set_);
        VkDescriptorSetAllocateInfo fgi{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, desc_pool_, 1, &fg_set_layout_};
        vkAllocateDescriptorSets(ctx_.device, &fgi, &fg_set_);

        const VkDeviceSize hiz_bytes = HiZPyramid::BASE_W * HiZPyramid::BASE_H * sizeof(float);
        for (int i = 0; i < VkContext::MAX_FRAMES_IN_FLIGHT; ++i) {
            hiz_readback_bufs_[i] = ctx_.create_buffer(
                hiz_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            void* mapped = nullptr;
            vkMapMemory(ctx_.device, hiz_readback_bufs_[i].memory, 0, hiz_bytes, 0, &mapped);
            hiz_mapped_[i] = static_cast<float*>(mapped);
            hiz_valid_[i] = false;

            VkDescriptorSetAllocateInfo hzi{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, desc_pool_, 1, &hiz_set_layout_};
            vkAllocateDescriptorSets(ctx_.device, &hzi, &hiz_sets_[i]);
        }
        update_post_descriptor();
    }

    {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, desc_pool_, 1, &ui_set_layout_};
        vkAllocateDescriptorSets(ctx_.device, &ai, &ui_set_);

        VkDescriptorImageInfo fi{font_.sampler, font_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo ti{block_icons_.sampler, block_icons_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet writes[2]{};
        writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ui_set_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &fi, nullptr, nullptr};
        writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ui_set_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ti, nullptr, nullptr};
        vkUpdateDescriptorSets(ctx_.device, 2, writes, 0, nullptr);
    }

    return true;
}

void Renderer::update_post_descriptor() {
    if (taau_set_ != VK_NULL_HANDLE && ctx_.scene_color.view != VK_NULL_HANDLE) {
        VkDescriptorImageInfo i0{ctx_.scene_sampler, ctx_.scene_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo i1{ctx_.scene_sampler, ctx_.motion_vectors.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo i2{ctx_.scene_sampler, ctx_.history_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w[3]{};
        w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, taau_set_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &i0, nullptr, nullptr};
        w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, taau_set_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &i1, nullptr, nullptr};
        w[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, taau_set_, 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &i2, nullptr, nullptr};
        vkUpdateDescriptorSets(ctx_.device, 3, w, 0, nullptr);
    }
    if (post_set_ != VK_NULL_HANDLE && ctx_.upscaled_color.view != VK_NULL_HANDLE) {
        VkDescriptorImageInfo ii{ctx_.scene_sampler, ctx_.upscaled_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, post_set_, 0, 0, 1,
                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr};
        vkUpdateDescriptorSets(ctx_.device, 1, &w, 0, nullptr);
    }
    if (fg_post_set_ != VK_NULL_HANDLE && ctx_.fg_interp_color.view != VK_NULL_HANDLE) {
        VkDescriptorImageInfo ii{ctx_.scene_sampler, ctx_.fg_interp_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fg_post_set_, 0, 0, 1,
                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr};
        vkUpdateDescriptorSets(ctx_.device, 1, &w, 0, nullptr);
    }
    if (fg_set_ != VK_NULL_HANDLE && ctx_.fg_prev_color.view != VK_NULL_HANDLE &&
        ctx_.upscaled_color.view != VK_NULL_HANDLE && ctx_.fg_interp_color.view != VK_NULL_HANDLE) {
        VkDescriptorImageInfo i0{ctx_.scene_sampler, ctx_.fg_prev_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo i1{ctx_.scene_sampler, ctx_.upscaled_color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo i2{ctx_.scene_sampler, ctx_.motion_vectors.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo i3{ctx_.scene_sampler, ctx_.scene_depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo i4{VK_NULL_HANDLE, ctx_.fg_interp_color.view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[5]{};
        w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fg_set_, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &i0, nullptr, nullptr};
        w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fg_set_, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &i1, nullptr, nullptr};
        w[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fg_set_, 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &i2, nullptr, nullptr};
        w[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fg_set_, 3, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &i3, nullptr, nullptr};
        w[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, fg_set_, 4, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &i4, nullptr, nullptr};
        vkUpdateDescriptorSets(ctx_.device, 5, w, 0, nullptr);
    }
    if (ctx_.scene_depth.view != VK_NULL_HANDLE) {
        const VkDeviceSize hiz_bytes = HiZPyramid::BASE_W * HiZPyramid::BASE_H * sizeof(float);
        for (int i = 0; i < VkContext::MAX_FRAMES_IN_FLIGHT; ++i) {
            if (hiz_sets_[i] == VK_NULL_HANDLE || hiz_readback_bufs_[i].buffer == VK_NULL_HANDLE) continue;
            VkDescriptorImageInfo di{ctx_.scene_sampler, ctx_.scene_depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorBufferInfo bi{hiz_readback_bufs_[i].buffer, 0, hiz_bytes};
            VkWriteDescriptorSet w[2]{};
            w[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, hiz_sets_[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di, nullptr, nullptr};
            w[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, hiz_sets_[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi, nullptr};
            vkUpdateDescriptorSets(ctx_.device, 2, w, 0, nullptr);
            hiz_valid_[i] = false;
        }
        hiz_pyramid_.invalidate();
    }
}

bool Renderer::create_pipelines(const std::string& shaders_dir) {
    // Pipeline layouts
    {
        VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Vec4)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &scene_set_layout_, 1, &pcr};
        vkCreatePipelineLayout(ctx_.device, &plci, nullptr, &scene_pipe_layout_);
    }
    {
        VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Vec4) * 2};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &scene_set_layout_, 1, &pcr};
        vkCreatePipelineLayout(ctx_.device, &plci, nullptr, &outline_pipe_layout_);
    }
    {
        VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 4 + sizeof(int32_t) * 2};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &taau_set_layout_, 1, &pcr};
        vkCreatePipelineLayout(ctx_.device, &plci, nullptr, &taau_pipe_layout_);
    }
    {
        VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 4};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &post_set_layout_, 1, &pcr};
        vkCreatePipelineLayout(ctx_.device, &plci, nullptr, &post_pipe_layout_);
    }
    {
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(float) * 4 + sizeof(int32_t) * 3};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &fg_set_layout_, 1, &pcr};
        vkCreatePipelineLayout(ctx_.device, &plci, nullptr, &fg_pipe_layout_);
    }
    {
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(int32_t) * 4};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &hiz_set_layout_, 1, &pcr};
        vkCreatePipelineLayout(ctx_.device, &plci, nullptr, &hiz_pipe_layout_);
    }
    {
        VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Vec2)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &ui_set_layout_, 1, &pcr};
        vkCreatePipelineLayout(ctx_.device, &plci, nullptr, &ui_pipe_layout_);
    }
    {
        VkDescriptorSetLayout layouts[2] = {scene_set_layout_, entity_tex_layout_};
        VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Mat4) + sizeof(Vec4)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, layouts, 1, &pcr};
        vkCreatePipelineLayout(ctx_.device, &plci, nullptr, &entity_pipe_layout_);
    }

    VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dyn_states};
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr};
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0, VK_SAMPLE_COUNT_1_BIT};

    auto build_pipe = [&](const char* vs_name, const char* fs_name,
                          VkPipelineLayout layout, VkRenderPass rp,
                          const VkPipelineVertexInputStateCreateInfo& vi,
                          VkPrimitiveTopology topo, VkCullModeFlags cull, VkFrontFace ff,
                          bool depth_test, bool depth_write, VkCompareOp depth_op, bool blend,
                          uint32_t color_att_count = 1,
                          VkPolygonMode poly_mode = VK_POLYGON_MODE_FILL) -> VkPipeline {
        auto vs_code = read_spv(shaders_dir + "/" + vs_name);
        auto fs_code = read_spv(shaders_dir + "/" + fs_name);
        if (vs_code.empty() || fs_code.empty()) return VK_NULL_HANDLE;
        VkShaderModule vs = ctx_.create_shader_module(vs_code);
        VkShaderModule fs = ctx_.create_shader_module(fs_code);

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr};

        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, topo, VK_FALSE};
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = poly_mode;
        rs.cullMode = cull;
        rs.frontFace = ff;
        rs.lineWidth = 1.0f;

        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable = depth_test ? VK_TRUE : VK_FALSE;
        ds.depthWriteEnable = depth_write ? VK_TRUE : VK_FALSE;
        ds.depthCompareOp = depth_op;

        VkPipelineColorBlendAttachmentState cbas[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            cbas[i].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        }
        if (blend) {
            cbas[0].blendEnable = VK_TRUE;
            cbas[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            cbas[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            cbas[0].colorBlendOp = VK_BLEND_OP_ADD;
            cbas[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            cbas[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            cbas[0].alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, nullptr, 0, VK_FALSE, VK_LOGIC_OP_COPY, color_att_count, color_att_count > 0 ? cbas : nullptr};

        VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gpci.stageCount = 2;
        gpci.pStages = stages;
        gpci.pVertexInputState = &vi;
        gpci.pInputAssemblyState = &ia;
        gpci.pViewportState = &vp;
        gpci.pRasterizationState = &rs;
        gpci.pMultisampleState = &ms;
        gpci.pDepthStencilState = &ds;
        gpci.pColorBlendState = &cb;
        gpci.pDynamicState = &dyn;
        gpci.layout = layout;
        gpci.renderPass = rp;
        gpci.subpass = 0;

        VkPipeline pipe = VK_NULL_HANDLE;
        vkCreateGraphicsPipelines(ctx_.device, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipe);
        vkDestroyShaderModule(ctx_.device, vs, nullptr);
        vkDestroyShaderModule(ctx_.device, fs, nullptr);
        return pipe;
    };

    VkPipelineVertexInputStateCreateInfo empty_vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};

    VkVertexInputBindingDescription voxel_bind{0, sizeof(VoxelVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription voxel_attrs[4] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(VoxelVertex, pos)},
        {1, 0, VK_FORMAT_R8G8B8A8_SNORM, offsetof(VoxelVertex, normal)},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(VoxelVertex, color)},
        {3, 0, VK_FORMAT_R32_UINT, offsetof(VoxelVertex, uv_layer)}
    };
    VkPipelineVertexInputStateCreateInfo voxel_vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &voxel_bind, 4, voxel_attrs};

    VkVertexInputBindingDescription line_bind{0, sizeof(Vec3), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription line_attr{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo line_vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &line_bind, 1, &line_attr};

    VkVertexInputBindingDescription ui_bind{0, sizeof(UIVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription ui_attrs[4] = {
        {0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(UIVertex, pos)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(UIVertex, uv)},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(UIVertex, color)},
        {3, 0, VK_FORMAT_R32G32_SINT, offsetof(UIVertex, mode)}
    };
    VkPipelineVertexInputStateCreateInfo ui_vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &ui_bind, 4, ui_attrs};

    shadow_pipeline_ = build_pipe("shadow.vert.spv", "shadow.frag.spv", scene_pipe_layout_, ctx_.shadow_render_pass,
                                  voxel_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_CLOCKWISE,
                                  true, true, VK_COMPARE_OP_LESS, false, 0);
    sky_pipeline_ = build_pipe("sky.vert.spv", "sky.frag.spv", scene_pipe_layout_, ctx_.scene_render_pass,
                               empty_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE,
                               false, false, VK_COMPARE_OP_LESS_OR_EQUAL, false, 2);
    chunk_pipeline_ = build_pipe("chunk.vert.spv", "chunk.frag.spv",
                                 scene_pipe_layout_, ctx_.scene_render_pass,
                                 voxel_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_CLOCKWISE,
                                 true, true, VK_COMPARE_OP_LESS, false, 2);
    water_pipeline_ = build_pipe("water.vert.spv", "water.frag.spv",
                                 scene_pipe_layout_, ctx_.scene_render_pass,
                                 voxel_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_CLOCKWISE,
                                 true, false, VK_COMPARE_OP_LESS, true, 2);
    if (ctx_.rt_supported) {
        chunk_rt_pipeline_ = build_pipe("chunk.vert.spv", "chunk_rt.frag.spv",
                                        scene_pipe_layout_, ctx_.scene_render_pass,
                                        voxel_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_CLOCKWISE,
                                        true, true, VK_COMPARE_OP_LESS, false, 2);
        water_rt_pipeline_ = build_pipe("water.vert.spv", "water_rt.frag.spv",
                                        scene_pipe_layout_, ctx_.scene_render_pass,
                                        voxel_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_CLOCKWISE,
                                        true, false, VK_COMPARE_OP_LESS, true, 2);
    }
    VkVertexInputAttributeDescription voxel_pos_attr{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(VoxelVertex, pos)};
    VkPipelineVertexInputStateCreateInfo voxel_pos_vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &voxel_bind, 1, &voxel_pos_attr};

    if (ctx_.wireframe_supported) {
        wireframe_overlay_pipeline_ = build_pipe("wireframe.vert.spv", "wireframe.frag.spv",
                                                 scene_pipe_layout_, ctx_.scene_render_pass,
                                                 voxel_pos_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, VK_FRONT_FACE_CLOCKWISE,
                                                 true, false, VK_COMPARE_OP_LESS_OR_EQUAL, true, 2,
                                                 VK_POLYGON_MODE_LINE);
    }
    outline_pipeline_ = build_pipe("outline.vert.spv", "outline.frag.spv", outline_pipe_layout_, ctx_.scene_render_pass,
                                   line_vi, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE,
                                   true, false, VK_COMPARE_OP_LESS_OR_EQUAL, true, 2);
    taau_pipeline_ = build_pipe("underwater.vert.spv", "taau.frag.spv", taau_pipe_layout_, ctx_.upscaled_render_pass,
                                empty_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE,
                                false, false, VK_COMPARE_OP_ALWAYS, false, 1);
    post_pipeline_ = build_pipe("underwater.vert.spv", "underwater.frag.spv", post_pipe_layout_, ctx_.swapchain_render_pass,
                                empty_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE,
                                false, false, VK_COMPARE_OP_ALWAYS, false, 1);
    ui_pipeline_ = build_pipe("ui.vert.spv", "ui.frag.spv", ui_pipe_layout_, ctx_.swapchain_render_pass,
                              ui_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE,
                              false, false, VK_COMPARE_OP_ALWAYS, true, 1);

    VkVertexInputBindingDescription ent_bind{0, sizeof(EntityVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription ent_attrs[3] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(EntityVertex, pos)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(EntityVertex, normal)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(EntityVertex, uv)}
    };
    VkPipelineVertexInputStateCreateInfo ent_vi{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &ent_bind, 3, ent_attrs};
    entity_pipeline_ = build_pipe("entity.vert.spv", "entity.frag.spv",
                                  entity_pipe_layout_, ctx_.scene_render_pass,
                                  ent_vi, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_COUNTER_CLOCKWISE,
                                  true, true, VK_COMPARE_OP_LESS, false, 2);

    {
        auto cs_code = read_spv(shaders_dir + "/framegen.comp.spv");
        if (!cs_code.empty()) {
            VkShaderModule cs = ctx_.create_shader_module(cs_code);
            VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, cs, "main", nullptr};
            cpci.layout = fg_pipe_layout_;
            vkCreateComputePipelines(ctx_.device, VK_NULL_HANDLE, 1, &cpci, nullptr, &fg_pipeline_);
            vkDestroyShaderModule(ctx_.device, cs, nullptr);
        }
    }
    {
        auto cs_code = read_spv(shaders_dir + "/hiz_downsample.comp.spv");
        if (!cs_code.empty()) {
            VkShaderModule cs = ctx_.create_shader_module(cs_code);
            VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, cs, "main", nullptr};
            cpci.layout = hiz_pipe_layout_;
            vkCreateComputePipelines(ctx_.device, VK_NULL_HANDLE, 1, &cpci, nullptr, &hiz_pipeline_);
            vkDestroyShaderModule(ctx_.device, cs, nullptr);
        }
    }

    return shadow_pipeline_ && sky_pipeline_ && chunk_pipeline_ && water_pipeline_ && outline_pipeline_ && taau_pipeline_ && post_pipeline_ && fg_pipeline_ && ui_pipeline_ && entity_pipeline_;
}

void Renderer::init_entity_models(const std::string& assets_dir) {
    const char* tex_files[size_t(EntityModelType::COUNT)] = {
        "/textures/entities/steve.png",
        "/textures/entities/pig.png",
        "/textures/entities/cow.png",
        "/textures/entities/sheep.png",
        "/textures/entities/spider.png",
        "/textures/entities/skeleton.png"
    };

    for (size_t i = 0; i < size_t(EntityModelType::COUNT); ++i) {
        auto& em = entity_models_[i];
        const EntityModelType type = EntityModelType(i);
        const EntityModelMesh builtin_mesh = build_entity_model(type);
        em.mesh = builtin_mesh;
        std::filesystem::path custom_texture_path;
        const bool custom_mesh = try_load_cuboid_model(assets_dir, type, em.mesh, custom_texture_path);
        em.pose_part_indices.assign(em.mesh.parts.size(), -1);
        for (size_t part_index = 0; part_index < em.mesh.parts.size(); ++part_index) {
            if (!custom_mesh) {
                em.pose_part_indices[part_index] = static_cast<int>(part_index);
                continue;
            }
            const auto pose_part = std::find_if(builtin_mesh.parts.begin(), builtin_mesh.parts.end(), [&](const ModelPartDef& part) {
                return part.name == em.mesh.parts[part_index].name;
            });
            if (pose_part != builtin_mesh.parts.end())
                em.pose_part_indices[part_index] = static_cast<int>(std::distance(builtin_mesh.parts.begin(), pose_part));
        }
        const std::string builtin_texture_path = assets_dir + tex_files[i];
        if (!custom_texture_path.empty()) {
            const bool custom_texture_loaded = em.tex.load_path(ctx_, custom_texture_path);
            if (!custom_texture_loaded || em.tex.width != 64 ||
                em.tex.height != (type == EntityModelType::SHEEP || type == EntityModelType::STEVE ? 64u : 32u)) {
                std::cerr << custom_texture_path.string() << ": PNG dimensions must match the selected built-in atlas; using built-in texture\n";
                em.tex.destroy(ctx_);
                em.tex.load(ctx_, builtin_texture_path);
            }
        } else {
            em.tex.load(ctx_, builtin_texture_path);
        }
        if (!em.mesh.vertices.empty() && !em.mesh.indices.empty()) {
            em.vb = upload_device_buffer(em.mesh.vertices.data(),
                                         em.mesh.vertices.size() * sizeof(EntityVertex),
                                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
            em.ib = upload_device_buffer(em.mesh.indices.data(),
                                         em.mesh.indices.size() * sizeof(uint32_t),
                                         VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        }

        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, desc_pool_, 1, &entity_tex_layout_};
        vkAllocateDescriptorSets(ctx_.device, &ai, &em.tex_set);
        VkDescriptorImageInfo ii{em.tex.sampler, em.tex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, em.tex_set, 0, 0, 1,
                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr};
        vkUpdateDescriptorSets(ctx_.device, 1, &w, 0, nullptr);
    }
}

void Renderer::destroy_entity_models() {
    for (auto& em : entity_models_) {
        ctx_.destroy_buffer(em.vb);
        ctx_.destroy_buffer(em.ib);
        em.tex.destroy(ctx_);
        em.tex_set = VK_NULL_HANDLE;
    }
}

void Renderer::create_outline_mesh() {
    const Vec3 verts[8] = {
        {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
        {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}
    };
    const uint32_t idx[24] = {
        0, 1, 1, 2, 2, 3, 3, 0,
        4, 5, 5, 6, 6, 7, 7, 4,
        0, 4, 1, 5, 2, 6, 3, 7
    };
    outline_vb_ = upload_device_buffer(verts, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    outline_ib_ = upload_device_buffer(idx, sizeof(idx), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

    // Chunk border grid (adapts automatically to Chunk::SIZE_X / SIZE_Y / SIZE_Z)
    constexpr float SX = float(Chunk::SIZE_X);
    constexpr float SY = float(Chunk::SIZE_Y);
    constexpr float SZ = float(Chunk::SIZE_Z);
    const int step_x = std::max(1, Chunk::SIZE_X / 4);
    const int step_z = std::max(1, Chunk::SIZE_Z / 4);
    const int step_y = std::max(1, Chunk::SIZE_Y / 8);
    std::vector<Vec3> grid;
    for (int x = 0; x < Chunk::SIZE_X; x += step_x) {
        grid.emplace_back(float(x), 0.0f, 0.0f); grid.emplace_back(float(x), SY, 0.0f);
        grid.emplace_back(float(x), 0.0f, SZ);   grid.emplace_back(float(x), SY, SZ);
    }
    grid.emplace_back(SX, 0.0f, 0.0f); grid.emplace_back(SX, SY, 0.0f);
    grid.emplace_back(SX, 0.0f, SZ);   grid.emplace_back(SX, SY, SZ);

    for (int z = step_z; z < Chunk::SIZE_Z; z += step_z) {
        grid.emplace_back(0.0f, 0.0f, float(z)); grid.emplace_back(0.0f, SY, float(z));
        grid.emplace_back(SX,   0.0f, float(z)); grid.emplace_back(SX,   SY, float(z));
    }
    auto add_y_ring = [&](float fy) {
        grid.emplace_back(0.0f, fy, 0.0f); grid.emplace_back(SX,   fy, 0.0f);
        grid.emplace_back(SX,   fy, 0.0f); grid.emplace_back(SX,   fy, SZ);
        grid.emplace_back(SX,   fy, SZ);   grid.emplace_back(0.0f, fy, SZ);
        grid.emplace_back(0.0f, fy, SZ);   grid.emplace_back(0.0f, fy, 0.0f);
    };
    for (int y = 0; y < Chunk::SIZE_Y; y += step_y) {
        add_y_ring(float(y));
    }
    add_y_ring(SY);
    chunk_border_vert_count_ = uint32_t(grid.size());
    chunk_border_vb_ = upload_device_buffer(grid.data(), grid.size() * sizeof(Vec3), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    // Outer 12 edges for neighboring chunks
    const Vec3 box_edges[24] = {
        {0, 0, 0}, {SX, 0, 0}, {SX, 0, 0}, {SX, 0, SZ}, {SX, 0, SZ}, {0, 0, SZ}, {0, 0, SZ}, {0, 0, 0},
        {0, SY, 0}, {SX, SY, 0}, {SX, SY, 0}, {SX, SY, SZ}, {SX, SY, SZ}, {0, SY, SZ}, {0, SY, SZ}, {0, SY, 0},
        {0, 0, 0}, {0, SY, 0}, {SX, 0, 0}, {SX, SY, 0}, {SX, 0, SZ}, {SX, SY, SZ}, {0, 0, SZ}, {0, SY, SZ}
    };
    chunk_box_vert_count_ = 24;
    chunk_box_vb_ = upload_device_buffer(box_edges, sizeof(box_edges), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
}

VkBufferAlloc Renderer::upload_device_buffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage) {
    if (size == 0) return {};
    VkBufferAlloc staging = ctx_.create_buffer(
        size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* mapped = nullptr;
    vkMapMemory(ctx_.device, staging.memory, 0, size, 0, &mapped);
    std::memcpy(mapped, data, size);
    vkUnmapMemory(ctx_.device, staging.memory);

    VkBufferAlloc dev = ctx_.create_buffer(
        size, VK_BUFFER_USAGE_TRANSFER_DST_BIT | usage,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ctx_.copy_buffer(staging.buffer, dev.buffer, size);
    ctx_.destroy_buffer(staging);
    return dev;
}

void Renderer::defer_destroy(VkBufferAlloc& buf) {
    if (buf.buffer != VK_NULL_HANDLE) {
        pending_deletes_.push_back({buf, VK_NULL_HANDLE, VkContext::MAX_FRAMES_IN_FLIGHT + 1});
        buf = {};
    }
}

void Renderer::defer_destroy_as(VkAccelerationStructureKHR& as, VkBufferAlloc& buf) {
    if (as != VK_NULL_HANDLE || buf.buffer != VK_NULL_HANDLE) {
        pending_deletes_.push_back({buf, as, VkContext::MAX_FRAMES_IN_FLIGHT + 1});
        as = VK_NULL_HANDLE;
        buf = {};
    }
}

void Renderer::flush_pending_deletes() {
    for (auto it = pending_deletes_.begin(); it != pending_deletes_.end();) {
        if (it->frames_left <= 1) {
            if (it->as != VK_NULL_HANDLE && ctx_.pfnDestroyAccelerationStructureKHR) {
                ctx_.pfnDestroyAccelerationStructureKHR(ctx_.device, it->as, nullptr);
            }
            ctx_.destroy_buffer(it->buf);
            it = pending_deletes_.erase(it);
        } else {
            --it->frames_left;
            ++it;
        }
    }
}

void Renderer::build_chunk_blas(ChunkGPUMesh& gm) {
    if (!ctx_.rt_supported || gm.opaque_index_count == 0 || gm.opaque_vertex_count == 0) return;

    gm.vb_addr = ctx_.get_buffer_device_address(gm.opaque_vb.buffer);
    gm.ib_addr = ctx_.get_buffer_device_address(gm.opaque_ib.buffer);

    VkAccelerationStructureGeometryTrianglesDataKHR tri{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    tri.vertexData.deviceAddress = gm.vb_addr;
    tri.vertexStride = sizeof(VoxelVertex);
    tri.maxVertex = gm.opaque_vertex_count - 1;
    tri.indexType = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress = gm.ib_addr;

    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags = 0; // allow alpha-cutout candidate intersections in rayQueryProceedEXT
    geom.geometry.triangles = tri;

    uint32_t prim_count = gm.opaque_index_count / 3;
    VkAccelerationStructureBuildGeometryInfoKHR bgi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;

    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    ctx_.pfnGetAccelerationStructureBuildSizesKHR(ctx_.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi, &prim_count, &sizes);

    gm.blas_buf = ctx_.create_buffer(
        sizes.accelerationStructureSize,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VkAccelerationStructureCreateInfoKHR asci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    asci.buffer = gm.blas_buf.buffer;
    asci.size = sizes.accelerationStructureSize;
    asci.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (ctx_.pfnCreateAccelerationStructureKHR(ctx_.device, &asci, nullptr, &gm.blas) != VK_SUCCESS) return;

    VkBufferAlloc scratch = ctx_.create_buffer(
        sizes.buildScratchSize,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bgi.dstAccelerationStructure = gm.blas;
    bgi.scratchData.deviceAddress = ctx_.get_buffer_device_address(scratch.buffer);

    VkAccelerationStructureBuildRangeInfoKHR range{prim_count, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* p_range = &range;

    VkCommandBuffer cmd = ctx_.begin_single_time_commands();
    ctx_.pfnCmdBuildAccelerationStructuresKHR(cmd, 1, &bgi, &p_range);
    ctx_.end_single_time_commands(cmd);
    ctx_.destroy_buffer(scratch);

    VkAccelerationStructureDeviceAddressInfoKHR dai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    dai.accelerationStructure = gm.blas;
    gm.blas_addr = ctx_.pfnGetAccelerationStructureDeviceAddressKHR(ctx_.device, &dai);
}

void Renderer::rebuild_tlas(const Vec3& center) {
    if (!ctx_.rt_supported) return;

    struct ChunkRTAddr {
        uint64_t vb;
        uint64_t ib;
    };
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    std::vector<ChunkRTAddr> addrs;
    instances.reserve(chunk_meshes_.size());
    addrs.reserve(chunk_meshes_.size());

    for (const auto& [cp, gm] : chunk_meshes_) {
        if (gm.blas == VK_NULL_HANDLE || gm.blas_addr == 0) continue;
        Vec3 c_center(cp.x * Chunk::SIZE_X + Chunk::SIZE_X * 0.5f,
                      cp.y * Chunk::SIZE_Y + Chunk::SIZE_Y * 0.5f,
                      cp.z * Chunk::SIZE_Z + Chunk::SIZE_Z * 0.5f);
        if (glm::length(c_center - center) > 120.0f) continue;

        VkAccelerationStructureInstanceKHR inst{};
        inst.transform.matrix[0][0] = 1.0f;
        inst.transform.matrix[1][1] = 1.0f;
        inst.transform.matrix[2][2] = 1.0f;
        inst.transform.matrix[0][3] = float(cp.x * Chunk::SIZE_X);
        inst.transform.matrix[1][3] = float(cp.y * Chunk::SIZE_Y);
        inst.transform.matrix[2][3] = float(cp.z * Chunk::SIZE_Z);
        inst.instanceCustomIndex = uint32_t(instances.size());
        inst.mask = 0xFF;
        inst.instanceShaderBindingTableRecordOffset = 0;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = gm.blas_addr;
        instances.push_back(inst);
        addrs.push_back({gm.vb_addr, gm.ib_addr});
    }

    if (instances.empty()) {
        defer_destroy_as(tlas_, tlas_buf_);
        has_tlas_center_ = false;
        return;
    }

    // Wait for in-flight frames before modifying shared TLAS buffers and descriptor sets
    ctx_.dlss.wait_idle(ctx_.device);

    const VkDeviceSize addr_size = addrs.size() * sizeof(ChunkRTAddr);
    if (tlas_addr_buf_.size < addr_size) {
        defer_destroy(tlas_addr_buf_);
        tlas_addr_buf_ = ctx_.create_buffer(
            addr_size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
    void* addr_mapped = nullptr;
    vkMapMemory(ctx_.device, tlas_addr_buf_.memory, 0, addr_size, 0, &addr_mapped);
    std::memcpy(addr_mapped, addrs.data(), addr_size);
    vkUnmapMemory(ctx_.device, tlas_addr_buf_.memory);

    VkDeviceSize inst_size = instances.size() * sizeof(VkAccelerationStructureInstanceKHR);
    if (tlas_inst_buf_.size < inst_size) {
        defer_destroy(tlas_inst_buf_);
        tlas_inst_buf_ = ctx_.create_buffer(
            inst_size,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
    void* mapped = nullptr;
    vkMapMemory(ctx_.device, tlas_inst_buf_.memory, 0, inst_size, 0, &mapped);
    std::memcpy(mapped, instances.data(), inst_size);
    vkUnmapMemory(ctx_.device, tlas_inst_buf_.memory);

    VkAccelerationStructureGeometryInstancesDataKHR inst_data{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    inst_data.arrayOfPointers = VK_FALSE;
    inst_data.data.deviceAddress = ctx_.get_buffer_device_address(tlas_inst_buf_.buffer);

    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geom.geometry.instances = inst_data;

    uint32_t inst_count = uint32_t(instances.size());
    VkAccelerationStructureBuildGeometryInfoKHR bgi{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    bgi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    bgi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    bgi.geometryCount = 1;
    bgi.pGeometries = &geom;

    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    ctx_.pfnGetAccelerationStructureBuildSizesKHR(ctx_.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bgi, &inst_count, &sizes);

    defer_destroy_as(tlas_, tlas_buf_);
    tlas_buf_ = ctx_.create_buffer(
        sizes.accelerationStructureSize,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VkAccelerationStructureCreateInfoKHR asci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    asci.buffer = tlas_buf_.buffer;
    asci.size = sizes.accelerationStructureSize;
    asci.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    ctx_.pfnCreateAccelerationStructureKHR(ctx_.device, &asci, nullptr, &tlas_);

    if (tlas_scratch_buf_.size < sizes.buildScratchSize) {
        defer_destroy(tlas_scratch_buf_);
        tlas_scratch_buf_ = ctx_.create_buffer(
            sizes.buildScratchSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    }

    bgi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bgi.dstAccelerationStructure = tlas_;
    bgi.scratchData.deviceAddress = ctx_.get_buffer_device_address(tlas_scratch_buf_.buffer);

    VkAccelerationStructureBuildRangeInfoKHR range{inst_count, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* p_range = &range;

    VkCommandBuffer cmd = ctx_.begin_single_time_commands();
    ctx_.pfnCmdBuildAccelerationStructuresKHR(cmd, 1, &bgi, &p_range);
    ctx_.end_single_time_commands(cmd);

    for (int i = 0; i < VkContext::MAX_FRAMES_IN_FLIGHT; ++i) {
        VkWriteDescriptorSetAccelerationStructureKHR as_write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        as_write.accelerationStructureCount = 1;
        as_write.pAccelerationStructures = &tlas_;

        VkDescriptorBufferInfo sbi{tlas_addr_buf_.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].pNext = &as_write;
        writes[0].dstSet = scene_sets_[i];
        writes[0].dstBinding = 3;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = scene_sets_[i];
        writes[1].dstBinding = 4;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].pBufferInfo = &sbi;

        vkUpdateDescriptorSets(ctx_.device, 2, writes, 0, nullptr);
    }
    tlas_dirty_ = false;
    tlas_urgent_ = false;
    tlas_cooldown_ = 8;
    last_tlas_center_ = center;
    has_tlas_center_ = true;
}

void Renderer::ensure_nearby_blas(const Vec3& center) {
    if (!ctx_.rt_supported || !pending_uploads_.empty()) return;
    // Pass 1: Always build urgent (newly edited/replaced) chunks within RT range on the same frame
    // so breaking/placing a block never leaves a hole in the TLAS.
    for (auto& [cp, gm] : chunk_meshes_) {
        if (!gm.blas_urgent || gm.blas != VK_NULL_HANDLE) continue;
        if (gm.opaque_index_count == 0 || gm.opaque_vertex_count == 0) {
            gm.blas_urgent = false;
            continue;
        }
        Vec3 c_center(cp.x * Chunk::SIZE_X + Chunk::SIZE_X * 0.5f,
                      cp.y * Chunk::SIZE_Y + Chunk::SIZE_Y * 0.5f,
                      cp.z * Chunk::SIZE_Z + Chunk::SIZE_Z * 0.5f);
        if (glm::length(c_center - center) > 124.0f) {
            gm.blas_urgent = false;
            continue;
        }
        build_chunk_blas(gm);
        gm.blas_urgent = false;
        tlas_dirty_ = true;
        tlas_urgent_ = true;
    }

    // Pass 2: Incrementally build up to 8 remaining nearby chunks when enabling RT or moving
    int built = 0;
    constexpr int MAX_BLAS_PER_FRAME = 8;
    for (auto& [cp, gm] : chunk_meshes_) {
        if (gm.opaque_index_count == 0 || gm.opaque_vertex_count == 0) continue;
        if (gm.blas != VK_NULL_HANDLE) continue;
        Vec3 c_center(cp.x * Chunk::SIZE_X + Chunk::SIZE_X * 0.5f,
                      cp.y * Chunk::SIZE_Y + Chunk::SIZE_Y * 0.5f,
                      cp.z * Chunk::SIZE_Z + Chunk::SIZE_Z * 0.5f);
        if (glm::length(c_center - center) > 124.0f) continue;
        build_chunk_blas(gm);
        tlas_dirty_ = true;
        if (++built >= MAX_BLAS_PER_FRAME) break;
    }
}

void Renderer::rebuild_chunk_grid() {
    chunk_grid_dirty_ = false;
    if (chunk_meshes_.empty()) {
        grid_min_cx_ = 0; grid_max_cx_ = -1;
        grid_min_cy_ = 0; grid_max_cy_ = -1;
        grid_min_cz_ = 0; grid_max_cz_ = -1;
        chunk_grid_.clear();
        return;
    }
    int min_cx = INT32_MAX, max_cx = INT32_MIN;
    int min_cy = INT32_MAX, max_cy = INT32_MIN;
    int min_cz = INT32_MAX, max_cz = INT32_MIN;
    for (const auto& [cp, gm] : chunk_meshes_) {
        min_cx = std::min(min_cx, cp.x); max_cx = std::max(max_cx, cp.x);
        min_cy = std::min(min_cy, cp.y); max_cy = std::max(max_cy, cp.y);
        min_cz = std::min(min_cz, cp.z); max_cz = std::max(max_cz, cp.z);
    }
    grid_min_cx_ = min_cx; grid_max_cx_ = max_cx;
    grid_min_cy_ = min_cy; grid_max_cy_ = max_cy;
    grid_min_cz_ = min_cz; grid_max_cz_ = max_cz;
    const int cdim_x = max_cx - min_cx + 1;
    const int cdim_y = max_cy - min_cy + 1;
    const int cdim_z = max_cz - min_cz + 1;
    chunk_grid_.assign(size_t(cdim_x) * size_t(cdim_y) * size_t(cdim_z), nullptr);
    for (const auto& [cp, gm] : chunk_meshes_) {
        chunk_grid_[size_t(cp.x - min_cx) + size_t(cdim_x) * (size_t(cp.y - min_cy) + size_t(cdim_y) * size_t(cp.z - min_cz))] = &gm;
    }
}

void Renderer::upload_chunk_mesh(const IVec3& cpos, const ChunkMeshData& mesh) {
    remove_chunk_mesh(cpos);

    // Even empty or completely solid chunks MUST be stored so the visibility graph
    // knows whether each 16x16x16 section is open air (ALL_OPEN) or solid rock (ALL_BLOCKED).
    if (mesh.empty()) {
        ChunkGPUMesh gm;
        gm.sections = mesh.sections;
        chunk_meshes_[cpos] = std::move(gm);
        chunk_grid_dirty_ = true;
        return;
    }

    const VkBufferUsageFlags rt_flags = ctx_.rt_supported
        ? (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR)
        : 0;

    auto stage_async = [&](const void* data, VkDeviceSize size, VkBufferUsageFlags usage) -> VkBufferAlloc {
        if (size == 0) return {};
        VkBufferAlloc stg = ctx_.create_buffer(
            size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (stg.buffer == VK_NULL_HANDLE) return {};
        void* mapped = nullptr;
        vkMapMemory(ctx_.device, stg.memory, 0, size, 0, &mapped);
        std::memcpy(mapped, data, size);
        vkUnmapMemory(ctx_.device, stg.memory);

        VkBufferAlloc dev = ctx_.create_buffer(
            size, VK_BUFFER_USAGE_TRANSFER_DST_BIT | usage,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (dev.buffer == VK_NULL_HANDLE) {
            ctx_.destroy_buffer(stg);
            return {};
        }

        pending_uploads_.push_back({stg, dev.buffer, size});
        return dev;
    };

    ChunkGPUMesh gm;
    gm.sections = mesh.sections;
    for (int s = 0; s < SECTIONS_PER_CHUNK; ++s) {
        if (gm.sections[s].has_geometry()) ++total_sections_with_geo_;
    }
    if (!mesh.opaque_indices.empty()) {
        gm.opaque_vb = stage_async(mesh.opaque_vertices.data(),
                                   mesh.opaque_vertices.size() * sizeof(VoxelVertex),
                                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rt_flags);
        gm.opaque_ib = stage_async(mesh.opaque_indices.data(),
                                   mesh.opaque_indices.size() * sizeof(uint32_t),
                                   VK_BUFFER_USAGE_INDEX_BUFFER_BIT | rt_flags);
        gm.opaque_index_count = uint32_t(mesh.opaque_indices.size());
        gm.opaque_vertex_count = uint32_t(mesh.opaque_vertices.size());
    }
    if (!mesh.water_indices.empty()) {
        gm.water_vb = stage_async(mesh.water_vertices.data(),
                                  mesh.water_vertices.size() * sizeof(VoxelVertex),
                                  VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        gm.water_ib = stage_async(mesh.water_indices.data(),
                                  mesh.water_indices.size() * sizeof(uint32_t),
                                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        gm.water_index_count = uint32_t(mesh.water_indices.size());
    }

    Vec3 c_center(cpos.x * Chunk::SIZE_X + Chunk::SIZE_X * 0.5f,
                  cpos.y * Chunk::SIZE_Y + Chunk::SIZE_Y * 0.5f,
                  cpos.z * Chunk::SIZE_Z + Chunk::SIZE_Z * 0.5f);
    const bool in_rt_range = !has_tlas_center_ || glm::length(c_center - last_tlas_center_) <= 128.0f;
    gm.blas_urgent = ctx_.rt_supported && in_rt_range;
    chunk_meshes_[cpos] = std::move(gm);
    chunk_grid_dirty_ = true;
    if (in_rt_range) {
        tlas_dirty_ = true;
        tlas_urgent_ = true;
    }
}

void Renderer::remove_chunk_mesh(const IVec3& cpos) {
    auto it = chunk_meshes_.find(cpos);
    if (it == chunk_meshes_.end()) return;
    for (int s = 0; s < SECTIONS_PER_CHUNK; ++s) {
        if (it->second.sections[s].has_geometry() && total_sections_with_geo_ > 0) {
            --total_sections_with_geo_;
        }
    }
    auto cancel_pending = [&](VkBuffer buf) {
        if (buf == VK_NULL_HANDLE || pending_uploads_.empty()) return;
        for (auto pit = pending_uploads_.begin(); pit != pending_uploads_.end();) {
            if (pit->dst_buffer == buf) {
                ctx_.destroy_buffer(pit->staging);
                pit = pending_uploads_.erase(pit);
            } else {
                ++pit;
            }
        }
    };
    cancel_pending(it->second.opaque_vb.buffer);
    cancel_pending(it->second.opaque_ib.buffer);
    cancel_pending(it->second.water_vb.buffer);
    cancel_pending(it->second.water_ib.buffer);

    defer_destroy_as(it->second.blas, it->second.blas_buf);
    defer_destroy(it->second.opaque_vb);
    defer_destroy(it->second.opaque_ib);
    defer_destroy(it->second.water_vb);
    defer_destroy(it->second.water_ib);
    chunk_meshes_.erase(it);
    chunk_grid_dirty_ = true;
    Vec3 c_center(cpos.x * Chunk::SIZE_X + Chunk::SIZE_X * 0.5f,
                  cpos.y * Chunk::SIZE_Y + Chunk::SIZE_Y * 0.5f,
                  cpos.z * Chunk::SIZE_Z + Chunk::SIZE_Z * 0.5f);
    if (!has_tlas_center_ || glm::length(c_center - last_tlas_center_) <= 128.0f) {
        tlas_dirty_ = true;
        tlas_urgent_ = true;
    }
}

void Renderer::clear_all_chunks() {
    for (auto& pu : pending_uploads_) {
        ctx_.destroy_buffer(pu.staging);
    }
    pending_uploads_.clear();
    for (auto& [cp, gm] : chunk_meshes_) {
        defer_destroy_as(gm.blas, gm.blas_buf);
        defer_destroy(gm.opaque_vb);
        defer_destroy(gm.opaque_ib);
        defer_destroy(gm.water_vb);
        defer_destroy(gm.water_ib);
    }
    chunk_meshes_.clear();
    total_sections_with_geo_ = 0;
    chunk_grid_dirty_ = true;
    defer_destroy_as(tlas_, tlas_buf_);
    has_tlas_center_ = false;
    tlas_dirty_ = true;
    for (bool& v : hiz_valid_) v = false;
    hiz_pyramid_.invalidate();
}

void Renderer::begin_ui() {
    ui_vertices_.clear();
    ui_indices_.clear();
    ui_clip_stack_.clear();
    ui_batches_.clear();
    VkRect2D full{{0, 0}, ctx_.swapchain_extent};
    ui_clip_stack_.push_back(full);
    ui_batches_.push_back({0, 0, full});
}

void Renderer::push_ui_clip(float x, float y, float w, float h) {
    if (!ui_batches_.empty()) {
        ui_batches_.back().index_count = uint32_t(ui_indices_.size()) - ui_batches_.back().first_index;
    }
    const VkRect2D parent = ui_clip_stack_.empty() ? VkRect2D{{0, 0}, ctx_.swapchain_extent} : ui_clip_stack_.back();
    const int32_t px0 = parent.offset.x;
    const int32_t py0 = parent.offset.y;
    const int32_t px1 = px0 + int32_t(parent.extent.width);
    const int32_t py1 = py0 + int32_t(parent.extent.height);

    const int32_t cx0 = std::clamp(int32_t(std::floor(x)), px0, px1);
    const int32_t cy0 = std::clamp(int32_t(std::floor(y)), py0, py1);
    const int32_t cx1 = std::clamp(int32_t(std::ceil(x + w)), cx0, px1);
    const int32_t cy1 = std::clamp(int32_t(std::ceil(y + h)), cy0, py1);

    VkRect2D clipped{{cx0, cy0}, {uint32_t(std::max(0, cx1 - cx0)), uint32_t(std::max(0, cy1 - cy0))}};
    ui_clip_stack_.push_back(clipped);
    ui_batches_.push_back({uint32_t(ui_indices_.size()), 0, clipped});
}

void Renderer::pop_ui_clip() {
    if (!ui_batches_.empty()) {
        ui_batches_.back().index_count = uint32_t(ui_indices_.size()) - ui_batches_.back().first_index;
    }
    if (ui_clip_stack_.size() > 1) {
        ui_clip_stack_.pop_back();
    }
    VkRect2D cur = ui_clip_stack_.empty() ? VkRect2D{{0, 0}, ctx_.swapchain_extent} : ui_clip_stack_.back();
    ui_batches_.push_back({uint32_t(ui_indices_.size()), 0, cur});
}

void Renderer::draw_rect(float x, float y, float w, float h, const Vec4& color) {
    if (ui_vertices_.size() + 4 > MAX_UI_VERTS || ui_indices_.size() + 6 > MAX_UI_INDICES) return;
    uint32_t base = uint32_t(ui_vertices_.size());
    ui_vertices_.push_back({{x, y}, {0, 0}, color, 0, 0});
    ui_vertices_.push_back({{x + w, y}, {1, 0}, color, 0, 0});
    ui_vertices_.push_back({{x + w, y + h}, {1, 1}, color, 0, 0});
    ui_vertices_.push_back({{x, y + h}, {0, 1}, color, 0, 0});
    ui_indices_.insert(ui_indices_.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}

void Renderer::draw_rect_outline(float x, float y, float w, float h, float t, const Vec4& color) {
    draw_rect(x, y, w, t, color);
    draw_rect(x, y + h - t, w, t, color);
    draw_rect(x, y + t, t, h - 2 * t, color);
    draw_rect(x + w - t, y + t, t, h - 2 * t, color);
}

void Renderer::draw_text(float x, float y, const std::string& text, const Vec4& color, float scale) {
    float cx = x;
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
        if (codepoint >= font_.glyphs.size() || !font_.glyphs[codepoint].valid) codepoint = '?';
        const auto& g = font_.glyphs[codepoint];
        if (!g.valid) {
            cx += 8.0f * scale;
            continue;
        }
        if (ui_vertices_.size() + 4 > MAX_UI_VERTS || ui_indices_.size() + 6 > MAX_UI_INDICES) break;
        uint32_t base = uint32_t(ui_vertices_.size());
        float w = g.w * scale;
        float h = g.h * scale;
        ui_vertices_.push_back({{cx, y}, {g.u0, g.v0}, color, 1, 0});
        ui_vertices_.push_back({{cx + w, y}, {g.u1, g.v0}, color, 1, 0});
        ui_vertices_.push_back({{cx + w, y + h}, {g.u1, g.v1}, color, 1, 0});
        ui_vertices_.push_back({{cx, y + h}, {g.u0, g.v1}, color, 1, 0});
        ui_indices_.insert(ui_indices_.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        cx += g.advance * scale;
    }
}

void Renderer::draw_block_icon(float x, float y, float size, uint16_t block_id, float alpha) {
    if (block_id == 0 || ui_vertices_.size() + 4 > MAX_UI_VERTS || ui_indices_.size() + 6 > MAX_UI_INDICES) return;
    Vec4 col(1.0f, 1.0f, 1.0f, alpha);
    uint32_t base = uint32_t(ui_vertices_.size());
    ui_vertices_.push_back({{x, y}, {0, 0}, col, 2, int32_t(block_id)});
    ui_vertices_.push_back({{x + size, y}, {1, 0}, col, 2, int32_t(block_id)});
    ui_vertices_.push_back({{x + size, y + size}, {1, 1}, col, 2, int32_t(block_id)});
    ui_vertices_.push_back({{x, y + size}, {0, 1}, col, 2, int32_t(block_id)});
    ui_indices_.insert(ui_indices_.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}

float Renderer::measure_text(const std::string& text, float scale) const {
    return font_.measure_width(text, scale);
}

void Renderer::render_frame(const FrameRenderParams& params) {
    vkWaitForFences(ctx_.device, 1, &ctx_.in_flight_fences[current_frame_], VK_TRUE, UINT64_MAX);
    flush_pending_deletes();

    const bool use_fg = params.frame_gen && params.render_world &&
                        fg_pipeline_ != VK_NULL_HANDLE && ctx_.swapchain_images.size() >= 2;
    uint32_t img_idx = 0;
    if (!use_fg) {
        VkResult res = ctx_.dlss.acquire_next_image(
            ctx_.device, ctx_.swapchain, UINT64_MAX,
            ctx_.image_available_sems[current_frame_], VK_NULL_HANDLE, &img_idx);

        if (res == VK_ERROR_OUT_OF_DATE_KHR) {
            ctx_.dlss.wait_idle(ctx_.device);
            fsr4_.destroy_context();
            ctx_.recreate_swapchain(ctx_.vsync_enabled());
            update_post_descriptor();
            has_prev_vp_ = false;
            has_fg_prev_ = false;
            return;
        }
        vkResetFences(ctx_.device, 1, &ctx_.in_flight_fences[current_frame_]);
    }

    if (tlas_cooldown_ > 0) --tlas_cooldown_;
    const bool any_rt_requested = params.rt_shadows || params.rt_reflections || params.rt_ao;
    if (ctx_.rt_supported && any_rt_requested) {
        // Flush pending chunk uploads before building BLAS/TLAS so edited chunks are
        // immediately present in the TLAS on the very same frame (prevents 1-frame flash).
        if (!pending_uploads_.empty()) {
            VkCommandBuffer up_cmd = ctx_.begin_single_time_commands();
            for (auto& pu : pending_uploads_) {
                VkBufferCopy copy{0, 0, pu.size};
                vkCmdCopyBuffer(up_cmd, pu.staging.buffer, pu.dst_buffer, 1, &copy);
                defer_destroy(pu.staging);
            }
            pending_uploads_.clear();
            ctx_.end_single_time_commands(up_cmd);
        }
        ensure_nearby_blas(params.camera_pos);
        const bool tlas_due = tlas_urgent_ || (tlas_dirty_ && tlas_cooldown_ == 0);
        if (tlas_ == VK_NULL_HANDLE || tlas_due || !has_tlas_center_ ||
            glm::length(params.camera_pos - last_tlas_center_) > 24.0f) {
            rebuild_tlas(params.camera_pos);
        }
    }

    const float rscale = fsr_render_scale(params.fsr_mode);
    const uint32_t render_w = std::max(1u, uint32_t(float(ctx_.swapchain_extent.width) * rscale));
    const uint32_t render_h = std::max(1u, uint32_t(float(ctx_.swapchain_extent.height) * rscale));
    const bool use_rt_shadows = ctx_.rt_supported && (tlas_ != VK_NULL_HANDLE) && params.rt_shadows;
    const bool use_rt_refl = ctx_.rt_supported && (tlas_ != VK_NULL_HANDLE) && params.rt_reflections;
    const bool use_rt_ao = ctx_.rt_supported && (tlas_ != VK_NULL_HANDLE) && params.rt_ao;

    // Update UBO + Halton(2, 3) sub-pixel jitter
    auto halton = [](uint32_t idx, uint32_t base) {
        float f = 1.0f, r = 0.0f;
        while (idx > 0) {
            f /= float(base);
            r += f * float(idx % base);
            idx /= base;
        }
        return r;
    };

    Mat4 proj = params.proj;
    proj[1][1] *= -1.0f; // Vulkan Y-flip
    const Mat4 unjittered_proj = proj;
    Mat4 unjittered_vp = unjittered_proj * params.view;

    const bool want_fsr4 = params.aa_mode == AAMode::FSR4 && params.fsr_mode != FSRMode::Off &&
                           params.fsr_mode != FSRMode::DLAA && fsr4_available();
    const bool fsr4_ready = want_fsr4 && fsr4_.ensure_context(ctx_, ctx_.swapchain_extent.width, ctx_.swapchain_extent.height);

    Vec2 jitter_px(0.0f);
    Vec2 jitter_ndc(0.0f);
    if (params.fsr_mode != FSRMode::Off) {
        if (!fsr4_ready || !fsr4_.query_jitter(render_w, ctx_.swapchain_extent.width, frame_index_, jitter_px.x, jitter_px.y)) {
            uint32_t sample_idx = (frame_index_ % 8) + 1;
            jitter_px.x = halton(sample_idx, 2) - 0.5f;
            jitter_px.y = halton(sample_idx, 3) - 0.5f;
        }
        jitter_ndc.x = (jitter_px.x * 2.0f) / float(render_w);
        jitter_ndc.y = (jitter_px.y * 2.0f) / float(render_h);
        proj[2][0] -= jitter_ndc.x;
        proj[2][1] -= jitter_ndc.y;
    }
    Mat4 vp = proj * params.view;
    if (!has_prev_vp_) {
        prev_view_proj_ = unjittered_vp;
    }

    // One shadow map covers a broad area. Near it we use detailed PCF; farther
    // away the shader switches to a wider, cheaper filter.
    constexpr float SHADOW_RADIUS = 128.0f;
    constexpr float SHADOW_LIGHT_DIST = 256.0f;
    constexpr float SHADOW_FAR = 512.0f;
    Vec3 sun_d = glm::normalize(params.lighting.sun_dir);
    Vec3 up = (std::abs(sun_d.y) > 0.95f) ? Vec3(0.0f, 0.0f, 1.0f) : Vec3(0.0f, 1.0f, 0.0f);
    Mat4 light_view = glm::lookAt(params.camera_pos + sun_d * SHADOW_LIGHT_DIST, params.camera_pos, up);
    Mat4 light_proj = glm::ortho(-SHADOW_RADIUS, SHADOW_RADIUS, -SHADOW_RADIUS, SHADOW_RADIUS, 1.0f, SHADOW_FAR);
    light_proj[1][1] *= -1.0f;
    Mat4 light_vp = light_proj * light_view;

    // Snap the shadow projection to light-space texel boundaries to prevent shimmering.
    Vec4 shadow_origin = light_vp * Vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const float half_map = float(VkContext::SHADOW_MAP_SIZE) * 0.5f;
    Vec2 texel_coord = Vec2(shadow_origin.x, shadow_origin.y) * half_map;
    Vec2 texel_offset = (glm::round(texel_coord) - texel_coord) / half_map;
    light_proj[3][0] += texel_offset.x;
    light_proj[3][1] += texel_offset.y;
    light_vp = light_proj * light_view;

    SceneUBO ubo{};
    ubo.view_proj = vp;
    ubo.inv_view_proj = glm::inverse(vp);
    ubo.light_view_proj = light_vp;
    ubo.prev_view_proj = prev_view_proj_;
    ubo.jitter_params = Vec4(jitter_ndc.x, jitter_ndc.y, float(frame_index_ & 1023u), 0.0f);
    ubo.camera_pos = Vec4(params.camera_pos, 1.0f);
    ubo.sun_dir = Vec4(params.lighting.sun_dir, params.lighting.daylight);
    ubo.sun_color = Vec4(params.lighting.sun_color, params.lighting.sun_energy);
    ubo.moon_dir = Vec4(params.lighting.moon_dir, params.lighting.twilight);
    ubo.moon_color = Vec4(params.lighting.moon_color, params.lighting.moon_energy);
    ubo.ambient_color = Vec4(params.lighting.ambient_color, params.lighting.ambient_energy);
    ubo.fog_color = Vec4(params.lighting.fog_color, params.fog_start);
    ubo.fog_params = Vec4(params.fog_end, params.time, params.underwater_amount,
                          float(ctx_.swapchain_extent.width) / std::max(1.0f, float(ctx_.swapchain_extent.height)));
    ubo.ore_layers = Vec4(float(block_reg_->iron_ore_layer),
                          float(block_reg_->diamond_ore_layer),
                          float(block_reg_->torch_layer),
                          float(std::min<size_t>(params.torches.size(), 16)));
    ubo.extra_layers = Vec4(float(block_reg_->lava_layer),
                            float(block_reg_->water_still_layer),
                            0.0f, 0.0f);
    ubo.shadow_params = Vec4(1.0f / float(VkContext::SHADOW_MAP_SIZE),
                             ((params.shadows_enabled || use_rt_shadows) && params.lighting.sun_energy > 0.01f) ? 1.0f : 0.0f,
                             SHADOW_RADIUS, use_rt_ao ? 1.0f : 0.0f);
    ubo.rt_params = Vec4(use_rt_shadows ? 1.0f : 0.0f,
                         use_rt_refl ? 1.0f : 0.0f,
                         float(int(params.fsr_mode)),
                         rscale);
    for (size_t i = 0; i < std::min<size_t>(params.torches.size(), 16); ++i) {
        ubo.torch_positions[i] = Vec4(params.torches[i], 14.0f);
    }
    std::memcpy(ubo_mapped_[current_frame_], &ubo, sizeof(ubo));

    // Upload UI buffers (persistently mapped, zero map/unmap syscalls)
    if (!ui_vertices_.empty()) {
        std::memcpy(ui_vb_mapped_[current_frame_], ui_vertices_.data(), ui_vertices_.size() * sizeof(UIVertex));
        std::memcpy(ui_ib_mapped_[current_frame_], ui_indices_.data(), ui_indices_.size() * sizeof(uint32_t));
    }

    VkCommandBuffer cmd = ctx_.command_buffers[current_frame_];
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(cmd, &bi);

    // Flush batched async chunk mesh uploads on the GPU timeline (zero vkQueueWaitIdle stalls!)
    if (!pending_uploads_.empty()) {
        for (auto& pu : pending_uploads_) {
            VkBufferCopy copy{0, 0, pu.size};
            vkCmdCopyBuffer(cmd, pu.staging.buffer, pu.dst_buffer, 1, &copy);
            defer_destroy(pu.staging);
        }
        pending_uploads_.clear();

        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                             0, 1, &mb, 0, nullptr, 0, nullptr);
    }

    VkViewport viewport{0.0f, 0.0f, float(ctx_.swapchain_extent.width), float(ctx_.swapchain_extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, ctx_.swapchain_extent};

    // --- Pass 0: Directional Sun Shadow Map ---
    culling_stats_ = {};
    {
        VkClearValue clear{};
        clear.depthStencil = {1.0f, 0};

        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = ctx_.shadow_render_pass;
        rpbi.framebuffer = ctx_.shadow_framebuffer;
        rpbi.renderArea = {{0, 0}, {VkContext::SHADOW_MAP_SIZE, VkContext::SHADOW_MAP_SIZE}};
        rpbi.clearValueCount = 1;
        rpbi.pClearValues = &clear;

        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        if (params.render_world && (params.shadows_enabled || use_rt_shadows) && params.lighting.sun_energy > 0.01f) {
            VkViewport svp{0.0f, 0.0f, float(VkContext::SHADOW_MAP_SIZE), float(VkContext::SHADOW_MAP_SIZE), 0.0f, 1.0f};
            VkRect2D ssc{{0, 0}, {VkContext::SHADOW_MAP_SIZE, VkContext::SHADOW_MAP_SIZE}};
            vkCmdSetViewport(cmd, 0, 1, &svp);
            vkCmdSetScissor(cmd, 0, 1, &ssc);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadow_pipeline_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_pipe_layout_, 0, 1, &scene_sets_[current_frame_], 0, nullptr);
            const Frustum light_frustum = Frustum::from_view_proj(light_vp);
            VkDeviceSize zero = 0;
            for (const auto& [cp, gm] : chunk_meshes_) {
                if (gm.opaque_index_count == 0) continue;
                const Vec3 chunk_origin(float(cp.x * Chunk::SIZE_X), float(cp.y * Chunk::SIZE_Y), float(cp.z * Chunk::SIZE_Z));
                const float cx = chunk_origin.x + Chunk::SIZE_X * 0.5f;
                const float cz = chunk_origin.z + Chunk::SIZE_Z * 0.5f;
                if (std::abs(cx - params.camera_pos.x) > SHADOW_RADIUS + 48.0f + Chunk::SIZE_X * 0.5f ||
                    std::abs(cz - params.camera_pos.z) > SHADOW_RADIUS + 48.0f + Chunk::SIZE_Z * 0.5f) {
                    continue;
                }
                bool bound = false;
                uint32_t run_first = 0;
                uint32_t run_count = 0;
                auto flush_shadow_run = [&]() {
                    if (run_count == 0) return;
                    if (!bound) {
                        Vec4 offset(chunk_origin, 0.0f);
                        vkCmdPushConstants(cmd, scene_pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Vec4), &offset);
                        vkCmdBindVertexBuffers(cmd, 0, 1, &gm.opaque_vb.buffer, &zero);
                        vkCmdBindIndexBuffer(cmd, gm.opaque_ib.buffer, 0, VK_INDEX_TYPE_UINT32);
                        bound = true;
                    }
                    vkCmdDrawIndexed(cmd, run_count, 1, run_first, 0, 0);
                    run_count = 0;
                };
                for (int s = 0; s < SECTIONS_PER_CHUNK; ++s) {
                    const auto& sec = gm.sections[s];
                    if (!sec.has_opaque()) continue;
                    ++culling_stats_.shadow_sections_total;
                    if (params.occlusion_culling &&
                        !light_frustum.intersects_aabb(chunk_origin + sec.min_local, chunk_origin + sec.max_local)) {
                        flush_shadow_run();
                        continue;
                    }
                    if (run_count == 0) {
                        run_first = sec.opaque_first_index;
                        run_count = sec.opaque_index_count;
                    } else if (run_first + run_count == sec.opaque_first_index) {
                        run_count += sec.opaque_index_count;
                    } else {
                        flush_shadow_run();
                        run_first = sec.opaque_first_index;
                        run_count = sec.opaque_index_count;
                    }
                    ++culling_stats_.shadow_sections_drawn;
                }
                flush_shadow_run();
            }
        }
        vkCmdEndRenderPass(cmd);
    }

    // --- Pass 1: Offscreen 3D Scene (Color + Motion Vectors + Depth) ---
    {
        VkClearValue clears[3]{};
        clears[0].color = {{0.05f, 0.08f, 0.14f, 1.0f}};
        clears[1].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
        clears[2].depthStencil = {1.0f, 0};

        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = ctx_.scene_render_pass;
        rpbi.framebuffer = ctx_.scene_framebuffer;
        rpbi.renderArea = {{0, 0}, ctx_.swapchain_extent};
        rpbi.clearValueCount = 3;
        rpbi.pClearValues = clears;

        VkViewport scene_vp{0.0f, 0.0f, float(render_w), float(render_h), 0.0f, 1.0f};
        VkRect2D scene_sc{{0, 0}, {render_w, render_h}};
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdSetViewport(cmd, 0, 1, &scene_vp);
        vkCmdSetScissor(cmd, 0, 1, &scene_sc);

        if (params.render_world) {
            // Sky
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky_pipeline_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_pipe_layout_, 0, 1, &scene_sets_[current_frame_], 0, nullptr);
            vkCmdDraw(cmd, 3, 1, 0, 0);

            // --- Multi-Stage Advanced Culling ---
            // Stage 1: Build CPU Hi-Z max-depth pyramid from completed frame N-2 GPU downsample
            if (params.occlusion_culling && hiz_valid_[current_frame_] && hiz_mapped_[current_frame_]) {
                hiz_pyramid_.build_from_base(hiz_mapped_[current_frame_],
                                             hiz_vp_[current_frame_],
                                             hiz_cam_pos_[current_frame_]);
            } else {
                hiz_pyramid_.invalidate();
            }

            const Frustum cam_frustum = Frustum::from_view_proj(unjittered_vp);
            auto fdiv = [](int32_t a, int32_t b) {
                int32_t q = a / b;
                int32_t r = a % b;
                if (r != 0 && ((r < 0) != (b < 0))) --q;
                return q;
            };

            visible_sections_.clear();

            if (params.occlusion_culling && !chunk_meshes_.empty()) {
                if (chunk_grid_dirty_) {
                    rebuild_chunk_grid();
                }
                culling_stats_.total_sections_with_geo = total_sections_with_geo_;

                const int min_cx = grid_min_cx_, max_cx = grid_max_cx_;
                const int min_cy = grid_min_cy_, max_cy = grid_max_cy_;
                const int min_cz = grid_min_cz_, max_cz = grid_max_cz_;
                const int cdim_x = max_cx - min_cx + 1;
                const int cdim_y = max_cy - min_cy + 1;

                const IVec3 cam_sc{
                    fdiv(int32_t(std::floor(params.camera_pos.x)), SUBCHUNK_SIZE),
                    fdiv(int32_t(std::floor(params.camera_pos.y)), SUBCHUNK_SIZE),
                    fdiv(int32_t(std::floor(params.camera_pos.z)), SUBCHUNK_SIZE)
                };

                const int min_sx = std::min(min_cx, cam_sc.x);
                const int max_sx = std::max(max_cx, cam_sc.x);
                const int min_sy = std::min(min_cy * SECTIONS_PER_CHUNK, cam_sc.y);
                const int max_sy = std::max((max_cy + 1) * SECTIONS_PER_CHUNK - 1, cam_sc.y);
                const int min_sz = std::min(min_cz, cam_sc.z);
                const int max_sz = std::max(max_cz, cam_sc.z);

                const int dim_x = max_sx - min_sx + 1;
                const int dim_y = max_sy - min_sy + 1;
                const int dim_z = max_sz - min_sz + 1;
                const int loaded_max_sy = (max_cy + 1) * SECTIONS_PER_CHUNK - 1;

                auto chunk_at = [&](int cx, int cy, int cz) -> const ChunkGPUMesh* {
                    if (cx < min_cx || cx > max_cx || cy < min_cy || cy > max_cy || cz < min_cz || cz > max_cz) {
                        return nullptr;
                    }
                    return chunk_grid_[size_t(cx - min_cx) + size_t(cdim_x) * (size_t(cy - min_cy) + size_t(cdim_y) * size_t(cz - min_cz))];
                };

                // Stage 2: Monotonic Visibility-Graph BFS (reuses persistent scratch buffers — zero heap allocs!)
                const size_t sec_grid_size = size_t(dim_x) * size_t(dim_y) * size_t(dim_z);
                expanded_exits_.assign(sec_grid_size, 0);
                rendered_flag_.assign(sec_grid_size, 0);

                auto sec_idx_of = [&](const IVec3& sc) -> size_t {
                    return size_t(sc.x - min_sx) + size_t(dim_x) * (size_t(sc.y - min_sy) + size_t(dim_y) * size_t(sc.z - min_sz));
                };

                bfs_queue_.clear();
                bfs_queue_.push_back({cam_sc, 6, 0, 0});

                for (size_t qh = 0; qh < bfs_queue_.size(); ++qh) {
                    const BFSNode cur = bfs_queue_[qh];
                    const size_t gidx = sec_idx_of(cur.sc);

                    const int cy = fdiv(cur.sc.y, SECTIONS_PER_CHUNK);
                    const int local_s = cur.sc.y - cy * SECTIONS_PER_CHUNK;
                    const ChunkGPUMesh* gm = chunk_at(cur.sc.x, cy, cur.sc.z);

                    SectionVisibility vis{SectionVisibility::ALL_BLOCKED};
                    if (gm != nullptr) {
                        const auto& sec = gm->sections[local_s];
                        vis = sec.visibility;

                        if (sec.has_geometry() && !rendered_flag_[gidx]) {
                            const Vec3 origin(float(cur.sc.x * Chunk::SIZE_X), float(cy * Chunk::SIZE_Y), float(cur.sc.z * Chunk::SIZE_Z));
                            const Vec3 wmin = origin + sec.min_local;
                            const Vec3 wmax = origin + sec.max_local;
                            if (cam_frustum.intersects_aabb(wmin, wmax)) {
                                rendered_flag_[gidx] = 1;
                                // Stage 3: GPU Hi-Z Occlusion Culling (culls sections behind mountains/hills)
                                if (cur.dist >= 1 && hiz_pyramid_.is_occluded(wmin, wmax, params.camera_pos)) {
                                    ++culling_stats_.culled_hiz;
                                } else {
                                    visible_sections_.push_back({IVec3(cur.sc.x, cy, cur.sc.z), gm, local_s, cur.dist});
                                }
                            }
                        }
                    } else if (cur.sc.y > loaded_max_sy) {
                        vis = {SectionVisibility::ALL_OPEN};
                    } else if (cur.entry_face == 6) {
                        vis = {SectionVisibility::ALL_OPEN};
                    }

                    const uint8_t exits = (cur.entry_face == 6) ? 0x3Fu : vis.reachable_from(cur.entry_face);
                    const uint8_t already = expanded_exits_[gidx];
                    const uint8_t fresh = exits & ~already;
                    if (fresh == 0) continue;

                    for (uint8_t dir = 0; dir < 6; ++dir) {
                        const uint8_t dbit = uint8_t(1u << dir);
                        if (!(fresh & dbit)) continue;
                        if (cur.dirs & (1u << opposite_face(dir))) continue;

                        const IVec3 nsc = cur.sc + face_offset(dir);
                        if (nsc.x < min_sx || nsc.x > max_sx ||
                            nsc.y < min_sy || nsc.y > max_sy ||
                            nsc.z < min_sz || nsc.z > max_sz) {
                            continue;
                        }

                        if (cur.dist >= 1) {
                            const Vec3 cmin(float(nsc.x * SUBCHUNK_SIZE), float(nsc.y * SUBCHUNK_SIZE), float(nsc.z * SUBCHUNK_SIZE));
                            const Vec3 cmax = cmin + Vec3(float(SUBCHUNK_SIZE));
                            if (!cam_frustum.intersects_aabb(cmin, cmax)) continue;
                        }

                        expanded_exits_[gidx] |= dbit;
                        bfs_queue_.push_back({nsc, opposite_face(dir), uint8_t(cur.dirs | dbit), uint16_t(cur.dist + 1)});
                    }
                }

                // Group visible sections by (distance_band, chunk_ptr, section_idx):
                // preserves front-to-back Early-Z order while binding each chunk's VB/IB/PushConstants ONCE.
                std::sort(visible_sections_.begin(), visible_sections_.end(),
                          [](const VisibleSection& a, const VisibleSection& b) {
                              const uint16_t ba = a.dist >> 2;
                              const uint16_t bb = b.dist >> 2;
                              if (ba != bb) return ba < bb;
                              if (a.gm != b.gm) return a.gm < b.gm;
                              return a.section_idx < b.section_idx;
                          });

                culling_stats_.drawn_sections = uint32_t(visible_sections_.size());
                const uint32_t accounted = culling_stats_.drawn_sections + culling_stats_.culled_hiz;
                culling_stats_.culled_frustum = (total_sections_with_geo_ > accounted) ? (total_sections_with_geo_ - accounted) : 0;
                culling_stats_.culled_cave_graph = 0;
            } else {
                // Occlusion culling OFF: plain frustum culling over all 16x16x16 sections (for A/B comparison)
                for (const auto& [cp, gm] : chunk_meshes_) {
                    const Vec3 origin(float(cp.x * Chunk::SIZE_X), float(cp.y * Chunk::SIZE_Y), float(cp.z * Chunk::SIZE_Z));
                    for (int s = 0; s < SECTIONS_PER_CHUNK; ++s) {
                        const auto& sec = gm.sections[s];
                        if (!sec.has_geometry()) continue;
                        ++culling_stats_.total_sections_with_geo;
                        if (cam_frustum.intersects_aabb(origin + sec.min_local, origin + sec.max_local)) {
                            visible_sections_.push_back({cp, &gm, s, 0});
                        } else {
                            ++culling_stats_.culled_frustum;
                        }
                    }
                }
                culling_stats_.drawn_sections = uint32_t(visible_sections_.size());
            }

            // Opaque Sections (Front-to-Back band order + Stage 4: Directional Face Bucket Culling)
            const bool use_rt_opaque = (use_rt_shadows || use_rt_ao) && chunk_rt_pipeline_ != VK_NULL_HANDLE;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, use_rt_opaque ? chunk_rt_pipeline_ : chunk_pipeline_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_pipe_layout_, 0, 1, &scene_sets_[current_frame_], 0, nullptr);
            VkDeviceSize zero = 0;
            const ChunkGPUMesh* bound_gm = nullptr;
            bool has_any_water = false;
            for (const auto& vs : visible_sections_) {
                const auto& sec = vs.gm->sections[vs.section_idx];
                if (sec.has_water()) has_any_water = true;
                if (!sec.has_opaque()) continue;

                const Vec3 origin(float(vs.chunk_pos.x * Chunk::SIZE_X),
                                  float(vs.chunk_pos.y * Chunk::SIZE_Y),
                                  float(vs.chunk_pos.z * Chunk::SIZE_Z));
                if (vs.gm != bound_gm) {
                    Vec4 offset(origin, 0.0f);
                    vkCmdPushConstants(cmd, scene_pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Vec4), &offset);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &vs.gm->opaque_vb.buffer, &zero);
                    vkCmdBindIndexBuffer(cmd, vs.gm->opaque_ib.buffer, 0, VK_INDEX_TYPE_UINT32);
                    bound_gm = vs.gm;
                }

                const uint32_t sec_tris = sec.opaque_index_count / 3;
                culling_stats_.total_visible_tris += sec_tris;

                if (params.occlusion_culling) {
                    const Vec3 wmin = origin + sec.min_local;
                    const Vec3 wmax = origin + sec.max_local;
                    const Vec3& cam = params.camera_pos;
                    const bool face_vis[7] = {
                        cam.z >= wmin.z - 0.001f, // 0: F (+Z)
                        cam.z <= wmax.z + 0.001f, // 1: B (-Z)
                        cam.x <= wmax.x + 0.001f, // 2: L (-X)
                        cam.x >= wmin.x - 0.001f, // 3: R (+X)
                        cam.y >= wmin.y - 0.001f, // 4: U (+Y)
                        cam.y <= wmax.y + 0.001f, // 5: D (-Y)
                        true                      // 6: Crossed plants
                    };

                    // Coalesce adjacent visible face buckets into minimal vkCmdDrawIndexed calls
                    uint32_t run_first = 0;
                    uint32_t run_count = 0;
                    uint32_t drawn_idx = 0;
                    for (int b = 0; b < 7; ++b) {
                        const auto& fb = sec.opaque_buckets[b];
                        if (fb.index_count == 0) continue;
                        if (face_vis[b]) {
                            if (run_count == 0) {
                                run_first = fb.first_index;
                                run_count = fb.index_count;
                            } else if (run_first + run_count == fb.first_index) {
                                run_count += fb.index_count;
                            } else {
                                vkCmdDrawIndexed(cmd, run_count, 1, run_first, 0, 0);
                                drawn_idx += run_count;
                                run_first = fb.first_index;
                                run_count = fb.index_count;
                            }
                        } else if (run_count > 0) {
                            vkCmdDrawIndexed(cmd, run_count, 1, run_first, 0, 0);
                            drawn_idx += run_count;
                            run_count = 0;
                        }
                    }
                    if (run_count > 0) {
                        vkCmdDrawIndexed(cmd, run_count, 1, run_first, 0, 0);
                        drawn_idx += run_count;
                    }
                    const uint32_t drawn_t = drawn_idx / 3;
                    culling_stats_.drawn_tris += drawn_t;
                    culling_stats_.culled_backface_tris += (sec_tris - drawn_t);
                } else {
                    vkCmdDrawIndexed(cmd, sec.opaque_index_count, 1, sec.opaque_first_index, 0, 0);
                    culling_stats_.drawn_tris += sec_tris;
                }
            }

            // Articulated Entities & Mobs
            if (!params.entities.empty() && entity_pipeline_ != VK_NULL_HANDLE) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, entity_pipeline_);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, entity_pipe_layout_,
                                        0, 1, &scene_sets_[current_frame_], 0, nullptr);
                std::vector<Mat4> part_mats;
                std::vector<Vec3> rots;
                int bound_type = -1;
                for (const auto& ep : params.entities) {
                    const int ti = int(ep.type);
                    if (ti < 0 || ti >= int(EntityModelType::COUNT)) continue;
                    const auto& em = entity_models_[ti];
                    if (em.vb.buffer == VK_NULL_HANDLE || em.ib.buffer == VK_NULL_HANDLE) continue;
                    if (ti != bound_type) {
                        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, entity_pipe_layout_,
                                                1, 1, &em.tex_set, 0, nullptr);
                        vkCmdBindVertexBuffers(cmd, 0, 1, &em.vb.buffer, &zero);
                        vkCmdBindIndexBuffer(cmd, em.ib.buffer, 0, VK_INDEX_TYPE_UINT32);
                        bound_type = ti;
                    }
                    rots.assign(em.mesh.parts.size(), Vec3(0.0f));
                    for (size_t part_index = 0; part_index < em.pose_part_indices.size(); ++part_index) {
                        const int pose_index = em.pose_part_indices[part_index];
                        if (pose_index >= 0 && static_cast<size_t>(pose_index) < ep.part_rotations.size())
                            rots[part_index] = ep.part_rotations[static_cast<size_t>(pose_index)];
                    }
                    em.mesh.compute_part_matrices(ep.world, rots, part_mats);
                    for (size_t pi = 0; pi < em.mesh.parts.size(); ++pi) {
                        const auto& part = em.mesh.parts[pi];
                        if (part.index_count == 0) continue;
                        struct EntityPush {
                            Mat4 model;
                            Vec4 tint;
                        } epc{part_mats[pi], ep.tint};
                        vkCmdPushConstants(cmd, entity_pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(epc), &epc);
                        vkCmdDrawIndexed(cmd, part.index_count, 1, part.first_index, 0, 0);
                    }
                }
            }

            // Water Sections (skipped entirely when no visible section has water)
            if (has_any_water) {
                const bool use_rt_water = use_rt_refl && water_rt_pipeline_ != VK_NULL_HANDLE;
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, use_rt_water ? water_rt_pipeline_ : water_pipeline_);
                bound_gm = nullptr;
                for (const auto& vs : visible_sections_) {
                    const auto& sec = vs.gm->sections[vs.section_idx];
                    if (!sec.has_water()) continue;
                    if (vs.gm != bound_gm) {
                        Vec4 offset(float(vs.chunk_pos.x * Chunk::SIZE_X),
                                    float(vs.chunk_pos.y * Chunk::SIZE_Y),
                                    float(vs.chunk_pos.z * Chunk::SIZE_Z), 0.0f);
                        vkCmdPushConstants(cmd, scene_pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Vec4), &offset);
                        vkCmdBindVertexBuffers(cmd, 0, 1, &vs.gm->water_vb.buffer, &zero);
                        vkCmdBindIndexBuffer(cmd, vs.gm->water_ib.buffer, 0, VK_INDEX_TYPE_UINT32);
                        bound_gm = vs.gm;
                    }
                    vkCmdDrawIndexed(cmd, sec.water_index_count, 1, sec.water_first_index, 0, 0);
                }
            }

            // Debug Wireframe Overlay (F3 + C) using hardware VK_POLYGON_MODE_LINE (zero extra CPU/GPU buffers)
            if (params.debug_wireframe && wireframe_overlay_pipeline_ != VK_NULL_HANDLE) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, wireframe_overlay_pipeline_);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, scene_pipe_layout_,
                                        0, 1, &scene_sets_[current_frame_], 0, nullptr);
                for (const auto& vs : visible_sections_) {
                    const auto& gm = *vs.gm;
                    const auto& sec = gm.sections[vs.section_idx];
                    const Vec3 origin(float(vs.chunk_pos.x * Chunk::SIZE_X),
                                      float(vs.chunk_pos.y * Chunk::SIZE_Y),
                                      float(vs.chunk_pos.z * Chunk::SIZE_Z));
                    const Vec3 s_center = origin + (sec.min_local + sec.max_local) * 0.5f;
                    if (glm::length(s_center - params.camera_pos) > 64.0f) continue;
                    Vec4 offset(origin, 0.0f);
                    vkCmdPushConstants(cmd, scene_pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Vec4), &offset);
                    if (sec.has_opaque()) {
                        vkCmdBindVertexBuffers(cmd, 0, 1, &gm.opaque_vb.buffer, &zero);
                        vkCmdBindIndexBuffer(cmd, gm.opaque_ib.buffer, 0, VK_INDEX_TYPE_UINT32);
                        vkCmdDrawIndexed(cmd, sec.opaque_index_count, 1, sec.opaque_first_index, 0, 0);
                    }
                    if (sec.has_water()) {
                        vkCmdBindVertexBuffers(cmd, 0, 1, &gm.water_vb.buffer, &zero);
                        vkCmdBindIndexBuffer(cmd, gm.water_ib.buffer, 0, VK_INDEX_TYPE_UINT32);
                        vkCmdDrawIndexed(cmd, sec.water_index_count, 1, sec.water_first_index, 0, 0);
                    }
                }
            }

            // Target Block Outline
            if (params.show_outline) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, outline_pipeline_);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, outline_pipe_layout_,
                                        0, 1, &scene_sets_[current_frame_], 0, nullptr);
                struct LinePush {
                    Vec4 offset;
                    Vec4 color;
                } lpc{
                    Vec4(float(params.outline_pos.x), float(params.outline_pos.y), float(params.outline_pos.z), 1.006f),
                    Vec4(0.08f, 0.08f, 0.08f, 0.85f)
                };
                vkCmdPushConstants(cmd, outline_pipe_layout_,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(lpc), &lpc);
                vkCmdBindVertexBuffers(cmd, 0, 1, &outline_vb_.buffer, &zero);
                vkCmdBindIndexBuffer(cmd, outline_ib_.buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, 24, 1, 0, 0, 0);
            }

            // Debug Chunk Borders (F3 + G)
            if (params.debug_chunk_borders && chunk_border_vert_count_ > 0) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, outline_pipeline_);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, outline_pipe_layout_,
                                        0, 1, &scene_sets_[current_frame_], 0, nullptr);
                auto fdiv = [](int32_t a, int32_t b) {
                    int32_t q = a / b;
                    int32_t r = a % b;
                    if (r != 0 && ((r < 0) != (b < 0))) --q;
                    return q;
                };
                const int32_t cx = fdiv(int32_t(std::floor(params.camera_pos.x)), Chunk::SIZE_X);
                const int32_t cy = fdiv(int32_t(std::floor(params.camera_pos.y)), Chunk::SIZE_Y);
                const int32_t cz = fdiv(int32_t(std::floor(params.camera_pos.z)), Chunk::SIZE_Z);

                struct LinePush {
                    Vec4 offset;
                    Vec4 color;
                };

                // Neighbor chunks in cyan
                vkCmdBindVertexBuffers(cmd, 0, 1, &chunk_box_vb_.buffer, &zero);
                for (int dz = -1; dz <= 1; ++dz) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dz == 0) continue;
                        LinePush lpc{
                            Vec4(float((cx + dx) * Chunk::SIZE_X), float(cy * Chunk::SIZE_Y), float((cz + dz) * Chunk::SIZE_Z), 1.0f),
                            Vec4(0.20f, 0.85f, 1.0f, 0.65f)
                        };
                        vkCmdPushConstants(cmd, outline_pipe_layout_,
                                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                           0, sizeof(lpc), &lpc);
                        vkCmdDraw(cmd, chunk_box_vert_count_, 1, 0, 0);
                    }
                }

                // Current chunk detailed grid in bright yellow
                vkCmdBindVertexBuffers(cmd, 0, 1, &chunk_border_vb_.buffer, &zero);
                LinePush lpc{
                    Vec4(float(cx * Chunk::SIZE_X), float(cy * Chunk::SIZE_Y), float(cz * Chunk::SIZE_Z), 1.0f),
                    Vec4(1.0f, 0.90f, 0.15f, 0.92f)
                };
                vkCmdPushConstants(cmd, outline_pipe_layout_,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(lpc), &lpc);
                vkCmdDraw(cmd, chunk_border_vert_count_, 1, 0, 0);
            }
        }

        vkCmdEndRenderPass(cmd);
    }

    // --- Pass 2: Optional DLAA, FSR 4.1.1, or Built-in Temporal AA/Upscale ---
    const bool reset_hist = !has_prev_vp_ || (last_fsr_mode_ != params.fsr_mode) || (last_aa_mode_ != params.aa_mode);
    bool fsr4_dispatched = false;
    bool dlss_dispatched = false;
    if (params.render_world) {
        if (params.aa_mode == AAMode::DLSS && ctx_.dlss.available()) {
            dlss_dispatched = ctx_.dlss.dispatch(
                ctx_, cmd, params.view, unjittered_proj, unjittered_vp, prev_view_proj_, params.camera_pos,
                render_w, render_h,
                ctx_.swapchain_extent.width, ctx_.swapchain_extent.height,
                jitter_px.x, jitter_px.y, params.near_z, params.far_z, params.fov_y_rad,
                frame_index_, reset_hist, int(params.fsr_mode));
        } else if (fsr4_ready) {
            fsr4_dispatched = fsr4_.dispatch(
                ctx_, cmd, render_w, render_h,
                ctx_.swapchain_extent.width, ctx_.swapchain_extent.height,
                jitter_px.x, jitter_px.y,
                params.delta_time * 1000.0f, params.near_z, params.far_z, params.fov_y_rad,
                reset_hist);
        }
        if (!fsr4_dispatched && !dlss_dispatched) {
            VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            rpbi.renderPass = ctx_.upscaled_render_pass;
            rpbi.framebuffer = ctx_.upscaled_framebuffer;
            rpbi.renderArea = {{0, 0}, ctx_.swapchain_extent};

            vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, taau_pipeline_);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, taau_pipe_layout_, 0, 1, &taau_set_, 0, nullptr);
            struct {
                float scale_x;
                float scale_y;
                float texel_x;
                float texel_y;
                int32_t fsr_mode;
                int32_t reset_history;
            } taau_pc{
                float(render_w) / float(ctx_.swapchain_extent.width),
                float(render_h) / float(ctx_.swapchain_extent.height),
                1.0f / float(ctx_.swapchain_extent.width),
                1.0f / float(ctx_.swapchain_extent.height),
                int32_t(params.fsr_mode == FSRMode::DLAA ? FSRMode::NativeAA : params.fsr_mode),
                reset_hist ? 1 : 0
            };
            vkCmdPushConstants(cmd, taau_pipe_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(taau_pc), &taau_pc);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRenderPass(cmd);

            // Copy upscaled_color -> history_color for next frame
            VkImageMemoryBarrier pre[2]{};
            pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            pre[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            pre[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            pre[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            pre[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            pre[0].image = ctx_.upscaled_color.image;
            pre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

            pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            pre[1].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            pre[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            pre[1].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            pre[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            pre[1].image = ctx_.history_color.image;
            pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, pre);

            VkImageCopy copy_region{};
            copy_region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy_region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy_region.extent = {ctx_.swapchain_extent.width, ctx_.swapchain_extent.height, 1};
            vkCmdCopyImage(cmd, ctx_.upscaled_color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           ctx_.history_color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy_region);

            VkImageMemoryBarrier post[2]{};
            post[0] = pre[0];
            post[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            post[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            post[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            post[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

            post[1] = pre[1];
            post[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            post[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            post[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            post[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 0, 0, nullptr, 0, nullptr, 2, post);
        }
    }

    auto record_swapchain_pass = [&](VkCommandBuffer pcmd, uint32_t target_idx, VkDescriptorSet pset) {
        VkClearValue clear{};
        clear.color = {{0.04f, 0.06f, 0.10f, 1.0f}};

        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = ctx_.swapchain_render_pass;
        rpbi.framebuffer = ctx_.swapchain_framebuffers[target_idx];
        rpbi.renderArea = {{0, 0}, ctx_.swapchain_extent};
        rpbi.clearValueCount = 1;
        rpbi.pClearValues = &clear;

        vkCmdBeginRenderPass(pcmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdSetViewport(pcmd, 0, 1, &viewport);
        vkCmdSetScissor(pcmd, 0, 1, &scissor);

        if (params.render_world) {
            vkCmdBindPipeline(pcmd, VK_PIPELINE_BIND_POINT_GRAPHICS, post_pipeline_);
            vkCmdBindDescriptorSets(pcmd, VK_PIPELINE_BIND_POINT_GRAPHICS, post_pipe_layout_, 0, 1, &pset, 0, nullptr);
            float post_pc[4] = {params.time, params.underwater_amount, params.hdr_exposure,
                                params.fsr_mode == FSRMode::DLAA ? 0.28f : 0.0f};
            vkCmdPushConstants(pcmd, post_pipe_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(post_pc), post_pc);
            vkCmdDraw(pcmd, 3, 1, 0, 0);
        }

        if (!ui_indices_.empty()) {
            if (!ui_batches_.empty()) {
                ui_batches_.back().index_count = uint32_t(ui_indices_.size()) - ui_batches_.back().first_index;
            }
            vkCmdBindPipeline(pcmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ui_pipeline_);
            vkCmdBindDescriptorSets(pcmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ui_pipe_layout_, 0, 1, &ui_set_, 0, nullptr);
            Vec2 screen_sz(float(ctx_.swapchain_extent.width), float(ctx_.swapchain_extent.height));
            vkCmdPushConstants(pcmd, ui_pipe_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(Vec2), &screen_sz);
            VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(pcmd, 0, 1, &ui_vbs_[current_frame_].buffer, &zero);
            vkCmdBindIndexBuffer(pcmd, ui_ibs_[current_frame_].buffer, 0, VK_INDEX_TYPE_UINT32);
            if (ui_batches_.empty()) {
                vkCmdDrawIndexed(pcmd, uint32_t(ui_indices_.size()), 1, 0, 0, 0);
            } else {
                for (const auto& batch : ui_batches_) {
                    if (batch.index_count == 0) continue;
                    if (batch.scissor.extent.width == 0 || batch.scissor.extent.height == 0) continue;
                    vkCmdSetScissor(pcmd, 0, 1, &batch.scissor);
                    vkCmdDrawIndexed(pcmd, batch.index_count, 1, batch.first_index, 0, 0);
                }
                vkCmdSetScissor(pcmd, 0, 1, &scissor);
            }
        }

        vkCmdEndRenderPass(pcmd);
    };

    // --- Pass 2.25: GPU Hi-Z Depth Downsample (128x64 max-depth for next-frame occlusion culling) ---
    bool depth_in_shader_read = false;
    if (params.render_world && params.occlusion_culling &&
        hiz_pipeline_ != VK_NULL_HANDLE && hiz_sets_[current_frame_] != VK_NULL_HANDLE) {
        VkImageMemoryBarrier hiz_pre{};
        hiz_pre.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        const bool depth_is_read_only = fsr4_dispatched || dlss_dispatched;
        hiz_pre.oldLayout = depth_is_read_only ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                               : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        hiz_pre.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        hiz_pre.srcAccessMask = depth_is_read_only ? VK_ACCESS_SHADER_READ_BIT
                                                   : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        hiz_pre.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        hiz_pre.image = ctx_.scene_depth.image;
        hiz_pre.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};

        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &hiz_pre);
        depth_in_shader_read = true;

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, hiz_pipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, hiz_pipe_layout_, 0, 1, &hiz_sets_[current_frame_], 0, nullptr);
        int32_t hiz_pc[4] = {
            int32_t(render_w), int32_t(render_h),
            int32_t(HiZPyramid::BASE_W), int32_t(HiZPyramid::BASE_H)
        };
        vkCmdPushConstants(cmd, hiz_pipe_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(hiz_pc), hiz_pc);
        vkCmdDispatch(cmd, (HiZPyramid::BASE_W + 7) / 8, (HiZPyramid::BASE_H + 7) / 8, 1);

        // Make GPU SSBO writes visible to host after fence wait
        VkBufferMemoryBarrier hiz_post{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        hiz_post.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        hiz_post.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        hiz_post.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        hiz_post.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        hiz_post.buffer = hiz_readback_bufs_[current_frame_].buffer;
        hiz_post.offset = 0;
        hiz_post.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 0, nullptr, 1, &hiz_post, 0, nullptr);

        hiz_vp_[current_frame_] = unjittered_vp;
        hiz_cam_pos_[current_frame_] = params.camera_pos;
        hiz_valid_[current_frame_] = true;
    } else if (!params.occlusion_culling) {
        hiz_valid_[current_frame_] = false;
    }

    VkResult res = VK_SUCCESS;
    if (use_fg) {
        // --- Pass 2.5: Native Compute Frame Generation (t = 0.5) ---
        VkImageMemoryBarrier fg_pre[2]{};
        uint32_t fg_barrier_count = 0;
        if (!depth_in_shader_read) {
            auto& b = fg_pre[fg_barrier_count++];
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            const bool depth_is_read_only = fsr4_dispatched || dlss_dispatched;
            b.oldLayout = depth_is_read_only ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                             : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcAccessMask = depth_is_read_only ? VK_ACCESS_SHADER_READ_BIT
                                                 : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            b.image = ctx_.scene_depth.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        }
        {
            auto& b = fg_pre[fg_barrier_count++];
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.srcAccessMask = 0;
            b.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            b.image = ctx_.fg_interp_color.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        }

        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, fg_barrier_count, fg_pre);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fg_pipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, fg_pipe_layout_, 0, 1, &fg_set_, 0, nullptr);
        struct {
            float inv_x;
            float inv_y;
            float mv_scale_x;
            float mv_scale_y;
            int32_t width;
            int32_t height;
            int32_t reset;
        } fg_pc{
            1.0f / float(ctx_.swapchain_extent.width),
            1.0f / float(ctx_.swapchain_extent.height),
            float(render_w) / float(ctx_.swapchain_extent.width),
            float(render_h) / float(ctx_.swapchain_extent.height),
            int32_t(ctx_.swapchain_extent.width),
            int32_t(ctx_.swapchain_extent.height),
            (!has_fg_prev_ || reset_hist) ? 1 : 0
        };
        vkCmdPushConstants(cmd, fg_pipe_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(fg_pc), &fg_pc);
        vkCmdDispatch(cmd, (ctx_.swapchain_extent.width + 15) / 16, (ctx_.swapchain_extent.height + 15) / 16, 1);

        // Copy upscaled_color -> fg_prev_color and transition fg_interp_color for post-processing
        VkImageMemoryBarrier fg_copy_pre[3]{};
        fg_copy_pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        fg_copy_pre[0].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        fg_copy_pre[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        fg_copy_pre[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        fg_copy_pre[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        fg_copy_pre[0].image = ctx_.fg_interp_color.image;
        fg_copy_pre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        fg_copy_pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        fg_copy_pre[1].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        fg_copy_pre[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        fg_copy_pre[1].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        fg_copy_pre[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fg_copy_pre[1].image = ctx_.upscaled_color.image;
        fg_copy_pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        fg_copy_pre[2].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        fg_copy_pre[2].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        fg_copy_pre[2].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        fg_copy_pre[2].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        fg_copy_pre[2].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fg_copy_pre[2].image = ctx_.fg_prev_color.image;
        fg_copy_pre[2].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 3, fg_copy_pre);

        VkImageCopy copy_region{};
        copy_region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy_region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy_region.extent = {ctx_.swapchain_extent.width, ctx_.swapchain_extent.height, 1};
        vkCmdCopyImage(cmd, ctx_.upscaled_color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       ctx_.fg_prev_color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy_region);

        VkImageMemoryBarrier fg_copy_post[2]{};
        fg_copy_post[0] = fg_copy_pre[1];
        fg_copy_post[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        fg_copy_post[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        fg_copy_post[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        fg_copy_post[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        fg_copy_post[1] = fg_copy_pre[2];
        fg_copy_post[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        fg_copy_post[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        fg_copy_post[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        fg_copy_post[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, nullptr, 0, nullptr, 2, fg_copy_post);

        vkEndCommandBuffer(cmd);

        VkSubmitInfo scene_si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        scene_si.commandBufferCount = 1;
        scene_si.pCommandBuffers = &cmd;
        vkQueueSubmit(ctx_.graphics_queue, 1, &scene_si, VK_NULL_HANDLE);

        // Present 1: Generated intermediate frame (N - 0.5)
        uint32_t fg_img_idx = 0;
        VkResult fg_res = ctx_.dlss.acquire_next_image(
            ctx_.device, ctx_.swapchain, UINT64_MAX,
            ctx_.fg_image_available_sems[current_frame_], VK_NULL_HANDLE, &fg_img_idx);
        if (fg_res != VK_ERROR_OUT_OF_DATE_KHR) {
            VkCommandBuffer fg_cmd = ctx_.fg_command_buffers[current_frame_];
            vkResetCommandBuffer(fg_cmd, 0);
            VkCommandBufferBeginInfo fbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            vkBeginCommandBuffer(fg_cmd, &fbi);
            record_swapchain_pass(fg_cmd, fg_img_idx, fg_post_set_);
            vkEndCommandBuffer(fg_cmd);

            VkPipelineStageFlags fg_wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo fsi{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            fsi.waitSemaphoreCount = 1;
            fsi.pWaitSemaphores = &ctx_.fg_image_available_sems[current_frame_];
            fsi.pWaitDstStageMask = &fg_wait;
            fsi.commandBufferCount = 1;
            fsi.pCommandBuffers = &fg_cmd;
            fsi.signalSemaphoreCount = 1;
            fsi.pSignalSemaphores = &ctx_.fg_render_finished_sems[current_frame_];
            vkQueueSubmit(ctx_.graphics_queue, 1, &fsi, VK_NULL_HANDLE);

            VkPresentInfoKHR fpi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            fpi.waitSemaphoreCount = 1;
            fpi.pWaitSemaphores = &ctx_.fg_render_finished_sems[current_frame_];
            fpi.swapchainCount = 1;
            fpi.pSwapchains = &ctx_.swapchain;
            fpi.pImageIndices = &fg_img_idx;
            res = ctx_.dlss.queue_present(ctx_.present_queue, &fpi);
        } else {
            res = fg_res;
        }

        // Present 2: Real rendered frame (N)
        if (res != VK_ERROR_OUT_OF_DATE_KHR) {
            VkResult real_acq = ctx_.dlss.acquire_next_image(
                ctx_.device, ctx_.swapchain, UINT64_MAX,
                ctx_.image_available_sems[current_frame_], VK_NULL_HANDLE, &img_idx);
            if (real_acq != VK_ERROR_OUT_OF_DATE_KHR) {
                vkResetFences(ctx_.device, 1, &ctx_.in_flight_fences[current_frame_]);
                VkCommandBuffer pcmd = ctx_.present_command_buffers[current_frame_];
                vkResetCommandBuffer(pcmd, 0);
                VkCommandBufferBeginInfo pbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                vkBeginCommandBuffer(pcmd, &pbi);
                record_swapchain_pass(pcmd, img_idx, post_set_);
                vkEndCommandBuffer(pcmd);

                VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
                VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                si.waitSemaphoreCount = 1;
                si.pWaitSemaphores = &ctx_.image_available_sems[current_frame_];
                si.pWaitDstStageMask = &wait_stage;
                si.commandBufferCount = 1;
                si.pCommandBuffers = &pcmd;
                si.signalSemaphoreCount = 1;
                si.pSignalSemaphores = &ctx_.render_finished_sems[current_frame_];
                vkQueueSubmit(ctx_.graphics_queue, 1, &si, ctx_.in_flight_fences[current_frame_]);

                VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
                pi.waitSemaphoreCount = 1;
                pi.pWaitSemaphores = &ctx_.render_finished_sems[current_frame_];
                pi.swapchainCount = 1;
                pi.pSwapchains = &ctx_.swapchain;
                pi.pImageIndices = &img_idx;
                VkResult pres2 = ctx_.dlss.queue_present(ctx_.present_queue, &pi);
                if (res == VK_SUCCESS) res = pres2;
            } else {
                res = real_acq;
            }
        }
        has_fg_prev_ = (res != VK_ERROR_OUT_OF_DATE_KHR);
    } else {
        has_fg_prev_ = false;
        // --- Pass 3: Swapchain (Underwater Post-Process + 2D UI) ---
        record_swapchain_pass(cmd, img_idx, post_set_);
        vkEndCommandBuffer(cmd);

        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &ctx_.image_available_sems[current_frame_];
        si.pWaitDstStageMask = &wait_stage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &ctx_.render_finished_sems[current_frame_];

        vkQueueSubmit(ctx_.graphics_queue, 1, &si, ctx_.in_flight_fences[current_frame_]);

        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &ctx_.render_finished_sems[current_frame_];
        pi.swapchainCount = 1;
        pi.pSwapchains = &ctx_.swapchain;
        pi.pImageIndices = &img_idx;

        res = ctx_.dlss.queue_present(ctx_.present_queue, &pi);
    }

    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR || ctx_.framebuffer_resized) {
        ctx_.framebuffer_resized = false;
        ctx_.dlss.wait_idle(ctx_.device);
        fsr4_.destroy_context();
        ctx_.recreate_swapchain(ctx_.vsync_enabled());
        update_post_descriptor();
        has_prev_vp_ = false;
        has_fg_prev_ = false;
    } else {
        prev_view_proj_ = unjittered_vp;
        has_prev_vp_ = true;
    }
    last_fsr_mode_ = params.fsr_mode;
    last_aa_mode_ = params.aa_mode;
    ++frame_index_;
    current_frame_ = (current_frame_ + 1) % VkContext::MAX_FRAMES_IN_FLIGHT;
}

} // namespace vox
