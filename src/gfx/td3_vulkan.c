#define VK_USE_PLATFORM_WAYLAND_KHR
#include "gfx/td3_vulkan.h"

#include "core/td3_mem.h"
#include "doc/td3_image.h"

#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TD3_MAX_FRAMES_IN_FLIGHT 2u
#define TD3_MAX_LINE_VERTS       16384u
#define TD3_MAX_POINT_VERTS      65536u
#define TD3_MAX_RECT_VERTS       131072u
#define TD3_MAX_TEXT_VERTS       524288u
#define TD3_MAX_IMG_CACHE        64u
#define TD3_MAX_IMG_QUADS        256u

typedef struct td3_vk_tex_slot {
    char path[1024];
    bool occupied;
    bool failed;
    uint64_t last_frame;
    VkImage image;
    VkDeviceMemory mem;
    VkImageView view;
    VkDescriptorSet ds;
} td3_vk_tex_slot;

typedef struct td3_buffer {
    VkBuffer buf;
    VkDeviceMemory mem;
    void *mapped;
    VkDeviceSize size;
} td3_buffer;

struct td3_vulkan {
    VkInstance instance;
    VkSurfaceKHR surface;
    VkPhysicalDevice phys_dev;
    VkDevice device;
    uint32_t graphics_family;
    uint32_t present_family;
    VkQueue graphics_queue;
    VkQueue present_queue;

    VkSwapchainKHR swapchain;
    VkFormat swap_format;
    VkExtent2D swap_extent;
    uint32_t swap_image_count;
    VkImage *swap_images;
    VkImageView *swap_views;

    VkImage depth_image;
    VkDeviceMemory depth_mem;
    VkImageView depth_view;
    VkFormat depth_format;

    VkRenderPass render_pass;
    VkFramebuffer *framebuffers;

    VkCommandPool cmd_pool;
    VkCommandBuffer cmd_bufs[TD3_MAX_FRAMES_IN_FLIGHT];

    VkDescriptorSetLayout tex_ds_layout;
    VkDescriptorPool ds_pool;
    VkDescriptorSet tex_ds;

    VkPipelineLayout line_pipe_layout;
    VkPipeline line_pipeline;
    VkPipeline point_pipeline;
    VkPipeline tri3d_pipeline;
    VkPipeline tri2d_pipeline;

    VkPipelineLayout text_pipe_layout;
    VkPipeline text_pipeline;
    VkPipeline text3d_pipeline;
    VkPipeline image2d_pipeline;
    VkPipeline image3d_pipeline;

    VkImage atlas_image;
    VkDeviceMemory atlas_mem;
    VkImageView atlas_view;
    VkSampler atlas_sampler;
    uint32_t atlas_size;

    uint64_t tex_frame_counter;
    td3_vk_tex_slot img_cache[TD3_MAX_IMG_CACHE];

    td3_buffer line_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer point_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer rect3d_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer text3d_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer doc2d_rect_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer doc2d_text_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer rect2d_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer text2d_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer img3d_vb[TD3_MAX_FRAMES_IN_FLIGHT];
    td3_buffer img2d_vb[TD3_MAX_FRAMES_IN_FLIGHT];

    VkSemaphore img_avail[TD3_MAX_FRAMES_IN_FLIGHT];
    VkSemaphore render_done[TD3_MAX_FRAMES_IN_FLIGHT];
    VkFence in_flight[TD3_MAX_FRAMES_IN_FLIGHT];
    uint32_t frame_idx;
};

static uint32_t find_mem_type(VkPhysicalDevice pd, uint32_t type_filter, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((type_filter & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return UINT32_MAX;
}

static bool alloc_image_mem_with_fallback(
    td3_vulkan *vk,
    VkImage image,
    VkDeviceMemory *out_mem,
    VkResult *out_res
) {
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(vk->device, image, &mr);

    VkResult last_res = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    uint32_t dev_idx = find_mem_type(vk->phys_dev, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (dev_idx != UINT32_MAX) {
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = dev_idx,
        };
        last_res = vkAllocateMemory(vk->device, &mai, NULL, out_mem);
        if (last_res == VK_SUCCESS) {
            return true;
        }
    }

    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(vk->phys_dev, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if (i == dev_idx || !(mr.memoryTypeBits & (1u << i))) {
            continue;
        }
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = mr.size,
            .memoryTypeIndex = i,
        };
        last_res = vkAllocateMemory(vk->device, &mai, NULL, out_mem);
        if (last_res == VK_SUCCESS) {
            return true;
        }
    }

    if (out_res) *out_res = last_res;
    return false;
}

static bool create_buffer(
    td3_vulkan *vk,
    VkDeviceSize size,
    VkBufferUsageFlags usage,
    VkMemoryPropertyFlags props,
    bool map_persistent,
    td3_buffer *out
) {
    memset(out, 0, sizeof(*out));
    out->size = size;

    VkBufferCreateInfo bci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(vk->device, &bci, NULL, &out->buf) != VK_SUCCESS) {
        return false;
    }

    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(vk->device, out->buf, &mr);
    uint32_t mem_idx = find_mem_type(vk->phys_dev, mr.memoryTypeBits, props);
    if (mem_idx == UINT32_MAX) {
        return false;
    }

    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = mr.size,
        .memoryTypeIndex = mem_idx,
    };
    if (vkAllocateMemory(vk->device, &mai, NULL, &out->mem) != VK_SUCCESS) {
        return false;
    }
    if (vkBindBufferMemory(vk->device, out->buf, out->mem, 0) != VK_SUCCESS) {
        return false;
    }
    if (map_persistent) {
        if (vkMapMemory(vk->device, out->mem, 0, size, 0, &out->mapped) != VK_SUCCESS) {
            return false;
        }
    }
    return true;
}

static void destroy_buffer(td3_vulkan *vk, td3_buffer *b) {
    if (b->mapped) {
        vkUnmapMemory(vk->device, b->mem);
        b->mapped = NULL;
    }
    if (b->buf) {
        vkDestroyBuffer(vk->device, b->buf, NULL);
        b->buf = VK_NULL_HANDLE;
    }
    if (b->mem) {
        vkFreeMemory(vk->device, b->mem, NULL);
        b->mem = VK_NULL_HANDLE;
    }
}

static VkShaderModule load_shader_module(td3_vulkan *vk, const char *dir, const char *name) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/%s.spv", dir, name);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return VK_NULL_HANDLE;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "td3_vk: failed to open shader %s\n", path);
        return VK_NULL_HANDLE;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return VK_NULL_HANDLE;
    }
    uint8_t *code = (uint8_t *)td3_alloc((size_t)sz);
    size_t got = fread(code, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        td3_free(code);
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo smci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = (size_t)sz,
        .pCode = (const uint32_t *)code,
    };
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(vk->device, &smci, NULL, &mod) != VK_SUCCESS) {
        mod = VK_NULL_HANDLE;
    }
    td3_free(code);
    return mod;
}

static bool create_instance(td3_vulkan *vk) {
    const char *exts[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
    };
    const char *val_layer = "VK_LAYER_KHRONOS_validation";
    const char *layers[1] = {val_layer};
    uint32_t layer_count = 0;
    const char *env_val = getenv("TD3_VK_VALIDATION");
    if (env_val && strcmp(env_val, "1") == 0) {
        uint32_t lc = 0;
        if (vkEnumerateInstanceLayerProperties(&lc, NULL) == VK_SUCCESS && lc > 0) {
            VkLayerProperties *lp = (VkLayerProperties *)td3_alloc(lc * sizeof(*lp));
            if (vkEnumerateInstanceLayerProperties(&lc, lp) == VK_SUCCESS) {
                for (uint32_t i = 0; i < lc; ++i) {
                    if (strcmp(lp[i].layerName, val_layer) == 0) {
                        layer_count = 1;
                        fprintf(stderr, "td3_vk: enabling %s\n", val_layer);
                        break;
                    }
                }
            }
            td3_free(lp);
        }
    }
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "td3",
        .applicationVersion = VK_MAKE_VERSION(0, 1, 0),
        .pEngineName = "td3",
        .engineVersion = VK_MAKE_VERSION(0, 1, 0),
        .apiVersion = VK_API_VERSION_1_2,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .enabledLayerCount = layer_count,
        .ppEnabledLayerNames = (layer_count > 0) ? layers : NULL,
        .enabledExtensionCount = 2,
        .ppEnabledExtensionNames = exts,
    };
    VkResult res = vkCreateInstance(&ici, NULL, &vk->instance);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkCreateInstance failed (%d)\n", (int)res);
        return false;
    }
    return true;
}

