#include "fsr4_loader.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <filesystem>
#include <iostream>

namespace vox {
namespace {

constexpr ffxStructType_t kBackendVkDescType = 3u;
struct CreateBackendVkDesc {
    ffxCreateContextDescHeader header;
    VkDevice device;
    VkPhysicalDevice physicalDevice;
    PFN_vkGetDeviceProcAddr getDeviceProcAddr;
};

void fsr4_message_cb(uint32_t type, const wchar_t* message) {
    (void)type;
    if (message) {
        std::wcerr << L"[FSR4] " << message << L"\n";
    }
}

FfxApiResource make_vk_res(VkImage image, uint32_t w, uint32_t h, uint32_t fmt, uint32_t usage, uint32_t state) {
    FfxApiResource r{};
    r.resource = reinterpret_cast<void*>(image);
    r.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    r.description.format = fmt;
    r.description.width = w;
    r.description.height = h;
    r.description.depth = 1;
    r.description.mipCount = 1;
    r.description.flags = FFX_API_RESOURCE_FLAGS_NONE;
    r.description.usage = usage;
    r.state = state;
    return r;
}

} // namespace

bool FSR4Backend::load_library() {
    if (handle_) return true;

#ifdef _WIN32
    constexpr const char* kLibName = "amd_fidelityfx_upscaler_vk.dll";
    const char* candidates[] = {
        "./amd_fidelityfx_upscaler_vk.dll",
        "amd_fidelityfx_upscaler_vk.dll",
#ifdef GAME_FSR4_LIB
        GAME_FSR4_LIB,
#endif
    };
#else
    constexpr const char* kLibName = "amd_fidelityfx_upscaler_vk.so";
    const char* candidates[] = {
        "./amd_fidelityfx_upscaler_vk.so",
        "amd_fidelityfx_upscaler_vk.so",
#ifdef GAME_FSR4_LIB
        GAME_FSR4_LIB,
#endif
    };
#endif

    for (const char* path : candidates) {
        if (!path) continue;
        std::filesystem::path fs_path(path);
        if (path[0] == '.' || fs_path.is_absolute()) {
            if (!std::filesystem::exists(fs_path)) continue;
        }
#ifdef _WIN32
        handle_ = reinterpret_cast<void*>(LoadLibraryA(path));
#else
        handle_ = dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
        if (handle_) break;
    }

    if (!handle_) {
        std::cerr << "FSR4 library (" << kLibName << ") not found (using built-in TAAU fallback)\n";
        return false;
    }

#ifdef _WIN32
    auto load_sym = [&](const char* name) -> void* {
        return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle_), name));
    };
#else
    auto load_sym = [&](const char* name) -> void* {
        return dlsym(handle_, name);
    };
#endif

    pfn_create_ = reinterpret_cast<PfnFfxCreateContext>(load_sym("ffxCreateContext"));
    pfn_destroy_ = reinterpret_cast<PfnFfxDestroyContext>(load_sym("ffxDestroyContext"));
    pfn_dispatch_ = reinterpret_cast<PfnFfxDispatch>(load_sym("ffxDispatch"));
    pfn_query_ = reinterpret_cast<PfnFfxQuery>(load_sym("ffxQuery"));

    if (!pfn_create_ || !pfn_destroy_ || !pfn_dispatch_ || !pfn_query_) {
        std::cerr << "FSR4 library (" << kLibName << ") missing ffx_api symbols\n";
#ifdef _WIN32
        FreeLibrary(reinterpret_cast<HMODULE>(handle_));
#else
        dlclose(handle_);
#endif
        handle_ = nullptr;
        return false;
    }

    std::cout << "FSR 4.1.1 Vulkan library loaded (" << kLibName << ")\n";
    return true;
}

bool FSR4Backend::ensure_context(const VkContext& vk, uint32_t max_w, uint32_t max_h) {
    if (failed_ || !handle_ || !vk.fsr4_vk_caps_ok) return false;
    if (context_ && ctx_w_ == max_w && ctx_h_ == max_h) return true;

    destroy_context();

    CreateBackendVkDesc backend{};
    backend.header.type = kBackendVkDescType;
    backend.header.pNext = nullptr;
    backend.device = vk.device;
    backend.physicalDevice = vk.physical_device;
    backend.getDeviceProcAddr = vkGetDeviceProcAddr;

    ffxCreateContextDescUpscale desc{};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    desc.header.pNext = &backend.header;
    desc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE |
                 FFX_UPSCALE_ENABLE_AUTO_EXPOSURE |
                 FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
    desc.maxRenderSize = {max_w, max_h};
    desc.maxUpscaleSize = {max_w, max_h};
    desc.fpMessage = fsr4_message_cb;

    ffxReturnCode_t rc = pfn_create_(&context_, &desc.header, nullptr);
    if (rc != FFX_API_RETURN_OK || !context_) {
        std::cerr << "ffxCreateContext (FSR4) failed with code " << rc << " — falling back to built-in TAAU\n";
        context_ = nullptr;
        failed_ = true;
        return false;
    }

    ctx_w_ = max_w;
    ctx_h_ = max_h;
    needs_reset_ = true;
    std::cout << "FSR 4.1.1 context created (" << max_w << "x" << max_h << ")\n";
    return true;
}

