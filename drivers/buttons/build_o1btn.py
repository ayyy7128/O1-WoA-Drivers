#!/usr/bin/env python3
r"""
Build, Host-Unit-Test (native Windows x64 via DevEco LLVM), Verify (ARM64 PE + .reloc +
0 SIMD/FP + Build 26200 ntoskrnl.exe/HIDCLASS.SYS exports), Sign & Package P3-A o1btn.sys:
  staging\p3_btn\out\jinghu\o1btn\{o1btn.sys, o1btn.inf, o1btn.cat}
  staging\p3_btn\out\dijun\o1btn\{o1btn.sys, o1btn.inf, o1btn.cat}
  staging\p3_btn\out\o1btnctl.exe
"""
import argparse
import hashlib
import re
import subprocess
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR if (SCRIPT_DIR / "o1btn.c").exists() else SCRIPT_DIR.parent
REPO_ROOT = ROOT.parents[1] if (ROOT.parents[1] / "tools").exists() else ROOT.parent
TOOLS_DIR = REPO_ROOT / "tools"
if not (TOOLS_DIR / "o1_cat_signer.py").exists():
    TOOLS_DIR = ROOT.parent / "p3_tools"
sys.path.insert(0, str(TOOLS_DIR))
import o1_cat_signer as signer

SRC_DIR = ROOT if (ROOT / "o1btn.c").exists() else (ROOT / "src")
SRC_C = SRC_DIR / "o1btn.c"
SRC_CTL_C = SRC_DIR / "o1btnctl.c"
SRC_SLIDE_C = SRC_DIR / "o1btnslide.c"
SRC_INF = SRC_DIR / "o1btn.inf"
BUILD_DIR = ROOT / "build"
OUT_DIR = ROOT / "out"
BUILD_DIR.mkdir(parents=True, exist_ok=True)
OUT_DIR.mkdir(parents=True, exist_ok=True)

LLVM_BIN = Path(r"C:\Program Files\Huawei\DevEco Studio\sdk\default\openharmony\native\llvm\bin")
CLANG = LLVM_BIN / "clang.exe"
LLD_LINK = LLVM_BIN / "lld-link.exe"
LLVM_READOBJ = LLVM_BIN / "llvm-readobj.exe"
LLVM_OBJDUMP = LLVM_BIN / "llvm-objdump.exe"

import os
REF_NTOS_EXE = Path(os.environ.get("O1_NTOSKRNL", r"C:\Windows\System32\ntoskrnl.exe"))
CACHED_NTOS_EXPORTS = TOOLS_DIR / "ntoskrnl_26200_exports.txt"

NTOS_DEF = """LIBRARY ntoskrnl.exe
EXPORTS
IoCreateDevice
IoCreateSymbolicLink
IoCreateSynchronizationEvent
IoDeleteDevice
IoDeleteSymbolicLink
IoReleaseCancelSpinLock
IofCallDriver
IofCompleteRequest
KeAcquireSpinLockRaiseToDpc
KeDelayExecutionThread
KeInitializeEvent
KeInitializeSpinLock
KeReleaseSpinLock
KeSetEvent
KeStallExecutionProcessor
KeWaitForSingleObject
MmMapIoSpace
MmUnmapIoSpace
ObDereferenceObject
ObReferenceObjectByHandle
PoCallDriver
PoStartNextPowerIrp
PsCreateSystemThread
PsTerminateSystemThread
RtlInitUnicodeString
ZwClose
ZwCreateFile
ZwOpenKey
ZwQueryValueKey
ZwWriteFile
"""

HIDCLASS_DEF = """LIBRARY HIDCLASS.SYS
EXPORTS
HidRegisterMinidriver
"""

KERNEL32_DEF = """LIBRARY kernel32.dll
EXPORTS
CloseHandle
CreateFileW
CreateMutexW
CreateProcessW
DeviceIoControl
ExitProcess
GetCommandLineW
GetLastError
GetStdHandle
Sleep
WriteFile
"""

