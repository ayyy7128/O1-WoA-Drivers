#!/usr/bin/env python3
r"""
Compile, host-test, verify Build 26200 ntoskrnl.exe imports + .reloc + 0 SIMD + ExEventObjectType DATA indirection,
sign, and build CAT catalog for P1-A Full WDDM 2.5+ Native HDR10 driver (staged separately from stable KMDOD):
  F:\WOA\jinghu_woa\v2_reboot\out\p1_pkg\o1disp_wddm25\{o1disp.sys, o1disp.inf, o1disp.cat}
"""
import hashlib
import re
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import o1_cat_signer as signer

ROOT = SCRIPT_DIR.parent
SRC_C = ROOT / "src" / "o1disp_wddm25.c"
SRC_INF = ROOT / "src" / "o1disp_wddm25.inf"
OUT_PKG = ROOT / "out" / "p1_pkg" / "o1disp_wddm25"
BUILD_DIR = ROOT / "out" / "build" / "o1disp_wddm25"
OUT_PKG.mkdir(parents=True, exist_ok=True)
BUILD_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"
REF_NTOS_EXE = ROOT / "out" / "build" / "stock_p1" / "ntoskrnl.exe"

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExAllocateTimer
ExDeleteTimer
ExEventObjectType DATA
ExFreePoolWithTag
ExSetTimer
IoAllocateMdl
IoBuildDeviceIoControlRequest
IoFreeMdl
IoGetDeviceObjectPointer
IofCallDriver
KeAcquireSpinLockRaiseToDpc
KeCancelTimer
KeDelayExecutionThread
KeGetCurrentThread
KeInitializeDpc
KeInitializeEvent
KeInitializeSpinLock
KeInitializeTimer
KeQueryActiveProcessorCountEx
KeQueryPerformanceCounter
KeReleaseSpinLock
KeResetEvent
KeSetEvent
KeSetPriorityThread
KeSetTimerEx
KeStackAttachProcess
KeStallExecutionProcessor
KeUnstackDetachProcess
KeWaitForMultipleObjects
KeWaitForSingleObject
MmMapIoSpace
MmMapLockedPagesSpecifyCache
MmProbeAndLockPages
MmUnlockPages
MmUnmapIoSpace
MmUnmapLockedPages
ObDereferenceObject
ObfReferenceObject
ObOpenObjectByPointer
ObReferenceObjectByHandle
ObReferenceObjectByPointer
PsCreateSystemThread
PsGetCurrentProcess
PsTerminateSystemThread
RtlInitUnicodeString
ZwAllocateVirtualMemory
ZwClose
ZwCreateEvent
ZwCreateFile
ZwLoadDriver
ZwQuerySystemInformation
ZwWaitForSingleObject
ZwWriteFile
"""

HOST_TEST_C = r"""
#define O1DISP_HOST_TEST 1
#include "o1disp_wddm25.c"
#include <stdio.h>
#include <assert.h>

static void test_wddm25_abi_layouts(void) {
    assert(sizeof(O1W_DRIVER_INIT_DATA) == 0x490);
    assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiFormatHistoryBuffer) == 0x2C0);
    assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiSetVirtualMachineData) == 0x450);
    assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiBeginExclusiveAccess) == 0x458);
    assert(offsetof(O1W_DRIVER_INIT_DATA, DxgkDdiEndExclusiveAccess) == 0x460);
    assert(sizeof(O1W_ALLOC_PRIV) == 0x60);
    assert(sizeof(DXGKRNL_INTERFACE) == 576);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbAcquireHandleData) == 0x120);
    assert(offsetof(DXGKRNL_INTERFACE, DxgkCbReleaseHandleData) == 0x128);
    assert(sizeof(DXGK_QUERYINTEGRATEDDISPLAYOUT2) == 128);
    assert(sizeof(DXGKARG_UPDATEMONITORLINKINFO) == 16);
    assert(offsetof(DXGKARG_SETVIDPNSOURCEADDRESS, PrimaryAddress) == 8);
    assert(offsetof(DXGKARG_SETVIDPNSOURCEADDRESS, hAllocation) == 16);
    assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, DmaCompleted.NodeOrdinal) == 0x0C);
    assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, DmaPreempted.NodeOrdinal) == 0x10);
    assert(offsetof(DXGKARGCB_NOTIFY_INTERRUPT_DATA, CrtcVsync.PhysicalAddress) == 0x10);
    printf("[PASS] Test 1: WDDM 2.5 (0xA002, 1168B) & BasicRender ABI struct sizes/offsets verified\n");
}