static bool pick_device(td3_vulkan *vk) {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(vk->instance, &count, NULL);
    if (count == 0) {
        return false;
    }
    VkPhysicalDevice *devs = (VkPhysicalDevice *)td3_alloc(count * sizeof(*devs));
    vkEnumeratePhysicalDevices(vk->instance, &count, devs);

    bool found = false;
    int best_score = -1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &qcount, NULL);
        VkQueueFamilyProperties *qprops = (VkQueueFamilyProperties *)td3_alloc(qcount * sizeof(*qprops));
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &qcount, qprops);

        uint32_t gf = UINT32_MAX;
        uint32_t pf = UINT32_MAX;
        for (uint32_t q = 0; q < qcount; ++q) {
            if (qprops[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                gf = q;
            }
            VkBool32 sup = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(devs[i], q, vk->surface, &sup);
            if (sup) {
                pf = q;
            }
            if (gf != UINT32_MAX && pf != UINT32_MAX) {
                break;
            }
        }
        td3_free(qprops);

        if (gf == UINT32_MAX || pf == UINT32_MAX) {
            continue;
        }
        VkPhysicalDeviceProperties dp;
        vkGetPhysicalDeviceProperties(devs[i], &dp);
        int score = 1;
        if (dp.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 3;
        else if (dp.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 2;

        if (score > best_score) {
            best_score = score;
            vk->phys_dev = devs[i];
            vk->graphics_family = gf;
            vk->present_family = pf;
            found = true;
        }
    }
    td3_free(devs);
    return found;
}

static bool create_device(td3_vulkan *vk) {
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qcis[2];
    uint32_t qci_count = 0;
    qcis[qci_count++] = (VkDeviceQueueCreateInfo){
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = vk->graphics_family,
        .queueCount = 1,
        .pQueuePriorities = &prio,
    };
    if (vk->present_family != vk->graphics_family) {
        qcis[qci_count++] = (VkDeviceQueueCreateInfo){
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .queueFamilyIndex = vk->present_family,
            .queueCount = 1,
            .pQueuePriorities = &prio,
        };
    }

    const char *exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = qci_count,
        .pQueueCreateInfos = qcis,
        .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = exts,
    };
    if (vkCreateDevice(vk->phys_dev, &dci, NULL, &vk->device) != VK_SUCCESS) {
        return false;
    }
    vkGetDeviceQueue(vk->device, vk->graphics_family, 0, &vk->graphics_queue);
    vkGetDeviceQueue(vk->device, vk->present_family, 0, &vk->present_queue);
    return true;
}

static bool create_depth_resources(td3_vulkan *vk) {
    vk->depth_format = VK_FORMAT_D32_SFLOAT;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = vk->depth_format,
        .extent = {vk->swap_extent.width, vk->swap_extent.height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkResult res = vkCreateImage(vk->device, &ici, NULL, &vk->depth_image);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: depth vkCreateImage failed (%d) for %ux%u\n",
                (int)res, vk->swap_extent.width, vk->swap_extent.height);
        return false;
    }
    if (!alloc_image_mem_with_fallback(vk, vk->depth_image, &vk->depth_mem, &res)) {
        fprintf(stderr, "td3_vk: depth vkAllocateMemory failed (%d) for %ux%u\n",
                (int)res, vk->swap_extent.width, vk->swap_extent.height);
        return false;
    }
    res = vkBindImageMemory(vk->device, vk->depth_image, vk->depth_mem, 0);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: depth vkBindImageMemory failed (%d) for %ux%u\n",
                (int)res, vk->swap_extent.width, vk->swap_extent.height);
        return false;
    }

    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = vk->depth_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = vk->depth_format,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
    res = vkCreateImageView(vk->device, &ivci, NULL, &vk->depth_view);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: depth vkCreateImageView failed (%d) for %ux%u\n",
                (int)res, vk->swap_extent.width, vk->swap_extent.height);
        return false;
    }
    return true;
}

static void destroy_swapchain_attachments(td3_vulkan *vk) {
    if (vk->framebuffers) {
        for (uint32_t i = 0; i < vk->swap_image_count; ++i) {
            if (vk->framebuffers[i]) vkDestroyFramebuffer(vk->device, vk->framebuffers[i], NULL);
        }
        td3_free(vk->framebuffers);
        vk->framebuffers = NULL;
    }
    if (vk->depth_view) { vkDestroyImageView(vk->device, vk->depth_view, NULL); vk->depth_view = VK_NULL_HANDLE; }
    if (vk->depth_image) { vkDestroyImage(vk->device, vk->depth_image, NULL); vk->depth_image = VK_NULL_HANDLE; }
    if (vk->depth_mem) { vkFreeMemory(vk->device, vk->depth_mem, NULL); vk->depth_mem = VK_NULL_HANDLE; }
    if (vk->swap_views) {
        for (uint32_t i = 0; i < vk->swap_image_count; ++i) {
            if (vk->swap_views[i]) vkDestroyImageView(vk->device, vk->swap_views[i], NULL);
        }
        td3_free(vk->swap_views);
        vk->swap_views = NULL;
    }
    if (vk->swap_images) {
        td3_free(vk->swap_images);
        vk->swap_images = NULL;
    }
    vk->swap_image_count = 0;
}

static void destroy_swapchain_resources(td3_vulkan *vk) {
    destroy_swapchain_attachments(vk);
    if (vk->swapchain) {
        vkDestroySwapchainKHR(vk->device, vk->swapchain, NULL);
        vk->swapchain = VK_NULL_HANDLE;
    }
}

