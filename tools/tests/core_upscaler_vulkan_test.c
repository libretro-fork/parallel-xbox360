/* The upscaler's capture shaders (upscaler_capture_cs.spv, _ms_cs.spv) run
 * on a Vulkan driver against the same arithmetic in C: the depth copied,
 * the motion through a projective map with jitter, the rectangle and the
 * fill outside it, and the first sample of a multisampled depth. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "libretro/core_upscaler.h"

#define FUNCTIONS(F) \
   F(vkDestroyInstance) F(vkEnumeratePhysicalDevices) \
   F(vkGetPhysicalDeviceFeatures) F(vkGetPhysicalDeviceProperties) \
   F(vkGetPhysicalDeviceQueueFamilyProperties) F(vkGetPhysicalDeviceMemoryProperties) \
   F(vkCreateDevice) F(vkDestroyDevice) F(vkGetDeviceQueue) F(vkCreateBuffer) \
   F(vkDestroyBuffer) F(vkGetBufferMemoryRequirements) F(vkAllocateMemory) \
   F(vkFreeMemory) F(vkBindBufferMemory) F(vkMapMemory) F(vkCreateImage) \
   F(vkDestroyImage) F(vkGetImageMemoryRequirements) F(vkBindImageMemory) \
   F(vkCreateImageView) F(vkDestroyImageView) F(vkCreateShaderModule) \
   F(vkDestroyShaderModule) F(vkCreateDescriptorSetLayout) \
   F(vkDestroyDescriptorSetLayout) F(vkCreatePipelineLayout) \
   F(vkDestroyPipelineLayout) F(vkCreateComputePipelines) F(vkDestroyPipeline) \
   F(vkCreateDescriptorPool) F(vkDestroyDescriptorPool) F(vkAllocateDescriptorSets) \
   F(vkUpdateDescriptorSets) F(vkCreateCommandPool) F(vkDestroyCommandPool) \
   F(vkAllocateCommandBuffers) F(vkBeginCommandBuffer) F(vkEndCommandBuffer) \
   F(vkCmdPipelineBarrier) F(vkCmdBindPipeline) F(vkCmdBindDescriptorSets) \
   F(vkCmdPushConstants) F(vkCmdDispatch) F(vkCmdCopyBufferToImage) \
   F(vkCmdCopyImageToBuffer) F(vkCmdClearDepthStencilImage) F(vkQueueSubmit) \
   F(vkQueueWaitIdle)
#define DECLARE(name) static PFN_##name name##_;
DECLARE(vkCreateInstance)
FUNCTIONS(DECLARE)
static PFN_vkGetInstanceProcAddr get_proc;
static VkInstance instance;
static VkDevice device;
static VkQueue queue;
static VkCommandBuffer cmd;
static VkPhysicalDeviceMemoryProperties memory_properties;

#define W 64
#define H 48
static int failures;
#define CHECK(condition) do { if (!(condition)) { \
   printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)
#define VK(call) do { VkResult vk_result = (call); if (vk_result != VK_SUCCESS) { \
   printf("Vulkan %d at line %d\n", (int)vk_result, __LINE__); exit(1); } } while (0)

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags)
{
   uint32_t i;
   for (i = 0; i < memory_properties.memoryTypeCount; i++)
      if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags)
         return i;
   printf("no memory type\n");
   exit(1);
}

typedef struct image {
   VkImage image;
   VkDeviceMemory memory;
   VkImageView view;
} image;

static void make_image(image *out, VkFormat format, VkImageUsageFlags usage,
    VkSampleCountFlagBits samples, VkImageAspectFlags aspect)
{
   VkImageCreateInfo info;
   VkMemoryRequirements requirements;
   VkMemoryAllocateInfo allocation;
   VkImageViewCreateInfo view;
   memset(&info, 0, sizeof(info));
   info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
   info.imageType = VK_IMAGE_TYPE_2D;
   info.format = format;
   info.extent.width = W; info.extent.height = H; info.extent.depth = 1;
   info.mipLevels = 1; info.arrayLayers = 1;
   info.samples = samples;
   info.usage = usage;
   VK(vkCreateImage_(device, &info, NULL, &out->image));
   vkGetImageMemoryRequirements_(device, out->image, &requirements);
   memset(&allocation, 0, sizeof(allocation));
   allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
   allocation.allocationSize = requirements.size;
   allocation.memoryTypeIndex = memory_type(requirements.memoryTypeBits, 0);
   VK(vkAllocateMemory_(device, &allocation, NULL, &out->memory));
   VK(vkBindImageMemory_(device, out->image, out->memory, 0));
   memset(&view, 0, sizeof(view));
   view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
   view.image = out->image;
   view.viewType = VK_IMAGE_VIEW_TYPE_2D;
   view.format = format;
   view.subresourceRange.aspectMask = aspect;
   view.subresourceRange.levelCount = 1;
   view.subresourceRange.layerCount = 1;
   VK(vkCreateImageView_(device, &view, NULL, &out->view));
}

static void free_image(image *i)
{
   vkDestroyImageView_(device, i->view, NULL);
   vkDestroyImage_(device, i->image, NULL);
   vkFreeMemory_(device, i->memory, NULL);
}

typedef struct buffer {
   VkBuffer buffer;
   VkDeviceMemory memory;
   void *mapped;
} buffer;

static void make_buffer(buffer *out, VkDeviceSize size)
{
   VkBufferCreateInfo info;
   VkMemoryRequirements requirements;
   VkMemoryAllocateInfo allocation;
   memset(&info, 0, sizeof(info));
   info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
   info.size = size;
   info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
   VK(vkCreateBuffer_(device, &info, NULL, &out->buffer));
   vkGetBufferMemoryRequirements_(device, out->buffer, &requirements);
   memset(&allocation, 0, sizeof(allocation));
   allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
   allocation.allocationSize = requirements.size;
   allocation.memoryTypeIndex = memory_type(requirements.memoryTypeBits,
       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
   VK(vkAllocateMemory_(device, &allocation, NULL, &out->memory));
   VK(vkBindBufferMemory_(device, out->buffer, out->memory, 0));
   VK(vkMapMemory_(device, out->memory, 0, VK_WHOLE_SIZE, 0, &out->mapped));
}

static void free_buffer(buffer *b)
{
   vkDestroyBuffer_(device, b->buffer, NULL);
   vkFreeMemory_(device, b->memory, NULL);
}

static void barrier(VkImage target, VkImageAspectFlags aspect, VkImageLayout from,
    VkImageLayout to)
{
   VkImageMemoryBarrier b;
   memset(&b, 0, sizeof(b));
   b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
   b.srcAccessMask = b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
       VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
   b.oldLayout = from; b.newLayout = to;
   b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
   b.image = target;
   b.subresourceRange.aspectMask = aspect;
   b.subresourceRange.levelCount = 1; b.subresourceRange.layerCount = 1;
   vkCmdPipelineBarrier_(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
       VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void begin(void)
{
   VkCommandBufferBeginInfo info;
   memset(&info, 0, sizeof(info));
   info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
   VK(vkBeginCommandBuffer_(cmd, &info));
}

static void submit(void)
{
   VkSubmitInfo info;
   VK(vkEndCommandBuffer_(cmd));
   memset(&info, 0, sizeof(info));
   info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
   info.commandBufferCount = 1;
   info.pCommandBuffers = &cmd;
   VK(vkQueueSubmit_(queue, 1, &info, VK_NULL_HANDLE));
   VK(vkQueueWaitIdle_(queue));
}

static uint32_t *read_file(const char *path, size_t *size)
{
   FILE *file = fopen(path, "rb");
   uint32_t *data;
   long length;
   if (!file) { printf("cannot open %s\n", path); exit(1); }
   fseek(file, 0, SEEK_END); length = ftell(file); fseek(file, 0, SEEK_SET);
   data = (uint32_t *)malloc((size_t)length);
   if (!data || fread(data, 1, (size_t)length, file) != (size_t)length) exit(1);
   fclose(file);
   *size = (size_t)length;
   return data;
}

static float half_to_float(uint16_t h)
{
   const int exponent = (h >> 10) & 31, mantissa = h & 1023;
   double value;
   if (exponent == 0) value = ldexp((double)mantissa, -24);
   else value = ldexp((double)(mantissa + 1024), exponent - 25);
   return (float)((h & 0x8000) ? -value : value);
}

/* The shader's arithmetic. */
static void expect(const xe_upscaler_capture *c, int px, int py, float depth, float *motion)
{
   const float sx = ((float)px + 0.5f) * c->source_scale[0] + c->source_offset[0];
   const float sy = ((float)py + 0.5f) * c->source_scale[1] + c->source_offset[1];
   const float x = sx - c->jitter[0], y = sy - c->jitter[1];
   float then[4];
   int r;
   for (r = 0; r < 4; r++)
      then[r] = c->map[r] * x + c->map[4 + r] * y + c->map[8 + r] * depth + c->map[12 + r];
   motion[0] = motion[1] = 0.f;
   if (then[3] > 0.f)
   {
      motion[0] = (then[0] / then[3] - x) * c->motion_scale[0];
      motion[1] = (then[1] / then[3] - y) * c->motion_scale[1];
   }
}

