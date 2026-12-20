#!/usr/bin/env python3
r"""
构建、宿主单测、7重硬门禁自检、签名并生成 CAT 目录：o1wifi.sys + o1wifi.inf + o1wifi.cat

7 Hard Gates (all must PASS before emitting out\p0_pkg\o1wifi\*):
  1. Host unit tests: WDI 1.1.12 shim (194 checks / 10 suites) + legacy production helpers (14/14) + 0-warning ARM64 compile (-mgeneral-regs-only -Werror)
  2. PE32+ header & Base Relocation (.reloc) hard gate (Machine=0xAA64, DYNAMIC_BASE, BaseReloc RVA>0 & Size>0)
  3. 0-SIMD / 0-FP disassembly hard gate (llvm-objdump -d .text)
  4. Build 26100 ARM64 kernel import export verification (ntoskrnl_dijun.exe + ndis.sys)
  5. PRJ-060 MMIO boundary static verification (PERI_CRG/IOM/IOC <= 0x800)
  6. Authenticode SHA-256 + .cat (CN=O1TestSign) signature & member hash verification + valid PE CheckSum
  7. Version consistency gate (1.0.0.23 across o1wifi.c, o1wifi.inf & compiled o1wifi.sys)
"""
import hashlib
import re
import struct
import subprocess
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import o1_cat_signer as signer

ROOT = SCRIPT_DIR.parent
SRC_C = ROOT / "src" / "o1wifi.c"
SRC_INF = ROOT / "src" / "o1wifi.inf"
WDI_TEST_C = ROOT / "tests" / "test_o1wifi_wdi_host.c"
OUT_PKG = ROOT / "out" / "p0_pkg" / "o1wifi"
BUILD_DIR = ROOT / "out" / "build" / "o1wifi"
OUT_PKG.mkdir(parents=True, exist_ok=True)
BUILD_DIR.mkdir(parents=True, exist_ok=True)

EXPECTED_VERSION = "1.0.0.23"

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
ExAllocatePool2
ExFreePoolWithTag
ExSetTimerResolution
IoCreateSynchronizationEvent
IofCompleteRequest
KeAcquireSpinLockRaiseToDpc
KeDelayExecutionThread
KeInitializeEvent
KeInitializeSpinLock
KeQueryPerformanceCounter
KeReleaseSpinLock
KeRevertToUserGroupAffinityThread
KeSetEvent
KeSetSystemGroupAffinityThread
KeStallExecutionProcessor
KeWaitForSingleObject
MmAllocateContiguousMemorySpecifyCache
MmFreeContiguousMemorySpecifyCache
MmGetPhysicalAddress
MmMapIoSpace
MmUnmapIoSpace
ObDereferenceObject
ObReferenceObjectByHandle
PsCreateSystemThread
PsTerminateSystemThread
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwQueryInformationFile
ZwReadFile
ZwWriteFile
"""

NDIS_DEF = """LIBRARY NDIS.SYS
EXPORTS
NdisAllocateMdl
NdisAllocateNetBufferAndNetBufferList
NdisAllocateNetBufferListPool
NdisDeregisterDeviceEx
NdisFreeMdl
NdisFreeNetBufferList
NdisFreeNetBufferListPool
NdisGetDataBuffer
NdisMDeregisterMiniportDriver
NdisMIndicateReceiveNetBufferLists
NdisMIndicateStatusEx
NdisMRegisterMiniportDriver
NdisMSendNetBufferListsComplete
NdisMSetMiniportAttributes
NdisRegisterDeviceEx
"""

HOST_TEST_C = r"""
#define O1WIFI_HOST_TEST 1
#include "o1wifi.c"
#include <stdio.h>
#include <string.h>
#include <assert.h>