static bool create_swapchain_and_fbs(td3_vulkan *vk, uint32_t fb_w, uint32_t fb_h, VkSwapchainKHR old_sc) {
    VkSurfaceCapabilitiesKHR caps;
    VkResult cap_res = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->phys_dev, vk->surface, &caps);
    if (cap_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed (%d)\n", (int)cap_res);
        if (old_sc) vkDestroySwapchainKHR(vk->device, old_sc, NULL);
        return false;
    }

    uint32_t fmt_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(vk->phys_dev, vk->surface, &fmt_count, NULL);
    if (fmt_count == 0) {
        fprintf(stderr, "td3_vk: no surface formats available\n");
        if (old_sc) vkDestroySwapchainKHR(vk->device, old_sc, NULL);
        return false;
    }
    VkSurfaceFormatKHR *fmts = (VkSurfaceFormatKHR *)td3_alloc(fmt_count * sizeof(*fmts));
    vkGetPhysicalDeviceSurfaceFormatsKHR(vk->phys_dev, vk->surface, &fmt_count, fmts);

    VkSurfaceFormatKHR chosen = fmts[0];
    for (uint32_t i = 0; i < fmt_count; ++i) {
        if (fmts[i].format == VK_FORMAT_B8G8R8A8_SRGB &&
            fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = fmts[i];
            break;
        }
    }
    td3_free(fmts);

    VkExtent2D extent = {fb_w, fb_h};
    if (caps.currentExtent.width != UINT32_MAX &&
        caps.currentExtent.width > 0 &&
        caps.currentExtent.height > 0) {
        extent = caps.currentExtent;
    } else {
        if (extent.width < caps.minImageExtent.width) extent.width = caps.minImageExtent.width;
        if (extent.width > caps.maxImageExtent.width) extent.width = caps.maxImageExtent.width;
        if (extent.height < caps.minImageExtent.height) extent.height = caps.minImageExtent.height;
        if (extent.height > caps.maxImageExtent.height) extent.height = caps.maxImageExtent.height;
    }
    if (extent.width == 0 || extent.height == 0) {
        if (old_sc) vkDestroySwapchainKHR(vk->device, old_sc, NULL);
        vk->swap_extent = (VkExtent2D){0, 0};
        return true;
    }

    uint32_t img_count = caps.minImageCount + 1u;
    if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) {
        img_count = caps.maxImageCount;
    }

    uint32_t qfs[2] = {vk->graphics_family, vk->present_family};
    VkSwapchainCreateInfoKHR sci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = vk->surface,
        .minImageCount = img_count,
        .imageFormat = chosen.format,
        .imageColorSpace = chosen.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = (vk->graphics_family == vk->present_family)
            ? VK_SHARING_MODE_EXCLUSIVE
            : VK_SHARING_MODE_CONCURRENT,
        .queueFamilyIndexCount = (vk->graphics_family == vk->present_family) ? 0u : 2u,
        .pQueueFamilyIndices = (vk->graphics_family == vk->present_family) ? NULL : qfs,
        .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
        .oldSwapchain = old_sc,
    };
    VkResult sc_res = vkCreateSwapchainKHR(vk->device, &sci, NULL, &vk->swapchain);
    if (old_sc) {
        vkDestroySwapchainKHR(vk->device, old_sc, NULL);
    }
    if (sc_res == VK_ERROR_OUT_OF_DEVICE_MEMORY && old_sc != VK_NULL_HANDLE) {
        sci.oldSwapchain = VK_NULL_HANDLE;
        sc_res = vkCreateSwapchainKHR(vk->device, &sci, NULL, &vk->swapchain);
    }
    if (sc_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkCreateSwapchainKHR failed (%d) for %ux%u\n",
                (int)sc_res, extent.width, extent.height);
        vk->swapchain = VK_NULL_HANDLE;
        return false;
    }
    vk->swap_format = chosen.format;
    vk->swap_extent = extent;

    VkResult img_res = vkGetSwapchainImagesKHR(vk->device, vk->swapchain, &vk->swap_image_count, NULL);
    if (img_res != VK_SUCCESS || vk->swap_image_count == 0) {
        fprintf(stderr, "td3_vk: vkGetSwapchainImagesKHR failed (%d, count=%u)\n",
                (int)img_res, vk->swap_image_count);
        return false;
    }
    vk->swap_images = (VkImage *)td3_alloc(vk->swap_image_count * sizeof(*vk->swap_images));
    vk->swap_views = (VkImageView *)td3_calloc(vk->swap_image_count, sizeof(*vk->swap_views));
    img_res = vkGetSwapchainImagesKHR(vk->device, vk->swapchain, &vk->swap_image_count, vk->swap_images);
    if (img_res != VK_SUCCESS || vk->swap_image_count == 0) {
        fprintf(stderr, "td3_vk: vkGetSwapchainImagesKHR failed (%d, count=%u)\n",
                (int)img_res, vk->swap_image_count);
        return false;
    }

    for (uint32_t i = 0; i < vk->swap_image_count; ++i) {
        VkImageViewCreateInfo ivci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = vk->swap_images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = vk->swap_format,
            .subresourceRange = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        VkResult iv_res = vkCreateImageView(vk->device, &ivci, NULL, &vk->swap_views[i]);
        if (iv_res != VK_SUCCESS) {
            fprintf(stderr, "td3_vk: vkCreateImageView[%u/%u] failed (%d)\n",
                    i, vk->swap_image_count, (int)iv_res);
            return false;
        }
    }

    if (!create_depth_resources(vk)) {
        return false;
    }

    if (vk->render_pass) {
        vk->framebuffers = (VkFramebuffer *)td3_calloc(vk->swap_image_count, sizeof(*vk->framebuffers));
        for (uint32_t i = 0; i < vk->swap_image_count; ++i) {
            VkImageView atts[2] = {vk->swap_views[i], vk->depth_view};
            VkFramebufferCreateInfo fci = {
                .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                .renderPass = vk->render_pass,
                .attachmentCount = 2,
                .pAttachments = atts,
                .width = vk->swap_extent.width,
                .height = vk->swap_extent.height,
                .layers = 1,
            };
            VkResult fb_res = vkCreateFramebuffer(vk->device, &fci, NULL, &vk->framebuffers[i]);
            if (fb_res != VK_SUCCESS) {
                fprintf(stderr, "td3_vk: vkCreateFramebuffer[%u/%u] failed (%d) for %ux%u\n",
                        i, vk->swap_image_count, (int)fb_res,
                        vk->swap_extent.width, vk->swap_extent.height);
                return false;
            }
        }
    }
    return true;
}

static bool create_render_pass(td3_vulkan *vk) {
    VkAttachmentDescription atts[2] = {
        {
            .format = vk->swap_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        },
        {
            .format = vk->depth_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        },
    };
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

    VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref,
        .pDepthStencilAttachment = &depth_ref,
    };
    VkSubpassDependency dep = {
        .srcSubpass = VK_SUBPASS_EXTERNAL,
        .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    };
    VkRenderPassCreateInfo rpci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 2,
        .pAttachments = atts,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = 1,
        .pDependencies = &dep,
    };
    return vkCreateRenderPass(vk->device, &rpci, NULL, &vk->render_pass) == VK_SUCCESS;
}

static bool create_atlas_texture(td3_vulkan *vk, uint32_t atlas_size) {
    vk->atlas_size = atlas_size;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8_UNORM,
        .extent = {atlas_size, atlas_size, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(vk->device, &ici, NULL, &vk->atlas_image) != VK_SUCCESS) {
        return false;
    }
    VkResult atlas_res = VK_SUCCESS;
    if (!alloc_image_mem_with_fallback(vk, vk->atlas_image, &vk->atlas_mem, &atlas_res)) {
        return false;
    }
    VkResult bind_res = vkBindImageMemory(vk->device, vk->atlas_image, vk->atlas_mem, 0);
    if (bind_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: atlas vkBindImageMemory failed (%d)\n", (int)bind_res);
        return false;
    }

    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = vk->atlas_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8_UNORM,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    if (vkCreateImageView(vk->device, &ivci, NULL, &vk->atlas_view) != VK_SUCCESS) {
        return false;
    }

    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    return vkCreateSampler(vk->device, &sci, NULL, &vk->atlas_sampler) == VK_SUCCESS;
}

static bool upload_atlas(td3_vulkan *vk, td3_font_atlas *atlas) {
    uint32_t sz = 0;
    const uint8_t *pixels = td3_font_atlas_pixels(atlas, &sz);
    VkDeviceSize bytes = (VkDeviceSize)sz * (VkDeviceSize)sz;

    td3_buffer staging;
    if (!create_buffer(vk, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       true, &staging)) {
        return false;
    }
    memcpy(staging.mapped, pixels, (size_t)bytes);

    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = vk->cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult res = vkAllocateCommandBuffers(vk->device, &cbai, &cmd);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: upload_atlas vkAllocateCommandBuffers failed (%d)\n", (int)res);
        destroy_buffer(vk, &staging);
        return false;
    }

    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    res = vkBeginCommandBuffer(cmd, &bi);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: upload_atlas vkBeginCommandBuffer failed (%d)\n", (int)res);
        vkFreeCommandBuffers(vk->device, vk->cmd_pool, 1, &cmd);
        destroy_buffer(vk, &staging);
        return false;
    }

    VkImageMemoryBarrier to_dst = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = vk->atlas_image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &to_dst);

    VkBufferImageCopy region = {
        .bufferOffset = 0,
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {sz, sz, 1},
    };
    vkCmdCopyBufferToImage(cmd, staging.buf, vk->atlas_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier to_read = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = vk->atlas_image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &to_read);

    res = vkEndCommandBuffer(cmd);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: upload_atlas vkEndCommandBuffer failed (%d)\n", (int)res);
        vkFreeCommandBuffers(vk->device, vk->cmd_pool, 1, &cmd);
        destroy_buffer(vk, &staging);
        return false;
    }

    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    res = vkQueueSubmit(vk->graphics_queue, 1, &si, VK_NULL_HANDLE);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: upload_atlas vkQueueSubmit failed (%d)\n", (int)res);
        vkFreeCommandBuffers(vk->device, vk->cmd_pool, 1, &cmd);
        destroy_buffer(vk, &staging);
        return false;
    }
    res = vkQueueWaitIdle(vk->graphics_queue);
    if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: upload_atlas vkQueueWaitIdle failed (%d)\n", (int)res);
    }

    vkFreeCommandBuffers(vk->device, vk->cmd_pool, 1, &cmd);
    destroy_buffer(vk, &staging);
    td3_font_atlas_clear_dirty(atlas);
    return res == VK_SUCCESS;
}