static void test_qai_fillers(void) {
    uint8_t umd[12] = {0};
    assert(o1w_fill_qai_umdriverprivate(umd, sizeof(umd)) == 1);
    assert(((uint32_t *)umd)[0] == 2U);
    assert(((uint32_t *)umd)[1] == 0x2500U);
    assert(((uint32_t *)umd)[2] == 1U);

    uint8_t caps[0x250] = {0};
    assert(o1w_fill_qai_drivercaps(caps, sizeof(caps), 11U) == 1);
    assert(*(uint64_t *)(caps + 0x000U) == 0xFFFFFFFFFFFFFFFFULL);
    assert(*(uint32_t *)(caps + 0x03CU) == 0x00000012U); /* FlipOnVSyncMmIo | FlipIndependent */
    assert(*(uint32_t *)(caps + 0x040U) == 0x00000015U); /* MultiEngineAware | CancelCommandAware */
    assert(*(uint32_t *)(caps + 0x044U) == 0x000080B8U); /* IoMmuSupported=1, GpuMmuSupported(bit6)=0 */
    assert((*(uint32_t *)(caps + 0x044U) & 0x40U) == 0U);
    assert(*(uint32_t *)(caps + 0x04CU) == 11U);
    assert(*(uint32_t *)(caps + 0x150U) == 0x2500U);
    assert(*(uint16_t *)(caps + 0x218U) == 0x0101U);
    assert(*(uint16_t *)(caps + 0x21AU) == 0x0101U);

    /* Build 26200 dxgkrnl 0x1400e7190: Version 0xA002 expects exactly 584B (0x248) for QAI type 1 DRIVERCAPS.
     * Verify 584B succeeds with exact fields, never writes past +0x21B (0x21C..0x247 untouched sentinel),
     * and 583B (0x247) is rejected with 0. */
    uint8_t caps584[0x248];
    for (int i = 0; i < (int)sizeof(caps584); ++i) caps584[i] = 0xAAU;
    /* Pre-seed preserved caller bits for PresentationCaps (+0x034) and OR-accumulated caps (+0x03C/+0x040/+0x044) */
    *(uint32_t *)(caps584 + 0x034U) = 0U;
    *(uint32_t *)(caps584 + 0x03CU) = 0U;
    *(uint32_t *)(caps584 + 0x040U) = 0U;
    *(uint32_t *)(caps584 + 0x044U) = 0U;
    assert(o1w_fill_qai_drivercaps(caps584, 584U, 11U) == 1);
    assert(*(uint64_t *)(caps584 + 0x000U) == 0xFFFFFFFFFFFFFFFFULL);
    assert(*(uint32_t *)(caps584 + 0x034U) == ((0U & 0xFFF6FFFBU) | 0x1006C003U));
    assert(*(uint32_t *)(caps584 + 0x03CU) == 0x00000012U);
    assert(*(uint32_t *)(caps584 + 0x040U) == 0x00000015U);
    assert(*(uint32_t *)(caps584 + 0x044U) == 0x000080B8U);
    assert((*(uint32_t *)(caps584 + 0x044U) & 0x40U) == 0U);
    assert(*(uint32_t *)(caps584 + 0x04CU) == 11U);
    assert(*(uint32_t *)(caps584 + 0x150U) == 0x2500U);
    assert(*(uint64_t *)(caps584 + 0x210U) == 0x000001F4000001F4ULL);
    assert(*(uint16_t *)(caps584 + 0x218U) == 0x0101U);
    assert(*(uint16_t *)(caps584 + 0x21AU) == 0x0101U);
    for (int i = 0x21C; i < 0x248; ++i) assert(caps584[i] == 0xAAU);
    /* Test with 592B buffer too: bytes past 0x248 must remain untouched */
    uint8_t caps592[0x250];
    for (int i = 0; i < (int)sizeof(caps592); ++i) caps592[i] = 0xAAU;
    *(uint32_t *)(caps592 + 0x034U) = 0U;
    *(uint32_t *)(caps592 + 0x03CU) = 0U;
    *(uint32_t *)(caps592 + 0x040U) = 0U;
    *(uint32_t *)(caps592 + 0x044U) = 0U;
    assert(o1w_fill_qai_drivercaps(caps592, 592U, 11U) == 1);
    for (int i = 0x21C; i < 0x250; ++i) assert(caps592[i] == 0xAAU);
    /* 583B (0x247) must be rejected without writes */
    uint8_t caps583[0x247];
    for (int i = 0; i < (int)sizeof(caps583); ++i) caps583[i] = 0xAAU;
    assert(o1w_fill_qai_drivercaps(caps583, 583U, 11U) == 0);
    for (int i = 0; i < (int)sizeof(caps583); ++i) assert(caps583[i] == 0xAAU);

    /* QAI 5 (QUERYSEGMENT3) & QAI 11 (QUERYSEGMENT4) count query + descriptor fill */
    uint8_t qseg[0x28] = {0};
    assert(o1w_fill_qai_segment(O1W_QAI_QUERYSEGMENT3, qseg, 0x20U, 0x400000000ULL) == 1);
    assert(*(uint32_t *)qseg == 1U);

    uint8_t desc3[0x40] = {0};
    *(uint8_t **)(qseg + 0x08U) = desc3;
    assert(o1w_fill_qai_segment(O1W_QAI_QUERYSEGMENT3, qseg, 0x20U, 0x400000000ULL) == 1);
    assert(*(uint32_t *)(qseg + 0x14U) == 0x1000U && *(uint32_t *)(qseg + 0x18U) == 0x130U);
    assert(*(uint32_t *)(desc3 + 0x00U) == 0x00080415U);
    assert(*(uint64_t *)(desc3 + 0x08U) == 0xC0000000ULL);
    assert(*(uint64_t *)(desc3 + 0x10U) == 0xFFFFFFFE00000000ULL);
    assert(*(uint64_t *)(desc3 + 0x18U) == 0x400000000ULL);
    assert(*(uint64_t *)(desc3 + 0x30U) == 0x400000000ULL);

    uint8_t desc4[0x40] = {0};
    *(uint8_t **)(qseg + 0x08U) = desc4;
    assert(o1w_fill_qai_segment(O1W_QAI_QUERYSEGMENT4, qseg, 0x28U, 0x400000000ULL) == 1);
    assert(*(uint64_t *)(desc4 + 0x10U) == 0x400000000ULL);
    assert(*(uint64_t *)(desc4 + 0x18U) == 0x400000000ULL);
    assert(*(uint64_t *)(desc4 + 0x28U) == 0xFFFFFFFE00000000ULL);
    printf("[PASS] Test 2: QAI(0/1/5/11) WARP + WDDM 2.5 DriverCaps + QuerySegment3/4 verified\n");
}

