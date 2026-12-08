#pragma once

#include "vk_context.h"
#ifndef FFX_API_ENTRY
#define FFX_API_ENTRY
#endif
#include <ffx_api.h>
#include <ffx_upscale.h>
#include <cstdint>
#include <string>

namespace vox {

class FSR4Backend {
public:
    ~FSR4Backend() { shutdown(); }

    bool load_library();
    bool is_loaded() const { return handle_ != nullptr; }
    bool is_ready() const { return context_ != nullptr; }

    bool ensure_context(const VkContext& vk, uint32_t max_w, uint32_t max_h);
    void destroy_context();
    void shutdown();

    bool query_jitter(uint32_t render_w, uint32_t display_w, uint32_t frame_idx, float& out_x, float& out_y) const;

    bool dispatch(const VkContext& vk, VkCommandBuffer cmd,
                  uint32_t render_w, uint32_t render_h,
                  uint32_t display_w, uint32_t display_h,
                  float jitter_x, float jitter_y,
                  float dt_ms, float near_z, float far_z, float fov_y_rad,
                  bool reset);

private:
    void* handle_ = nullptr;
    PfnFfxCreateContext pfn_create_ = nullptr;
    PfnFfxDestroyContext pfn_destroy_ = nullptr;
    PfnFfxDispatch pfn_dispatch_ = nullptr;
    PfnFfxQuery pfn_query_ = nullptr;

    ffxContext context_ = nullptr;
    uint32_t ctx_w_ = 0;
    uint32_t ctx_h_ = 0;
    bool needs_reset_ = true;
    bool failed_ = false;
};

} // namespace vox
