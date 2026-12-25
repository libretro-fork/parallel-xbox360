/*
 * Xenia Edge - Xbox 360 Emulator Libretro Core
 * Copyright (C) 2024 Xenia Edge Contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif

#include "libretro/core_draw_stats.h"
#include "libretro/core_graphics_api.h"
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <filesystem>
#include <algorithm>
#include <retro_atomic.h>
#include <rthreads/retro_eventcount.h>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "libretro.h"
#include "core_events.h"
#include "core_audio_cadence.h"
#include "core_audio_samples.h"
#include "core_audio_queue.h"
#include <streams/file_stream.h>
#include "libretro/core_vfs.h"
#include "core_audio_callbacks.h"
#include "libretro_vulkan.h"
#include "core_upscaler.h"
#ifdef _WIN32
#include "libretro_d3d12.h"
#include "core_d3d12_video.h"
#include "xenia/ui/d3d12/d3d12_struct_return.h"
#endif
#include "libretro_core_options.h"

// Xenia headers
#include "xenia/xbox.h"
#include "xenia/emulator.h"
#include "xenia/base/threading_timer_queue.h"
#include "xenia/memory.h"
#include "xenia/base/clock.h"
#include "xenia/base/filesystem.h"
#include "libretro/core_utf8.h"
#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#ifdef _WIN32
#include "xenia/base/main_win.h"
#endif
#include "xenia/apu/apu_flags.h"
#include "xenia/gpu/gpu_flags.h"
#include "xenia/gpu/graphics_system.h"

// CVars declared in .cc files - DECLARE for direct assignment.
DECLARE_bool(use_50Hz_mode);
#ifdef _WIN32
DECLARE_path(d3d12_runtime_path);
#endif
DECLARE_bool(apply_title_update);
DECLARE_string(xma_decoder);
DECLARE_int32(log_level);

// New cvars for expanded core options
DECLARE_int32(draw_resolution_scale_x);
DECLARE_int32(draw_resolution_scale_y);
DECLARE_bool(readback_resolve);
DECLARE_bool(store_shaders);
DECLARE_bool(half_pixel_offset);
DECLARE_bool(gpu_allow_invalid_fetch_constants);
DECLARE_uint32(internal_display_resolution);
DECLARE_bool(widescreen);
DECLARE_int32(video_standard);
DECLARE_uint32(kernel_display_gamma_type);
DECLARE_bool(use_dedicated_xma_thread);
DECLARE_bool(enable_xmp);
DECLARE_int32(xmp_default_volume);
DECLARE_bool(apply_patches);
DECLARE_int32(license_mask);
DECLARE_int32(user_language);
DECLARE_int32(user_country);
DECLARE_bool(protect_zero);
DECLARE_bool(clear_memory_page_state);
DECLARE_string(occlusion_query);
DECLARE_bool(occlusion_query_full_counters);
DECLARE_int32(occlusion_query_fake_lower_threshold);
DECLARE_int32(occlusion_query_fake_upper_threshold);
DECLARE_string(render_target_path);
DECLARE_bool(depth_bias_shader_offset);
DECLARE_uint32(draw_resolution_scale_threshold);
DECLARE_bool(gpu_allow_invalid_upload_range);
DECLARE_bool(gamma_render_target_as_unorm16);
DECLARE_bool(force_depth_clamp);
DECLARE_bool(ignore_offset_for_ranged_allocations);
DECLARE_bool(break_on_unimplemented_instructions);
DECLARE_bool(scribble_heap);
DECLARE_int32(scribble_heap_value);
DECLARE_bool(disable_context_promotion);
#ifdef _WIN32
#include "xenia/gpu/d3d12/d3d12_graphics_system.h"
#endif
#include "xenia/gpu/vulkan/vulkan_graphics_system.h"
#include "xenia/ui/presenter.h"
#include "libretro_vk_presenter.h"
#ifdef _WIN32
#include "libretro_d3d12_presenter.h"
#endif
#include "xenia/vfs/virtual_file_system.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/xthread.h"
#include "xenia/kernel/xam/xam_ui.h"
#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/xam/profile_manager.h"
#include "xenia/kernel/xam/xam_state.h"
#include "libretro_audio_driver.h"
#include "libretro_hid.h"
#include "libretro_gamedb.h"
#include "libretro_disc.h"

// The Vulkan functions this file calls on RetroArch's device, from RetroArch's
// own loader through the HW render interface: the core links no Vulkan loader
// (Windows has none to link), and Xenia's own device has its own functions.
static struct {
    PFN_vkAllocateCommandBuffers p_vkAllocateCommandBuffers = nullptr;
    PFN_vkAllocateMemory p_vkAllocateMemory = nullptr;
    PFN_vkBeginCommandBuffer p_vkBeginCommandBuffer = nullptr;
    PFN_vkBindBufferMemory p_vkBindBufferMemory = nullptr;
    PFN_vkBindImageMemory p_vkBindImageMemory = nullptr;
    PFN_vkCmdCopyBufferToImage p_vkCmdCopyBufferToImage = nullptr;
    PFN_vkCmdPipelineBarrier p_vkCmdPipelineBarrier = nullptr;
    PFN_vkCreateBuffer p_vkCreateBuffer = nullptr;
    PFN_vkCreateCommandPool p_vkCreateCommandPool = nullptr;
    PFN_vkCreateImage p_vkCreateImage = nullptr;
    PFN_vkCreateImageView p_vkCreateImageView = nullptr;
    PFN_vkDestroyBuffer p_vkDestroyBuffer = nullptr;
    PFN_vkDestroyCommandPool p_vkDestroyCommandPool = nullptr;
    PFN_vkDestroyImage p_vkDestroyImage = nullptr;
    PFN_vkDestroyImageView p_vkDestroyImageView = nullptr;
    PFN_vkDeviceWaitIdle p_vkDeviceWaitIdle = nullptr;
    PFN_vkEndCommandBuffer p_vkEndCommandBuffer = nullptr;
    PFN_vkFreeMemory p_vkFreeMemory = nullptr;
    PFN_vkGetBufferMemoryRequirements p_vkGetBufferMemoryRequirements = nullptr;
    PFN_vkGetImageMemoryRequirements p_vkGetImageMemoryRequirements = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties p_vkGetPhysicalDeviceMemoryProperties = nullptr;
    PFN_vkMapMemory p_vkMapMemory = nullptr;
    PFN_vkQueueSubmit p_vkQueueSubmit = nullptr;
    PFN_vkResetCommandBuffer p_vkResetCommandBuffer = nullptr;
    PFN_vkUnmapMemory p_vkUnmapMemory = nullptr;
} lr_vk;
#define vkAllocateCommandBuffers lr_vk.p_vkAllocateCommandBuffers
#define vkAllocateMemory lr_vk.p_vkAllocateMemory
#define vkBeginCommandBuffer lr_vk.p_vkBeginCommandBuffer
#define vkBindBufferMemory lr_vk.p_vkBindBufferMemory
#define vkBindImageMemory lr_vk.p_vkBindImageMemory
#define vkCmdCopyBufferToImage lr_vk.p_vkCmdCopyBufferToImage
#define vkCmdPipelineBarrier lr_vk.p_vkCmdPipelineBarrier
#define vkCreateBuffer lr_vk.p_vkCreateBuffer
#define vkCreateCommandPool lr_vk.p_vkCreateCommandPool
#define vkCreateImage lr_vk.p_vkCreateImage
#define vkCreateImageView lr_vk.p_vkCreateImageView
#define vkDestroyBuffer lr_vk.p_vkDestroyBuffer
#define vkDestroyCommandPool lr_vk.p_vkDestroyCommandPool
#define vkDestroyImage lr_vk.p_vkDestroyImage
#define vkDestroyImageView lr_vk.p_vkDestroyImageView
#define vkDeviceWaitIdle lr_vk.p_vkDeviceWaitIdle
#define vkEndCommandBuffer lr_vk.p_vkEndCommandBuffer
#define vkFreeMemory lr_vk.p_vkFreeMemory
#define vkGetBufferMemoryRequirements lr_vk.p_vkGetBufferMemoryRequirements
#define vkGetImageMemoryRequirements lr_vk.p_vkGetImageMemoryRequirements
#define vkGetPhysicalDeviceMemoryProperties lr_vk.p_vkGetPhysicalDeviceMemoryProperties
#define vkMapMemory lr_vk.p_vkMapMemory
#define vkQueueSubmit lr_vk.p_vkQueueSubmit
#define vkResetCommandBuffer lr_vk.p_vkResetCommandBuffer
#define vkUnmapMemory lr_vk.p_vkUnmapMemory

// CVars from xenia_main.cc - libretro core replaces main entry point. apu and
// gpu are the emulator's own now (emulator.cc); the core sets gpu itself.
DECLARE_string(apu);
DECLARE_string(gpu);
DEFINE_string(hid, "nop", "Input system.", "HID");

DEFINE_path(storage_root, "", "Root path for persistent internal data storage.",
            "Storage");
DEFINE_path(content_root, "", "Root path for guest content storage.",
            "Storage");
DEFINE_path(cache_root, "", "Root path for cache files.", "Storage");

DECLARE_bool(mount_scratch);
DECLARE_bool(mount_cache);


DEFINE_transient_bool(portable, false, "Portable mode.", "General");
DEFINE_bool(discord, false, "Enable Discord rich presence", "General");

/* ================================================================== */
/*  Core state                                                         */
/* ================================================================== */
struct xenia_core_state {
    retro_video_refresh_t      video_cb;
    retro_audio_sample_t       audio_cb;
    retro_audio_sample_batch_t audio_batch_cb;
    retro_input_poll_t         input_poll_cb;
    retro_input_state_t        input_state_cb;
    retro_environment_t        environ_cb;

    /* 48 kHz / 50 Hz is the largest supported per-run batch (960 frames).
     * Storage is reused directly by the mixer and frontend format conversion. */
    int16_t audio_buffer[6 * 1024];
    float audio_float_buffer[6 * 1024];
    double   audio_sample_rate;

    char game_path[4096];
    char system_dir[4096];
    char save_dir[4096];

    char graphics_backend[32];
    int vblanks_per_run;
    bool fps120;
    // What RetroArch is told the core runs at (retro_get_system_av_info)
    double output_fps;
    bool audio_enabled;
    bool pal_mode;
    // The running game's title ID, read from its file before it launches
    // (0 when not known): the unlock list and the patches are matched by it
    uint32_t title_id;

    retro_log_printf_t log_cb;
};

static struct xenia_core_state core_state;
static std::unique_ptr<xe::Emulator> xenia_emulator;
static bool s_logging_initialized = false;
// Frontend-owned for the loaded content, including subsystem rebuilds.
static xe_audio_registry *s_audio_registry = nullptr;

// RetroArch's multi-channel output, for 5.1 (NNshi). Once the frontend gives
// it, all of the game's audio goes through it.
static retro_audio_sample_float_callback s_audio_float = {};
static retro_audio_sample_multi_callback s_audio_multi = {};
static unsigned s_audio_channels = 2;
static xe_audio_cadence s_audio_cadence = {0.0};
static xe::hid::libretro_hid::LibretroInputDriver *lr_input_driver = nullptr;
static xe::gpu::GraphicsSystem *lr_graphics = nullptr;
static bool game_loaded = false;

// Software frame capture buffer (fallback path)
static xe::ui::RawImage captured_frame;

/* ================================================================== */
/*  Vulkan HW render state                                             */
/* ================================================================== */
#define VK_MAX_SYNC 8

// Frontend resources (frontend VkDevice from retro_hw_render_interface_vulkan)
struct VulkanFrameResources {
    VkImage image;
    VkDeviceMemory image_memory;
    VkImageView image_view;
    VkBuffer staging_buffer;
    VkDeviceMemory staging_memory;
    void *staging_mapped;
    VkCommandPool cmd_pool;
    VkCommandBuffer cmd;
    uint32_t width;
    uint32_t height;
    // The frame's motion vectors and depth for the frontend's temporal
    // upscaler, made when a frame first has them
    VkImage upscaler_images[2];
    VkDeviceMemory upscaler_memory[2];
    VkImageView upscaler_views[2];
    uint32_t upscaler_width;
    uint32_t upscaler_height;
};
static const VkFormat kUpscalerFormats[2] = {VK_FORMAT_R16G16_SFLOAT,
                                             VK_FORMAT_R32_SFLOAT};

static const struct retro_hw_render_interface_vulkan *vk_hw = nullptr;
static struct retro_hw_render_callback hw_render_cb;

// The frontend's temporal upscaler (core_upscaler.h), on the device shared
// with it: bound at context_reset, gone at context_destroy
#define XE_UPSCALER_MAX_FACTOR 4
static const struct retro_hw_render_upscaler_interface *s_upscaler = nullptr;
// Valid until retro_video_refresh_t returns
static struct retro_hw_upscaler_inputs s_upscaler_inputs;
// The draw resolution scale chosen for it when the game was started, 0 when
// the Resolution Scale option decides
static unsigned s_upscaler_factor = 0;
// The start of the game, held back until the upscaler has said what it asks for
static xe_upscaler_hold s_upscaler_hold = {};
// The last picture handed over with inputs, and the retro_runs since
static xe_upscaler_shown s_upscaler_shown = {};
static unsigned s_upscaler_runs = 0;
// What the log was last told of a request the frames do not fit
static unsigned s_upscaler_said_width = 0;
static bool s_upscaler_said_inputs = false;
static VulkanFrameResources vk_frames[VK_MAX_SYNC] = {};
static struct retro_vulkan_image vk_current_image = {};
static bool vulkan_hw_render_active = false;

// The emulator starts once RetroArch has its Vulkan context: with the device
// negotiated (libretro_vk_create_shared_device), Xenia renders on the device
// RetroArch makes in its context setup, which comes after retro_load_game.
static bool s_launch_on_context_reset = false;
// Defined among the libretro API functions, inside their extern "C"
extern "C" {
static void launch_game(void);
}
static void xenia_stop_emulator(void);
static int64_t steady_ms(void);
static void xenia_log_impl(enum retro_log_level level, const char *fmt, ...);
/* Skip debug messages and their arguments before entering varargs code. */
#define xenia_log(level, ...) do { \
    if ((level) >= RETRO_LOG_INFO && core_state.log_cb) \
        xenia_log_impl((level), __VA_ARGS__); \
} while (0)