static void test_formats_and_std_alloc(void) {
    assert(o1w_d3dfmt_to_dxgi(21) == 87 && o1w_dxgi_to_d3dfmt(87) == 21);
    assert(o1w_d3dfmt_to_dxgi(22) == 88 && o1w_dxgi_to_d3dfmt(88) == 22);
    assert(o1w_d3dfmt_to_dxgi(31) == 24 && o1w_dxgi_to_d3dfmt(24) == 31);
    assert(o1w_d3dfmt_to_dxgi(32) == 28 && o1w_dxgi_to_d3dfmt(28) == 32);
    assert(o1w_d3dfmt_to_dxgi(113) == 10 && o1w_dxgi_to_d3dfmt(10) == 113);
    assert(o1w_d3dfmt_to_dxgi(0x31545844U) == 71 && o1w_dxgi_to_d3dfmt(71) == 0x31545844U);
    assert(o1w_dxgi_bpp(87) == 32 && o1w_dxgi_bpp(24) == 32 && o1w_dxgi_bpp(10) == 64);

    O1W_ALLOC_PRIV priv;
    uint32_t pitch = 0;
    assert(o1w_fill_std_alloc(1U, 3200U, 2136U, 31U, 120U, 1U, 0U, 0U, &priv, &pitch) == 1);
    assert(priv.DxgiFormat == O1W_DXGI_FORMAT_R10G10B10A2_UNORM);
    assert(pitch == 3200U * 4U && priv.Size == 3200U * 2136U * 4U);
    assert(priv.RefreshNum == 120U && priv.AllocFlags == O1W_ALLOC_FLAG_SHARED_PRIMARY);
    assert(o1w_validate_alloc_priv(&priv) == 1);

    assert(o1w_fill_std_alloc(4U, 100U, 50U, 21U, 0U, 0U, 0U, 7U, &priv, &pitch) == 1);
    assert((pitch & 127U) == 0U && priv.AllocFlags == 0x0A08U);
    assert(o1w_validate_alloc_priv(&priv) == 1);

    priv.Size = 0U;
    assert(o1w_validate_alloc_priv(&priv) == 0);
    printf("[PASS] Test 3: Format round-trips & StandardAllocation Types 1..4 verified\n");
}

