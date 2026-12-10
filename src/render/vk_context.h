#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#include "dlss_backend.h"
#include <vector>
#include <cstdint>

namespace vox {

struct VkBufferAlloc {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    VkDeviceSize alloc_offset = 0;
    VkDeviceSize alloc_size = 0;
    int32_t slab_index = -1;
};

struct VkImageAlloc {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;
};

class VkContext {
public:
    static constexpr int MAX_FRAMES_IN_FLIGHT = 2;

    bool prepare_vulkan();
    bool init(SDL_Window* window, bool vsync = true);
    void shutdown();

    void recreate_swapchain(bool vsync);
    void set_vsync(bool vsync);
    bool vsync_enabled() const { return vsync_; }

    uint32_t find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags props) const;
    VkBufferAlloc create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props) const;
    void destroy_buffer(VkBufferAlloc& buf) const;
    void copy_buffer(VkBuffer src, VkBuffer dst, VkDeviceSize size) const;
    VkDeviceAddress get_buffer_device_address(VkBuffer buf) const;

    bool rt_supported = false;
    bool fsr4_vk_caps_ok = false;
    bool wireframe_supported = false;
    NvidiaDlssBackend dlss;
    PFN_vkGetBufferDeviceAddressKHR pfnGetBufferDeviceAddressKHR = nullptr;
    PFN_vkCreateAccelerationStructureKHR pfnCreateAccelerationStructureKHR = nullptr;
    PFN_vkDestroyAccelerationStructureKHR pfnDestroyAccelerationStructureKHR = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR pfnGetAccelerationStructureBuildSizesKHR = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR pfnCmdBuildAccelerationStructuresKHR = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR pfnGetAccelerationStructureDeviceAddressKHR = nullptr;

    VkCommandBuffer begin_single_time_commands() const;
    void end_single_time_commands(VkCommandBuffer cmd) const;

    void transition_image_layout(VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                                 uint32_t mip_levels = 1, uint32_t layer_count = 1,
                                 VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) const;

    VkShaderModule create_shader_module(const std::vector<char>& code) const;

    SDL_Window* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t graphics_family = 0;
    uint32_t present_family = 0;
    VkQueue graphics_queue = VK_NULL_HANDLE;
    VkQueue present_queue = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;

    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchain_format = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D swapchain_extent{};
    std::vector<VkImage> swapchain_images;
    std::vector<VkImageView> swapchain_views;
    std::vector<VkFramebuffer> swapchain_framebuffers;

    VkImageAlloc scene_color;
    VkImageAlloc motion_vectors;
    VkImageAlloc scene_depth;
    VkImageAlloc history_color;
    VkImageAlloc upscaled_color;
    VkImageAlloc fg_prev_color;
    VkImageAlloc fg_interp_color;
    VkSampler scene_sampler = VK_NULL_HANDLE;
    VkFramebuffer scene_framebuffer = VK_NULL_HANDLE;
    VkFramebuffer upscaled_framebuffer = VK_NULL_HANDLE;

    static constexpr uint32_t SHADOW_MAP_SIZE = 2048;
    VkImageAlloc shadow_depth;
    VkSampler shadow_sampler = VK_NULL_HANDLE;
    VkFramebuffer shadow_framebuffer = VK_NULL_HANDLE;
    VkRenderPass shadow_render_pass = VK_NULL_HANDLE;

    VkRenderPass scene_render_pass = VK_NULL_HANDLE;
    VkRenderPass upscaled_render_pass = VK_NULL_HANDLE;
    VkRenderPass swapchain_render_pass = VK_NULL_HANDLE;

    std::vector<VkCommandBuffer> command_buffers;
    std::vector<VkCommandBuffer> fg_command_buffers;
    std::vector<VkCommandBuffer> present_command_buffers;
    std::vector<VkSemaphore> image_available_sems;
    std::vector<VkSemaphore> render_finished_sems;
    std::vector<VkSemaphore> fg_image_available_sems;
    std::vector<VkSemaphore> fg_render_finished_sems;
    std::vector<VkFence> in_flight_fences;

    bool framebuffer_resized = false;

private:
    bool vsync_ = true;

    struct MemSlab {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
        uint32_t mem_type = 0;
        bool device_addr = false;
        struct Range {
            VkDeviceSize offset;
            VkDeviceSize size;
        };
        std::vector<Range> free_ranges;
    };
    mutable std::vector<MemSlab> slabs_;

    bool create_instance();
    bool pick_physical_device();
    bool create_logical_device();
    bool create_command_pool();
    bool create_render_passes();
    bool create_swapchain_resources();
    void destroy_swapchain_resources();
    bool create_sync_objects();
};

} // namespace vox
