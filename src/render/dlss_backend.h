#pragma once

#include "../core/types.h"
#include <vulkan/vulkan.h>
#include <memory>
#include <string>

namespace vox {

class VkContext;

class NvidiaDlssBackend {
public:
	NvidiaDlssBackend();
	~NvidiaDlssBackend();
	NvidiaDlssBackend(const NvidiaDlssBackend&) = delete;
	NvidiaDlssBackend& operator=(const NvidiaDlssBackend&) = delete;

	bool initialize_before_vulkan();
	void shutdown_before_device();
	void unload_vulkan_library();
	void after_instance(VkInstance instance);
	void after_device(VkDevice device, VkPhysicalDevice physical_device, uint32_t graphics_queue_family);
	bool supports_device(VkPhysicalDevice physical_device) const;
	bool available() const;
	std::string status() const;

	VkResult create_instance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance);
	VkResult create_device(VkPhysicalDevice physical_device, const VkDeviceCreateInfo* info,
						   const VkAllocationCallbacks* allocator, VkDevice* device);
	VkResult create_swapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
							  const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) const;
	VkResult get_swapchain_images(VkDevice device, VkSwapchainKHR swapchain,
								  uint32_t* count, VkImage* images) const;
	void destroy_swapchain(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* allocator) const;
	VkResult acquire_next_image(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
								VkSemaphore semaphore, VkFence fence, uint32_t* image_index) const;
	VkResult queue_present(VkQueue queue, const VkPresentInfoKHR* info) const;
	VkResult wait_idle(VkDevice device) const;

	bool dispatch(const VkContext& context, VkCommandBuffer command_buffer,
				  const Mat4& view, const Mat4& projection, const Mat4& current_view_projection,
				  const Mat4& previous_view_projection, const Vec3& camera_position,
				  uint32_t render_width, uint32_t render_height,
				  uint32_t output_width, uint32_t output_height, float jitter_x, float jitter_y,
				  float near_z, float far_z, float fov_y_rad, uint32_t frame_index,
				  bool reset_history, int dlss_fsr_mode);

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace vox
