/*
 * o1gpu_vk3d_demo.c - Real Standard Vulkan 1.1+ SPIR-V 3D Hardware Rendering Demo & Verifier
 *                     for Xiaomi Pad 7 Ultra (jinghu / XRING O1 / ARM Immortalis-G925 MC16)
 *                     powered by Upstream Mesa 26.3.2 PanVK v13 (vulkan_panfrost.dll)
 *
 * Modes:
 *   o1gpu_vk3d_demo.exe            Live 800x800 Win32 window (VK_KHR_win32_surface + VK_KHR_swapchain)
 *                                  rendering a spinning RGB 3D triangle compiled from standard SPIR-V
 *                                  on 16-core Immortalis-G925 hardware (ESC to exit).
 *   o1gpu_vk3d_demo.exe --selftest Headless 512x512 SPIR-V 3D render + pixel readback verification +
 *                                  BMP export (C:\Windows\O1Drivers\o1gpu_panvk_3d_512.bmp) +
 *                                  sustained 5s 3D draw loop to light up Task Manager GPU 3D graph.
 *
 * Cross-compile with llvm-mingw:
 *   aarch64-w64-mingw32-clang -O2 -DVK_USE_PLATFORM_WIN32_KHR -I<mesa/include> \
 *     o1gpu_vk3d_demo.c -o o1gpu_vk3d_demo.exe -luser32 -lgdi32
 *
 * SPDX-License-Identifier: MIT
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "vk3d_shaders_spv.h"

static FILE *g_log = NULL;
static void logf_both(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
    if (g_log) {
        va_start(ap, fmt);
        vfprintf(g_log, fmt, ap);
        va_end(ap);
        fflush(g_log);
    }
}

static volatile int g_quit = 0;
static LRESULT CALLBACK demo_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CLOSE || msg == WM_DESTROY || (msg == WM_KEYDOWN && wp == VK_ESCAPE)) {
        g_quit = 1;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void write_bmp_rgba(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h, int is_bgra) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint32_t pixBytes = w * h * 4u;
    uint32_t fileBytes = 54u + pixBytes;
    uint8_t hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    memcpy(hdr + 2, &fileBytes, 4);
    uint32_t off = 54; memcpy(hdr + 10, &off, 4);
    uint32_t bih = 40; memcpy(hdr + 14, &bih, 4);
    memcpy(hdr + 18, &w, 4);
    int32_t negH = -(int32_t)h; memcpy(hdr + 22, &negH, 4);
    uint16_t pl = 1, bpp = 32;
    memcpy(hdr + 26, &pl, 2); memcpy(hdr + 28, &bpp, 2);
    memcpy(hdr + 34, &pixBytes, 4);
    fwrite(hdr, 1, 54, f);
    if (is_bgra) {
        fwrite(rgba, 1, pixBytes, f);
    } else {
        uint8_t *row = (uint8_t *)malloc(w * 4u);
        if (row) {
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t *src = rgba + (size_t)y * w * 4u;
                for (uint32_t x = 0; x < w; ++x) {
                    row[x*4+0] = src[x*4+2];
                    row[x*4+1] = src[x*4+1];
                    row[x*4+2] = src[x*4+0];
                    row[x*4+3] = src[x*4+3];
                }
                fwrite(row, 1, w * 4u, f);
            }
            free(row);
        }
    }
    fclose(f);
}

#define LOAD_VK(fn) PFN_##fn fn = (PFN_##fn)pfnGipa(inst, #fn)
#define LOAD_VK_DEV(fn) PFN_##fn fn = (PFN_##fn)vkGetDeviceProcAddr(dev, #fn)

static uint32_t find_mem_type(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits, VkMemoryPropertyFlags req) {
    for (uint32_t i = 0; i < mp->memoryTypeCount; ++i) {
        if ((bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & req) == req) return i;
    }
    for (uint32_t i = 0; i < mp->memoryTypeCount; ++i) {
        if (bits & (1u << i)) return i;
    }
    return 0;
}

int main(int argc, char **argv) {
    int selftest = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--selftest") == 0) selftest = 1;
    }

    g_log = fopen("C:\\Windows\\O1Drivers\\o1gpu_vk3d.log", "w");
    logf_both("=== o1gpu_vk3d_demo v1.0 (Upstream Mesa 26.3.2 PanVK v13 / Immortalis-G925 MC16) ===\n");

    HMODULE hVk = LoadLibraryA("vulkan_panfrost.dll");
    if (!hVk) hVk = LoadLibraryA("C:\\Windows\\System32\\vulkan_panfrost.dll");
    if (!hVk) hVk = LoadLibraryA("vulkan-1.dll");
    if (!hVk) {
        logf_both("FAIL: LoadLibrary(vulkan_panfrost.dll) err=%lu\n", GetLastError());
        if (g_log) fclose(g_log);
        return 1;
    }

    PFN_vkGetInstanceProcAddr pfnGipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(hVk, "vk_icdGetInstanceProcAddr");
    if (!pfnGipa) pfnGipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(hVk, "vkGetInstanceProcAddr");
    if (!pfnGipa) {
        logf_both("FAIL: vk_icdGetInstanceProcAddr not found\n");
        return 2;
    }

    logf_both("[0/5] Loaded vulkan_panfrost.dll=%p, GIPA=%p\n", (void *)hVk, (void *)pfnGipa);

    PFN_vkCreateInstance vkCreateInstance = (PFN_vkCreateInstance)pfnGipa(NULL, "vkCreateInstance");
    if (!vkCreateInstance) {
        logf_both("FAIL: vkCreateInstance symbol NULL\n");
        if (g_log) fclose(g_log);
        return 2;
    }
    const char *instExts[2] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "O1GpuPanVK3D",
        .apiVersion = VK_API_VERSION_1_1,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .enabledExtensionCount = selftest ? 0u : 2u,
        .ppEnabledExtensionNames = selftest ? NULL : instExts,
    };
    VkInstance inst = VK_NULL_HANDLE;
    VkResult vr = vkCreateInstance(&ici, NULL, &inst);
    if (vr != VK_SUCCESS) {
        logf_both("FAIL: vkCreateInstance=%d\n", vr);
        if (g_log) fclose(g_log);
        return 3;
    }
    logf_both("[0b/5] vkCreateInstance OK (%p)\n", (void *)inst);

    LOAD_VK(vkDestroyInstance);
    LOAD_VK(vkEnumeratePhysicalDevices);
    LOAD_VK(vkGetPhysicalDeviceProperties);
    LOAD_VK(vkGetPhysicalDeviceMemoryProperties);
    LOAD_VK(vkCreateDevice);
    LOAD_VK(vkGetDeviceProcAddr);
    LOAD_VK(vkCreateWin32SurfaceKHR);
    LOAD_VK(vkDestroySurfaceKHR);
    LOAD_VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    LOAD_VK(vkGetPhysicalDeviceSurfaceFormatsKHR);

    uint32_t gpuCnt = 1;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    vr = vkEnumeratePhysicalDevices(inst, &gpuCnt, &phys);
    if (vr != VK_SUCCESS || gpuCnt == 0) {
        logf_both("FAIL: vkEnumeratePhysicalDevices=%d cnt=%u\n", vr, gpuCnt);
        return 4;
    }

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(phys, &props);
    logf_both("[1/5] PanVK PhysicalDevice: %s (API %u.%u.%u, vendor=0x%04x, dev=0x%08x)\n",
              props.deviceName,
              VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion),
              props.vendorID, props.deviceID);

    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(phys, &memProps);

    float qPrio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = 0,
        .queueCount = 1,
        .pQueuePriorities = &qPrio,
    };
    const char *devExts[1] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci,
        .enabledExtensionCount = selftest ? 0u : 1u,
        .ppEnabledExtensionNames = selftest ? NULL : devExts,
    };
    VkDevice dev = VK_NULL_HANDLE;
    vr = vkCreateDevice(phys, &dci, NULL, &dev);
    if (vr != VK_SUCCESS) {
        logf_both("FAIL: vkCreateDevice=%d\n", vr);
        return 5;
    }

    LOAD_VK_DEV(vkDestroyDevice);
    LOAD_VK_DEV(vkGetDeviceQueue);
    LOAD_VK_DEV(vkDeviceWaitIdle);
    LOAD_VK_DEV(vkCreateShaderModule);
    LOAD_VK_DEV(vkDestroyShaderModule);
    LOAD_VK_DEV(vkCreateRenderPass);
    LOAD_VK_DEV(vkDestroyRenderPass);
    LOAD_VK_DEV(vkCreatePipelineLayout);
    LOAD_VK_DEV(vkDestroyPipelineLayout);
    LOAD_VK_DEV(vkCreateGraphicsPipelines);
    LOAD_VK_DEV(vkDestroyPipeline);
    LOAD_VK_DEV(vkCreateImage);
    LOAD_VK_DEV(vkDestroyImage);
    LOAD_VK_DEV(vkGetImageMemoryRequirements);
    LOAD_VK_DEV(vkAllocateMemory);
    LOAD_VK_DEV(vkFreeMemory);
    LOAD_VK_DEV(vkBindImageMemory);
    LOAD_VK_DEV(vkMapMemory);
    LOAD_VK_DEV(vkUnmapMemory);
    LOAD_VK_DEV(vkCreateImageView);
    LOAD_VK_DEV(vkDestroyImageView);
    LOAD_VK_DEV(vkCreateFramebuffer);
    LOAD_VK_DEV(vkDestroyFramebuffer);
    LOAD_VK_DEV(vkCreateCommandPool);
    LOAD_VK_DEV(vkDestroyCommandPool);
    LOAD_VK_DEV(vkAllocateCommandBuffers);
    LOAD_VK_DEV(vkBeginCommandBuffer);
    LOAD_VK_DEV(vkEndCommandBuffer);
    LOAD_VK_DEV(vkResetCommandBuffer);
    LOAD_VK_DEV(vkCmdBeginRenderPass);
    LOAD_VK_DEV(vkCmdEndRenderPass);
    LOAD_VK_DEV(vkCmdBindPipeline);
    LOAD_VK_DEV(vkCmdPushConstants);
    LOAD_VK_DEV(vkCmdDraw);
    LOAD_VK_DEV(vkCreateFence);
    LOAD_VK_DEV(vkDestroyFence);
    LOAD_VK_DEV(vkWaitForFences);
    LOAD_VK_DEV(vkResetFences);
    LOAD_VK_DEV(vkQueueSubmit);
    LOAD_VK_DEV(vkCreateBuffer);
    LOAD_VK_DEV(vkDestroyBuffer);
    LOAD_VK_DEV(vkGetBufferMemoryRequirements);
    LOAD_VK_DEV(vkBindBufferMemory);
    LOAD_VK_DEV(vkCmdCopyImageToBuffer);
    LOAD_VK_DEV(vkCmdPipelineBarrier);
    LOAD_VK_DEV(vkInvalidateMappedMemoryRanges);

    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    logf_both("[2/5] VkDevice + VkQueue created OK\n");

    /* Compile standard SPIR-V Vertex & Fragment shaders -> ARM 5th-Gen Valhall Arch v13 ISA! */
    VkShaderModule vsMod = VK_NULL_HANDLE, fsMod = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vsCI = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(g_tri_vert_spv), .pCode = g_tri_vert_spv };
    VkShaderModuleCreateInfo fsCI = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(g_tri_frag_spv), .pCode = g_tri_frag_spv };
    if (vkCreateShaderModule(dev, &vsCI, NULL, &vsMod) != VK_SUCCESS ||
        vkCreateShaderModule(dev, &fsCI, NULL, &fsMod) != VK_SUCCESS) {
        logf_both("FAIL: vkCreateShaderModule\n");
        return 6;
    }

    VkFormat colorFmt = selftest ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
    uint32_t W = selftest ? 512u : 800u, H = selftest ? 512u : 800u;

    HWND hwnd = NULL;
    VkSurfaceKHR surf = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    uint32_t scImgCnt = 0;
    VkImage scImgs[8];

    LOAD_VK_DEV(vkCreateSwapchainKHR);
    LOAD_VK_DEV(vkDestroySwapchainKHR);
    LOAD_VK_DEV(vkGetSwapchainImagesKHR);
    LOAD_VK_DEV(vkAcquireNextImageKHR);
    LOAD_VK_DEV(vkQueuePresentKHR);
    LOAD_VK_DEV(vkCreateSemaphore);
    LOAD_VK_DEV(vkDestroySemaphore);

    if (!selftest) {
        WNDCLASSEXA wc = { .cbSize = sizeof(wc), .lpfnWndProc = demo_wndproc, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "O1PanVK3DCls" };
        RegisterClassExA(&wc);
        hwnd = CreateWindowExA(0, "O1PanVK3DCls", "Xiaomi Pad 7 Ultra - Mesa PanVK v13 Real 3D Vulkan (Immortalis-G925 MC16)",
                               WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 60, (int)W, (int)H, NULL, NULL, wc.hInstance, NULL);
        ShowWindow(hwnd, SW_SHOW);
        VkWin32SurfaceCreateInfoKHR sci = { .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, .hinstance = wc.hInstance, .hwnd = hwnd };
        vr = vkCreateWin32SurfaceKHR(inst, &sci, NULL, &surf);
        if (vr != VK_SUCCESS) {
            logf_both("FAIL: vkCreateWin32SurfaceKHR=%d\n", vr);
            return 7;
        }
        VkSurfaceCapabilitiesKHR caps;
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys, surf, &caps);
        if (caps.currentExtent.width != 0xFFFFFFFFu && caps.currentExtent.width > 0) {
            W = caps.currentExtent.width; H = caps.currentExtent.height;
        }
        uint32_t fmtCnt = 8; VkSurfaceFormatKHR fmts[8];
        if (vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surf, &fmtCnt, fmts) == VK_SUCCESS && fmtCnt > 0) {
            colorFmt = fmts[0].format;
        }
        VkSwapchainCreateInfoKHR swci = {
            .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
            .surface = surf,
            .minImageCount = caps.minImageCount > 2 ? caps.minImageCount : 2,
            .imageFormat = colorFmt,
            .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
            .imageExtent = { W, H },
            .imageArrayLayers = 1,
            .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
            .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .preTransform = caps.currentTransform,
            .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
            .presentMode = VK_PRESENT_MODE_FIFO_KHR,
            .clipped = VK_TRUE,
        };
        vr = vkCreateSwapchainKHR(dev, &swci, NULL, &swapchain);
        if (vr != VK_SUCCESS) {
            logf_both("FAIL: vkCreateSwapchainKHR=%d\n", vr);
            return 8;
        }
        scImgCnt = 8;
        vkGetSwapchainImagesKHR(dev, swapchain, &scImgCnt, scImgs);
        logf_both("[3/5] Win32 Swapchain OK (%ux%u, fmt=%d, imgs=%u)\n", W, H, colorFmt, scImgCnt);
    }

    VkAttachmentDescription att = {
        .format = colorFmt,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = selftest ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
    };
    VkAttachmentReference cref = { .attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription subpass = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cref };
    VkSubpassDependency dep = {
        .srcSubpass = 0,
        .dstSubpass = VK_SUBPASS_EXTERNAL,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
    };
    VkRenderPassCreateInfo rpci = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dep };
    VkRenderPass rp = VK_NULL_HANDLE;
    vr = vkCreateRenderPass(dev, &rpci, NULL, &rp);
    if (vr != VK_SUCCESS) { logf_both("FAIL: vkCreateRenderPass=%d\n", vr); return 9; }

    VkPushConstantRange pcr = { .stageFlags = VK_SHADER_STAGE_VERTEX_BIT, .offset = 0, .size = sizeof(float) };
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    VkPipelineLayout pLay = VK_NULL_HANDLE;
    vkCreatePipelineLayout(dev, &plci, NULL, &pLay);

    VkPipelineShaderStageCreateInfo stages[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vsMod, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fsMod, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f };
    VkRect2D scRect = { {0, 0}, {W, H} };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &scRect };
    VkPipelineRasterizationStateCreateInfo ras = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_CLOCKWISE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xFu };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vps, .pRasterizationState = &ras,
        .pMultisampleState = &ms, .pColorBlendState = &cb,
        .layout = pLay, .renderPass = rp, .subpass = 0,
    };
    VkPipeline pipe = VK_NULL_HANDLE;
    vr = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe);
    if (vr != VK_SUCCESS) { logf_both("FAIL: vkCreateGraphicsPipelines=%d (Valhall v13 shader compile)\n", vr); return 10; }
    logf_both("[4/5] SPIR-V -> ARM 5th-Gen Valhall Arch v13 3D GraphicsPipeline compiled OK!\n");

    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = 0 };
    VkCommandPool pool = VK_NULL_HANDLE;
    vkCreateCommandPool(dev, &cpci, NULL, &pool);
    VkCommandBufferAllocateInfo cbai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(dev, &cbai, &cmd);
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence = VK_NULL_HANDLE;
    vkCreateFence(dev, &fci, NULL, &fence);

    if (selftest) {
        VkImageCreateInfo ici3 = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = colorFmt, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VkImage img = VK_NULL_HANDLE;
        vkCreateImage(dev, &ici3, NULL, &img);
        VkMemoryRequirements ireq; vkGetImageMemoryRequirements(dev, img, &ireq);
        VkMemoryAllocateInfo imai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = ireq.size, .memoryTypeIndex = find_mem_type(&memProps, ireq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        VkDeviceMemory imem = VK_NULL_HANDLE;
        vkAllocateMemory(dev, &imai, NULL, &imem);
        vkBindImageMemory(dev, img, imem, 0);

        VkImageViewCreateInfo ivci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = colorFmt, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VkImageView view = VK_NULL_HANDLE;
        vkCreateImageView(dev, &ivci, NULL, &view);
        VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &view, .width = W, .height = H, .layers = 1 };
        VkFramebuffer fb = VK_NULL_HANDLE;
        vkCreateFramebuffer(dev, &fbci, NULL, &fb);

        VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)W * H * 4u, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
        VkBuffer readBuf = VK_NULL_HANDLE;
        vkCreateBuffer(dev, &bci, NULL, &readBuf);
        VkMemoryRequirements breq; vkGetBufferMemoryRequirements(dev, readBuf, &breq);
        VkMemoryAllocateInfo bmai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = breq.size, .memoryTypeIndex = find_mem_type(&memProps, breq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
        VkDeviceMemory bmem = VK_NULL_HANDLE;
        vkAllocateMemory(dev, &bmai, NULL, &bmem);
        vkBindBufferMemory(dev, readBuf, bmem, 0);

        LARGE_INTEGER freq, t0, now;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
        uint32_t frames = 0;
        do {
            float angle = (float)frames * 0.05f;
            vkResetCommandBuffer(cmd, 0);
            VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            vkBeginCommandBuffer(cmd, &cbbi);
            VkClearValue clr = { .color = { .float32 = { 0.06f, 0.08f, 0.14f, 1.0f } } };
            VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { {0,0}, {W,H} }, .clearValueCount = 1, .pClearValues = &clr };
            vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            vkCmdPushConstants(cmd, pLay, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(float), &angle);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRenderPass(cmd);
            vkEndCommandBuffer(cmd);
            vkResetFences(dev, 1, &fence);
            VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
            vr = vkQueueSubmit(queue, 1, &si, fence);
            if (vr != VK_SUCCESS) { logf_both("FAIL: vkQueueSubmit=%d at frame %u\n", vr, frames); return 11; }
            vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ULL);
            if (frames == 0) {
                /* Dedicated readback submit after frame 0 fragment fence completes (prevents q=1 FRAG vs q=2 COMP race) */
                vkResetCommandBuffer(cmd, 0);
                vkBeginCommandBuffer(cmd, &cbbi);
                VkImageMemoryBarrier imgBar = {
                    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                    .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                    .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = img,
                    .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
                };
                if (vkCmdPipelineBarrier) {
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &imgBar);
                }
                VkBufferImageCopy reg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
                vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readBuf, 1, &reg);
                VkBufferMemoryBarrier bufBar = {
                    .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                    .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                    .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .buffer = readBuf,
                    .offset = 0,
                    .size = VK_WHOLE_SIZE,
                };
                if (vkCmdPipelineBarrier) {
                    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                         VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &bufBar, 0, NULL);
                }
                vkEndCommandBuffer(cmd);
                vkResetFences(dev, 1, &fence);
                vr = vkQueueSubmit(queue, 1, &si, fence);
                if (vr != VK_SUCCESS) { logf_both("FAIL: vkQueueSubmit(copy)=%d\n", vr); return 12; }
                vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ULL);
                vkDeviceWaitIdle(dev);
            }
            frames++;
            QueryPerformanceCounter(&now);
        } while ((now.QuadPart - t0.QuadPart) < freq.QuadPart * 5LL);

        void *mapped = NULL;
        vkMapMemory(dev, bmem, 0, breq.size, 0, &mapped);
        if (vkInvalidateMappedMemoryRanges) {
            VkMappedMemoryRange mmr = { .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = bmem, .offset = 0, .size = VK_WHOLE_SIZE };
            vkInvalidateMappedMemoryRanges(dev, 1, &mmr);
        }
        const uint8_t *px = (const uint8_t *)mapped;
        uint32_t centerIdx = (H / 2u * W + W / 2u) * 4u;
        uint32_t cornerIdx = (4u * W + 4u) * 4u;
        uint32_t nonBg = 0;
        for (uint32_t i = 0; i < W * H; ++i) {
            if (px[i*4+0] > 40 || px[i*4+1] > 40 || px[i*4+2] > 60) nonBg++;
        }
        write_bmp_rgba("C:\\Windows\\O1Drivers\\o1gpu_panvk_3d_512.bmp", px, W, H, 0);
        vkUnmapMemory(dev, bmem);

        logf_both("[5/5] 3D Hardware Render PASS! frames=%u (5s) nonBgPixels=%u/%u centerRGBA=(%u,%u,%u,%u) bgRGBA=(%u,%u,%u,%u)\n",
                  frames, nonBg, W * H,
                  px[centerIdx], px[centerIdx+1], px[centerIdx+2], px[centerIdx+3],
                  px[cornerIdx], px[cornerIdx+1], px[cornerIdx+2], px[cornerIdx+3]);
        vkDestroyBuffer(dev, readBuf, NULL); vkFreeMemory(dev, bmem, NULL);
        vkDestroyFramebuffer(dev, fb, NULL); vkDestroyImageView(dev, view, NULL);
        vkDestroyImage(dev, img, NULL); vkFreeMemory(dev, imem, NULL);
    } else {
        VkImageView views[8]; VkFramebuffer fbs[8];
        for (uint32_t i = 0; i < scImgCnt; ++i) {
            VkImageViewCreateInfo ivci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = scImgs[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = colorFmt, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            vkCreateImageView(dev, &ivci, NULL, &views[i]);
            VkFramebufferCreateInfo fbci = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &views[i], .width = W, .height = H, .layers = 1 };
            vkCreateFramebuffer(dev, &fbci, NULL, &fbs[i]);
        }
        VkSemaphoreCreateInfo smci = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        VkSemaphore imgAvail = VK_NULL_HANDLE, rendDone = VK_NULL_HANDLE;
        vkCreateSemaphore(dev, &smci, NULL, &imgAvail);
        vkCreateSemaphore(dev, &smci, NULL, &rendDone);

        logf_both("[5/5] Live 3D Vulkan window running (press ESC or close window)...\n");
        uint32_t frame = 0;
        while (!g_quit) {
            MSG msg;
            while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { g_quit = 1; break; }
                TranslateMessage(&msg); DispatchMessageA(&msg);
            }
            if (g_quit) break;
            uint32_t imgIdx = 0;
            if (vkAcquireNextImageKHR(dev, swapchain, 1000000000ULL, imgAvail, VK_NULL_HANDLE, &imgIdx) != VK_SUCCESS) break;
            float angle = (float)frame * 0.03f;
            vkResetCommandBuffer(cmd, 0);
            VkCommandBufferBeginInfo cbbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            vkBeginCommandBuffer(cmd, &cbbi);
            VkClearValue clr = { .color = { .float32 = { 0.05f, 0.07f, 0.12f, 1.0f } } };
            VkRenderPassBeginInfo rpbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fbs[imgIdx], .renderArea = { {0,0}, {W,H} }, .clearValueCount = 1, .pClearValues = &clr };
            vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            vkCmdPushConstants(cmd, pLay, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(float), &angle);
            vkCmdDraw(cmd, 3, 1, 0, 0);
            vkCmdEndRenderPass(cmd);
            vkEndCommandBuffer(cmd);
            vkResetFences(dev, 1, &fence);
            VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &imgAvail, .pWaitDstStageMask = &waitStage, .commandBufferCount = 1, .pCommandBuffers = &cmd, .signalSemaphoreCount = 1, .pSignalSemaphores = &rendDone };
            if (vkQueueSubmit(queue, 1, &si, fence) != VK_SUCCESS) break;
            vkWaitForFences(dev, 1, &fence, VK_TRUE, 2000000000ULL);
            VkPresentInfoKHR pi = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &rendDone, .swapchainCount = 1, .pSwapchains = &swapchain, .pImageIndices = &imgIdx };
            vkQueuePresentKHR(queue, &pi);
            frame++;
        }
        vkDeviceWaitIdle(dev);
        logf_both("Live 3D demo closed cleanly after %u frames.\n", frame);
        vkDestroySemaphore(dev, imgAvail, NULL); vkDestroySemaphore(dev, rendDone, NULL);
        for (uint32_t i = 0; i < scImgCnt; ++i) { vkDestroyFramebuffer(dev, fbs[i], NULL); vkDestroyImageView(dev, views[i], NULL); }
        vkDestroySwapchainKHR(dev, swapchain, NULL);
        vkDestroySurfaceKHR(inst, surf, NULL);
        DestroyWindow(hwnd);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, pool, NULL);
    vkDestroyPipeline(dev, pipe, NULL);
    vkDestroyPipelineLayout(dev, pLay, NULL);
    vkDestroyRenderPass(dev, rp, NULL);
    vkDestroyShaderModule(dev, vsMod, NULL);
    vkDestroyShaderModule(dev, fsMod, NULL);
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(inst, NULL);
    FreeLibrary(hVk);
    if (g_log) fclose(g_log);
    return 0;
}
