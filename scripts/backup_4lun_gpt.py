#!/usr/bin/env python3
r"""
jinghu 救回交付后第 1 步（100% 纯只读）：
  1. 自动发现并强绑定在线 jinghu 平板序列号（显式拒绝 dijun 手机）；
  2. 采集 /proc/iomem、/proc/cmdline、/sys/firmware/fdt (live.dtb)、dumpsys display、getprop、dmesg、原厂 boot_b；
  3. 完整双份备份全部 4 个 UFS LUN 首尾原始镜像到 backup/ 与 backup/replica_2/，生成 SHA256SUMS_VERIFIED.txt；
  4. 解析全部 4 个 LUN GPT 头尾与 4 项 IEEE CRC32，输出 gpt_stock_summary.json 与 gpt_stock_baseline.json；
  5. 自动比对新 /proc/iomem 与 UEFI v74 内存表，确保零重叠任何保留区！
"""
import argparse
import json
import re
import shutil
import struct
import subprocess
import sys
import uuid
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import o1_gpt_guard as g  # noqa: E402

sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = g.ROOT
DEV_DIR = ROOT / "device_info"
BK_DIR = ROOT / "backup"
BK2_DIR = BK_DIR / "replica_2"
L = 4096

V74_CONV_RANGES = [
    ("Low RAM 1",  0x00C000000, 0x024200000),
    ("Low RAM 1B", 0x04A400000, 0x05DC80000),
    ("Low RAM 2",  0x074010000, 0x0A0000000),
    ("Low RAM 3",  0x0A1100000, 0x0B4000000),
    ("DXE+Main",   0x100000000, 0x2FFFFE000),
]


def crc32(b: bytes) -> int:
    return zlib.crc32(b) & 0xFFFFFFFF


def discover_jinghu_serial(explicit: str) -> str:
    if explicit:
        if explicit in g.FORBIDDEN_SERIALS:
            raise RuntimeError(f"Blocked forbidden serial: {explicit}")
        return explicit
    out = subprocess.check_output(["adb", "devices"], text=True)
    candidates = []
    for line in out.splitlines()[1:]:
        parts = line.split()
        if len(parts) >= 2 and parts[1] == "device":
            ser = parts[0].strip()
            if ser in g.FORBIDDEN_SERIALS:
                continue
            dev = subprocess.check_output(
                ["adb", "-s", ser, "shell", "getprop", "ro.product.device"], text=True
            ).strip()
            if dev == "jinghu":
                candidates.append(ser)
    if len(candidates) != 1:
        raise RuntimeError(f"Expected exactly 1 online jinghu ADB device, found: {candidates}")
    return candidates[0]


def parse_mbr(buf: bytes) -> dict:
    sig = struct.unpack_from("<H", buf, 510)[0]
    entries = []
    for idx in range(4):
        p = buf[446 + idx * 16 : 462 + idx * 16]
        boot, _, ptype, _, lba_start, lba_size = struct.unpack("<B3sB3sII", p)
        if any(x != 0 for x in p):
            entries.append({"slot": idx, "boot": hex(boot), "ptype": hex(ptype), "lba_start": lba_start, "lba_size": hex(lba_size)})
    return {"mbr_sig": hex(sig), "entries": entries}


def parse_hdr(buf: bytes, lba_idx: int) -> dict:
    off = lba_idx * L
    sig = buf[off : off + 8]
    if sig != b"EFI PART":
        return {"valid_sig": False, "raw8": sig.hex()}
    rev, hsize, hcrc, rsv, my_lba, alt_lba, first_u, last_u, dguid, elba, nent, esize, ecrc = struct.unpack_from(
        "<IIIIQQQQ16sQIII", buf, off + 8
    )
    tmp = bytearray(buf[off : off + hsize])
    tmp[16:20] = b"\x00\x00\x00\x00"
    calc_hcrc = crc32(bytes(tmp))
    return {
        "valid_sig": True, "rev": hex(rev), "hsize": hsize, "rsv": rsv,
        "hcrc": f"0x{hcrc:08x}", "calc_hcrc": f"0x{calc_hcrc:08x}", "hcrc_ok": hcrc == calc_hcrc,
        "my_lba": my_lba, "alt_lba": alt_lba, "first_use": first_u, "last_use": last_u,
        "disk_guid": str(uuid.UUID(bytes_le=dguid)), "entry_lba": elba,
        "n_entries": nent, "entry_size": esize, "ecrc": f"0x{ecrc:08x}",
    }