static void destroy_tex_slot(td3_vulkan *vk, td3_vk_tex_slot *s) {
    if (s->view) vkDestroyImageView(vk->device, s->view, NULL);
    if (s->image) vkDestroyImage(vk->device, s->image, NULL);
    if (s->mem) vkFreeMemory(vk->device, s->mem, NULL);
    s->view = VK_NULL_HANDLE;
    s->image = VK_NULL_HANDLE;
    s->mem = VK_NULL_HANDLE;
    s->occupied = false;
    s->failed = false;
    s->path[0] = '\0';
}

static VkDescriptorSet get_or_load_image_ds(td3_vulkan *vk, const char *path) {
    if (!path || !path[0]) return VK_NULL_HANDLE;
    for (size_t i = 0; i < TD3_MAX_IMG_CACHE; ++i) {
        if (vk->img_cache[i].occupied && strcmp(vk->img_cache[i].path, path) == 0) {
            vk->img_cache[i].last_frame = vk->tex_frame_counter;
            return vk->img_cache[i].failed ? VK_NULL_HANDLE : vk->img_cache[i].ds;
        }
    }

    size_t victim = 0;
    uint64_t oldest = UINT64_MAX;
    for (size_t i = 0; i < TD3_MAX_IMG_CACHE; ++i) {
        if (!vk->img_cache[i].occupied) {
            victim = i;
            break;
        }
        if (vk->img_cache[i].last_frame < oldest) {
            oldest = vk->img_cache[i].last_frame;
            victim = i;
        }
    }

    td3_vk_tex_slot *slot = &vk->img_cache[victim];
    if (slot->occupied) {
        vkDeviceWaitIdle(vk->device);
        destroy_tex_slot(vk, slot);
    }
    slot->occupied = true;
    slot->last_frame = vk->tex_frame_counter;
    snprintf(slot->path, sizeof(slot->path), "%s", path);

    td3_image_data img = {0};
    if (!td3_image_load_file(path, 1024u, &img)) {
        slot->failed = true;
        return VK_NULL_HANDLE;
    }

    VkDeviceSize byte_sz = (VkDeviceSize)img.width * (VkDeviceSize)img.height * 4u;
    td3_buffer staging;
    if (!create_buffer(vk, byte_sz, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       true, &staging)) {
        td3_image_free(&img);
        slot->failed = true;
        return VK_NULL_HANDLE;
    }
    memcpy(staging.mapped, img.rgba, (size_t)byte_sz);
    uint32_t iw = img.width;
    uint32_t ih = img.height;
    td3_image_free(&img);

    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_SRGB,
        .extent = {iw, ih, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vkCreateImage(vk->device, &ici, NULL, &slot->image) != VK_SUCCESS) {
        destroy_buffer(vk, &staging);
        slot->failed = true;
        return VK_NULL_HANDLE;
    }
    VkResult img_mem_res = VK_SUCCESS;
    if (!alloc_image_mem_with_fallback(vk, slot->image, &slot->mem, &img_mem_res) ||
        vkBindImageMemory(vk->device, slot->image, slot->mem, 0) != VK_SUCCESS) {
        destroy_buffer(vk, &staging);
        destroy_tex_slot(vk, slot);
        slot->occupied = true;
        slot->failed = true;
        snprintf(slot->path, sizeof(slot->path), "%s", path);
        return VK_NULL_HANDLE;
    }

    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = slot->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_SRGB,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    if (vkCreateImageView(vk->device, &ivci, NULL, &slot->view) != VK_SUCCESS) {
        destroy_buffer(vk, &staging);
        destroy_tex_slot(vk, slot);
        slot->occupied = true;
        slot->failed = true;
        snprintf(slot->path, sizeof(slot->path), "%s", path);
        return VK_NULL_HANDLE;
    }

    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = vk->cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult ires = vkAllocateCommandBuffers(vk->device, &cbai, &cmd);
    if (ires != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: image upload vkAllocateCommandBuffers failed (%d)\n", (int)ires);
        destroy_buffer(vk, &staging);
        destroy_tex_slot(vk, slot);
        slot->occupied = true;
        slot->failed = true;
        snprintf(slot->path, sizeof(slot->path), "%s", path);
        return VK_NULL_HANDLE;
    }
    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    ires = vkBeginCommandBuffer(cmd, &bi);
    if (ires != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: image upload vkBeginCommandBuffer failed (%d)\n", (int)ires);
        vkFreeCommandBuffers(vk->device, vk->cmd_pool, 1, &cmd);
        destroy_buffer(vk, &staging);
        destroy_tex_slot(vk, slot);
        slot->occupied = true;
        slot->failed = true;
        snprintf(slot->path, sizeof(slot->path), "%s", path);
        return VK_NULL_HANDLE;
    }

    VkImageMemoryBarrier to_dst = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = slot->image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &to_dst);

    VkBufferImageCopy region = {
        .bufferOffset = 0,
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {iw, ih, 1},
    };
    vkCmdCopyBufferToImage(cmd, staging.buf, slot->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier to_read = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = slot->image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, NULL, 0, NULL, 1, &to_read);

    ires = vkEndCommandBuffer(cmd);
    if (ires != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: image upload vkEndCommandBuffer failed (%d)\n", (int)ires);
        vkFreeCommandBuffers(vk->device, vk->cmd_pool, 1, &cmd);
        destroy_buffer(vk, &staging);
        destroy_tex_slot(vk, slot);
        slot->occupied = true;
        slot->failed = true;
        snprintf(slot->path, sizeof(slot->path), "%s", path);
        return VK_NULL_HANDLE;
    }
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    ires = vkQueueSubmit(vk->graphics_queue, 1, &si, VK_NULL_HANDLE);
    if (ires == VK_SUCCESS) {
        ires = vkQueueWaitIdle(vk->graphics_queue);
    }
    vkFreeCommandBuffers(vk->device, vk->cmd_pool, 1, &cmd);
    destroy_buffer(vk, &staging);
    if (ires != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: image upload submit/wait failed (%d)\n", (int)ires);
        destroy_tex_slot(vk, slot);
        slot->occupied = true;
        slot->failed = true;
        snprintf(slot->path, sizeof(slot->path), "%s", path);
        return VK_NULL_HANDLE;
    }

    VkDescriptorImageInfo dii = {
        .sampler = vk->atlas_sampler,
        .imageView = slot->view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet wds = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = slot->ds,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &dii,
    };
    vkUpdateDescriptorSets(vk->device, 1, &wds, 0, NULL);
    slot->failed = false;
    return slot->ds;
}

