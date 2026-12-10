#include "vk_context.h"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <set>

namespace vox {

bool VkContext::prepare_vulkan() {
    if (!dlss.initialize_before_vulkan()) {
        dlss.unload_vulkan_library();
        return false;
    }
    return true;
}

bool VkContext::init(SDL_Window* win, bool vsync) {
    window = win;
    vsync_ = vsync;
    if (!prepare_vulkan()) return false;
    auto fail_initialization = [this]() {
        shutdown();
        return false;
    };
    if (!create_instance()) return fail_initialization();
    dlss.after_instance(instance);
    if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface)) {
        std::cerr << "SDL_Vulkan_CreateSurface failed: " << SDL_GetError() << "\n";
        return fail_initialization();
    }
    if (!pick_physical_device()) return fail_initialization();
    if (!create_logical_device()) return fail_initialization();
    if (!create_command_pool()) return fail_initialization();
    if (!create_render_passes()) return fail_initialization();
    if (!create_swapchain_resources()) return fail_initialization();
    if (!create_sync_objects()) return fail_initialization();
    return true;
}

void VkContext::shutdown() {
    if (device != VK_NULL_HANDLE) dlss.wait_idle(device);

    destroy_swapchain_resources();
    if (surface != VK_NULL_HANDLE) {
        SDL_Vulkan_DestroySurface(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }

    for (size_t i = 0; i < image_available_sems.size(); ++i) {
        if (image_available_sems[i] != VK_NULL_HANDLE) vkDestroySemaphore(device, image_available_sems[i], nullptr);
        if (render_finished_sems[i] != VK_NULL_HANDLE) vkDestroySemaphore(device, render_finished_sems[i], nullptr);
        if (fg_image_available_sems[i] != VK_NULL_HANDLE) vkDestroySemaphore(device, fg_image_available_sems[i], nullptr);
        if (fg_render_finished_sems[i] != VK_NULL_HANDLE) vkDestroySemaphore(device, fg_render_finished_sems[i], nullptr);
        if (in_flight_fences[i] != VK_NULL_HANDLE) vkDestroyFence(device, in_flight_fences[i], nullptr);
    }
    image_available_sems.clear();
    render_finished_sems.clear();
    fg_image_available_sems.clear();
    fg_render_finished_sems.clear();
    in_flight_fences.clear();
    if (scene_sampler != VK_NULL_HANDLE) vkDestroySampler(device, scene_sampler, nullptr);
    scene_sampler = VK_NULL_HANDLE;
    if (shadow_sampler != VK_NULL_HANDLE) vkDestroySampler(device, shadow_sampler, nullptr);
    shadow_sampler = VK_NULL_HANDLE;
    if (shadow_framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(device, shadow_framebuffer, nullptr);
    shadow_framebuffer = VK_NULL_HANDLE;
    if (shadow_depth.view != VK_NULL_HANDLE) vkDestroyImageView(device, shadow_depth.view, nullptr);
    if (shadow_depth.image != VK_NULL_HANDLE) vkDestroyImage(device, shadow_depth.image, nullptr);
    if (shadow_depth.memory != VK_NULL_HANDLE) vkFreeMemory(device, shadow_depth.memory, nullptr);
    shadow_depth = {};
    for (auto& slab : slabs_) {
        if (slab.memory != VK_NULL_HANDLE) vkFreeMemory(device, slab.memory, nullptr);
    }
    slabs_.clear();
    if (shadow_render_pass != VK_NULL_HANDLE) vkDestroyRenderPass(device, shadow_render_pass, nullptr);
    shadow_render_pass = VK_NULL_HANDLE;
    if (scene_render_pass != VK_NULL_HANDLE) vkDestroyRenderPass(device, scene_render_pass, nullptr);
    scene_render_pass = VK_NULL_HANDLE;
    if (upscaled_render_pass != VK_NULL_HANDLE) vkDestroyRenderPass(device, upscaled_render_pass, nullptr);
    upscaled_render_pass = VK_NULL_HANDLE;
    if (swapchain_render_pass != VK_NULL_HANDLE) vkDestroyRenderPass(device, swapchain_render_pass, nullptr);
    swapchain_render_pass = VK_NULL_HANDLE;
    if (command_pool != VK_NULL_HANDLE) vkDestroyCommandPool(device, command_pool, nullptr);
    command_pool = VK_NULL_HANDLE;
    dlss.shutdown_before_device();
    if (device != VK_NULL_HANDLE) vkDestroyDevice(device, nullptr);
    device = VK_NULL_HANDLE;
    if (instance != VK_NULL_HANDLE) vkDestroyInstance(instance, nullptr);
    instance = VK_NULL_HANDLE;
    physical_device = VK_NULL_HANDLE;
    graphics_queue = VK_NULL_HANDLE;
    present_queue = VK_NULL_HANDLE;
    command_buffers.clear();
    fg_command_buffers.clear();
    present_command_buffers.clear();
    dlss.unload_vulkan_library();
}

bool VkContext::create_instance() {
    Uint32 ext_count = 0;
    const char* const* sdl_exts = SDL_Vulkan_GetInstanceExtensions(&ext_count);
    std::vector<const char*> exts(sdl_exts, sdl_exts + ext_count);

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Vulkan Voxel Game";
    app.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    app.pEngineName = "VoxVK";
    app.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    app.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.ppEnabledExtensionNames = exts.data();

    if (dlss.create_instance(&ci, nullptr, &instance) != VK_SUCCESS) {
        std::cerr << "vkCreateInstance failed\n";
        return false;
    }
    return true;
}

bool VkContext::pick_physical_device() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    if (count == 0) {
        std::cerr << "No Vulkan physical devices found\n";
        return false;
    }
    std::vector<VkPhysicalDevice> devs(count);
    vkEnumeratePhysicalDevices(instance, &count, devs.data());
    VkPhysicalDevice fallback_device = VK_NULL_HANDLE;
    uint32_t fallback_graphics_family = 0;
    uint32_t fallback_present_family = 0;

    for (auto dev : devs) {
        uint32_t qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qcount, nullptr);
        std::vector<VkQueueFamilyProperties> qprops(qcount);
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qcount, qprops.data());

        int g = -1, p = -1;
        for (uint32_t i = 0; i < qcount; ++i) {
            if (qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) g = int(i);
            VkBool32 ps = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface, &ps);
            if (ps) p = int(i);
            if (g >= 0 && p >= 0) break;
        }
        if (g >= 0 && p >= 0) {
            if (fallback_device == VK_NULL_HANDLE) {
                fallback_device = dev;
                fallback_graphics_family = uint32_t(g);
                fallback_present_family = uint32_t(p);
            }
            if (dlss.supports_device(dev)) {
                physical_device = dev;
                graphics_family = uint32_t(g);
                present_family = uint32_t(p);
                break;
            }
        }
    }
    if (physical_device == VK_NULL_HANDLE) {
        physical_device = fallback_device;
        graphics_family = fallback_graphics_family;
        present_family = fallback_present_family;
    }
    if (physical_device == VK_NULL_HANDLE) {
        std::cerr << "No suitable Vulkan GPU found\n";
        return false;
    }
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_device, &props);
    std::cout << "Vulkan GPU: " << props.deviceName << "\n";
    return true;
}

