#!/usr/bin/env python3
r"""
o1_gpt_partitioner.py — Xiaomi XRING O1 (4K-sector UFS LUN 2) Clean-Room GPT Planner & Verifier

MIT License — Copyright (c) 2026 ayyy7128 & XRING O1 WoA Contributors.

Designed from scratch for Xiaomi XRING O1 devices (e.g., Pad 7 Ultra `jinghu`, 15S Pro `dijun`)
to safely shrink `userdata` and append `esp` + `win` while preserving every OEM GPT invariant:
  1. Strict 4096-byte logical sector (4K LBA) geometry;
  2. Byte-for-byte preservation of LBA 0 (Protective MBR, SizeInLBA == 0xFFFFFFFF),
     LBA 5..7 (reserved all-zero zone), LBA 8..33, and the backup tail prefix;
  3. Preserves original partition table order & boundaries for all partitions before `userdata`,
     strictly caps total entries at <= 96 (fits inside LBA 2..4 without expanding entry array);
  4. Marks all non-Windows OEM partition entries with Attributes = 0xE000000000000000
     (read-only + hidden + no auto-drive-letter in Windows) to reduce accidental Windows writes;
  5. Synchronizes Primary (LBA 1..4) and Backup (tail 4 LBAs) headers & entry arrays and
     recomputes all 4 IEEE CRC32 fields (Primary/Backup Header CRC32 & Entry Array CRC32);
  6. Includes an independent 26-point verifier (`verify`) and deterministic self-test (`self-test`).

IMPORTANT SAFETY NOTE:
  - This tool operates ONLY on offline dump files (`plan` / `verify` / `inspect`).
  - It intentionally does NOT write directly to `/dev/block/*` on a live device; flashing modified
    GPT slices must be done carefully only after verifying all 26 checks PASS and backing up
    all 4 UFS LUNs (`LUN 0`, `LUN 1`, `LUN 2` head+tail, `LUN 3` head+tail).
"""
import argparse
import hashlib
import json
import struct
import sys
import tempfile
import uuid
import zlib
from pathlib import Path

SECTOR_SIZE = 4096
LBA_PER_GIB = (1024 ** 3) // SECTOR_SIZE  # 262,144
LBA_PER_MIB = (1024 ** 2) // SECTOR_SIZE  # 256
ENTRY_SIZE = 128
MAX_SAFE_ENTRIES = 96  # Fits strictly within 3 x 4K sectors (LBA 2..4 = 12,288 bytes)

ATTR_OEM_PROTECT = 0xE000000000000000  # Read-Only | Hidden | No-Auto-Mount
TYPE_GUID_ESP = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b").bytes_le
TYPE_GUID_WIN = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7").bytes_le


def ieee_crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def header_crc32(buf: bytes | bytearray, off: int, header_size: int = 92) -> int:
    tmp = bytearray(buf[off : off + header_size])
    tmp[16:20] = b"\x00\x00\x00\x00"
    return ieee_crc32(bytes(tmp))


def parse_gpt_header(buf: bytes | bytearray, off: int) -> dict:
    if len(buf) < off + 92:
        raise ValueError(f"Buffer too small for GPT header at offset {off}")
    sig = bytes(buf[off : off + 8])
    if sig != b"EFI PART":
        raise ValueError(f"Invalid GPT signature at offset {off}: {sig!r}")
    rev, hsz, hcrc, rsv = struct.unpack_from("<IIII", buf, off + 8)
    my_lba, alt_lba, first_u, last_u = struct.unpack_from("<QQQQ", buf, off + 24)
    disk_guid = bytes(buf[off + 56 : off + 72])
    entry_lba, num_entries, entry_sz, entry_crc = struct.unpack_from("<QIII", buf, off + 72)
    calc_hcrc = header_crc32(buf, off, hsz)
    return {
        "sig": sig,
        "revision": rev,
        "header_size": hsz,
        "header_crc32": hcrc,
        "calc_header_crc32": calc_hcrc,
        "reserved": rsv,
        "my_lba": my_lba,
        "alternate_lba": alt_lba,
        "first_usable_lba": first_u,
        "last_usable_lba": last_u,
        "disk_guid": disk_guid,
        "disk_guid_str": str(uuid.UUID(bytes_le=disk_guid)),
        "entry_lba": entry_lba,
        "num_entries": num_entries,
        "entry_size": entry_sz,
        "entry_crc32": entry_crc,
    }