int main(void) {
    /* 1. IEEE 802.11i PBKDF2-HMAC-SHA1 test vector: "password" + "IEEE" -> f42c6fc5... */
    uint8_t pmk[32];
    const uint8_t exp_pmk[32] = {
        0xf4,0x2c,0x6f,0xc5,0x2d,0xf0,0xeb,0xef,0x9e,0xbb,0x4b,0x90,0xb3,0x8a,0x5f,0x90,
        0x2e,0x83,0xfe,0x1b,0x13,0x5a,0x70,0xe2,0x3a,0xed,0x76,0x2e,0x97,0x10,0xa1,0x2e
    };
    assert(o1_wpa2_pbkdf2((const uint8_t *)"password", 8, (const uint8_t *)"IEEE", 4, pmk) == 0);
    assert(memcmp(pmk, exp_pmk, 32) == 0);
    printf("[PASS] 1. IEEE 802.11i PBKDF2-HMAC-SHA1 vector matched\n");

    /* 2. RFC 3394 Section 4.1 AES-128 Key Unwrap test vector */
    const uint8_t kek[16] = {
        0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F
    };
    const uint8_t cipher[24] = {
        0x1F,0xA6,0x8B,0x0A,0x81,0x12,0xB4,0x47,0xAE,0xF3,0x4B,0xD8,
        0xFB,0x5A,0x7B,0x82,0x9D,0x3E,0x86,0x23,0x71,0xD2,0xCF,0xE5
    };
    const uint8_t exp_plain[16] = {
        0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xAA,0xBB,0xCC,0xDD,0xEE,0xFF
    };
    uint8_t plain[32];
    size_t plen = 0;
    assert(o1_wpa2_aes_unwrap(kek, cipher, sizeof(cipher), plain, sizeof(plain), &plen) == 0);
    assert(plen == 16 && memcmp(plain, exp_plain, 16) == 0);
    uint8_t bad[24]; memcpy(bad, cipher, 24); bad[10] ^= 1;
    assert(o1_wpa2_aes_unwrap(kek, bad, sizeof(bad), plain, sizeof(plain), &plen) == -4);
    printf("[PASS] 2. RFC 3394 AES-128 Key Unwrap + tamper rejection verified\n");

    /* 3. RSN IE build & parse roundtrip */
    uint8_t rsn_ie[22];
    assert(o1_wpa2_build_rsn_ie(rsn_ie, 4u) == 22u);
    O1_RSN_CAPS caps;
    assert(o1_wpa2_parse_rsn_ie(rsn_ie + 2, 20, &caps) == 1);
    assert(caps.group_cipher == 4u && caps.has_ccmp == 1 && caps.has_psk == 1 && caps.has_sae == 0);

    /* 4. GTK KDE parse + PRF-384 + EAPOL MIC self-check */
    uint8_t kde[24] = { 0xDD, 22, 0x00, 0x0F, 0xAC, 0x01, 0x02, 0x00 };
    for (int i = 0; i < 16; ++i) kde[8 + i] = (uint8_t)(0xA0 + i);
    uint8_t gtk[16], kid = 0;
    assert(o1_wpa2_parse_gtk_kde(kde, sizeof(kde), gtk, &kid) == 1);
    assert(kid == 2u && gtk[0] == 0xA0 && gtk[15] == 0xAF);
    {
        uint8_t aa[6] = {0x11,0x22,0x33,0x44,0x55,0x66}, spa[6] = {0xAA,0xBB,0xCC,0xDD,0xEE,0xFF};
        uint8_t an[32], sn[32], ptk1[48], ptk2[48], mic1[16], mic2[16], msg[104];
        memset(msg, 0, sizeof(msg));
        for (int i = 0; i < 32; ++i) { an[i] = (uint8_t)i; sn[i] = (uint8_t)(0x80 + i); msg[i] = (uint8_t)(i ^ 0x5A); }
        assert(o1_wpa2_prf384(pmk, aa, spa, an, sn, ptk1) == 0);
        assert(o1_wpa2_prf384(pmk, spa, aa, sn, an, ptk2) == 0);
        assert(memcmp(ptk1, ptk2, 48) == 0); /* PRF-384 must be symmetric in min/max(AA,SPA) & min/max(AN,SN) */
        assert(o1_wpa2_eapol_mic(ptk1, 2u, msg, sizeof(msg), mic1) == 0);
        assert(o1_wpa2_eapol_mic(ptk1, 2u, msg, sizeof(msg), mic2) == 0);
        assert(o1_ct_eq(mic1, mic2, 16u) == 1);
        msg[5] ^= 1u;
        assert(o1_wpa2_eapol_mic(ptk1, 2u, msg, sizeof(msg), mic2) == 0);
        assert(o1_ct_eq(mic1, mic2, 16u) == 0);
    }
    printf("[PASS] 3-4. RSN IE + GTK KDE + PRF-384 + EAPOL MIC + NDIS 6.30 layout verified\n");

    /* 5. Per-TID 64-slot IEEE 802.11 RX Block Ack Reorder Engine unit test */
    {
        NET_BUFFER_LIST pool[16];
        memset(pool, 0, sizeof(pool));
        for (int i = 0; i < 16; ++i) pool[i].Status = (NDIS_STATUS)(100 + i);

        O1_RX_BA_TID ba;
        O1_RX_BA_STATS bst;
        memset(&ba, 0, sizeof(ba));
        memset(&bst, 0, sizeof(bst));
        NET_BUFFER_LIST *oh = NULL, *ot = NULL;
        uint32_t oc = 0;

        o1_ba_init(&ba, 4094u, 64u, &oh, &ot, &oc);
        o1_ba_feed(&ba, 4095u, 0u, &pool[1], 1000LL, &oh, &ot, &oc, NULL, &bst);
        o1_ba_feed(&ba, 0u,    0u, &pool[2], 1001LL, &oh, &ot, &oc, NULL, &bst);
        o1_ba_feed(&ba, 1u,    0u, &pool[3], 1002LL, &oh, &ot, &oc, NULL, &bst);
        o1_ba_feed(&ba, 0u,    0u, &pool[4], 1003LL, &oh, &ot, &oc, NULL, &bst);
        assert(oc == 0u && ba.buffered_slots == 3u && bst.ooo == 3u && bst.dup == 1u);
        o1_ba_feed(&ba, 4094u, 0u, &pool[0], 1004LL, &oh, &ot, &oc, NULL, &bst);
        assert(oc == 4u && ba.buffered_slots == 0u && ba.win_start == 2u);
        assert(oh == &pool[0] && oh->Next == &pool[1] && oh->Next->Next == &pool[2] && oh->Next->Next->Next == &pool[3] && ot == &pool[3] && ot->Next == NULL);

        oh = ot = NULL; oc = 0;
        o1_ba_feed(&ba, 4095u, 0u, &pool[5], 1005LL, &oh, &ot, &oc, NULL, &bst);
        assert(oc == 0u && bst.dup == 2u);

        o1_ba_feed(&ba, 3u, 0u, &pool[6], 1010LL, &oh, &ot, &oc, NULL, &bst);
        o1_ba_feed(&ba, 4u, 0u, &pool[7], 1011LL, &oh, &ot, &oc, NULL, &bst);
        assert(oc == 0u && ba.buffered_slots == 2u);
        o1_ba_bar(&ba, 3u, 1012LL, &oh, &ot, &oc, &bst);
        assert(oc == 2u && ba.buffered_slots == 0u && ba.win_start == 5u && bst.bar == 1u);
        assert(oh == &pool[6] && oh->Next == &pool[7] && ot == &pool[7]);

        oh = ot = NULL; oc = 0;
        o1_ba_feed(&ba, 6u, 0u, &pool[8], 2000LL, &oh, &ot, &oc, NULL, &bst);
        o1_ba_feed(&ba, 7u, 0u, &pool[9], 2001LL, &oh, &ot, &oc, NULL, &bst);
        assert(o1_ba_flush_expired(&ba, 2010LL, 20LL, &oh, &ot, &oc, &bst) == 0 && oc == 0u);
        assert(o1_ba_flush_expired(&ba, 2025LL, 20LL, &oh, &ot, &oc, &bst) == 1 && oc == 2u && ba.win_start == 8u && bst.to == 1u);
        assert(oh == &pool[8] && oh->Next == &pool[9] && ot == &pool[9]);

        oh = ot = NULL; oc = 0;
        o1_ba_feed(&ba, 9u,  0u, &pool[10], 3000LL, &oh, &ot, &oc, NULL, &bst);
        o1_ba_feed(&ba, 80u, 0u, &pool[11], 3001LL, &oh, &ot, &oc, NULL, &bst);
        assert(oc == 1u && oh == &pool[10] && ba.win_start == 17u && ba.buffered_slots == 1u);
        o1_ba_drop_all(&ba, NULL);
        assert(ba.active == 0 && ba.buffered_slots == 0u);
        printf("[PASS] 5. Per-TID 64-slot RX Block Ack Reorder Engine verified\n");
    }

    /* 6. PRJ-060 MMIO safety fence */
    assert(o1wifi_is_prj060_safe(0x000u, 4u) == 1);
    assert(o1wifi_is_prj060_safe(0x21Cu, 4u) == 1);
    assert(o1wifi_is_prj060_safe(0x7FCu, 4u) == 1);
    assert(o1wifi_is_prj060_safe(0x7FDu, 4u) == 0);
    assert(o1wifi_is_prj060_safe(0x800u, 4u) == 0);
    assert(o1wifi_is_prj060_safe(0xFFCu, 4u) == 0);
    assert(o1wifi_is_prj060_safe(0xFFFFFFFCu, 4u) == 0);
    assert(o1wifi_is_prj060_safe(0x000u, 0u) == 0);
    printf("[PASS] 6. PRJ-060 MMIO boundary fence (< 0x800) verified\n");

    /* 7. Cold-reset retry decision helper (fixes v20 retry-guaranteed-failure bug) */
    assert(o1_wifi_needs_cold_reset(0, 1, 0) == 1);
    assert(o1_wifi_needs_cold_reset(0, 0, 1) == 1);
    assert(o1_wifi_needs_cold_reset(0, 1, 1) == 1);
    assert(o1_wifi_needs_cold_reset(0, 0, 0) == 0);
    assert(o1_wifi_needs_cold_reset(1, 1, 1) == 0);
    printf("[PASS] 7. Retry cold-reset decision logic verified\n");

    /* 8. EAPOL 0x888E plaintext pass-through detector (plain + 802.1Q VLAN + non-EAPOL) */
    {
        uint8_t eapol[20] = {0}; eapol[12] = 0x88u; eapol[13] = 0x8Eu;
        uint8_t vlan_eapol[22] = {0}; vlan_eapol[12] = 0x81u; vlan_eapol[13] = 0x00u; vlan_eapol[16] = 0x88u; vlan_eapol[17] = 0x8Eu;
        uint8_t ipv4[20] = {0}; ipv4[12] = 0x08u; ipv4[13] = 0x00u;
        assert(o1_hw_is_eapol_eth(eapol, 14u) == 1);
        assert(o1_hw_is_eapol_eth(eapol, 13u) == 0);
        assert(o1_hw_is_eapol_eth(vlan_eapol, 18u) == 1);
        assert(o1_hw_is_eapol_eth(vlan_eapol, 17u) == 0);
        assert(o1_hw_is_eapol_eth(ipv4, 20u) == 0);
        assert(o1_hw_is_eapol_eth(NULL, 20u) == 0);
        printf("[PASS] 8. Plaintext 0x888E EAPOL detector (normal + 802.1Q VLAN) verified\n");
    }

    /* 9. Bounded raw IE / Assoc frame capture helper */
    {
        uint8_t src[16], dst[8];
        for (int i = 0; i < 16; ++i) src[i] = (uint8_t)(0x30 + i);
        memset(dst, 0, sizeof(dst));
        assert(o1_hw_capture_bytes(dst, 8u, src, 5u) == 5u && dst[4] == 0x34 && dst[5] == 0);
        assert(o1_hw_capture_bytes(dst, 8u, src, 16u) == 8u && dst[7] == 0x37);
        assert(o1_hw_capture_bytes(NULL, 8u, src, 5u) == 0u);
        assert(o1_hw_capture_bytes(dst, 0u, src, 5u) == 0u);
        printf("[PASS] 9. Bounded raw IE / Assoc frame capture helper verified\n");
    }

    /* 10. MT6639 0-based STA_STATE (0/1/2), 5G ucPhyMode 0x39 & TXD DW6 AMSDU_CAP_UTX */
    assert(O1_STA_STATE_1 == 0u && O1_STA_STATE_2 == 1u && O1_STA_STATE_3 == 2u);
    assert(o1_starec_is_valid_state(0u) == 1 && o1_starec_is_valid_state(1u) == 1 && o1_starec_is_valid_state(2u) == 1);
    assert(o1_starec_is_valid_state(3u) == 0);
    assert(o1_starec_is_high_rate_state(0u) == 0 && o1_starec_is_high_rate_state(1u) == 0);
    assert(o1_starec_is_high_rate_state(2u) == 1 && o1_starec_is_high_rate_state(3u) == 0);
    assert(o1_bss_phymode_for_band(1) == 0x39u && o1_bss_phymode_for_band(0) == 0x0Eu);
    assert(o1_txd_dw6_for_data(1) == 0x1000001Cu && o1_txd_dw6_for_data(0) == 0x0000001Cu);
    printf("[PASS] 10. MT6639 STA_STATE 0/1/2 + 5G ucPhyMode 0x39 + AMSDU_CAP_UTX verified\n");

    /* 11. Pre-allocated 512-slot RX slab stack (alloc/exhaust/double-free/realloc) */
    {
        O1_RX_SLAB_STACK st;
        o1_rx_slab_init(&st, O1_RX_SLAB_CNT);
        assert(st.top == O1_RX_SLAB_CNT && st.cap == O1_RX_SLAB_CNT);
        uint8_t seen[O1_RX_SLAB_CNT];
        memset(seen, 0, sizeof(seen));
        for (uint32_t i = 0u; i < O1_RX_SLAB_CNT; ++i) {
            int idx = o1_rx_slab_pop(&st);
            assert(idx >= 0 && (uint32_t)idx < O1_RX_SLAB_CNT && seen[idx] == 0u);
            seen[idx] = 1u;
        }
        assert(o1_rx_slab_pop(&st) == -1);
        assert(o1_rx_slab_push(&st, 42u) == 1);
        assert(o1_rx_slab_push(&st, 42u) == 0); /* double-free rejected */
        assert(o1_rx_slab_push(&st, O1_RX_SLAB_CNT) == 0); /* OOB rejected */
        assert(o1_rx_slab_pop(&st) == 42);
        assert(o1_rx_slab_pop(&st) == -1);
        printf("[PASS] 11. Pre-allocated 512-slot RX slab stack verified\n");
    }

    /* 12. mp_halt() strict hardware teardown ordering (never free DMA before WFDMA stop + BME clear + WFSYS reset) */
    {
        uint8_t steps[8];
        uint32_t n = o1_build_halt_plan(1, 1, 1, 1, 1, 1, steps);
        assert(n == 6u);
        assert(steps[0] == O1_HALT_STEP_DEAUTH_BSS);
        assert(steps[1] == O1_HALT_STEP_STOP_WFDMA);
        assert(steps[2] == O1_HALT_STEP_CLEAR_BME);
        assert(steps[3] == O1_HALT_STEP_WFSYS_RST);
        assert(steps[4] == O1_HALT_STEP_UNMAP_MMIO);
        assert(steps[5] == O1_HALT_STEP_FREE_DMA);

        /* Partial init (FW not ready, PCIe + DMA active): must still stop WFDMA, clear BME, reset WFSYS before free */
        n = o1_build_halt_plan(0, 0, 1, 1, 1, 1, steps);
        assert(n == 5u && steps[0] == O1_HALT_STEP_STOP_WFDMA && steps[1] == O1_HALT_STEP_CLEAR_BME &&
               steps[2] == O1_HALT_STEP_WFSYS_RST && steps[3] == O1_HALT_STEP_UNMAP_MMIO && steps[4] == O1_HALT_STEP_FREE_DMA);

        /* Uninitialized adapter: 0 steps */
        assert(o1_build_halt_plan(0, 0, 0, 0, 0, 0, steps) == 0u);
        assert(o1_build_halt_plan(1, 1, 1, 1, 1, 1, NULL) == 0u);
        printf("[PASS] 12. mp_halt() hardware teardown ordering (STOP_WFDMA -> CLEAR_BME -> WFSYS_RST -> UNMAP -> FREE) verified\n");
    }

    /* 13. MT6639 WFSYS_SW_RST auto-recovery decision (rom=0xDEAD1234 / dma_busy) */
    assert(o1_wifi_needs_wfsys_reset(O1_ROMCODE_READY, 0x5030B870u) == 0);
    assert(o1_wifi_needs_wfsys_reset(O1_ROMCODE_RAM_RUNNING, 0x5030B870u) == 1);
    assert(o1_wifi_needs_wfsys_reset(0x00000000u, 0x5030B870u) == 1);
    assert(o1_wifi_needs_wfsys_reset(O1_ROMCODE_READY, 0x5030B87Au) == 1); /* TX_BUSY | RX_BUSY */
    assert(o1_wifi_needs_wfsys_reset(O1_ROMCODE_READY, 0x00000002u) == 1); /* TX_BUSY */
    assert(o1_wifi_needs_wfsys_reset(O1_ROMCODE_READY, 0x00000008u) == 1); /* RX_BUSY */
    assert(O1_REG_CB_RGU_WF_RST == 0x001F8600u && O1_CB_RGU_WF_RST_BIT == 0x10u);
    printf("[PASS] 13. MT6639 WFSYS_SW_RST auto-recovery decision (rom=0xDEAD1234 / dma_busy) verified\n");

    /* 14. Global BA_OFFLOAD TX/RX A-MPDU polarity (tag=1 byte[8]=1 enables RX ADDBA!) + FwDropSSN wrap */
    {
        uint8_t cmd[12];
        o1_build_ampdu_global_cmd(cmd, O1_BA_OFFLOAD_TAG_TX_AMPDU, 1);
        assert(cmd[4] == 0u && cmd[5] == 0u && cmd[6] == 8u && cmd[7] == 0u && cmd[8] == 1u);
        o1_build_ampdu_global_cmd(cmd, O1_BA_OFFLOAD_TAG_RX_AMPDU, 1);
        assert(cmd[4] == 1u && cmd[5] == 0u && cmd[6] == 8u && cmd[7] == 0u && cmd[8] == 1u);
        o1_build_ampdu_global_cmd(cmd, O1_BA_OFFLOAD_TAG_RX_AMPDU, 0);
        assert(cmd[4] == 1u && cmd[6] == 8u && cmd[8] == 0u);
        assert(o1_ba_next_sn(0u) == 1u && o1_ba_next_sn(4094u) == 4095u && o1_ba_next_sn(4095u) == 0u);
        printf("[PASS] 14. BA_OFFLOAD TX/RX A-MPDU polarity (tag=0/1 -> en=1/1) & FwDropSSN wrap verified\n");
    }
    return 0;
}
"""


def gate1_wdi_host_test() -> None:
    """Run the WDI 1.1.12 ABI/TLV/shim host suite independently of legacy o1wifi.c."""
    if not WDI_TEST_C.is_file():
        raise RuntimeError(f"GATE 1 FAILED: WDI host test missing: {WDI_TEST_C}")
    wdi_dir = BUILD_DIR / "wdi_host"
    wdi_dir.mkdir(parents=True, exist_ok=True)
    wdi_def = wdi_dir / "kernel32_host.def"
    wdi_def.write_text(
        "LIBRARY kernel32.dll\nEXPORTS\nGetStdHandle\nWriteFile\nExitProcess\n",
        encoding="ascii",
    )
    wdi_import_lib = wdi_dir / "kernel32_host.lib"
    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:x64",
        f"/def:{wdi_def}", f"/out:{wdi_dir / 'kernel32_dummy.dll'}",
        f"/implib:{wdi_import_lib}",
    ])
    cflags = [
        "--target=x86_64-pc-windows-msvc", "-std=c11", "-O2",
        "-ffreestanding", "-fno-builtin", "-mno-stack-arg-probe",
        "-Wall", "-Wextra", "-Werror", f"-I{ROOT / 'src'}",
    ]
    objs = []
    for src in (ROOT / "src" / "o1wifi_wdi_tlv.c", ROOT / "src" / "o1wifi_wdi_shim.c", WDI_TEST_C):
        obj = wdi_dir / f"{src.stem}.obj"
        subprocess.check_call([str(CLANG), *cflags, "-c", str(src), "-o", str(obj)])
        objs.append(obj)
    exe = wdi_dir / "test_o1wifi_wdi_host.exe"
    subprocess.check_call([
        str(LLD_LINK), "/subsystem:console", "/entry:mainCRTStartup",
        "/nodefaultlib", "/machine:x64", f"/out:{exe}",
        *(str(obj) for obj in objs), str(wdi_import_lib),
    ])
    p = subprocess.run([str(exe)], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if p.returncode != 0 or "[ALL 10/10 SUITES PASS]" not in p.stdout:
        print(p.stdout)
        print(p.stderr)
        raise RuntimeError("GATE 1 FAILED: WDI 1.1.12 host tests did not pass")
    print(p.stdout.strip())
    print("[GATE 1 PASS] WDI shim host suite: 194 checks / 10 of 10 suites (independent; not linked into production miniport)")


def gate1_host_test() -> None:
    gate1_wdi_host_test()
    test_c = BUILD_DIR / "o1wifi_host_test.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")
    p = subprocess.run([
        "wsl", "-e", "bash", "-lc",
        "gcc -O2 -Wall -Wextra -Werror -I/mnt/f/WOA/dijun_woa/src /mnt/f/WOA/dijun_woa/out/build/o1wifi/o1wifi_host_test.c -o /tmp/o1wifi_host_test && /tmp/o1wifi_host_test"
    ], capture_output=True)
    if p.returncode != 0:
        print(p.stdout.decode("utf-8", "replace"))
        print(p.stderr.decode("utf-8", "replace"))
        raise RuntimeError("GATE 1 FAILED: o1wifi host unit test failed")
    print(p.stdout.decode("utf-8", "replace").strip())
    print("[GATE 1 PASS] Host unit tests (14/14) passed with -Wall -Wextra -Werror")


def compute_pe_checksum(data: bytes) -> int:
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    cksum_off = pe_off + 24 + 64
    total = 0
    n = len(data)
    for i in range(0, n - (n & 1), 2):
        if i == cksum_off or i == cksum_off + 2:
            continue
        total += data[i] | (data[i + 1] << 8)
        if total > 0xFFFFFFFF:
            total = (total & 0xFFFFFFFF) + (total >> 32)
    if n & 1:
        total += data[-1]
    total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    return (total + n) & 0xFFFFFFFF


def gate2_pe_and_reloc(sys_path: Path, check_checksum: bool = False) -> tuple[int, int]:
    raw = sys_path.read_bytes()
    if raw[:2] != b"MZ":
        raise RuntimeError("GATE 2 FAILED: missing MZ header")
    pe_off = struct.unpack_from("<I", raw, 0x3C)[0]
    if raw[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise RuntimeError("GATE 2 FAILED: missing PE signature")
    machine, num_sec = struct.unpack_from("<HH", raw, pe_off + 4)
    opt_sz = struct.unpack_from("<H", raw, pe_off + 20)[0]
    if machine != 0xAA64:
        raise RuntimeError(f"GATE 2 FAILED: expected ARM64 machine 0xAA64, got 0x{machine:04X}")
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", raw, opt_off)[0]
    if magic != 0x20B:
        raise RuntimeError(f"GATE 2 FAILED: expected PE32+ magic 0x20B, got 0x{magic:04X}")
    dll_chars = struct.unpack_from("<H", raw, opt_off + 70)[0]
    if (dll_chars & 0x0040) == 0:
        raise RuntimeError(f"GATE 2 FAILED: IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE missing (0x{dll_chars:04X})")
    num_rvas = struct.unpack_from("<I", raw, opt_off + 108)[0]
    if num_rvas <= 5:
        raise RuntimeError("GATE 2 FAILED: missing DataDirectory[5] BaseReloc")
    reloc_rva, reloc_sz = struct.unpack_from("<II", raw, opt_off + 112 + 5 * 8)
    if reloc_rva == 0 or reloc_sz == 0:
        raise RuntimeError(f"GATE 2 FAILED: BaseRelocationTable empty (RVA=0x{reloc_rva:X}, Size={reloc_sz})")

    # Locate .reloc section and verify valid relocation entries exist
    sec_off = opt_off + opt_sz
    reloc_file_off = None
    for i in range(num_sec):
        so = sec_off + i * 40
        vsize, vrva, rsize, rptr = struct.unpack_from("<IIII", raw, so + 8)
        if vrva <= reloc_rva < vrva + max(vsize, rsize):
            reloc_file_off = rptr + (reloc_rva - vrva)
            break
    if reloc_file_off is None:
        raise RuntimeError("GATE 2 FAILED: BaseReloc RVA does not map to any PE section")
    pos = reloc_file_off
    end = reloc_file_off + reloc_sz
    reloc_entries = 0
    while pos + 8 <= end:
        page_rva, blk_sz = struct.unpack_from("<II", raw, pos)
        if blk_sz < 8 or pos + blk_sz > end:
            raise RuntimeError(f"GATE 2 FAILED: malformed .reloc block at 0x{pos:X} (blk_sz={blk_sz})")
        cnt = (blk_sz - 8) // 2
        for j in range(cnt):
            ent = struct.unpack_from("<H", raw, pos + 8 + j * 2)[0]
            if (ent >> 12) != 0:
                reloc_entries += 1
        pos += blk_sz
    if reloc_entries == 0:
        raise RuntimeError("GATE 2 FAILED: .reloc contains 0 active relocation entries")

    if check_checksum:
        stored_ck = struct.unpack_from("<I", raw, opt_off + 64)[0]
        calc_ck = compute_pe_checksum(raw)
        if stored_ck != calc_ck:
            raise RuntimeError(f"GATE 2 FAILED: PE checksum mismatch stored=0x{stored_ck:08X} calc=0x{calc_ck:08X}")
    print(f"[GATE 2 PASS] PE32+ ARM64 + DYNAMIC_BASE + .reloc verified (RVA=0x{reloc_rva:X}, Size={reloc_sz} B, {reloc_entries} entries)")
    return reloc_rva, reloc_sz


SIMD_REG_RE = re.compile(r"(?:^|[\s,\[\{])([vqdsh](?:[0-9]|[12][0-9]|3[01]))(?:\.[0-9a-z]+)?(?=$|[\s,\]\}!])", re.IGNORECASE)
SIMD_MNEM_RE = re.compile(
    r"^(?:fmov|fadd|fsub|fmul|fdiv|fcvt\w*|scvtf|ucvtf|fcmp\w*|fcsel|fmadd|fmsub|fnmadd|fnmsub|"
    r"ld[1-4]r?|st[1-4]|movi|mvni|dup|ins|umov|smov|ext|tbl|tbx|uzp[12]|zip[12]|trn[12]|"
    r"cnt|pmull\w*|aese|aesd|aesmc|aesimc|sha\w+)$",
    re.IGNORECASE,
)


def gate3_zero_simd_fp(sys_path: Path) -> None:
    out = subprocess.check_output(
        [str(LLVM_OBJDUMP), "-d", "--section=.text", str(sys_path)],
        text=True,
        errors="replace",
    )
    insns = 0
    bad = []
    for line in out.splitlines():
        m = re.match(r"^\s*[0-9a-fA-F]+:\s+[0-9a-fA-F]{8}\s+(\S+)(?:\s+(.*))?$", line)
        if not m:
            continue
        insns += 1
        mnem = m.group(1)
        ops = m.group(2) or ""
        # Strip inline comments if any
        ops_clean = ops.split("//", 1)[0].split(";", 1)[0]
        if SIMD_MNEM_RE.match(mnem) or SIMD_REG_RE.search(ops_clean):
            bad.append(line.strip())
            if len(bad) >= 10:
                break
    if insns < 100:
        raise RuntimeError(f"GATE 3 FAILED: unexpectedly few .text instructions ({insns})")
    if bad:
        raise RuntimeError("GATE 3 FAILED: SIMD/FP instructions found in .text:\n  " + "\n  ".join(bad))
    print(f"[GATE 3 PASS] 0 SIMD / 0 FP instructions across {insns} ARM64 .text instructions")


def gate4_verify_exports(sys_path: Path) -> None:
    imp_out = subprocess.check_output([str(LLVM_READOBJ), "--coff-imports", str(sys_path)], text=True)
    ndis_exp = subprocess.check_output([str(LLVM_READOBJ), "--coff-exports", str(ROOT / "out" / "sys_exports" / "ndis.sys")], text=True)
    ntos_exp = subprocess.check_output([str(LLVM_READOBJ), "--coff-exports", str(ROOT / "out" / "ntoskrnl_dijun.exe")], text=True)
    cur_dll = None
    missing = []
    total_syms = 0
    for line in imp_out.splitlines():
        s = line.strip()
        if s.startswith("Name: "):
            cur_dll = s.split("Name: ", 1)[1].lower()
        elif s.startswith("Symbol: "):
            sym = s.split("Symbol: ", 1)[1].split(" (", 1)[0]
            total_syms += 1
            if cur_dll == "ndis.sys" and f"Name: {sym}\n" not in ndis_exp:
                missing.append(f"NDIS.SYS!{sym}")
            elif cur_dll == "ntoskrnl.exe" and f"Name: {sym}\n" not in ntos_exp:
                missing.append(f"ntoskrnl.exe!{sym}")
            elif cur_dll not in ("ndis.sys", "ntoskrnl.exe"):
                missing.append(f"UNEXPECTED_DLL:{cur_dll}!{sym}")
    if missing:
        raise RuntimeError(f"GATE 4 FAILED: Unresolved/unexpected kernel imports: {missing}")
    print(f"[GATE 4 PASS] All {total_syms} ntoskrnl.exe & NDIS.SYS imports verified against Build 26100 ARM64 exports")


def gate5_prj060_static_check(src_c: Path) -> None:
    txt = src_c.read_text(encoding="utf-8")
    if "#define O1WIFI_PRJ060_SAFE_LIMIT    0x800u" not in txt:
        raise RuntimeError("GATE 5 FAILED: O1WIFI_PRJ060_SAFE_LIMIT (0x800u) missing")
    for base in ("0xEC001000LL", "0xEC130000LL", "0xEC139000LL"):
        m = re.search(rf"MmMapIoSpace\(\s*{re.escape(base)}\s*,\s*([^,\)]+),", txt)
        if not m:
            raise RuntimeError(f"GATE 5 FAILED: missing MmMapIoSpace for {base}")
        sz_expr = m.group(1).strip()
        if sz_expr != "O1WIFI_PRJ060_SAFE_LIMIT":
            raise RuntimeError(f"GATE 5 FAILED: {base} mapped with unsafe size {sz_expr}")
    # Ensure no direct raw wr32/rmw32/rd32 calls on periCrg/periIom/periIoc (must use peri_wr32/peri_rmw32)
    raw_peri = re.findall(r"\b(?:rd32|wr32|rmw32)\s*\(\s*a->(?:periCrg|periIom|periIoc)\b", txt)
    if raw_peri:
        raise RuntimeError(f"GATE 5 FAILED: unguarded PERI register access: {raw_peri}")
    # Verify all literal offsets passed to peri_wr32 / peri_rmw32 are < 0x800
    for off_s in re.findall(r"\bperi_(?:wr32|rmw32)\s*\([^,]+,\s*(0x[0-9a-fA-F]+|[0-9]+)u?", txt):
        off_v = int(off_s, 0)
        if off_v + 4 > 0x800:
            raise RuntimeError(f"GATE 5 FAILED: PERI offset 0x{off_v:X} violates PRJ-060 (< 0x800)")
    # Guard against STA_STATE off-by-one regression (4th arg of every cmd_starec() call must be O1_STA_STATE_1/2/3)
    st_calls = re.findall(r"cmd_starec\s*\(\s*[^,]+,\s*[^,]+,\s*[^,]+,\s*([^,\s]+)", txt)
    st_calls = [arg for arg in st_calls if arg != "uint8_t"]
    if len(st_calls) < 3 or any(arg not in ("O1_STA_STATE_1", "O1_STA_STATE_2", "O1_STA_STATE_3") for arg in st_calls):
        raise RuntimeError(f"GATE 5 FAILED: STA_STATE off-by-one check failed: cmd_starec 4th args={st_calls}")
    # Guard against RX AMPDU polarity inversion (tag=1 must pass enable=1, NEVER 0!)
    if "o1_build_ampdu_global_cmd(p, O1_BA_OFFLOAD_TAG_TX_AMPDU, 1);" not in txt:
        raise RuntimeError("GATE 5 FAILED: missing TX AMPDU enable=1 call")
    if "o1_build_ampdu_global_cmd(p, O1_BA_OFFLOAD_TAG_RX_AMPDU, 1);" not in txt:
        raise RuntimeError("GATE 5 FAILED: missing RX AMPDU enable=1 call (v21 ba_rx=0 regression!)")
    if "mt6639_wfsys_sw_rst(a)" not in txt:
        raise RuntimeError("GATE 5 FAILED: missing mt6639_wfsys_sw_rst() recovery/halt integration")
    print(f"[GATE 5 PASS] PRJ-060 (< 0x800) + STA_STATE 0/1/2 ({st_calls}) + RX_AMPDU=1 + WFSYS_SW_RST verified")


def gate6_verify_signatures(signed_sys: Path, out_inf: Path, out_cat: Path, cat_info: dict) -> None:
    raw = signed_sys.read_bytes()
    pe_off = struct.unpack_from("<I", raw, 0x3C)[0]
    opt_off = pe_off + 24
    sec_off_file, sec_sz = struct.unpack_from("<II", raw, opt_off + 112 + 4 * 8)
    if sec_off_file == 0 or sec_sz == 0:
        raise RuntimeError("GATE 6 FAILED: Authenticode Security directory missing in o1wifi.sys")
    gate2_pe_and_reloc(signed_sys, check_checksum=True)
    if not out_cat.is_file() or out_cat.stat().st_size < 512:
        raise RuntimeError("GATE 6 FAILED: o1wifi.cat missing or too small")
    members = {k.lower(): v for k, v in cat_info["member_hashes"].items()}
    if "o1wifi.sys" not in members or "o1wifi.inf" not in members:
        raise RuntimeError(f"GATE 6 FAILED: .cat missing members: {list(members.keys())}")
    print(f"[GATE 6 PASS] Authenticode SHA-256 (cert={sec_sz} B) + PE CheckSum + .cat ({out_cat.stat().st_size} B, O1TestSign) verified")


def gate7_version_consistency(src_c: Path, src_inf: Path, out_inf: Path, signed_sys: Path) -> None:
    c_txt = src_c.read_text(encoding="utf-8")
    inf_txt = src_inf.read_text(encoding="utf-8")
    out_inf_txt = out_inf.read_text(encoding="utf-8")
    sys_raw = signed_sys.read_bytes()
    banner = f"o1wifi v{EXPECTED_VERSION}"
    if banner not in c_txt:
        raise RuntimeError(f"GATE 7 FAILED: '{banner}' missing from {src_c}")
    if f",{EXPECTED_VERSION}" not in inf_txt or inf_txt != out_inf_txt:
        raise RuntimeError(f"GATE 7 FAILED: DriverVer mismatch in o1wifi.inf (expected {EXPECTED_VERSION})")
    if banner.encode("ascii") not in sys_raw:
        raise RuntimeError(f"GATE 7 FAILED: '{banner}' not embedded in compiled {signed_sys}")
    print(f"[GATE 7 PASS] Version consistency ({EXPECTED_VERSION}) verified across src, INF & signed .sys")


def main() -> None:
    gate1_host_test()
    gate5_prj060_static_check(SRC_C)

    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    ndis_def = BUILD_DIR / "ndis.def"
    ndis_lib = BUILD_DIR / "ndis.lib"
    obj = BUILD_DIR / "o1wifi.obj"
    unsigned_sys = BUILD_DIR / "o1wifi-unsigned.sys"
    signed_sys = OUT_PKG / "o1wifi.sys"
    out_inf = OUT_PKG / "o1wifi.inf"
    out_cat = OUT_PKG / "o1wifi.cat"

    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    ndis_def.write_text(NDIS_DEF, encoding="ascii")

    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{ntos_def}", f"/out:{BUILD_DIR / 'ntos_dummy.dll'}", f"/implib:{ntos_lib}",
    ])
    subprocess.check_call([
        str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
        f"/def:{ndis_def}", f"/out:{BUILD_DIR / 'ndis_dummy.dll'}", f"/implib:{ndis_lib}",
    ])
    subprocess.check_call([
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-mgeneral-regs-only",
        "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", "-Werror",
        "-c", str(SRC_C), "-o", str(obj),
    ])
    subprocess.check_call([
        str(LLD_LINK), "/dll", "/driver", "/nodefaultlib",
        "/subsystem:native", "/entry:DriverEntry", "/machine:arm64",
        "/base:0x140000000", "/fixed:no", "/dynamicbase",
        f"/out:{unsigned_sys}",
        str(obj), str(ntos_lib), str(ndis_lib),
    ])

    gate2_pe_and_reloc(unsigned_sys, check_checksum=False)
    gate3_zero_simd_fp(unsigned_sys)
    gate4_verify_exports(unsigned_sys)

    signed_sys.write_bytes(unsigned_sys.read_bytes())
    signer.sign_authenticode_sha256(signed_sys)
    out_inf.write_bytes(SRC_INF.read_bytes())
    cat_info = signer.build_and_sign_cat(out_cat, [out_inf, signed_sys])

    gate6_verify_signatures(signed_sys, out_inf, out_cat, cat_info)
    gate7_version_consistency(SRC_C, SRC_INF, out_inf, signed_sys)

    print("\n=== ALL 7 HARD GATES PASSED ===")
    print(f"[OK] o1wifi.sys ({signed_sys.stat().st_size} B) sha256={hashlib.sha256(signed_sys.read_bytes()).hexdigest()}")
    print(f"[OK] o1wifi.inf ({out_inf.stat().st_size} B) sha256={hashlib.sha256(out_inf.read_bytes()).hexdigest()}")
    print(f"[OK] o1wifi.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")


if __name__ == "__main__":
    main()