static void test_hdr_and_sdr_blitters(void) {
    /* 1. BGRA8 direct copy */
    uint32_t src32[4] = { 0xFF112233U, 0xFF445566U, 0xFF778899U, 0xFFAABBCCU };
    uint32_t dst32[4] = {0};
    assert(o1w_blit_primary_to_dpu((uint8_t *)dst32, 8, 2, 2, (const uint8_t *)src32, 8, 2, 2, O1W_DXGI_FORMAT_B8G8R8A8_UNORM) == 4ULL);
    for (int i = 0; i < 4; ++i) assert(dst32[i] == src32[i]);

    /* 2. RGBA8 -> XRGB8 channel swap */
    uint32_t rgba[2] = { 0xFF332211U, 0xFFCCBBAAU }; /* R=0x11,G=0x22,B=0x33 */
    uint32_t bgra[2] = {0};
    assert(o1w_blit_primary_to_dpu((uint8_t *)bgra, 8, 2, 1, (const uint8_t *)rgba, 8, 2, 1, O1W_DXGI_FORMAT_R8G8B8A8_UNORM) == 2ULL);
    assert(bgra[0] == 0xFF112233U && bgra[1] == 0xFFAABBCCU);

    /* 3. HDR10 R10G10B10A2_UNORM with 2x2 Bayer dithering */
    uint32_t hdr10[4] = {
        (0x3FFU << 0) | (0U << 10) | (0U << 20),       /* (0,0) bayer=0 -> Pure Red */
        (0U << 0) | (0x3FFU << 10) | (0U << 20),       /* (1,0) bayer=2 -> Pure Green */
        (0U << 0) | (0U << 10) | (0x3FFU << 20),       /* (0,1) bayer=3 -> Pure Blue */
        (0x202U << 0) | (0x202U << 10) | (0x202U << 20)/* (1,1) bayer=1: (514+1)>>2 = 128 (0x80) */
    };
    uint32_t out10[4] = {0};
    assert(o1w_blit_primary_to_dpu((uint8_t *)out10, 8, 2, 2, (const uint8_t *)hdr10, 8, 2, 2, O1W_DXGI_FORMAT_R10G10B10A2_UNORM) == 4ULL);
    assert(out10[0] == 0xFFFF0000U);
    assert(out10[1] == 0xFF00FF00U);
    assert(out10[2] == 0xFF0000FFU);
    assert(out10[3] == 0xFF808080U);

    /* 4. scRGB FP16 pure-integer IEEE-754 half-float decoder */
    uint16_t fp16[4 * 4] = {
        0x3C00U, 0x0000U, 0x0000U, 0x3C00U, /* (1.0, 0.0, 0.0) -> 0xFFFF0000 */
        0x3400U, 0x3400U, 0x3400U, 0x3C00U, /* (0.25, 0.25, 0.25) -> sqrt(0.25)*255 = 128 (0x80) */
        0xBC00U, 0x7C00U, 0x7E00U, 0x3C00U, /* (-1.0->0, +Inf->255, NaN->0) -> 0xFF00FF00 */
        0x0000U, 0x0000U, 0x3C00U, 0x3C00U  /* (0.0, 0.0, 1.0) -> 0xFF0000FF */
    };
    uint32_t outfp[4] = {0};
    assert(o1w_blit_primary_to_dpu((uint8_t *)outfp, 16, 4, 1, (const uint8_t *)fp16, 32, 4, 1, O1W_DXGI_FORMAT_R16G16B16A16_FLOAT) == 4ULL);
    assert(outfp[0] == 0xFFFF0000U);
    assert(outfp[1] == 0xFF808080U);
    assert(outfp[2] == 0xFF00FF00U);
    assert(outfp[3] == 0xFF0000FFU);
    printf("[PASS] Test 4: Zero-SIMD SDR/HDR10 (BGRA8/RGBA8/R10G10B10A2 Bayer/scRGB FP16) blitters verified\n");
}