def parse_entries(buf: bytes | bytearray, off: int, count: int) -> list[dict]:
    entries = []
    for idx in range(count):
        raw = bytes(buf[off + idx * ENTRY_SIZE : off + (idx + 1) * ENTRY_SIZE])
        start_lba, end_lba, attrs = struct.unpack_from("<QQQ", raw, 32)
        name = raw[56:128].decode("utf-16-le", errors="replace").split("\x00", 1)[0]
        entries.append({
            "index": idx,
            "type_guid": raw[0:16],
            "uniq_guid": raw[16:32],
            "type_guid_str": str(uuid.UUID(bytes_le=raw[0:16])),
            "uniq_guid_str": str(uuid.UUID(bytes_le=raw[16:32])),
            "start_lba": start_lba,
            "end_lba": end_lba,
            "attrs": attrs,
            "name": name,
            "raw": raw,
        })
    return entries


def encode_entry(type_guid: bytes, uniq_guid: bytes, start_lba: int, end_lba: int, attrs: int, name: str) -> bytes:
    if len(type_guid) != 16 or len(uniq_guid) != 16:
        raise ValueError("GUIDs must be 16 bytes")
    if start_lba > end_lba:
        raise ValueError(f"Invalid LBA range: {start_lba} > {end_lba}")
    enc = name.encode("utf-16-le")
    if len(enc) > 72:
        raise ValueError(f"Partition name too long: {name!r}")
    out = bytearray(ENTRY_SIZE)
    out[0:16] = type_guid
    out[16:32] = uniq_guid
    struct.pack_into("<QQQ", out, 32, start_lba, end_lba, attrs)
    out[56:128] = enc.ljust(72, b"\x00")
    return bytes(out)


def write_gpt_header(
    template: bytes,
    my_lba: int,
    alternate_lba: int,
    first_usable_lba: int,
    last_usable_lba: int,
    disk_guid: bytes,
    entry_lba: int,
    num_entries: int,
    entry_size: int,
    entry_crc32: int,
) -> bytes:
    hdr = bytearray(template[:SECTOR_SIZE])
    hdr[0:8] = b"EFI PART"
    struct.pack_into("<IIII", hdr, 8, 0x00010000, 92, 0, 0)
    struct.pack_into("<QQQQ", hdr, 24, my_lba, alternate_lba, first_usable_lba, last_usable_lba)
    hdr[56:72] = disk_guid
    struct.pack_into("<QIII", hdr, 72, entry_lba, num_entries, entry_size, entry_crc32)
    crc = header_crc32(hdr, 0, 92)
    struct.pack_into("<I", hdr, 16, crc)
    return bytes(hdr)


def detect_tail_layout(tail_buf: bytes, alt_lba: int, backup_entry_lba: int) -> tuple[int, int, int]:
    """
    Returns (tail_first_lba, backup_hdr_off, backup_ent_off).
    Accepts any tail dump ending at `alt_lba` (e.g., 7 LBAs = 28 KiB or 64 LBAs = 256 KiB).
    """
    if len(tail_buf) % SECTOR_SIZE != 0 or len(tail_buf) < 4 * SECTOR_SIZE:
        raise ValueError(f"Tail dump must be a multiple of 4096 bytes and >= 16 KiB, got {len(tail_buf)}")
    tail_lbas = len(tail_buf) // SECTOR_SIZE
    tail_first_lba = alt_lba - (tail_lbas - 1)
    hdr_off = (alt_lba - tail_first_lba) * SECTOR_SIZE
    ent_off = (backup_entry_lba - tail_first_lba) * SECTOR_SIZE
    if ent_off < 0 or ent_off + 3 * SECTOR_SIZE > hdr_off:
        raise ValueError(
            f"Backup entry array LBA {backup_entry_lba} out of tail window [{tail_first_lba}..{alt_lba}]"
        )
    return tail_first_lba, hdr_off, ent_off