/* xe::FatalError in the core: the user is told, the title is stopped by the
 * next retro_run and the frontend goes on running. A thread that cannot go
 * back to its caller is left where it is, as at title termination, for
 * xenia_stop_emulator to stop and join. */
static void xenia_fatal_error(const char *text, size_t size, int park) {
    char line[512];
    const size_t length = size < sizeof(line) - 1 ? size : sizeof(line) - 1;
    memcpy(line, text, length);
    line[length] = '\0';
    xe_libretro_notice_post("Xenia stopped", line);
    xe_libretro_request_title_stop();
    if (park && xe::kernel::XThread::IsInThread()) {
        if (xe::kernel::XThread *thread = xe::kernel::XThread::GetCurrentThread())
            thread->Suspend(nullptr);
    }
}

static const VkApplicationInfo *xenia_vk_application_info(void) {
    static const VkApplicationInfo info = {
        VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "Xenia Edge", 0,
        "Xenia Edge", 0, VK_MAKE_API_VERSION(0, 1, 3, 0)};
    return &info;
}

static bool xenia_vk_create_device(
    struct retro_vulkan_context *context, VkInstance instance,
    VkPhysicalDevice gpu, VkSurfaceKHR surface,
    PFN_vkGetInstanceProcAddr get_instance_proc_addr,
    const char **required_device_extensions,
    unsigned num_required_device_extensions,
    const char **required_device_layers, unsigned num_required_device_layers,
    const VkPhysicalDeviceFeatures *required_features) {
    VkPhysicalDevice made_gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    if (!libretro_vk_create_shared_device(
            instance, gpu, surface, get_instance_proc_addr,
            required_device_extensions, num_required_device_extensions,
            required_features, made_gpu, device, queue, family)) {
        xenia_log(RETRO_LOG_WARN,
                  "Vulkan: no device shared with RetroArch, frames go through host memory\n");
        return false;
    }
    context->gpu = made_gpu;
    context->device = device;
    context->queue = queue;
    context->queue_family_index = family;
    context->presentation_queue = queue;
    context->presentation_queue_family_index = family;
    return true;
}

static bool xenia_vk_create_device2(
    struct retro_vulkan_context *context, VkInstance instance,
    VkPhysicalDevice gpu, VkSurfaceKHR surface,
    PFN_vkGetInstanceProcAddr get_instance_proc_addr,
    retro_vulkan_create_device_wrapper_t create_device_wrapper, void *opaque) {
    VkPhysicalDevice made_gpu = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    if (!create_device_wrapper || !libretro_vk_create_shared_device(
            instance, gpu, surface, get_instance_proc_addr, NULL, 0, NULL,
            made_gpu, device, queue, family, create_device_wrapper, opaque))
        return false;
    context->gpu = made_gpu;
    context->device = device;
    context->queue = queue;
    context->queue_family_index = family;
    context->presentation_queue = queue;
    context->presentation_queue_family_index = family;
    xenia_log(RETRO_LOG_INFO, "Vulkan: negotiated device through frontend v2 wrapper\n");
    return true;
}

static void xenia_vk_negotiate_context(void) {
    struct retro_hw_render_context_negotiation_interface probe;
    const struct retro_hw_render_context_negotiation_interface_vulkan *selected;
    static const struct retro_hw_render_context_negotiation_interface_vulkan legacy = {
        RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN, 1,
        xenia_vk_application_info, xenia_vk_create_device, NULL, NULL, NULL
    };
    static const struct retro_hw_render_context_negotiation_interface_vulkan modern = {
        RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN, 2,
        xenia_vk_application_info, xenia_vk_create_device, NULL, NULL,
        xenia_vk_create_device2
    };
    probe.interface_type = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN;
    probe.interface_version = 0;
    selected = &legacy;
    if (core_state.environ_cb(
            RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT,
            &probe) && probe.interface_version >= 2)
        selected = &modern;
    if (!core_state.environ_cb(
            RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE,
            (void *)selected) && selected == &modern)
        core_state.environ_cb(
            RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE,
            (void *)&legacy);
}

#ifdef _WIN32
/* Frontend frame ownership and v1/v2 handoff live in the C89 driver. */
static xe_d3d12_video d3d12_video = {};
// Frames in textures the frontend's device opens, for its temporal upscaler
static xe_d3d12_share d3d12_share = {};
static bool d3d12_share_said = false;
#endif
static bool d3d12_hw_render_active = false;

/* ================================================================== */
/*  Logging                                                            */
/* ================================================================== */
static void xenia_log_impl(enum retro_log_level level, const char *fmt, ...) {
    if (!core_state.log_cb || level < RETRO_LOG_INFO) return;
    va_list va;
    va_start(va, fmt);
    char buf[4096];
    vsnprintf(buf, sizeof(buf), fmt, va);
    va_end(va);
    core_state.log_cb(level, "[Xenia] %s", buf);
}

// One complete borrowed message per callback. No shared line assembly.
static void xenia_log_message(int level, const char *buf, size_t size, void *) {
    if (!core_state.log_cb) return;
    enum retro_log_level severity = level == int(xe::LogLevel::Error) ?
        RETRO_LOG_ERROR : level == int(xe::LogLevel::Warning) ? RETRO_LOG_WARN : RETRO_LOG_INFO;
    while (size) {
        int count = (int)std::min(size, size_t(4096));
        core_state.log_cb(severity, "[Xenia] %.*s%s", count, buf,
            size <= 4096 && buf[count - 1] != '\n' ? "\n" : "");
        buf += count;
        size -= count;
    }
}

/* ================================================================== */
/*  Vulkan HW render helpers                                           */
/* ================================================================== */
static uint32_t vk_find_memory_type(VkPhysicalDevice gpu,
                                     uint32_t type_bits,
                                     VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(gpu, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    }
    return UINT32_MAX;
}

/* ------------------------------------------------------------------ */
/*  Frontend-side Vulkan frame resources                               */
/* ------------------------------------------------------------------ */
static void vk_destroy_upscaler_images(VulkanFrameResources &f) {
    if (!vk_hw) return;
    VkDevice dev = vk_hw->device;
    for (int i = 0; i < 2; i++) {
        if (f.upscaler_views[i])  { vkDestroyImageView(dev, f.upscaler_views[i], nullptr); f.upscaler_views[i] = VK_NULL_HANDLE; }
        if (f.upscaler_images[i]) { vkDestroyImage(dev, f.upscaler_images[i], nullptr);    f.upscaler_images[i] = VK_NULL_HANDLE; }
        if (f.upscaler_memory[i]) { vkFreeMemory(dev, f.upscaler_memory[i], nullptr);      f.upscaler_memory[i] = VK_NULL_HANDLE; }
    }
    f.upscaler_width = f.upscaler_height = 0;
}

static void vk_destroy_frame(VulkanFrameResources &f) {
    if (!vk_hw) return;
    VkDevice dev = vk_hw->device;
    vk_destroy_upscaler_images(f);
    if (f.image_view)      { vkDestroyImageView(dev, f.image_view, nullptr);   f.image_view = VK_NULL_HANDLE; }
    if (f.image)           { vkDestroyImage(dev, f.image, nullptr);            f.image = VK_NULL_HANDLE; }
    if (f.image_memory)    { vkFreeMemory(dev, f.image_memory, nullptr);       f.image_memory = VK_NULL_HANDLE; }
    if (f.staging_mapped && f.staging_memory) {
        vkUnmapMemory(dev, f.staging_memory);
        f.staging_mapped = nullptr;
    }
    if (f.staging_buffer)  { vkDestroyBuffer(dev, f.staging_buffer, nullptr);  f.staging_buffer = VK_NULL_HANDLE; }
    if (f.staging_memory)  { vkFreeMemory(dev, f.staging_memory, nullptr);     f.staging_memory = VK_NULL_HANDLE; }
    if (f.cmd_pool)        { vkDestroyCommandPool(dev, f.cmd_pool, nullptr);   f.cmd_pool = VK_NULL_HANDLE; }
    f.cmd = VK_NULL_HANDLE;
    f.width = f.height = 0;
}

