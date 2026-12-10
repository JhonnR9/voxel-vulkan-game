#include "dlss_backend.h"
#include "vk_context.h"
#include <iostream>

#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
#include <sl.h>
#include <sl_dlss.h>
#include <sl_helpers_vk.h>
#include <filesystem>
#include <windows.h>
#endif

namespace vox {

struct NvidiaDlssBackend::Impl {
	bool sdl_vulkan_loaded = false;
	bool streamline_initialized = false;
	bool dlss_supported = false;
	bool streamline_manual_vulkan = false;
	std::string status = "Streamline DLSS SDK was not configured at build time";
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	HMODULE module = nullptr;
	PFN_vkGetInstanceProcAddr get_instance_proc_addr = nullptr;
	PFN_vkGetDeviceProcAddr get_device_proc_addr = nullptr;
	PFN_vkCreateInstance create_instance_proxy = nullptr;
	PFN_vkCreateDevice create_device_proxy = nullptr;
	PFN_vkCreateSwapchainKHR create_swapchain_proxy = nullptr;
	PFN_vkDestroySwapchainKHR destroy_swapchain_proxy = nullptr;
	PFN_vkGetSwapchainImagesKHR get_swapchain_images_proxy = nullptr;
	PFN_vkAcquireNextImageKHR acquire_next_image_proxy = nullptr;
	PFN_vkQueuePresentKHR queue_present_proxy = nullptr;
	PFN_vkDeviceWaitIdle device_wait_idle_proxy = nullptr;
	PFun_slShutdown* sl_shutdown = nullptr;
	PFun_slIsFeatureSupported* sl_is_feature_supported = nullptr;
	PFun_slIsFeatureLoaded* sl_is_feature_loaded = nullptr;
	PFun_slGetNewFrameToken* sl_get_new_frame_token = nullptr;
	PFun_slSetConstants* sl_set_constants = nullptr;
	PFun_slSetTagForFrame* sl_set_tag_for_frame = nullptr;
	PFun_slEvaluateFeature* sl_evaluate_feature = nullptr;
	PFun_slGetFeatureFunction* sl_get_feature_function = nullptr;
	PFun_slFreeResources* sl_free_resources = nullptr;
	PFun_slSetVulkanInfo* sl_set_vulkan_info = nullptr;
	PFun_slDLSSSetOptions* sl_dlss_set_options = nullptr;
	void* sl_common_present_before = nullptr;
	void* sl_common_present_after = nullptr;
	VkInstance streamline_instance = VK_NULL_HANDLE;
	bool dlss_resources_allocated = false;
#endif
};

NvidiaDlssBackend::NvidiaDlssBackend() : impl_(std::make_unique<Impl>()) {}
NvidiaDlssBackend::~NvidiaDlssBackend() = default;

#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
namespace {

template <typename T>
T load_symbol(HMODULE module, const char* name) {
	return reinterpret_cast<T>(GetProcAddress(module, name));
}

std::filesystem::path executable_directory() {
	std::wstring path(32768, L'\0');
	const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
	if (length == 0 || length >= path.size()) return {};
	path.resize(length);
	return std::filesystem::path(path).parent_path();
}

std::string path_utf8(const std::filesystem::path& path) {
	const auto value = path.u8string();
	return std::string(reinterpret_cast<const char*>(value.data()), value.size());
}

void streamline_log(sl::LogType, const char* message) {
	if (message) std::cerr << "Streamline: " << message << '\n';
}

} // namespace
#endif

bool NvidiaDlssBackend::initialize_before_vulkan() {
	if (impl_->sdl_vulkan_loaded) return true;
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	const auto exe_dir = executable_directory();
	const auto interposer_path = exe_dir / L"sl.interposer.dll";
	const auto plugin_path = exe_dir / L"plugins" / L"sl.dlss.dll";
	const auto adjacent_plugin_path = exe_dir / L"sl.dlss.dll";

	if (!std::filesystem::exists(interposer_path) ||
		(!std::filesystem::exists(plugin_path) && !std::filesystem::exists(adjacent_plugin_path))) {
#if defined(GAME_STREAMLINE_ARCH_MISMATCH)
		impl_->status = "Streamline SDK has ARM64 DLLs; this x64 build needs x64 runtime DLLs";
#else
		impl_->status = "NVIDIA DLSS runtime not found; built-in AA remains available";
#endif
	} else {
		impl_->module = LoadLibraryExW(interposer_path.c_str(), nullptr,
									   LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if (impl_->module) {
			using InitFn = PFun_slInit*;
			const auto sl_init = load_symbol<InitFn>(impl_->module, "slInit");
			impl_->sl_shutdown = load_symbol<PFun_slShutdown*>(impl_->module, "slShutdown");
			impl_->sl_is_feature_supported = load_symbol<PFun_slIsFeatureSupported*>(impl_->module, "slIsFeatureSupported");
			impl_->sl_is_feature_loaded = load_symbol<PFun_slIsFeatureLoaded*>(impl_->module, "slIsFeatureLoaded");
			impl_->sl_get_new_frame_token = load_symbol<PFun_slGetNewFrameToken*>(impl_->module, "slGetNewFrameToken");
			impl_->sl_set_constants = load_symbol<PFun_slSetConstants*>(impl_->module, "slSetConstants");
			impl_->sl_set_tag_for_frame = load_symbol<PFun_slSetTagForFrame*>(impl_->module, "slSetTagForFrame");
			impl_->sl_evaluate_feature = load_symbol<PFun_slEvaluateFeature*>(impl_->module, "slEvaluateFeature");
			impl_->sl_get_feature_function = load_symbol<PFun_slGetFeatureFunction*>(impl_->module, "slGetFeatureFunction");
			impl_->sl_free_resources = load_symbol<PFun_slFreeResources*>(impl_->module, "slFreeResources");
			impl_->get_instance_proc_addr = load_symbol<PFN_vkGetInstanceProcAddr>(impl_->module, "vkGetInstanceProcAddr");
			impl_->get_device_proc_addr = load_symbol<PFN_vkGetDeviceProcAddr>(impl_->module, "vkGetDeviceProcAddr");
			impl_->sl_set_vulkan_info = load_symbol<PFun_slSetVulkanInfo*>(impl_->module, "slSetVulkanInfo");

			if (sl_init && impl_->sl_shutdown && impl_->sl_is_feature_supported &&
				impl_->sl_is_feature_loaded && impl_->sl_get_new_frame_token &&
				impl_->sl_set_constants && impl_->sl_set_tag_for_frame &&
				impl_->sl_evaluate_feature && impl_->sl_get_feature_function &&
				impl_->sl_free_resources && impl_->get_instance_proc_addr) {
				const sl::Feature dlss = sl::kFeatureDLSS;
				const std::wstring plugin_dir = (exe_dir / L"plugins").wstring();
				const std::wstring app_dir = exe_dir.wstring();
				const wchar_t* plugin_dirs[] = {plugin_dir.c_str(), app_dir.c_str()};
				sl::Preferences preferences{};
				preferences.showConsole = false;
				preferences.logLevel = sl::LogLevel::eDefault;
				preferences.logMessageCallback = streamline_log;
				preferences.flags = sl::PreferenceFlags::eDisableCLStateTracking |
								 sl::PreferenceFlags::eUseFrameBasedResourceTagging |
								 sl::PreferenceFlags::eUseManualHooking;
				preferences.featuresToLoad = &dlss;
				preferences.numFeaturesToLoad = 1;
				preferences.engine = sl::EngineType::eCustom;
				preferences.engineVersion = "0.3.2.12";
				preferences.projectId = "641e09f9-94cc-4934-856d-e505aba7d833";
				preferences.renderAPI = sl::RenderAPI::eVulkan;
				preferences.pathsToPlugins = plugin_dirs;
				preferences.numPathsToPlugins = 2;

				if (sl_init(preferences, sl::kSDKVersion) == sl::Result::eOk) {
					impl_->streamline_initialized = true;
					impl_->streamline_manual_vulkan = impl_->sl_set_vulkan_info != nullptr;
					if (SDL_Vulkan_LoadLibrary(nullptr)) {
						impl_->sdl_vulkan_loaded = true;
						impl_->status = impl_->streamline_manual_vulkan
							? "Streamline manual Vulkan path loaded; checking NVIDIA GPU support"
							: "Streamline is missing slSetVulkanInfo; built-in AA remains available";
					} else {
						impl_->status = std::string("SDL could not load the Vulkan loader: ") + SDL_GetError();
						std::cerr << impl_->status << '\n';
						shutdown_before_device();
					}
				} else {
					impl_->status = "Streamline initialization failed; built-in AA remains available";
				}
			} else {
				impl_->status = "Streamline runtime is incomplete; built-in AA remains available";
			}
		} else {
			impl_->status = "Could not load Streamline runtime; built-in AA remains available";
		}

		if (!impl_->streamline_initialized && impl_->module) {
			FreeLibrary(impl_->module);
			impl_->module = nullptr;
		}
	}
#else
	impl_->status = "NVIDIA DLSS runtime is unavailable in this build; built-in AA remains available";
#endif

	if (!impl_->sdl_vulkan_loaded) {
		if (!SDL_Vulkan_LoadLibrary(nullptr)) {
			std::cerr << "SDL_Vulkan_LoadLibrary failed: " << SDL_GetError() << '\n';
			return false;
		}
		impl_->sdl_vulkan_loaded = true;
	}
	return true;
}

void NvidiaDlssBackend::after_instance(VkInstance instance) {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	impl_->streamline_instance = instance;
	if (!impl_->streamline_initialized) return;
	if (impl_->streamline_manual_vulkan) return;
	if (!impl_->get_instance_proc_addr) return;
	impl_->create_device_proxy = reinterpret_cast<PFN_vkCreateDevice>(
		impl_->get_instance_proc_addr(instance, "vkCreateDevice"));
	if (!impl_->get_device_proc_addr) {
		impl_->get_device_proc_addr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
			impl_->get_instance_proc_addr(instance, "vkGetDeviceProcAddr"));
	}
	impl_->create_instance_proxy = reinterpret_cast<PFN_vkCreateInstance>(
		impl_->get_instance_proc_addr(VK_NULL_HANDLE, "vkCreateInstance"));
#endif
	(void)instance;
}

void NvidiaDlssBackend::after_device(VkDevice device, VkPhysicalDevice physical_device, uint32_t graphics_queue_family) {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (!impl_->streamline_initialized) {
		if (impl_->status == "Streamline loaded; checking NVIDIA GPU support")
			impl_->status = "Streamline was not initialized before Vulkan device creation";
		return;
	}
	if (impl_->streamline_manual_vulkan) {
		sl::VulkanInfo vulkan_info{};
		vulkan_info.device = device;
		vulkan_info.instance = impl_->streamline_instance;
		vulkan_info.physicalDevice = physical_device;
		vulkan_info.graphicsQueueFamily = graphics_queue_family;
		vulkan_info.graphicsQueueIndex = 0;
		const sl::Result result = impl_->sl_set_vulkan_info(vulkan_info);
		if (result != sl::Result::eOk) {
			impl_->status = "Streamline could not register the Vulkan device; built-in AA remains available";
			shutdown_before_device();
			return;
		}
	}
	if (!impl_->get_device_proc_addr && !impl_->streamline_manual_vulkan) {
		impl_->status = "Streamline vkGetDeviceProcAddr hook is unavailable";
		return;
	}
	if (!impl_->streamline_manual_vulkan) {
		impl_->create_swapchain_proxy = reinterpret_cast<PFN_vkCreateSwapchainKHR>(impl_->get_device_proc_addr(device, "vkCreateSwapchainKHR"));
		impl_->destroy_swapchain_proxy = reinterpret_cast<PFN_vkDestroySwapchainKHR>(impl_->get_device_proc_addr(device, "vkDestroySwapchainKHR"));
		impl_->get_swapchain_images_proxy = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(impl_->get_device_proc_addr(device, "vkGetSwapchainImagesKHR"));
		impl_->acquire_next_image_proxy = reinterpret_cast<PFN_vkAcquireNextImageKHR>(impl_->get_device_proc_addr(device, "vkAcquireNextImageKHR"));
		impl_->queue_present_proxy = reinterpret_cast<PFN_vkQueuePresentKHR>(impl_->get_device_proc_addr(device, "vkQueuePresentKHR"));
		impl_->device_wait_idle_proxy = reinterpret_cast<PFN_vkDeviceWaitIdle>(impl_->get_device_proc_addr(device, "vkDeviceWaitIdle"));
	}

	if (!impl_->streamline_manual_vulkan && (!impl_->create_swapchain_proxy || !impl_->destroy_swapchain_proxy ||
		!impl_->get_swapchain_images_proxy || !impl_->acquire_next_image_proxy ||
		!impl_->queue_present_proxy || !impl_->device_wait_idle_proxy)) {
		impl_->status = "Streamline Vulkan swapchain/present hooks are unavailable";
		return;
	}

	if (impl_->streamline_manual_vulkan) {
		impl_->sl_get_feature_function(sl::kFeatureCommon, "slHookVkPresent", impl_->sl_common_present_before);
		impl_->sl_get_feature_function(sl::kFeatureCommon, "slHookVkAfterPresent", impl_->sl_common_present_after);
	}
	void* dlss_function = nullptr;
	if (impl_->sl_get_feature_function(sl::kFeatureDLSS, "slDLSSSetOptions", dlss_function) != sl::Result::eOk ||
		!dlss_function) {
		impl_->status = "Streamline slDLSSSetOptions feature function is unavailable";
		return;
	}
	impl_->sl_dlss_set_options = reinterpret_cast<PFun_slDLSSSetOptions*>(dlss_function);

	sl::AdapterInfo adapter_info{};
	adapter_info.vkPhysicalDevice = physical_device;
	bool feature_loaded = false;
	if (impl_->sl_is_feature_supported(sl::kFeatureDLSS, adapter_info) == sl::Result::eOk &&
		impl_->sl_is_feature_loaded(sl::kFeatureDLSS, feature_loaded) == sl::Result::eOk && feature_loaded) {
		impl_->dlss_supported = true;
		impl_->status = "NVIDIA DLSS is supported on this Vulkan device";
	} else {
		impl_->status = "DLSS is unavailable on this GPU or driver; built-in AA remains available";
	}
#else
	(void)device;
	(void)physical_device;
#endif
}

bool NvidiaDlssBackend::supports_device(VkPhysicalDevice physical_device) const {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (!impl_->streamline_initialized || !impl_->sl_is_feature_supported) return false;
	sl::AdapterInfo adapter_info{};
	adapter_info.vkPhysicalDevice = physical_device;
	return impl_->sl_is_feature_supported(sl::kFeatureDLSS, adapter_info) == sl::Result::eOk;
#else
	(void)physical_device;
	return false;
#endif
}

bool NvidiaDlssBackend::available() const { return impl_->dlss_supported; }
std::string NvidiaDlssBackend::status() const { return impl_->status; }

VkResult NvidiaDlssBackend::create_instance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator,
									  VkInstance* instance) {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_initialized && !impl_->streamline_manual_vulkan) {
		const auto create = impl_->get_instance_proc_addr
			? reinterpret_cast<PFN_vkCreateInstance>(impl_->get_instance_proc_addr(VK_NULL_HANDLE, "vkCreateInstance"))
			: nullptr;
		const VkResult result = create ? create(info, allocator, instance) : VK_ERROR_INITIALIZATION_FAILED;
		if (result == VK_SUCCESS) return result;
		impl_->status = "Streamline Vulkan instance proxy failed (VkResult " + std::to_string(static_cast<int>(result)) + "); built-in AA remains available";
		std::cerr << impl_->status << "; retrying with the system Vulkan loader\n";
		shutdown_before_device();
		unload_vulkan_library();
		if (!SDL_Vulkan_LoadLibrary(nullptr)) return result;
		impl_->sdl_vulkan_loaded = true;
	}
