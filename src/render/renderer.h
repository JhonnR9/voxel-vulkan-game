#pragma once

#include "../core/types.h"
#include "../game/day_night.h"
#include "../game/entities.h"
#include "../world/block_registry.h"
#include "../world/chunk_mesher.h"
#include "vk_context.h"
#include "vk_textures.h"
#include "fsr4_loader.h"
#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vox {

enum class FSRMode : int {
    Off = 0,
    NativeAA = 1,
    Quality = 2,          // 0.67x
    Balanced = 3,         // 0.59x
    Performance = 4,      // 0.50x
    UltraPerformance = 5, // 0.33x
    DLAA = 6
};

enum class AAMode : int {
    Off = 0,
    FSR3 = 1,
    FSR4 = 2,
    DLSS = 3
};

inline float fsr_render_scale(FSRMode m) {
    switch (m) {
        case FSRMode::Quality: return 0.67f;
        case FSRMode::Balanced: return 0.59f;
        case FSRMode::Performance: return 0.50f;
        case FSRMode::UltraPerformance: return 0.33f;
        default: return 1.0f;
    }
}

struct alignas(16) SceneUBO {
    Mat4 view_proj{1.0f};
    Mat4 inv_view_proj{1.0f};
    Mat4 light_view_proj{1.0f};
    Mat4 prev_view_proj{1.0f};
    Vec4 jitter_params{0.0f};
    Vec4 camera_pos{0.0f};
    Vec4 sun_dir{0.0f, 1.0f, 0.0f, 1.0f};
    Vec4 sun_color{1.0f};
    Vec4 moon_dir{0.0f, -1.0f, 0.0f, 0.0f};
    Vec4 moon_color{0.5f, 0.6f, 1.0f, 0.0f};
    Vec4 ambient_color{0.8f, 0.85f, 0.95f, 0.45f};
    Vec4 fog_color{0.57f, 0.68f, 0.81f, 80.0f};
    Vec4 fog_params{220.0f, 0.0f, 0.0f, 1.77f};
    Vec4 ore_layers{-1.0f, -1.0f, -1.0f, 0.0f};
    Vec4 shadow_params{1.0f / 2048.0f, 1.0f, 80.0f, 0.0f};
    Vec4 rt_params{0.0f, 0.0f, 0.0f, 1.0f};
    Vec4 torch_positions[16]{};
    Vec4 extra_layers{-1.0f, 0.0f, 0.0f, 0.0f};
};

struct UIVertex {
    Vec2 pos;
    Vec2 uv;
    Vec4 color;
    int32_t mode = 0;  // 0=solid, 1=font, 2=block_array
    int32_t layer = 0;
};

struct FrameRenderParams {
    Mat4 view{1.0f};
    Mat4 proj{1.0f};
    Vec3 camera_pos{0.0f};
    LightingState lighting;
    float time = 0.0f;
    float underwater_amount = 0.0f;
    float fog_start = 120.0f;
    float fog_end = 280.0f;
    bool show_outline = false;
    IVec3 outline_pos{0};
    std::vector<Vec3> torches;
    bool render_world = true;
    bool shadows_enabled = true;
    FSRMode fsr_mode = FSRMode::Off;
    AAMode aa_mode = AAMode::Off;
    bool use_fsr4 = false;
    bool frame_gen = false;
    float delta_time = 0.016f;
    float hdr_exposure = 1.0f;
    float near_z = 0.1f;
    float far_z = 400.0f;
    float fov_y_rad = glm::radians(72.0f);
    bool rt_shadows = false;
    bool rt_reflections = false;
    bool rt_ao = false;
    bool occlusion_culling = true;
    bool debug_wireframe = false;
    bool debug_chunk_borders = false;
    std::vector<EntityPose> entities;
};

class Renderer {
public:
    bool prepare_vulkan() { return ctx_.prepare_vulkan(); }
    bool init(SDL_Window* window, const std::string& assets_dir, const std::string& shaders_dir,
              std::shared_ptr<const BlockRegistry> block_reg, bool vsync = true);
    bool reload_block_icons(const std::string& assets_dir, std::shared_ptr<const BlockRegistry> block_reg);
    void shutdown();

    void set_vsync(bool vsync);
    bool vsync_enabled() const { return ctx_.vsync_enabled(); }
    bool rt_supported() const { return ctx_.rt_supported; }
    bool fsr4_available() const { return fsr4_.is_loaded() && ctx_.fsr4_vk_caps_ok; }
    bool dlss_available() const { return ctx_.dlss.available(); }
    std::string dlss_status() const { return ctx_.dlss.status(); }
    void on_window_resized() { ctx_.framebuffer_resized = true; }

    uint32_t screen_width() const { return ctx_.swapchain_extent.width; }
    uint32_t screen_height() const { return ctx_.swapchain_extent.height; }

