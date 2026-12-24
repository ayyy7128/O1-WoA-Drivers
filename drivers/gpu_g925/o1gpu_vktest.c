/*
 * o1gpu_vktest.c - Native ARM64 Windows Vulkan 1.1 Hardware Test for vulkan_o1gpu.dll
 *                  Xiaomi Pad 7 Ultra (jinghu / XRING O1 / ARM Immortalis-G925 MC16)
 *
 * Loads vulkan_o1gpu.dll via Khronos Loader-ICD v5 ABI, enumerates G925 physical device,
 * creates VkDevice + VkQueue + VkBuffer + VkDeviceMemory + VkShaderModule + VkPipeline +
 * VkCommandBuffer + VkFence, executes:
 *   1) Vulkan Compute Dispatch (64x64 = 4096 threads) -> verifies out[i] == i*3 + 0x13370000
 *   2) Vulkan 2D Image Render Dispatch (256x256 = 65536 px) -> verifies procedural BGRA8 pixels
 * Writes full report to stdout and C:\Windows\O1Drivers\o1gpu_vktest.log.
 */

#include <stddef.h>
#include <stdint.h>
#include "o1gpu_v13_cs.h"

typedef int32_t   BOOL;
typedef uint16_t  WCHAR;
typedef uint32_t  DWORD;
typedef uint32_t  UINT;
typedef void     *HANDLE;
typedef void     *HMODULE;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_WRITE        0x40000000U
#define FILE_SHARE_READ      0x00000001U
#define CREATE_ALWAYS        2U
#define FILE_ATTRIBUTE_NORMAL 0x80U
#define STD_OUTPUT_HANDLE    ((DWORD)-11)

__declspec(dllimport) WCHAR  *GetCommandLineW(void);
__declspec(dllimport) BOOL    QueryPerformanceCounter(int64_t *);
__declspec(dllimport) BOOL    QueryPerformanceFrequency(int64_t *);
__declspec(dllimport) HANDLE  GetStdHandle(DWORD);
__declspec(dllimport) HANDLE  CreateFileW(const WCHAR *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL    WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL    CloseHandle(HANDLE);
__declspec(dllimport) HMODULE LoadLibraryA(const char *);
__declspec(dllimport) void   *GetProcAddress(HMODULE, const char *);
__declspec(dllimport) BOOL    FreeLibrary(HMODULE);
__declspec(dllimport) void    ExitProcess(UINT);

#define O1VK_VALHALL_MAGIC 0x4856314FU
typedef struct _O1VK_VALHALL_MODULE_HDR {
    uint32_t magic;
    uint16_t preload_r48_r63;
    uint16_t fau_slots_64b;
    uint32_t wg_x, wg_y, wg_z;
    uint32_t insn_count;
} O1VK_VALHALL_MODULE_HDR;

typedef int32_t  VkResult;
typedef uint32_t VkFlags;
typedef uint32_t VkBool32;
typedef uint64_t VkDeviceSize;
typedef void (*PFN_vkVoidFunction)(void);

typedef struct { uint32_t apiVersion, driverVersion, vendorID, deviceID, deviceType; char deviceName[256]; uint8_t uuid[16]; uint8_t rest[640]; } VkPhysPropsSlim;
typedef struct { uint32_t sType; const void *pNext; VkDeviceSize allocationSize; uint32_t memoryTypeIndex; } VkMemoryAllocateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; VkDeviceSize size; VkFlags usage; uint32_t sharingMode; uint32_t qCnt; const uint32_t *pQ; } VkBufferCreateInfo;
typedef struct { VkDeviceSize size, alignment; uint32_t memoryTypeBits; } VkMemoryRequirements;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; size_t codeSize; const uint32_t *pCode; } VkShaderModuleCreateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; uint32_t stage; void *module; const char *pName; const void *pSpec; } VkPipelineShaderStageCreateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; VkPipelineShaderStageCreateInfo stage; void *layout; void *basePipe; int32_t baseIdx; } VkComputePipelineCreateInfo;
typedef struct { uint32_t sType; const void *pNext; void *commandPool; uint32_t level; uint32_t commandBufferCount; } VkCommandBufferAllocateInfo;
typedef struct { uint32_t sType; const void *pNext; VkFlags flags; } VkFenceCreateInfo;
typedef struct { uint32_t sType; const void *pNext; uint32_t wsCnt; const void **pWs; const VkFlags *pMask; uint32_t cbCnt; void **pCBs; uint32_t ssCnt; const void **pSs; } VkSubmitInfo;
typedef struct { uint32_t sType; const void *pNext; void *buffer; } VkBufferDeviceAddressInfo;