void FSR4Backend::destroy_context() {
    if (context_ && pfn_destroy_) {
        pfn_destroy_(&context_, nullptr);
        context_ = nullptr;
    }
    ctx_w_ = 0;
    ctx_h_ = 0;
    needs_reset_ = true;
}

void FSR4Backend::shutdown() {
    destroy_context();
    if (handle_) {
#ifdef _WIN32
        FreeLibrary(reinterpret_cast<HMODULE>(handle_));
#else
        dlclose(handle_);
#endif
        handle_ = nullptr;
    }
    pfn_create_ = nullptr;
    pfn_destroy_ = nullptr;
    pfn_dispatch_ = nullptr;
    pfn_query_ = nullptr;
}

bool FSR4Backend::query_jitter(uint32_t render_w, uint32_t display_w, uint32_t frame_idx, float& out_x, float& out_y) const {
    if (!context_ || !pfn_query_) return false;
    int32_t phase_count = 0;
    ffxQueryDescUpscaleGetJitterPhaseCount pq{};
    pq.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT;
    pq.renderWidth = render_w;
    pq.displayWidth = display_w;
    pq.pOutPhaseCount = &phase_count;
    if (pfn_query_(const_cast<ffxContext*>(&context_), &pq.header) != FFX_API_RETURN_OK || phase_count <= 0) {
        return false;
    }

    ffxQueryDescUpscaleGetJitterOffset jq{};
    jq.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET;
    jq.index = int32_t(frame_idx % uint32_t(phase_count));
    jq.phaseCount = phase_count;
    jq.pOutX = &out_x;
    jq.pOutY = &out_y;
    return pfn_query_(const_cast<ffxContext*>(&context_), &jq.header) == FFX_API_RETURN_OK;
}

bool FSR4Backend::dispatch(const VkContext& vk, VkCommandBuffer cmd,
                           uint32_t render_w, uint32_t render_h,
                           uint32_t display_w, uint32_t display_h,
                           float jitter_x, float jitter_y,
                           float dt_ms, float near_z, float far_z, float fov_y_rad,
                           bool reset) {
    if (!context_ || !pfn_dispatch_) return false;

    // Transition scene_depth -> DEPTH_STENCIL_READ_ONLY_OPTIMAL, upscaled_color -> GENERAL
    VkImageMemoryBarrier pre[2]{};
    pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    pre[0].oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    pre[0].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    pre[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    pre[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    pre[0].image = vk.scene_depth.image;
    pre[0].subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};

    pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    pre[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    pre[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    pre[1].srcAccessMask = 0;
    pre[1].dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    pre[1].image = vk.upscaled_color.image;
    pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 2, pre);

    ffxDispatchDescUpscale dd{};
    dd.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    dd.commandList = reinterpret_cast<void*>(cmd);
    dd.color = make_vk_res(vk.scene_color.image, display_w, display_h,
                           FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT,
                           FFX_API_RESOURCE_USAGE_RENDERTARGET,
                           FFX_API_RESOURCE_STATE_COMPUTE_READ);
    dd.depth = make_vk_res(vk.scene_depth.image, display_w, display_h,
                           FFX_API_SURFACE_FORMAT_R32_FLOAT,
                           FFX_API_RESOURCE_USAGE_DEPTHTARGET,
                           FFX_API_RESOURCE_STATE_COMPUTE_READ);
    dd.motionVectors = make_vk_res(vk.motion_vectors.image, display_w, display_h,
                                   FFX_API_SURFACE_FORMAT_R16G16_FLOAT,
                                   FFX_API_RESOURCE_USAGE_RENDERTARGET,
                                   FFX_API_RESOURCE_STATE_COMPUTE_READ);
    dd.output = make_vk_res(vk.upscaled_color.image, display_w, display_h,
                            FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT,
                            FFX_API_RESOURCE_USAGE_UAV,
                            FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);

    dd.jitterOffset = {jitter_x, jitter_y};
    dd.motionVectorScale = {float(render_w), float(render_h)};
    dd.renderSize = {render_w, render_h};
    dd.upscaleSize = {display_w, display_h};
    dd.enableSharpening = true;
    dd.sharpness = 0.35f;
    dd.frameTimeDelta = dt_ms;
    dd.preExposure = 1.0f;
    dd.reset = reset || needs_reset_;
    needs_reset_ = false;
    dd.cameraNear = near_z;
    dd.cameraFar = far_z;
    dd.cameraFovAngleVertical = fov_y_rad;
    dd.viewSpaceToMetersFactor = 1.0f;
    dd.flags = 0;

    ffxReturnCode_t rc = pfn_dispatch_(&context_, &dd.header);

    // Transition upscaled_color -> SHADER_READ_ONLY_OPTIMAL for underwater/swapchain pass
    VkImageMemoryBarrier post{};
    post.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    post.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    post.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    post.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    post.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    post.image = vk.upscaled_color.image;
    post.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &post);

    if (rc != FFX_API_RETURN_OK) {
        std::cerr << "ffxDispatch (FSR4) failed with code " << rc << "\n";
        failed_ = true;
        return false;
    }
    return true;
}

} // namespace vox