    void upload_chunk_mesh(const IVec3& cpos, const ChunkMeshData& mesh);
    void remove_chunk_mesh(const IVec3& cpos);
    void clear_all_chunks();

    // 2D UI immediate-mode API (call before render_frame)
    void begin_ui();
    void push_ui_clip(float x, float y, float w, float h);
    void pop_ui_clip();
    void draw_rect(float x, float y, float w, float h, const Vec4& color);
    void draw_rect_outline(float x, float y, float w, float h, float thickness, const Vec4& color);
    void draw_text(float x, float y, const std::string& text, const Vec4& color, float scale = 1.0f);
    void draw_block_icon(float x, float y, float size, uint16_t block_id, float alpha = 1.0f);
    float measure_text(const std::string& text, float scale = 1.0f) const;
    float font_line_height(float scale = 1.0f) const { return font_.line_height * scale; }

    void render_frame(const FrameRenderParams& params);
    const CullingStats& culling_stats() const { return culling_stats_; }

private:
    struct ChunkGPUMesh {
        VkBufferAlloc opaque_vb;
        VkBufferAlloc opaque_ib;
        uint32_t opaque_index_count = 0;
        uint32_t opaque_vertex_count = 0;

        VkBufferAlloc blas_buf;
        VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
        VkDeviceAddress blas_addr = 0;
        VkDeviceAddress vb_addr = 0;
        VkDeviceAddress ib_addr = 0;
        bool blas_urgent = false;

        VkBufferAlloc water_vb;
        VkBufferAlloc water_ib;
        uint32_t water_index_count = 0;

        std::array<SectionDrawMeta, SECTIONS_PER_CHUNK> sections{};
    };

    struct PendingUpload {
        VkBufferAlloc staging;
        VkBuffer dst_buffer = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
    };

    struct VisibleSection {
        IVec3 chunk_pos;
        const ChunkGPUMesh* gm;
        int section_idx;
        uint16_t dist;
    };

    struct BFSNode {
        IVec3 sc;
        uint8_t entry_face;
        uint8_t dirs;
        uint16_t dist;
    };

    struct PendingDelete {
        VkBufferAlloc buf;
        VkAccelerationStructureKHR as = VK_NULL_HANDLE;
        uint32_t frames_left = VkContext::MAX_FRAMES_IN_FLIGHT + 1;
    };

    VkContext ctx_;
    FSR4Backend fsr4_;
    std::shared_ptr<const BlockRegistry> block_reg_;
    TextureArray tex_array_;
    BlockIconArray block_icons_;
    FontAtlas font_;

    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout scene_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout taau_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout post_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout fg_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout hiz_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout ui_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout entity_tex_layout_ = VK_NULL_HANDLE;

    std::array<VkBufferAlloc, VkContext::MAX_FRAMES_IN_FLIGHT> ubo_buffers_{};
    std::array<void*, VkContext::MAX_FRAMES_IN_FLIGHT> ubo_mapped_{};
    std::array<VkDescriptorSet, VkContext::MAX_FRAMES_IN_FLIGHT> scene_sets_{};
    std::array<VkDescriptorSet, VkContext::MAX_FRAMES_IN_FLIGHT> hiz_sets_{};
    std::array<VkBufferAlloc, VkContext::MAX_FRAMES_IN_FLIGHT> hiz_readback_bufs_{};
    std::array<float*, VkContext::MAX_FRAMES_IN_FLIGHT> hiz_mapped_{};
    std::array<Mat4, VkContext::MAX_FRAMES_IN_FLIGHT> hiz_vp_{};
    std::array<Vec3, VkContext::MAX_FRAMES_IN_FLIGHT> hiz_cam_pos_{};
    std::array<bool, VkContext::MAX_FRAMES_IN_FLIGHT> hiz_valid_{};
    HiZPyramid hiz_pyramid_{};
    CullingStats culling_stats_{};
    VkDescriptorSet taau_set_ = VK_NULL_HANDLE;
    VkDescriptorSet post_set_ = VK_NULL_HANDLE;
    VkDescriptorSet fg_post_set_ = VK_NULL_HANDLE;
    VkDescriptorSet fg_set_ = VK_NULL_HANDLE;
    VkDescriptorSet ui_set_ = VK_NULL_HANDLE;

    VkPipelineLayout scene_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout outline_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout taau_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout post_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout fg_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout hiz_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout ui_pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout entity_pipe_layout_ = VK_NULL_HANDLE;