static bool vk_create_frame(VulkanFrameResources &f,
                             uint32_t w, uint32_t h) {
    VkDevice dev = vk_hw->device;
    VkResult res;

    // Command pool
    VkCommandPoolCreateInfo pool_info = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = vk_hw->queue_index;
    res = vkCreateCommandPool(dev, &pool_info, nullptr, &f.cmd_pool);
    if (res != VK_SUCCESS) return false;

    VkCommandBufferAllocateInfo alloc_info = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc_info.commandPool = f.cmd_pool;
    alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc_info.commandBufferCount = 1;
    res = vkAllocateCommandBuffers(dev, &alloc_info, &f.cmd);
    if (res != VK_SUCCESS) return false;

    // Image: TILING_OPTIMAL, SAMPLED|TRANSFER_DST|TRANSFER_SRC, MUTABLE_FORMAT
    VkImageCreateInfo img_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    img_info.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    img_info.imageType = VK_IMAGE_TYPE_2D;
    img_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_info.extent = {w, h, 1};
    img_info.mipLevels = 1;
    img_info.arrayLayers = 1;
    img_info.samples = VK_SAMPLE_COUNT_1_BIT;
    img_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    img_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    img_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    res = vkCreateImage(dev, &img_info, nullptr, &f.image);
    if (res != VK_SUCCESS) return false;

    VkMemoryRequirements img_reqs;
    vkGetImageMemoryRequirements(dev, f.image, &img_reqs);
    VkMemoryAllocateInfo img_alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    img_alloc.allocationSize = img_reqs.size;
    img_alloc.memoryTypeIndex = vk_find_memory_type(
        vk_hw->gpu, img_reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (img_alloc.memoryTypeIndex == UINT32_MAX) return false;
    res = vkAllocateMemory(dev, &img_alloc, nullptr, &f.image_memory);
    if (res != VK_SUCCESS) return false;
    vkBindImageMemory(dev, f.image, f.image_memory, 0);

    // Image view
    VkImageViewCreateInfo view_info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view_info.image = f.image;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_info.components = {VK_COMPONENT_SWIZZLE_IDENTITY,
                            VK_COMPONENT_SWIZZLE_IDENTITY,
                            VK_COMPONENT_SWIZZLE_IDENTITY,
                            VK_COMPONENT_SWIZZLE_IDENTITY};
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.levelCount = 1;
    view_info.subresourceRange.layerCount = 1;
    res = vkCreateImageView(dev, &view_info, nullptr, &f.image_view);
    if (res != VK_SUCCESS) return false;

    // Staging buffer: host-visible, persistently mapped
    VkDeviceSize buf_size = (VkDeviceSize)w * h * 4;
    VkBufferCreateInfo buf_info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buf_info.size = buf_size;
    buf_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    res = vkCreateBuffer(dev, &buf_info, nullptr, &f.staging_buffer);
    if (res != VK_SUCCESS) return false;

    VkMemoryRequirements buf_reqs;
    vkGetBufferMemoryRequirements(dev, f.staging_buffer, &buf_reqs);
    VkMemoryAllocateInfo buf_alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    buf_alloc.allocationSize = buf_reqs.size;
    buf_alloc.memoryTypeIndex = vk_find_memory_type(
        vk_hw->gpu, buf_reqs.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (buf_alloc.memoryTypeIndex == UINT32_MAX) return false;
    res = vkAllocateMemory(dev, &buf_alloc, nullptr, &f.staging_memory);
    if (res != VK_SUCCESS) return false;
    vkBindBufferMemory(dev, f.staging_buffer, f.staging_memory, 0);
    vkMapMemory(dev, f.staging_memory, 0, VK_WHOLE_SIZE, 0, &f.staging_mapped);

    f.width = w;
    f.height = h;
    return true;
}

// The images a frame's motion vectors and depth are copied into
// (libretro_vk_blit_guest_output), the size of its picture
static bool vk_upscaler_images_for(void *data, uint32_t w, uint32_t h,
                                   VkImage *motion, VkImage *depth) {
    VulkanFrameResources &f = *static_cast<VulkanFrameResources *>(data);
    VkDevice dev = vk_hw->device;
    if (f.upscaler_width != w || f.upscaler_height != h) {
        vk_destroy_upscaler_images(f);
        for (int i = 0; i < 2; i++) {
            VkImageCreateInfo img_info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            img_info.imageType = VK_IMAGE_TYPE_2D;
            img_info.format = kUpscalerFormats[i];
            img_info.extent = {w, h, 1};
            img_info.mipLevels = 1;
            img_info.arrayLayers = 1;
            img_info.samples = VK_SAMPLE_COUNT_1_BIT;
            img_info.tiling = VK_IMAGE_TILING_OPTIMAL;
            img_info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            img_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            img_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (vkCreateImage(dev, &img_info, nullptr, &f.upscaler_images[i]) != VK_SUCCESS) {
                f.upscaler_images[i] = VK_NULL_HANDLE;
                vk_destroy_upscaler_images(f);
                return false;
            }
            VkMemoryRequirements reqs;
            vkGetImageMemoryRequirements(dev, f.upscaler_images[i], &reqs);
            VkMemoryAllocateInfo alloc = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            alloc.allocationSize = reqs.size;
            alloc.memoryTypeIndex = vk_find_memory_type(
                vk_hw->gpu, reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (alloc.memoryTypeIndex == UINT32_MAX ||
                vkAllocateMemory(dev, &alloc, nullptr, &f.upscaler_memory[i]) != VK_SUCCESS) {
                f.upscaler_memory[i] = VK_NULL_HANDLE;
                vk_destroy_upscaler_images(f);
                return false;
            }
            vkBindImageMemory(dev, f.upscaler_images[i], f.upscaler_memory[i], 0);
            VkImageViewCreateInfo view_info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view_info.image = f.upscaler_images[i];
            view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view_info.format = kUpscalerFormats[i];
            view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            view_info.subresourceRange.levelCount = 1;
            view_info.subresourceRange.layerCount = 1;
            if (vkCreateImageView(dev, &view_info, nullptr, &f.upscaler_views[i]) != VK_SUCCESS) {
                f.upscaler_views[i] = VK_NULL_HANDLE;
                vk_destroy_upscaler_images(f);
                return false;
            }
        }
        f.upscaler_width = w;
        f.upscaler_height = h;
    }
    *motion = f.upscaler_images[0];
    *depth = f.upscaler_images[1];
    return true;
}

static void vk_destroy_all_frames(void) {
    for (int i = 0; i < VK_MAX_SYNC; i++)
        vk_destroy_frame(vk_frames[i]);
}

// Whether the Resolution Scale option is shown: not while the upscaler's
// request chose the scale
static void upscaler_show_options(void) {
    struct retro_core_option_display display = {
        XENIA_OPT_DRAW_RESOLUTION_SCALE, s_upscaler_factor == 0};
    core_state.environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
}

// The context goes: its upscaler with it. The scale chosen for a game that
// runs on (D3D12, on Xenia's own queue) stands
static void upscaler_detach(void) {
    s_upscaler = nullptr;
    s_upscaler_shown.known = 0;
    xe_upscaler_control_store(0, 0);
    xe_upscaler_lod_bias_store(0);
}

static void upscaler_unbind(void) {
    upscaler_detach();
    if (s_upscaler_factor) {
        s_upscaler_factor = 0;
        upscaler_show_options();
    }
}

// Whether the picture reaches the frontend in a way its depth and motion can
// go along: on the Vulkan device shared with it, or in textures its D3D12
// device opens
static bool upscaler_context(void) {
#ifdef _WIN32
    if (d3d12_hw_render_active)
        return true;
#endif
    return libretro_vk_shared_device_active();
}

// At context_reset, before the game starts on the context: the frontend's
// upscaler, where it has one for the context, and the draw
// resolution scale whose frames suit what it asks for now. The scale stands
// until the game is started again (a new context starts it again).
static void upscaler_bind(void) {
    const struct retro_hw_render_upscaler_interface *iface = nullptr;
    s_upscaler_hold = {};
    if (s_launch_on_context_reset)
        upscaler_unbind();
    else
        upscaler_detach();
    // The depth the upscaler is given is a host render target's: with the
    // Accuracy path there is none, and the game is left as its options say
    if (cvars::render_target_path == "accuracy") {
        if (s_launch_on_context_reset)
            xenia_log(RETRO_LOG_INFO, "upscaler: not served with the Accuracy render target path\n");
        return;
    }
    if (!upscaler_context() ||
        !core_state.environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_UPSCALER_INTERFACE, (void *)&iface) ||
        !iface || iface->interface_version != RETRO_HW_RENDER_UPSCALER_INTERFACE_VERSION ||
        !iface->get_request || !iface->set_inputs)
        return;
    s_upscaler = iface;
    s_upscaler_said_width = 0;
    s_upscaler_said_inputs = false;
}

// The draw resolution scale for what the upscaler asks for, before the game is
// started. False when it has not answered: RetroArch loads DLSS on a thread,
// from the first frame it shows on
static bool upscaler_choose_scale(void) {
    struct retro_hw_upscaler_request request;
    memset(&request, 0, sizeof(request));
    if (!s_upscaler->get_request(s_upscaler->handle, &request))
        return false;
    const auto native = xe::gpu::GraphicsSystem::GetInternalDisplayResolution();
    xe_upscaler_range range;
    range.want_width = request.render_width;
    range.min_width = request.min_render_width;
    range.min_height = request.min_render_height;
    range.max_width = request.max_render_width;
    range.max_height = request.max_render_height;
    s_upscaler_factor = xe_upscaler_factor(&range, native.first, native.second,
                                           XE_UPSCALER_MAX_FACTOR);
    if (s_upscaler_factor) {
        cvars::draw_resolution_scale_x = int32_t(s_upscaler_factor);
        cvars::draw_resolution_scale_y = int32_t(s_upscaler_factor);
        upscaler_show_options();
    }
    xenia_log(RETRO_LOG_INFO,
              "upscaler: asks for %ux%u (takes %ux%u to %ux%u) for %ux%u; %ux%u drawn at %ux\n",
              request.render_width, request.render_height,
              request.min_render_width, request.min_render_height,
              request.max_render_width, request.max_render_height,
              request.output_width, request.output_height,
              unsigned(native.first), unsigned(native.second),
              s_upscaler_factor ? s_upscaler_factor
                                : unsigned(cvars::draw_resolution_scale_x));
    return true;
}

// Starts the game waiting for its context, at context_reset or in a retro_run
// after it (@running)
static void launch_pending(bool running) {
    if (!s_launch_on_context_reset)
        return;
    if (s_upscaler) {
        const bool answered = upscaler_choose_scale();
        if (xe_upscaler_hold_on(&s_upscaler_hold, answered, running,
                                uint64_t(steady_ms())))
            return;
        if (!answered)
            xenia_log(RETRO_LOG_WARN,
                      "upscaler: no answer from the frontend in %u ms, the game starts at %ux\n",
                      XE_UPSCALER_HOLD_MS, unsigned(cvars::draw_resolution_scale_x));
    }
    s_launch_on_context_reset = false;
    launch_game();
}

// Once a retro_run, before the picture is handed over: whether the upscaler
// takes the next frames, told to the GPU thread (which jitters them and
// captures their depth and motion), and whether this picture may come with
// inputs. @width: the pictures' width so far, 0 when none was shown.
static bool upscaler_poll(uint32_t width, uint32_t height) {
    struct retro_hw_upscaler_request request;
    if (!s_upscaler || !s_upscaler->get_request(s_upscaler->handle, &request)) {
        if (s_upscaler) {
            xe_upscaler_control_store(0, 0);
            xe_upscaler_lod_bias_store(0);
        }
        return false;
    }
    xe_upscaler_control_store(1, xe_upscaler_jitter_phase(
        request.output_width, width ? width : request.render_width));
    const bool out_of_range =
        width && (width < request.min_render_width || height < request.min_render_height ||
                  width > request.max_render_width || height > request.max_render_height);
    // Textures keep the detail of the size the picture is shown at: the
    // bias for the frames as they are (log2(render / output) - 1), none for
    // frames the frontend shows without upscaling
    float mip_bias = request.mip_bias;
    if (width && request.output_width)
        mip_bias = std::log2(float(width) / float(request.output_width)) - 1.0f;
    // (nor for pictures that went without depth and motion: a menu, a
    // video, a device the capture pass does not run on)
    xe_upscaler_lod_bias_store(out_of_range || !s_upscaler_shown.known
                                   ? 0 : xe_upscaler_lod_bias_quarters(mip_bias));
    if (out_of_range && s_upscaler_said_width != request.render_width) {
        // Shown without upscaling by the frontend; the scale is the game's
        // for as long as it runs
        s_upscaler_said_width = request.render_width;
        xenia_log(RETRO_LOG_WARN,
                  "upscaler: frames are %ux%u, it takes %ux%u to %ux%u - start the content again for a scale that fits\n",
                  width, height, request.min_render_width, request.min_render_height,
                  request.max_render_width, request.max_render_height);
    }
    return true;
}

// The picture's depth, motion vectors and jitter to the frontend, before
// the picture itself (vk_hand_over)
static void upscaler_submit(const struct retro_hw_upscaler_image &motion,
                            const struct retro_hw_upscaler_image &depth,
                            const xe_upscaler_frame &frame) {
    // The same picture again (a game drawing 30 a second): nothing moved
    // since it was shown, and its history stands. One that came after others
    // the frontend was never given: the motion of all of them
    int reset;
    const unsigned pictures = xe_upscaler_follow(&s_upscaler_shown, &frame, &reset);
    memset(&s_upscaler_inputs, 0, sizeof(s_upscaler_inputs));
    if (frame.flags & XE_UPSCALER_FRAME_INVERTED)
        s_upscaler_inputs.flags |= RETRO_HW_UPSCALER_DEPTH_INVERTED;
    if (reset)
        s_upscaler_inputs.flags |= RETRO_HW_UPSCALER_RESET;
    s_upscaler_inputs.motion_vectors = motion;
    s_upscaler_inputs.depth = depth;
    s_upscaler_inputs.jitter_x = frame.jitter_x;
    s_upscaler_inputs.jitter_y = frame.jitter_y;
    s_upscaler_inputs.mv_scale_x = s_upscaler_inputs.mv_scale_y = pictures ? float(pictures) : 1.0e-6f;
    s_upscaler_inputs.pre_exposure = 1.0f;
    s_upscaler_inputs.exposure_scale = 1.0f;
    s_upscaler_inputs.frame_time_ms = float(
        (s_upscaler_runs ? s_upscaler_runs : 1) * 1000.0 /
        (core_state.output_fps > 0 ? core_state.output_fps : 60.0));
    if (pictures) s_upscaler_runs = 0;
    s_upscaler->set_inputs(s_upscaler->handle, &s_upscaler_inputs);
    if (!s_upscaler_said_inputs) {
        s_upscaler_said_inputs = true;
        xenia_log(RETRO_LOG_INFO, "upscaler: pictures of %ux%u now go with their depth and motion\n",
                  depth.width, depth.height);
    }
}

static void vulkan_context_reset(void) {
    const struct retro_hw_render_interface *iface = nullptr;
    if (!core_state.environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, &iface) ||
        !iface ||
        iface->interface_type != RETRO_HW_RENDER_INTERFACE_VULKAN ||
        iface->interface_version < RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION) {
        xenia_log(RETRO_LOG_ERROR,
                  "Failed to get Vulkan HW render interface (type=%d ver=%u)\n",
                  iface ? iface->interface_type : -1,
                  iface ? iface->interface_version : 0);
        vulkan_hw_render_active = false;
        return;
    }
    vk_hw = (const struct retro_hw_render_interface_vulkan *)iface;
    vulkan_hw_render_active = true;
    // One queue for both: Xenia takes RetroArch's lock around its
    // submissions to it
    libretro_vk_set_shared_queue_lock(
        [](void *) { vk_hw->lock_queue(vk_hw->handle); },
        [](void *) { vk_hw->unlock_queue(vk_hw->handle); }, nullptr);
    lr_vk.p_vkAllocateCommandBuffers = (PFN_vkAllocateCommandBuffers)vk_hw->get_device_proc_addr(vk_hw->device, "vkAllocateCommandBuffers");
    lr_vk.p_vkAllocateMemory = (PFN_vkAllocateMemory)vk_hw->get_device_proc_addr(vk_hw->device, "vkAllocateMemory");
    lr_vk.p_vkBeginCommandBuffer = (PFN_vkBeginCommandBuffer)vk_hw->get_device_proc_addr(vk_hw->device, "vkBeginCommandBuffer");
    lr_vk.p_vkBindBufferMemory = (PFN_vkBindBufferMemory)vk_hw->get_device_proc_addr(vk_hw->device, "vkBindBufferMemory");
    lr_vk.p_vkBindImageMemory = (PFN_vkBindImageMemory)vk_hw->get_device_proc_addr(vk_hw->device, "vkBindImageMemory");
    lr_vk.p_vkCmdCopyBufferToImage = (PFN_vkCmdCopyBufferToImage)vk_hw->get_device_proc_addr(vk_hw->device, "vkCmdCopyBufferToImage");
    lr_vk.p_vkCmdPipelineBarrier = (PFN_vkCmdPipelineBarrier)vk_hw->get_device_proc_addr(vk_hw->device, "vkCmdPipelineBarrier");
    lr_vk.p_vkCreateBuffer = (PFN_vkCreateBuffer)vk_hw->get_device_proc_addr(vk_hw->device, "vkCreateBuffer");
    lr_vk.p_vkCreateCommandPool = (PFN_vkCreateCommandPool)vk_hw->get_device_proc_addr(vk_hw->device, "vkCreateCommandPool");
    lr_vk.p_vkCreateImage = (PFN_vkCreateImage)vk_hw->get_device_proc_addr(vk_hw->device, "vkCreateImage");
    lr_vk.p_vkCreateImageView = (PFN_vkCreateImageView)vk_hw->get_device_proc_addr(vk_hw->device, "vkCreateImageView");
    lr_vk.p_vkDestroyBuffer = (PFN_vkDestroyBuffer)vk_hw->get_device_proc_addr(vk_hw->device, "vkDestroyBuffer");
    lr_vk.p_vkDestroyCommandPool = (PFN_vkDestroyCommandPool)vk_hw->get_device_proc_addr(vk_hw->device, "vkDestroyCommandPool");
    lr_vk.p_vkDestroyImage = (PFN_vkDestroyImage)vk_hw->get_device_proc_addr(vk_hw->device, "vkDestroyImage");
    lr_vk.p_vkDestroyImageView = (PFN_vkDestroyImageView)vk_hw->get_device_proc_addr(vk_hw->device, "vkDestroyImageView");
    lr_vk.p_vkDeviceWaitIdle = (PFN_vkDeviceWaitIdle)vk_hw->get_device_proc_addr(vk_hw->device, "vkDeviceWaitIdle");
    lr_vk.p_vkEndCommandBuffer = (PFN_vkEndCommandBuffer)vk_hw->get_device_proc_addr(vk_hw->device, "vkEndCommandBuffer");
    lr_vk.p_vkFreeMemory = (PFN_vkFreeMemory)vk_hw->get_device_proc_addr(vk_hw->device, "vkFreeMemory");
    lr_vk.p_vkGetBufferMemoryRequirements = (PFN_vkGetBufferMemoryRequirements)vk_hw->get_device_proc_addr(vk_hw->device, "vkGetBufferMemoryRequirements");
    lr_vk.p_vkGetImageMemoryRequirements = (PFN_vkGetImageMemoryRequirements)vk_hw->get_device_proc_addr(vk_hw->device, "vkGetImageMemoryRequirements");
    lr_vk.p_vkMapMemory = (PFN_vkMapMemory)vk_hw->get_device_proc_addr(vk_hw->device, "vkMapMemory");
    lr_vk.p_vkQueueSubmit = (PFN_vkQueueSubmit)vk_hw->get_device_proc_addr(vk_hw->device, "vkQueueSubmit");
    lr_vk.p_vkResetCommandBuffer = (PFN_vkResetCommandBuffer)vk_hw->get_device_proc_addr(vk_hw->device, "vkResetCommandBuffer");
    lr_vk.p_vkUnmapMemory = (PFN_vkUnmapMemory)vk_hw->get_device_proc_addr(vk_hw->device, "vkUnmapMemory");
    lr_vk.p_vkGetPhysicalDeviceMemoryProperties = (PFN_vkGetPhysicalDeviceMemoryProperties)vk_hw->get_instance_proc_addr(vk_hw->instance, "vkGetPhysicalDeviceMemoryProperties");
    xenia_log(RETRO_LOG_INFO,
              "Vulkan HW render interface acquired (ver %u, device %p, %s)\n",
              vk_hw->interface_version, (void *)vk_hw->device,
              libretro_vk_shared_device_active() ? "shared with Xenia"
                                                 : "RetroArch's own");
    upscaler_bind();
    launch_pending(false);
}

static void vulkan_context_destroy(void) {
    upscaler_unbind();
    // The device goes with the context (a video reinit while a game runs):
    // the emulator on it stops first and starts again with the new one
    if (libretro_vk_shared_device_active() && game_loaded) {
        xenia_log(RETRO_LOG_WARN, "Vulkan context destroyed while the game runs: restarting it on the new one\n");
        xenia_stop_emulator();
        s_launch_on_context_reset = true;
    }
    if (vk_hw) {
        vkDeviceWaitIdle(vk_hw->device);
        vk_destroy_all_frames();
    }
    vk_hw = nullptr;
    vulkan_hw_render_active = false;
    memset(&vk_current_image, 0, sizeof(vk_current_image));
    // The frontend may keep the actual device after the core DLL unloads.
    // Retire only our non-owning wrappers while core code is still loaded.
    libretro_vk_destroy_shared_device();
}

#ifdef _WIN32
/* ================================================================== */
/*  D3D12 HW render helpers                                            */
/* ================================================================== */
// The game starts at the first context_reset or soon after it, when what the
// frontend's upscaler asks for is known; later contexts find it running
static void d3d12_context_reset(void) {
    const struct retro_hw_render_interface *iface = NULL;
    d3d12_hw_render_active = false;
    if (!core_state.environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, &iface) ||
        !iface || !xe_d3d12_video_bind(&d3d12_video,
            (const struct retro_hw_render_interface_d3d12 *)iface)) {
        xe_d3d12_video_bind(&d3d12_video, NULL);
        xenia_log(RETRO_LOG_ERROR, "Failed to get a usable D3D12 HW render interface\n");
        upscaler_detach();
        launch_pending(false);
        return;
    }
    d3d12_hw_render_active = true;
    xenia_log(RETRO_LOG_INFO, "D3D12 HW interface v%u, %s handoff\n",
        iface->interface_version, d3d12_video.fenced ? "fenced" : "legacy");
    // The frontend reads the frames on its own queue: Xenia's device is
    // made on the same adapter, where the two share textures
    upscaler_bind();
    d3d12_share_said = false;
    if (s_launch_on_context_reset)
        libretro_d3d12_prefer_adapter(d3d12_video.frontend->device);
    launch_pending(false);
}