bool VkContext::create_logical_device() {
    uint32_t ext_count = 0;
    vkEnumerateDeviceExtensionProperties(physical_device, nullptr, &ext_count, nullptr);
    std::vector<VkExtensionProperties> avail(ext_count);
    vkEnumerateDeviceExtensionProperties(physical_device, nullptr, &ext_count, avail.data());
    auto has_ext = [&](const char* name) {
        for (const auto& e : avail) {
            if (std::strcmp(e.extensionName, name) == 0) return true;
        }
        return false;
    };

    rt_supported = has_ext(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
                   has_ext(VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
                   has_ext(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME) &&
                   has_ext(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);

    const bool has_desc_buf = has_ext(VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME);
    const bool has_coop_mat = has_ext(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
    const bool has_float8 = has_ext(VK_EXT_SHADER_FLOAT8_EXTENSION_NAME);
    const bool has_nvx_binary_import = has_ext(VK_NVX_BINARY_IMPORT_EXTENSION_NAME);
    const bool has_nvx_image_view_handle = has_ext(VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME);
    const bool has_ext_buffer_address = has_ext(VK_EXT_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
    const bool has_timeline_semaphore = has_ext(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    const bool has_push_descriptor = has_ext(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);

    std::set<uint32_t> families = {graphics_family, present_family};
    std::vector<VkDeviceQueueCreateInfo> qcis;
    float prio = 1.0f;
    for (uint32_t fam : families) {
        VkDeviceQueueCreateInfo qci{};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = fam;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;
        qcis.push_back(qci);
    }

    VkPhysicalDeviceFeatures supported_feats{};
    vkGetPhysicalDeviceFeatures(physical_device, &supported_feats);

    VkPhysicalDeviceFeatures features{};
    features.samplerAnisotropy = VK_TRUE;
    if (supported_feats.fillModeNonSolid) {
        features.fillModeNonSolid = VK_TRUE;
        wireframe_supported = true;
    }
    if (rt_supported) features.shaderInt64 = VK_TRUE;

    std::vector<const char*> dev_exts = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    if (has_nvx_binary_import) dev_exts.push_back(VK_NVX_BINARY_IMPORT_EXTENSION_NAME);
    if (has_nvx_image_view_handle) dev_exts.push_back(VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME);
    if (has_ext_buffer_address) dev_exts.push_back(VK_EXT_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
    if (has_timeline_semaphore) dev_exts.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    if (has_push_descriptor) dev_exts.push_back(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);

    // Query supported 1.2 / 1.3 / ext features cleanly
    VkPhysicalDeviceVulkan12Features vk12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan13Features vk13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceDescriptorBufferFeaturesEXT db_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_FEATURES_EXT};
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR};
    VkPhysicalDeviceShaderFloat8FeaturesEXT f8_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceRayQueryFeaturesKHR rq_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};

    vk12.pNext = &vk13;
    VkBaseOutStructure* tail_node = reinterpret_cast<VkBaseOutStructure*>(&vk13);
    auto chain = [&](void* s) {
        auto* node = reinterpret_cast<VkBaseOutStructure*>(s);
        tail_node->pNext = node;
        tail_node = node;
    };
    if (has_desc_buf) {
        dev_exts.push_back(VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME);
        chain(&db_feat);
    }
    if (has_coop_mat) {
        dev_exts.push_back(VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME);
        chain(&cm_feat);
    }
    if (has_float8) {
        dev_exts.push_back(VK_EXT_SHADER_FLOAT8_EXTENSION_NAME);
        chain(&f8_feat);
    }
    if (rt_supported) {
        dev_exts.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        dev_exts.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        dev_exts.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        chain(&as_feat);
        chain(&rq_feat);
    }

    VkPhysicalDeviceFeatures2 query_feats{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    query_feats.pNext = &vk12;
    vkGetPhysicalDeviceFeatures2(physical_device, &query_feats);

    fsr4_vk_caps_ok = has_desc_buf && vk12.bufferDeviceAddress && vk13.synchronization2 && db_feat.descriptorBuffer;
    if (rt_supported && (!as_feat.accelerationStructure || !rq_feat.rayQuery || !vk12.bufferDeviceAddress)) {
        rt_supported = false;
    }

    VkPhysicalDeviceFeatures2 enabled_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    enabled_features.features = features;
    enabled_features.pNext = &vk12;

    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext = &enabled_features;
    dci.queueCreateInfoCount = static_cast<uint32_t>(qcis.size());
    dci.pQueueCreateInfos = qcis.data();
    dci.enabledExtensionCount = static_cast<uint32_t>(dev_exts.size());
    dci.ppEnabledExtensionNames = dev_exts.data();
    dci.pEnabledFeatures = nullptr;

    if (dlss.create_device(physical_device, &dci, nullptr, &device) != VK_SUCCESS) {
        std::cerr << "vkCreateDevice failed\n";
        return false;
    }
    vkGetDeviceQueue(device, graphics_family, 0, &graphics_queue);
    dlss.after_device(device, physical_device, graphics_family);
    if (!dlss.status().empty()) std::cerr << "DLAA backend: " << dlss.status() << '\n';
    vkGetDeviceQueue(device, present_family, 0, &present_queue);

    if (rt_supported) {
        pfnGetBufferDeviceAddressKHR = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
            vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddress"));
        if (!pfnGetBufferDeviceAddressKHR) {
            pfnGetBufferDeviceAddressKHR = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
                vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddressKHR"));
        }
        pfnCreateAccelerationStructureKHR = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
            vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR"));
        pfnDestroyAccelerationStructureKHR = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
            vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR"));
        pfnGetAccelerationStructureBuildSizesKHR = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
            vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR"));
        pfnCmdBuildAccelerationStructuresKHR = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
            vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR"));
        pfnGetAccelerationStructureDeviceAddressKHR = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
            vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR"));
        if (!pfnGetBufferDeviceAddressKHR || !pfnCreateAccelerationStructureKHR ||
            !pfnDestroyAccelerationStructureKHR || !pfnGetAccelerationStructureBuildSizesKHR ||
            !pfnCmdBuildAccelerationStructuresKHR || !pfnGetAccelerationStructureDeviceAddressKHR) {
            rt_supported = false;
        } else {
            std::cout << "Vulkan Ray Tracing (VK_KHR_ray_query) enabled!\n";
        }
    }
    return true;
}

bool VkContext::create_command_pool() {
    VkCommandPoolCreateInfo cpci{};
    cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = graphics_family;
    if (vkCreateCommandPool(device, &cpci, nullptr, &command_pool) != VK_SUCCESS) return false;

    command_buffers.resize(MAX_FRAMES_IN_FLIGHT);
    fg_command_buffers.resize(MAX_FRAMES_IN_FLIGHT);
    present_command_buffers.resize(MAX_FRAMES_IN_FLIGHT);
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.commandPool = command_pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = MAX_FRAMES_IN_FLIGHT;
    if (vkAllocateCommandBuffers(device, &cbai, command_buffers.data()) != VK_SUCCESS) return false;
    if (vkAllocateCommandBuffers(device, &cbai, fg_command_buffers.data()) != VK_SUCCESS) return false;
    return vkAllocateCommandBuffers(device, &cbai, present_command_buffers.data()) == VK_SUCCESS;
}

bool VkContext::create_render_passes() {
    // 1. Offscreen Scene Render Pass (Color RGBA16F + Motion Vectors RG16F + Depth)
    {
        VkAttachmentDescription color_att{};
        color_att.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        color_att.samples = VK_SAMPLE_COUNT_1_BIT;
        color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color_att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentDescription motion_att{};
        motion_att.format = VK_FORMAT_R16G16_SFLOAT;
        motion_att.samples = VK_SAMPLE_COUNT_1_BIT;
        motion_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        motion_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        motion_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        motion_att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentDescription depth_att{};
        depth_att.format = VK_FORMAT_D32_SFLOAT;
        depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
        depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depth_att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference color_refs[2] = {
            {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
            {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}
        };
        VkAttachmentReference depth_ref{2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 2;
        subpass.pColorAttachments = color_refs;
        subpass.pDepthStencilAttachment = &depth_ref;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkAttachmentDescription atts[3] = {color_att, motion_att, depth_att};
        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 3;
        rpci.pAttachments = atts;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = 2;
        rpci.pDependencies = deps;

        if (vkCreateRenderPass(device, &rpci, nullptr, &scene_render_pass) != VK_SUCCESS) return false;
    }

    // 1b. Upscaled / TAAU Render Pass (Color RGBA16F)
    {
        VkAttachmentDescription color_att{};
        color_att.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        color_att.samples = VK_SAMPLE_COUNT_1_BIT;
        color_att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color_att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;

        VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpci.attachmentCount = 1;
        rpci.pAttachments = &color_att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = 2;
        rpci.pDependencies = deps;

        if (vkCreateRenderPass(device, &rpci, nullptr, &upscaled_render_pass) != VK_SUCCESS) return false;
    }

    // 2. Swapchain Render Pass (Post-process + UI)
    {
        uint32_t fmt_count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &fmt_count, nullptr);
        std::vector<VkSurfaceFormatKHR> fmts(fmt_count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device, surface, &fmt_count, fmts.data());
        swapchain_format = fmts[0].format;
        for (const auto& f : fmts) {
            if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                swapchain_format = f.format;
                break;
            }
        }

        VkAttachmentDescription color_att{};
        color_att.format = swapchain_format;
        color_att.samples = VK_SAMPLE_COUNT_1_BIT;
        color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color_att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;

        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 1;
        rpci.pAttachments = &color_att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = 1;
        rpci.pDependencies = &dep;

        if (vkCreateRenderPass(device, &rpci, nullptr, &swapchain_render_pass) != VK_SUCCESS) return false;
    }

    VkSamplerCreateInfo sci{};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(device, &sci, nullptr, &scene_sampler) != VK_SUCCESS) return false;

    // 3. Shadow Render Pass (Depth-only 2048x2048)
    {
        VkAttachmentDescription depth_att{};
        depth_att.format = VK_FORMAT_D32_SFLOAT;
        depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
        depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depth_att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentReference depth_ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pDepthStencilAttachment = &depth_ref;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        deps[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpci.attachmentCount = 1;
        rpci.pAttachments = &depth_att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = 2;
        rpci.pDependencies = deps;
        if (vkCreateRenderPass(device, &rpci, nullptr, &shadow_render_pass) != VK_SUCCESS) return false;

        shadow_depth.width = SHADOW_MAP_SIZE;
        shadow_depth.height = SHADOW_MAP_SIZE;
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_D32_SFLOAT;
        ici.extent = {SHADOW_MAP_SIZE, SHADOW_MAP_SIZE, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device, &ici, nullptr, &shadow_depth.image) != VK_SUCCESS) return false;

        VkMemoryRequirements mr{};
        vkGetImageMemoryRequirements(device, shadow_depth.image, &mr);
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vkAllocateMemory(device, &mai, nullptr, &shadow_depth.memory);
        vkBindImageMemory(device, shadow_depth.image, shadow_depth.memory, 0);

        VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        ivci.image = shadow_depth.image;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = VK_FORMAT_D32_SFLOAT;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device, &ivci, nullptr, &shadow_depth.view) != VK_SUCCESS) return false;

        VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fbci.renderPass = shadow_render_pass;
        fbci.attachmentCount = 1;
        fbci.pAttachments = &shadow_depth.view;
        fbci.width = SHADOW_MAP_SIZE;
        fbci.height = SHADOW_MAP_SIZE;
        fbci.layers = 1;
        if (vkCreateFramebuffer(device, &fbci, nullptr, &shadow_framebuffer) != VK_SUCCESS) return false;

        VkSamplerCreateInfo ssci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        ssci.magFilter = VK_FILTER_LINEAR;
        ssci.minFilter = VK_FILTER_LINEAR;
        ssci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        ssci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        ssci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        ssci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        ssci.compareEnable = VK_TRUE;
        ssci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        if (vkCreateSampler(device, &ssci, nullptr, &shadow_sampler) != VK_SUCCESS) return false;
    }
    return true;
}

bool VkContext::create_swapchain_resources() {
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device, surface, &caps);

    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    w = std::max(w, 1);
    h = std::max(h, 1);

    if (caps.currentExtent.width != UINT32_MAX) {
        swapchain_extent = caps.currentExtent;
    } else {
        swapchain_extent.width = std::clamp(uint32_t(w), caps.minImageExtent.width, caps.maxImageExtent.width);
        swapchain_extent.height = std::clamp(uint32_t(h), caps.minImageExtent.height, caps.maxImageExtent.height);
    }

    uint32_t img_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) img_count = caps.maxImageCount;

    uint32_t pmode_count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &pmode_count, nullptr);
    std::vector<VkPresentModeKHR> pmodes(pmode_count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device, surface, &pmode_count, pmodes.data());

    VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_) {
        for (auto pm : pmodes) {
            if (pm == VK_PRESENT_MODE_MAILBOX_KHR) { present_mode = pm; break; }
            if (pm == VK_PRESENT_MODE_IMMEDIATE_KHR) present_mode = pm;
        }
    }

    VkSwapchainCreateInfoKHR sci{};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = surface;
    sci.minImageCount = img_count;
    sci.imageFormat = swapchain_format;
    sci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    sci.imageExtent = swapchain_extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    uint32_t qfams[] = {graphics_family, present_family};
    if (graphics_family != present_family) {
        sci.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        sci.queueFamilyIndexCount = 2;
        sci.pQueueFamilyIndices = qfams;
    } else {
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = present_mode;
    sci.clipped = VK_TRUE;

    if (dlss.create_swapchain(device, &sci, nullptr, &swapchain) != VK_SUCCESS) return false;

    uint32_t count = 0;
    dlss.get_swapchain_images(device, swapchain, &count, nullptr);
    swapchain_images.resize(count);
    dlss.get_swapchain_images(device, swapchain, &count, swapchain_images.data());

    swapchain_views.resize(count);
    swapchain_framebuffers.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = swapchain_images[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = swapchain_format;
        ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device, &ivci, nullptr, &swapchain_views[i]) != VK_SUCCESS) return false;

        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = swapchain_render_pass;
        fbci.attachmentCount = 1;
        fbci.pAttachments = &swapchain_views[i];
        fbci.width = swapchain_extent.width;
        fbci.height = swapchain_extent.height;
        fbci.layers = 1;
        if (vkCreateFramebuffer(device, &fbci, nullptr, &swapchain_framebuffers[i]) != VK_SUCCESS) return false;
    }

    // Create offscreen scene color & depth
    auto make_img = [&](VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImageAlloc& out) {
        out.width = swapchain_extent.width;
        out.height = swapchain_extent.height;
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = fmt;
        ici.extent = {out.width, out.height, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = usage;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device, &ici, nullptr, &out.image) != VK_SUCCESS) return false;

        VkMemoryRequirements mr{};
        vkGetImageMemoryRequirements(device, out.image, &mr);
        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = mr.size;
        mai.memoryTypeIndex = find_memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (vkAllocateMemory(device, &mai, nullptr, &out.memory) != VK_SUCCESS) return false;
        vkBindImageMemory(device, out.image, out.memory, 0);

        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = out.image;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = fmt;
        ivci.subresourceRange = {aspect, 0, 1, 0, 1};
        return vkCreateImageView(device, &ivci, nullptr, &out.view) == VK_SUCCESS;
    };

    if (!make_img(VK_FORMAT_R16G16B16A16_SFLOAT,
                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  VK_IMAGE_ASPECT_COLOR_BIT, scene_color)) return false;
    if (!make_img(VK_FORMAT_R16G16_SFLOAT,
                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  VK_IMAGE_ASPECT_COLOR_BIT, motion_vectors)) return false;
    if (!make_img(VK_FORMAT_D32_SFLOAT,
                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  VK_IMAGE_ASPECT_DEPTH_BIT, scene_depth)) return false;
    if (!make_img(VK_FORMAT_R16G16B16A16_SFLOAT,
                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  VK_IMAGE_ASPECT_COLOR_BIT, history_color)) return false;
    if (!make_img(VK_FORMAT_R16G16B16A16_SFLOAT,
                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  VK_IMAGE_ASPECT_COLOR_BIT, upscaled_color)) return false;
    if (!make_img(VK_FORMAT_R16G16B16A16_SFLOAT,
                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  VK_IMAGE_ASPECT_COLOR_BIT, fg_prev_color)) return false;
    if (!make_img(VK_FORMAT_R16G16B16A16_SFLOAT,
                  VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  VK_IMAGE_ASPECT_COLOR_BIT, fg_interp_color)) return false;

    transition_image_layout(history_color.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, 1);
    transition_image_layout(fg_prev_color.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, 1);
    transition_image_layout(upscaled_color.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
    {
        VkCommandBuffer cmd = begin_single_time_commands();
        VkClearColorValue zero_col{{0.0f, 0.0f, 0.0f, 1.0f}};
        VkImageSubresourceRange rng{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, history_color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero_col, 1, &rng);
        vkCmdClearColorImage(cmd, fg_prev_color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero_col, 1, &rng);
        end_single_time_commands(cmd);
    }
    transition_image_layout(history_color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
    transition_image_layout(fg_prev_color.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
    transition_image_layout(fg_interp_color.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);

    VkImageView atts[3] = {scene_color.view, motion_vectors.view, scene_depth.view};
    VkFramebufferCreateInfo fbci{};
    fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbci.renderPass = scene_render_pass;
    fbci.attachmentCount = 3;
    fbci.pAttachments = atts;
    fbci.width = swapchain_extent.width;
    fbci.height = swapchain_extent.height;
    fbci.layers = 1;
    if (vkCreateFramebuffer(device, &fbci, nullptr, &scene_framebuffer) != VK_SUCCESS) return false;

    VkFramebufferCreateInfo ufbci{};
    ufbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    ufbci.renderPass = upscaled_render_pass;
    ufbci.attachmentCount = 1;
    ufbci.pAttachments = &upscaled_color.view;
    ufbci.width = swapchain_extent.width;
    ufbci.height = swapchain_extent.height;
    ufbci.layers = 1;
    return vkCreateFramebuffer(device, &ufbci, nullptr, &upscaled_framebuffer) == VK_SUCCESS;
}

void VkContext::destroy_swapchain_resources() {
    if (upscaled_framebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(device, upscaled_framebuffer, nullptr);
        upscaled_framebuffer = VK_NULL_HANDLE;
    }
    if (scene_framebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(device, scene_framebuffer, nullptr);
        scene_framebuffer = VK_NULL_HANDLE;
    }
    auto destroy_img = [&](VkImageAlloc& img) {
        if (img.view != VK_NULL_HANDLE) vkDestroyImageView(device, img.view, nullptr);
        if (img.image != VK_NULL_HANDLE) vkDestroyImage(device, img.image, nullptr);
        if (img.memory != VK_NULL_HANDLE) vkFreeMemory(device, img.memory, nullptr);
        img = {};
    };
    destroy_img(scene_color);
    destroy_img(motion_vectors);
    destroy_img(scene_depth);
    destroy_img(history_color);
    destroy_img(upscaled_color);
    destroy_img(fg_prev_color);
    destroy_img(fg_interp_color);

    for (auto fb : swapchain_framebuffers) vkDestroyFramebuffer(device, fb, nullptr);
    for (auto iv : swapchain_views) vkDestroyImageView(device, iv, nullptr);
    swapchain_framebuffers.clear();
    swapchain_views.clear();
    if (swapchain != VK_NULL_HANDLE) {
        dlss.destroy_swapchain(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }
}

void VkContext::recreate_swapchain(bool vsync) {
    vsync_ = vsync;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    if (w == 0 || h == 0) return;
    dlss.wait_idle(device);
    destroy_swapchain_resources();
    create_swapchain_resources();
}

void VkContext::set_vsync(bool vsync) {
    if (vsync_ != vsync) recreate_swapchain(vsync);
}

bool VkContext::create_sync_objects() {
    image_available_sems.resize(MAX_FRAMES_IN_FLIGHT);
    render_finished_sems.resize(MAX_FRAMES_IN_FLIGHT);
    fg_image_available_sems.resize(MAX_FRAMES_IN_FLIGHT);
    fg_render_finished_sems.resize(MAX_FRAMES_IN_FLIGHT);
    in_flight_fences.resize(MAX_FRAMES_IN_FLIGHT);

    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
        if (vkCreateSemaphore(device, &sci, nullptr, &image_available_sems[i]) != VK_SUCCESS ||
            vkCreateSemaphore(device, &sci, nullptr, &render_finished_sems[i]) != VK_SUCCESS ||
            vkCreateSemaphore(device, &sci, nullptr, &fg_image_available_sems[i]) != VK_SUCCESS ||
            vkCreateSemaphore(device, &sci, nullptr, &fg_render_finished_sems[i]) != VK_SUCCESS ||
            vkCreateFence(device, &fci, nullptr, &in_flight_fences[i]) != VK_SUCCESS) {
            return false;
        }
    }
    return true;
}

uint32_t VkContext::find_memory_type(uint32_t type_filter, VkMemoryPropertyFlags props) const {
    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(physical_device, &mem_props);
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
        if ((type_filter & (1u << i)) && (mem_props.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return 0;
}

VkBufferAlloc VkContext::create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props) const {
    VkBufferAlloc out{};
    out.size = size;
    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &bci, nullptr, &out.buffer) != VK_SUCCESS) return {};

    VkMemoryRequirements mr{};
    vkGetBufferMemoryRequirements(device, out.buffer, &mr);
    const uint32_t mem_type = find_memory_type(mr.memoryTypeBits, props);
    const bool need_addr = (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0;
    const bool use_slab = ((props & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0) &&
                          ((props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0);
    constexpr VkDeviceSize SLAB_SIZE = 32ull * 1024ull * 1024ull;

    if (use_slab && mr.size <= SLAB_SIZE / 2) {
        const VkDeviceSize align = std::max<VkDeviceSize>(mr.alignment, need_addr ? 256 : 16);
        auto try_alloc_from = [&](size_t si) -> bool {
            MemSlab& slab = slabs_[si];
            if (slab.memory == VK_NULL_HANDLE || slab.mem_type != mem_type || slab.device_addr != need_addr) return false;
            for (size_t ri = 0; ri < slab.free_ranges.size(); ++ri) {
                auto r = slab.free_ranges[ri];
                const VkDeviceSize aligned_off = (r.offset + align - 1) & ~(align - 1);
                const VkDeviceSize pad = aligned_off - r.offset;
                if (r.size >= pad + mr.size) {
                    if (vkBindBufferMemory(device, out.buffer, slab.memory, aligned_off) != VK_SUCCESS) {
                        return false;
                    }
                    const VkDeviceSize end = aligned_off + mr.size;
                    const VkDeviceSize rem = (r.offset + r.size) - end;
                    slab.free_ranges.erase(slab.free_ranges.begin() + ptrdiff_t(ri));
                    if (pad > 0) slab.free_ranges.push_back({r.offset, pad});
                    if (rem > 0) slab.free_ranges.push_back({end, rem});
                    out.memory = slab.memory;
                    out.alloc_offset = aligned_off;
                    out.alloc_size = mr.size;
                    out.slab_index = int32_t(si);
                    return true;
                }
            }
            return false;
        };

        for (size_t si = 0; si < slabs_.size(); ++si) {
            if (try_alloc_from(si)) return out;
        }

        // Allocate a new 32 MB slab
        VkMemoryAllocateFlagsInfo flags_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        flags_info.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        if (need_addr) mai.pNext = &flags_info;
        mai.allocationSize = SLAB_SIZE;
        mai.memoryTypeIndex = mem_type;
        VkDeviceMemory slab_mem = VK_NULL_HANDLE;
        if (vkAllocateMemory(device, &mai, nullptr, &slab_mem) == VK_SUCCESS) {
            MemSlab slab;
            slab.memory = slab_mem;
            slab.size = SLAB_SIZE;
            slab.mem_type = mem_type;
            slab.device_addr = need_addr;
            slab.free_ranges.push_back({0, SLAB_SIZE});
            size_t slot = slabs_.size();
            for (size_t si = 0; si < slabs_.size(); ++si) {
                if (slabs_[si].memory == VK_NULL_HANDLE) {
                    slabs_[si] = std::move(slab);
                    slot = si;
                    break;
                }
            }
            if (slot == slabs_.size()) slabs_.push_back(std::move(slab));
            if (try_alloc_from(slot)) return out;
        }
    }

    VkMemoryAllocateFlagsInfo flags_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flags_info.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    if (need_addr) {
        mai.pNext = &flags_info;
    }
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = mem_type;
    if (vkAllocateMemory(device, &mai, nullptr, &out.memory) != VK_SUCCESS) {
        vkDestroyBuffer(device, out.buffer, nullptr);
        return {};
    }
    vkBindBufferMemory(device, out.buffer, out.memory, 0);
    return out;
}

VkDeviceAddress VkContext::get_buffer_device_address(VkBuffer buf) const {
    if (!pfnGetBufferDeviceAddressKHR || buf == VK_NULL_HANDLE) return 0;
    VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    info.buffer = buf;
    return pfnGetBufferDeviceAddressKHR(device, &info);
}

void VkContext::destroy_buffer(VkBufferAlloc& buf) const {
    if (buf.buffer != VK_NULL_HANDLE) vkDestroyBuffer(device, buf.buffer, nullptr);
    if (buf.slab_index >= 0 && size_t(buf.slab_index) < slabs_.size()) {
        auto& slab = slabs_[size_t(buf.slab_index)];
        auto& ranges = slab.free_ranges;
        ranges.push_back({buf.alloc_offset, buf.alloc_size});
        if (ranges.size() > 1) {
            std::sort(ranges.begin(), ranges.end(),
                      [](const MemSlab::Range& a, const MemSlab::Range& b) { return a.offset < b.offset; });
            size_t write = 0;
            for (size_t i = 1; i < ranges.size(); ++i) {
                if (ranges[write].offset + ranges[write].size == ranges[i].offset) {
                    ranges[write].size += ranges[i].size;
                } else {
                    ranges[++write] = ranges[i];
                }
            }
            ranges.resize(write + 1);
        }
        // Release completely empty slabs back to the driver (keep at most 1 warm slab per type)
        if (ranges.size() == 1 && ranges[0].offset == 0 && ranges[0].size == slab.size && slab.memory != VK_NULL_HANDLE) {
            int same_type_empty = 0;
            for (const auto& s : slabs_) {
                if (s.memory != VK_NULL_HANDLE && s.mem_type == slab.mem_type && s.device_addr == slab.device_addr &&
                    s.free_ranges.size() == 1 && s.free_ranges[0].size == s.size) {
                    ++same_type_empty;
                }
            }
            if (same_type_empty > 1) {
                vkFreeMemory(device, slab.memory, nullptr);
                slab.memory = VK_NULL_HANDLE;
                slab.free_ranges.clear();
            }
        }
    } else if (buf.memory != VK_NULL_HANDLE) {
        vkFreeMemory(device, buf.memory, nullptr);
    }
    buf = {};
}

VkCommandBuffer VkContext::begin_single_time_commands() const {
    VkCommandBufferAllocateInfo cbai{};
    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandPool = command_pool;
    cbai.commandBufferCount = 1;

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device, &cbai, &cmd);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

void VkContext::end_single_time_commands(VkCommandBuffer cmd) const {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkQueueSubmit(graphics_queue, 1, &si, VK_NULL_HANDLE);
    vkQueueWaitIdle(graphics_queue);
    vkFreeCommandBuffers(device, command_pool, 1, &cmd);
}

void VkContext::copy_buffer(VkBuffer src, VkBuffer dst, VkDeviceSize size) const {
    VkCommandBuffer cmd = begin_single_time_commands();
    VkBufferCopy region{0, 0, size};
    vkCmdCopyBuffer(cmd, src, dst, 1, &region);
    end_single_time_commands(cmd);
}

void VkContext::transition_image_layout(VkImage image, VkImageLayout old_layout, VkImageLayout new_layout,
                                        uint32_t mip_levels, uint32_t layer_count, VkImageAspectFlags aspect) const {
    VkCommandBuffer cmd = begin_single_time_commands();
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, 0, mip_levels, 0, layer_count};

    VkPipelineStageFlags src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;

    if (old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        src_stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && new_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dst_stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    }

    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    end_single_time_commands(cmd);
}

VkShaderModule VkContext::create_shader_module(const std::vector<char>& code) const {
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = code.size();
    ci.pCode = reinterpret_cast<const uint32_t*>(code.data());
    VkShaderModule mod = VK_NULL_HANDLE;
    vkCreateShaderModule(device, &ci, nullptr, &mod);
    return mod;
}

} // namespace vox