#endif
	return vkCreateInstance(info, allocator, instance);
}

VkResult NvidiaDlssBackend::create_device(VkPhysicalDevice physical_device, const VkDeviceCreateInfo* info,
										const VkAllocationCallbacks* allocator, VkDevice* device) {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_initialized && !impl_->streamline_manual_vulkan) {
		const VkResult result = impl_->create_device_proxy
			? impl_->create_device_proxy(physical_device, info, allocator, device)
			: VK_ERROR_INITIALIZATION_FAILED;
		if (result == VK_SUCCESS) return result;
		impl_->status = "Streamline Vulkan device proxy failed (VkResult " + std::to_string(static_cast<int>(result)) + "); built-in AA remains available";
		std::cerr << impl_->status << "; retrying with the system Vulkan loader\n";
		shutdown_before_device();
		unload_vulkan_library();
		if (!SDL_Vulkan_LoadLibrary(nullptr)) return result;
		impl_->sdl_vulkan_loaded = true;
	}
#endif
	return vkCreateDevice(physical_device, info, allocator, device);
}

VkResult NvidiaDlssBackend::create_swapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
											   const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) const {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_initialized && impl_->create_swapchain_proxy)
		return impl_->create_swapchain_proxy(device, info, allocator, swapchain);
#endif
	return vkCreateSwapchainKHR(device, info, allocator, swapchain);
}