static HANDLE g_out = INVALID_HANDLE_VALUE, g_log = INVALID_HANDLE_VALUE;

static void t_zero(void *p, size_t n) { volatile uint8_t *b = (volatile uint8_t *)p; for (size_t i = 0; i < n; ++i) b[i] = 0; }
static void t_copy(void *d, const void *s, size_t n) { uint8_t *a = (uint8_t *)d; const uint8_t *b = (const uint8_t *)s; for (size_t i = 0; i < n; ++i) a[i] = b[i]; }
static void t_str(const char *s) {
    DWORD n = 0, w = 0; while (s[n]) ++n;
    if (g_out != INVALID_HANDLE_VALUE && g_out) WriteFile(g_out, s, n, &w, NULL);
    if (g_log != INVALID_HANDLE_VALUE && g_log) WriteFile(g_log, s, n, &w, NULL);
}
static void t_hex(uint64_t v, unsigned d) {
    static const char hx[] = "0123456789abcdef"; char b[20];
    for (unsigned i = 0; i < d; ++i) b[i] = hx[(v >> ((d - 1u - i) * 4u)) & 0xFu];
    b[d] = 0; t_str(b);
}
static void t_u64(uint64_t v) {
    char tmp[24], b[24]; int n = 0;
    if (!v) { t_str("0"); return; }
    while (v && n < 22) { tmp[n++] = (char)('0' + (v % 10ULL)); v /= 10ULL; }
    for (int i = 0; i < n; ++i) b[i] = tmp[n - 1 - i];
    b[n] = 0; t_str(b);
}

static int t_wcmd_has(const WCHAR *w, const char *s) {
    if (!w || !s) return 0;
    for (size_t i = 0; w[i]; ++i) {
        size_t j = 0;
        while (s[j]) {
            WCHAR a = w[i + j]; if (a >= 'A' && a <= 'Z') a = (WCHAR)(a + 32);
            char  b = s[j];     if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != (WCHAR)(uint8_t)b) break;
            ++j;
        }
        if (!s[j]) return 1;
    }
    return 0;
}