static void d3d12_context_destroy(void) {
    upscaler_detach();
    // (the frontend's textures of the shared frames go with its device)
    const bool shared_released =
        xe_d3d12_share_release(&d3d12_share, XE_D3D12_SHARE_TIMEOUT_MS) != 0;
    if (!xe_d3d12_video_detach(&d3d12_video, XE_D3D12_VIDEO_TIMEOUT_MS) || !shared_released)
        xenia_log(RETRO_LOG_ERROR, "D3D12: retaining in-flight frame resources after bounded wait\n");
    d3d12_hw_render_active = false;
}
#endif /* _WIN32 */

/* ================================================================== */
/*  Core options helper (operates on xenia_core_state)                 */
/* ================================================================== */
static const char *opt_get(const char *key) {
    struct retro_variable var = {key, nullptr};
    if (core_state.environ_cb &&
        core_state.environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value)
        return var.value;
    return nullptr;
}

// A message box the core answered without a window (xam_ui.cc), from a guest
// thread, shown by retro_run on RetroArch's screen
// Dialog Notifications: whether an answered dialog is shown as one
static retro_atomic_int_t s_dialog_notices = 1;

// system/Xenia-Edge, where the core keeps everything (xenia_setup_and_launch)
static std::filesystem::path xenia_root_dir(void) {
    return std::filesystem::path(core_state.system_dir) / "Xenia-Edge";
}

// The Graphics API option is hidden, at every publish, where Vulkan is the
// only backend there is and so what every value means: off Windows, and on a
// Windows machine with no D3D12 device (retro_set_environment)
static bool s_hide_graphics_api = true;

// The core options, and with a game whose patches the core has the Patch
// Manager category after them: one option per patch, published again once
// the game's module is loaded (and without them after it is unloaded).
// RetroArch keeps each option's value in the core's options file.
static void publish_core_options(void) {
    // option_defs_us is the header's array, which the translations
    // (libretro_core_options_intl.h, from Crowdin) are matched to by key;
    // the game's patches follow it here, untranslated. The Patch Manager
    // category is declared with the others: without options it is not shown.
    static std::vector<retro_core_option_v2_definition> defs;
    defs.clear();
    for (const auto *d = option_defs_us; d->key; ++d)
        defs.push_back(*d);
    for (const auto &p : gamedb::patches()) {
        retro_core_option_v2_definition d{};
        d.key = p.key.c_str();
        d.desc = p.label.c_str();
        d.desc_categorized = p.label.c_str();
        d.info = p.info.empty() ? nullptr : p.info.c_str();
        d.category_key = "patches";
        d.values[0] = { "disabled", nullptr };
        d.values[1] = { "enabled", nullptr };
        d.values[2] = { nullptr, nullptr };
        d.default_value = p.default_on ? "enabled" : "disabled";
        defs.push_back(d);
    }
    defs.push_back({});
    options_us.definitions = defs.data();
    bool categories_supported = false;
    libretro_set_core_options(core_state.environ_cb, &categories_supported);
    if (s_hide_graphics_api) {
        struct retro_core_option_display display = {
            XENIA_OPT_GRAPHICS_API, false};
        core_state.environ_cb(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY, &display);
    }
    if (s_upscaler_factor)
        upscaler_show_options();
}

// Each patch file of the game, as bundled, with is_enabled from its option,
// into system/Xenia-Edge/patches, where Xenia reads them at boot
static void write_patch_files(void) {
    gamedb::write_patch_files(xenia_root_dir() / "patches",
        [](const gamedb::PatchOption &p) {
            const char *v = opt_get(p.key.c_str());
            return v ? strcmp(v, "enabled") == 0 : p.default_on;
        });
}

static void apply_core_options(void) {
    const char *v;

    // =================================================================
    // Graphics
    // =================================================================

    // Render target path
    if ((v = opt_get(XENIA_OPT_RENDER_TARGET_PATH))) {
        cvars::render_target_path = v;
    }

    // Draw resolution scale (uniform X+Y, restart required)
    if ((v = opt_get(XENIA_OPT_DRAW_RESOLUTION_SCALE))) {
        int scale = atoi(v);
        if (scale >= 1 && scale <= 8) {
            cvars::draw_resolution_scale_x = scale;
            cvars::draw_resolution_scale_y = scale;
        }
    }
    // ...unless the frontend's temporal upscaler chose it (upscaler_bind)
    if (s_upscaler_factor) {
        cvars::draw_resolution_scale_x = int32_t(s_upscaler_factor);
        cvars::draw_resolution_scale_y = int32_t(s_upscaler_factor);
    }

    // Anisotropic filtering override
    if ((v = opt_get(XENIA_OPT_ANISOTROPIC_FILTERING))) {
        cvars::anisotropic_override = atoi(v);
    }

    // Async shader compilation
    if ((v = opt_get(XENIA_OPT_ASYNC_SHADERS))) {
        cvars::async_shader_compilation = (strcmp(v, "enabled") == 0);
    }

    // Readback resolve
    if ((v = opt_get(XENIA_OPT_READBACK_RESOLVE))) {
        cvars::readback_resolve = (strcmp(v, "disabled") != 0);
    }

    // Store shaders
    if ((v = opt_get(XENIA_OPT_STORE_SHADERS))) {
        cvars::store_shaders = (strcmp(v, "enabled") == 0);
    }

    // Half-pixel offset
    if ((v = opt_get(XENIA_OPT_HALF_PIXEL_OFFSET))) {
        cvars::half_pixel_offset = (strcmp(v, "enabled") == 0);
    }

    // GPU allow invalid fetch constants
    if ((v = opt_get(XENIA_OPT_GPU_INVALID_FETCH))) {
        cvars::gpu_allow_invalid_fetch_constants = (strcmp(v, "enabled") == 0);
    }

    // Emulated display refresh rate: 60/50 Hz, 120 Hz (two vblanks a frame),
    // or uncapped (the frontend target refresh rate)

    if ((v = opt_get(XENIA_OPT_DISPLAY_REFRESH))) {
        // Unlock Framerate, whatever the Display Refresh Rate says: the
        // running game at the rate chosen, or (Listed games) at the one the
        // unlock list gives its title, if it lists it (NNshi)
        if (const char *u = opt_get(XENIA_OPT_UNLOCK_FRAMERATE);
            u && strcmp(u, "enabled") == 0) {
            switch (gamedb::unlock_for(xenia_root_dir(), core_state.title_id)) {
            case gamedb::Unlock::k30to60:   v = "30to60";   break;
            case gamedb::Unlock::k60to120:  v = "120";      break;
            case gamedb::Unlock::kUncapped: v = "uncapped"; break;
            case gamedb::Unlock::kNone:     break;
            }
        } else if (u && (strcmp(u, "30to60") == 0 || strcmp(u, "120") == 0 ||
                         strcmp(u, "uncapped") == 0)) {
            v = u;
        }
        const bool uncapped = strcmp(v, "uncapped") == 0;
        const bool pal = strcmp(v, "50") == 0;
        const bool changed = pal != core_state.pal_mode;
        core_state.vblanks_per_run = strcmp(v, "30to60") == 0 ? 2 : 1;
        const bool fps120 = strcmp(v, "120") == 0;
        core_state.fps120 = fps120;
        // Uncapped is told RetroArch's own refresh rate, so RetroArch runs the
        // core as often as the display shows frames instead of 60 times a
        // second (NNshi); 180 when RetroArch does not say
        double output_fps = pal ? 50.0 : fps120 ? 120.0 : 60.0;
        if (uncapped) {
            float target = 0.0f;
            output_fps = 180.0;
            if (core_state.environ_cb(RETRO_ENVIRONMENT_GET_TARGET_REFRESH_RATE, &target) &&
                target > 60.0f)
                output_fps = target;
        }
        const bool fps_changed = output_fps != core_state.output_fps;
        core_state.output_fps = output_fps;
        core_state.pal_mode = pal;
        cvars::use_50Hz_mode = pal;
        // Each retro_run is a guest vblank (two at 120 Hz), so the guest runs
        // at whatever rate RetroArch calls the core; it has to be told the
        // new rate, or a change made while a game runs did nothing (NNshi)
        if ((changed || fps_changed) && game_loaded) {
            struct retro_system_av_info av;
            retro_get_system_av_info(&av);
            core_state.environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av);
        }
        xenia_log(RETRO_LOG_INFO, "emulated display refresh rate: %s\n", v);
    }

    // =================================================================
    // Video
    // =================================================================

    // Internal display resolution (restart required)
    if ((v = opt_get(XENIA_OPT_INTERNAL_DISPLAY_RES))) {
        cvars::internal_display_resolution = (uint32_t)atoi(v);
    }

    // Aspect ratio: the console's widescreen setting, which a game with a
    // 4:3 mode follows, and the ratio RetroArch shows the picture at
    if ((v = opt_get(XENIA_OPT_WIDESCREEN))) {
        const bool widescreen = (strcmp(v, "enabled") == 0);
        const bool aspect_changed = widescreen != cvars::widescreen;
        cvars::widescreen = widescreen;
        if (aspect_changed && game_loaded) {
            struct retro_system_av_info av;
            retro_get_system_av_info(&av);
            core_state.environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &av.geometry);
        }
    }

    // Video standard (1=NTSC, 2=NTSC-J, 3=PAL)
    if ((v = opt_get(XENIA_OPT_VIDEO_STANDARD))) {
        cvars::video_standard = atoi(v);
    }

    // Display gamma type (0=linear, 1=sRGB, 2=BT.709)
    if ((v = opt_get(XENIA_OPT_DISPLAY_GAMMA))) {
        cvars::kernel_display_gamma_type = (uint32_t)atoi(v);
    }

    // =================================================================
    // Audio
    // =================================================================

    // Audio enabled (controls update_audio)
    if ((v = opt_get(XENIA_OPT_AUDIO_ENABLED)))
        core_state.audio_enabled = (strcmp(v, "enabled") == 0);

    // XMA decoder (restart required)
    if ((v = opt_get(XENIA_OPT_XMA_DECODER))) {
        cvars::xma_decoder = v;
    }

    // Dedicated XMA thread
    if ((v = opt_get(XENIA_OPT_DEDICATED_XMA_THREAD))) {
        cvars::use_dedicated_xma_thread = (strcmp(v, "enabled") == 0);
    }

    // Enable XMP (music player)
    if ((v = opt_get(XENIA_OPT_ENABLE_XMP))) {
        cvars::enable_xmp = (strcmp(v, "enabled") == 0);
    }

    // XMP default volume
    if ((v = opt_get(XENIA_OPT_XMP_DEFAULT_VOLUME))) {
        cvars::xmp_default_volume = atoi(v);
    }

    // =================================================================
    // Emulation
    // =================================================================

    // Title updates
    if ((v = opt_get(XENIA_OPT_TITLE_UPDATES))) {
        cvars::apply_title_update = (strcmp(v, "enabled") == 0);
    }

    // Apply game patches
    if ((v = opt_get(XENIA_OPT_APPLY_PATCHES))) {
        cvars::apply_patches = (strcmp(v, "enabled") == 0);
    }

    if ((v = opt_get(XENIA_OPT_DIALOG_NOTICES))) {
        retro_atomic_store_relaxed_int(&s_dialog_notices, strcmp(v, "disabled") != 0);
    }

    // License mask (0=None, 1=Full, -1=All)
    if ((v = opt_get(XENIA_OPT_LICENSE_MASK))) {
        cvars::license_mask = atoi(v);
    }

    // User language
    if ((v = opt_get(XENIA_OPT_USER_LANGUAGE))) {
        // XLanguage IDs (xbox.h)
        static const std::pair<const char*, int32_t> languages[] = {
            {"English", 1}, {"Japanese", 2}, {"German", 3}, {"French", 4},
            {"Spanish", 5}, {"Italian", 6}, {"Korean", 7}, {"TChinese", 8},
            {"Portuguese", 9}, {"Polish", 11}, {"Russian", 12},
            {"SChinese", 17}};
        for (const auto& [name, id] : languages)
            if (strcmp(v, name) == 0)
                cvars::user_language = id;
    }

    // User country
    if ((v = opt_get(XENIA_OPT_USER_COUNTRY))) {
        // XConfig country IDs (user_country in kernel/xconfig.cc)
        static const std::pair<const char*, int32_t> countries[] = {
            {"United States", 103}, {"Great Britain", 35}, {"Japan", 53},
            {"Germany", 24}, {"France", 34}, {"Spain", 31}, {"Italy", 50},
            {"Australia", 6}, {"Canada", 16}, {"Brazil", 13}, {"Korea", 56},
            {"China", 20}, {"Mexico", 71}, {"Netherlands", 74},
            {"Russia", 88}, {"Sweden", 90}, {"Poland", 82},
            {"Portugal", 84}, {"Taiwan", 101}, {"Hong Kong", 39}};
        for (const auto& [name, id] : countries)
            if (strcmp(v, name) == 0)
                cvars::user_country = id;
    }

    // =================================================================
    // Compatibility
    // =================================================================

    // Protect zero page
    if ((v = opt_get(XENIA_OPT_PROTECT_ZERO))) {
        cvars::protect_zero = (strcmp(v, "enabled") == 0);
    }

    // Clear GPU memory page state
    if ((v = opt_get(XENIA_OPT_CLEAR_MEMORY_PAGE))) {
        cvars::clear_memory_page_state = (strcmp(v, "enabled") == 0);
    }

    // The settings xenia-manager's optimized settings change per game
    // (github.com/xenia-manager/optimized-settings), where Xenia Edge has them
    if ((v = opt_get(XENIA_OPT_OCCLUSION_QUERY)))
        cvars::occlusion_query = v;
    if ((v = opt_get(XENIA_OPT_OCCLUSION_FULL)))
        cvars::occlusion_query_full_counters = (strcmp(v, "enabled") == 0);
    if ((v = opt_get(XENIA_OPT_OCCLUSION_FAKE_LOWER)))
        cvars::occlusion_query_fake_lower_threshold = atoi(v);
    if ((v = opt_get(XENIA_OPT_OCCLUSION_FAKE_UPPER)))
        cvars::occlusion_query_fake_upper_threshold = atoi(v);
    if ((v = opt_get(XENIA_OPT_DEPTH_BIAS_SHADER)))
        cvars::depth_bias_shader_offset = (strcmp(v, "enabled") == 0);
    if ((v = opt_get(XENIA_OPT_SCALE_THRESHOLD)))
        cvars::draw_resolution_scale_threshold = static_cast<uint32_t>(atoi(v));
    if ((v = opt_get(XENIA_OPT_INVALID_UPLOAD)))
        cvars::gpu_allow_invalid_upload_range = (strcmp(v, "enabled") == 0);
    if ((v = opt_get(XENIA_OPT_GAMMA_UNORM16)))
        cvars::gamma_render_target_as_unorm16 = (strcmp(v, "enabled") == 0);
    if ((v = opt_get(XENIA_OPT_FORCE_DEPTH_CLAMP)))
        cvars::force_depth_clamp = (strcmp(v, "enabled") == 0);
    if ((v = opt_get(XENIA_OPT_IGNORE_RANGED_OFFSET)))
        cvars::ignore_offset_for_ranged_allocations = (strcmp(v, "enabled") == 0);
    if ((v = opt_get(XENIA_OPT_BREAK_UNIMPLEMENTED)))
        cvars::break_on_unimplemented_instructions = (strcmp(v, "enabled") == 0);
    if ((v = opt_get(XENIA_OPT_SCRIBBLE_HEAP)))
        cvars::scribble_heap = (strcmp(v, "enabled") == 0);
    if ((v = opt_get(XENIA_OPT_SCRIBBLE_HEAP_VALUE)))
        cvars::scribble_heap_value = atoi(v);

    // Disable context promotion
    if ((v = opt_get(XENIA_OPT_DISABLE_CTX_PROMOTION))) {
        cvars::disable_context_promotion = (strcmp(v, "enabled") == 0);
    }

    // Mount cache partition
    if ((v = opt_get(XENIA_OPT_MOUNT_CACHE))) {
        cvars::mount_cache = (strcmp(v, "enabled") == 0);
    }

    // Mount scratch partition
    if ((v = opt_get(XENIA_OPT_MOUNT_SCRATCH))) {
        cvars::mount_scratch = (strcmp(v, "enabled") == 0);
    }

    // Release builds retain errors and warnings only.
    if ((v = opt_get(XENIA_OPT_LOG_LEVEL))) {
        int level = 1;
        if (strcmp(v, "error") == 0) level = 0;
        else if (strcmp(v, "warn") == 0) level = 1;
        else if (strcmp(v, "info") == 0) level = 2;
        else if (strcmp(v, "debug") == 0) level = 3;
        cvars::log_level = level;
    }

    // =================================================================
    // Per-game data
    // =================================================================

    // Patch Manager: a change is written to the game's patch file at once,
    // and Xenia applies it at the next boot
    if (!gamedb::patches().empty() && game_loaded)
        write_patch_files();
}