VkResult NvidiaDlssBackend::get_swapchain_images(VkDevice device, VkSwapchainKHR swapchain,
												   uint32_t* count, VkImage* images) const {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_initialized && impl_->get_swapchain_images_proxy)
		return impl_->get_swapchain_images_proxy(device, swapchain, count, images);
#endif
	return vkGetSwapchainImagesKHR(device, swapchain, count, images);
}

void NvidiaDlssBackend::destroy_swapchain(VkDevice device, VkSwapchainKHR swapchain,
											const VkAllocationCallbacks* allocator) const {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_initialized && impl_->destroy_swapchain_proxy) {
		impl_->destroy_swapchain_proxy(device, swapchain, allocator);
		return;
	}
#endif
	vkDestroySwapchainKHR(device, swapchain, allocator);
}

VkResult NvidiaDlssBackend::acquire_next_image(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
												 VkSemaphore semaphore, VkFence fence, uint32_t* image_index) const {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_initialized && impl_->acquire_next_image_proxy)
		return impl_->acquire_next_image_proxy(device, swapchain, timeout, semaphore, fence, image_index);
#endif
	return vkAcquireNextImageKHR(device, swapchain, timeout, semaphore, fence, image_index);
}

VkResult NvidiaDlssBackend::queue_present(VkQueue queue, const VkPresentInfoKHR* info) const {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_manual_vulkan && impl_->sl_common_present_before && impl_->sl_common_present_after) {
		using PresentBefore = VkResult(VkQueue, const VkPresentInfoKHR*, bool&);
		using PresentAfter = VkResult();
		bool skip = false;
		const VkResult before = reinterpret_cast<PresentBefore*>(impl_->sl_common_present_before)(queue, info, skip);
		if (before != VK_SUCCESS) return before;
		const VkResult present = skip ? VK_SUCCESS : vkQueuePresentKHR(queue, info);
		const VkResult after = reinterpret_cast<PresentAfter*>(impl_->sl_common_present_after)();
		return present != VK_SUCCESS ? present : after;
	}
	if (impl_->streamline_initialized && impl_->queue_present_proxy)
		return impl_->queue_present_proxy(queue, info);