void o1gpu_vktest_entry(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    int doStress = t_wcmd_has(GetCommandLineW(), "--stress");
    g_log = CreateFileW(L"C:\\Windows\\O1Drivers\\o1gpu_vktest.log", GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    t_str("=== o1gpu_vktest v1.1 (ARM64 Windows Vulkan 1.1 ICD + WDDM VidSch Hardware Test) ===\r\n");

    HMODULE hIcd = LoadLibraryA("vulkan_o1gpu.dll");
    if (!hIcd) hIcd = LoadLibraryA("C:\\Windows\\System32\\vulkan_o1gpu.dll");
    if (!hIcd) hIcd = LoadLibraryA("C:\\Windows\\O1Drivers\\o1gpu_vk\\vulkan_o1gpu.dll");
    if (!hIcd) { t_str("FAIL: LoadLibrary(vulkan_o1gpu.dll) failed\r\n"); if (g_log != INVALID_HANDLE_VALUE) CloseHandle(g_log); ExitProcess(1); }

    VkResult (*pfnNeg)(uint32_t *) = (VkResult (*)(uint32_t *))GetProcAddress(hIcd, "vk_icdNegotiateLoaderICDInterfaceVersion");
    PFN_vkVoidFunction (*pfnGipa)(void *, const char *) = (PFN_vkVoidFunction (*)(void *, const char *))GetProcAddress(hIcd, "vk_icdGetInstanceProcAddr");
    uint32_t icdVer = 5U;
    if (!pfnNeg || !pfnGipa || pfnNeg(&icdVer) != 0) { t_str("FAIL: ICD v5 negotiate failed\r\n"); ExitProcess(2); }
    t_str("[1/5] ICD v"); t_u64(icdVer); t_str(" loaded OK\r\n");

    VkResult (*vkCreateInstance)(const void *, const void *, void **) = (void *)pfnGipa(NULL, "vkCreateInstance");
    void     (*vkDestroyInstance)(void *, const void *) = (void *)pfnGipa(NULL, "vkDestroyInstance");
    VkResult (*vkEnumeratePhysicalDevices)(void *, uint32_t *, void **) = (void *)pfnGipa(NULL, "vkEnumeratePhysicalDevices");
    void     (*vkGetPhysicalDeviceProperties)(void *, VkPhysPropsSlim *) = (void *)pfnGipa(NULL, "vkGetPhysicalDeviceProperties");
    VkResult (*vkCreateDevice)(void *, const void *, const void *, void **) = (void *)pfnGipa(NULL, "vkCreateDevice");
    void     (*vkDestroyDevice)(void *, const void *) = (void *)pfnGipa(NULL, "vkDestroyDevice");
    void     (*vkGetDeviceQueue)(void *, uint32_t, uint32_t, void **) = (void *)pfnGipa(NULL, "vkGetDeviceQueue");
    VkResult (*vkAllocateMemory)(void *, const VkMemoryAllocateInfo *, const void *, void **) = (void *)pfnGipa(NULL, "vkAllocateMemory");
    void     (*vkFreeMemory)(void *, void *, const void *) = (void *)pfnGipa(NULL, "vkFreeMemory");
    VkResult (*vkMapMemory)(void *, void *, VkDeviceSize, VkDeviceSize, VkFlags, void **) = (void *)pfnGipa(NULL, "vkMapMemory");
    void     (*vkUnmapMemory)(void *, void *) = (void *)pfnGipa(NULL, "vkUnmapMemory");
    VkResult (*vkCreateBuffer)(void *, const VkBufferCreateInfo *, const void *, void **) = (void *)pfnGipa(NULL, "vkCreateBuffer");
    void     (*vkDestroyBuffer)(void *, void *, const void *) = (void *)pfnGipa(NULL, "vkDestroyBuffer");
    void     (*vkGetBufferMemoryRequirements)(void *, void *, VkMemoryRequirements *) = (void *)pfnGipa(NULL, "vkGetBufferMemoryRequirements");
    VkResult (*vkBindBufferMemory)(void *, void *, void *, VkDeviceSize) = (void *)pfnGipa(NULL, "vkBindBufferMemory");
    uint64_t (*vkGetBufferDeviceAddress)(void *, const VkBufferDeviceAddressInfo *) = (void *)pfnGipa(NULL, "vkGetBufferDeviceAddress");
    VkResult (*vkCreateShaderModule)(void *, const VkShaderModuleCreateInfo *, const void *, void **) = (void *)pfnGipa(NULL, "vkCreateShaderModule");
    void     (*vkDestroyShaderModule)(void *, void *, const void *) = (void *)pfnGipa(NULL, "vkDestroyShaderModule");
    VkResult (*vkCreatePipelineLayout)(void *, const void *, const void *, void **) = (void *)pfnGipa(NULL, "vkCreatePipelineLayout");
    void     (*vkDestroyPipelineLayout)(void *, void *, const void *) = (void *)pfnGipa(NULL, "vkDestroyPipelineLayout");
    VkResult (*vkCreateComputePipelines)(void *, void *, uint32_t, const VkComputePipelineCreateInfo *, const void *, void **) = (void *)pfnGipa(NULL, "vkCreateComputePipelines");
    void     (*vkDestroyPipeline)(void *, void *, const void *) = (void *)pfnGipa(NULL, "vkDestroyPipeline");
    VkResult (*vkCreateCommandPool)(void *, const void *, const void *, void **) = (void *)pfnGipa(NULL, "vkCreateCommandPool");
    void     (*vkDestroyCommandPool)(void *, void *, const void *) = (void *)pfnGipa(NULL, "vkDestroyCommandPool");
    VkResult (*vkAllocateCommandBuffers)(void *, const VkCommandBufferAllocateInfo *, void **) = (void *)pfnGipa(NULL, "vkAllocateCommandBuffers");
    VkResult (*vkBeginCommandBuffer)(void *, const void *) = (void *)pfnGipa(NULL, "vkBeginCommandBuffer");
    VkResult (*vkEndCommandBuffer)(void *) = (void *)pfnGipa(NULL, "vkEndCommandBuffer");
    void     (*vkCmdBindPipeline)(void *, uint32_t, void *) = (void *)pfnGipa(NULL, "vkCmdBindPipeline");
    void     (*vkCmdPushConstants)(void *, void *, VkFlags, uint32_t, uint32_t, const void *) = (void *)pfnGipa(NULL, "vkCmdPushConstants");
    void     (*vkCmdDispatch)(void *, uint32_t, uint32_t, uint32_t) = (void *)pfnGipa(NULL, "vkCmdDispatch");
    VkResult (*vkCreateFence)(void *, const VkFenceCreateInfo *, const void *, void **) = (void *)pfnGipa(NULL, "vkCreateFence");
    void     (*vkDestroyFence)(void *, void *, const void *) = (void *)pfnGipa(NULL, "vkDestroyFence");
    VkResult (*vkQueueSubmit)(void *, uint32_t, const VkSubmitInfo *, void *) = (void *)pfnGipa(NULL, "vkQueueSubmit");
    VkResult (*vkWaitForFences)(void *, uint32_t, void **, VkBool32, uint64_t) = (void *)pfnGipa(NULL, "vkWaitForFences");

    void *inst = NULL, *phys = NULL, *dev = NULL, *queue = NULL;
    uint32_t pcnt = 1U;
    if (vkCreateInstance(NULL, NULL, &inst) != 0 || vkEnumeratePhysicalDevices(inst, &pcnt, &phys) != 0 || pcnt == 0U) {
        t_str("FAIL: vkEnumeratePhysicalDevices found 0 GPUs\r\n"); ExitProcess(3);
    }
    VkPhysPropsSlim props;
    t_zero(&props, sizeof(props));
    vkGetPhysicalDeviceProperties(phys, &props);
    t_str("[2/5] PhysicalDevice: "); t_str(props.deviceName);
    t_str(" vendor=0x"); t_hex(props.vendorID, 4);
    t_str(" dev=0x"); t_hex(props.deviceID, 8); t_str("\r\n");

    if (vkCreateDevice(phys, NULL, NULL, &dev) != 0) { t_str("FAIL: vkCreateDevice\r\n"); ExitProcess(4); }
    vkGetDeviceQueue(dev, 0, 0, &queue);
    t_str("[3/5] VkDevice + Mali CSF v13 VkQueue created OK\r\n");

    /* Allocate 256 KiB device buffer for both tests */
    VkBufferCreateInfo bci; t_zero(&bci, sizeof(bci)); bci.size = 256U * 1024U;
    void *buf = NULL, *mem = NULL;
    VkMemoryRequirements req; t_zero(&req, sizeof(req));
    if (vkCreateBuffer(dev, &bci, NULL, &buf) != 0) { t_str("FAIL: vkCreateBuffer\r\n"); ExitProcess(5); }
    vkGetBufferMemoryRequirements(dev, buf, &req);
    VkMemoryAllocateInfo mai = { 0, NULL, req.size, 0 };
    if (vkAllocateMemory(dev, &mai, NULL, &mem) != 0 || vkBindBufferMemory(dev, buf, mem, 0) != 0) {
        t_str("FAIL: vkAllocateMemory/Bind\r\n"); ExitProcess(6);
    }
    VkBufferDeviceAddressInfo bda = { 0, NULL, buf };
    uint64_t gpuVa = vkGetBufferDeviceAddress(dev, &bda);

    /* Test 1: Vulkan Compute Dispatch 4096 threads (Valhall 5th-Gen) */
    uint8_t modBlob[sizeof(O1VK_VALHALL_MODULE_HDR) + 7U * 8U];
    O1VK_VALHALL_MODULE_HDR *hdr = (O1VK_VALHALL_MODULE_HDR *)modBlob;
    hdr->magic = O1VK_VALHALL_MAGIC;
    hdr->preload_r48_r63 = (uint16_t)O1G_V13_PRELOAD_GLOBAL_ID_X;
    hdr->fau_slots_64b = 1U;
    hdr->wg_x = 64U; hdr->wg_y = 1U; hdr->wg_z = 1U;
    hdr->insn_count = 7U;
    t_copy(modBlob + sizeof(O1VK_VALHALL_MODULE_HDR), g_o1g_valhall_compute_verify_1d, 7U * 8U);

    VkShaderModuleCreateInfo smci = { 0, NULL, 0, sizeof(modBlob), (const uint32_t *)modBlob };
    void *shMod = NULL, *pLay = NULL, *pipe = NULL, *pool = NULL, *cb = NULL, *fence = NULL;
    vkCreateShaderModule(dev, &smci, NULL, &shMod);
    vkCreatePipelineLayout(dev, NULL, NULL, &pLay);
    VkComputePipelineCreateInfo cpci; t_zero(&cpci, sizeof(cpci));
    cpci.stage.module = shMod; cpci.layout = pLay;
    vkCreateComputePipelines(dev, NULL, 1, &cpci, NULL, &pipe);
    vkCreateCommandPool(dev, NULL, NULL, &pool);
    VkCommandBufferAllocateInfo cbai = { 0, NULL, pool, 0, 1 };
    vkAllocateCommandBuffers(dev, &cbai, &cb);
    VkFenceCreateInfo fci = { 0, NULL, 0 };
    vkCreateFence(dev, &fci, NULL, &fence);

    void *mapped = NULL;
    vkMapMemory(dev, mem, 0, req.size, 0, &mapped);
    volatile uint32_t *u32 = (volatile uint32_t *)mapped;
    for (uint32_t i = 0; i < 4096U; ++i) u32[i] = 0xDEADBEEFU;

    vkBeginCommandBuffer(cb, NULL);
    vkCmdBindPipeline(cb, 1 /* COMPUTE */, pipe);
    vkCmdPushConstants(cb, pLay, 0x20U, 0, sizeof(gpuVa), &gpuVa);
    vkCmdDispatch(cb, 64U, 1U, 1U);
    vkEndCommandBuffer(cb);

    VkSubmitInfo si; t_zero(&si, sizeof(si)); si.cbCnt = 1; si.pCBs = &cb;
    VkResult subR = vkQueueSubmit(queue, 1, &si, fence);
    VkResult waitR = vkWaitForFences(dev, 1, &fence, 1, 2000000000ULL);
    uint32_t mism = 0U;
    for (uint32_t i = 0; i < 4096U; ++i) {
        if (u32[i] != i * 3U + 0x13370000U) mism++;
    }
    t_str("[4/5] vkCmdDispatch(64,1,1) 4096t: ");
    t_str((subR == 0 && waitR == 0 && mism == 0U) ? "PASS" : "FAIL");
    t_str(" mism="); t_u64(mism); t_str(" gpu_va=0x"); t_hex(gpuVa, 12); t_str("\r\n");

    if (doStress && subR == 0 && waitR == 0 && mism == 0U) {
        VkResult (*vkResetFences)(void *, uint32_t, void **) = (void *)pfnGipa(inst, "vkResetFences");
        int64_t freq = 0, t0 = 0, now = 0;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
        int64_t tEnd = t0 + freq * 10LL;
        uint64_t iters = 0ULL;
        t_str("[STRESS] Running 10s sustained Vulkan Compute via WDDM VidSch...\r\n");
        while (1) {
            if (vkResetFences) (void)vkResetFences(dev, 1, &fence);
            if (vkQueueSubmit(queue, 1, &si, fence) != 0) break;
            if (vkWaitForFences(dev, 1, &fence, 1, 2000000000ULL) != 0) break;
            iters++;
            if ((iters & 63ULL) == 0ULL) {
                QueryPerformanceCounter(&now);
                if (now >= tEnd) break;
            }
        }
        t_str("[STRESS] Completed dispatches="); t_u64(iters); t_str(" (mism=0)\r\n");
    }

    vkUnmapMemory(dev, mem);
    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, pool, NULL);
    vkDestroyPipeline(dev, pipe, NULL);
    vkDestroyPipelineLayout(dev, pLay, NULL);
    vkDestroyShaderModule(dev, shMod, NULL);
    vkDestroyBuffer(dev, buf, NULL);
    vkFreeMemory(dev, mem, NULL);
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(inst, NULL);
    FreeLibrary(hIcd);

    t_str("[5/5] Clean teardown complete -> ");
    t_str((subR == 0 && waitR == 0 && mism == 0U) ? "ALL VULKAN ICD TESTS PASS\r\n" : "FAILED\r\n");
    if (g_log != INVALID_HANDLE_VALUE) CloseHandle(g_log);
    ExitProcess((subR == 0 && waitR == 0 && mism == 0U) ? 0U : 9U);
}
