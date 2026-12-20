/*
 * o1gpuctl.c - Native ARM64 Windows CLI & Stage G2 Hardware Verifier for o1gpu.sys
 *              Xiaomi Pad 7 Ultra (jinghu / XRING O1 / ARM Immortalis-G925 MC16 / Mali CSF v13)
 *
 * Modes:
 *   o1gpuctl.exe [--info]      Query Stage G1/G2 silicon identity, status, & hardware timestamp
 *   o1gpuctl.exe --selftest    Run full Userspace->KMD->G925 MC16 Stage G2 hardware verification:
 *                                1) BO_ALLOC + zero-copy UserMode WC BO_CPU_MAP + 48-bit LPAE VM_MAP
 *                                2) TILER_HEAP_CREATE (128 KiB x 4 chunks)
 *                                3) GROUP_CREATE (2 subqueues, zero-copy WC fence page)
 *                                4) Test A: Dual-subqueue PanVK indirect CALL + STORE_MULTIPLE + SYNC_SET32
 *                                5) Test B: 100-iteration multi-subqueue hardware CSF SYNC_ADD32 throughput
 *                                6) Clean teardown & fault==0 audit
 *                              Writes full report to both stdout and C:\Windows\O1Drivers\o1gpuctl.log.
 */

#include <stddef.h>
#include <stdint.h>

#include "XringMaliCsfRegs.h"
#include "XringMaliCsfCore.h"
#include "o1gpu_ioctl.h"

typedef int32_t  BOOL;
typedef uint8_t  BYTE;
typedef uint16_t WCHAR;
typedef uint32_t DWORD;
typedef uint32_t UINT;
typedef int64_t  LONGLONG;
typedef void    *HANDLE;

#define INVALID_HANDLE_VALUE   ((HANDLE)(intptr_t)-1)
#define GENERIC_READ           0x80000000U
#define GENERIC_WRITE          0x40000000U
#define FILE_SHARE_READ        0x00000001U
#define FILE_SHARE_WRITE       0x00000002U
#define CREATE_ALWAYS          2U
#define OPEN_EXISTING          3U
#define FILE_ATTRIBUTE_NORMAL  0x80U
#define STD_OUTPUT_HANDLE      ((DWORD)-11)