/* ================================================================== */
/*  Per-frame helpers                                                  */
/* ================================================================== */
static void update_audio(void) {
    size_t frames, frame_samples, i;
    if (!core_state.audio_batch_cb && !core_state.audio_cb && !s_audio_float.batch &&
        !(s_audio_channels == 6 && (s_audio_multi.batch_int16 || s_audio_multi.batch_float))) return;
    frames = xe_audio_cadence_next(&s_audio_cadence,
        (unsigned)core_state.audio_sample_rate, core_state.output_fps);
    frame_samples = frames * s_audio_channels;
    if (frame_samples > sizeof(core_state.audio_float_buffer) / sizeof(float)) {
        xenia_log(RETRO_LOG_ERROR, "Unsupported per-run audio batch size\n");
        return;
    }
    /* The mixer writes into the final float output buffer. Muting still drains
     * guest audio; it cannot leave queued samples to play after unmuting. */
    xe_audio_registry_mix(s_audio_registry, core_state.audio_float_buffer, frame_samples);
    if (!core_state.audio_enabled)
        memset(core_state.audio_float_buffer, 0, frame_samples * sizeof(float));
    if ((s_audio_channels == 6 && s_audio_multi.batch_float) || s_audio_float.batch) {
        xe_audio_samples_clamp(core_state.audio_float_buffer, frame_samples);
        if (s_audio_channels == 6 && s_audio_multi.batch_float)
            s_audio_multi.batch_float(core_state.audio_float_buffer, frames, 6,
                RETRO_AUDIO_SPEAKER_FRONT_LEFT | RETRO_AUDIO_SPEAKER_FRONT_RIGHT |
                RETRO_AUDIO_SPEAKER_FRONT_CENTER | RETRO_AUDIO_SPEAKER_LOW_FREQUENCY |
                RETRO_AUDIO_SPEAKER_SIDE_LEFT | RETRO_AUDIO_SPEAKER_SIDE_RIGHT);
        else
            s_audio_float.batch(core_state.audio_float_buffer, frames);
        return;
    }
    xe_audio_samples_int16(core_state.audio_buffer, core_state.audio_float_buffer, frame_samples);
    if (s_audio_channels == 6 && s_audio_multi.batch_int16) {
        s_audio_multi.batch_int16(core_state.audio_buffer, frames, 6,
            RETRO_AUDIO_SPEAKER_FRONT_LEFT | RETRO_AUDIO_SPEAKER_FRONT_RIGHT |
            RETRO_AUDIO_SPEAKER_FRONT_CENTER | RETRO_AUDIO_SPEAKER_LOW_FREQUENCY |
            RETRO_AUDIO_SPEAKER_SIDE_LEFT | RETRO_AUDIO_SPEAKER_SIDE_RIGHT);
    } else if (core_state.audio_batch_cb) {
        core_state.audio_batch_cb(core_state.audio_buffer, frames);
    } else if (core_state.audio_cb && s_audio_channels == 2) {
        for (i = 0; i < frames; ++i)
            core_state.audio_cb(core_state.audio_buffer[i * 2],
                               core_state.audio_buffer[i * 2 + 1]);
    }
}
static void update_video(void) {
    // Capture frame using presenter's CaptureGuestOutput.
    if (lr_graphics && lr_graphics->presenter()) {
        if (lr_graphics->presenter()->CaptureGuestOutput(captured_frame)) {
            if (captured_frame.width > 0 && captured_frame.height > 0 &&
                !captured_frame.data.empty()) {
                // RawImage R8G8B8X8 = XRGB8888 matches pixel format
                core_state.video_cb(captured_frame.data.data(),
                                    captured_frame.width,
                                    captured_frame.height,
                                    (unsigned)captured_frame.stride);
                return;
            }
        }
    }

    // Fallback: blank frame to prevent RetroArch hang.
    uint32_t w = 1280, h = 720;
    core_state.video_cb(nullptr, w, h, w * 4);
}

// The frame's image to RetroArch, which draws it this frame
static void vk_hand_over(VulkanFrameResources &f, uint32_t w, uint32_t h) {
    vk_current_image.image_view = f.image_view;
    vk_current_image.image_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    memset(&vk_current_image.create_info, 0, sizeof(vk_current_image.create_info));
    vk_current_image.create_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vk_current_image.create_info.image = f.image;
    vk_current_image.create_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vk_current_image.create_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    vk_current_image.create_info.components = {VK_COMPONENT_SWIZZLE_IDENTITY,
                                                VK_COMPONENT_SWIZZLE_IDENTITY,
                                                VK_COMPONENT_SWIZZLE_IDENTITY,
                                                VK_COMPONENT_SWIZZLE_IDENTITY};
    vk_current_image.create_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    vk_hw->set_image(vk_hw->handle, &vk_current_image, 0, nullptr,
                     VK_QUEUE_FAMILY_IGNORED);

    core_state.video_cb(RETRO_HW_FRAME_BUFFER_VALID, w, h, 0);
}

static void update_video_vulkan(void)
{
    VkCommandBufferBeginInfo fe_begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VkImageMemoryBarrier fe_barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    VkBufferImageCopy fe_region = {};
    if (!vulkan_hw_render_active || !vk_hw) {
        update_video();
        return;
    }

    // Shared device: the guest output blitted straight into this frame's
    // image, GPU to GPU on the one device
    if (libretro_vk_shared_device_active()) {
        uint32_t sync_idx = vk_hw->get_sync_index(vk_hw->handle) &
                            vk_hw->get_sync_index_mask(vk_hw->handle);
        if (sync_idx >= VK_MAX_SYNC) sync_idx = 0;
        vk_hw->wait_sync_index(vk_hw->handle);
        VulkanFrameResources &f = vk_frames[sync_idx];
        uint32_t w = 0, h = 0;
        static uint32_t shown_w = 0, shown_h = 0;
        xe_upscaler_frame upscaler_frame = {};
        const bool upscaler_wanted = upscaler_poll(shown_w, shown_h);
        s_upscaler_runs++;
        const bool blitted =
            lr_graphics && lr_graphics->presenter() &&
            libretro_vk_blit_guest_output(
                lr_graphics->presenter(),
                [](void* data, uint32_t fw, uint32_t fh) -> VkImage {
                    auto& f = *static_cast<VulkanFrameResources*>(data);
                    if (f.width != fw || f.height != fh) {
                        vk_destroy_frame(f);
                        if (!vk_create_frame(f, fw, fh)) return VK_NULL_HANDLE;
                    }
                    return f.image;
                }, &f, sync_idx,
                w, h, upscaler_wanted ? vk_upscaler_images_for : nullptr,
                &upscaler_frame);
        if (!blitted) {
            core_state.video_cb(RETRO_HW_FRAME_BUFFER_VALID, 0, 0, 0);
            return;
        }
        shown_w = w;
        shown_h = h;
        // A picture without depth and motion (a menu, a video, the first
        // frames) is shown as it is
        if (upscaler_wanted && (upscaler_frame.flags & XE_UPSCALER_FRAME_VALID)) {
            struct retro_hw_upscaler_image images[2];
            for (int i = 0; i < 2; i++) {
                images[i].image = (uint64_t)f.upscaler_images[i];
                images[i].view = (uint64_t)f.upscaler_views[i];
                images[i].format = (unsigned)kUpscalerFormats[i];
                images[i].state = (unsigned)VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                images[i].width = f.upscaler_width;
                images[i].height = f.upscaler_height;
            }
            upscaler_submit(images[0], images[1], upscaler_frame);
        } else
            s_upscaler_shown.known = 0;
        vk_hand_over(f, w, h);
        return;
    }

    // Step 1: GPU blit capture (A2B10G10R10 ??? R8G8B8A8)
    const void* blit_data = nullptr;
    uint32_t w = 0, h = 0;
    if (!lr_graphics || !lr_graphics->presenter() ||
        !libretro_vk_capture_gpu_blit(lr_graphics->presenter(),
                                       blit_data, w, h) ||
        !blit_data || w == 0 || h == 0) {
        /* The capture does not wait for the GPU: with no picture finished
         * since the last one, the frontend keeps that one up. */
        if (w && h)
            core_state.video_cb(NULL, w, h, 0);
        else
            core_state.video_cb(RETRO_HW_FRAME_BUFFER_VALID, 0, 0, 0);
        return;
    }

    // Step 2: Upload to frontend Vulkan image
    uint32_t sync_idx = vk_hw->get_sync_index(vk_hw->handle);
    uint32_t sync_mask = vk_hw->get_sync_index_mask(vk_hw->handle);
    sync_idx &= sync_mask;
    if (sync_idx >= VK_MAX_SYNC) sync_idx = 0;

    vk_hw->wait_sync_index(vk_hw->handle);

    VulkanFrameResources &f = vk_frames[sync_idx];

    // Recreate resources if dimensions changed
    if (f.width != w || f.height != h) {
        vk_destroy_frame(f);
        if (!vk_create_frame(f, w, h)) {
            xenia_log(RETRO_LOG_ERROR,
                      "Failed to create frontend Vulkan frame resources %ux%u\n", w, h);
            vulkan_hw_render_active = false;
            update_video();
            return;
        }
    }

    // Copy Xenia readback ??? frontend staging buffer
    memcpy(f.staging_mapped, blit_data, (size_t)w * h * 4);

    // Record commands: staging ??? image, transition to shader-read
    VkCommandBuffer cmd = f.cmd;
    vkResetCommandBuffer(cmd, 0);

    fe_begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &fe_begin);

    fe_barrier.srcAccessMask = 0;
    fe_barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fe_barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    fe_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    fe_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    fe_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    fe_barrier.image = f.image;
    fe_barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &fe_barrier);

    fe_region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    fe_region.imageExtent = {w, h, 1};
    vkCmdCopyBufferToImage(cmd, f.staging_buffer, f.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &fe_region);

    fe_barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    fe_barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    fe_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    fe_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &fe_barrier);

    vkEndCommandBuffer(cmd);

    vk_hw->lock_queue(vk_hw->handle);
    VkSubmitInfo fe_submit = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    fe_submit.commandBufferCount = 1;
    fe_submit.pCommandBuffers = &cmd;
    vkQueueSubmit(vk_hw->queue, 1, &fe_submit, VK_NULL_HANDLE);
    vk_hw->unlock_queue(vk_hw->handle);

    vk_hand_over(f, w, h);
}