static bool create_pipelines(td3_vulkan *vk, const char *shader_dir) {
    VkPushConstantRange pcr = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
        .offset = 0,
        .size = sizeof(td3_mat4),
    };

    /* Descriptor set layout for text atlas */
    VkDescriptorSetLayoutBinding binding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &binding,
    };
    if (vkCreateDescriptorSetLayout(vk->device, &dslci, NULL, &vk->tex_ds_layout) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo lplci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pcr,
    };
    if (vkCreatePipelineLayout(vk->device, &lplci, NULL, &vk->line_pipe_layout) != VK_SUCCESS) {
        return false;
    }

    VkPipelineLayoutCreateInfo tplci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &vk->tex_ds_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pcr,
    };
    if (vkCreatePipelineLayout(vk->device, &tplci, NULL, &vk->text_pipe_layout) != VK_SUCCESS) {
        return false;
    }

    VkShaderModule gvert = load_shader_module(vk, shader_dir, "grid.vert");
    VkShaderModule gfrag = load_shader_module(vk, shader_dir, "grid.frag");
    VkShaderModule tvert = load_shader_module(vk, shader_dir, "text.vert");
    VkShaderModule tfrag = load_shader_module(vk, shader_dir, "text.frag");
    VkShaderModule ifrag = load_shader_module(vk, shader_dir, "image.frag");
    if (!gvert || !gfrag || !tvert || !tfrag || !ifrag) {
        if (gvert) vkDestroyShaderModule(vk->device, gvert, NULL);
        if (gfrag) vkDestroyShaderModule(vk->device, gfrag, NULL);
        if (tvert) vkDestroyShaderModule(vk->device, tvert, NULL);
        if (tfrag) vkDestroyShaderModule(vk->device, tfrag, NULL);
        if (ifrag) vkDestroyShaderModule(vk->device, ifrag, NULL);
        return false;
    }

    VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2,
        .pDynamicStates = dyn_states,
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineColorBlendAttachmentState blend_att = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &blend_att,
    };

    /* Grid lines & points */
    VkPipelineShaderStageCreateInfo gstages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = gvert, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = gfrag, .pName = "main"},
    };
    VkVertexInputBindingDescription gbind = {0, sizeof(td3_grid_vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription gattrs[2] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, (uint32_t)offsetof(td3_grid_vertex, pos)},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(td3_grid_vertex, color)},
    };
    VkPipelineVertexInputStateCreateInfo gvi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &gbind,
        .vertexAttributeDescriptionCount = 2,
        .pVertexAttributeDescriptions = gattrs,
    };
    VkPipelineInputAssemblyStateCreateInfo ia_lines = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
    };
    VkPipelineDepthStencilStateCreateInfo ds_on = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };

    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2,
        .pStages = gstages,
        .pVertexInputState = &gvi,
        .pInputAssemblyState = &ia_lines,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds_on,
        .pColorBlendState = &cb,
        .pDynamicState = &dyn,
        .layout = vk->line_pipe_layout,
        .renderPass = vk->render_pass,
        .subpass = 0,
    };
    bool ok = vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &vk->line_pipeline) == VK_SUCCESS;

    VkPipelineInputAssemblyStateCreateInfo ia_pts = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
    };
    gpci.pInputAssemblyState = &ia_pts;
    if (ok) {
        ok = vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &vk->point_pipeline) == VK_SUCCESS;
    }

    VkPipelineInputAssemblyStateCreateInfo ia_tris = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    VkPipelineDepthStencilStateCreateInfo ds_off = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
    };
    VkPipelineDepthStencilStateCreateInfo ds_tri3d = ds_on;
    ds_tri3d.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    gpci.pInputAssemblyState = &ia_tris;
    gpci.pDepthStencilState = &ds_tri3d;
    if (ok) {
        ok = vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &vk->tri3d_pipeline) == VK_SUCCESS;
    }
    gpci.pDepthStencilState = &ds_off;
    if (ok) {
        ok = vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &vk->tri2d_pipeline) == VK_SUCCESS;
    }

    /* Text quads */
    VkPipelineShaderStageCreateInfo tstages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = tvert, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = tfrag, .pName = "main"},
    };
    VkVertexInputBindingDescription tbind = {0, sizeof(td3_text_vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription tattrs[3] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, (uint32_t)offsetof(td3_text_vertex, pos)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, (uint32_t)offsetof(td3_text_vertex, uv)},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, (uint32_t)offsetof(td3_text_vertex, color)},
    };
    VkPipelineVertexInputStateCreateInfo tvi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &tbind,
        .vertexAttributeDescriptionCount = 3,
        .pVertexAttributeDescriptions = tattrs,
    };
    gpci.pStages = tstages;
    gpci.pVertexInputState = &tvi;
    gpci.pInputAssemblyState = &ia_tris;
    gpci.pDepthStencilState = &ds_off;
    gpci.layout = vk->text_pipe_layout;
    if (ok) {
        ok = vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &vk->text_pipeline) == VK_SUCCESS;
    }
    VkPipelineDepthStencilStateCreateInfo ds_text3d = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL,
    };
    gpci.pDepthStencilState = &ds_text3d;
    if (ok) {
        ok = vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &vk->text3d_pipeline) == VK_SUCCESS;
    }

    VkPipelineShaderStageCreateInfo istages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = tvert, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = ifrag, .pName = "main"},
    };
    gpci.pStages = istages;
    gpci.pDepthStencilState = &ds_off;
    if (ok) {
        ok = vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &vk->image2d_pipeline) == VK_SUCCESS;
    }
    gpci.pDepthStencilState = &ds_tri3d;
    if (ok) {
        ok = vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &vk->image3d_pipeline) == VK_SUCCESS;
    }

    vkDestroyShaderModule(vk->device, gvert, NULL);
    vkDestroyShaderModule(vk->device, gfrag, NULL);
    vkDestroyShaderModule(vk->device, tvert, NULL);
    vkDestroyShaderModule(vk->device, tfrag, NULL);
    vkDestroyShaderModule(vk->device, ifrag, NULL);
    return ok;
}

static bool recreate_swapchain(td3_vulkan *vk, td3_wayland *wl) {
    uint32_t fb_w = 0, fb_h = 0;
    td3_wl_fb_size(wl, &fb_w, &fb_h);
    if (fb_w == 0 || fb_h == 0) {
        return true;
    }
    vkDeviceWaitIdle(vk->device);

    VkSwapchainKHR old_sc = vk->swapchain;
    vk->swapchain = VK_NULL_HANDLE;
    destroy_swapchain_attachments(vk);

    /* Recreate semaphores so OUT_OF_DATE never leaves one in an invalid state */
    VkSemaphoreCreateInfo smci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < TD3_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (vk->img_avail[i]) vkDestroySemaphore(vk->device, vk->img_avail[i], NULL);
        if (vk->render_done[i]) vkDestroySemaphore(vk->device, vk->render_done[i], NULL);
        if (vkCreateSemaphore(vk->device, &smci, NULL, &vk->img_avail[i]) != VK_SUCCESS ||
            vkCreateSemaphore(vk->device, &smci, NULL, &vk->render_done[i]) != VK_SUCCESS) {
            if (old_sc) vkDestroySwapchainKHR(vk->device, old_sc, NULL);
            fprintf(stderr, "td3_vk: failed to recreate semaphores\n");
            return false;
        }
    }

    return create_swapchain_and_fbs(vk, fb_w, fb_h, old_sc);
}

