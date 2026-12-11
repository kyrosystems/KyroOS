#include "kyrovk.h"
#include <kyroos_gfx.h>
#include <kyroolib.h>
#include <string.h>

struct VkInstance_T {
    char name[64];
};

struct VkPhysicalDevice_T {
    char name[64];
    uint32_t device_id;
};

struct VkDevice_T {
    VkPhysicalDevice phys_dev;
};

struct VkQueue_T {
    VkDevice device;
};

struct VkCommandPool_T {
    VkDevice device;
};

struct VkCommandBuffer_T {
    VkCommandPool pool;
};

struct VkSwapchainKHR_T {
    VkDevice device;
    uint32_t width, height;
};

static struct VkInstance_T g_instance;
static struct VkPhysicalDevice_T g_phys_dev = {
    .name = "KyroVK software rasterizer (CPU)",
    .device_id = 0
};
static struct VkDevice_T g_device;
static struct VkQueue_T g_queue;
static struct VkCommandPool_T g_cmd_pool;
static struct VkCommandBuffer_T g_cmd_buf;
static struct VkSwapchainKHR_T g_swapchain;

// 32-bit software Z-buffer (depth buffer)
static uint32_t *g_depth_buffer = NULL;
static uint32_t g_db_width = 0;
static uint32_t g_db_height = 0;

void vkClearDepthBuffer(void) {
    uint32_t w = gfx_get_width();
    uint32_t h = gfx_get_height();
    if (!w || !h || (size_t)w*h > SIZE_MAX/sizeof(uint32_t)) return;
    if (!g_depth_buffer || g_db_width != w || g_db_height != h) {
        uint32_t *new_depth = realloc(g_depth_buffer,(size_t)w*h*sizeof(uint32_t));
        if (!new_depth) return;
        g_depth_buffer = new_depth;
        g_db_width = w;
        g_db_height = h;
    }
    if (kyrovk_depth(g_depth_buffer,UINT32_MAX)) return;
    kyrovk_fill(g_depth_buffer,(size_t)w*h,UINT32_MAX);
}

static inline float edge_cross(float x0, float y0, float x1, float y1, float px, float py) {
    return (px - x0) * (y1 - y0) - (py - y0) * (x1 - x0);
}

void vkRasterizeTriangle(const VkVertex3D *v0, const VkVertex3D *v1, const VkVertex3D *v2) {
    if (!g_depth_buffer || g_db_width != gfx_get_width() || g_db_height != gfx_get_height()) return;
    kyrovk_triangle(v0,v1,v2,g_depth_buffer,false);
}