#ifdef _WIN32
// The picture, and its depth and motion when the frontend's temporal
// upscaler takes it, copied on the GPU into textures the frontend's device
// has open: no readback, and nothing awaited here. False: nothing was
// handed over, and the frame goes through host memory
static bool update_video_d3d12_shared(void)
{
    static uint32_t shown_w = 0, shown_h = 0;
    const struct retro_hw_render_interface_d3d12 *frontend = d3d12_video.frontend;
    const D3D12_RESOURCE_STATES input_state =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    xe_d3d12_shared_frame frame;
    xe_upscaler_frame upscaler_frame = {};
    unsigned images = 0;
    uint32_t width = 0, height = 0;
    // Every frame of a frontend that says when it is done with one
    // (interface version 2) goes this way, and those of one with an
    // upscaler; an older frontend's own copy expects the 8-bit picture
    if ((!s_upscaler && !d3d12_video.fenced) || !frontend || d3d12_share.unsupported ||
        !lr_graphics || !lr_graphics->presenter())
        return false;
    const bool upscaler_wanted = upscaler_poll(shown_w, shown_h);
    s_upscaler_runs++;
    const int slot = xe_d3d12_video_slot(&d3d12_video);
    if (slot < 0 ||
        !libretro_d3d12_share_guest_output(lr_graphics->presenter(), &d3d12_share,
            unsigned(slot), frontend->device, frontend->queue, frontend->required_state,
            input_state, upscaler_wanted, &frame, &images, &upscaler_frame, &width, &height)) {
        if (d3d12_share.unsupported && !d3d12_share_said) {
            // Another adapter than Xenia's, or a driver that shares nothing
            d3d12_share_said = true;
            xe_upscaler_control_store(0, 0);
            xe_upscaler_lod_bias_store(0);
            xenia_log(RETRO_LOG_WARN,
                "D3D12: the frontend's device cannot open Xenia's textures (0x%08lx) - frames go through host memory, without temporal upscaling\n",
                (unsigned long)d3d12_share.last_error);
            return false;
        }
        // No picture yet, or a stalled GPU: the frontend shows its last
        core_state.video_cb(NULL, shown_w ? shown_w : 1280, shown_h ? shown_h : 720, 0);
        return true;
    }
    shown_w = width;
    shown_h = height;
    // A picture without depth and motion (a menu, a video, the first
    // frames) is shown as it is
    if (upscaler_wanted && images == XE_D3D12_SHARE_IMAGES &&
        (upscaler_frame.flags & XE_UPSCALER_FRAME_VALID)) {
        static const DXGI_FORMAT formats[2] = {DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT};
        struct retro_hw_upscaler_image inputs[2];
        for (int i = 0; i < 2; i++) {
            inputs[i].image = (uint64_t)(uintptr_t)frame.textures[1 + i];
            inputs[i].view = 0;
            inputs[i].format = (unsigned)formats[i];
            inputs[i].state = (unsigned)input_state;
            inputs[i].width = width;
            inputs[i].height = height;
        }
        upscaler_submit(inputs[0], inputs[1], upscaler_frame);
    } else {
        s_upscaler_shown.known = 0;
    }
    if (xe_d3d12_video_hand_over(&d3d12_video, frame.textures[0], DXGI_FORMAT_R10G10B10A2_UNORM,
            frame.fence, frame.value, width, height, core_state.video_cb))
        xe_d3d12_share_consumed(&d3d12_share, unsigned(slot), frontend->queue);
    return true;
}

static void update_video_d3d12(void)
{
    uint32_t width = 0, height = 0;
    if (!d3d12_hw_render_active) {
        update_video();
        return;
    }
    if (update_video_d3d12_shared())
        return;
    /* Converted from the readback straight into the frame's upload memory. */
    if (lr_graphics && lr_graphics->presenter() &&
        libretro_d3d12_capture_gpu_blit(lr_graphics->presenter(),
            [](void *data, uint32_t w, uint32_t h, size_t *pitch) -> void * {
                return xe_d3d12_video_lend((xe_d3d12_video *)data, w, h, pitch);
            }, &d3d12_video, width, height) &&
        xe_d3d12_video_commit(&d3d12_video, core_state.video_cb))
        return;
    if (width && height)
        core_state.video_cb(NULL, width, height, 0);
    else
        core_state.video_cb(RETRO_HW_FRAME_BUFFER_VALID, 0, 0, 0);
}
#endif /* _WIN32 */

/* ================================================================== */
/*  Xenia lifecycle (C++ internal)                                     */
/* ================================================================== */

#if defined(_WIN32) && defined(_MSC_VER)
// SEH wrapper (no C++ objects on stack).
#pragma warning(push)
#pragma warning(disable: 4611)  // setjmp interaction
static xe::X_STATUS xenia_launch_path_seh(const std::filesystem::path &p) {
    __try {
        return xenia_emulator->LaunchPath(p);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        DWORD code = GetExceptionCode();
        xenia_log(RETRO_LOG_ERROR,
                  "SEH exception in LaunchPath! Code: 0x%08lX\n", code);
        return static_cast<xe::X_STATUS>(0x80000000 | code);
    }
}
#pragma warning(pop)
#else
static xe::X_STATUS xenia_launch_path_seh(const std::filesystem::path &p) {
    return xenia_emulator->LaunchPath(p);
}
#endif

// A profile signed in to the first slot, as many titles ask for one before
// they start: standalone makes them in its UI, the core makes one itself,
// named after the frontend's username, and signs in the first it has after
// system/Xenia-Edge, set in xenia_setup_and_launch
static std::filesystem::path xenia_root;

// Guest swaps and vblanks (command_processor.cc), for the run stats
namespace xe { namespace gpu { extern retro_atomic_size_t g_guest_swaps, g_guest_vblanks; } }
using xe::gpu::g_guest_swaps;
using xe::gpu::g_guest_vblanks;

static void xenia_sign_in(void) {
    // system/Xenia-Edge/xbl_profilename.txt is there to be edited: made with
    // the default name whenever it is missing, never overwritten (NNshi)
    const std::filesystem::path name_file = xenia_root / "xbl_profilename.txt";
    {
        std::error_code ec;
        if (!std::filesystem::exists(name_file, ec)) {
            xe::filesystem::WriteAllText(name_file, "Player\n");
        }
    }
    auto *profiles =
        xenia_emulator->kernel_state()->xam_state()->profile_manager();
    if (profiles->GetProfile(static_cast<uint8_t>(0)))
        return;
    if (profiles->GetAccountCount()) {
        profiles->Login(profiles->GetAccounts()->begin()->first, 0);
        return;
    }
    // The name from system/Xenia-Edge/xbl_profilename.txt, its first line,
    // rather than RetroArch's username (NNshi); "Player" when there is none.
    // A gamertag: letters, digits and single spaces, starting with a letter,
    // 15 at most
    std::string wanted;
    {
        const std::string text = xe::filesystem::ReadAllText(name_file);
        size_t position = 0, length;
        if (const char *line = xe_utf8_next_line(text.data(), text.size(),
                                                 &position, &length, 1))
            wanted.assign(line, length);
    }
    std::string gamertag;
    const char *username = wanted.c_str();
    for (const char *c = username; c && *c && gamertag.size() < 15; ++c) {
        if (isalpha((unsigned char)*c) ||
            (!gamertag.empty() && isdigit((unsigned char)*c)))
            gamertag += *c;
        else if (*c == ' ' && !gamertag.empty() && gamertag.back() != ' ')
            gamertag += ' ';
    }
    while (!gamertag.empty() && gamertag.back() == ' ')
        gamertag.pop_back();
    if (!xe::kernel::xam::ProfileManager::IsGamertagValid(gamertag))
        gamertag = "Player";
    if (profiles->CreateProfile(gamertag, true))
        xenia_log(RETRO_LOG_INFO, "Created profile %s\n", gamertag.c_str());
    else
        xenia_log(RETRO_LOG_WARN, "Could not create a profile\n");
}

static bool xenia_setup_and_launch(const char *path) {
    try {
        namespace fs = std::filesystem;
        // Everything the emulator keeps - its storage, the content (saves,
        // title updates, DLC), caches and its log - in a folder of its own in
        // the system directory, as the other cores do (NNshi); nothing in the
        // frontend's own folder.
        fs::path root    = fs::path(core_state.system_dir) / "Xenia-Edge";
        xenia_root = root;
        fs::path storage = root;
        fs::path content = root / "content";
        fs::path cache   = root / "cache";
        fs::path cmdline = xe::to_path(std::string_view(path));  // RetroArch hands paths over in UTF-8

        std::error_code ec;
        fs::create_directories(cache, ec);
        fs::create_directories(content, ec);
        // The frontend owns diagnostics; no separate file or logging worker.
        if (!s_logging_initialized)
            xe::SetLogCallback(core_state.log_cb ? xenia_log_message : nullptr, nullptr);
        // Nothing in the emulator ends the frontend's process
        xe::SetFatalErrorHandler(xenia_fatal_error);
        if (!s_logging_initialized) {
#ifdef _WIN32
            xe::InitializeWin32App("xenia_libretro");
#else
            xe::InitializeLogging("xenia_libretro");
#endif
            s_logging_initialized = true;
        }
        XELOGI("ParaLLEl Xbox360 libretro core {}, built from commit {}",
               XENIA_LIBRETRO_VERSION, XENIA_LIBRETRO_COMMIT);

        xenia_emulator = std::make_unique<xe::Emulator>(
            cmdline, storage, content, cache);

        xe::X_STATUS status = xenia_emulator->Setup(
            /*require_cpu_backend=*/true,
            /*audio_system_factory=*/
            [](xe::cpu::Processor *processor)
                -> std::unique_ptr<xe::apu::AudioSystem> {
                return std::make_unique<xe::apu::libretro::LibretroAudioSystem>(
                    processor, s_audio_registry);
            },
            /*graphics_system_factory=*/
            []() -> std::unique_ptr<xe::gpu::GraphicsSystem> {
                std::unique_ptr<xe::gpu::GraphicsSystem> gs;
                if (strcmp(core_state.graphics_backend, "vulkan") == 0)
                    gs = std::make_unique<xe::gpu::vulkan::VulkanGraphicsSystem>();
#ifdef _WIN32
                else
                    gs = std::make_unique<xe::gpu::d3d12::D3D12GraphicsSystem>();
#endif
                if (!gs)
                    // Fallback to Vulkan if D3D12 unavailable
                    gs = std::make_unique<xe::gpu::vulkan::VulkanGraphicsSystem>();
                lr_graphics = gs.get();
                return gs;
            },
            /*input_driver_factory=*/
            []() -> std::unique_ptr<xe::hid::InputDriver> {
                auto drv = std::make_unique<xe::hid::libretro_hid::LibretroInputDriver>();
                lr_input_driver = drv.get();
                return drv;
            });

        if (XFAILED(status)) {
            xenia_log(RETRO_LOG_ERROR,
                      "Emulator::Setup failed 0x%08X\n", status);
            xenia_stop_emulator();
            return false;
        }

        // Setup only keeps the factories since upstream split it: graphics,
        // audio and the input drivers are made here, as the standalone app
        // does before it launches a title. Without it a title ran with no
        // graphics system and crashed on its first video call
        // (VdSetGraphicsInterruptCallback, NNshi: a black screen in every
        // game). The GPU uses its own Vulkan device, so the frontend's context
        // is not needed for this yet.
        // The drives the standalone app mounts right after Setup: scratch,
        // cache, cache0/cache1, the memory unit. Without them a game that
        // keeps streams in cache: failed to open them and crashed (NNshi,
        // Forza Horizon 2 at its first race: cache:\replay_stream).
        xenia_emulator->MountStandardDrives();

        status = xenia_emulator->SetupSubsystems();
        if (XFAILED(status)) {
            xenia_log(RETRO_LOG_ERROR,
                      "Emulator::SetupSubsystems failed 0x%08X\n", status);
            xenia_stop_emulator();
            return false;
        }

        xenia_sign_in();

        xenia_log(RETRO_LOG_INFO, "Launching %s\n", path);
        // Patch Manager: the game's module is loaded inside LaunchPath, on
        // this thread, and right before Xenia applies its patches the core
        // lists them for that module's hash and writes the files their
        // options say. Only the title's own module: the system modules
        // loaded after it go by.
        xe::kernel::xam::xam_message_box_notice =
            [](const std::string &title, const std::string &answer) {
                if (!retro_atomic_load_relaxed_int(&s_dialog_notices))
                    return;
                xe_libretro_notice_post(title.c_str(), answer.c_str());
            };
        // No window to ask for another disc in: Disc Control answers
        disc::set_notice([](const char *text) {
            xe_libretro_notice_post(nullptr, text);
        });
        xenia_emulator->set_disc_request(disc::request);
        disc::resume();
        static bool s_patches_listed;
        s_patches_listed = false;
        xe::kernel::before_title_patches =
            [](uint32_t title_id, std::optional<uint64_t> hash) {
                if (s_patches_listed || !title_id)
                    return;
                if (core_state.title_id && title_id != core_state.title_id)
                    return;
                s_patches_listed = true;
                if (!core_state.title_id) {
                    // Not read from the file: the unlock list goes by the
                    // module's title ID from here
                    core_state.title_id = title_id;
                    apply_core_options();
                }
                const bool had = !gamedb::patches().empty();
                if (!gamedb::find_patches(title_id, hash).empty() || had)
                    publish_core_options();
                if (!gamedb::patches().empty())
                    write_patch_files();
            };
        status = xenia_launch_path_seh(xe::to_path(std::string_view(path)));

        if (XFAILED(status)) {
            xenia_log(RETRO_LOG_ERROR,
                      "LaunchPath failed 0x%08X\n", status);
            xenia_stop_emulator();
            return false;
        }

        game_loaded = true;
        return true;

    } catch (const std::exception &e) {
        xenia_log(RETRO_LOG_ERROR, "Exception in setup: %s\n", e.what());
        xenia_stop_emulator();
        return false;
    } catch (...) {
        xenia_log(RETRO_LOG_ERROR, "Unknown exception in setup!\n");
        xenia_stop_emulator();
        return false;
    }
}