#endif
	return vkQueuePresentKHR(queue, info);
}

VkResult NvidiaDlssBackend::wait_idle(VkDevice device) const {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_initialized && impl_->device_wait_idle_proxy)
		return impl_->device_wait_idle_proxy(device);
#endif
	return vkDeviceWaitIdle(device);
}

bool NvidiaDlssBackend::dispatch(const VkContext& context, VkCommandBuffer command_buffer,
								  const Mat4& view, const Mat4& projection, const Mat4& current_view_projection,
								  const Mat4& previous_view_projection, const Vec3& camera_position,
								  uint32_t render_width, uint32_t render_height,
								  uint32_t output_width, uint32_t output_height, float jitter_x, float jitter_y,
								  float near_z, float far_z, float fov_y_rad, uint32_t frame_index,
								  bool reset_history, int dlss_fsr_mode) {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (!available() || render_width == 0 || render_height == 0 || output_width == 0 || output_height == 0) return false;
	auto disable_dlss = [this](const char* reason) {
		std::cerr << "Streamline DLAA failed: " << reason << "; using built-in AA\n";
		impl_->status = std::string("DLAA failed: ") + reason + "; built-in AA is active";
		impl_->dlss_supported = false;
		return false;
	};

	sl::FrameToken* frame_token = nullptr;
	if (impl_->sl_get_new_frame_token(frame_token, &frame_index) != sl::Result::eOk || !frame_token)
		return disable_dlss("could not acquire a frame token");
	const sl::ViewportHandle viewport(0);

	auto copy_matrix = [](sl::float4x4& dst, const Mat4& src) {
		for (uint32_t row = 0; row < 4; ++row) {
			dst[row] = sl::float4(src[0][row], src[1][row], src[2][row], src[3][row]);
		}
	};
	const Mat4 effective_previous_view_projection = reset_history ? current_view_projection : previous_view_projection;
	const Mat4 clip_to_prev = effective_previous_view_projection * glm::inverse(current_view_projection);
	const Mat4 prev_to_clip = glm::inverse(clip_to_prev);
	sl::Constants constants{};
	copy_matrix(constants.cameraViewToClip, projection);
	copy_matrix(constants.clipToCameraView, glm::inverse(projection));
	copy_matrix(constants.clipToPrevClip, clip_to_prev);
	copy_matrix(constants.prevClipToClip, prev_to_clip);
	constants.jitterOffset = sl::float2(jitter_x, jitter_y);
	constants.mvecScale = sl::float2(1.0f, 1.0f);
	constants.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
	constants.cameraPos = sl::float3(camera_position.x, camera_position.y, camera_position.z);
	const Mat4 inverse_view = glm::inverse(view);
	const Vec3 camera_right = glm::normalize(Vec3(inverse_view[0]));
	const Vec3 camera_up = glm::normalize(Vec3(inverse_view[1]));
	const Vec3 camera_forward = glm::normalize(-Vec3(inverse_view[2]));
	constants.cameraRight = sl::float3(camera_right.x, camera_right.y, camera_right.z);
	constants.cameraUp = sl::float3(camera_up.x, camera_up.y, camera_up.z);
	constants.cameraFwd = sl::float3(camera_forward.x, camera_forward.y, camera_forward.z);
	constants.cameraNear = near_z;
	constants.cameraFar = far_z;
	constants.cameraFOV = fov_y_rad;
	constants.cameraAspectRatio = float(output_width) / float(output_height);
	constants.motionVectorsInvalidValue = 0.0f;
	constants.depthInverted = sl::Boolean::eFalse;
	constants.cameraMotionIncluded = sl::Boolean::eTrue;
	constants.motionVectors3D = sl::Boolean::eFalse;
	constants.reset = reset_history ? sl::Boolean::eTrue : sl::Boolean::eFalse;
	constants.motionVectorsJittered = sl::Boolean::eFalse;
	if (impl_->sl_set_constants(constants, *frame_token, viewport) != sl::Result::eOk)
		return disable_dlss("camera constants were rejected");
	if (reset_history && impl_->dlss_resources_allocated) {
		if (wait_idle(context.device) != VK_SUCCESS ||
			impl_->sl_free_resources(sl::kFeatureDLSS, viewport) != sl::Result::eOk) {
			std::cerr << "Could not reset Streamline DLAA temporal resources; disabling DLAA\n";
			impl_->dlss_supported = false;
			return false;
		}
		impl_->dlss_resources_allocated = false;
	}

	sl::DLSSOptions options{};
	switch (dlss_fsr_mode) {
		case 2: options.mode = sl::DLSSMode::eMaxQuality; break;
		case 3: options.mode = sl::DLSSMode::eBalanced; break;
		case 4: options.mode = sl::DLSSMode::eMaxPerformance; break;
		case 5: options.mode = sl::DLSSMode::eUltraPerformance; break;
		default: options.mode = sl::DLSSMode::eDLAA; break;
	}
	options.outputWidth = output_width;
	options.outputHeight = output_height;
	options.colorBuffersHDR = sl::Boolean::eTrue;
	options.useAutoExposure = sl::Boolean::eTrue;
	if (impl_->sl_dlss_set_options(viewport, options) != sl::Result::eOk)
		return disable_dlss("DLAA options were rejected");

	auto make_resource = [](const VkImageAlloc& image, VkFormat format, VkImageLayout layout,
						VkImageUsageFlags usage, uint32_t resource_width, uint32_t resource_height) {
		sl::Resource resource(sl::ResourceType::eTex2d, reinterpret_cast<void*>(image.image), nullptr,
							  reinterpret_cast<void*>(image.view), static_cast<uint32_t>(layout));
		resource.width = resource_width;
		resource.height = resource_height;
		resource.nativeFormat = static_cast<uint32_t>(format);
		resource.mipLevels = 1;
		resource.arrayLayers = 1;
		resource.flags = 0;
		resource.usage = usage;
		return resource;
	};
	sl::Resource color_in = make_resource(context.scene_color, VK_FORMAT_R16G16B16A16_SFLOAT,
										  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
										  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
										  render_width, render_height);
	sl::Resource color_out = make_resource(context.upscaled_color, VK_FORMAT_R16G16B16A16_SFLOAT,
										   VK_IMAGE_LAYOUT_GENERAL,
										   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
											   VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
										   output_width, output_height);
	sl::Resource depth = make_resource(context.scene_depth, VK_FORMAT_D32_SFLOAT,
										   VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
										   VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
										   render_width, render_height);
	sl::Resource motion = make_resource(context.motion_vectors, VK_FORMAT_R16G16_SFLOAT,
											VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
											VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
											render_width, render_height);
	const sl::Extent input_extent{0, 0, render_width, render_height};
	const sl::Extent output_extent{0, 0, output_width, output_height};
	sl::ResourceTag tags[] = {
		{&color_in, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eOnlyValidNow, &input_extent},
		{&color_out, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eOnlyValidNow, &output_extent},
		{&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &input_extent},
		{&motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &input_extent}
	};

	VkImageMemoryBarrier depth_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
	depth_barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depth_barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
	depth_barrier.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	depth_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	depth_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	depth_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	depth_barrier.image = context.scene_depth.image;
	depth_barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &depth_barrier);

	VkImageMemoryBarrier output_barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
	output_barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	output_barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	output_barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
	output_barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	output_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	output_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	output_barrier.image = context.upscaled_color.image;
	output_barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &output_barrier);

	auto* sl_command_buffer = reinterpret_cast<sl::CommandBuffer*>(command_buffer);
	const bool tagged = impl_->sl_set_tag_for_frame(*frame_token, viewport, tags, 4, sl_command_buffer) == sl::Result::eOk;
	const sl::BaseStructure* inputs[] = {&viewport};
	const bool evaluated = tagged &&
		impl_->sl_evaluate_feature(sl::kFeatureDLSS, *frame_token, inputs, 1, sl_command_buffer) == sl::Result::eOk;

	output_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
	output_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	output_barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
	output_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
						 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &output_barrier);
	if (evaluated) {
		impl_->dlss_resources_allocated = true;
	} else {
		depth_barrier.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		depth_barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depth_barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		depth_barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						 VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
						 0, 0, nullptr, 0, nullptr, 1, &depth_barrier);
		return disable_dlss(tagged ? "DLSS evaluation failed" : "DLSS resources could not be tagged");
	}
	return true;