def cmd_inspect(args: argparse.Namespace) -> None:
    pri = Path(args.pri).read_bytes()
    tail = Path(args.tail).read_bytes()
    ph = parse_gpt_header(pri, SECTOR_SIZE)
    if ph["header_crc32"] != ph["calc_header_crc32"]:
        raise RuntimeError("Primary GPT header CRC32 mismatch!")
    tail_first, bh_off, _ = detect_tail_layout(tail, ph["alternate_lba"], ph["alternate_lba"] - 3)
    bh = parse_gpt_header(tail, bh_off)
    if bh["header_crc32"] != bh["calc_header_crc32"]:
        raise RuntimeError("Backup GPT header CRC32 mismatch!")
    entries = parse_entries(pri, 2 * SECTOR_SIZE, ph["num_entries"])
    pmbr_sz = struct.unpack_from("<I", pri, 458)[0]
    print(f"Disk GUID       : {ph['disk_guid_str']}")
    print(f"Protective MBR  : SizeInLBA={pmbr_sz:#010x}")
    print(f"LBA 5..7 zeroed : {pri[5 * SECTOR_SIZE : 8 * SECTOR_SIZE] == b'\x00' * (3 * SECTOR_SIZE)}")
    print(f"Usable LBAs     : [{ph['first_usable_lba']} .. {ph['last_usable_lba']}] (AltLBA={ph['alternate_lba']})")
    print(f"Tail window     : [{tail_first} .. {ph['alternate_lba']}] ({len(tail) // SECTOR_SIZE} LBAs)")
    print(f"Declared entries: {ph['num_entries']} (max safe in LBA 2..4 = {MAX_SAFE_ENTRIES})")
    print("Last 5 partitions:")
    for ent in entries[-5:]:
        gib = (ent["end_lba"] - ent["start_lba"] + 1) * SECTOR_SIZE / (1024 ** 3)
        print(f"  #{ent['index']:02d} {ent['name']:18s} [{ent['start_lba']:>10d} .. {ent['end_lba']:>10d}] {gib:7.2f} GiB attrs={ent['attrs']:#018x}")


