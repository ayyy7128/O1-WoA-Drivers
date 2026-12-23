#!/usr/bin/env python3
r"""
jinghu (Xiaomi Pad 7 Ultra / XRING O1) 公共防黑砖护栏模块：
  1. 强绑定 jinghu 序列号（从 device_profile.json 读取，且硬编码禁止误触 dijun <YOUR_DIJUN_SERIAL>）；
  2. 按物理容量动态识别 4 个 UFS LUN（lun0/lun1=4MiB, lun3=320MiB, lun2>400GiB），绝不写死 sda..sdd；
  3. 所有涉及写入的操作前后均强制执行全 4-LUN GPT SHA-256 门禁校验，差 1 字节立即中止。
"""
import hashlib
import json
import shlex
import subprocess
from pathlib import Path

ROOT = Path(r"F:\WOA\jinghu_woa\v2_reboot")
PROFILE_JSON = ROOT / "device_info" / "device_profile.json"
FORBIDDEN_SERIALS = {"<YOUR_DIJUN_SERIAL>"}  # dijun phone - NEVER touch from jinghu scripts


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while chunk := f.read(4 * 1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def load_serial(explicit_serial: str = "") -> str:
    serial = explicit_serial.strip()
    if not serial:
        if not PROFILE_JSON.is_file():
            raise RuntimeError(
                f"Missing {PROFILE_JSON}; run step0_collect_and_backup_jinghu.py first or pass --serial."
            )
        prof = json.loads(PROFILE_JSON.read_text(encoding="utf-8"))
        serial = prof["serial"].strip()
    if not serial or serial in FORBIDDEN_SERIALS:
        raise RuntimeError(f"Refusing to operate on forbidden/empty serial: {serial!r}")
    return serial


def adb_run(serial: str, *args: str, timeout: int = 300) -> bytes:
    if serial in FORBIDDEN_SERIALS:
        raise RuntimeError(f"BLOCKED: forbidden serial {serial}")
    p = subprocess.run(["adb", "-s", serial, *args], capture_output=True, timeout=timeout)
    if p.returncode != 0:
        raise RuntimeError(f"adb -s {serial} {args} failed rc={p.returncode}: {p.stderr.decode('utf-8', 'replace')}")
    return p.stdout


def su_text(serial: str, cmd: str, timeout: int = 300) -> str:
    out = adb_run(serial, "shell", f"su -c {shlex.quote(cmd)}", timeout=timeout)
    return out.decode("utf-8", "replace").replace("\r\n", "\n").strip()


def su_bytes(serial: str, cmd: str, timeout: int = 300) -> bytes:
    return adb_run(serial, "exec-out", f"su -c {shlex.quote(cmd)}", timeout=timeout)


def require_jinghu_online(serial: str, require_slot_a: bool = True) -> dict:
    got_serial = adb_run(serial, "get-serialno", timeout=30).decode("utf-8", "replace").strip()
    assert got_serial == serial, f"Serial mismatch: {got_serial} != {serial}"
    device = adb_run(serial, "shell", "getprop", "ro.product.device", timeout=30).decode("utf-8", "replace").strip()
    slot = adb_run(serial, "shell", "getprop", "ro.boot.slot_suffix", timeout=30).decode("utf-8", "replace").strip()
    locked = adb_run(serial, "shell", "getprop", "ro.boot.flash.locked", timeout=30).decode("utf-8", "replace").strip()
    uid = su_text(serial, "id -u", timeout=30)
    assert device == "jinghu", f"Target device is {device!r}, NOT 'jinghu'! Aborting!"
    if require_slot_a:
        assert slot == "_a", f"Active slot is {slot!r}, expected '_a'! Aborting!"
    assert locked == "0", f"Bootloader locked={locked!r}, expected unlocked ('0')!"
    assert uid == "0", f"Root unavailable (uid={uid!r})!"
    return {"serial": serial, "device": device, "slot": slot, "locked": locked, "uid": uid}


def detect_luns(serial: str) -> dict:
    """Dynamically classify sda..sdd by exact byte size so block-node swaps never corrupt LUNs."""
    sizes: dict[str, int] = {}
    for dev in ("sda", "sdb", "sdc", "sdd"):
        raw = su_text(serial, f"(cat /sys/block/{dev}/size 2>/dev/null) || true", timeout=30)
        if raw.isdigit():
            sizes[dev] = int(raw) * 512
    smalls = sorted([d for d, sz in sizes.items() if sz == 4 * 1024 * 1024])
    lun3s = [d for d, sz in sizes.items() if sz == 320 * 1024 * 1024]
    lun2s = [d for d, sz in sizes.items() if sz > 200 * 1024 * 1024 * 1024]
    assert len(smalls) == 2, f"Expected 2x 4MiB boot LUNs, got {sizes}"
    assert len(lun3s) == 1, f"Expected 1x 320MiB LUN3, got {sizes}"
    assert len(lun2s) == 1, f"Expected 1x >200GiB main LUN2, got {sizes}"
    lun2 = lun2s[0]
    lun3 = lun3s[0]
    ss2 = int(su_text(serial, f"blockdev --getss /dev/block/{lun2}", timeout=30))
    assert ss2 == 4096, f"Expected 4096B logical sector size on {lun2}, got {ss2}"
    return {
        "sizes": sizes,
        "small_luns": smalls,
        "lun2": lun2,
        "lun2_bytes": sizes[lun2],
        "lun2_lbas": sizes[lun2] // 4096,
        "lun3": lun3,
        "lun3_bytes": sizes[lun3],
        "lun3_lbas": sizes[lun3] // 4096,
    }


def verify_all_luns_gpt(serial: str, baseline_path: Path, phase: str) -> dict:
    """Verify ALL 4 LUNs (LUN0/1 full, LUN2 pri+tail, LUN3 pri+tail) against frozen JSON baseline."""
    base = json.loads(baseline_path.read_text(encoding="utf-8"))
    luns = detect_luns(serial)
    su_text(serial, "sync && echo 3 > /proc/sys/vm/drop_caches", timeout=60)

    small_hashes = {}
    for dev in luns["small_luns"]:
        raw = su_bytes(serial, f"dd if=/dev/block/{dev} bs=4096 status=none", timeout=120)
        assert len(raw) == 4 * 1024 * 1024, f"Short read on {dev}: {len(raw)}"
        small_hashes[dev] = sha256_bytes(raw)
    exp_small_set = set(base["small_luns_sha256_set"])
    assert set(small_hashes.values()) == exp_small_set, (
        f"[{phase}] FATAL: 4MiB boot LUN(0/1) hash mismatch! got={small_hashes} expected={exp_small_set}"
    )

    lun2 = luns["lun2"]
    lun3 = luns["lun3"]
    tail2_first = int(base["lun2_tail_first_lba"])
    tail2_count = int(base["lun2_tail_count"])
    tail3_first = int(base["lun3_tail_first_lba"])
    tail3_count = int(base["lun3_tail_count"])

    checks = {
        "lun2_pri_sha256": (f"dd if=/dev/block/{lun2} bs=4096 count=34 status=none", 34 * 4096),
        "lun2_tail_sha256": (f"dd if=/dev/block/{lun2} bs=4096 skip={tail2_first} count={tail2_count} status=none", tail2_count * 4096),
        "lun3_pri_sha256": (f"dd if=/dev/block/{lun3} bs=4096 count=64 status=none", 64 * 4096),
        "lun3_tail_sha256": (f"dd if=/dev/block/{lun3} bs=4096 skip={tail3_first} count={tail3_count} status=none", tail3_count * 4096),
    }
    for key, (cmd, exp_len) in checks.items():
        raw = su_bytes(serial, cmd, timeout=120)
        assert len(raw) == exp_len, f"[{phase}] Short read for {key}: {len(raw)} != {exp_len}"
        got = sha256_bytes(raw)
        exp = base[key]
        assert got == exp, f"[{phase}] FATAL: {key} GPT hash mismatch! got={got} expected={exp}"

    print(f"  [{phase}] ALL 4 LUNs GPT SHA-256 100% VERIFIED! (LUN2={lun2}, LUN3={lun3})")
    return luns