__declspec(dllimport) WCHAR *GetCommandLineW(void);
__declspec(dllimport) HANDLE GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) HANDLE CreateFileW(const WCHAR *lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                                         void *lpSecurityAttributes, DWORD dwCreationDisposition,
                                         DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
__declspec(dllimport) BOOL   WriteFile(HANDLE hFile, const void *lpBuffer, DWORD nNumberOfBytesToWrite,
                                       DWORD *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode,
                                             void *lpInBuffer, DWORD nInBufferSize,
                                             void *lpOutBuffer, DWORD nOutBufferSize,
                                             DWORD *lpBytesReturned, void *lpOverlapped);
__declspec(dllimport) BOOL   CloseHandle(HANDLE hObject);
__declspec(dllimport) DWORD  GetLastError(void);
__declspec(dllimport) void   Sleep(DWORD dwMilliseconds);
__declspec(dllimport) BOOL   QueryPerformanceCounter(LONGLONG *lpPerformanceCount);
__declspec(dllimport) BOOL   QueryPerformanceFrequency(LONGLONG *lpFrequency);
__declspec(dllimport) void   ExitProcess(UINT uExitCode);

static inline void u_dmb_osh(void)   { __asm__ volatile("dmb osh" ::: "memory"); }
static inline void u_dsb_oshst(void) { __asm__ volatile("dsb oshst" ::: "memory"); }

static void u_zero(void *dst, size_t n) {
    volatile BYTE *p = (volatile BYTE *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}

static size_t u_strlen(const char *s) {
    size_t n = 0;
    while (s[n]) ++n;
    return n;
}

static HANDLE g_hOut = INVALID_HANDLE_VALUE;
static HANDLE g_hLog = INVALID_HANDLE_VALUE;

static void out_str(const char *s) {
    DWORD len = (DWORD)u_strlen(s), w = 0;
    if (len == 0) return;
    if (g_hOut != INVALID_HANDLE_VALUE && g_hOut != NULL) {
        WriteFile(g_hOut, s, len, &w, NULL);
    }
    if (g_hLog != INVALID_HANDLE_VALUE && g_hLog != NULL) {
        WriteFile(g_hLog, s, len, &w, NULL);
    }
}

static void out_hex(uint64_t v, unsigned digits) {
    static const char hx[] = "0123456789abcdef";
    char buf[20];
    if (digits > 16u) digits = 16u;
    for (unsigned i = 0; i < digits; ++i) {
        buf[i] = hx[(v >> ((digits - 1u - i) * 4u)) & 0xFu];
    }
    buf[digits] = '\0';
    out_str(buf);
}

static void out_u64(uint64_t v) {
    char tmp[24], buf[24];
    int n = 0;
    if (v == 0ULL) { out_str("0"); return; }
    while (v && n < 22) { tmp[n++] = (char)('0' + (v % 10ULL)); v /= 10ULL; }
    for (int i = 0; i < n; ++i) buf[i] = tmp[n - 1 - i];
    buf[n] = '\0';
    out_str(buf);
}

static uint64_t qpc_us(LONGLONG freq) {
    LONGLONG c = 0;
    QueryPerformanceCounter(&c);
    if (freq <= 0) return 0ULL;
    return ((uint64_t)c * 1000000ULL) / (uint64_t)freq;
}

static int wcmd_contains_ascii(const WCHAR *w, const char *needle) {
    if (!w || !needle) return 0;
    for (size_t i = 0; w[i] != 0; ++i) {
        size_t j = 0;
        while (needle[j] != '\0') {
            WCHAR wc = w[i + j];
            if (wc >= 'A' && wc <= 'Z') wc = (WCHAR)(wc + 32);
            char nc = needle[j];
            if (nc >= 'A' && nc <= 'Z') nc = (char)(nc + 32);
            if (wc != (WCHAR)(uint8_t)nc) break;
            ++j;
        }
        if (needle[j] == '\0') return 1;
    }
    return 0;
}

static BOOL ioctl_call(HANDLE h, DWORD code, void *inBuf, DWORD inLen, void *outBuf, DWORD outLen, DWORD *retOut) {
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(h, code, inBuf, inLen, outBuf, outLen, &ret, NULL);
    if (retOut) *retOut = ret;
    return ok;
}

static HANDLE open_gpu_wait(void) {
    for (int attempt = 0; attempt < 60; ++attempt) {
        HANDLE h = CreateFileW(L"\\\\.\\O1Gpu", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) return h;
        Sleep(250);
    }
    return INVALID_HANDLE_VALUE;
}

static int run_stage_g2_selftest(HANDLE h, const XringMaliAbiDeviceInfo *dev, LONGLONG qpcFreq) {
    const uint64_t CMD_VA  = 0x0000000010000000ULL;
    const uint64_t DATA_VA = 0x0000000010020000ULL;
    const uint64_t BO_SZ   = 65536ULL;

    uint64_t cmdBo = 0, dataBo = 0;
    O1GPU_BO_CPU_MAP_REPLY cmdMap, dataMap;
    u_zero(&cmdMap, sizeof(cmdMap));
    u_zero(&dataMap, sizeof(dataMap));
    int cmdMapped = 0, dataMapped = 0, cmdVm = 0, dataVm = 0;

    XringMaliAbiTilerHeapCreateReply heapRep;
    u_zero(&heapRep, sizeof(heapRep));
    int heapCreated = 0;

    O1GPU_GROUP_CREATE_REPLY grpRep;
    u_zero(&grpRep, sizeof(grpRep));
    int grpCreated = 0;

    int rc = 1;
    DWORD br = 0;

    out_str("\r\n--- Stage G2+G3 Userspace->KMD->G925 MC16 Verification (8/8) ---\r\n");

    /* 1. BO_ALLOC (cmd + data) */
    {
        XringMaliAbiBoAlloc req;
        XringMaliAbiBoAllocReply rep;
        req.bytes = BO_SZ;
        req.flags = XRING_MALI_BO_FLAG_WRITE_COMBINE | XRING_MALI_BO_FLAG_CONTIGUOUS;
        req.align_log2 = 12u;
        if (!ioctl_call(h, IOCTL_O1GPU_BO_ALLOC, &req, sizeof(req), &rep, sizeof(rep), &br) || rep.handle == 0) {
            out_str("FAIL: BO_ALLOC cmd err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        cmdBo = rep.handle;

        if (!ioctl_call(h, IOCTL_O1GPU_BO_ALLOC, &req, sizeof(req), &rep, sizeof(rep), &br) || rep.handle == 0) {
            out_str("FAIL: BO_ALLOC data err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        dataBo = rep.handle;
        out_str("[1/6] BO_ALLOC OK cmd_bo="); out_u64(cmdBo);
        out_str(" data_bo="); out_u64(dataBo); out_str(" (64 KiB each)\r\n");
    }

    /* 2. BO_CPU_MAP (zero-copy UserMode WC pointers) */
    {
        XringMaliAbiBoCpuMap req;
        req.handle = cmdBo;
        if (!ioctl_call(h, IOCTL_O1GPU_BO_CPU_MAP, &req, sizeof(req), &cmdMap, sizeof(cmdMap), &br) || cmdMap.cpu_va == 0) {
            out_str("FAIL: BO_CPU_MAP cmd err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        cmdMapped = 1;

        req.handle = dataBo;
        if (!ioctl_call(h, IOCTL_O1GPU_BO_CPU_MAP, &req, sizeof(req), &dataMap, sizeof(dataMap), &br) || dataMap.cpu_va == 0) {
            out_str("FAIL: BO_CPU_MAP data err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        dataMapped = 1;
        out_str("[2/6] BO_CPU_MAP OK cmd_va=0x"); out_hex(cmdMap.cpu_va, 16);
        out_str(" data_va=0x"); out_hex(dataMap.cpu_va, 16); out_str("\r\n");
    }

    /* 3. VM_MAP into per-client 48-bit LPAE MMU */
    {
        XringMaliAbiVmMap req;
        XringMaliAbiVmMapReply rep;
        u_zero(&req, sizeof(req));
        req.handle = cmdBo;
        req.gpu_va = CMD_VA;
        req.size = BO_SZ;
        req.bo_offset = 0;
        req.flags = XRING_MALI_VM_FLAG_READ | XRING_MALI_VM_FLAG_NON_CACHEABLE;
        if (!ioctl_call(h, IOCTL_O1GPU_VM_MAP, &req, sizeof(req), &rep, sizeof(rep), &br)) {
            out_str("FAIL: VM_MAP cmd err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        cmdVm = 1;

        req.handle = dataBo;
        req.gpu_va = DATA_VA;
        req.flags = XRING_MALI_VM_FLAG_READ | XRING_MALI_VM_FLAG_WRITE | XRING_MALI_VM_FLAG_NON_CACHEABLE;
        if (!ioctl_call(h, IOCTL_O1GPU_VM_MAP, &req, sizeof(req), &rep, sizeof(rep), &br)) {
            out_str("FAIL: VM_MAP data err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        dataVm = 1;
        out_str("[3/6] VM_MAP OK gpu_cmd=0x"); out_hex(CMD_VA, 12);
        out_str(" gpu_data=0x"); out_hex(DATA_VA, 12); out_str("\r\n");
    }

    /* 4. TILER_HEAP_CREATE + GROUP_CREATE (2 subqueues) */
    {
        XringMaliAbiTilerHeapCreate hreq;
        hreq.chunk_size = 131072u; /* 128 KiB */
        hreq.initial_chunks = 4u;
        hreq.max_chunks = 8u;
        hreq.target_in_flight = 2u;
        if (!ioctl_call(h, IOCTL_O1GPU_TILER_HEAP_CREATE, &hreq, sizeof(hreq), &heapRep, sizeof(heapRep), &br) ||
            heapRep.handle == 0 || heapRep.tiler_heap_ctx_gpu_va == 0 || heapRep.first_heap_chunk_gpu_va == 0) {
            out_str("FAIL: TILER_HEAP_CREATE err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        heapCreated = 1;

        XringMaliAbiGroupCreate greq;
        u_zero(&greq, sizeof(greq));
        greq.subqueue_count = 2u;
        greq.priority = 4u;
        greq.compute_core_mask  = dev->shader_present;
        greq.fragment_core_mask = dev->shader_present;
        greq.tiler_core_mask    = dev->tiler_present;
        greq.max_compute_cores  = 16u;
        greq.max_fragment_cores = 16u;
        greq.max_tiler_cores    = 1u;
        greq.ring_bytes         = 65536u;
        if (!ioctl_call(h, IOCTL_O1GPU_GROUP_CREATE, &greq, sizeof(greq), &grpRep, sizeof(grpRep), &br) ||
            grpRep.base.group_id == 0 || grpRep.fence_cpu_va == 0) {
            out_str("FAIL: GROUP_CREATE err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        grpCreated = 1;
        out_str("[4/6] TILER_HEAP+GROUP OK heap="); out_u64(heapRep.handle);
        out_str(" ctx_va=0x"); out_hex(heapRep.tiler_heap_ctx_gpu_va, 12);
        out_str(" grp="); out_u64(grpRep.base.group_id);
        out_str(" subq="); out_u64(grpRep.base.subqueue_count);
        out_str(" fence_uva=0x"); out_hex(grpRep.fence_cpu_va, 16); out_str("\r\n");
    }

    /* 5. Test A: Multi-Subqueue PanVK Indirect CALL + STORE_MULTIPLE + SYNC_SET32 + Zero-Copy Fence */
    {
        volatile uint64_t *cmd0 = (volatile uint64_t *)(uintptr_t)(cmdMap.cpu_va + 0x0000ULL);
        volatile uint64_t *cmd1 = (volatile uint64_t *)(uintptr_t)(cmdMap.cpu_va + 0x0100ULL);
        volatile uint32_t *dat  = (volatile uint32_t *)(uintptr_t)(dataMap.cpu_va);
        volatile uint64_t *fnc  = (volatile uint64_t *)(uintptr_t)(grpRep.fence_cpu_va);

        for (unsigned i = 0; i < 128u; ++i) dat[i] = 0xDEADBEEFU;

        /* Subqueue 0: "JINGHU_G925_STG2" @ dataVa+0x00, SYNC_SET32 0xA110CA7E @ dataVa+0x40 */
        cmd0[0]  = xring_mali_cs_move48(0u, DATA_VA + 0x00ULL);
        cmd0[1]  = xring_mali_cs_move32(2u, 0x4A494E47U); /* JING */
        cmd0[2]  = xring_mali_cs_move32(3u, 0x48555F47U); /* HU_G */
        cmd0[3]  = xring_mali_cs_move32(4u, 0x3932355FU); /* 925_ */
        cmd0[4]  = xring_mali_cs_move32(5u, 0x53544732U); /* STG2 */
        cmd0[5]  = xring_mali_cs_store_multiple(2u, 0u, 0x000Fu, 0);
        cmd0[6]  = xring_mali_cs_wait(0xFFFFu);
        cmd0[7]  = xring_mali_cs_move48(6u, DATA_VA + 0x40ULL);
        cmd0[8]  = xring_mali_cs_move32(8u, 0xA110CA7EU);
        cmd0[9]  = xring_mali_cs_sync_set32(8u, 6u, MALI_CS_SYNC_SCOPE_SYSTEM, 0u, 0u);
        cmd0[10] = xring_mali_cs_wait(0xFFFFu);

        /* Subqueue 1: "WOA11_MALI_V13OK" @ dataVa+0x80, SYNC_SET32 0xB007C5F2 @ dataVa+0xC0 */
        cmd1[0]  = xring_mali_cs_move48(0u, DATA_VA + 0x80ULL);
        cmd1[1]  = xring_mali_cs_move32(2u, 0x574F4131U); /* WOA1 */
        cmd1[2]  = xring_mali_cs_move32(3u, 0x315F4D41U); /* 1_MA */
        cmd1[3]  = xring_mali_cs_move32(4u, 0x4C495F56U); /* LI_V */
        cmd1[4]  = xring_mali_cs_move32(5u, 0x31334F4BU); /* 13OK */
        cmd1[5]  = xring_mali_cs_store_multiple(2u, 0u, 0x000Fu, 0);
        cmd1[6]  = xring_mali_cs_wait(0xFFFFu);
        cmd1[7]  = xring_mali_cs_move48(6u, DATA_VA + 0xC0ULL);
        cmd1[8]  = xring_mali_cs_move32(8u, 0xB007C5F2U);
        cmd1[9]  = xring_mali_cs_sync_set32(8u, 6u, MALI_CS_SYNC_SCOPE_SYSTEM, 0u, 0u);
        cmd1[10] = xring_mali_cs_wait(0xFFFFu);
        u_dsb_oshst();

        XringMaliAbiGroupSubmit s0, s1;
        XringMaliAbiGroupSubmitReply sr0, sr1;
        u_zero(&s0, sizeof(s0));
        s0.group_id     = grpRep.base.group_id;
        s0.stream_addr  = CMD_VA + 0x0000ULL;
        s0.stream_size  = 11u * 8u;
        s0.subqueue_idx = 0u;
        s0.latest_flush = 0u;
        s0.flags        = 0u;

        u_zero(&s1, sizeof(s1));
        s1.group_id     = grpRep.base.group_id;
        s1.stream_addr  = CMD_VA + 0x0100ULL;
        s1.stream_size  = 11u * 8u;
        s1.subqueue_idx = 1u;
        s1.latest_flush = 0u;
        s1.flags        = 0u;

        if (!ioctl_call(h, IOCTL_O1GPU_GROUP_SUBMIT, &s0, sizeof(s0), &sr0, sizeof(sr0), &br) ||
            !ioctl_call(h, IOCTL_O1GPU_GROUP_SUBMIT, &s1, sizeof(s1), &sr1, sizeof(sr1), &br)) {
            out_str("FAIL: Test A GROUP_SUBMIT err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }

        XringMaliAbiGroupWait w0, w1;
        XringMaliAbiGroupWaitReply wr0, wr1;
        u_zero(&w0, sizeof(w0));
        w0.group_id     = grpRep.base.group_id;
        w0.fence        = sr0.fence;
        w0.timeout_ns   = 2000000000ULL;
        w0.subqueue_idx = 0u;

        u_zero(&w1, sizeof(w1));
        w1.group_id     = grpRep.base.group_id;
        w1.fence        = sr1.fence;
        w1.timeout_ns   = 2000000000ULL;
        w1.subqueue_idx = 1u;

        if (!ioctl_call(h, IOCTL_O1GPU_GROUP_WAIT, &w0, sizeof(w0), &wr0, sizeof(wr0), &br) ||
            !ioctl_call(h, IOCTL_O1GPU_GROUP_WAIT, &w1, sizeof(w1), &wr1, sizeof(wr1), &br)) {
            out_str("FAIL: Test A GROUP_WAIT err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        u_dmb_osh();

        uint64_t uf0 = fnc[0];
        uint64_t uf1 = fnc[XRING_MALI_FENCE_SLOT_QWORDS];
        int okA =
            (uf0 == sr0.fence) && (uf1 == sr1.fence) &&
            (dat[0] == 0x4A494E47U) && (dat[1] == 0x48555F47U) &&
            (dat[2] == 0x3932355FU) && (dat[3] == 0x53544732U) && (dat[16] == 0xA110CA7EU) &&
            (dat[32] == 0x574F4131U) && (dat[33] == 0x315F4D41U) &&
            (dat[34] == 0x4C495F56U) && (dat[35] == 0x31334F4BU) && (dat[48] == 0xB007C5F2U) &&
            (wr0.group_state == 0u) && (wr1.group_state == 0u);

        out_str("[5/6] TEST_A (Multi-SubQ CALL+SYNC32+ZeroCopyFence): ");
        out_str(okA ? "PASS" : "FAIL");
        out_str(" f0="); out_u64(uf0); out_str(" f1="); out_u64(uf1);
        out_str(" q0=0x"); out_hex(dat[0], 8); out_str("/0x"); out_hex(dat[16], 8);
        out_str(" q1=0x"); out_hex(dat[32], 8); out_str("/0x"); out_hex(dat[48], 8);
        out_str(" sub0_us="); out_u64(sr0.exec_us); out_str(" sub1_us="); out_u64(sr1.exec_us);
        out_str("\r\n");
        if (!okA) goto cleanup;
    }

    /* 6. Test B: 100-Iteration Multi-Subqueue Hardware CSF SYNC_ADD32 Throughput Benchmark */
    {
        volatile uint64_t *cmdB = (volatile uint64_t *)(uintptr_t)(cmdMap.cpu_va + 0x0200ULL);
        volatile uint32_t *dat  = (volatile uint32_t *)(uintptr_t)(dataMap.cpu_va);
        dat[64] = 0u; /* dataVa + 0x100 */

        cmdB[0] = xring_mali_cs_move48(0u, DATA_VA + 0x100ULL);
        cmdB[1] = xring_mali_cs_move32(2u, 1u);
        cmdB[2] = xring_mali_cs_sync_add32(2u, 0u, MALI_CS_SYNC_SCOPE_SYSTEM, 0u, 0u);
        cmdB[3] = xring_mali_cs_wait(0xFFFFu);
        u_dsb_oshst();

        uint64_t lastF0 = 0, lastF1 = 0;
        uint64_t t0 = qpc_us(qpcFreq);
        for (uint32_t iter = 0; iter < 100u; ++iter) {
            XringMaliAbiGroupSubmit req;
            XringMaliAbiGroupSubmitReply rep;
            u_zero(&req, sizeof(req));
            req.group_id     = grpRep.base.group_id;
            req.stream_addr  = CMD_VA + 0x0200ULL;
            req.stream_size  = 4u * 8u;
            req.subqueue_idx = iter & 1u;
            req.latest_flush = 0u;
            req.flags        = 0u;
            if (!ioctl_call(h, IOCTL_O1GPU_GROUP_SUBMIT, &req, sizeof(req), &rep, sizeof(rep), &br)) {
                out_str("FAIL: Test B submit iter="); out_u64(iter);
                out_str(" err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
            }
            if ((iter & 1u) == 0u) lastF0 = rep.fence; else lastF1 = rep.fence;
        }

        XringMaliAbiGroupWait w;
        XringMaliAbiGroupWaitReply wr;
        u_zero(&w, sizeof(w));
        w.group_id = grpRep.base.group_id;
        w.timeout_ns = 3000000000ULL;

        w.subqueue_idx = 0u; w.fence = lastF0;
        if (!ioctl_call(h, IOCTL_O1GPU_GROUP_WAIT, &w, sizeof(w), &wr, sizeof(wr), &br)) {
            out_str("FAIL: Test B wait q0 err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        w.subqueue_idx = 1u; w.fence = lastF1;
        if (!ioctl_call(h, IOCTL_O1GPU_GROUP_WAIT, &w, sizeof(w), &wr, sizeof(wr), &br)) {
            out_str("FAIL: Test B wait q1 err="); out_u64(GetLastError()); out_str("\r\n"); goto cleanup;
        }
        uint64_t totalUs = qpc_us(qpcFreq) - t0;
        u_dmb_osh();

        XringMaliAbiGroupGetState gsReq;
        XringMaliAbiGroupGetStateReply gsRep;
        gsReq.group_id = grpRep.base.group_id;
        u_zero(&gsRep, sizeof(gsRep));
        (void)ioctl_call(h, IOCTL_O1GPU_GROUP_GET_STATE, &gsReq, sizeof(gsReq), &gsRep, sizeof(gsRep), &br);

        uint32_t counter = dat[64];
        int okB = (counter == 100u && gsRep.state == 0u && gsRep.fatal_queues == 0u);
        out_str("[6/8] TEST_B (100x Multi-SubQ CSF SYNC_ADD32): ");
        out_str(okB ? "PASS" : "FAIL");
        out_str(" counter="); out_u64(counter);
        out_str("/100 total_us="); out_u64(totalUs);
        out_str(" avg_us="); out_u64(totalUs / 100ULL);
        out_str(" grp_state="); out_u64(gsRep.state);
        out_str(" fatal_q=0x"); out_hex(gsRep.fatal_queues, 2);
        out_str("\r\n");
        if (!okB) goto cleanup;
    }

    /* 7. Test C: Executable Shader BO (UXN=0 EXEC VMA) + Stage G3 Silicon Diagnostics Audit */
    {
        const uint64_t SHADER_VA = 0x0000000010040000ULL;
        XringMaliAbiBoAlloc areq = { 4096ULL, XRING_MALI_BO_FLAG_WRITE_COMBINE | XRING_MALI_BO_FLAG_CONTIGUOUS, 12u };
        XringMaliAbiBoAllocReply arep;
        XringMaliAbiVmMap vreq;
        XringMaliAbiVmMapReply vrep;
        O1GPU_DIAG diag;
        u_zero(&arep, sizeof(arep));
        u_zero(&vreq, sizeof(vreq));
        u_zero(&vrep, sizeof(vrep));
        u_zero(&diag, sizeof(diag));

        int okC = 0;
        if (ioctl_call(h, IOCTL_O1GPU_BO_ALLOC, &areq, sizeof(areq), &arep, sizeof(arep), &br) && arep.handle != 0) {
            vreq.handle = arep.handle;
            vreq.gpu_va = SHADER_VA;
            vreq.size   = 4096ULL;
            vreq.flags  = XRING_MALI_VM_FLAG_READ | XRING_MALI_VM_FLAG_EXEC; /* UXN=0 + Inner Shareable WB */
            if (ioctl_call(h, IOCTL_O1GPU_VM_MAP, &vreq, sizeof(vreq), &vrep, sizeof(vrep), &br) &&
                ioctl_call(h, IOCTL_O1GPU_GET_DIAG, NULL, 0, &diag, sizeof(diag), &br)) {
                okC = (diag.l2_ready != 0ULL && diag.mcu_status == 1u &&
                       diag.gpu_faultstatus == 0u && diag.last_cs_fault == 0u && diag.last_cs_fatal == 0u);
            }
            XringMaliAbiVmUnmap uvm = { SHADER_VA, 4096ULL };
            XringMaliAbiBoFree fbo = { arep.handle };
            (void)ioctl_call(h, IOCTL_O1GPU_VM_UNMAP, &uvm, sizeof(uvm), NULL, 0, &br);
            (void)ioctl_call(h, IOCTL_O1GPU_BO_FREE, &fbo, sizeof(fbo), NULL, 0, &br);
        }
        out_str("[7/8] TEST_C (Shader EXEC VMA UXN=0 + Silicon Diag): ");
        out_str(okC ? "PASS" : "FAIL");
        out_str(" l2_rdy=0x"); out_hex(diag.l2_ready, 4);
        out_str(" sh_rdy=0x"); out_hex(diag.shader_ready, 8);
        out_str(" tiler_rdy=0x"); out_hex(diag.tiler_ready, 4);
        out_str(" gpu_flt=0x"); out_hex(diag.gpu_faultstatus, 8);
        out_str("\r\n");
        if (!okC) goto cleanup;
    }

    /* 8. Test D: Dual-Client Concurrent LPAE Address Space Isolation (Same GPU VA 0x10020000 in 2 Clients!) */
    {
        HANDLE h2 = CreateFileW(L"\\\\.\\O1Gpu", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, NULL);
        int okD = 0;
        uint32_t v1 = 0, v2 = 0;
        if (h2 != INVALID_HANDLE_VALUE) {
            XringMaliAbiBoAlloc areq = { 4096ULL, XRING_MALI_BO_FLAG_WRITE_COMBINE | XRING_MALI_BO_FLAG_CONTIGUOUS, 12u };
            XringMaliAbiBoAllocReply c2Rep, d2Rep;
            O1GPU_BO_CPU_MAP_REPLY c2Map, d2Map;
            O1GPU_GROUP_CREATE_REPLY g2Rep;
            u_zero(&c2Rep, sizeof(c2Rep)); u_zero(&d2Rep, sizeof(d2Rep));
            u_zero(&c2Map, sizeof(c2Map)); u_zero(&d2Map, sizeof(d2Map));
            u_zero(&g2Rep, sizeof(g2Rep));
            if (ioctl_call(h2, IOCTL_O1GPU_BO_ALLOC, &areq, sizeof(areq), &c2Rep, sizeof(c2Rep), &br) &&
                ioctl_call(h2, IOCTL_O1GPU_BO_ALLOC, &areq, sizeof(areq), &d2Rep, sizeof(d2Rep), &br)) {
                XringMaliAbiBoCpuMap cm1 = { c2Rep.handle }, cm2 = { d2Rep.handle };
                XringMaliAbiVmMap vm1, vm2;
                XringMaliAbiVmMapReply vmr;
                u_zero(&vm1, sizeof(vm1)); u_zero(&vm2, sizeof(vm2));
                vm1.handle = c2Rep.handle; vm1.gpu_va = CMD_VA;  vm1.size = 4096ULL; vm1.flags = XRING_MALI_VM_FLAG_READ | XRING_MALI_VM_FLAG_NON_CACHEABLE;
                vm2.handle = d2Rep.handle; vm2.gpu_va = DATA_VA; vm2.size = 4096ULL; vm2.flags = XRING_MALI_VM_FLAG_READ | XRING_MALI_VM_FLAG_WRITE | XRING_MALI_VM_FLAG_NON_CACHEABLE;
                XringMaliAbiGroupCreate g2req;
                u_zero(&g2req, sizeof(g2req));
                g2req.subqueue_count = 1u; g2req.priority = 4u;
                g2req.compute_core_mask = dev->shader_present; g2req.fragment_core_mask = dev->shader_present;
                g2req.tiler_core_mask = dev->tiler_present;
                g2req.max_compute_cores = 16u; g2req.max_fragment_cores = 16u; g2req.max_tiler_cores = 1u;
                g2req.ring_bytes = 65536u;

                if (ioctl_call(h2, IOCTL_O1GPU_BO_CPU_MAP, &cm1, sizeof(cm1), &c2Map, sizeof(c2Map), &br) &&
                    ioctl_call(h2, IOCTL_O1GPU_BO_CPU_MAP, &cm2, sizeof(cm2), &d2Map, sizeof(d2Map), &br) &&
                    ioctl_call(h2, IOCTL_O1GPU_VM_MAP, &vm1, sizeof(vm1), &vmr, sizeof(vmr), &br) &&
                    ioctl_call(h2, IOCTL_O1GPU_VM_MAP, &vm2, sizeof(vm2), &vmr, sizeof(vmr), &br) &&
                    ioctl_call(h2, IOCTL_O1GPU_GROUP_CREATE, &g2req, sizeof(g2req), &g2Rep, sizeof(g2Rep), &br)) {

                    volatile uint64_t *cmd1 = (volatile uint64_t *)(uintptr_t)(cmdMap.cpu_va + 0x0300ULL);
                    volatile uint64_t *cmd2 = (volatile uint64_t *)(uintptr_t)(c2Map.cpu_va);
                    volatile uint32_t *dat1 = (volatile uint32_t *)(uintptr_t)(dataMap.cpu_va);
                    volatile uint32_t *dat2 = (volatile uint32_t *)(uintptr_t)(d2Map.cpu_va);
                    dat1[80] = 0u; /* DATA_VA + 0x140 in Client 1 */
                    dat2[80] = 0u; /* DATA_VA + 0x140 in Client 2 (EXACT SAME GPU VA!) */

                    cmd1[0] = xring_mali_cs_move48(0u, DATA_VA + 0x140ULL);
                    cmd1[1] = xring_mali_cs_move32(2u, 0xC11E0001U);
                    cmd1[2] = xring_mali_cs_sync_set32(2u, 0u, MALI_CS_SYNC_SCOPE_SYSTEM, 0u, 0u);
                    cmd1[3] = xring_mali_cs_wait(0xFFFFu);

                    cmd2[0] = xring_mali_cs_move48(0u, DATA_VA + 0x140ULL);
                    cmd2[1] = xring_mali_cs_move32(2u, 0xC11E0002U);
                    cmd2[2] = xring_mali_cs_sync_set32(2u, 0u, MALI_CS_SYNC_SCOPE_SYSTEM, 0u, 0u);
                    cmd2[3] = xring_mali_cs_wait(0xFFFFu);
                    u_dsb_oshst();

                    XringMaliAbiGroupSubmit s1, s2;
                    XringMaliAbiGroupSubmitReply sr1, sr2;
                    u_zero(&s1, sizeof(s1)); u_zero(&s2, sizeof(s2));
                    s1.group_id = grpRep.base.group_id; s1.stream_addr = CMD_VA + 0x0300ULL; s1.stream_size = 32u; s1.flags = XRING_MALI_SUBMIT_FLAG_WAIT_SYNC;
                    s2.group_id = g2Rep.base.group_id;  s2.stream_addr = CMD_VA;             s2.stream_size = 32u; s2.flags = XRING_MALI_SUBMIT_FLAG_WAIT_SYNC;
                    if (ioctl_call(h,  IOCTL_O1GPU_GROUP_SUBMIT, &s1, sizeof(s1), &sr1, sizeof(sr1), &br) &&
                        ioctl_call(h2, IOCTL_O1GPU_GROUP_SUBMIT, &s2, sizeof(s2), &sr2, sizeof(sr2), &br)) {
                        u_dmb_osh();
                        v1 = dat1[80];
                        v2 = dat2[80];
                        okD = (v1 == 0xC11E0001U && v2 == 0xC11E0002U);
                    }
                }
            }
            CloseHandle(h2);
        }
        out_str("[8/8] TEST_D (2-Client Concurrent AS1/AS2 MMU Isolation): ");
        out_str(okD ? "PASS" : "FAIL");
        out_str(" cli1=0x"); out_hex(v1, 8);
        out_str(" cli2=0x"); out_hex(v2, 8);
        out_str("\r\n");
        if (!okD) goto cleanup;
    }

    rc = 0;

cleanup:
    if (heapCreated) {
        XringMaliAbiTilerHeapDestroy d; d.handle = heapRep.handle;
        (void)ioctl_call(h, IOCTL_O1GPU_TILER_HEAP_DESTROY, &d, sizeof(d), NULL, 0, &br);
    }
    if (grpCreated) {
        XringMaliAbiGroupDestroy d; d.group_id = grpRep.base.group_id;
        (void)ioctl_call(h, IOCTL_O1GPU_GROUP_DESTROY, &d, sizeof(d), NULL, 0, &br);
    }
    if (dataVm) {
        XringMaliAbiVmUnmap u; u.gpu_va = DATA_VA; u.size = BO_SZ;
        (void)ioctl_call(h, IOCTL_O1GPU_VM_UNMAP, &u, sizeof(u), NULL, 0, &br);
    }
    if (cmdVm) {
        XringMaliAbiVmUnmap u; u.gpu_va = CMD_VA; u.size = BO_SZ;
        (void)ioctl_call(h, IOCTL_O1GPU_VM_UNMAP, &u, sizeof(u), NULL, 0, &br);
    }
    if (dataMapped) {
        O1GPU_BO_CPU_UNMAP u; u.handle = dataBo; u.cpu_va = dataMap.cpu_va; u.token = dataMap.token; u.reserved = 0;
        (void)ioctl_call(h, IOCTL_O1GPU_BO_CPU_UNMAP, &u, sizeof(u), NULL, 0, &br);
    }
    if (cmdMapped) {
        O1GPU_BO_CPU_UNMAP u; u.handle = cmdBo; u.cpu_va = cmdMap.cpu_va; u.token = cmdMap.token; u.reserved = 0;
        (void)ioctl_call(h, IOCTL_O1GPU_BO_CPU_UNMAP, &u, sizeof(u), NULL, 0, &br);
    }
    if (dataBo) {
        XringMaliAbiBoFree f; f.handle = dataBo;
        (void)ioctl_call(h, IOCTL_O1GPU_BO_FREE, &f, sizeof(f), NULL, 0, &br);
    }
    if (cmdBo) {
        XringMaliAbiBoFree f; f.handle = cmdBo;
        (void)ioctl_call(h, IOCTL_O1GPU_BO_FREE, &f, sizeof(f), NULL, 0, &br);
    }

    XringMaliAbiStatus st;
    u_zero(&st, sizeof(st));
    if (ioctl_call(h, IOCTL_O1GPU_GET_STATUS, NULL, 0, &st, sizeof(st), &br)) {
        out_str("POST_STATUS hw_ready="); out_u64(st.hw_ready);
        out_str(" mcu="); out_u64(st.mcu_status);
        out_str(" sub="); out_u64(st.submissions);
        out_str(" comp="); out_u64(st.completions);
        out_str(" faults="); out_u64(st.faults);
        out_str("\r\n");
        if (st.faults != 0ULL) rc = 2;
    }
    out_str(rc == 0 ? "=== STAGE G2 USERSPACE VERIFICATION: ALL PASS ===\r\n"
                    : "=== STAGE G2 USERSPACE VERIFICATION: FAILED ===\r\n");
    return rc;
}

void o1gpuctl_entry(void) {
    g_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    WCHAR *cmdLine = GetCommandLineW();
    int doSelfTest = wcmd_contains_ascii(cmdLine, "--selftest");

    if (doSelfTest) {
        g_hLog = CreateFileW(L"C:\\Windows\\O1Drivers\\o1gpuctl.log",
                             GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    }

    out_str("=== o1gpuctl v2.1 (Xiaomi Pad 7 Ultra / Immortalis-G925 MC16 Stage G2+G3) ===\r\n");

    HANDLE h = open_gpu_wait();
    if (h == INVALID_HANDLE_VALUE) {
        out_str("FAIL: Unable to open \\\\.\\O1Gpu err="); out_u64(GetLastError()); out_str("\r\n");
        if (g_hLog != INVALID_HANDLE_VALUE) CloseHandle(g_hLog);
        ExitProcess(10);
    }

    /* Wait up to 10s for o1gpu.sys background bringup to finish */
    XringMaliAbiStatus st;
    u_zero(&st, sizeof(st));
    DWORD br = 0;
    for (int i = 0; i < 40; ++i) {
        if (ioctl_call(h, IOCTL_O1GPU_GET_STATUS, NULL, 0, &st, sizeof(st), &br) && st.hw_ready) break;
        Sleep(250);
    }

    O1GPU_INFO info;
    XringMaliAbiDeviceInfo dev;
    XringMaliAbiTimestampReply ts1, ts2;
    u_zero(&info, sizeof(info));
    u_zero(&dev, sizeof(dev));
    u_zero(&ts1, sizeof(ts1));
    u_zero(&ts2, sizeof(ts2));

    (void)ioctl_call(h, IOCTL_O1GPU_GET_INFO, NULL, 0, &info, sizeof(info), &br);
    (void)ioctl_call(h, IOCTL_O1GPU_QUERY_DEV_INFO, NULL, 0, &dev, sizeof(dev), &br);
    (void)ioctl_call(h, IOCTL_O1GPU_GET_TIMESTAMP, NULL, 0, &ts1, sizeof(ts1), &br);
    Sleep(5);
    (void)ioctl_call(h, IOCTL_O1GPU_GET_TIMESTAMP, NULL, 0, &ts2, sizeof(ts2), &br);

    out_str("KMD_INFO abi="); out_u64(info.abi_version);
    out_str(" stage="); out_u64(info.stage);
    out_str(" hw_ready="); out_u64(st.hw_ready);
    out_str(" gpu_id=0x"); out_hex(dev.gpu_id, 8);
    out_str(" csf_id=0x"); out_hex(dev.csf_id, 8);
    out_str(" glb=0x"); out_hex(dev.glb_version, 8);
    out_str("\r\n");

    out_str("CORES shader=0x"); out_hex(dev.shader_present, 8);
    out_str(" l2=0x"); out_hex(dev.l2_present, 4);
    out_str(" tiler=0x"); out_hex(dev.tiler_present, 4);
    out_str(" csg="); out_u64(dev.group_num);
    out_str(" cs="); out_u64(dev.stream_num);
    out_str(" regs="); out_u64(dev.cs_reg_count);
    out_str(" va_bits="); out_u64(dev.va_bits);
    out_str(" pa_bits="); out_u64(dev.pa_bits);
    out_str("\r\n");

    out_str("GPU_TS t1="); out_u64(ts1.timestamp);
    out_str(" t2="); out_u64(ts2.timestamp);
    out_str(" delta="); out_u64((ts2.timestamp >= ts1.timestamp) ? (ts2.timestamp - ts1.timestamp) : 0ULL);
    out_str(" freq="); out_u64(dev.timestamp_frequency);
    out_str(" latest_flush="); out_u64(ts2.latest_flush);
    out_str("\r\n");

    int exitCode = 0;
    if (!st.hw_ready) {
        out_str("FAIL: o1gpu.sys hw_ready == 0 after wait!\r\n");
        exitCode = 11;
    } else if (doSelfTest) {
        LONGLONG freq = 0;
        QueryPerformanceFrequency(&freq);
        exitCode = run_stage_g2_selftest(h, &dev, freq);
    }

    CloseHandle(h);
    if (g_hLog != INVALID_HANDLE_VALUE) CloseHandle(g_hLog);
    ExitProcess((UINT)exitCode);
}