static void test_display_edid_qai23_dcs(void) {
    uint8_t edid[256];
    o1d_build_edid_256(edid);
    uint32_t s0 = 0, s1 = 0;
    for (int i = 0; i < 128; ++i) { s0 += edid[i]; s1 += edid[128 + i]; }
    assert((s0 & 0xFFU) == 0U && (s1 & 0xFFU) == 0U);
    assert(edid[20] == 0xB5U && edid[136] == 0xE6U && edid[138] == 0x07U);

    DXGK_QUERYINTEGRATEDDISPLAYOUT2 q23;
    o1d_fill_integrated_display_out2(&q23, 3200U, 2136U);
    assert(q23.LinkCapabilities == 0x003EU);
    assert(q23.Colorimetry.StandardColorimetryFlags == 0x06U);
    assert(q23.DisplayTechnology == DXGK_DISPLAY_TECH_OLED);

    uint32_t hdr = 0, pld = 0;
    o1d_build_dcs_backlight_pkt(o1d_millinits_to_dbv(O1_NITS_MAX_MILLI), &hdr, &pld);
    assert(hdr == 0x00000339U && pld == 0x00FF1F51U);
    printf("[PASS] Test 5: 256B HDR10 EDID, QAI23 (link=0x003e, ST2084), & Dual-DSI2 DCS verified\n");
}