def cmd_plan(args: argparse.Namespace) -> None:
    pri_path = Path(args.pri).resolve()
    tail_path = Path(args.tail).resolve()
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    orig_pri = pri_path.read_bytes()
    orig_tail = tail_path.read_bytes()

    if len(orig_pri) < 8 * SECTOR_SIZE or len(orig_pri) % SECTOR_SIZE != 0:
        raise ValueError(f"Primary dump must be a multiple of 4096 bytes and >= 32 KiB, got {len(orig_pri)}")

    ph = parse_gpt_header(orig_pri, SECTOR_SIZE)
    if ph["revision"] != 0x00010000 or ph["header_size"] != 92 or ph["reserved"] != 0 or ph["entry_size"] != ENTRY_SIZE:
        raise RuntimeError("Unexpected primary GPT header geometry")
    if ph["header_crc32"] != ph["calc_header_crc32"]:
        raise RuntimeError("Original primary GPT header CRC32 mismatch — aborting!")
    if ph["my_lba"] != 1 or ph["entry_lba"] != 2:
        raise RuntimeError(f"Unexpected primary GPT LBAs: my={ph['my_lba']} entry={ph['entry_lba']}")

    pmbr_size = struct.unpack_from("<I", orig_pri, 458)[0]
    if pmbr_size != 0xFFFFFFFF:
        raise RuntimeError(f"Protective MBR SizeInLBA={pmbr_size:#010x} != 0xFFFFFFFF")
    if orig_pri[5 * SECTOR_SIZE : 8 * SECTOR_SIZE] != b"\x00" * (3 * SECTOR_SIZE):
        raise RuntimeError("LBA 5..7 reserved zone is not all-zero — aborting!")

    n_old = ph["num_entries"]
    n_new = n_old + 2
    if n_new > MAX_SAFE_ENTRIES:
        raise RuntimeError(f"New entry count {n_new} exceeds LBA 2..4 capacity ({MAX_SAFE_ENTRIES})")

    orig_pri_arr = orig_pri[2 * SECTOR_SIZE : 2 * SECTOR_SIZE + n_old * ENTRY_SIZE]
    if ieee_crc32(orig_pri_arr) != ph["entry_crc32"]:
        raise RuntimeError("Original primary entry array CRC32 mismatch!")

    tail_first, bh_off, bent_off = detect_tail_layout(orig_tail, ph["alternate_lba"], ph["alternate_lba"] - 3)
    bh = parse_gpt_header(orig_tail, bh_off)
    if bh["header_crc32"] != bh["calc_header_crc32"]:
        raise RuntimeError("Original backup GPT header CRC32 mismatch!")
    if bh["my_lba"] != ph["alternate_lba"] or bh["alternate_lba"] != 1:
        raise RuntimeError("Primary/Backup GPT AlternateLBA cross-link mismatch!")
    if bh["num_entries"] != n_old or bh["entry_size"] != ENTRY_SIZE:
        raise RuntimeError("Primary/Backup GPT entry count/size mismatch!")
    # Re-locate backup entry offset using actual bh["entry_lba"]
    tail_first, bh_off, bent_off = detect_tail_layout(orig_tail, ph["alternate_lba"], bh["entry_lba"])
    orig_bak_arr = orig_tail[bent_off : bent_off + n_old * ENTRY_SIZE]
    if ieee_crc32(orig_bak_arr) != bh["entry_crc32"] or orig_bak_arr != orig_pri_arr:
        raise RuntimeError("Original backup entry array does not match primary entry array!")

    entries = parse_entries(orig_pri, 2 * SECTOR_SIZE, n_old)
    last_ent = entries[-1]
    if last_ent["name"] != "userdata":
        raise RuntimeError(f"Expected last partition to be 'userdata', found {last_ent['name']!r}")
    for ent in entries:
        if ent["name"].lower() in ("esp", "win"):
            raise RuntimeError(f"Partition {ent['name']!r} already exists in source GPT!")

    ud_start = last_ent["start_lba"]
    ud_old_end = last_ent["end_lba"]
    ud_lbas = int(round(args.userdata_gib * LBA_PER_GIB))
    esp_lbas = int(round(args.esp_gib * LBA_PER_GIB))
    # Align counts to 1 MiB (256 x 4K LBAs)
    ud_lbas = (ud_lbas // LBA_PER_MIB) * LBA_PER_MIB
    esp_lbas = (esp_lbas // LBA_PER_MIB) * LBA_PER_MIB
    if ud_lbas < 16 * LBA_PER_GIB:
        raise ValueError("userdata_gib must be >= 16 GiB")
    if esp_lbas < 1 * LBA_PER_GIB:
        raise ValueError("esp_gib must be >= 1 GiB")

    ud_new_end = ud_start + ud_lbas - 1
    esp_start = ud_new_end + 1
    esp_end = esp_start + esp_lbas - 1
    win_start = esp_end + 1
    win_end = min(ud_old_end, ph["last_usable_lba"])
    win_lbas = win_end - win_start + 1
    if win_lbas < 32 * LBA_PER_GIB:
        raise RuntimeError(
            f"Remaining space for 'win' is only {win_lbas / LBA_PER_GIB:.2f} GiB (< 32 GiB); reduce --userdata-gib."
        )

    esp_guid = uuid.UUID(args.esp_guid) if args.esp_guid else uuid.uuid4()
    win_guid = uuid.UUID(args.win_guid) if args.win_guid else uuid.uuid4()
    if esp_guid == win_guid:
        raise ValueError("ESP and WIN UniqueGUID must be distinct")

    # Build new 3-sector (12,288 B) entry array buffer
    new_arr_buf = bytearray(3 * SECTOR_SIZE)
    for idx, ent in enumerate(entries):
        end_lba = ud_new_end if idx == n_old - 1 else ent["end_lba"]
        attrs = ATTR_OEM_PROTECT if not args.keep_oem_attrs else ent["attrs"]
        raw = encode_entry(ent["type_guid"], ent["uniq_guid"], ent["start_lba"], end_lba, attrs, ent["name"])
        new_arr_buf[idx * ENTRY_SIZE : (idx + 1) * ENTRY_SIZE] = raw

    new_arr_buf[n_old * ENTRY_SIZE : (n_old + 1) * ENTRY_SIZE] = encode_entry(
        TYPE_GUID_ESP, esp_guid.bytes_le, esp_start, esp_end, 0, "esp"
    )
    new_arr_buf[(n_old + 1) * ENTRY_SIZE : (n_old + 2) * ENTRY_SIZE] = encode_entry(
        TYPE_GUID_WIN, win_guid.bytes_le, win_start, win_end, 0, "win"
    )

    new_arr_active = bytes(new_arr_buf[: n_new * ENTRY_SIZE])
    new_arr_crc = ieee_crc32(new_arr_active)

    # Assemble modified Primary & Backup dumps (strictly touching ONLY LBA 1..4 & backup 4 LBAs)
    mod_pri = bytearray(orig_pri)
    mod_pri[SECTOR_SIZE : 2 * SECTOR_SIZE] = write_gpt_header(
        orig_pri[SECTOR_SIZE : 2 * SECTOR_SIZE],
        my_lba=1,
        alternate_lba=ph["alternate_lba"],
        first_usable_lba=ph["first_usable_lba"],
        last_usable_lba=ph["last_usable_lba"],
        disk_guid=ph["disk_guid"],
        entry_lba=2,
        num_entries=n_new,
        entry_size=ENTRY_SIZE,
        entry_crc32=new_arr_crc,
    )
    mod_pri[2 * SECTOR_SIZE : 5 * SECTOR_SIZE] = new_arr_buf

    mod_tail = bytearray(orig_tail)
    mod_tail[bent_off : bent_off + 3 * SECTOR_SIZE] = new_arr_buf
    mod_tail[bh_off : bh_off + SECTOR_SIZE] = write_gpt_header(
        orig_tail[bh_off : bh_off + SECTOR_SIZE],
        my_lba=bh["my_lba"],
        alternate_lba=1,
        first_usable_lba=bh["first_usable_lba"],
        last_usable_lba=bh["last_usable_lba"],
        disk_guid=bh["disk_guid"],
        entry_lba=bh["entry_lba"],
        num_entries=n_new,
        entry_size=ENTRY_SIZE,
        entry_crc32=new_arr_crc,
    )

    mod_pri_path = out_dir / "mod_pri.bin"
    mod_tail_path = out_dir / "mod_tail.bin"
    mod_pri_path.write_bytes(bytes(mod_pri))
    mod_tail_path.write_bytes(bytes(mod_tail))

    # Also export exact 4-LBA flashable slices (LBA 1..4 and Backup Entry+Header 4 LBAs)
    slices_dir = out_dir / "slices"
    slices_dir.mkdir(exist_ok=True)
    pri_slice = bytes(mod_pri[SECTOR_SIZE : 5 * SECTOR_SIZE])
    bak_slice = bytes(mod_tail[bent_off : bh_off + SECTOR_SIZE])
    (slices_dir / "pri_LBA1_4.bin").write_bytes(pri_slice)
    (slices_dir / "bak_4LBA.bin").write_bytes(bak_slice)

    plan = {
        "schema": "o1_gpt_partitioner_v1",
        "sector_size": SECTOR_SIZE,
        "pri_src": str(pri_path),
        "tail_src": str(tail_path),
        "disk_guid": ph["disk_guid_str"],
        "first_usable_lba": ph["first_usable_lba"],
        "last_usable_lba": ph["last_usable_lba"],
        "alternate_lba": ph["alternate_lba"],
        "backup_entry_lba": bh["entry_lba"],
        "tail_first_lba": tail_first,
        "n_entries_old": n_old,
        "n_entries_new": n_new,
        "oem_attrs_protected": not args.keep_oem_attrs,
        "partitions": {
            "userdata": {
                "index": n_old - 1,
                "dev_num": n_old,
                "lba_start": ud_start,
                "lba_end": ud_new_end,
                "bytes": (ud_new_end - ud_start + 1) * SECTOR_SIZE,
            },
            "esp": {
                "index": n_old,
                "dev_num": n_old + 1,
                "lba_start": esp_start,
                "lba_end": esp_end,
                "bytes": (esp_end - esp_start + 1) * SECTOR_SIZE,
                "unique_guid": str(esp_guid),
            },
            "win": {
                "index": n_old + 1,
                "dev_num": n_old + 2,
                "lba_start": win_start,
                "lba_end": win_end,
                "bytes": (win_end - win_start + 1) * SECTOR_SIZE,
                "unique_guid": str(win_guid),
            },
        },
        "storufs_firewall_window": {
            "min_lba_inclusive": esp_start,
            "max_lba_exclusive": win_end + 1,
        },
        "sha256": {
            "orig_pri": sha256_bytes(orig_pri),
            "orig_tail": sha256_bytes(orig_tail),
            "mod_pri": sha256_bytes(bytes(mod_pri)),
            "mod_tail": sha256_bytes(bytes(mod_tail)),
            "pri_LBA1_4": sha256_bytes(pri_slice),
            "bak_4LBA": sha256_bytes(bak_slice),
        },
    }
    (out_dir / "plan.json").write_text(json.dumps(plan, indent=2), encoding="utf-8")
    print(f"[OK] Planned GPT written to {out_dir}")
    print(f"  userdata: [{ud_start} .. {ud_new_end}] ({plan['partitions']['userdata']['bytes'] / 1024**3:.2f} GiB)")
    print(f"  esp     : [{esp_start} .. {esp_end}] ({plan['partitions']['esp']['bytes'] / 1024**3:.2f} GiB) GUID={esp_guid}")
    print(f"  win     : [{win_start} .. {win_end}] ({plan['partitions']['win']['bytes'] / 1024**3:.2f} GiB) GUID={win_guid}")
    print(f"  storufs LBA write-firewall window: [{esp_start}, {win_end + 1})")
    # Automatically run full independent verification
    verify_plan_dir(out_dir)


def verify_plan_dir(plan_dir: Path) -> None:
    plan = json.loads((plan_dir / "plan.json").read_text(encoding="utf-8"))
    orig_pri = Path(plan["pri_src"]).read_bytes()
    orig_tail = Path(plan["tail_src"]).read_bytes()
    mod_pri = (plan_dir / "mod_pri.bin").read_bytes()
    mod_tail = (plan_dir / "mod_tail.bin").read_bytes()

    fails: list[str] = []

    def chk(cond: bool, msg: str) -> None:
        print(f"  [{'PASS' if cond else 'FAIL'}] {msg}")
        if not cond:
            fails.append(msg)

    alt_lba = int(plan["alternate_lba"])
    bak_ent_lba = int(plan["backup_entry_lba"])
    tail_first, bh_off, bent_off = detect_tail_layout(orig_tail, alt_lba, bak_ent_lba)
    n_old = int(plan["n_entries_old"])
    n_new = int(plan["n_entries_new"])

    print("=== Independent 26-Point XRING O1 GPT Verification ===")
    chk(len(mod_pri) == len(orig_pri) and len(mod_tail) == len(orig_tail), "01. Modified dump sizes match source dumps")
    chk(sha256_bytes(orig_pri) == plan["sha256"]["orig_pri"], "02. Source primary SHA-256 matches plan")
    chk(sha256_bytes(orig_tail) == plan["sha256"]["orig_tail"], "03. Source tail SHA-256 matches plan")
    chk(sha256_bytes(mod_pri) == plan["sha256"]["mod_pri"], "04. Modified primary SHA-256 matches plan")
    chk(sha256_bytes(mod_tail) == plan["sha256"]["mod_tail"], "05. Modified tail SHA-256 matches plan")
    chk(mod_pri[:SECTOR_SIZE] == orig_pri[:SECTOR_SIZE], "06. LBA 0 (Protective MBR) byte-identical")
    chk(struct.unpack_from("<I", mod_pri, 458)[0] == 0xFFFFFFFF, "07. Protective MBR SizeInLBA == 0xFFFFFFFF")
    chk(mod_pri[5 * SECTOR_SIZE : 8 * SECTOR_SIZE] == b"\x00" * (3 * SECTOR_SIZE), "08. LBA 5..7 reserved zone all-zero")
    chk(mod_pri[8 * SECTOR_SIZE :] == orig_pri[8 * SECTOR_SIZE :], "09. LBA 8..end of primary dump byte-identical")
    chk(mod_tail[:bent_off] == orig_tail[:bent_off], "10. Tail prefix before backup entry array byte-identical")

    diff_pri = [i for i in range(len(mod_pri) // SECTOR_SIZE) if mod_pri[i * SECTOR_SIZE : (i + 1) * SECTOR_SIZE] != orig_pri[i * SECTOR_SIZE : (i + 1) * SECTOR_SIZE]]
    diff_tail = [tail_first + i for i in range(len(mod_tail) // SECTOR_SIZE) if mod_tail[i * SECTOR_SIZE : (i + 1) * SECTOR_SIZE] != orig_tail[i * SECTOR_SIZE : (i + 1) * SECTOR_SIZE]]
    chk(set(diff_pri).issubset({1, 2, 3, 4}) and 1 in diff_pri, f"11. Primary diff sectors strictly subset of [1..4]: {diff_pri}")
    expected_tail_set = {bak_ent_lba, bak_ent_lba + 1, bak_ent_lba + 2, alt_lba}
    chk(set(diff_tail).issubset(expected_tail_set) and alt_lba in diff_tail, f"12. Tail diff sectors strictly subset of backup 4 LBAs: {diff_tail}")

    ph = parse_gpt_header(mod_pri, SECTOR_SIZE)
    bh = parse_gpt_header(mod_tail, bh_off)
    oh = parse_gpt_header(orig_pri, SECTOR_SIZE)

    chk(ph["header_crc32"] == ph["calc_header_crc32"], "13. Primary GPT header IEEE CRC32 valid")
    chk(bh["header_crc32"] == bh["calc_header_crc32"], "14. Backup GPT header IEEE CRC32 valid")
    chk(ph["my_lba"] == 1 and ph["alternate_lba"] == alt_lba and bh["my_lba"] == alt_lba and bh["alternate_lba"] == 1,
        "15. Primary/Backup MyLBA & AlternateLBA mirror each other")
    chk(ph["disk_guid"] == oh["disk_guid"] and bh["disk_guid"] == oh["disk_guid"], "16. Disk GUID unchanged")
    chk(ph["first_usable_lba"] == oh["first_usable_lba"] and ph["last_usable_lba"] == oh["last_usable_lba"],
        "17. FirstUsableLBA & LastUsableLBA unchanged")
    chk(ph["num_entries"] == n_new and bh["num_entries"] == n_new and n_new <= MAX_SAFE_ENTRIES,
        f"18. NumEntries == {n_new} <= {MAX_SAFE_ENTRIES}")

    pri_arr = mod_pri[2 * SECTOR_SIZE : 2 * SECTOR_SIZE + n_new * ENTRY_SIZE]
    bak_arr = mod_tail[bent_off : bent_off + n_new * ENTRY_SIZE]
    chk(pri_arr == bak_arr, "19. Primary & Backup active entry arrays byte-identical")
    chk(mod_pri[2 * SECTOR_SIZE + n_new * ENTRY_SIZE : 5 * SECTOR_SIZE] == b"\x00" * (3 * SECTOR_SIZE - n_new * ENTRY_SIZE),
        "20. Unused tail of LBA 2..4 entry array is all-zero")
    chk(ieee_crc32(pri_arr) == ph["entry_crc32"] and ieee_crc32(bak_arr) == bh["entry_crc32"],
        "21. Primary & Backup Entry Array IEEE CRC32 valid")

    orig_ents = parse_entries(orig_pri, 2 * SECTOR_SIZE, n_old)
    new_ents = parse_entries(mod_pri, 2 * SECTOR_SIZE, n_new)
    oem_intact = all(
        new_ents[i]["name"] == orig_ents[i]["name"]
        and new_ents[i]["type_guid"] == orig_ents[i]["type_guid"]
        and new_ents[i]["uniq_guid"] == orig_ents[i]["uniq_guid"]
        and new_ents[i]["start_lba"] == orig_ents[i]["start_lba"]
        and (i == n_old - 1 or new_ents[i]["end_lba"] == orig_ents[i]["end_lba"])
        for i in range(n_old)
    )
    chk(oem_intact, f"22. All {n_old} original OEM partitions preserved in exact order & bounds (only userdata shrunk)")

    ordered = sorted(new_ents, key=lambda x: x["start_lba"])
    no_overlap = all(ordered[i]["end_lba"] < ordered[i + 1]["start_lba"] for i in range(len(ordered) - 1))
    in_bounds = all(ph["first_usable_lba"] <= e["start_lba"] <= e["end_lba"] <= ph["last_usable_lba"] for e in new_ents)
    chk(no_overlap and in_bounds, "23. Zero partition overlaps and all partitions strictly inside Usable LBA range")

    e_ud, e_esp, e_win = new_ents[n_old - 1], new_ents[n_old], new_ents[n_old + 1]
    chk(e_ud["name"] == "userdata" and e_esp["name"] == "esp" and e_win["name"] == "win",
        "24. Last 3 entries are strictly userdata -> esp -> win")
    chk(e_ud["end_lba"] + 1 == e_esp["start_lba"] and e_esp["end_lba"] + 1 == e_win["start_lba"],
        "25. userdata, esp, win are contiguous with zero gaps")
    chk(e_esp["type_guid"] == TYPE_GUID_ESP and e_win["type_guid"] == TYPE_GUID_WIN and e_esp["attrs"] == 0 and e_win["attrs"] == 0,
        "26. esp/win TypeGUIDs (ESP/BasicData) and Attributes (0) valid")

    if fails:
        raise RuntimeError(f"GPT verification FAILED ({len(fails)} failures): {fails}")
    print("=== ALL 26/26 CHECKS PASSED ===")


def cmd_verify(args: argparse.Namespace) -> None:
    verify_plan_dir(Path(args.plan_dir).resolve())


def cmd_self_test(_: argparse.Namespace) -> None:
    """Build a synthetic 512 GiB 4K-sector XRING O1 LUN2 GPT, run plan + 26-point verify + negative tamper tests."""
    print("=== Running clean-room self-test (synthetic 512 GiB 4K LUN2) ===")
    total_lbas = 129089536
    alt_lba = total_lbas - 1
    last_u = alt_lba - 4
    first_u = 8
    bak_ent_lba = alt_lba - 3
    disk_guid = uuid.UUID("11223344-5566-7788-99aa-bbccddeeff00").bytes_le

    # Build 80 OEM entries ending with userdata
    n_oem = 80
    arr = bytearray(3 * SECTOR_SIZE)
    cur = first_u
    for i in range(n_oem - 1):
        sz = 1024
        arr[i * ENTRY_SIZE : (i + 1) * ENTRY_SIZE] = encode_entry(
            TYPE_GUID_WIN, uuid.uuid5(uuid.NAMESPACE_DNS, f"oem-{i}").bytes_le, cur, cur + sz - 1, 0, f"oem_{i}"
        )
        cur += sz
    arr[(n_oem - 1) * ENTRY_SIZE : n_oem * ENTRY_SIZE] = encode_entry(
        TYPE_GUID_WIN, uuid.uuid5(uuid.NAMESPACE_DNS, "userdata").bytes_le, cur, last_u, 0, "userdata"
    )
    arr_crc = ieee_crc32(bytes(arr[: n_oem * ENTRY_SIZE]))

    pri = bytearray(34 * SECTOR_SIZE)
    # Protective MBR (SizeInLBA = 0xFFFFFFFF)
    pri[450] = 0xEE
    struct.pack_into("<I", pri, 454, 1)
    struct.pack_into("<I", pri, 458, 0xFFFFFFFF)
    pri[510:512] = b"\x55\xAA"
    pri[SECTOR_SIZE : 2 * SECTOR_SIZE] = write_gpt_header(
        bytes(SECTOR_SIZE), 1, alt_lba, first_u, last_u, disk_guid, 2, n_oem, ENTRY_SIZE, arr_crc
    )
    pri[2 * SECTOR_SIZE : 5 * SECTOR_SIZE] = arr
    # Non-zero data in LBA 8..33 to verify untouched preservation
    pri[8 * SECTOR_SIZE : 9 * SECTOR_SIZE] = b"\x5A" * SECTOR_SIZE

    tail = bytearray(7 * SECTOR_SIZE)
    tail[0 : 3 * SECTOR_SIZE] = b"\xA5" * (3 * SECTOR_SIZE)
    tail[3 * SECTOR_SIZE : 6 * SECTOR_SIZE] = arr
    tail[6 * SECTOR_SIZE : 7 * SECTOR_SIZE] = write_gpt_header(
        bytes(SECTOR_SIZE), alt_lba, 1, first_u, last_u, disk_guid, bak_ent_lba, n_oem, ENTRY_SIZE, arr_crc
    )

    with tempfile.TemporaryDirectory() as td:
        tdir = Path(td)
        pri_p = tdir / "orig_pri.bin"
        tail_p = tdir / "orig_tail.bin"
        out_p = tdir / "out"
        pri_p.write_bytes(bytes(pri))
        tail_p.write_bytes(bytes(tail))
        ns = argparse.Namespace(
            pri=str(pri_p), tail=str(tail_p), out=str(out_p),
            userdata_gib=240.0, esp_gib=4.0, esp_guid="", win_guid="", keep_oem_attrs=False,
        )
        cmd_plan(ns)

        # Negative test: corrupt 1 byte in LBA 5 reserved zone and ensure verify catches it
        bad = bytearray((out_p / "mod_pri.bin").read_bytes())
        bad[5 * SECTOR_SIZE] = 0xFF
        (out_p / "mod_pri.bin").write_bytes(bytes(bad))
        try:
            verify_plan_dir(out_p)
            raise AssertionError("Verifier failed to catch corrupted LBA 5!")
        except RuntimeError:
            print("[PASS] Negative test: corrupted LBA 5 rejected as expected")

    print("=== SELF-TEST 100% PASSED ===")


def main() -> None:
    ap = argparse.ArgumentParser(description="Xiaomi XRING O1 4K-sector LUN 2 Offline GPT Planner & Verifier")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_ins = sub.add_parser("inspect", help="Inspect original primary + tail GPT dumps")
    p_ins.add_argument("--pri", required=True, help="Path to primary GPT dump (e.g., LBA 0..33)")
    p_ins.add_argument("--tail", required=True, help="Path to backup tail dump ending at AltLBA")
    p_ins.set_defaults(func=cmd_inspect)

    p_plan = sub.add_parser("plan", help="Offline plan userdata shrink + esp/win creation and verify 26 invariants")
    p_plan.add_argument("--pri", required=True, help="Path to original primary GPT dump")
    p_plan.add_argument("--tail", required=True, help="Path to original backup tail dump")
    p_plan.add_argument("--out", required=True, help="Output directory for planned GPT slices & plan.json")
    p_plan.add_argument("--userdata-gib", type=float, default=240.0, help="Target userdata size in GiB (default: 240)")
    p_plan.add_argument("--esp-gib", type=float, default=4.0, help="Target ESP size in GiB (default: 4)")
    p_plan.add_argument("--esp-guid", default="", help="Optional explicit ESP UniqueGUID")
    p_plan.add_argument("--win-guid", default="", help="Optional explicit WIN UniqueGUID")
    p_plan.add_argument("--keep-oem-attrs", action="store_true", help="Do not set 0xE000000000000000 on OEM entries")
    p_plan.set_defaults(func=cmd_plan)

    p_ver = sub.add_parser("verify", help="Run independent 26-point verification on an existing plan directory")
    p_ver.add_argument("--plan-dir", required=True, help="Directory containing plan.json, mod_pri.bin, mod_tail.bin")
    p_ver.set_defaults(func=cmd_verify)

    p_st = sub.add_parser("self-test", help="Run synthetic 512 GiB 4K LUN2 self-test + negative tamper test")
    p_st.set_defaults(func=cmd_self_test)

    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