    VkPipeline shadow_pipeline_ = VK_NULL_HANDLE;
    VkPipeline sky_pipeline_ = VK_NULL_HANDLE;
    VkPipeline chunk_pipeline_ = VK_NULL_HANDLE;
    VkPipeline chunk_rt_pipeline_ = VK_NULL_HANDLE;
    VkPipeline water_pipeline_ = VK_NULL_HANDLE;
    VkPipeline water_rt_pipeline_ = VK_NULL_HANDLE;
    VkPipeline wireframe_overlay_pipeline_ = VK_NULL_HANDLE;
    VkPipeline outline_pipeline_ = VK_NULL_HANDLE;
    VkPipeline taau_pipeline_ = VK_NULL_HANDLE;
    VkPipeline post_pipeline_ = VK_NULL_HANDLE;
    VkPipeline fg_pipeline_ = VK_NULL_HANDLE;
    VkPipeline hiz_pipeline_ = VK_NULL_HANDLE;
    VkPipeline ui_pipeline_ = VK_NULL_HANDLE;
    VkPipeline entity_pipeline_ = VK_NULL_HANDLE;

    struct EntityGPUMesh {
        EntityModelMesh mesh;
        std::vector<int> pose_part_indices;
        VkBufferAlloc vb;
        VkBufferAlloc ib;
        EntityTexture tex;
        VkDescriptorSet tex_set = VK_NULL_HANDLE;
    };
    std::array<EntityGPUMesh, size_t(EntityModelType::COUNT)> entity_models_{};

    VkBufferAlloc outline_vb_;
    VkBufferAlloc outline_ib_;
    VkBufferAlloc chunk_border_vb_;
    uint32_t chunk_border_vert_count_ = 0;
    VkBufferAlloc chunk_box_vb_;
    uint32_t chunk_box_vert_count_ = 0;

    std::array<VkBufferAlloc, VkContext::MAX_FRAMES_IN_FLIGHT> ui_vbs_{};
    std::array<VkBufferAlloc, VkContext::MAX_FRAMES_IN_FLIGHT> ui_ibs_{};
    std::array<void*, VkContext::MAX_FRAMES_IN_FLIGHT> ui_vb_mapped_{};
    std::array<void*, VkContext::MAX_FRAMES_IN_FLIGHT> ui_ib_mapped_{};
    std::vector<UIVertex> ui_vertices_;
    std::vector<uint32_t> ui_indices_;
    struct UIDrawBatch {
        uint32_t first_index = 0;
        uint32_t index_count = 0;
        VkRect2D scissor{};
    };
    std::vector<VkRect2D> ui_clip_stack_;
    std::vector<UIDrawBatch> ui_batches_;

    std::unordered_map<IVec3, ChunkGPUMesh, IVec3Hash> chunk_meshes_;
    std::vector<PendingUpload> pending_uploads_;
    std::vector<PendingDelete> pending_deletes_;

    // Cached chunk bounds & flat grid for zero-alloc per-frame culling
    bool chunk_grid_dirty_ = true;
    int grid_min_cx_ = 0, grid_max_cx_ = -1;
    int grid_min_cy_ = 0, grid_max_cy_ = -1;
    int grid_min_cz_ = 0, grid_max_cz_ = -1;
    uint32_t total_sections_with_geo_ = 0;
    std::vector<const ChunkGPUMesh*> chunk_grid_;
    std::vector<uint8_t> expanded_exits_;
    std::vector<uint8_t> rendered_flag_;
    std::vector<BFSNode> bfs_queue_;
    std::vector<VisibleSection> visible_sections_;
    uint32_t current_frame_ = 0;
    uint32_t frame_index_ = 0;
    Mat4 prev_view_proj_{1.0f};
    bool has_prev_vp_ = false;
    bool has_fg_prev_ = false;
    FSRMode last_fsr_mode_ = FSRMode::Off;
    AAMode last_aa_mode_ = AAMode::Off;

    VkAccelerationStructureKHR tlas_ = VK_NULL_HANDLE;
    VkBufferAlloc tlas_buf_;
    VkBufferAlloc tlas_inst_buf_;
    VkBufferAlloc tlas_scratch_buf_;
    VkBufferAlloc tlas_addr_buf_;
    VkBufferAlloc blas_scratch_buf_;
    bool tlas_dirty_ = true;
    bool tlas_urgent_ = false;
    uint32_t tlas_cooldown_ = 0;
    Vec3 last_tlas_center_{0.0f};
    bool has_tlas_center_ = false;

    static constexpr size_t MAX_UI_VERTS = 131072;
    static constexpr size_t MAX_UI_INDICES = 196608;

    bool create_descriptors();
    bool create_pipelines(const std::string& shaders_dir);
    void init_entity_models(const std::string& assets_dir);
    void destroy_entity_models();
    void create_outline_mesh();
    void update_post_descriptor();
    void defer_destroy(VkBufferAlloc& buf);
    void defer_destroy_as(VkAccelerationStructureKHR& as, VkBufferAlloc& buf);
    void flush_pending_deletes();
    void build_chunk_blas(ChunkGPUMesh& gm);
    void ensure_nearby_blas(const Vec3& center);
    void rebuild_tlas(const Vec3& center);
    void rebuild_chunk_grid();
    VkBufferAlloc upload_device_buffer(const void* data, VkDeviceSize size, VkBufferUsageFlags usage);
};

} // namespace vox