// RetroArch's pause (menu, pause key, a window losing focus) just stops
// calling retro_run, while the title's threads kept going on their own, so a
// game had run on by the time it was unpaused (NNshi). When retro_run has not
// come for 100 ms the guest is paused - no guest fiber dispatched, guest time
// standing still - and the next retro_run resumes it.
static std::thread s_pause_watchdog;
static std::mutex s_pause_mutex;
static std::condition_variable s_pause_cv;
static bool s_pause_watchdog_stop = false;
static retro_atomic_int_t s_guest_paused;
static retro_atomic_64_t s_last_run_ms;

static int64_t steady_ms(void) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

static std::mutex s_pause_state_mutex;

static void guest_set_paused(bool paused) {
    // One at a time: the watchdog pausing and retro_run resuming must not
    // land in the scheduler in the opposite order
    std::lock_guard<std::mutex> lock(s_pause_state_mutex);
    if ((retro_atomic_exchange_int(&s_guest_paused, paused) != 0) == paused)
        return;
    // Restore guest time before waking dispatch workers. Freeze it only after
    // requesting the pause, so resumed workers never see a stale paused clock.
    if (!paused) xe::Clock::SetGuestClockPaused(false);
    if (xenia_emulator && xenia_emulator->kernel_state() &&
        xenia_emulator->kernel_state()->guest_scheduler())
        xenia_emulator->kernel_state()->guest_scheduler()->SetPaused(paused);
    if (paused) xe::Clock::SetGuestClockPaused(true);
    xenia_log(RETRO_LOG_INFO, "%s\n", paused ? "paused (no retro_run for 100 ms)" : "resumed");
}

static void pause_watchdog_start(void) {
    retro_atomic_store_release_64(&s_last_run_ms, steady_ms());
    std::lock_guard<std::mutex> lock(s_pause_mutex);
    if (s_pause_watchdog.joinable())
        return;
    s_pause_watchdog_stop = false;
    s_pause_watchdog = std::thread([] {
        std::unique_lock<std::mutex> lock(s_pause_mutex);
        while (!s_pause_watchdog_stop) {
            s_pause_cv.wait_for(lock, std::chrono::milliseconds(25));
            if (!s_pause_watchdog_stop && game_loaded && !retro_atomic_load_acquire_int(&s_guest_paused) &&
                steady_ms() - retro_atomic_load_acquire_64(&s_last_run_ms) > 100)
                guest_set_paused(true);
        }
    });
}

static void pause_watchdog_stop(void) {
    {
        std::lock_guard<std::mutex> lock(s_pause_mutex);
        s_pause_watchdog_stop = true;
    }
    s_pause_cv.notify_all();
    if (s_pause_watchdog.joinable())
        s_pause_watchdog.join();
}

// The emulator only; the frontend's context stays (a reset keeps it).
static void xenia_stop_emulator(void) {
#ifdef _WIN32
    // The shared frames' textures are Xenia's device's: before it goes
    if (!xe_d3d12_share_release(&d3d12_share, XE_D3D12_SHARE_TIMEOUT_MS))
        xenia_log(RETRO_LOG_ERROR, "D3D12: retaining in-flight shared frames after bounded wait\n");
#endif
    // Release all guest disc requests before any worker can be joined.
    disc::release();
    pause_watchdog_stop();
    if (xenia_emulator) {
        // Not paused while it stops: the title's threads have to run out
        guest_set_paused(false);
        // Join workers here, on the frontend thread.
        if (xenia_emulator->is_title_open())
            xenia_emulator->StopTitleThreads();
        xenia_emulator->Shutdown();
        xenia_emulator.reset();
    }
    // Parked guest frames may retain their XThread/fiber owners after kernel
    // teardown. No guest can execute now, but a process-wide exception callback
    // must be detached before the frontend can unload this DLL.
    xe::threading::Fiber::ShutdownStackHandling();
    lr_input_driver = nullptr;
    lr_graphics = nullptr;
    game_loaded = false;
    xe_libretro_clear_title_stop();
}

static void xenia_shutdown(void) {
    xenia_stop_emulator();

    // Clean up Vulkan HW render resources (frontend side)
    if (vk_hw) {
        vkDeviceWaitIdle(vk_hw->device);
        vk_destroy_all_frames();
    }
    vk_hw = nullptr;
    vulkan_hw_render_active = false;
    memset(&vk_current_image, 0, sizeof(vk_current_image));
    libretro_vk_destroy_shared_device();
    s_launch_on_context_reset = false;
    upscaler_unbind();

    // Clean up D3D12 HW render resources
#ifdef _WIN32
    d3d12_context_destroy();
#endif
    d3d12_hw_render_active = false;
    // All producers have stopped; detach the synchronous frontend callback.
    if (s_logging_initialized) {
#ifdef _WIN32
        xe::ShutdownWin32App();
#else
        xe::ShutdownLogging();
#endif
        s_logging_initialized = false;
    }
}

/* Producers must already be stopped before releasing their borrowed registry. */
static void clear_content_audio(void) {
    xe_audio_registry_free(s_audio_registry);
    s_audio_registry = NULL;
    s_audio_channels = 2;
    memset(&s_audio_float, 0, sizeof(s_audio_float));
    memset(&s_audio_multi, 0, sizeof(s_audio_multi));
    xe_audio_cadence_reset(&s_audio_cadence);
}

static bool fail_content_load(void) {
    xenia_shutdown();
    xe_libretro_notice_clear();
    disc::unload();
    clear_content_audio();
    core_state.title_id = 0;
    core_state.game_path[0] = 0;
    if (!gamedb::patches().empty()) {
        gamedb::forget_patches();
        publish_core_options();
    }
    return false;
}

/* ================================================================== */
/*  Libretro API (extern "C")                                          */
/* ================================================================== */
extern "C" {

RETRO_API unsigned retro_api_version(void) {
    return RETRO_API_VERSION;
}

#ifdef _WIN32
// Whether a Direct3D 12 device can be made on the default adapter: the
// Graphics API option is offered, and D3D12 used, only then
static bool d3d12_available(void) {
    static const bool available = SUCCEEDED(D3D12CreateDevice(
        nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr));
    return available;
}
#endif

RETRO_API void retro_set_environment(retro_environment_t cb) {
    core_state.environ_cb = cb;
    disc::set_environment(cb);

    struct retro_log_callback log_cb;
    if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log_cb)) {
        core_state.log_cb = log_cb.log;
    }

    // Publish core options v2
#ifdef _WIN32
    s_hide_graphics_api = !d3d12_available();
#endif
    publish_core_options();

    // Publish input descriptors for 4 Xbox 360 controllers
    static const struct retro_input_descriptor descs[] = {
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "A" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "B" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "X" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Y" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Back" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "LB" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "RB" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "LT" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "RT" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3, "LS" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3, "RS" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "D-Pad Up" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "D-Pad Down" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "D-Pad Left" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-Pad Right" },
        { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Left Stick X" },
        { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Left Stick Y" },
        { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Right Stick X" },
        { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Right Stick Y" },
        { 0 },
    };
    cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)descs);

    const char *dir = nullptr;
    if (cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir) && dir)
        snprintf(core_state.system_dir, sizeof(core_state.system_dir), "%s", dir);
    dir = nullptr;
    if (cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &dir) && dir)
        snprintf(core_state.save_dir, sizeof(core_state.save_dir), "%s", dir);

}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb)      { core_state.video_cb       = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t cb)        { core_state.audio_cb       = cb; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { core_state.audio_batch_cb = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb)            { core_state.input_poll_cb  = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb)          { core_state.input_state_cb = cb; }

RETRO_API void retro_init(void) {
    xe_libretro_notice_clear();
    xe_core_vfs_init(core_state.environ_cb);
    xe_audio_cadence_reset(&s_audio_cadence);
    xenia_log(RETRO_LOG_INFO, "ParaLLEl Xbox360 libretro core %s, built from commit %s\n",
              XENIA_LIBRETRO_VERSION, XENIA_LIBRETRO_COMMIT);
    core_state.audio_sample_rate  = 48000.0;
    s_audio_float = {};
    s_audio_multi = {};
    memset(core_state.graphics_backend, 0, sizeof(core_state.graphics_backend));
    core_state.vblanks_per_run  = 1;
    core_state.fps120           = false;
    core_state.output_fps       = 60.0;
    core_state.audio_enabled    = true;
    core_state.pal_mode         = false;

}

RETRO_API void retro_deinit(void) {
    xenia_shutdown();
    disc::deinit();
    xe_libretro_notice_clear();
    clear_content_audio();
    xe::threading::ShutdownTimerQueue();
    retro_eventcount_thread_cleanup();
}

RETRO_API void retro_get_system_info(struct retro_system_info *info) {
    memset(info, 0, sizeof(*info));
    info->library_name     = "ParaLLEl Xbox360";
    // Upstream's version and this core's commit, as rpcs3-libretro's: which
    // build a tester runs shows in RetroArch itself (NNshi)
    info->library_version  = XENIA_LIBRETRO_VERSION " (libretro core " XENIA_LIBRETRO_COMMIT ")";
    info->need_fullpath    = true;
    info->valid_extensions = "iso|xex|zar|xcp|m3u";
    info->block_extract    = false;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info) {
    memset(info, 0, sizeof(*info));
    info->geometry.base_width   = 1280;
    info->geometry.base_height  = 720;
    // The frame handed over is the guest output at the draw resolution
    // scale, up to 8x; the old fixed 3840x2160 (3x) was below it from 4x on
    unsigned scale = std::max(1, std::min(8, int(cvars::draw_resolution_scale_x)));
    // The frontend's temporal upscaler may choose the scale once the
    // context is there, after this was asked
    if (hw_render_cb.context_type == RETRO_HW_CONTEXT_VULKAN ||
        hw_render_cb.context_type == RETRO_HW_CONTEXT_D3D12)
        scale = std::max(scale, unsigned(XE_UPSCALER_MAX_FACTOR));
    info->geometry.max_width    = 1280 * scale;
    info->geometry.max_height   = 720 * scale;
    info->geometry.aspect_ratio = cvars::widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
    info->timing.fps            = core_state.output_fps > 0 ? core_state.output_fps : 60.0;
    info->timing.sample_rate    = core_state.audio_sample_rate;
}

RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device) {
    if (lr_input_driver)
        lr_input_driver->SetPortDevice(port, device);
}

static struct retro_rumble_interface s_rumble = {};