void kyrovk_triangle(const VkVertex3D *v0, const VkVertex3D *v1, const VkVertex3D *v2,
                     uint32_t *depth, bool normalized) {
    uint32_t w = gfx_get_width(), h = gfx_get_height(), pitch = gfx_get_pitch()/4;
    if (!v0 || !v1 || !v2 || !w || !h || pitch < w) return;
    const VkVertex3D *verts[] = {v0,v1,v2};
    for (int i=0; i<3; i++)
        if (!__builtin_isfinite(verts[i]->z) || !(__builtin_fabsf(verts[i]->x)<1e8f) ||
            !(__builtin_fabsf(verts[i]->y)<1e8f)) return;

    float x0 = v0->x, y0 = v0->y, z0 = v0->z;
    float x1 = v1->x, y1 = v1->y, z1 = v1->z;
    float x2 = v2->x, y2 = v2->y, z2 = v2->z;

    float area = edge_cross(x0, y0, x1, y1, x2, y2);
    if (area <= 0.0f) return;
    if (kyrovk_enqueue(v0,v1,v2,depth,normalized)) return;
    uint32_t *fb = gfx_get_buffer();
    if (!fb) return;
    float scale = normalized ? 4294967040.0f : 65536.0f;
    float far_z = normalized ? 1.0f : 65535.0f;

    float inv_area = 1.0f / area;

    int min_x = (int)x0; if ((int)x1 < min_x) min_x = (int)x1; if ((int)x2 < min_x) min_x = (int)x2;
    int max_x = (int)x0; if ((int)x1 > max_x) max_x = (int)x1; if ((int)x2 > max_x) max_x = (int)x2;
    int min_y = (int)y0; if ((int)y1 < min_y) min_y = (int)y1; if ((int)y2 < min_y) min_y = (int)y2;
    int max_y = (int)y0; if ((int)y1 > max_y) max_y = (int)y1; if ((int)y2 > max_y) max_y = (int)y2;

    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x >= (int)w) max_x = (int)w - 1;
    if (max_y >= (int)h) max_y = (int)h - 1;
    if (min_x > max_x || min_y > max_y) return;

    uint32_t color = v0->color;
    bool gradient = normalized && (color != v1->color || color != v2->color);
    float start_px = (float)min_x + 0.5f;
    float start_py = (float)min_y + 0.5f;

    float w0_dx = (y2 - y1), w0_dy = -(x2 - x1);
    float w1_dx = (y0 - y2), w1_dy = -(x0 - x2);
    float w2_dx = (y1 - y0), w2_dy = -(x1 - x0);

    float w0_row = edge_cross(x1, y1, x2, y2, start_px, start_py);
    float w1_row = edge_cross(x2, y2, x0, y0, start_px, start_py);
    float w2_row = edge_cross(x0, y0, x1, y1, start_px, start_py);

    float z_dx = (w0_dx * z0 + w1_dx * z1 + w2_dx * z2) * inv_area;

    for (int y = min_y; y <= max_y; y++) {
        float w0 = w0_row;
        float w1 = w1_row;
        float w2 = w2_row;
        float z = (w0 * z0 + w1 * z1 + w2 * z2) * inv_area;
        size_t row_offset = (size_t)y * w;
        uint32_t *row = fb + (size_t)y * pitch;
        bool entered = false;
        for (int x = min_x; x <= max_x; x++) {
            if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                entered = true;
                if (z >= 0 && z <= far_z) {
                    uint32_t iz = (uint32_t)(z * scale);
                    size_t idx = row_offset + (unsigned)x;
                    if (!depth || iz < depth[idx]) {
                        if (depth) depth[idx] = iz;
                        if (!gradient) row[x] = color;
                        else {
                            uint32_t rgb = 0xff000000u;
                            for (int shift=0; shift<24; shift+=8) {
                                float value = (w0*((color>>shift)&255) + w1*((v1->color>>shift)&255) +
                                               w2*((v2->color>>shift)&255))*inv_area;
                                rgb |= ((uint32_t)(value+.5f)&255)<<shift;
                            }
                            row[x] = rgb;
                        }
                    }
                }
            } else if (entered) break; // A triangle covers one interval per scanline.
            w0 += w0_dx;
            w1 += w1_dx;
            w2 += w2_dx;
            z  += z_dx;
        }
        w0_row += w0_dy;
        w1_row += w1_dy;
        w2_row += w2_dy;
    }
}

VkResult vkCreateInstance(const VkInstanceCreateInfo* pCreateInfo, const void* pAllocator, VkInstance* pInstance) {
    (void)pAllocator;
    if (!pCreateInfo || !pInstance) return VK_ERROR_INITIALIZATION_FAILED;
    strncpy(g_instance.name, "KyroOS-Vulkan", 63);
    *pInstance = &g_instance;
    return VK_SUCCESS;
}

void vkDestroyInstance(VkInstance instance, const void* pAllocator) {
    (void)instance; (void)pAllocator;
}

VkResult vkEnumeratePhysicalDevices(VkInstance instance, uint32_t* pPhysicalDeviceCount, VkPhysicalDevice* pPhysicalDevices) {
    (void)instance;
    if (!pPhysicalDeviceCount) return VK_ERROR_INITIALIZATION_FAILED;
    if (!pPhysicalDevices) {
        *pPhysicalDeviceCount = 1;
        return VK_SUCCESS;
    }
    if (*pPhysicalDeviceCount < 1) return VK_INCOMPLETE;
    pPhysicalDevices[0] = &g_phys_dev;
    *pPhysicalDeviceCount = 1;
    return VK_SUCCESS;
}