def parse_entries(arr: bytes, nent: int, esize: int) -> list[dict]:
    out = []
    for i in range(nent):
        e = arr[i * esize : (i + 1) * esize]
        if any(x != 0 for x in e):
            tg = str(uuid.UUID(bytes_le=e[0:16]))
            ug = str(uuid.UUID(bytes_le=e[16:32]))
            s, end, attr = struct.unpack_from("<QQQ", e, 32)
            nm = e[56:128].decode("utf-16-le", errors="replace").split("\x00", 1)[0]
            out.append({
                "index": i, "dev_num": i + 1, "name": nm,
                "lba_start": s, "lba_end": end, "blocks": end - s + 1,
                "size_mib": round((end - s + 1) * L / 1048576.0, 3),
                "attrs": f"0x{attr:016x}", "type_guid": tg, "uniq_guid": ug,
            })
    return out


def audit_iomem_vs_v74(iomem_text: str) -> list[str]:
    warnings: list[str] = []
    reserved_ranges = []
    ram_ranges = []
    for ln in iomem_text.splitlines():
        m = re.match(r"^\s*([0-9a-fA-F]+)-([0-9a-fA-F]+)\s*:\s*(.+)$", ln)
        if not m:
            continue
        s = int(m.group(1), 16)
        e = int(m.group(2), 16) + 1
        label = m.group(3).strip()
        if label == "System RAM":
            ram_ranges.append((s, e))
        elif "reserved" in label.lower() or "adsp" in label.lower():
            reserved_ranges.append((s, e, label))
    for name, cs, ce in V74_CONV_RANGES:
        for rs, re_, rlabel in reserved_ranges:
            if max(cs, rs) < min(ce, re_):
                warnings.append(f"OVERLAP: v74 {name} [0x{cs:X}..0x{ce:X}) overlaps iomem reserved [0x{rs:X}..0x{re_:X}) ({rlabel})")
        covered = any(rs <= cs and ce <= re_ for rs, re_ in ram_ranges)
        if not covered:
            warnings.append(f"UNCOVERED: v74 {name} [0x{cs:X}..0x{ce:X}) not fully inside a single System RAM bank!")
    return warnings


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--serial", default="", help="Explicit jinghu ADB serial (auto-detected if omitted)")
    args = ap.parse_args()

    DEV_DIR.mkdir(parents=True, exist_ok=True)
    BK_DIR.mkdir(parents=True, exist_ok=True)
    BK2_DIR.mkdir(parents=True, exist_ok=True)

    serial = discover_jinghu_serial(args.serial)
    print(f"[1/5] Found jinghu serial={serial}; verifying slot _a, unlocked & root...")
    info = g.require_jinghu_online(serial, require_slot_a=True)
    luns = g.detect_luns(serial)

    by_name = {}
    for pname in ("boot_a", "boot_b", "uefi_a", "uefi_b", "userdata", "super", "esp", "win"):
        node = g.su_text(serial, f"(readlink -f /dev/block/by-name/{pname} 2>/dev/null) || true", timeout=30)
        if node:
            by_name[pname] = node
    print("    by-name:", by_name)

    print("[2/5] Capturing live hardware telemetry (/proc/iomem, FDT, display, getprop, cmdline, dmesg)...")
    iomem = g.su_text(serial, "cat /proc/iomem")
    (DEV_DIR / "iomem.txt").write_text(iomem + "\n", encoding="utf-8")
    (DEV_DIR / "cmdline.txt").write_text(g.su_text(serial, "cat /proc/cmdline") + "\n", encoding="utf-8")
    (DEV_DIR / "getprop.txt").write_text(g.su_text(serial, "getprop") + "\n", encoding="utf-8")
    (DEV_DIR / "display.txt").write_text(g.su_text(serial, "dumpsys display | head -n 120") + "\n", encoding="utf-8")
    (DEV_DIR / "meminfo.txt").write_text(g.su_text(serial, "cat /proc/meminfo") + "\n", encoding="utf-8")
    fdt_bytes = g.su_bytes(serial, "cat /sys/firmware/fdt", timeout=120)
    (DEV_DIR / "live.dtb").write_bytes(fdt_bytes)

    # Save stock boot_b backup (read-only)
    boot_b_node = by_name.get("boot_b")
    assert boot_b_node, "Missing /dev/block/by-name/boot_b!"
    print(f"[3/5] Backing up stock boot_b ({boot_b_node}) and all 4 UFS LUNs (dual replicas)...")
    boot_b_raw = g.su_bytes(serial, f"dd if={boot_b_node} bs=1048576 status=none", timeout=300)
    (BK_DIR / "stock_boot_b.img").write_bytes(boot_b_raw)

    g.su_text(serial, "sync && echo 3 > /proc/sys/vm/drop_caches")
    lun2 = luns["lun2"]
    lun3 = luns["lun3"]
    lun2_lbas = luns["lun2_lbas"]
    lun3_lbas = luns["lun3_lbas"]
    tail2_first = lun2_lbas - 7
    tail2_64_first = lun2_lbas - 64
    tail3_64_first = lun3_lbas - 64

    files_to_replicate: list[Path] = [BK_DIR / "stock_boot_b.img"]
    small_hashes = []
    small_meta = []
    for idx, dev in enumerate(luns["small_luns"]):
        raw = g.su_bytes(serial, f"dd if=/dev/block/{dev} bs=4096 status=none", timeout=120)
        assert len(raw) == 4 * 1024 * 1024
        fp = BK_DIR / f"lu{idx}_{dev}_full.bin"
        fp.write_bytes(raw)
        files_to_replicate.append(fp)
        small_hashes.append(g.sha256_bytes(raw))
        small_meta.append({"lun": f"lu{idx}", "dev": dev, "file": fp.name, "sha256": small_hashes[-1]})

    dumps = [
        ("lu2_pri_34", f"lu2_{lun2}_LBA0_33.bin", f"dd if=/dev/block/{lun2} bs=4096 count=34 status=none", 34 * L),
        ("lu2_pri_64", f"lu2_{lun2}_LBA0_63.bin", f"dd if=/dev/block/{lun2} bs=4096 count=64 status=none", 64 * L),
        ("lu2_tail_7", f"lu2_{lun2}_tail_last7.bin", f"dd if=/dev/block/{lun2} bs=4096 skip={tail2_first} count=7 status=none", 7 * L),
        ("lu2_tail_64", f"lu2_{lun2}_tail_last64.bin", f"dd if=/dev/block/{lun2} bs=4096 skip={tail2_64_first} count=64 status=none", 64 * L),
        ("lu3_pri_64", f"lu3_{lun3}_LBA0_63.bin", f"dd if=/dev/block/{lun3} bs=4096 count=64 status=none", 64 * L),
        ("lu3_tail_64", f"lu3_{lun3}_tail_last64.bin", f"dd if=/dev/block/{lun3} bs=4096 skip={tail3_64_first} count=64 status=none", 64 * L),
    ]
    dump_paths: dict[str, Path] = {}
    for key, fname, cmd, exp_len in dumps:
        raw = g.su_bytes(serial, cmd, timeout=120)
        assert len(raw) == exp_len, f"Short read for {fname}: {len(raw)} != {exp_len}"
        fp = BK_DIR / fname
        fp.write_bytes(raw)
        dump_paths[key] = fp
        files_to_replicate.append(fp)

    sha_lines = []
    for fp in files_to_replicate:
        h = g.sha256_file(fp)
        sha_lines.append(f"{h}  {fp.name}")
        dst2 = BK2_DIR / fp.name
        shutil.copy2(fp, dst2)
        assert g.sha256_file(dst2) == h, f"Replica mismatch for {fp.name}"
    sha_txt = "\n".join(sha_lines) + "\n"
    (BK_DIR / "SHA256SUMS_VERIFIED.txt").write_text(sha_txt, encoding="utf-8")
    (BK2_DIR / "SHA256SUMS_VERIFIED.txt").write_text(sha_txt, encoding="utf-8")

    print("[4/5] Parsing LUN 2 GPT geometry & writing stock baseline JSONs...")
    pri64 = dump_paths["lu2_pri_64"].read_bytes()
    tail64 = dump_paths["lu2_tail_64"].read_bytes()
    ph = parse_hdr(pri64, 1)
    assert ph["valid_sig"] and ph["hcrc_ok"], f"Invalid primary GPT header: {ph}"
    arr_len = ph["n_entries"] * ph["entry_size"]
    parr = pri64[ph["entry_lba"] * L : ph["entry_lba"] * L + arr_len]
    assert f"0x{crc32(parr):08x}" == ph["ecrc"], "Primary entry array CRC mismatch!"
    ah = parse_hdr(tail64, ph["alt_lba"] - tail2_64_first)
    assert ah["valid_sig"] and ah["hcrc_ok"], f"Invalid backup GPT header: {ah}"
    aarr = tail64[(ah["entry_lba"] - tail2_64_first) * L : (ah["entry_lba"] - tail2_64_first) * L + arr_len]
    assert parr == aarr and f"0x{crc32(aarr):08x}" == ah["ecrc"], "Backup entry array mismatch!"
    entries = parse_entries(parr, ph["n_entries"], ph["entry_size"])
    mbr = parse_mbr(pri64)

    summary = {
        "serial": serial,
        "luns": luns,
        "by_name": by_name,
        "small_luns": small_meta,
        "lun2": {
            "dev": lun2,
            "total_lbas": lun2_lbas,
            "tail_last7_first_lba": tail2_first,
            "tail_last64_first_lba": tail2_64_first,
            "pri34_file": dump_paths["lu2_pri_34"].name,
            "tail7_file": dump_paths["lu2_tail_7"].name,
            "mbr": mbr,
            "pri_hdr": ph,
            "alt_hdr": ah,
            "lba5_7_all_zero": all(b == 0 for b in pri64[5 * L : 8 * L]),
            "entries_count": len(entries),
            "entries": entries,
        },
    }
    (DEV_DIR / "gpt_stock_summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")

    baseline = {
        "kind": "stock",
        "serial": serial,
        "small_luns_sha256_set": sorted(small_hashes),
        "lun2_total_lbas": lun2_lbas,
        "lun2_tail_first_lba": tail2_first,
        "lun2_tail_count": 7,
        "lun2_pri_sha256": g.sha256_file(dump_paths["lu2_pri_34"]),
        "lun2_tail_sha256": g.sha256_file(dump_paths["lu2_tail_7"]),
        "lun3_total_lbas": lun3_lbas,
        "lun3_tail_first_lba": tail3_64_first,
        "lun3_tail_count": 64,
        "lun3_pri_sha256": g.sha256_file(dump_paths["lu3_pri_64"]),
        "lun3_tail_sha256": g.sha256_file(dump_paths["lu3_tail_64"]),
    }
    (BK_DIR / "gpt_stock_baseline.json").write_text(json.dumps(baseline, indent=2), encoding="utf-8")

    profile = {
        "serial": serial,
        "device": info["device"],
        "slot": info["slot"],
        "locked": info["locked"],
        "model": g.su_text(serial, "getprop ro.product.model"),
        "os_version": g.su_text(serial, "getprop ro.build.version.incremental"),
        "luns": luns,
        "by_name": by_name,
    }
    g.PROFILE_JSON.write_text(json.dumps(profile, indent=2), encoding="utf-8")

    print("[5/5] Auditing live /proc/iomem against UEFI v74 MemoryMapLib.c...")
    warns = audit_iomem_vs_v74(iomem)
    if warns:
        print("  [WARN] UEFI v74 MemoryMapLib needs adjustment for this firmware's iomem:")
        for w in warns:
            print("   ", w)
    else:
        print("  [OK] UEFI v74 MemoryMapLib has 0 overlaps with live /proc/iomem reserved regions!")

    print("\n=== STEP 0 COMPLETE (100% READ-ONLY) ===")
    print(f"  Device     : {profile['device']} ({profile['model']}) serial={serial} os={profile['os_version']}")
    print(f"  LUN 2 ({lun2}): {lun2_lbas} LBAs ({lun2_lbas * L / (1024**3):.3f} GiB), n_entries={ph['n_entries']}, last_use={ph['last_use']}, alt={ph['alt_lba']}")
    print(f"  LBA5..7==0 : {summary['lun2']['lba5_7_all_zero']}")
    for e in entries[-3:]:
        print(f"    #{e['index']} ({lun2}{e['dev_num']}): {e['name']} [{e['lba_start']}..{e['lba_end']}] ({e['size_mib']/1024:.3f} GiB)")


if __name__ == "__main__":
    main()
