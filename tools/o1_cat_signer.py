#!/usr/bin/env python3
r"""
基于 Windows 原生 wintrust.dll / mscat32.dll CryptCATCDF* API 构建标准 PnP 驱动安全目录 (.cat)，
并使用 O1TestSign (<YOUR_TESTSIGN_CERT_THUMBPRINT>) 完成 SHA-256 Authenticode 签名与哈希核验。
"""
import ctypes
import hashlib
import os
import subprocess
from ctypes import wintypes
from pathlib import Path

O1_THUMBPRINT = "<YOUR_TESTSIGN_CERT_THUMBPRINT>"

mscat = ctypes.WinDLL("mscat32.dll", use_last_error=True)
wintrust = ctypes.WinDLL("wintrust.dll", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32.dll", use_last_error=True)

PFN_CDF_PARSE_ERROR = ctypes.WINFUNCTYPE(None, wintypes.DWORD, wintypes.DWORD, wintypes.LPWSTR)

mscat.CryptCATCDFOpen.argtypes = [wintypes.LPWSTR, PFN_CDF_PARSE_ERROR]
mscat.CryptCATCDFOpen.restype = ctypes.c_void_p

mscat.CryptCATCDFEnumCatAttributes.argtypes = [ctypes.c_void_p, ctypes.c_void_p, PFN_CDF_PARSE_ERROR]
mscat.CryptCATCDFEnumCatAttributes.restype = ctypes.c_void_p

mscat.CryptCATCDFEnumMembersByCDFTagEx.argtypes = [
    ctypes.c_void_p,
    ctypes.c_void_p,
    PFN_CDF_PARSE_ERROR,
    ctypes.POINTER(ctypes.c_void_p),
    wintypes.BOOL,
    ctypes.c_void_p,
]
mscat.CryptCATCDFEnumMembersByCDFTagEx.restype = ctypes.c_void_p

mscat.CryptCATCDFEnumAttributes.argtypes = [
    ctypes.c_void_p,
    ctypes.c_void_p,
    ctypes.c_void_p,
    PFN_CDF_PARSE_ERROR,
]
mscat.CryptCATCDFEnumAttributes.restype = ctypes.c_void_p

mscat.CryptCATCDFClose.argtypes = [ctypes.c_void_p]
mscat.CryptCATCDFClose.restype = wintypes.BOOL

mscat.CryptCATOpen.argtypes = [
    wintypes.LPWSTR,
    wintypes.DWORD,
    ctypes.c_void_p,
    wintypes.DWORD,
    wintypes.DWORD,
]
mscat.CryptCATOpen.restype = wintypes.HANDLE

mscat.CryptCATEnumerateMember.argtypes = [wintypes.HANDLE, ctypes.c_void_p]
mscat.CryptCATEnumerateMember.restype = ctypes.c_void_p

mscat.CryptCATGetMemberInfo.argtypes = [wintypes.HANDLE, wintypes.LPWSTR]
mscat.CryptCATGetMemberInfo.restype = ctypes.c_void_p

mscat.CryptCATClose.argtypes = [wintypes.HANDLE]
mscat.CryptCATClose.restype = wintypes.BOOL

wintrust.CryptCATAdminAcquireContext2.argtypes = [
    ctypes.POINTER(ctypes.c_void_p),
    ctypes.c_void_p,
    wintypes.LPCWSTR,
    ctypes.c_void_p,
    wintypes.DWORD,
]
wintrust.CryptCATAdminAcquireContext2.restype = wintypes.BOOL

wintrust.CryptCATAdminReleaseContext.argtypes = [ctypes.c_void_p, wintypes.DWORD]
wintrust.CryptCATAdminReleaseContext.restype = wintypes.BOOL

wintrust.CryptCATAdminCalcHashFromFileHandle2.argtypes = [
    ctypes.c_void_p,
    wintypes.HANDLE,
    ctypes.POINTER(wintypes.DWORD),
    ctypes.c_void_p,
    wintypes.DWORD,
]
wintrust.CryptCATAdminCalcHashFromFileHandle2.restype = wintypes.BOOL

kernel32.CreateFileW.argtypes = [
    wintypes.LPCWSTR,
    wintypes.DWORD,
    wintypes.DWORD,
    ctypes.c_void_p,
    wintypes.DWORD,
    wintypes.DWORD,
    wintypes.HANDLE,
]
kernel32.CreateFileW.restype = wintypes.HANDLE
kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
kernel32.CloseHandle.restype = wintypes.BOOL


def sign_authenticode_sha256(file_path: Path) -> None:
    file_path = file_path.resolve()
    ps_cmd = (
        "$store = New-Object System.Security.Cryptography.X509Certificates.X509Store('My','CurrentUser'); "
        "$store.Open('ReadOnly'); "
        f"$cert = $store.Certificates.Find('FindByThumbprint','{O1_THUMBPRINT}',$false) | Select-Object -First 1; "
        "$store.Close(); "
        "if (-not $cert) { throw 'Missing O1TestSign cert in CurrentUser\\My' }; "
        f"$res = Set-AuthenticodeSignature -FilePath '{file_path}' -Certificate $cert -HashAlgorithm SHA256; "
        f"if (-not $res.SignerCertificate -or $res.SignerCertificate.Thumbprint -ne '{O1_THUMBPRINT}') {{ "
        "  throw ('Set-AuthenticodeSignature failed: ' + $res.Status + ' ' + $res.StatusMessage) "
        "}; "
        f"$chk = Get-AuthenticodeSignature -FilePath '{file_path}'; "
        "if ($chk.Status -eq 'HashMismatch' -or $chk.Status -eq 'NotSigned') { "
        "  throw ('Signature verify failed: ' + $chk.Status) "
        "}"
    )
    env = {k: v for k, v in os.environ.items() if k.upper() != "PSMODULEPATH"}
    subprocess.check_call(["powershell", "-NoProfile", "-Command", ps_cmd], env=env)


def calc_cat_admin_sha256_hex(file_path: Path) -> str:
    hcat_admin = ctypes.c_void_p()
    if not wintrust.CryptCATAdminAcquireContext2(ctypes.byref(hcat_admin), None, "SHA256", None, 0):
        raise RuntimeError(f"CryptCATAdminAcquireContext2 failed err={ctypes.get_last_error()}")
    try:
        GENERIC_READ = 0x80000000
        FILE_SHARE_READ = 1
        OPEN_EXISTING = 3
        hf = kernel32.CreateFileW(str(file_path.resolve()), GENERIC_READ, FILE_SHARE_READ, None, OPEN_EXISTING, 0, None)
        if hf == wintypes.HANDLE(-1).value or not hf:
            raise RuntimeError(f"CreateFileW({file_path}) failed err={ctypes.get_last_error()}")
        try:
            cb = wintypes.DWORD(128)
            buf = (ctypes.c_ubyte * 128)()
            if not wintrust.CryptCATAdminCalcHashFromFileHandle2(hcat_admin, hf, ctypes.byref(cb), buf, 0):
                raise RuntimeError(f"CryptCATAdminCalcHashFromFileHandle2 failed err={ctypes.get_last_error()}")
            return bytes(buf[: cb.value]).hex().upper()
        finally:
            kernel32.CloseHandle(hf)
    finally:
        wintrust.CryptCATAdminReleaseContext(hcat_admin, 0)


def build_and_sign_cat(cat_path: Path, member_files: list[Path], os_attr: str = "2:10.0") -> dict:
    cat_path = cat_path.resolve()
    out_dir = cat_path.parent
    out_dir.mkdir(parents=True, exist_ok=True)
    if cat_path.exists():
        cat_path.unlink()
    for mf in member_files:
        if not mf.is_file():
            raise FileNotFoundError(mf)

    errors: list[tuple[int, int, str]] = []

    @PFN_CDF_PARSE_ERROR
    def on_err(area: int, local_err: int, line: str) -> None:
        errors.append((area, local_err, line or ""))

    cdf_lines = [
        "[CatalogHeader]",
        f"Name={cat_path.name}",
        f"ResultDir={out_dir}\\",
        "PublicVersion=0x0000001",
        "EncodingType=0x00010001",
        "PageHashes=false",
        "CatalogVersion=2",
        "HashAlgorithms=SHA256",
        f"CATATTR1=0x10010001:OSAttr:{os_attr}",
        "",
        "[CatalogFiles]",
    ]
    for idx, mf in enumerate(member_files, 1):
        rp = mf.resolve()
        tag = f"m{idx}"
        cdf_lines.append(f"<HASH>{tag}={rp}")
        cdf_lines.append(f"<HASH>{tag}ATTR1=0x10010001:File:{rp.name}")
    cdf_lines.append("")

    cdf_path = out_dir / (cat_path.stem + ".cdf")
    cdf_path.write_text("\r\n".join(cdf_lines), encoding="ascii")

    cdf = mscat.CryptCATCDFOpen(str(cdf_path), on_err)
    if not cdf:
        raise RuntimeError(f"CryptCATCDFOpen failed err={ctypes.get_last_error()} parse_errors={errors}")
    try:
        attr = ctypes.c_void_p(None)
        while True:
            attr = mscat.CryptCATCDFEnumCatAttributes(cdf, attr, on_err)
            if not attr:
                break
        tag_ptr = ctypes.c_void_p(None)
        p_member = ctypes.c_void_p(None)
        member_count = 0
        while True:
            tag_ptr = mscat.CryptCATCDFEnumMembersByCDFTagEx(
                cdf, tag_ptr, on_err, ctypes.byref(p_member), True, None
            )
            if not tag_ptr:
                break
            member_count += 1
            m_attr = ctypes.c_void_p(None)
            while True:
                m_attr = mscat.CryptCATCDFEnumAttributes(cdf, p_member, m_attr, on_err)
                if not m_attr:
                    break
    finally:
        ok = mscat.CryptCATCDFClose(cdf)
    if cdf_path.exists():
        cdf_path.unlink()

    if errors:
        raise RuntimeError(f"CDF errors: {errors}")
    if not ok or not cat_path.is_file():
        raise RuntimeError(f"CryptCATCDFClose failed ok={ok} cat_exists={cat_path.is_file()}")
    if member_count != len(member_files):
        raise RuntimeError(f"Expected {len(member_files)} catalog members, got {member_count}")

    sign_authenticode_sha256(cat_path)

    # Re-open signed catalog and verify every member's kernel SHA256 hash matches CryptCATGetMemberInfo
    invalid_handle = wintypes.HANDLE(-1).value
    hcat = mscat.CryptCATOpen(str(cat_path), 2, None, 0x00000002, 0)
    if not hcat or hcat == invalid_handle:
        raise RuntimeError(f"CryptCATOpen failed err={ctypes.get_last_error()}")
    enum_count = 0
    verified_hashes: dict[str, str] = {}
    try:
        mem = ctypes.c_void_p(None)
        while True:
            mem = mscat.CryptCATEnumerateMember(hcat, mem)
            if not mem:
                break
            enum_count += 1
        for mf in member_files:
            h_hex = calc_cat_admin_sha256_hex(mf)
            found = mscat.CryptCATGetMemberInfo(hcat, h_hex)
            if not found:
                raise RuntimeError(f"Member {mf.name} hash {h_hex} NOT found in signed catalog {cat_path.name}!")
            verified_hashes[mf.name] = h_hex
    finally:
        mscat.CryptCATClose(hcat)
    if enum_count not in (len(member_files), 2 * len(member_files)):
        raise RuntimeError(f"Catalog member enumeration mismatch: {enum_count} != {len(member_files)}")

    return {
        "cat_path": str(cat_path),
        "size": cat_path.stat().st_size,
        "members": enum_count,
        "member_hashes": verified_hashes,
        "sha256": hashlib.sha256(cat_path.read_bytes()).hexdigest(),
    }


if __name__ == "__main__":
    test_dir = Path(r"F:\WOA\dijun_woa\out\build\_cat_selftest")
    test_dir.mkdir(parents=True, exist_ok=True)
    dummy_inf = test_dir / "selftest.inf"
    dummy_sys = test_dir / "selftest.sys"
    dummy_inf.write_text("[Version]\r\nSignature=\"$WINDOWS NT$\"\r\nCatalogFile=selftest.cat\r\n", encoding="ascii")
    src_sys = Path(r"F:\WOA\dijun_woa\release_freeze_smp16g_20261218\o1dpu-dijun-v29-smp-quiet.sys")
    dummy_sys.write_bytes(src_sys.read_bytes())
    res = build_and_sign_cat(test_dir / "selftest.cat", [dummy_inf, dummy_sys])
    print("CAT_SELFTEST_OK:", res)