HOST_TEST_C = r"""
#define O1BTN_HOST_TEST 1
#define O1BTN_TARGET_JINGHU 1
#include "o1btn.c"

int printf(const char *fmt, ...);
void ExitProcess(unsigned int code);

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        printf("[FAIL] %s (line %d)\n", (msg), __LINE__); \
        g_failures++; \
    } \
} while (0)

typedef struct {
    uint32_t last_cmd;
    uint32_t data0;
    uint32_t poll_step;
    uint32_t bad_off_hits;
    uint8_t  pmic_regs[0x2000];
} MockSpmi;

static uint32_t mock_spmi_rd32(void *c, uint32_t off) {
    MockSpmi *m = (MockSpmi *)c;
    if (!o1btn_spmi_mmio_off_is_safe(off)) {
        m->bad_off_hits++;
        return 0xDEAD0600u;
    }
    if (off == O1BTN_SPMI_CH1_CMD) {
        m->poll_step++;
        if (m->poll_step == 1u) return 0u; /* busy */
        if (m->poll_step == 2u) return O1BTN_SPMI_TRANS_DONE; /* done edge */
        return 0u; /* second read clears DONE -> verified double-read handshake! */
    }
    if (off == O1BTN_SPMI_CH1_DATA0) return m->data0;
    return 0u;
}

static void mock_spmi_wr32(void *c, uint32_t off, uint32_t val) {
    MockSpmi *m = (MockSpmi *)c;
    if (!o1btn_spmi_mmio_off_is_safe(off)) {
        m->bad_off_hits++;
        return;
    }
    if (off == O1BTN_SPMI_CH1_CMD) {
        m->last_cmd = val;
        m->poll_step = 0u;
        uint16_t addr = (uint16_t)((val >> 8) & 0xFFFFu);
        uint8_t bc = (uint8_t)((val & 0x0Fu) + 1u);
        m->data0 = 0u;
        for (uint8_t i = 0; i < bc && i < 4u && (uint32_t)addr + i < sizeof(m->pmic_regs); ++i) {
            m->data0 |= ((uint32_t)m->pmic_regs[addr + i]) << (i * 8u);
        }
    }
}

static void mock_delay(void *c, uint32_t us) { (void)c; (void)us; }

static void test_hid_descriptor(void) {
    const uint8_t *d = g_o1btn_report_desc;
    size_t n = sizeof(g_o1btn_report_desc);
    uint32_t rsize = 0, rcnt = 0, rid = 0;
    uint32_t in_bits_id1 = 0, in_bits_id2 = 0, feat_bits_id3 = 0, in_bits_id4 = 0;
    uint32_t saw_e9 = 0, saw_ea = 0, saw_e2 = 0, saw_81 = 0, saw_82 = 0, saw_83 = 0, saw_kbd = 0;
    int depth = 0;
    size_t i = 0;
    while (i < n) {
        uint8_t b = d[i++];
        uint8_t sz = b & 3u;
        if (sz == 3u) sz = 4u;
        uint8_t type = (b >> 2) & 3u;
        uint8_t tag  = (b >> 4) & 0xFu;
        uint32_t val = 0;
        CHECK(i + sz <= n, "HID descriptor bounds");
        for (uint8_t k = 0; k < sz; ++k) val |= ((uint32_t)d[i + k]) << (8u * k);
        i += sz;
        if (type == 0) {
            if (tag == 0xA) depth++;
            else if (tag == 0xC) { depth--; CHECK(depth >= 0, "HID EndCollection balance"); }
            else if (tag == 0x8) {
                if (rid == 1u) in_bits_id1 += rsize * rcnt;
                else if (rid == 2u) in_bits_id2 += rsize * rcnt;
                else if (rid == 4u) in_bits_id4 += rsize * rcnt;
            } else if (tag == 0xB) {
                if (rid == 3u) feat_bits_id3 += rsize * rcnt;
            }
        } else if (type == 1) {
            if (tag == 7) rsize = val;
            else if (tag == 9) rcnt = val;
            else if (tag == 8) rid = val;
        } else if (type == 2 && tag == 0) {
            if (val == 0xE9u) saw_e9 = 1u;
            if (val == 0xEAu) saw_ea = 1u;
            if (val == 0xE2u) saw_e2 = 1u;
            if (val == 0x81u) saw_81 = 1u;
            if (val == 0x82u) saw_82 = 1u;
            if (val == 0x83u) saw_83 = 1u;
            if (val == 0x06u) saw_kbd = 1u;
        }
    }
    CHECK(depth == 0, "HID descriptor collection depth == 0");
    CHECK(in_bits_id1 == 8u, "Consumer Report ID 1 == 8 bits (2B total)");
    CHECK(in_bits_id2 == 8u, "System Control Report ID 2 == 8 bits (2B total)");
    CHECK(feat_bits_id3 == 56u, "Feature Report ID 3 == 56 bits (8B total)");
    CHECK(in_bits_id4 == 64u, "Keyboard Report ID 4 == 64 bits (9B total)");
    CHECK(saw_e9 && saw_ea && saw_e2 && saw_81 && saw_82 && saw_83 && saw_kbd,
          "All required HID usages 0xE9/0xEA/0xE2/0x81/0x82/0x83/Keyboard present");
    printf("[PASS] HID Report Descriptor (%u bytes): ID1=%ub ID2=%ub ID3=%ub ID4=%ub Usages=E9/EA/E2/81/82/83+Kbd\n",
           (unsigned)n, in_bits_id1, in_bits_id2, feat_bits_id3, in_bits_id4);
}

static void test_spmi_security_and_read(void) {
    /* PRJ-060 & SPMI channel / secure-addr fence checks */
    CHECK(o1btn_spmi_mmio_off_is_safe(0x0180u) == 0, "SPMI Ch0 DATA0 blocked");
    CHECK(o1btn_spmi_mmio_off_is_safe(0x0190u) == 0, "SPMI Ch0 CMD blocked");
    CHECK(o1btn_spmi_mmio_off_is_safe(0x0800u) == 0, "Offset >= 0x800 blocked");
    CHECK(o1btn_spmi_mmio_off_is_safe(O1BTN_SPMI_CH1_DATA0) == 1, "SPMI Ch1 DATA0 allowed");
    CHECK(o1btn_spmi_mmio_off_is_safe(O1BTN_SPMI_CH1_CMD) == 1, "SPMI Ch1 CMD allowed");

    CHECK(o1btn_spmi_pmic_addr_is_ns_safe(0x0E04u, 1u) == 1, "0x0E04 non-secure allowed");
    CHECK(o1btn_spmi_pmic_addr_is_ns_safe(0x2000u, 1u) == 0, "0x2000 secure blocked");
    CHECK(o1btn_spmi_pmic_addr_is_ns_safe(0x1FFCu, 8u) == 0, "0x1FFC+8 crossing 0x2000 blocked");

    static MockSpmi m;
    o1btn_memzero(&m, sizeof(m));
    m.pmic_regs[0x0E04] = 0x39u; /* idle: bits 3,4,5 HIGH (no key pressed) */
    uint8_t val = 0u;
    CHECK(o1btn_spmi_ch1_read(mock_spmi_rd32, mock_spmi_wr32, mock_delay, &m, 0x0Fu, 0x2000u, &val, 1u) == O1BTN_SPMI_ERR_SEC_FENCE,
          "Secure PMIC read blocked");
    CHECK(o1btn_spmi_ch1_read(mock_spmi_rd32, mock_spmi_wr32, mock_delay, &m, 0x0Fu, 0x0E04u, &val, 1u) == O1BTN_SPMI_OK,
          "NS SPMI Ch1 read succeeds");
    CHECK(val == 0x39u && m.bad_off_hits == 0u, "Read exact 0x39 with 0 unsafe MMIO hits");
    printf("[PASS] SPMI Ch1 double-read handshake & PRJ-060/NS security fence verified\n");
}

static void test_debounce_hid_and_power_safety(void) {
    O1BTN_LOGIC lg;
    o1btn_logic_init(&lg);
    O1BTN_HID_REPORT reps[O1BTN_MAX_EVENTS_PER_TICK];
    uint8_t raw = 0, chg = 0;

    /* 1. Boot-held VolUp (bit4=0 -> 0x29) must be ignored until released! */
    CHECK(o1btn_logic_step(&lg, 0x29u, 20u, reps, &raw, &chg) == 0u, "Boot seed emits 0");
    CHECK(o1btn_logic_step(&lg, 0x29u, 20u, reps, &raw, &chg) == 0u, "Boot-held VolUp suppressed (tick1)");
    CHECK(o1btn_logic_step(&lg, 0x29u, 20u, reps, &raw, &chg) == 0u, "Boot-held VolUp suppressed (tick2)");
    /* Release -> clears boot_ignore_mask */
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 0u, "Boot-held release quiet");

    /* 2. SPMI bus glitches (0x00 and 0xFF) rejected cleanly */
    CHECK(o1btn_logic_step(&lg, 0x00u, 20u, reps, &raw, &chg) == 0u, "Glitch 0x00 rejected");
    CHECK(o1btn_logic_step(&lg, 0xFFu, 20u, reps, &raw, &chg) == 0u, "Glitch 0xFF rejected");
    CHECK(lg.glitch_reject_cnt == 2u, "glitch_reject_cnt == 2");

    /* 3. 1-sample VolUp bounce (20ms) suppressed */
    CHECK(o1btn_logic_step(&lg, 0x29u, 20u, reps, &raw, &chg) == 0u, "1-sample bounce ignored");
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 0u, "Back to idle quiet");
    CHECK(lg.vol_up_press_cnt == 0u, "No phantom VolUp count");

    /* 4. Real VolUp press (2 consecutive samples = 40ms) -> [0x01, 0x01], release -> [0x01, 0x00] */
    CHECK(o1btn_logic_step(&lg, 0x29u, 20u, reps, &raw, &chg) == 0u, "VolUp sample 1 pending");
    CHECK(o1btn_logic_step(&lg, 0x29u, 20u, reps, &raw, &chg) == 1u, "VolUp sample 2 commits");
    CHECK(reps[0].bytes[0] == 0x01u && reps[0].bytes[1] == 0x01u, "HID Consumer VolUp [01,01]");
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 0u, "Release sample 1 pending");
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 1u, "Release sample 2 commits");
    CHECK(reps[0].bytes[0] == 0x01u && reps[0].bytes[1] == 0x00u, "HID Consumer release [01,00]");

    /* 5. Real VolDown press (bit3=0 -> 0x31) -> [0x01, 0x02] */
    CHECK(o1btn_logic_step(&lg, 0x31u, 20u, reps, &raw, &chg) == 0u, "VolDn sample 1");
    CHECK(o1btn_logic_step(&lg, 0x31u, 20u, reps, &raw, &chg) == 1u, "VolDn sample 2");
    CHECK(reps[0].bytes[0] == 0x01u && reps[0].bytes[1] == 0x02u, "HID Consumer VolDn [01,02]");
    (void)o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg);
    (void)o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg);

    /* 6. VolUp + VolDown simultaneous chord (0x21) -> Mute [0x01, 0x04] + [0x01, 0x00] */
    CHECK(o1btn_logic_step(&lg, 0x21u, 20u, reps, &raw, &chg) == 0u, "Chord sample 1");
    CHECK(o1btn_logic_step(&lg, 0x21u, 20u, reps, &raw, &chg) == 2u, "Chord emits Mute press+rel");
    CHECK(reps[0].bytes[0] == 0x01u && reps[0].bytes[1] == 0x04u, "Mute press [01,04]");
    CHECK(reps[1].bytes[0] == 0x01u && reps[1].bytes[1] == 0x00u, "Mute release [01,00]");
    (void)o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg);
    (void)o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg);

    /* 7. Power Key in default SMART_LOCK_SHUTDOWN (0) mode (bit5=0 -> 0x19):
     *    Short press (< 1200ms) -> NO 0x81 shutdown; release emits Win+L (ID 4, mod=0x08, key=0x0F),
     *    auto-released cleanly 2 ticks (40ms) later! */
    CHECK(o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg) == 0u, "Short pwr sample 1 pending");
    CHECK(o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg) == 0u, "Short pwr press does NOT emit 0x81!");
    for (int t = 0; t < 8; ++t) CHECK(o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg) == 0u, "Short pwr hold quiet");
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 0u, "Short pwr rel sample 1 pending");
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 1u, "Short pwr rel emits Win+L press");
    CHECK(reps[0].len == 9u && reps[0].bytes[0] == 0x04u && reps[0].bytes[1] == 0x08u && reps[0].bytes[3] == 0x0Fu,
          "Short press emitted Keyboard Win+L [04,08,00,0F,...]");
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 0u, "Win+L held tick 1 (20ms)");
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 1u, "Win+L auto-released tick 2 (40ms)");
    CHECK(reps[0].len == 9u && reps[0].bytes[0] == 0x04u && reps[0].bytes[1] == 0x00u && reps[0].bytes[3] == 0x00u,
          "Keyboard Win+L cleanly released [04,00,00,00,...]");
    CHECK(lg.pwr_short_cnt == 1u && lg.pwr_long_cnt == 0u, "pwr_short_cnt==1, pwr_long_cnt==0");

    /* 8. Long press (>= 1200ms) in SMART_LOCK_SLIDE -> increments slide_event_seq ONCE
     *    and NEVER emits direct 0x81 shutdown (wakes SlideToShutDown.exe helper cleanly)! */
    CHECK(o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg) == 0u, "Long pwr sample 1");
    CHECK(o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg) == 0u, "Long pwr sample 2 quiet until 1200ms");
    uint32_t unexpected_hid = 0u;
    for (int t = 0; t < 420; ++t) {
        uint32_t n = o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg);
        if (n > 0u) unexpected_hid++;
    }
    CHECK(unexpected_hid == 0u && lg.slide_event_seq == 1u && lg.pwr_long_cnt == 1u && lg.pwr_stuck_suppressed_cnt == 1u,
          "Long press signaled SlideToShutDown seq==1 with ZERO direct 0x81 shutdown reports!");
    (void)o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg);
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 0u, "Post-long physical release does not fire short Win+L");

    /* 9. Optional SAFE_SLEEP (1) mode: short press -> Sleep [02,02]+[02,00], long press -> 0 shutdown */
    lg.pwr_mode = O1BTN_PWR_MODE_SAFE_SLEEP;
    (void)o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg);
    (void)o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg);
    for (int t = 0; t < 8; ++t) CHECK(o1btn_logic_step(&lg, 0x19u, 20u, reps, &raw, &chg) == 0u, "SAFE_SLEEP hold quiet");
    (void)o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg);
    CHECK(o1btn_logic_step(&lg, 0x39u, 20u, reps, &raw, &chg) == 2u, "SAFE_SLEEP short release emits Sleep pulse");
    CHECK(reps[0].bytes[0] == 0x02u && reps[0].bytes[1] == 0x02u && reps[1].bytes[1] == 0x00u, "System Sleep [02,02]+[02,00]");

    /* 10. Synthetic injection power-down safety gate */
    O1BTN_INJECT_REQ ireq = { O1BTN_INJECT_SYS_POWER_DOWN, 50u, 0u };
    O1BTN_HID_REPORT pr, rr;
    CHECK(o1btn_build_inject_reports(O1BTN_PWR_MODE_SAFE_SLEEP, &ireq, &pr, &rr) == -2, "Inject PowerDown blocked in SAFE_SLEEP");
    CHECK(o1btn_build_inject_reports(O1BTN_PWR_MODE_NATIVE_POWER_BTN, &ireq, &pr, &rr) == -2, "Inject PowerDown blocked without magic");
    ireq.safety_magic = O1BTN_POWER_DOWN_MAGIC;
    CHECK(o1btn_build_inject_reports(O1BTN_PWR_MODE_NATIVE_POWER_BTN, &ireq, &pr, &rr) == 0, "Inject PowerDown allowed with mode+magic");
    ireq.key_id = O1BTN_INJECT_VOL_UP;
    CHECK(o1btn_build_inject_reports(O1BTN_PWR_MODE_NATIVE_POWER_BTN, &ireq, &pr, &rr) == 0 && pr.bytes[0] == 1u && pr.bytes[1] == 1u,
          "Inject VolUp produces [01,01]");

    printf("[PASS] Debouncer, boot-held suppression, Vol+/Vol-/Mute chord & native Power Button (0x81) verified\n");
}

void mainCRTStartup(void) {
    test_hid_descriptor();
    test_spmi_security_and_read();
    test_debounce_hid_and_power_safety();
    if (g_failures != 0) {
        printf("[FAIL] Total failures: %d\n", g_failures);
        ExitProcess(1);
    }
    printf("[ALL PASS] o1btn host unit tests 100%% passed!\n");
    ExitProcess(0);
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


def load_ntos_exports() -> set[str]:
    if REF_NTOS_EXE.exists():
        try:
            out = subprocess.check_output(
                [str(LLVM_READOBJ), "--coff-exports", str(REF_NTOS_EXE)],
                stderr=subprocess.DEVNULL, text=True,
            )
            exps = set()
            for line in out.splitlines():
                s = line.strip()
                if s.startswith("Name:"):
                    exps.add(s.split(":", 1)[1].strip())
            if exps:
                return exps
        except Exception:
            pass
    if CACHED_NTOS_EXPORTS.exists():
        return {l.strip() for l in CACHED_NTOS_EXPORTS.read_text(encoding="utf-8").splitlines() if l.strip()}
    raise RuntimeError("Missing both Build 26200 ntoskrnl.exe and cached export list!")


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
            sym = s.split(":", 1)[1].strip().split()[0]
            imps[cur].add(sym)
    return imps


def verify_pe_and_zero_simd(sys_path: Path, ntos_exps: set[str]) -> None:
    hdr = run([str(LLVM_READOBJ), "--file-headers", str(sys_path)]).stdout
    if "IMAGE_FILE_MACHINE_ARM64" not in hdr:
        raise RuntimeError(f"{sys_path.name}: not ARM64 PE")
    m = re.search(r"BaseRelocationTableSize:\s*(0x[0-9A-Fa-f]+|\d+)", hdr)
    reloc_sz = int(m.group(1), 0) if m else 0
    if reloc_sz <= 0:
        raise RuntimeError(f"{sys_path.name}: BaseRelocationTableSize == 0 (missing /dll .reloc!)")

    imps = read_imports(sys_path)
    allowed_dlls = {"ntoskrnl.exe", "hidclass.sys"}
    if not set(imps.keys()).issubset(allowed_dlls):
        raise RuntimeError(f"{sys_path.name}: unexpected import DLLs {imps.keys()}")
    missing = imps.get("ntoskrnl.exe", set()) - ntos_exps
    if missing:
        raise RuntimeError(f"{sys_path.name}: unresolved ntoskrnl.exe exports: {sorted(missing)}")
    if imps.get("hidclass.sys", set()) != {"HidRegisterMinidriver"}:
        raise RuntimeError(f"{sys_path.name}: unexpected HIDCLASS.SYS imports: {imps.get('hidclass.sys')}")

    dis = run([str(LLVM_OBJDUMP), "-d", str(sys_path)]).stdout
    simd_re = re.compile(r"\b([vqsdh]\d+|fmov|fadd|fsub|fmul|fdiv|movi|ld1|st1|cnt|uzp|zip|dup|tbl)\b")
    bad = []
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
        raise RuntimeError(f"{sys_path.name}: found {len(bad)} SIMD/FP instructions: {bad[:5]}")

    print(f"[PASS] {sys_path.name}: ARM64 PE, .reloc={reloc_sz}B, 0 SIMD/FP, "
          f"{len(imps['ntoskrnl.exe'])} ntoskrnl + 1 HIDCLASS imports verified")


def run_host_tests() -> None:
    ht_dir = BUILD_DIR / "host_test"
    ht_dir.mkdir(parents=True, exist_ok=True)
    test_c = ht_dir / "test_o1btn.c"
    test_c.write_text(HOST_TEST_C, encoding="utf-8")

    (ht_dir / "msvcrt.def").write_text("LIBRARY msvcrt.dll\nEXPORTS\nprintf\n", encoding="ascii")
    (ht_dir / "k32.def").write_text("LIBRARY kernel32.dll\nEXPORTS\nExitProcess\n", encoding="ascii")
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:x64", f"/def:{ht_dir/'msvcrt.def'}",
         f"/out:{ht_dir/'m.dll'}", f"/implib:{ht_dir/'msvcrt.lib'}"])
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:x64", f"/def:{ht_dir/'k32.def'}",
         f"/out:{ht_dir/'k.dll'}", f"/implib:{ht_dir/'k32.lib'}"])
    run([str(CLANG), "--target=x86_64-pc-windows-msvc", "-O2", "-ffreestanding",
         "-fno-stack-protector", "-fno-stack-check", "-mno-stack-arg-probe",
         "-Wall", "-Wextra", "-Werror",
         f"-I{SRC_DIR}", "-c", str(test_c), "-o", str(ht_dir / "test_o1btn.obj")])
    test_exe = ht_dir / "test_o1btn.exe"
    run([str(LLD_LINK), "/nodefaultlib", "/subsystem:console", "/entry:mainCRTStartup", "/machine:x64",
         str(ht_dir / "test_o1btn.obj"), str(ht_dir / "msvcrt.lib"), str(ht_dir / "k32.lib"),
         f"/out:{test_exe}"])
    out = run([str(test_exe)]).stdout.strip()
    print(out)


def build_target(target: str, ntos_lib: Path, hid_lib: Path, ntos_exps: set[str], skip_sign: bool) -> None:
    macro = "-DO1BTN_TARGET_JINGHU=1" if target == "jinghu" else "-DO1BTN_TARGET_DIJUN=1"
    obj = BUILD_DIR / f"o1btn_{target}.obj"
    raw_sys = BUILD_DIR / f"o1btn_{target}_unsigned.sys"
    pkg_dir = OUT_DIR / target / "o1btn"
    pkg_dir.mkdir(parents=True, exist_ok=True)

    run([
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-mgeneral-regs-only", "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", "-Werror", macro, f"-I{SRC_DIR}",
        "-c", str(SRC_C), "-o", str(obj),
    ])
    run([
        str(LLD_LINK), "/dll", "/driver", "/nodefaultlib",
        "/subsystem:native", "/entry:DriverEntry", "/machine:arm64", "/base:0x140000000",
        str(obj), str(ntos_lib), str(hid_lib), f"/out:{raw_sys}",
    ])
    verify_pe_and_zero_simd(raw_sys, ntos_exps)

    out_sys = pkg_dir / "o1btn.sys"
    out_inf = pkg_dir / "o1btn.inf"
    out_cat = pkg_dir / "o1btn.cat"
    out_sys.write_bytes(raw_sys.read_bytes())

    inf_txt = SRC_INF.read_text(encoding="utf-8")
    if target == "jinghu":
        inf_txt = inf_txt.replace("XRING O1 Physical Buttons (Volume +/- & Power)",
                                  "Xiaomi Pad 7 Ultra Physical Buttons (Volume +/- & Power)")
    else:
        inf_txt = inf_txt.replace("XRING O1 Physical Buttons (Volume +/- & Power)",
                                  "Xiaomi 15S Pro Physical Buttons (Volume +/- & Power)")
    out_inf.write_bytes(inf_txt.replace("\r\n", "\n").replace("\n", "\r\n").encode("utf-8"))

    if not skip_sign:
        signer.sign_authenticode_sha256(out_sys)
        cat_info = signer.build_and_sign_cat(out_cat, [out_inf, out_sys])
        print(f"[OK] {target}/o1btn.sys ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")
        print(f"[OK] {target}/o1btn.cat ({cat_info['size']} B) sha256={cat_info['sha256']} members={list(cat_info['member_hashes'].keys())}")
    else:
        print(f"[OK-UNSIGNED] {target}/o1btn.sys ({out_sys.stat().st_size} B) sha256={hashlib.sha256(out_sys.read_bytes()).hexdigest()}")


def build_ctl() -> None:
    k32_def = BUILD_DIR / "kernel32.def"
    k32_lib = BUILD_DIR / "kernel32.lib"
    k32_def.write_text(KERNEL32_DEF, encoding="ascii")
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
         f"/def:{k32_def}", f"/out:{BUILD_DIR/'k32_dummy.dll'}", f"/implib:{k32_lib}"])
    obj = BUILD_DIR / "o1btnctl.obj"
    out_exe = OUT_DIR / "o1btnctl.exe"
    run([
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", "-Werror", f"-I{SRC_DIR}",
        "-c", str(SRC_CTL_C), "-o", str(obj),
    ])
    run([
        str(LLD_LINK), "/nodefaultlib", "/subsystem:console",
        "/entry:o1btnctl_entry", "/machine:arm64",
        str(obj), str(k32_lib), f"/out:{out_exe}",
    ])
    hdr = run([str(LLVM_READOBJ), "--file-headers", str(out_exe)]).stdout
    if "IMAGE_FILE_MACHINE_ARM64" not in hdr:
        raise RuntimeError("o1btnctl.exe is not ARM64 PE")
    imps = read_imports(out_exe)
    if set(imps.keys()) != {"kernel32.dll"}:
        raise RuntimeError(f"Unexpected o1btnctl.exe imports: {imps}")
    print(f"[OK] o1btnctl.exe ({out_exe.stat().st_size} B) imports={sorted(imps['kernel32.dll'])} sha256={hashlib.sha256(out_exe.read_bytes()).hexdigest()}")

    # Also build zero-CPU invisible SlideToShutDown helper (GUI subsystem, zero console window)
    slide_obj = BUILD_DIR / "o1btnslide.obj"
    slide_exe = OUT_DIR / "o1btnslide.exe"
    run([
        str(CLANG), "--target=aarch64-pc-windows-msvc", "-O2", "-ffreestanding",
        "-fno-stack-protector", "-fno-stack-check", "-fno-builtin",
        "-Wall", "-Wextra", "-Werror", f"-I{SRC_DIR}",
        "-c", str(SRC_SLIDE_C), "-o", str(slide_obj),
    ])
    run([
        str(LLD_LINK), "/nodefaultlib", "/subsystem:windows",
        "/entry:o1btnslide_entry", "/machine:arm64",
        str(slide_obj), str(k32_lib), f"/out:{slide_exe}",
    ])
    shdr = run([str(LLVM_READOBJ), "--file-headers", str(slide_exe)]).stdout
    if "IMAGE_FILE_MACHINE_ARM64" not in shdr or "IMAGE_SUBSYSTEM_WINDOWS_GUI" not in shdr:
        raise RuntimeError("o1btnslide.exe is not ARM64 WINDOWS_GUI PE")
    simps = read_imports(slide_exe)
    if set(simps.keys()) != {"kernel32.dll"}:
        raise RuntimeError(f"Unexpected o1btnslide.exe imports: {simps}")
    print(f"[OK] o1btnslide.exe ({slide_exe.stat().st_size} B) GUI imports={sorted(simps['kernel32.dll'])} sha256={hashlib.sha256(slide_exe.read_bytes()).hexdigest()}")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--skip-sign", action="store_true", help="Skip Authenticode & .cat signing")
    args = ap.parse_args()

    run_host_tests()
    ntos_exps = load_ntos_exports()

    ntos_def = BUILD_DIR / "ntoskrnl.def"
    ntos_lib = BUILD_DIR / "ntoskrnl.lib"
    hid_def = BUILD_DIR / "hidclass.def"
    hid_lib = BUILD_DIR / "hidclass.lib"
    ntos_def.write_text(NTOS_DEF, encoding="ascii")
    hid_def.write_text(HIDCLASS_DEF, encoding="ascii")
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
         f"/def:{ntos_def}", f"/out:{BUILD_DIR/'ntos_dummy.dll'}", f"/implib:{ntos_lib}"])
    run([str(LLD_LINK), "/dll", "/noentry", "/machine:arm64",
         f"/def:{hid_def}", f"/out:{BUILD_DIR/'hid_dummy.dll'}", f"/implib:{hid_lib}"])

    build_target("jinghu", ntos_lib, hid_lib, ntos_exps, args.skip_sign)
    build_target("dijun", ntos_lib, hid_lib, ntos_exps, args.skip_sign)
    build_ctl()


if __name__ == "__main__":
    main()