static void test_perf_qai_24_25_26_27(void) {
    assert(O1W_QAI_NODEPERFDATA == 24U);
    assert(O1W_QAI_ADAPTERPERFDATA == 25U);
    assert(O1W_QAI_ADAPTERPERFDATA_CAPS == 26U);
    assert(O1W_QAI_GPUVERSION == 27U);
    assert(STATUS_BUFFER_TOO_SMALL == (NTSTATUS)0xC0000023L);

    /* QAI 26 ADAPTERPERFDATA_CAPS: exact 28-byte packed layout, must NOT write byte 28..31 */
    uint8_t caps26[32];
    for (int i = 0; i < 32; ++i) caps26[i] = 0xAAU;
    assert(o1w_fill_qai_adapter_perfdata_caps(caps26, 27U) == 0);
    assert(caps26[0] == 0xAAU && caps26[27] == 0xAAU);
    assert(o1w_fill_qai_adapter_perfdata_caps(NULL, 28U) == 0);
    assert(o1w_fill_qai_adapter_perfdata_caps(caps26, 28U) == 1);
    assert(*(uint64_t *)(caps26 + 0x00U) == O1W_PERF_MAX_MEM_BANDWIDTH);
    assert(*(uint64_t *)(caps26 + 0x08U) == 0ULL);
    assert(*(uint32_t *)(caps26 + 0x10U) == 0U);
    assert(*(uint32_t *)(caps26 + 0x14U) == 850U);
    assert(*(uint32_t *)(caps26 + 0x18U) == 800U);
    for (int i = 28; i < 32; ++i) assert(caps26[i] == 0xAAU);

    /* QAI 24 NODEPERFDATA: exact 48-byte layout */
    uint8_t node24[48];
    for (int i = 0; i < 48; ++i) node24[i] = 0xAAU;
    assert(o1w_fill_qai_node_perfdata(node24, 47U, 0U) == 0);
    assert(node24[0] == 0xAAU && node24[47] == 0xAAU);
    assert(o1w_fill_qai_node_perfdata(NULL, 48U, 0U) == 0);
    assert(o1w_fill_qai_node_perfdata(node24, 48U, 0U) == 1);
    assert(*(uint64_t *)(node24 + 0x00U) == O1W_PERF_GPU_FREQ_HZ);
    assert(*(uint64_t *)(node24 + 0x08U) == O1W_PERF_GPU_FREQ_HZ);
    assert(*(uint64_t *)(node24 + 0x10U) == O1W_PERF_GPU_FREQ_HZ);
    assert(*(uint32_t *)(node24 + 0x18U) == 0U);
    assert(*(uint32_t *)(node24 + 0x1CU) == 0U);
    assert(*(uint32_t *)(node24 + 0x20U) == 0U);
    assert(*(uint32_t *)(node24 + 0x24U) == 0U);
    assert(*(uint64_t *)(node24 + 0x28U) == 0ULL);

    /* QAI 25 ADAPTERPERFDATA: exact 56-byte layout (8-byte aligned) */
    uint8_t adap25[56];
    for (int i = 0; i < 56; ++i) adap25[i] = 0xAAU;
    assert(o1w_fill_qai_adapter_perfdata(adap25, 55U) == 0);
    assert(adap25[0] == 0xAAU && adap25[55] == 0xAAU);
    assert(o1w_fill_qai_adapter_perfdata(NULL, 56U) == 0);
    assert(o1w_fill_qai_adapter_perfdata(adap25, 56U) == 1);
    assert(*(uint64_t *)(adap25 + 0x00U) == O1W_PERF_MEM_FREQ_HZ);
    assert(*(uint64_t *)(adap25 + 0x08U) == O1W_PERF_MEM_FREQ_HZ);
    assert(*(uint64_t *)(adap25 + 0x10U) == O1W_PERF_MEM_FREQ_HZ);
    assert(*(uint64_t *)(adap25 + 0x18U) == 0ULL);
    assert(*(uint64_t *)(adap25 + 0x20U) == 0ULL);
    assert(*(uint32_t *)(adap25 + 0x28U) == 0U);
    assert(*(uint32_t *)(adap25 + 0x2CU) == 0U);
    assert(*(uint32_t *)(adap25 + 0x30U) == 400U);
    assert(adap25[0x34U] == 0U);
    assert(adap25[0x35U] == 0U && adap25[0x36U] == 0U && adap25[0x37U] == 0U);

    /* QAI 27 GPUVERSION: exact 128-byte UTF-16LE layout */
    uint8_t gpu27[128];
    for (int i = 0; i < 128; ++i) gpu27[i] = 0xAAU;
    assert(o1w_fill_qai_gpuversion(gpu27, 127U) == 0);
    assert(gpu27[0] == 0xAAU && gpu27[127] == 0xAAU);
    assert(o1w_fill_qai_gpuversion(NULL, 128U) == 0);
    assert(o1w_fill_qai_gpuversion(gpu27, 128U) == 1);
    static const char kExpectBios[] = "XRING O1";
    static const char kExpectArch[] = "Immortalis-G925 MC16";
    for (int i = 0; kExpectBios[i] != '\0'; ++i) {
        assert(gpu27[i * 2] == (uint8_t)kExpectBios[i] && gpu27[i * 2 + 1] == 0U);
    }
    assert(gpu27[16] == 0U && gpu27[17] == 0U);
    for (int i = 0; kExpectArch[i] != '\0'; ++i) {
        assert(gpu27[64 + i * 2] == (uint8_t)kExpectArch[i] && gpu27[64 + i * 2 + 1] == 0U);
    }
    assert(gpu27[64 + 20 * 2] == 0U && gpu27[64 + 20 * 2 + 1] == 0U);
    for (int i = 18; i < 64; ++i) assert(gpu27[i] == 0U);
    for (int i = 64 + 42; i < 128; ++i) assert(gpu27[i] == 0U);
    printf("[PASS] Test 6: Perf QAI(24/25/26/27) fillers byte layouts & small-buffer rejection verified\n");
}