#else
	(void)context;
	(void)command_buffer;
	(void)view;
	(void)projection;
	(void)current_view_projection;
	(void)previous_view_projection;
	(void)camera_position;
	(void)render_width;
	(void)render_height;
	(void)output_width;
	(void)output_height;
	(void)jitter_x;
	(void)jitter_y;
	(void)near_z;
	(void)far_z;
	(void)fov_y_rad;
	(void)frame_index;
	(void)reset_history;
	return false;
#endif
}

void NvidiaDlssBackend::shutdown_before_device() {
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->streamline_initialized && impl_->sl_shutdown) {
		const auto result = impl_->sl_shutdown();
		if (result != sl::Result::eOk) std::cerr << "Streamline shutdown reported an error\n";
		impl_->streamline_initialized = false;
	}
	impl_->dlss_supported = false;
	impl_->dlss_resources_allocated = false;
	impl_->get_device_proc_addr = nullptr;
	impl_->create_instance_proxy = nullptr;
	impl_->create_device_proxy = nullptr;
	impl_->create_swapchain_proxy = nullptr;
	impl_->destroy_swapchain_proxy = nullptr;
	impl_->get_swapchain_images_proxy = nullptr;
	impl_->acquire_next_image_proxy = nullptr;
	impl_->queue_present_proxy = nullptr;
	impl_->device_wait_idle_proxy = nullptr;
#endif
}

void NvidiaDlssBackend::unload_vulkan_library() {
	if (impl_->sdl_vulkan_loaded) {
		SDL_Vulkan_UnloadLibrary();
		impl_->sdl_vulkan_loaded = false;
	}
#if defined(GAME_HAS_STREAMLINE_DLSS) && defined(_WIN32)
	if (impl_->module) {
		FreeLibrary(impl_->module);
		impl_->module = nullptr;
	}
#endif
}

} // namespace vox