void vkGetPhysicalDeviceProperties(VkPhysicalDevice physicalDevice, VkPhysicalDeviceProperties* pProperties) {
    (void)physicalDevice;
    if (!pProperties) return;
    memset(pProperties, 0, sizeof(VkPhysicalDeviceProperties));
    pProperties->apiVersion = 0; // Native subset, no Vulkan conformance claim.
    pProperties->driverVersion = 2;
    const kg_info *gpu = kyrovk_gpu();
    if (gpu) {
        pProperties->deviceType = gpu->type == KG_DEVICE_VIRGL ? 3 : gpu->type;
        pProperties->vendorID = gpu->vendor;
        pProperties->deviceID = gpu->device;
        strncpy(pProperties->deviceName,gpu->name,sizeof(gpu->name));
        return;
    }
    pProperties->deviceType = 4; // VK_PHYSICAL_DEVICE_TYPE_CPU
    strncpy(pProperties->deviceName, g_phys_dev.name, 255);
}

void vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice physicalDevice, uint32_t* pCount, VkQueueFamilyProperties* pProperties) {
    (void)physicalDevice;
    if (!pCount) return;
    if (!pProperties) {
        *pCount = 1;
        return;
    }
    if (!*pCount) return;
    pProperties[0].queueFlags = 1; // Graphics only
    pProperties[0].queueCount = 1;
    pProperties[0].timestampValidBits = 0;
    *pCount = 1;
}

VkResult vkCreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* pCreateInfo, const void* pAllocator, VkDevice* pDevice) {
    (void)pCreateInfo; (void)pAllocator;
    if (!pDevice) return VK_ERROR_INITIALIZATION_FAILED;
    g_device.phys_dev = physicalDevice;
    *pDevice = &g_device;
    return VK_SUCCESS;
}

void vkDestroyDevice(VkDevice device, const void* pAllocator) {
    (void)device; (void)pAllocator;
}

void vkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex, VkQueue* pQueue) {
    (void)queueFamilyIndex; (void)queueIndex;
    g_queue.device = device;
    *pQueue = &g_queue;
}

VkResult vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo* pCreateInfo, const void* pAllocator, VkCommandPool* pCommandPool) {
    (void)pCreateInfo; (void)pAllocator;
    g_cmd_pool.device = device;
    *pCommandPool = &g_cmd_pool;
    return VK_SUCCESS;
}

void vkDestroyCommandPool(VkDevice device, VkCommandPool commandPool, const void* pAllocator) {
    (void)device; (void)commandPool; (void)pAllocator;
}

VkResult vkAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* pAllocateInfo, VkCommandBuffer* pCommandBuffers) {
    (void)device; (void)pAllocateInfo;
    g_cmd_buf.pool = &g_cmd_pool;
    pCommandBuffers[0] = &g_cmd_buf;
    return VK_SUCCESS;
}

VkResult vkBeginCommandBuffer(VkCommandBuffer commandBuffer, const VkCommandBufferBeginInfo* pBeginInfo) {
    (void)commandBuffer; (void)pBeginInfo;
    return VK_SUCCESS;
}

VkResult vkEndCommandBuffer(VkCommandBuffer commandBuffer) {
    (void)commandBuffer;
    return VK_SUCCESS;
}

VkResult vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo, const void* pAllocator, VkSwapchainKHR* pSwapchain) {
    (void)pAllocator;
    if (!pSwapchain || !pCreateInfo || device != &g_device || gfx_init() != 0)
        return VK_ERROR_INITIALIZATION_FAILED;
    uint32_t w = gfx_get_width(), h = gfx_get_height();
    if ((pCreateInfo->imageExtent.width && pCreateInfo->imageExtent.width != w) ||
        (pCreateInfo->imageExtent.height && pCreateInfo->imageExtent.height != h))
        return VK_ERROR_INITIALIZATION_FAILED;
    vkClearDepthBuffer();
    if (!g_depth_buffer || g_db_width != w || g_db_height != h) return VK_ERROR_OUT_OF_HOST_MEMORY;
    g_swapchain.device = device;
    g_swapchain.width = w;
    g_swapchain.height = h;
    *pSwapchain = &g_swapchain;
    return VK_SUCCESS;
}

void vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const void* pAllocator) {
    (void)device; (void)pAllocator;
    if (swapchain != &g_swapchain) return;
    g_swapchain.device = NULL;
    if (g_depth_buffer) {
        free(g_depth_buffer);
        g_depth_buffer = NULL;
    }
}

VkResult vkQueueSubmit(VkQueue queue, uint32_t submitCount, const VkSubmitInfo* pSubmits, void* fence) {
    (void)queue; (void)submitCount; (void)pSubmits; (void)fence;
    return VK_SUCCESS;
}

VkResult vkQueueWaitIdle(VkQueue queue) {
    (void)queue;
    return VK_SUCCESS;
}

VkResult vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo) {
    if (queue != &g_queue || !pPresentInfo || pPresentInfo->swapchainCount != 1 ||
        !pPresentInfo->pSwapchains || pPresentInfo->pSwapchains[0] != &g_swapchain ||
        g_swapchain.device != &g_device || g_swapchain.width != gfx_get_width() ||
        g_swapchain.height != gfx_get_height()) return VK_ERROR_INITIALIZATION_FAILED;
    if (pPresentInfo->waitSemaphoreCount || (pPresentInfo->pImageIndices && *pPresentInfo->pImageIndices))
        return VK_ERROR_FEATURE_NOT_PRESENT;
    VkResult result = gfx_platform_present() ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
    if (pPresentInfo->pResults) pPresentInfo->pResults[0] = result;
    return result;
}

// The native 2D and GL APIs draw to the same single-image surface as KyroVK.
void kyrovk_present(void) {
    if (!gfx_get_width() || !gfx_get_height()) return;
    g_device.phys_dev = &g_phys_dev;
    g_queue.device = &g_device;
    g_swapchain.device = &g_device;
    g_swapchain.width = gfx_get_width();
    g_swapchain.height = gfx_get_height();
    VkSwapchainKHR chain = &g_swapchain;
    VkPresentInfoKHR info = {.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                             .swapchainCount=1, .pSwapchains=&chain};
    vkQueuePresentKHR(&g_queue,&info);
}

void vkCmdBeginRenderPass(VkCommandBuffer commandBuffer, const VkRenderPassBeginInfo* pRenderPassBegin, uint32_t contents) {
    (void)commandBuffer; (void)contents;
    if (pRenderPassBegin && pRenderPassBegin->clearValueCount > 0) {
        const VkClearValue *cv = pRenderPassBegin->pClearValues;
        uint32_t r = (uint32_t)(cv[0].color.float32[0] * 255.0f);
        uint32_t g = (uint32_t)(cv[0].color.float32[1] * 255.0f);
        uint32_t b = (uint32_t)(cv[0].color.float32[2] * 255.0f);
        uint32_t a = (uint32_t)(cv[0].color.float32[3] * 255.0f);
        uint32_t color = (a << 24) | (r << 16) | (g << 8) | b;
        gfx_clear(color);
    }
    vkClearDepthBuffer();
}

void vkCmdEndRenderPass(VkCommandBuffer commandBuffer) {
    (void)commandBuffer;
}

void vkCmdBindPipeline(VkCommandBuffer commandBuffer, uint32_t pipelineBindPoint, VkPipeline pipeline) {
    (void)commandBuffer; (void)pipelineBindPoint; (void)pipeline;
}

void vkCmdSetViewport(VkCommandBuffer commandBuffer, uint32_t firstViewport, uint32_t viewportCount, const VkViewport* pViewports) {
    (void)commandBuffer; (void)firstViewport; (void)viewportCount; (void)pViewports;
}

void vkCmdSetScissor(VkCommandBuffer commandBuffer, uint32_t firstScissor, uint32_t scissorCount, const VkRect2D* pScissors) {
    (void)commandBuffer; (void)firstScissor; (void)scissorCount; (void)pScissors;
}

void vkCmdDraw(VkCommandBuffer commandBuffer, uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
    (void)commandBuffer; (void)vertexCount; (void)instanceCount; (void)firstVertex; (void)firstInstance;
}