int main(void) {
    test_wddm25_abi_layouts();
    test_qai_fillers();
    test_formats_and_std_alloc();
    test_hdr_and_sdr_blitters();
    test_display_edid_qai23_dcs();
    test_perf_qai_24_25_26_27();
    return 0;
}
"""


def run(cmd, **kw):
    res = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if res.returncode != 0:
        print("FAILED:", " ".join(map(str, cmd)))
        if res.stdout:
            print(res.stdout)
        if res.stderr:
            print(res.stderr)
        sys.exit(res.returncode)
    return res


def read_exports(pe_path: Path) -> set[str]:
    out = run([str(LLVM_READOBJ), "--coff-exports", str(pe_path)]).stdout
    exps = set()
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("Name:"):
            exps.add(s.split(":", 1)[1].strip())
    return exps


def read_imports(pe_path: Path) -> dict[str, set[str]]:
    out = run([str(LLVM_READOBJ), "--coff-imports", str(pe_path)]).stdout
    imps: dict[str, set[str]] = {}
    cur = None
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("Name:"):
            cur = s.split(":", 1)[1].strip().lower()
            imps.setdefault(cur, set())
        elif s.startswith("Symbol:") and cur is not None:
            imps[cur].add(s.split(":", 1)[1].strip().split()[0])
    return imps


def check_pe_reloc_and_dll(sys_path: Path):
    out = run([str(LLVM_READOBJ), "--file-headers", str(sys_path)]).stdout
    has_dll = "IMAGE_FILE_DLL" in out
    m = re.search(r"BaseRelocationTableSize:\s*0x([0-9a-fA-F]+)", out)
    reloc_sz = int(m.group(1), 16) if m else 0
    if not has_dll or reloc_sz == 0:
        print(f"ERROR: PE gate failed! IMAGE_FILE_DLL={has_dll}, BaseRelocationTableSize=0x{reloc_sz:x}")
        sys.exit(1)
    print(f"[PASS] PE gate: IMAGE_FILE_DLL=True, BaseRelocationTableSize=0x{reloc_sz:x}")


def check_zero_simd_and_event_indirection(sys_path: Path):
    dis = run([str(LLVM_OBJDUMP), "-d", str(sys_path)]).stdout
    bad = []
    simd_re = re.compile(r"\b([vqsdh]\d+|fmov|fadd|fmul|movi|ld1|st1)\b")
    for line in dis.splitlines():
        if "\t" not in line:
            continue
        parts = line.split("\t", 2)
        if len(parts) < 3:
            continue
        insn = parts[1].strip() + " " + parts[2].strip()
        if simd_re.search(insn):
            bad.append(line.strip())
    if bad:
        print(f"ERROR: Found {len(bad)} SIMD/FP instructions in {sys_path.name}!")
        for b in bad[:10]:
            print(" ", b)
        sys.exit(1)
    print(f"[PASS] Zero SIMD/FP instructions verified in {sys_path.name}")

    # Verify ExEventObjectType DATA import uses exact double-dereference via its IAT slot
    imp_out = run([str(LLVM_READOBJ), "--coff-imports", str(sys_path)]).stdout
    m_iat = re.search(r"ImportAddressTableRVA:\s*0x([0-9a-fA-F]+)", imp_out)
    syms = [m.group(1) for m in re.finditer(r"Symbol:\s*([A-Za-z0-9_]+)", imp_out)]
    if not m_iat or "ExEventObjectType" not in syms:
        print("ERROR: ExEventObjectType not found in IAT!")
        sys.exit(1)
    iat_rva = int(m_iat.group(1), 16) + syms.index("ExEventObjectType") * 8
    page_off = iat_rva & 0xFFF
    lines = dis.splitlines()
    double_loads = 0
    for i, line in enumerate(lines):
        m1 = re.search(rf"ldr\t(x\d+),\s*\[x\d+,\s*#(?:{page_off}|0x{page_off:x})\]", line)
        if not m1:
            continue
        reg = m1.group(1)
        window = "\n".join(lines[i + 1 : i + 12])
        if re.search(rf"ldr\tx\d+,\s*\[{reg}\]", window):
            double_loads += 1
    if double_loads == 0:
        print(f"ERROR: Expected double-load indirection for ExEventObjectType (IAT off {page_off}), found 0!")
        sys.exit(1)
    print(f"[PASS] ExEventObjectType DATA-import double-indirection verified (IAT+0x{page_off:x}, {double_loads} sites)")


def main():
    # 1. Host TDD suite (WSL gcc)
    test_c = BUILD_DIR / "test_o1disp_wddm25.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        "gcc -O2 -Wall -Wextra -I/mnt/f/WOA/jinghu_woa/v2_reboot/src "
        "/mnt/f/WOA/jinghu_woa/v2_reboot/out/build/o1disp_wddm25/test_o1disp_wddm25.c "
        "-o /tmp/o1disp_wddm25_host_test && /tmp/o1disp_wddm25_host_test"
    ], capture_output=True)
    if p.returncode != 0:
        print(p.stdout.decode("utf-8", "replace"))
        print(p.stderr.decode("utf-8", "replace"))
        sys.exit(p.returncode)
    print(p.stdout.decode("utf-8", "replace").strip())

    # 2. Import library for ntoskrnl.exe (with ExEventObjectType DATA)
    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    run([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{ntos_def}", f"/out:{BUILD_DIR / 'ntos_dummy.dll'}", f"/implib:{ntos_lib}",
    ])

    # 3. Compile freestanding ARM64 Full WDDM 2.5 driver (-mgeneral-regs-only)
    obj = BUILD_DIR / "o1disp_wddm25.obj"
    sys_raw = BUILD_DIR / "o1disp_wddm25_unsigned.sys"
    run([
        str(CLANG),
        "--target=aarch64-pc-windows-msvc",
        "-O2",
        "-ffreestanding",
        "-mgeneral-regs-only",
        "-fno-stack-protector",
        "-fno-stack-check",
        "-fno-strict-aliasing",
        "-fno-builtin",
        "-Wall",
        "-Wextra",
        "-I", str(ROOT / "src"),
        "-c", str(SRC_C),
        "-o", str(obj),
    ])

    run([
        str(LLD_LINK),
        "/dll",
        "/driver",
        "/nodefaultlib",
        "/subsystem:native",
        "/entry:DriverEntry",
        "/machine:arm64",
        "/base:0x140000000",
        str(obj),
        str(ntos_lib),
        f"/out:{sys_raw}",
    ])

    # 4. Strict PE / Import / 0-SIMD / ExEventObjectType Verification Gates
    check_pe_reloc_and_dll(sys_raw)
    imps = read_imports(sys_raw)
    assert set(imps.keys()) == {"ntoskrnl.exe"}, f"Unexpected import DLLs: {imps.keys()}"
    ntos_exps = read_exports(REF_NTOS_EXE)
    missing = imps["ntoskrnl.exe"] - ntos_exps
    if missing:
        print("ERROR: Missing ntoskrnl.exe exports:", sorted(missing))
        sys.exit(1)
    print(f"[PASS] All {len(imps['ntoskrnl.exe'])} ntoskrnl.exe imports verified against jinghu Build 26200")
    check_zero_simd_and_event_indirection(sys_raw)

    # 5. Sign o1disp.sys, copy o1disp.inf, generate signed o1disp.cat in SEPARATE staging dir
    out_sys = OUT_PKG / "o1disp.sys"
    out_inf = OUT_PKG / "o1disp.inf"
    out_cat = OUT_PKG / "o1disp.cat"
    out_sys.write_bytes(sys_raw.read_bytes())
    signer.sign_authenticode_sha256(out_sys)
    out_inf.write_bytes(SRC_INF.read_bytes())
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])

    print(f"[OK] staged o1disp_wddm25/o1disp.sys ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")
    print(f"[OK] staged o1disp_wddm25/o1disp.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")


if __name__ == "__main__":
    main()