td3_vulkan *td3_vk_create(td3_wayland *wl, td3_font_atlas *atlas, const char *shader_dir) {
    td3_vulkan *vk = (td3_vulkan *)td3_calloc(1, sizeof(*vk));

    if (!create_instance(vk)) {
        fprintf(stderr, "td3_vk: create_instance failed\n");
        td3_vk_destroy(vk);
        return NULL;
    }

    VkWaylandSurfaceCreateInfoKHR sci = {
        .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = td3_wl_display(wl),
        .surface = td3_wl_surface(wl),
    };
    if (vkCreateWaylandSurfaceKHR(vk->instance, &sci, NULL, &vk->surface) != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkCreateWaylandSurfaceKHR failed\n");
        td3_vk_destroy(vk);
        return NULL;
    }

    if (!pick_device(vk) || !create_device(vk)) {
        fprintf(stderr, "td3_vk: GPU/device creation failed\n");
        td3_vk_destroy(vk);
        return NULL;
    }

    uint32_t fb_w = 0, fb_h = 0;
    td3_wl_fb_size(wl, &fb_w, &fb_h);
    if (!create_swapchain_and_fbs(vk, fb_w, fb_h, VK_NULL_HANDLE) || !create_render_pass(vk)) {
        fprintf(stderr, "td3_vk: swapchain/renderpass failed\n");
        td3_vk_destroy(vk);
        return NULL;
    }
    /* Create framebuffers now that render_pass exists */
    vk->framebuffers = (VkFramebuffer *)td3_calloc(vk->swap_image_count, sizeof(*vk->framebuffers));
    for (uint32_t i = 0; i < vk->swap_image_count; ++i) {
        VkImageView atts[2] = {vk->swap_views[i], vk->depth_view};
        VkFramebufferCreateInfo fci = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = vk->render_pass,
            .attachmentCount = 2,
            .pAttachments = atts,
            .width = vk->swap_extent.width,
            .height = vk->swap_extent.height,
            .layers = 1,
        };
        if (vkCreateFramebuffer(vk->device, &fci, NULL, &vk->framebuffers[i]) != VK_SUCCESS) {
            td3_vk_destroy(vk);
            return NULL;
        }
    }

    VkCommandPoolCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = vk->graphics_family,
    };
    if (vkCreateCommandPool(vk->device, &cpci, NULL, &vk->cmd_pool) != VK_SUCCESS) {
        td3_vk_destroy(vk);
        return NULL;
    }
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = vk->cmd_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = TD3_MAX_FRAMES_IN_FLIGHT,
    };
    if (vkAllocateCommandBuffers(vk->device, &cbai, vk->cmd_bufs) != VK_SUCCESS) {
        td3_vk_destroy(vk);
        return NULL;
    }

    if (!create_pipelines(vk, shader_dir)) {
        fprintf(stderr, "td3_vk: pipeline creation failed\n");
        td3_vk_destroy(vk);
        return NULL;
    }

    uint32_t atlas_sz = 0;
    td3_font_atlas_pixels(atlas, &atlas_sz);
    if (!create_atlas_texture(vk, atlas_sz) || !upload_atlas(vk, atlas)) {
        fprintf(stderr, "td3_vk: atlas setup failed\n");
        td3_vk_destroy(vk);
        return NULL;
    }

    VkDescriptorPoolSize dps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u + TD3_MAX_IMG_CACHE};
    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1u + TD3_MAX_IMG_CACHE,
        .poolSizeCount = 1,
        .pPoolSizes = &dps,
    };
    if (vkCreateDescriptorPool(vk->device, &dpci, NULL, &vk->ds_pool) != VK_SUCCESS) {
        td3_vk_destroy(vk);
        return NULL;
    }
    VkDescriptorSetLayout layouts[1u + TD3_MAX_IMG_CACHE];
    VkDescriptorSet alloc_sets[1u + TD3_MAX_IMG_CACHE];
    for (uint32_t i = 0; i < 1u + TD3_MAX_IMG_CACHE; ++i) {
        layouts[i] = vk->tex_ds_layout;
    }
    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = vk->ds_pool,
        .descriptorSetCount = 1u + TD3_MAX_IMG_CACHE,
        .pSetLayouts = layouts,
    };
    if (vkAllocateDescriptorSets(vk->device, &dsai, alloc_sets) != VK_SUCCESS) {
        td3_vk_destroy(vk);
        return NULL;
    }
    vk->tex_ds = alloc_sets[0];
    for (uint32_t i = 0; i < TD3_MAX_IMG_CACHE; ++i) {
        vk->img_cache[i].ds = alloc_sets[1u + i];
    }
    VkDescriptorImageInfo dii = {
        .sampler = vk->atlas_sampler,
        .imageView = vk->atlas_view,
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    VkWriteDescriptorSet wds = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = vk->tex_ds,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &dii,
    };
    vkUpdateDescriptorSets(vk->device, 1, &wds, 0, NULL);

    VkMemoryPropertyFlags host_props = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < TD3_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (!create_buffer(vk, TD3_MAX_LINE_VERTS * sizeof(td3_grid_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->line_vb[i]) ||
            !create_buffer(vk, TD3_MAX_POINT_VERTS * sizeof(td3_grid_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->point_vb[i]) ||
            !create_buffer(vk, TD3_MAX_RECT_VERTS * sizeof(td3_grid_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->rect3d_vb[i]) ||
            !create_buffer(vk, TD3_MAX_TEXT_VERTS * sizeof(td3_text_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->text3d_vb[i]) ||
            !create_buffer(vk, TD3_MAX_RECT_VERTS * sizeof(td3_grid_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->doc2d_rect_vb[i]) ||
            !create_buffer(vk, TD3_MAX_TEXT_VERTS * sizeof(td3_text_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->doc2d_text_vb[i]) ||
            !create_buffer(vk, TD3_MAX_RECT_VERTS * sizeof(td3_grid_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->rect2d_vb[i]) ||
            !create_buffer(vk, TD3_MAX_TEXT_VERTS * sizeof(td3_text_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->text2d_vb[i]) ||
            !create_buffer(vk, TD3_MAX_IMG_QUADS * 6u * sizeof(td3_text_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->img3d_vb[i]) ||
            !create_buffer(vk, TD3_MAX_IMG_QUADS * 6u * sizeof(td3_text_vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, host_props, true, &vk->img2d_vb[i])) {
            td3_vk_destroy(vk);
            return NULL;
        }
        VkSemaphoreCreateInfo smci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        if (vkCreateSemaphore(vk->device, &smci, NULL, &vk->img_avail[i]) != VK_SUCCESS ||
            vkCreateSemaphore(vk->device, &smci, NULL, &vk->render_done[i]) != VK_SUCCESS ||
            vkCreateFence(vk->device, &fci, NULL, &vk->in_flight[i]) != VK_SUCCESS) {
            td3_vk_destroy(vk);
            return NULL;
        }
    }

    return vk;
}

void td3_vk_destroy(td3_vulkan *vk) {
    if (!vk) {
        return;
    }
    if (vk->device) {
        vkDeviceWaitIdle(vk->device);
        for (uint32_t i = 0; i < TD3_MAX_FRAMES_IN_FLIGHT; ++i) {
            if (vk->in_flight[i]) vkDestroyFence(vk->device, vk->in_flight[i], NULL);
            if (vk->render_done[i]) vkDestroySemaphore(vk->device, vk->render_done[i], NULL);
            if (vk->img_avail[i]) vkDestroySemaphore(vk->device, vk->img_avail[i], NULL);
            destroy_buffer(vk, &vk->line_vb[i]);
            destroy_buffer(vk, &vk->point_vb[i]);
            destroy_buffer(vk, &vk->rect3d_vb[i]);
            destroy_buffer(vk, &vk->text3d_vb[i]);
            destroy_buffer(vk, &vk->doc2d_rect_vb[i]);
            destroy_buffer(vk, &vk->doc2d_text_vb[i]);
            destroy_buffer(vk, &vk->rect2d_vb[i]);
            destroy_buffer(vk, &vk->text2d_vb[i]);
            destroy_buffer(vk, &vk->img3d_vb[i]);
            destroy_buffer(vk, &vk->img2d_vb[i]);
        }
        for (size_t i = 0; i < TD3_MAX_IMG_CACHE; ++i) {
            if (vk->img_cache[i].occupied) {
                destroy_tex_slot(vk, &vk->img_cache[i]);
            }
        }
        if (vk->ds_pool) vkDestroyDescriptorPool(vk->device, vk->ds_pool, NULL);
        if (vk->atlas_sampler) vkDestroySampler(vk->device, vk->atlas_sampler, NULL);
        if (vk->atlas_view) vkDestroyImageView(vk->device, vk->atlas_view, NULL);
        if (vk->atlas_image) vkDestroyImage(vk->device, vk->atlas_image, NULL);
        if (vk->atlas_mem) vkFreeMemory(vk->device, vk->atlas_mem, NULL);
        if (vk->image3d_pipeline) vkDestroyPipeline(vk->device, vk->image3d_pipeline, NULL);
        if (vk->image2d_pipeline) vkDestroyPipeline(vk->device, vk->image2d_pipeline, NULL);
        if (vk->text3d_pipeline) vkDestroyPipeline(vk->device, vk->text3d_pipeline, NULL);
        if (vk->text_pipeline) vkDestroyPipeline(vk->device, vk->text_pipeline, NULL);
        if (vk->tri2d_pipeline) vkDestroyPipeline(vk->device, vk->tri2d_pipeline, NULL);
        if (vk->tri3d_pipeline) vkDestroyPipeline(vk->device, vk->tri3d_pipeline, NULL);
        if (vk->point_pipeline) vkDestroyPipeline(vk->device, vk->point_pipeline, NULL);
        if (vk->line_pipeline) vkDestroyPipeline(vk->device, vk->line_pipeline, NULL);
        if (vk->text_pipe_layout) vkDestroyPipelineLayout(vk->device, vk->text_pipe_layout, NULL);
        if (vk->line_pipe_layout) vkDestroyPipelineLayout(vk->device, vk->line_pipe_layout, NULL);
        if (vk->tex_ds_layout) vkDestroyDescriptorSetLayout(vk->device, vk->tex_ds_layout, NULL);
        if (vk->cmd_pool) vkDestroyCommandPool(vk->device, vk->cmd_pool, NULL);
        destroy_swapchain_resources(vk);
        if (vk->render_pass) vkDestroyRenderPass(vk->device, vk->render_pass, NULL);
        vkDestroyDevice(vk->device, NULL);
    }
    if (vk->surface) vkDestroySurfaceKHR(vk->instance, vk->surface, NULL);
    if (vk->instance) vkDestroyInstance(vk->instance, NULL);
    td3_free(vk);
}

bool td3_vk_render_frame(td3_vulkan *vk, td3_wayland *wl, td3_font_atlas *atlas, const td3_frame_data *frame) {
    if (td3_wl_consume_resize(wl) || vk->swapchain == VK_NULL_HANDLE) {
        if (!recreate_swapchain(vk, wl)) {
            return false;
        }
    }
    if (vk->swapchain == VK_NULL_HANDLE || vk->swap_extent.width == 0 || vk->swap_extent.height == 0) {
        return true;
    }

    uint32_t fi = vk->frame_idx;
    VkResult wf_res = vkWaitForFences(vk->device, 1, &vk->in_flight[fi], VK_TRUE, UINT64_MAX);
    if (wf_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkWaitForFences failed (%d)\n", (int)wf_res);
        return false;
    }

    if (td3_font_atlas_dirty(atlas)) {
        vkDeviceWaitIdle(vk->device);
        if (!upload_atlas(vk, atlas)) {
            fprintf(stderr, "td3_vk: upload_atlas failed\n");
            return false;
        }
    }

    uint32_t img_idx = 0;
    VkResult res = vkAcquireNextImageKHR(vk->device, vk->swapchain, UINT64_MAX, vk->img_avail[fi], VK_NULL_HANDLE, &img_idx);
    if (res == VK_ERROR_OUT_OF_DATE_KHR) {
        return recreate_swapchain(vk, wl);
    }
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
        fprintf(stderr, "td3_vk: vkAcquireNextImageKHR failed (%d)\n", (int)res);
        return false;
    }

    VkResult rf_res = vkResetFences(vk->device, 1, &vk->in_flight[fi]);
    if (rf_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkResetFences failed (%d)\n", (int)rf_res);
        return false;
    }

    /* Upload dynamic vertex buffers */
    size_t line_n = frame->line_vert_count < TD3_MAX_LINE_VERTS ? frame->line_vert_count : TD3_MAX_LINE_VERTS;
    size_t pt_n = frame->point_vert_count < TD3_MAX_POINT_VERTS ? frame->point_vert_count : TD3_MAX_POINT_VERTS;
    size_t r3_n = frame->rect3d_vert_count < TD3_MAX_RECT_VERTS ? frame->rect3d_vert_count : TD3_MAX_RECT_VERTS;
    size_t t3_n = frame->text3d_vert_count < TD3_MAX_TEXT_VERTS ? frame->text3d_vert_count : TD3_MAX_TEXT_VERTS;
    size_t dr_n = frame->doc2d_rect_count < TD3_MAX_RECT_VERTS ? frame->doc2d_rect_count : TD3_MAX_RECT_VERTS;
    size_t dt_n = frame->doc2d_text_count < TD3_MAX_TEXT_VERTS ? frame->doc2d_text_count : TD3_MAX_TEXT_VERTS;
    size_t r2_n = frame->rect2d_vert_count < TD3_MAX_RECT_VERTS ? frame->rect2d_vert_count : TD3_MAX_RECT_VERTS;
    size_t t2_n = frame->text2d_vert_count < TD3_MAX_TEXT_VERTS ? frame->text2d_vert_count : TD3_MAX_TEXT_VERTS;

    if (line_n > 0) memcpy(vk->line_vb[fi].mapped, frame->line_verts, line_n * sizeof(td3_grid_vertex));
    if (pt_n > 0) memcpy(vk->point_vb[fi].mapped, frame->point_verts, pt_n * sizeof(td3_grid_vertex));
    if (r3_n > 0) memcpy(vk->rect3d_vb[fi].mapped, frame->rect3d_verts, r3_n * sizeof(td3_grid_vertex));
    if (t3_n > 0) memcpy(vk->text3d_vb[fi].mapped, frame->text3d_verts, t3_n * sizeof(td3_text_vertex));
    if (dr_n > 0) memcpy(vk->doc2d_rect_vb[fi].mapped, frame->doc2d_rects, dr_n * sizeof(td3_grid_vertex));
    if (dt_n > 0) memcpy(vk->doc2d_text_vb[fi].mapped, frame->doc2d_text, dt_n * sizeof(td3_text_vertex));
    if (r2_n > 0) memcpy(vk->rect2d_vb[fi].mapped, frame->rect2d_verts, r2_n * sizeof(td3_grid_vertex));
    if (t2_n > 0) memcpy(vk->text2d_vb[fi].mapped, frame->text2d_verts, t2_n * sizeof(td3_text_vertex));

    /* Resolve & upload image textures OUTSIDE the render pass */
    vk->tex_frame_counter++;
    VkDescriptorSet img3d_sets[TD3_MAX_IMG_QUADS];
    size_t img3d_n = 0;
    size_t in_i3 = frame->image3d_quad_count < TD3_MAX_IMG_QUADS ? frame->image3d_quad_count : TD3_MAX_IMG_QUADS;
    td3_text_vertex *iv3 = (td3_text_vertex *)vk->img3d_vb[fi].mapped;
    for (size_t i = 0; i < in_i3; ++i) {
        const td3_image_quad *q = &frame->image3d_quads[i];
        VkDescriptorSet ds = get_or_load_image_ds(vk, q->path);
        if (ds == VK_NULL_HANDLE) continue;
        img3d_sets[img3d_n] = ds;
        td3_vec4 white = {1.0f, 1.0f, 1.0f, 1.0f};
        size_t o = img3d_n * 6u;
        iv3[o + 0u] = (td3_text_vertex){q->p0, {q->uv0.x, q->uv0.y}, white};
        iv3[o + 1u] = (td3_text_vertex){q->p1, {q->uv1.x, q->uv0.y}, white};
        iv3[o + 2u] = (td3_text_vertex){q->p2, {q->uv1.x, q->uv1.y}, white};
        iv3[o + 3u] = (td3_text_vertex){q->p0, {q->uv0.x, q->uv0.y}, white};
        iv3[o + 4u] = (td3_text_vertex){q->p2, {q->uv1.x, q->uv1.y}, white};
        iv3[o + 5u] = (td3_text_vertex){q->p3, {q->uv0.x, q->uv1.y}, white};
        img3d_n++;
    }

    VkDescriptorSet img2d_sets[TD3_MAX_IMG_QUADS];
    size_t img2d_n = 0;
    size_t in_i2 = frame->image2d_quad_count < TD3_MAX_IMG_QUADS ? frame->image2d_quad_count : TD3_MAX_IMG_QUADS;
    td3_text_vertex *iv2 = (td3_text_vertex *)vk->img2d_vb[fi].mapped;
    for (size_t i = 0; i < in_i2; ++i) {
        const td3_image_quad *q = &frame->image2d_quads[i];
        VkDescriptorSet ds = get_or_load_image_ds(vk, q->path);
        if (ds == VK_NULL_HANDLE) continue;
        img2d_sets[img2d_n] = ds;
        td3_vec4 white = {1.0f, 1.0f, 1.0f, 1.0f};
        size_t o = img2d_n * 6u;
        iv2[o + 0u] = (td3_text_vertex){q->p0, {q->uv0.x, q->uv0.y}, white};
        iv2[o + 1u] = (td3_text_vertex){q->p1, {q->uv1.x, q->uv0.y}, white};
        iv2[o + 2u] = (td3_text_vertex){q->p2, {q->uv1.x, q->uv1.y}, white};
        iv2[o + 3u] = (td3_text_vertex){q->p0, {q->uv0.x, q->uv0.y}, white};
        iv2[o + 4u] = (td3_text_vertex){q->p2, {q->uv1.x, q->uv1.y}, white};
        iv2[o + 5u] = (td3_text_vertex){q->p3, {q->uv0.x, q->uv1.y}, white};
        img2d_n++;
    }

    VkCommandBuffer cmd = vk->cmd_bufs[fi];
    VkResult cb_res = vkResetCommandBuffer(cmd, 0);
    if (cb_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkResetCommandBuffer failed (%d)\n", (int)cb_res);
        return false;
    }
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    cb_res = vkBeginCommandBuffer(cmd, &bi);
    if (cb_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkBeginCommandBuffer failed (%d)\n", (int)cb_res);
        return false;
    }

    VkClearValue clears[2];
    clears[0].color = (VkClearColorValue){{0.055f, 0.065f, 0.085f, 1.0f}};
    clears[1].depthStencil = (VkClearDepthStencilValue){1.0f, 0};

    VkRenderPassBeginInfo rpbi = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = vk->render_pass,
        .framebuffer = vk->framebuffers[img_idx],
        .renderArea = {{0, 0}, vk->swap_extent},
        .clearValueCount = 2,
        .pClearValues = clears,
    };
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    uint32_t sx = frame->split_x;
    if (sx >= vk->swap_extent.width) sx = 0;

    VkViewport full_vp = {
        .x = 0.0f,
        .y = 0.0f,
        .width = (float)vk->swap_extent.width,
        .height = (float)vk->swap_extent.height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D full_sc = {{0, 0}, vk->swap_extent};

    VkViewport vp3d = {
        .x = (float)sx,
        .y = 0.0f,
        .width = (float)(vk->swap_extent.width - sx),
        .height = (float)vk->swap_extent.height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    VkRect2D sc3d = {{(int32_t)sx, 0}, {vk->swap_extent.width - sx, vk->swap_extent.height}};
    vkCmdSetViewport(cmd, 0, 1, &vp3d);
    vkCmdSetScissor(cmd, 0, 1, &sc3d);

    VkDeviceSize zero = 0;

    if (r3_n > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->tri3d_pipeline);
        vkCmdPushConstants(cmd, vk->line_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->view_proj);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->rect3d_vb[fi].buf, &zero);
        vkCmdDraw(cmd, (uint32_t)r3_n, 1, 0, 0);
    }

    if (img3d_n > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->image3d_pipeline);
        vkCmdPushConstants(cmd, vk->text_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->view_proj);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->img3d_vb[fi].buf, &zero);
        for (size_t i = 0; i < img3d_n; ++i) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->text_pipe_layout, 0, 1, &img3d_sets[i], 0, NULL);
            vkCmdDraw(cmd, 6u, 1u, (uint32_t)(i * 6u), 0u);
        }
    }

    if (t3_n > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->text3d_pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->text_pipe_layout, 0, 1, &vk->tex_ds, 0, NULL);
        vkCmdPushConstants(cmd, vk->text_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->view_proj);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->text3d_vb[fi].buf, &zero);
        vkCmdDraw(cmd, (uint32_t)t3_n, 1, 0, 0);
    }

    if (line_n > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->line_pipeline);
        vkCmdPushConstants(cmd, vk->line_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->view_proj);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->line_vb[fi].buf, &zero);
        vkCmdDraw(cmd, (uint32_t)line_n, 1, 0, 0);
    }

    if (pt_n > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->point_pipeline);
        vkCmdPushConstants(cmd, vk->line_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->view_proj);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->point_vb[fi].buf, &zero);
        vkCmdDraw(cmd, (uint32_t)pt_n, 1, 0, 0);
    }

    /* Left pane 2D document (clipped to [0, split_x)) */
    if (sx > 0 && (dr_n > 0 || dt_n > 0)) {
        VkRect2D sc_left = {{0, 0}, {sx, vk->swap_extent.height}};
        vkCmdSetViewport(cmd, 0, 1, &full_vp);
        vkCmdSetScissor(cmd, 0, 1, &sc_left);

        if (dr_n > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->tri2d_pipeline);
            vkCmdPushConstants(cmd, vk->line_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->hud_proj);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vk->doc2d_rect_vb[fi].buf, &zero);
            vkCmdDraw(cmd, (uint32_t)dr_n, 1, 0, 0);
        }
        if (dt_n > 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->text_pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->text_pipe_layout, 0, 1, &vk->tex_ds, 0, NULL);
            vkCmdPushConstants(cmd, vk->text_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->hud_proj);
            vkCmdBindVertexBuffers(cmd, 0, 1, &vk->doc2d_text_vb[fi].buf, &zero);
            vkCmdDraw(cmd, (uint32_t)dt_n, 1, 0, 0);
        }
    }

    /* Full-window overlay (divider + HUD) */
    vkCmdSetViewport(cmd, 0, 1, &full_vp);
    vkCmdSetScissor(cmd, 0, 1, &full_sc);

    if (r2_n > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->tri2d_pipeline);
        vkCmdPushConstants(cmd, vk->line_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->hud_proj);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->rect2d_vb[fi].buf, &zero);
        vkCmdDraw(cmd, (uint32_t)r2_n, 1, 0, 0);
    }

    if (img2d_n > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->image2d_pipeline);
        vkCmdPushConstants(cmd, vk->text_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->hud_proj);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->img2d_vb[fi].buf, &zero);
        for (size_t i = 0; i < img2d_n; ++i) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->text_pipe_layout, 0, 1, &img2d_sets[i], 0, NULL);
            vkCmdDraw(cmd, 6u, 1u, (uint32_t)(i * 6u), 0u);
        }
    }

    if (t2_n > 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->text_pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->text_pipe_layout, 0, 1, &vk->tex_ds, 0, NULL);
        vkCmdPushConstants(cmd, vk->text_pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(td3_mat4), &frame->hud_proj);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->text2d_vb[fi].buf, &zero);
        vkCmdDraw(cmd, (uint32_t)t2_n, 1, 0, 0);
    }

    vkCmdEndRenderPass(cmd);
    VkResult end_res = vkEndCommandBuffer(cmd);
    if (end_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkEndCommandBuffer failed (%d)\n", (int)end_res);
        return false;
    }

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &vk->img_avail[fi],
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &vk->render_done[fi],
    };
    VkResult sub_res = vkQueueSubmit(vk->graphics_queue, 1, &si, vk->in_flight[fi]);
    if (sub_res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkQueueSubmit failed (%d)\n", (int)sub_res);
        return false;
    }

    VkPresentInfoKHR pi = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &vk->render_done[fi],
        .swapchainCount = 1,
        .pSwapchains = &vk->swapchain,
        .pImageIndices = &img_idx,
    };
    res = vkQueuePresentKHR(vk->present_queue, &pi);
    if (res == VK_ERROR_OUT_OF_DATE_KHR || res == VK_SUBOPTIMAL_KHR) {
        if (!recreate_swapchain(vk, wl)) {
            return false;
        }
    } else if (res != VK_SUCCESS) {
        fprintf(stderr, "td3_vk: vkQueuePresentKHR failed (%d)\n", (int)res);
        return false;
    }

    vk->frame_idx = (fi + 1u) % TD3_MAX_FRAMES_IN_FLIGHT;
    return true;
}