RETRO_API bool retro_load_game(const struct retro_game_info *info) {
    if (!info || !info->path) {
        xenia_log(RETRO_LOG_ERROR, "No game path supplied\n");
        return false;
    }
    // A failed load may be retried without an intervening unload.
    if (s_audio_registry) {
        fail_content_load();
    }
    // An .m3u is the game's discs; the game starts from its first (or the
    // one Disc Control had in last time), and asks for the others itself
    if (!disc::load(info->path, core_state.game_path, sizeof(core_state.game_path))) {
        xenia_log(RETRO_LOG_ERROR, "No disc listed in %s\n", info->path);
        return fail_content_load();
    }

    // The game's title ID before anything is set up: the unlock list's rate
    // and the output rate RetroArch asks for right after this depend on it.
    // And the unlock list, made when missing.
    gamedb::install_files(xenia_root_dir());
    core_state.title_id = gamedb::title_id_of(xe::to_path(std::string_view(core_state.game_path)));
    xenia_log(RETRO_LOG_INFO, "title ID %08X\n", core_state.title_id);

    // Apply any options set before load
    apply_core_options();

    // Every core option's value, once, as standalone dumps its config: a
    // tester's log then says what the core was asked to do
    {
        xenia_log(RETRO_LOG_INFO, "core options:\n");
        for (const auto *d = option_defs_us; d->key; ++d) {
            const char *value = opt_get(d->key);
            xenia_log(RETRO_LOG_INFO, "  %s = %s\n", d->key,
                      value ? value : "(default)");
        }
    }

    // The backend is the Graphics API option's. Auto, the default, takes the
    // one the frontend's video driver runs when the core has it, so a
    // frontend that may not change its driver is asked for the context it can
    // give; a named backend is asked for whatever the frontend runs, and
    // RetroArch switches its driver to it when it is allowed to. Only
    // Direct3D 12 itself counts as Direct3D 12: d3d11 or gl get Vulkan.
    static_assert(XE_GRAPHICS_CONTEXT_VULKAN == RETRO_HW_CONTEXT_VULKAN &&
                  XE_GRAPHICS_CONTEXT_D3D12 == RETRO_HW_CONTEXT_D3D12,
                  "core_graphics_api.h has the context numbers wrong");
    unsigned frontend_hw = RETRO_HW_CONTEXT_DUMMY;
    // Stores the driver's context also when it returns false, which says the
    // frontend will not switch away from it.
    core_state.environ_cb(RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER,
                          &frontend_hw);
    bool d3d12_usable = false;
#ifdef _WIN32
    d3d12_usable = d3d12_available();
#endif
    const bool use_d3d12 =
        xe_graphics_api_pick(opt_get(XENIA_OPT_GRAPHICS_API),
                             frontend_hw != RETRO_HW_CONTEXT_DUMMY, frontend_hw,
                             d3d12_usable) == XE_GRAPHICS_API_D3D12;
    const unsigned preferred_hw =
        use_d3d12 ? RETRO_HW_CONTEXT_D3D12 : RETRO_HW_CONTEXT_VULKAN;
    strncpy(core_state.graphics_backend,
            use_d3d12 ? XENIA_GRAPHICS_D3D12 : XENIA_GRAPHICS_VULKAN,
            sizeof(core_state.graphics_backend) - 1);
    // Also update the gpu cvar so internal Xenia code stays consistent
    cvars::gpu = core_state.graphics_backend;
    xenia_log(RETRO_LOG_INFO, "Graphics API: %s\n", core_state.graphics_backend);

    // Reject the pixel format before the frontend can create a GPU context.
    enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!core_state.environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt)) {
        xenia_log(RETRO_LOG_ERROR, "XRGB8888 not supported\n");
        return fail_content_load();
    }

    // Audio must be ready if hardware setup invokes context_reset immediately.
    // 5.1 when asked for and the frontend has multi-channel output; asked
    // once, at load, as the frontend wants it
    {
        const char *ch = opt_get(XENIA_OPT_AUDIO_CHANNELS);
        s_audio_multi = {};
        s_audio_float = {};
        s_audio_channels = 2;
        if (ch && strcmp(ch, "5.1") == 0) {
            if (core_state.environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_SAMPLE_BATCH_MULTI, &s_audio_multi) &&
                (s_audio_multi.batch_int16 || s_audio_multi.batch_float))
                s_audio_channels = 6;
            else
                xenia_log(RETRO_LOG_WARN, "audio: the frontend has no multi-channel output, staying stereo\n");
        }
    }
    if (s_audio_channels == 2) {
        retro_audio_sample_float_callback candidate = {};
        if (core_state.environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_SAMPLE_BATCH_FLOAT, &candidate))
            s_audio_float = candidate;
    }
    xe::apu::libretro::LibretroAudioSystem::set_output_channels(s_audio_channels);
    xenia_log(RETRO_LOG_INFO, "audio: %u channels\n", s_audio_channels);

    s_audio_registry = xe_audio_registry_new(s_audio_channels);
    if (!s_audio_registry) {
        xenia_log(RETRO_LOG_ERROR, "Failed to create content audio registry\n");
        return fail_content_load();
    }
    // Request HW render from the frontend.
    memset(&hw_render_cb, 0, sizeof(hw_render_cb));
    hw_render_cb.depth = false;
    hw_render_cb.stencil = false;
    hw_render_cb.bottom_left_origin = false;
    hw_render_cb.cache_context = false;

    if (preferred_hw == RETRO_HW_CONTEXT_VULKAN) {
        hw_render_cb.context_type = RETRO_HW_CONTEXT_VULKAN;
        hw_render_cb.context_reset = vulkan_context_reset;
        hw_render_cb.context_destroy = vulkan_context_destroy;

        if (!core_state.environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render_cb)) {
            xenia_log(RETRO_LOG_ERROR, "Frontend rejected Vulkan hardware rendering\n");
            return fail_content_load();
        } else {
            // Both versions leave device destruction to the frontend. Never
            // retain a callback into this DLL in a cached video context.
            xenia_vk_negotiate_context();
            s_launch_on_context_reset = true;
            // The frontend makes a context for its temporal upscaler only
            // for a core that asked before the context is made: asked here,
            // and again at context_reset for the interface (upscaler_bind)
            const struct retro_hw_render_upscaler_interface *upscaler = nullptr;
            core_state.environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_UPSCALER_INTERFACE,
                                  (void *)&upscaler);
        }
    }
#ifdef _WIN32
    else if (preferred_hw == RETRO_HW_CONTEXT_D3D12) {
        hw_render_cb.context_type = RETRO_HW_CONTEXT_D3D12;
        hw_render_cb.context_reset = d3d12_context_reset;
        hw_render_cb.context_destroy = d3d12_context_destroy;

        if (!core_state.environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw_render_cb)) {
            xenia_log(RETRO_LOG_ERROR, "Frontend rejected D3D12 hardware rendering\n");
            return fail_content_load();
        } else {
            xe_d3d12_video_negotiate(core_state.environ_cb);
            // As with Vulkan: the game starts at context_reset, once the
            // frontend's temporal upscaler has said what it asks for
            s_launch_on_context_reset = true;
            const struct retro_hw_render_upscaler_interface *upscaler = nullptr;
            core_state.environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_UPSCALER_INTERFACE,
                                  (void *)&upscaler);
        }
    }
#endif

    // Acquire rumble interface from the frontend
    s_rumble = {};
    core_state.environ_cb(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE, &s_rumble);

    // The game starts in context_reset: with Vulkan on RetroArch's device,
    // with D3D12 on its adapter
    if (s_launch_on_context_reset)
        return true;
    launch_game();
    return game_loaded ? true : fail_content_load();
}

static void launch_game(void) {
    bool ok = xenia_setup_and_launch(core_state.game_path);

    // Now that the HID driver exists, give it the rumble callback
    if (ok && lr_input_driver && s_rumble.set_rumble_state)
        lr_input_driver->SetRumbleCallback(s_rumble.set_rumble_state);
    if (ok) {
        pause_watchdog_start();
    } else {
        struct retro_message msg = { "Xenia could not start the game - see the log", 600 };
        core_state.environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &msg);
    }
}

RETRO_API void retro_unload_game(void) {
    // The game's patch files as its options leave them (NNshi)
    if (!gamedb::patches().empty())
        write_patch_files();
    disc::release();
    xenia_shutdown();
    xe_libretro_notice_clear();
    disc::unload();
    clear_content_audio();
    core_state.title_id = 0;
    if (!gamedb::patches().empty()) {
        gamedb::forget_patches();
        publish_core_options();
    }
}

RETRO_API unsigned retro_get_region(void) {
    return core_state.pal_mode ? RETRO_REGION_PAL : RETRO_REGION_NTSC;
}

RETRO_API bool retro_load_game_special(unsigned, const struct retro_game_info *, size_t) {
    return false;
}

RETRO_API size_t retro_serialize_size(void) {
    return 0; // Pending complete subsystem capture, validation and restore.
}
RETRO_API bool retro_serialize(void *, size_t) { return false; }
RETRO_API bool retro_unserialize(const void *, size_t) { return false; }

RETRO_API void *retro_get_memory_data(unsigned id) {
    if (!xenia_emulator || !game_loaded) return nullptr;
    if (id == RETRO_MEMORY_SYSTEM_RAM && xenia_emulator->memory())
        return xenia_emulator->memory()->physical_membase();
    return nullptr;
}

RETRO_API size_t retro_get_memory_size(unsigned id) {
    if (id == RETRO_MEMORY_SYSTEM_RAM)
        return 512u * 1024u * 1024u;  // Xbox 360: 512 MB unified
    return 0;
}

// A reset is a close and a load: the emulator is torn down the way unload
// does it and the same game launched again, with the frontend's context
// kept. It did nothing before (NNshi).
RETRO_API void retro_reset(void) {
    if (!xenia_emulator || !core_state.game_path[0])
        return;
    xenia_log(RETRO_LOG_INFO, "reset: relaunching %s\n", core_state.game_path);
    disc::release();
    xenia_stop_emulator();
    disc::resume();
    bool ok = xenia_setup_and_launch(core_state.game_path);
    if (ok) {
        if (lr_input_driver && s_rumble.set_rumble_state)
            lr_input_driver->SetRumbleCallback(s_rumble.set_rumble_state);
        pause_watchdog_start();
    } else {
        xenia_log(RETRO_LOG_ERROR, "reset: relaunch failed\n");
    }
}

// Where retro_run's time goes, once a second in the log, beside what the
// guest did in the same second (NNshi: RR6 at 30 fps where standalone holds
// 60): how often RetroArch calls it and how long it takes, how much of it is
// the GPU capture of the guest's frame, and the guest's swaps and vblanks.
// Diagnostic only.
static struct {
    std::chrono::steady_clock::time_point window_start, last_run;
    uint64_t runs = 0, swaps0 = 0, vblanks0 = 0;
    double run_ms = 0, run_max_ms = 0, gap_max_ms = 0, video_ms = 0, video_max_ms = 0;
} s_run_stats;

static double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

static void run_stats_end(std::chrono::steady_clock::time_point run_start, double video_ms) {
    auto &st = s_run_stats;
    const double ms = ms_since(run_start);
    st.runs++;
    st.run_ms += ms;
    st.run_max_ms = std::max(st.run_max_ms, ms);
    st.video_ms += video_ms;
    st.video_max_ms = std::max(st.video_max_ms, video_ms);
    const double window = std::chrono::duration<double>(std::chrono::steady_clock::now() - st.window_start).count();
    if (window < 1.0)
        return;
    const uint64_t swaps = retro_atomic_load_relaxed_size(&g_guest_swaps);
    const uint64_t vblanks = retro_atomic_load_relaxed_size(&g_guest_vblanks);
    xenia_log(RETRO_LOG_INFO,
              "[run stats] %.2f s: retro_run %llu (avg %.2f ms, max %.2f ms, longest gap %.2f ms); "
              "frame capture avg %.2f ms, max %.2f ms; guest swaps %llu, vblanks %llu\n",
              window, (unsigned long long)st.runs, st.run_ms / st.runs, st.run_max_ms, st.gap_max_ms,
              st.video_ms / st.runs, st.video_max_ms,
              (unsigned long long)(swaps - st.swaps0), (unsigned long long)(vblanks - st.vblanks0));
    st.runs = 0;
    st.run_ms = st.run_max_ms = st.gap_max_ms = st.video_ms = st.video_max_ms = 0;
    st.swaps0 = swaps;
    st.vblanks0 = vblanks;
    st.window_start = std::chrono::steady_clock::now();
}

RETRO_API void retro_run(void) {
  XE_DRAW_SCOPE(XE_DRAW_FRONTEND);
    if (xe_libretro_take_title_stop())
        xenia_stop_emulator();
    {
        xe_notice_view notice;
        if (xe_libretro_notice_acquire(&notice)) {
            struct retro_message msg = { notice.text, 240 };
            core_state.environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &msg);
            xe_libretro_notice_release(&notice);
        }
    }
    // A game its context_reset held back. With D3D12 a frontend that runs
    // without having called it still gets its game
    if (s_launch_on_context_reset &&
        (vulkan_hw_render_active || hw_render_cb.context_type == RETRO_HW_CONTEXT_D3D12))
        launch_pending(true);
    const auto run_start = std::chrono::steady_clock::now();
    if (s_run_stats.window_start == std::chrono::steady_clock::time_point{})
        s_run_stats.window_start = run_start;
    if (s_run_stats.last_run != std::chrono::steady_clock::time_point{})
        s_run_stats.gap_max_ms = std::max(s_run_stats.gap_max_ms,
            std::chrono::duration<double, std::milli>(run_start - s_run_stats.last_run).count());
    s_run_stats.last_run = run_start;

    retro_atomic_store_release_64(&s_last_run_ms, steady_ms());
    if (retro_atomic_load_acquire_int(&s_guest_paused))
        guest_set_paused(false);
    // Input first, so the frame the vblank below starts reads this run's
    // input rather than the last one's
    if (core_state.input_poll_cb) core_state.input_poll_cb();

    // Feed libretro input state into Xenia's HID system
    if (game_loaded && lr_input_driver && core_state.input_state_cb)
        lr_input_driver->UpdateFromLibretro(core_state.input_state_cb, core_state.output_fps);

    if (xenia_emulator && xenia_emulator->kernel_state())
        xenia_emulator->kernel_state()->xam_state()->AdvanceUiNotifications(core_state.output_fps);

    // Frontend calls request guest vblanks, including the unlock multiplier.
    if (game_loaded && lr_graphics)
        for (int i = 0; i < core_state.vblanks_per_run; i++)
            lr_graphics->LibretroVblank();

    // Capture the latest frame via the appropriate video path.

    update_audio();
    const auto video_start = std::chrono::steady_clock::now();
    if (!game_loaded) {
#ifdef _WIN32
        // While the game waits for the upscaler's answer: RetroArch's D3D12
        // driver has none before it was shown a frame that is not a duplicate
        if (!s_launch_on_context_reset || !s_upscaler || !d3d12_hw_render_active ||
            !xe_d3d12_video_blank(&d3d12_video, 1280, 720, core_state.video_cb))
#endif
            core_state.video_cb(nullptr, 1280, 720, 1280 * sizeof(uint32_t));
    }
    else if (vulkan_hw_render_active)
        update_video_vulkan();
#ifdef _WIN32
    else if (d3d12_hw_render_active)
        update_video_d3d12();
#endif
    else
        update_video();
    const double video_ms = ms_since(video_start);

    // React to option changes
    bool vars_updated = false;
    if (core_state.environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE,
                              &vars_updated) && vars_updated) {
        apply_core_options();
    }

    run_stats_end(run_start, video_ms);
}

RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned, bool, const char *) {}

} /* extern "C" */