static float source_depth(int x, int y)
{
   return 0.25f + 0.5f * (float)x / W + 0.125f * (float)y / H;
}

int main(int argc, char **argv)
{
#ifdef _WIN32
   HMODULE loader = LoadLibraryA("vulkan-1.dll");
   FARPROC entry = loader ? GetProcAddress(loader, "vkGetInstanceProcAddr") : NULL;
#else
   void *loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
   void *entry = loader ? dlsym(loader, "vkGetInstanceProcAddr") : NULL;
#endif
   VkApplicationInfo app;
   VkInstanceCreateInfo instance_info;
   VkPhysicalDevice physical[8];
   VkPhysicalDeviceFeatures features, enabled;
   VkPhysicalDeviceProperties properties;
   VkQueueFamilyProperties families[32];
   VkDeviceQueueCreateInfo queue_info;
   VkDeviceCreateInfo device_info;
   VkCommandPoolCreateInfo pool_info;
   VkCommandPool command_pool;
   VkCommandBufferAllocateInfo command_info;
   VkDescriptorSetLayoutBinding bindings[2];
   VkDescriptorSetLayoutCreateInfo layout_info;
   VkDescriptorSetLayout set_layouts[2];
   VkPushConstantRange push;
   VkPipelineLayoutCreateInfo pipeline_layout_info;
   VkPipelineLayout pipeline_layout;
   VkShaderModuleCreateInfo module_info;
   VkShaderModule modules[2];
   VkComputePipelineCreateInfo pipeline_info;
   VkPipeline pipelines[2];
   VkDescriptorPoolSize pool_sizes[2];
   VkDescriptorPoolCreateInfo descriptor_pool_info;
   VkDescriptorPool descriptor_pool;
   VkDescriptorSetAllocateInfo set_info;
   VkDescriptorSet sets[3]; /* source, multisampled source, output */
   VkDescriptorImageInfo image_infos[4];
   VkWriteDescriptorSet writes[4];
   VkBufferImageCopy region;
   VkClearDepthStencilValue clear;
   VkImageSubresourceRange range;
   image depth, depth_ms, out_motion, out_depth;
   buffer upload, read_motion, read_depth;
   xe_upscaler_capture capture;
   xe_upscaler_resolve resolve;
   /* rows: a shift, parallax by depth, and a w that varies over x */
   static const double map[16] = {
      1.0, 0.0, 40.0, 3.0,
      0.0, 1.0, 10.0, -2.0,
      0.0, 0.0, 1.0, 0.0,
      0.001, 0.0, 0.0, 1.0};
   static const double still[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
   float priority = 1.f, motion[2], worst = 0.f;
   uint32_t count, family, i;
   size_t sizes[2];
   uint32_t *code[2];
   const uint16_t *motion_pixels;
   const float *depth_pixels;
   int x, y;

   if (argc != 3) { printf("usage: test capture.spv capture_ms.spv\n"); return 1; }
   if (!entry) { printf("no Vulkan loader\n"); return 1; }
   memcpy(&get_proc, &entry, sizeof(get_proc));
#define LOAD(name) { PFN_vkVoidFunction f = get_proc(instance, #name); memcpy(&name##_, &f, sizeof(f)); \
   if (!name##_) { printf("missing %s\n", #name); return 1; } }
   instance = VK_NULL_HANDLE;
   LOAD(vkCreateInstance)
   memset(&app, 0, sizeof(app));
   app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
   app.apiVersion = VK_API_VERSION_1_0;
   memset(&instance_info, 0, sizeof(instance_info));
   instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
   instance_info.pApplicationInfo = &app;
   VK(vkCreateInstance_(&instance_info, NULL, &instance));
   FUNCTIONS(LOAD)
   count = 8;
   vkEnumeratePhysicalDevices_(instance, &count, physical);
   if (!count) { printf("no Vulkan device\n"); return 1; }
   vkGetPhysicalDeviceFeatures_(physical[0], &features);
   vkGetPhysicalDeviceProperties_(physical[0], &properties);
   printf("device: %s\n", properties.deviceName);
   if (!features.shaderStorageImageExtendedFormats)
   {
      printf("FAIL: no two-channel float storage images on this device: nothing was tested\n");
      return 1;
   }
   count = 32;
   vkGetPhysicalDeviceQueueFamilyProperties_(physical[0], &count, families);
   for (family = 0; family < count; family++)
      if ((families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) &&
          (families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
         break;
   if (family == count) return 1;
   vkGetPhysicalDeviceMemoryProperties_(physical[0], &memory_properties);
   memset(&queue_info, 0, sizeof(queue_info));
   queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
   queue_info.queueFamilyIndex = family;
   queue_info.queueCount = 1;
   queue_info.pQueuePriorities = &priority;
   memset(&enabled, 0, sizeof(enabled));
   enabled.shaderStorageImageExtendedFormats = VK_TRUE;
   memset(&device_info, 0, sizeof(device_info));
   device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
   device_info.queueCreateInfoCount = 1;
   device_info.pQueueCreateInfos = &queue_info;
   device_info.pEnabledFeatures = &enabled;
   VK(vkCreateDevice_(physical[0], &device_info, NULL, &device));
   vkGetDeviceQueue_(device, family, 0, &queue);
   memset(&pool_info, 0, sizeof(pool_info));
   pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
   pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
   pool_info.queueFamilyIndex = family;
   VK(vkCreateCommandPool_(device, &pool_info, NULL, &command_pool));
   memset(&command_info, 0, sizeof(command_info));
   command_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
   command_info.commandPool = command_pool;
   command_info.commandBufferCount = 1;
   VK(vkAllocateCommandBuffers_(device, &command_info, &cmd));

   make_image(&depth, VK_FORMAT_D32_SFLOAT,
       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
   make_image(&depth_ms, VK_FORMAT_D32_SFLOAT,
       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
   make_image(&out_motion, VK_FORMAT_R16G16_SFLOAT,
       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
       VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
   make_image(&out_depth, VK_FORMAT_R32_SFLOAT,
       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
       VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
   make_buffer(&upload, W * H * 4);
   make_buffer(&read_motion, W * H * 4);
   make_buffer(&read_depth, W * H * 4);

   /* The layouts as the core has them: the render target's set (depth,
    * stencil) and the two output images. */
   memset(bindings, 0, sizeof(bindings));
   for (i = 0; i < 2; i++)
   {
      bindings[i].binding = i;
      bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      bindings[i].descriptorCount = 1;
      bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
   }
   memset(&layout_info, 0, sizeof(layout_info));
   layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
   layout_info.bindingCount = 2;
   layout_info.pBindings = bindings;
   VK(vkCreateDescriptorSetLayout_(device, &layout_info, NULL, &set_layouts[0]));
   for (i = 0; i < 2; i++)
   {
      bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
   }
   VK(vkCreateDescriptorSetLayout_(device, &layout_info, NULL, &set_layouts[1]));
   push.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
   push.offset = 0;
   push.size = sizeof(capture);
   memset(&pipeline_layout_info, 0, sizeof(pipeline_layout_info));
   pipeline_layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
   pipeline_layout_info.setLayoutCount = 2;
   pipeline_layout_info.pSetLayouts = set_layouts;
   pipeline_layout_info.pushConstantRangeCount = 1;
   pipeline_layout_info.pPushConstantRanges = &push;
   VK(vkCreatePipelineLayout_(device, &pipeline_layout_info, NULL, &pipeline_layout));
   for (i = 0; i < 2; i++)
   {
      code[i] = read_file(argv[1 + i], &sizes[i]);
      memset(&module_info, 0, sizeof(module_info));
      module_info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
      module_info.codeSize = sizes[i];
      module_info.pCode = code[i];
      VK(vkCreateShaderModule_(device, &module_info, NULL, &modules[i]));
      memset(&pipeline_info, 0, sizeof(pipeline_info));
      pipeline_info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
      pipeline_info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      pipeline_info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
      pipeline_info.stage.module = modules[i];
      pipeline_info.stage.pName = "main";
      pipeline_info.layout = pipeline_layout;
      VK(vkCreateComputePipelines_(device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipelines[i]));
   }
   pool_sizes[0].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; pool_sizes[0].descriptorCount = 4;
   pool_sizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; pool_sizes[1].descriptorCount = 2;
   memset(&descriptor_pool_info, 0, sizeof(descriptor_pool_info));
   descriptor_pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
   descriptor_pool_info.maxSets = 3;
   descriptor_pool_info.poolSizeCount = 2;
   descriptor_pool_info.pPoolSizes = pool_sizes;
   VK(vkCreateDescriptorPool_(device, &descriptor_pool_info, NULL, &descriptor_pool));
   memset(&set_info, 0, sizeof(set_info));
   set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
   set_info.descriptorPool = descriptor_pool;
   set_info.descriptorSetCount = 1;
   set_info.pSetLayouts = &set_layouts[0];
   VK(vkAllocateDescriptorSets_(device, &set_info, &sets[0]));
   VK(vkAllocateDescriptorSets_(device, &set_info, &sets[1]));
   set_info.pSetLayouts = &set_layouts[1];
   VK(vkAllocateDescriptorSets_(device, &set_info, &sets[2]));
   memset(image_infos, 0, sizeof(image_infos));
   memset(writes, 0, sizeof(writes));
   image_infos[0].imageView = depth.view;
   image_infos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
   image_infos[1].imageView = depth_ms.view;
   image_infos[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
   image_infos[2].imageView = out_motion.view;
   image_infos[2].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
   image_infos[3].imageView = out_depth.view;
   image_infos[3].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
   for (i = 0; i < 4; i++)
   {
      writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[i].dstSet = sets[i < 2 ? i : 2];
      writes[i].dstBinding = i == 3 ? 1 : 0;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      writes[i].pImageInfo = &image_infos[i];
   }
   vkUpdateDescriptorSets_(device, 4, writes, 0, NULL);

   /* depth: a ramp in the plain image, 0.75 in the multisampled one */
   for (y = 0; y < H; y++)
      for (x = 0; x < W; x++)
         ((float *)upload.mapped)[y * W + x] = source_depth(x, y);
   memset(&region, 0, sizeof(region));
   region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
   region.imageSubresource.layerCount = 1;
   region.imageExtent.width = W; region.imageExtent.height = H; region.imageExtent.depth = 1;
   memset(&range, 0, sizeof(range));
   range.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; range.levelCount = 1; range.layerCount = 1;
   clear.depth = 0.75f; clear.stencil = 0;
   begin();
   barrier(depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
   barrier(depth_ms.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
   vkCmdCopyBufferToImage_(cmd, upload.buffer, depth.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
   vkCmdClearDepthStencilImage_(cmd, depth_ms.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
   barrier(depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
   barrier(depth_ms.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
   barrier(out_motion.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
   barrier(out_depth.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
   submit();
   region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
   motion_pixels = (const uint16_t *)read_motion.mapped;
   depth_pixels = (const float *)read_depth.mapped;

#define RUN(pipeline_index, source_set) \
   begin(); \
   vkCmdBindPipeline_(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[pipeline_index]); \
   { VkDescriptorSet bound[2]; bound[0] = sets[source_set]; bound[1] = sets[2]; \
     vkCmdBindDescriptorSets_(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 2, bound, 0, NULL); } \
   vkCmdPushConstants_(cmd, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(capture), &capture); \
   vkCmdDispatch_(cmd, ((capture.flags & XE_UPSCALER_CAPTURE_FILL ? W : capture.rect[2] - capture.rect[0]) + 7) / 8, \
       ((capture.flags & XE_UPSCALER_CAPTURE_FILL ? H : capture.rect[3] - capture.rect[1]) + 7) / 8, 1); \
   barrier(out_motion.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL); \
   barrier(out_depth.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL); \
   vkCmdCopyImageToBuffer_(cmd, out_motion.image, VK_IMAGE_LAYOUT_GENERAL, read_motion.buffer, 1, &region); \
   vkCmdCopyImageToBuffer_(cmd, out_depth.image, VK_IMAGE_LAYOUT_GENERAL, read_depth.buffer, 1, &region); \
   submit();

   /* 1: a rectangle of the picture, the rest filled. The render target is
    * the output's size at 1x, a picture of W x H. */
   memset(&resolve, 0, sizeof(resolve));
   resolve.x0 = 8; resolve.y0 = 8; resolve.x1 = 56; resolve.y1 = 40;
   resolve.picture_width = W; resolve.picture_height = H;
   resolve.scale_x = resolve.scale_y = 1;
   resolve.source_width = W; resolve.source_height = H;
   resolve.output_width = W; resolve.output_height = H;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, 0.3f, -0.2f,
       XE_UPSCALER_CAPTURE_FILL, 1.f, NULL, NULL));
   RUN(0, 0)
   for (y = 0; y < H; y++)
      for (x = 0; x < W; x++)
      {
         const float mx = half_to_float(motion_pixels[(y * W + x) * 2]);
         const float my = half_to_float(motion_pixels[(y * W + x) * 2 + 1]);
         if (x >= 8 && x < 56 && y >= 8 && y < 40)
         {
            float error;
            expect(&capture, x, y, source_depth(x, y), motion);
            error = (float)fabs(mx - motion[0]);
            if ((float)fabs(my - motion[1]) > error) error = (float)fabs(my - motion[1]);
            if (error > worst) worst = error;
            CHECK(depth_pixels[y * W + x] == source_depth(x, y));
         }
         else
            CHECK(mx == 0.f && my == 0.f && depth_pixels[y * W + x] == 1.f);
      }
   printf("plain: worst motion error %.4f px (half floats)\n", worst);
   /* (motion of some tens of pixels in a half float: a 32nd of a pixel) */
   CHECK(worst < 0.04f);
   expect(&capture, 30, 20, source_depth(30, 20), motion);
   CHECK(fabs(motion[0]) > 10.0 && fabs(motion[1]) > 1.0);

   /* 2: another rectangle without the fill: the first stays around it */
   resolve.x0 = 0; resolve.y0 = 0; resolve.x1 = 16; resolve.y1 = 16;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, still, 0.f, 0.f, 0, 0.f, NULL, NULL));
   RUN(0, 0)
   CHECK(motion_pixels[(4 * W + 4) * 2] == 0 && depth_pixels[4 * W + 4] == source_depth(4, 4));
   CHECK(depth_pixels[20 * W + 4] == 1.f);
   CHECK(depth_pixels[20 * W + 30] == source_depth(30, 20) && motion_pixels[(20 * W + 30) * 2] != 0);

   /* 3: a multisampled depth, a window offset and twice the scale */
   resolve.x0 = 0; resolve.y0 = H / 4; resolve.x1 = W / 2; resolve.y1 = H / 2;
   resolve.window_y = -(H / 4);
   resolve.picture_width = W / 2; resolve.picture_height = H / 2;
   resolve.scale_x = resolve.scale_y = 2;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, -0.4f, 0.1f,
       XE_UPSCALER_CAPTURE_FILL, 0.f, NULL, NULL));
   CHECK(capture.rect[1] == H / 2 && capture.rect[3] == H);
   RUN(1, 1)
   worst = 0.f;
   for (y = 0; y < H; y++)
      for (x = 0; x < W; x++)
      {
         const float mx = half_to_float(motion_pixels[(y * W + x) * 2]);
         const float my = half_to_float(motion_pixels[(y * W + x) * 2 + 1]);
         if (y >= H / 2)
         {
            float error;
            expect(&capture, x, y, 0.75f, motion);
            error = (float)fabs(mx - motion[0]);
            if ((float)fabs(my - motion[1]) > error) error = (float)fabs(my - motion[1]);
            if (error > worst) worst = error;
            CHECK(depth_pixels[y * W + x] == 0.75f);
         }
         else
            CHECK(mx == 0.f && my == 0.f && depth_pixels[y * W + x] == 0.f);
      }
   printf("multisampled: worst motion error %.4f px\n", worst);
   CHECK(worst < 0.04f);

   /* 4: which way it goes, in numbers: from where a surface is to where it
    * was (libretro.h, motion_vectors). All moved right by 2 and up by 3. */
   {
      double moved[16];
      memcpy(moved, still, sizeof(moved));
      moved[3] = -2.0; moved[7] = 3.0;
      resolve.x0 = resolve.y0 = 0; resolve.x1 = W; resolve.y1 = H;
      resolve.window_y = 0;
      resolve.picture_width = W; resolve.picture_height = H;
      resolve.scale_x = resolve.scale_y = 1;
      CHECK(xe_upscaler_capture_setup(&capture, &resolve, moved, 0.f, 0.f,
          XE_UPSCALER_CAPTURE_FILL, 1.f, NULL, NULL));
      RUN(0, 0)
      CHECK(half_to_float(motion_pixels[(4 * W + 4) * 2 + 0]) == -2.f && half_to_float(motion_pixels[(4 * W + 4) * 2 + 1]) == 3.f);
      CHECK(half_to_float(motion_pixels[(20 * W + 30) * 2 + 0]) == -2.f && half_to_float(motion_pixels[(20 * W + 30) * 2 + 1]) == 3.f);
   }

   for (i = 0; i < 2; i++)
   {
      vkDestroyPipeline_(device, pipelines[i], NULL);
      vkDestroyShaderModule_(device, modules[i], NULL);
      free(code[i]);
   }
   vkDestroyDescriptorPool_(device, descriptor_pool, NULL);
   vkDestroyPipelineLayout_(device, pipeline_layout, NULL);
   vkDestroyDescriptorSetLayout_(device, set_layouts[0], NULL);
   vkDestroyDescriptorSetLayout_(device, set_layouts[1], NULL);
   free_buffer(&upload); free_buffer(&read_motion); free_buffer(&read_depth);
   free_image(&depth); free_image(&depth_ms); free_image(&out_motion); free_image(&out_depth);
   vkDestroyCommandPool_(device, command_pool, NULL);
   vkDestroyDevice_(device, NULL);
   vkDestroyInstance_(instance, NULL);
   if (failures) { printf("%d failure(s)\n", failures); return 1; }
   printf("upscaler capture shaders: all passed\n");
   return 0;
}
