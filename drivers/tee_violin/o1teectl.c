/*
 * o1teectl.c - Freestanding ARM64 CLI & embedded OP-TEE supplicant for o1tee.sys
 *
 * Commands:
 *   o1teectl probe [cpu]            - FF-A handshake + SP 0x8003 + 4MiB SHM + 12KiB MQ
 *   o1teectl fp-power-on            - hldo7 3.30V + xsp1 pinctrl (GPIO5/162..166) + reset
 *   o1teectl fp-reset [ms]          - pulse GPIO_162 reset low 10ms -> high
 *   o1teectl fp-status              - read hldo7_en, IRQ (GPIO_005), RST (GPIO_162)
 *   o1teectl open-gf [ta_dir]       - open Goodix TA session (serves LOAD_TA + REE FS RPCs)
 *   o1teectl detect [ta_dir]        - power on + open Goodix TA + GF_CMD_DETECT_SENSOR (1000) + INIT (1001)
 *   o1teectl log                    - print kernel ring log
 */

#include <stddef.h>
#include <stdint.h>
#include "o1tee_ioctl.h"

/* ---------- Minimal Win32 Imports ---------- */

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WCHAR;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define STD_OUTPUT_HANDLE    ((DWORD)-11)
#define GENERIC_READ         0x80000000u
#define GENERIC_WRITE        0x40000000u
#define FILE_SHARE_READ      0x00000001u
#define FILE_SHARE_WRITE     0x00000002u
#define FILE_SHARE_DELETE    0x00000004u
#define CREATE_ALWAYS        2u
#define OPEN_EXISTING        3u
#define OPEN_ALWAYS          4u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define INVALID_FILE_SIZE    0xFFFFFFFFu
#define MEM_COMMIT           0x00001000u
#define MEM_RESERVE          0x00002000u
#define MEM_RELEASE          0x00008000u
#define PAGE_READWRITE       0x04u
#define FILE_BEGIN           0u
#define FILE_END             2u

__declspec(dllimport) HANDLE GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL   WriteFile(HANDLE hFile, const void *buf, DWORD n, DWORD *written, void *ov);
__declspec(dllimport) BOOL   ReadFile(HANDLE hFile, void *buf, DWORD n, DWORD *read, void *ov);
__declspec(dllimport) HANDLE CreateFileA(const char *name, DWORD acc, DWORD share, void *sa, DWORD disp, DWORD flags, HANDLE tmpl);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE h, DWORD code, void *inb, DWORD inl, void *outb, DWORD outl, DWORD *ret, void *ov);
__declspec(dllimport) BOOL   CloseHandle(HANDLE h);
__declspec(dllimport) DWORD  GetLastError(void);
__declspec(dllimport) DWORD  GetFileSize(HANDLE h, DWORD *hi);
__declspec(dllimport) DWORD  SetFilePointer(HANDLE h, int32_t dist, int32_t *hi, DWORD method);
__declspec(dllimport) BOOL   SetEndOfFile(HANDLE h);
__declspec(dllimport) BOOL   CreateDirectoryA(const char *path, void *sa);
__declspec(dllimport) BOOL   DeleteFileA(const char *path);
__declspec(dllimport) BOOL   MoveFileExA(const char *src, const char *dst, DWORD flags);
__declspec(dllimport) void  *VirtualAlloc(void *addr, size_t sz, DWORD type, DWORD prot);
__declspec(dllimport) BOOL   VirtualFree(void *addr, size_t sz, DWORD type);
__declspec(dllimport) char  *GetCommandLineA(void);
__declspec(dllimport) void   Sleep(DWORD ms);
__declspec(dllimport) void   ExitProcess(DWORD code);

/* ---------- Helpers ---------- */

static HANDLE g_out = NULL;
static int    g_quiet_rpc = 0;

static void u_memzero(void *p, size_t n) { uint8_t *b = (uint8_t *)p; for (size_t i = 0; i < n; ++i) b[i] = 0; }
static void u_memcpy(void *d, const void *s, size_t n) { uint8_t *a = (uint8_t *)d; const uint8_t *b = (const uint8_t *)s; for (size_t i = 0; i < n; ++i) a[i] = b[i]; }
static size_t u_strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static int u_strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (int)(uint8_t)*a - (int)(uint8_t)*b; }

static void put_str(const char *s) {
    DWORD w = 0;
    WriteFile(g_out, s, (DWORD)u_strlen(s), &w, NULL);
}

static void put_ch(char c) {
    DWORD w = 0;
    WriteFile(g_out, &c, 1, &w, NULL);
}

static void put_hex(uint64_t v, unsigned digits) {
    static const char hx[] = "0123456789ABCDEF";
    char buf[20];
    for (unsigned i = 0; i < digits && i < 16u; ++i)
        buf[i] = hx[(v >> ((digits - 1u - i) * 4u)) & 0xFu];
    DWORD w = 0;
    WriteFile(g_out, buf, digits, &w, NULL);
}

static void put_dec(int64_t v) {
    char buf[24];
    unsigned n = 0;
    uint64_t u;
    if (v < 0) { put_ch('-'); u = (uint64_t)(-v); }
    else u = (uint64_t)v;
    if (u == 0) { put_ch('0'); return; }
    while (u > 0 && n < sizeof(buf)) { buf[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n > 0) put_ch(buf[--n]);
}

static uint32_t parse_u32(const char *s) {
    uint32_t v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        while (*s) {
            uint32_t d = 0;
            if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
            else if (*s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
            else if (*s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
            else break;
            v = (v << 4) | d;
            s++;
        }
    } else {
        while (*s >= '0' && *s <= '9') { v = v * 10u + (uint32_t)(*s - '0'); s++; }
    }
    return v;
}

static void fmt_uuid(const uint8_t u[16], char out[40]) {
    /* RFC4122 big-endian bytes -> %08x-%04x-%04x-%02x%02x%02x%02x%02x%02x%02x%02x (MiTEE .ta naming has NO hyphen before last 12 hex!) */
    static const char hx[] = "0123456789abcdef";
    int pos = 0;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8) out[pos++] = '-';
        out[pos++] = hx[(u[i] >> 4) & 0xF];
        out[pos++] = hx[u[i] & 0xF];
    }
    out[pos] = '\0';
}

static int parse_uuid_str(const char *s, uint8_t out[16]) {
    int bi = 0;
    int hi = -1;
    while (*s && bi < 16) {
        char c = *s++;
        if (c == '-') continue;
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return -1;
        if (hi < 0) hi = d;
        else { out[bi++] = (uint8_t)((hi << 4) | d); hi = -1; }
    }
    return (bi == 16 && hi < 0) ? 0 : -1;
}

/* ---------- Driver IOCTL Wrappers ---------- */

static HANDLE open_drv(void) {
    HANDLE h = CreateFileA(O1TEE_WIN32_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        put_str("ERROR: cannot open \\\\.\\O1Tee err="); put_dec((int64_t)GetLastError()); put_str("\r\n");
    }
    return h;
}

static int drv_shm_alloc(HANDLE h, uint32_t kind, uint32_t size, O1TEE_SHM_ALLOC_DATA *out) {
    u_memzero(out, sizeof(*out));
    out->kind = kind;
    out->size = size;
    DWORD ret = 0;
    if (!DeviceIoControl(h, IOCTL_O1TEE_SHM_ALLOC, out, sizeof(*out), out, sizeof(*out), &ret, NULL))
        return -1;
    return out->status;
}

static void drv_shm_free(HANDLE h, uint32_t shm_id) {
    O1TEE_SHM_FREE_DATA fd = { shm_id, 0 };
    DWORD ret = 0;
    DeviceIoControl(h, IOCTL_O1TEE_SHM_FREE, &fd, sizeof(fd), NULL, 0, &ret, NULL);
}

static int drv_shm_write(HANDLE h, uint32_t shm_id, uint32_t offset, const void *data, uint32_t len) {
    /* Chunk writes in 256 KiB blocks so METHOD_BUFFERED stays fast & safe */
    uint32_t chunk_max = 256u * 1024u;
    uint8_t *tmp = (uint8_t *)VirtualAlloc(NULL, sizeof(O1TEE_SHM_RW_HDR) + chunk_max, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!tmp) return -1;
    uint32_t done = 0;
    int rc = 0;
    while (done < len) {
        uint32_t n = len - done;
        if (n > chunk_max) n = chunk_max;
        O1TEE_SHM_RW_HDR *hdr = (O1TEE_SHM_RW_HDR *)tmp;
        hdr->shm_id = shm_id;
        hdr->offset = offset + done;
        hdr->length = n;
        hdr->status = 0;
        u_memcpy(tmp + sizeof(O1TEE_SHM_RW_HDR), (const uint8_t *)data + done, n);
        DWORD ret = 0;
        if (!DeviceIoControl(h, IOCTL_O1TEE_SHM_WRITE, tmp, sizeof(O1TEE_SHM_RW_HDR) + n,
                             tmp, sizeof(O1TEE_SHM_RW_HDR), &ret, NULL) || hdr->status != 0) {
            rc = hdr->status ? hdr->status : -2;
            break;
        }
        done += n;
    }
    VirtualFree(tmp, 0, MEM_RELEASE);
    return rc;
}

static int drv_shm_read(HANDLE h, uint32_t shm_id, uint32_t offset, void *data, uint32_t len) {
    uint32_t chunk_max = 256u * 1024u;
    uint8_t *tmp = (uint8_t *)VirtualAlloc(NULL, sizeof(O1TEE_SHM_RW_HDR) + chunk_max, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!tmp) return -1;
    uint32_t done = 0;
    int rc = 0;
    while (done < len) {
        uint32_t n = len - done;
        if (n > chunk_max) n = chunk_max;
        O1TEE_SHM_RW_HDR *hdr = (O1TEE_SHM_RW_HDR *)tmp;
        hdr->shm_id = shm_id;
        hdr->offset = offset + done;
        hdr->length = n;
        hdr->status = 0;
        DWORD ret = 0;
        if (!DeviceIoControl(h, IOCTL_O1TEE_SHM_READ, tmp, sizeof(O1TEE_SHM_RW_HDR),
                             tmp, sizeof(O1TEE_SHM_RW_HDR) + n, &ret, NULL) || hdr->status != 0) {
            rc = hdr->status ? hdr->status : -2;
            break;
        }
        u_memcpy((uint8_t *)data + done, tmp + sizeof(O1TEE_SHM_RW_HDR), n);
        done += n;
    }
    VirtualFree(tmp, 0, MEM_RELEASE);
    return rc;
}

/* ---------- Embedded Supplicant (LOAD_TA + REE FS + RPMB stub) ---------- */

#define MAX_OPEN_FILES 32u
static HANDLE g_sfs_handles[MAX_OPEN_FILES];

static void build_path(char *dst, const char *dir, const char *rel) {
    size_t n = 0;
    while (dir[n]) { dst[n] = dir[n]; n++; }
    if (n > 0 && dst[n - 1] != '\\' && dst[n - 1] != '/') dst[n++] = '\\';
    while (*rel == '/' || *rel == '\\') rel++;
    while (*rel) {
        dst[n++] = (*rel == '/') ? '\\' : *rel;
        rel++;
    }
    dst[n] = '\0';
}

/* Look up shm_id and byte offset from a TMEM/FMEM param via IOCTL_O1TEE_SHM_FIND */
static uint32_t shm_resolve_param(HANDLE drv, const O1TEE_MSG_PARAM *p, uint32_t *off_out) {
    if (off_out) *off_out = 0u;
    uint64_t attr = p->attr & 0xFFu;
    O1TEE_SHM_ALLOC_DATA ad;
    u_memzero(&ad, sizeof(ad));
    ad.cookie = p->c;
    if (attr == OPTEE_MSG_ATTR_TYPE_TMEM_INPUT ||
        attr == OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT ||
        attr == OPTEE_MSG_ATTR_TYPE_TMEM_INOUT) {
        ad.pa_or_handle = p->a;
    }
    DWORD ret = 0;
    if (DeviceIoControl(drv, IOCTL_O1TEE_SHM_FIND, &ad, sizeof(ad), &ad, sizeof(ad), &ret, NULL) && ad.status == 0) {
        if (off_out) {
            if (attr == OPTEE_MSG_ATTR_TYPE_TMEM_INPUT ||
                attr == OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT ||
                attr == OPTEE_MSG_ATTR_TYPE_TMEM_INOUT) {
                if (p->a >= ad.pa_or_handle && p->a - ad.pa_or_handle < 0x400000ULL)
                    *off_out = (uint32_t)(p->a - ad.pa_or_handle);
            } else if (attr == OPTEE_MSG_ATTR_TYPE_FMEM_INPUT ||
                       attr == OPTEE_MSG_ATTR_TYPE_FMEM_OUTPUT ||
                       attr == OPTEE_MSG_ATTR_TYPE_FMEM_INOUT) {
                *off_out = (uint32_t)p->a;
            }
        }
        return ad.shm_id;
    }
    if (attr == OPTEE_MSG_ATTR_TYPE_TMEM_INPUT ||
        attr == OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT ||
        attr == OPTEE_MSG_ATTR_TYPE_TMEM_INOUT) {
        if ((p->c & 0xFFFF0000ULL) == 0x53540000ULL)
            return (uint32_t)(p->c & 0xFFFFu);
    }
    return 0u;
}

/*
 * Handle userspace RPCs:
 *   cmd == 0 (LOAD_TA):
 *     param[0] = VALUE_INPUT: a = uuid[0..7], b = uuid[8..15]
 *     param[1] = TMEM_OUTPUT or FMEM_OUTPUT: buffer for TA image (or size==0 to query size!)
 *   cmd == 2 (OPTEE_MSG_RPC_CMD_FS):
 *     param[0] = VALUE_INPUT: a = fs_cmd (0=OPEN,1=CREATE,2=CLOSE,3=READ,4=WRITE,5=TRUNC,6=REMOVE,7=RENAME)
 */
static void handle_userspace_rpc(HANDLE drv, const char *ta_dir, const char *sfs_dir, O1TEE_MSG_ARG *arg)
{
    if (!g_quiet_rpc) {
        put_str("  [RPC] cmd="); put_dec(arg->cmd);
        put_str(" nparams="); put_dec(arg->num_params); put_str("\r\n");
    }

    if (arg->cmd == OPTEE_MSG_RPC_CMD_LOAD_TA) {
        uint8_t uuid[16];
        u_memcpy(uuid,     &arg->params[0].a, 8);
        u_memcpy(uuid + 8, &arg->params[0].b, 8);
        char uname[40];
        fmt_uuid(uuid, uname);
        char path[260];
        build_path(path, ta_dir, uname);
        size_t plen = u_strlen(path);
        path[plen] = '.'; path[plen+1] = 't'; path[plen+2] = 'a'; path[plen+3] = '\0';

        if (!g_quiet_rpc) {
            put_str("  [LOAD_TA] "); put_str(path);
            put_str(" p1.attr="); put_hex(arg->params[1].attr, 4);
            put_str(" p1.sz="); put_dec((int64_t)arg->params[1].b);
            put_str(" p1.c="); put_hex(arg->params[1].c, 16); put_str("\r\n");
        }

        HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) {
            if (!g_quiet_rpc) put_str("  [LOAD_TA] NOT FOUND!\r\n");
            arg->ret = 0xFFFF0008u; /* TEE_ERROR_ITEM_NOT_FOUND */
            return;
        }
        DWORD fsz = GetFileSize(f, NULL);
        if (fsz == INVALID_FILE_SIZE) {
            CloseHandle(f);
            arg->ret = 0xFFFF0000u;
            return;
        }

        uint64_t buf_sz = arg->params[1].b;
        uint64_t p1_attr = arg->params[1].attr & 0xFFu;
        uint64_t file_off = (arg->num_params >= 3u) ? arg->params[2].a : 0ULL;
        put_str("  [LOAD_TA] off="); put_dec((int64_t)file_off);
        put_str(" fsz="); put_dec((int64_t)fsz); put_str("\r\n");

        /* Verified in tee_supp.s (0x9cb0-0x9ce0): MiTEE LOAD_TA supports 3-param chunked reads
         * (param[2].a = byte offset). Only treat as size query when buffer is NULL or buf_sz == 0! */
        if (p1_attr == 0u || buf_sz == 0ULL ||
            (p1_attr == OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT && arg->params[1].a == 0ULL)) {
            CloseHandle(f);
            arg->params[1].b = (uint64_t)fsz;
            arg->ret = 0u; /* TEE_SUCCESS -> TEE will SHM_ALLOC chunk/full and call LOAD_TA again */
            put_str("  [LOAD_TA] size query -> "); put_dec((int64_t)fsz); put_str(" bytes\r\n");
            return;
        }

        if (file_off >= (uint64_t)fsz) {
            CloseHandle(f);
            arg->params[1].b = 0ULL;
            arg->ret = 0u;
            return;
        }
        uint64_t remain = (uint64_t)fsz - file_off;
        DWORD to_read = (DWORD)((buf_sz < remain) ? buf_sz : remain);

        uint8_t *ta_buf = (uint8_t *)VirtualAlloc(NULL, to_read, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!ta_buf) { CloseHandle(f); arg->ret = 0xFFFF000Cu; return; }
        int32_t hi_off = (int32_t)(file_off >> 32);
        SetFilePointer(f, (int32_t)(file_off & 0xFFFFFFFFULL), &hi_off, FILE_BEGIN);
        DWORD rd = 0;
        BOOL ok = ReadFile(f, ta_buf, to_read, &rd, NULL);
        CloseHandle(f);
        if (!ok || rd == 0u) {
            VirtualFree(ta_buf, 0, MEM_RELEASE);
            arg->ret = 0xFFFF0000u;
            return;
        }

        uint32_t soff = 0u;
        uint32_t sid = shm_resolve_param(drv, &arg->params[1], &soff);
        int wrc = drv_shm_write(drv, sid, soff, ta_buf, rd);
        VirtualFree(ta_buf, 0, MEM_RELEASE);
        if (wrc != 0) {
            put_str("  [LOAD_TA] shm_write FAILED rc="); put_dec(wrc); put_str("\r\n");
            arg->ret = 0xFFFF0000u;
            return;
        }
        arg->params[1].b = (uint64_t)rd;
        arg->ret = 0u;
        put_str("  [LOAD_TA] OK wrote "); put_dec((int64_t)rd);
        put_str(" bytes @ off="); put_dec((int64_t)file_off); put_str("\r\n");
        return;
    }

    if (arg->cmd == OPTEE_MSG_RPC_CMD_FS) {
        uint32_t fcmd = (uint32_t)arg->params[0].a;
        if (!g_quiet_rpc) {
            put_str("  [REE_FS] fcmd="); put_dec(fcmd);
            put_str(" b="); put_hex(arg->params[0].b, 8);
            put_str(" c="); put_hex(arg->params[0].c, 8); put_str("\r\n");
        }

        CreateDirectoryA(sfs_dir, NULL);

        if (fcmd == 0u || fcmd == 1u) { /* OPEN (0) / CREATE (1) */
            uint32_t soff = 0u;
            uint32_t sid = shm_resolve_param(drv, &arg->params[1], &soff);
            uint32_t nlen = (uint32_t)arg->params[1].b;
            char fname[260];
            if (nlen >= sizeof(fname)) nlen = sizeof(fname) - 1u;
            u_memzero(fname, sizeof(fname));
            if (drv_shm_read(drv, sid, soff, fname, nlen) != 0) {
                arg->ret = 0xFFFF0006u;
                return;
            }
            fname[nlen] = '\0';
            char full[300];
            build_path(full, sfs_dir, fname);
            if (!g_quiet_rpc) {
                put_str(fcmd == 0u ? "  [REE_FS] OPEN " : "  [REE_FS] CREATE ");
                put_str(full); put_str(" soff="); put_dec(soff); put_str("\r\n");
            }

            DWORD disp = (fcmd == 1u) ? CREATE_ALWAYS : OPEN_EXISTING;
            HANDLE fh = CreateFileA(full, GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, disp, FILE_ATTRIBUTE_NORMAL, NULL);
            if (fh == INVALID_HANDLE_VALUE) {
                arg->ret = (fcmd == 0u) ? 0xFFFF0008u : 0xFFFF0000u;
                return;
            }
            uint32_t fd = 0u;
            for (uint32_t i = 1u; i < MAX_OPEN_FILES; ++i) {
                if (!g_sfs_handles[i]) { g_sfs_handles[i] = fh; fd = i; break; }
            }
            if (fd == 0u) { CloseHandle(fh); arg->ret = 0xFFFF000Cu; return; }
            arg->params[2].a = (uint64_t)fd;
            arg->ret = 0u;
            return;
        } else if (fcmd == 2u) { /* CLOSE */
            uint32_t fd = (uint32_t)arg->params[0].b;
            if (fd > 0u && fd < MAX_OPEN_FILES && g_sfs_handles[fd]) {
                CloseHandle(g_sfs_handles[fd]);
                g_sfs_handles[fd] = NULL;
            }
            arg->ret = 0u;
            return;
        } else if (fcmd == 3u) { /* READ: b=fd, c=offset, param[1]=buf */
            uint32_t fd  = (uint32_t)arg->params[0].b;
            int32_t  off = (int32_t)arg->params[0].c;
            uint32_t soff = 0u;
            uint32_t sid = shm_resolve_param(drv, &arg->params[1], &soff);
            uint32_t len = (uint32_t)arg->params[1].b;
            if (fd == 0u || fd >= MAX_OPEN_FILES || !g_sfs_handles[fd]) { arg->ret = 0xFFFF0006u; return; }
            uint8_t *tmp = (uint8_t *)VirtualAlloc(NULL, len ? len : 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!tmp) { arg->ret = 0xFFFF000Cu; return; }
            SetFilePointer(g_sfs_handles[fd], off, NULL, FILE_BEGIN);
            DWORD rd = 0;
            BOOL ok = ReadFile(g_sfs_handles[fd], tmp, len, &rd, NULL);
            if (ok && rd > 0u) drv_shm_write(drv, sid, soff, tmp, rd);
            VirtualFree(tmp, 0, MEM_RELEASE);
            if (!g_quiet_rpc) {
                put_str("  [REE_FS] READ fd="); put_dec(fd); put_str(" off="); put_dec(off);
                put_str(" req="); put_dec(len); put_str(" got="); put_dec((int64_t)rd);
                put_str(" soff="); put_dec(soff); put_str("\r\n");
            }
            arg->params[1].b = (uint64_t)rd;
            arg->ret = ok ? 0u : 0xFFFF0000u;
            return;
        } else if (fcmd == 4u || fcmd == 12u) { /* WRITE (4) / WRITE+FSYNC (12): b=fd, c=offset, param[1]=buf */
            uint32_t fd  = (uint32_t)arg->params[0].b;
            int32_t  off = (int32_t)arg->params[0].c;
            uint32_t soff = 0u;
            uint32_t sid = shm_resolve_param(drv, &arg->params[1], &soff);
            uint32_t len = (uint32_t)arg->params[1].b;
            if (fd == 0u || fd >= MAX_OPEN_FILES || !g_sfs_handles[fd]) { arg->ret = 0xFFFF0006u; return; }
            uint8_t *tmp = (uint8_t *)VirtualAlloc(NULL, len ? len : 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!tmp) { arg->ret = 0xFFFF000Cu; return; }
            int rrc = drv_shm_read(drv, sid, soff, tmp, len);
            DWORD wr = 0;
            BOOL ok = (rrc == 0);
            if (ok) {
                SetFilePointer(g_sfs_handles[fd], off, NULL, FILE_BEGIN);
                ok = WriteFile(g_sfs_handles[fd], tmp, len, &wr, NULL);
            }
            VirtualFree(tmp, 0, MEM_RELEASE);
            if (!g_quiet_rpc) {
                put_str("  [REE_FS] WRITE fd="); put_dec(fd); put_str(" off="); put_dec(off);
                put_str(" len="); put_dec(len); put_str(" wr="); put_dec((int64_t)wr);
                put_str(" soff="); put_dec(soff); put_str(" ok="); put_dec(ok ? 1 : 0); put_str("\r\n");
            }
            arg->ret = ok ? 0u : 0xFFFF0000u;
            return;
        } else if (fcmd == 11u) { /* FSYNC: b=fd */
            arg->ret = 0u;
            return;
        } else if (fcmd == 5u) { /* TRUNCATE: b=fd, c=len */
            uint32_t fd  = (uint32_t)arg->params[0].b;
            int32_t  len = (int32_t)arg->params[0].c;
            if (fd > 0u && fd < MAX_OPEN_FILES && g_sfs_handles[fd]) {
                SetFilePointer(g_sfs_handles[fd], len, NULL, FILE_BEGIN);
                SetEndOfFile(g_sfs_handles[fd]);
                arg->ret = 0u;
            } else {
                arg->ret = 0xFFFF0006u;
            }
            return;
        } else if (fcmd == 6u) { /* REMOVE: param[1]=name */
            uint32_t soff = 0u;
            uint32_t sid = shm_resolve_param(drv, &arg->params[1], &soff);
            uint32_t nlen = (uint32_t)arg->params[1].b;
            char fname[260];
            if (nlen >= sizeof(fname)) nlen = sizeof(fname) - 1u;
            u_memzero(fname, sizeof(fname));
            if (drv_shm_read(drv, sid, soff, fname, nlen) == 0) {
                char full[300];
                build_path(full, sfs_dir, fname);
                BOOL ok = DeleteFileA(full);
                if (!g_quiet_rpc) {
                    put_str("  [REE_FS] REMOVE "); put_str(full);
                    put_str(" ok="); put_dec(ok ? 1 : 0);
                    if (!ok) { put_str(" err="); put_dec((int64_t)GetLastError()); }
                    put_str("\r\n");
                }
                arg->ret = ok ? 0u : 0xFFFF0008u;
            } else {
                arg->ret = 0xFFFF0006u;
            }
            return;
        } else if (fcmd == 7u) { /* RENAME: param[1]=old, param[2]=new */
            char f1[260], f2[260], p1[300], p2[300];
            u_memzero(f1, sizeof(f1)); u_memzero(f2, sizeof(f2));
            uint32_t l1 = (uint32_t)arg->params[1].b; if (l1 >= sizeof(f1)) l1 = sizeof(f1)-1u;
            uint32_t l2 = (uint32_t)arg->params[2].b; if (l2 >= sizeof(f2)) l2 = sizeof(f2)-1u;
            uint32_t s1 = 0u, s2 = 0u;
            uint32_t id1 = shm_resolve_param(drv, &arg->params[1], &s1);
            uint32_t id2 = shm_resolve_param(drv, &arg->params[2], &s2);
            drv_shm_read(drv, id1, s1, f1, l1);
            drv_shm_read(drv, id2, s2, f2, l2);
            build_path(p1, sfs_dir, f1);
            build_path(p2, sfs_dir, f2);
            arg->ret = MoveFileExA(p1, p2, 1u) ? 0u : 0xFFFF0008u;
            return;
        }
        arg->ret = 0xFFFF000Au; /* NOT_SUPPORTED */
        return;
    }

    if (arg->cmd == OPTEE_MSG_RPC_CMD_RPMB) {
        put_str("  [RPMB] stub -> returning ITEM_NOT_FOUND (no UFS write)\r\n");
        arg->ret = 0xFFFF0008u;
        return;
    }

    put_str("  [RPC] unhandled cmd="); put_dec(arg->cmd); put_str("\r\n");
    arg->ret = 0xFFFF000Au;
}

static int run_tee_call_limit(HANDLE drv, const char *ta_dir, const char *sfs_dir, O1TEE_CALL_DATA *cd, uint32_t max_user_rpcs)
{
    DWORD ret = 0;
    if (!DeviceIoControl(drv, IOCTL_O1TEE_CALL_START, cd, sizeof(*cd), cd, sizeof(*cd), &ret, NULL)) {
        put_str("CALL_START ioctl failed err="); put_dec((int64_t)GetLastError()); put_str("\r\n");
        return -1;
    }
    uint32_t user_rpcs = 0u;
    while (cd->state == O1TEE_CALL_RPC_PENDING) {
        user_rpcs++;
        if (max_user_rpcs > 0u && user_rpcs > max_user_rpcs) {
            put_str("  [STEP] reached max_user_rpcs="); put_dec(max_user_rpcs);
            put_str(" -> returning TEE_ERROR_CANCEL (0xFFFF0002)\r\n");
            cd->arg.ret = 0xFFFF0002u; /* TEE_ERROR_CANCEL */
        } else {
            handle_userspace_rpc(drv, ta_dir, sfs_dir, &cd->arg);
        }
        if (!DeviceIoControl(drv, IOCTL_O1TEE_CALL_RESUME, cd, sizeof(*cd), cd, sizeof(*cd), &ret, NULL)) {
            put_str("CALL_RESUME ioctl failed err="); put_dec((int64_t)GetLastError()); put_str("\r\n");
            return -2;
        }
    }
    return (cd->state == O1TEE_CALL_DONE) ? 0 : cd->err;
}

static int run_tee_call(HANDLE drv, const char *ta_dir, const char *sfs_dir, O1TEE_CALL_DATA *cd)
{
    return run_tee_call_limit(drv, ta_dir, sfs_dir, cd, 0u);
}

/* ---------- High-Level Commands ---------- */

static int cmd_probe(HANDLE drv, uint32_t cpu) {
    O1TEE_PROBE_DATA pd;
    u_memzero(&pd, sizeof(pd));
    pd.cpu_index = cpu;
    DWORD ret = 0;
    if (!DeviceIoControl(drv, IOCTL_O1TEE_PROBE, &pd, sizeof(pd), &pd, sizeof(pd), &ret, NULL)) {
        put_str("IOCTL_O1TEE_PROBE failed err="); put_dec((int64_t)GetLastError()); put_str("\r\n");
        return 1;
    }
    put_str("PROBE stage="); put_dec(pd.probe_stage);
    put_str(" err="); put_dec(pd.probe_err);
    put_str(" ffa_ver=0x"); put_hex(pd.ffa_version, 8);
    put_str(" host=0x"); put_hex(pd.host_id, 4);
    put_str(" sp=0x"); put_hex(pd.mitee_sp_id, 4); put_str("\r\n");
    put_str("  shm_pa=0x"); put_hex(pd.shm_pa, 12);
    put_str(" shm_sz=0x"); put_hex(pd.shm_size, 8);
    put_str(" cache="); put_dec((int64_t)pd.shm_cache_attr); put_str("\r\n");
    put_str("  mq_pa=0x"); put_hex(pd.mq_pa, 12);
    put_str(" tx_pa=0x"); put_hex(pd.tx_pa, 12);
    put_str(" rx_pa=0x"); put_hex(pd.rx_pa, 12); put_str("\r\n");
    return (pd.probe_err == 0) ? 0 : 1;
}

static int cmd_fp_hw(HANDLE drv, uint32_t op, uint32_t arg0) {
    O1TEE_FP_HW_DATA hw;
    u_memzero(&hw, sizeof(hw));
    hw.op = op;
    hw.arg0 = arg0;
    DWORD ret = 0;
    if (!DeviceIoControl(drv, IOCTL_O1TEE_FP_HW, &hw, sizeof(hw), &hw, sizeof(hw), &ret, NULL)) {
        put_str("IOCTL_O1TEE_FP_HW failed err="); put_dec((int64_t)GetLastError()); put_str("\r\n");
        return 1;
    }
    put_str("FP_HW op="); put_dec(op);
    put_str(" rc="); put_dec(hw.status);
    put_str(" hldo7_en="); put_dec(hw.hldo7_en);
    put_str(" irq="); put_dec(hw.irq_level);
    put_str(" rst="); put_dec(hw.rst_level);
    if (hw.extra0 || hw.extra1) {
        put_str(" ex0=0x"); put_hex(hw.extra0, 16);
        put_str(" ex1=0x"); put_hex(hw.extra1, 16);
    }
    put_str("\r\n");
    return hw.status;
}

static int open_ta_session_probe(HANDLE drv, const char *ta_dir, const char *sfs_dir,
                              const uint8_t ta_uuid[16], uint32_t max_user_rpcs, uint32_t init_task_id,
                              uint32_t ca_hdr_val, uint32_t ca_b_override, uint32_t *sess_out) {
    static const char ca_path[] = "/vendor/bin/hw/mfp-daemon";

    O1TEE_SHM_ALLOC_DATA m_shm, p_shm;
    if (drv_shm_alloc(drv, O1TEE_SHM_STATIC, 64, &m_shm) != 0) { put_str("meta shm alloc failed\r\n"); return -1; }
    if (drv_shm_alloc(drv, O1TEE_SHM_STATIC, 256, &p_shm) != 0) { drv_shm_free(drv, m_shm.shm_id); return -2; }

    uint8_t meta[36];
    u_memzero(meta, sizeof(meta));
    u_memcpy(meta, ta_uuid, 16);
    /* client_uuid = 0, clnt_login = 0 (TEEC_LOGIN_PUBLIC) */
    /* OS4 mitee.ko metadata_to_msg_param layout for params[1]:
     *   [0..7]   uint64_t hash_len (0 when no CA hash, or 0x41 followed by 65-byte hash)
     *   [8..]    ca_path bytes (total params[1].b = 8 + strlen(ca_path)) */
    uint32_t ca_len = (uint32_t)u_strlen(ca_path);
    uint8_t ca_buf[144];
    u_memzero(ca_buf, sizeof(ca_buf));
    uint32_t hdr = ca_hdr_val; /* default 0 -> hash_len = 0 */
    ca_buf[0] = (uint8_t)(hdr & 0xFFu);
    ca_buf[1] = (uint8_t)((hdr >> 8) & 0xFFu);
    ca_buf[2] = (uint8_t)((hdr >> 16) & 0xFFu);
    ca_buf[3] = (uint8_t)((hdr >> 24) & 0xFFu);
    u_memcpy(ca_buf + 8u, ca_path, ca_len);
    uint32_t ca_total = (ca_b_override != 0u) ? ca_b_override : (8u + ca_len);

    drv_shm_write(drv, m_shm.shm_id, 0, meta, 36);
    drv_shm_write(drv, p_shm.shm_id, 0, ca_buf, sizeof(ca_buf));

    O1TEE_CALL_DATA cd;
    u_memzero(&cd, sizeof(cd));
    cd.task_id = init_task_id;
    cd.arg.cmd = OPTEE_MSG_CMD_OPEN_SESSION;
    cd.arg.num_params = 2u;
    cd.arg.params[0].attr = OPTEE_MSG_ATTR_TYPE_TMEM_INPUT | OPTEE_MSG_ATTR_META;
    cd.arg.params[0].a    = m_shm.pa_or_handle;
    cd.arg.params[0].b    = 36ULL;
    cd.arg.params[0].c    = m_shm.cookie;

    cd.arg.params[1].attr = OPTEE_MSG_ATTR_TYPE_TMEM_INPUT | OPTEE_MSG_ATTR_META;
    cd.arg.params[1].a    = p_shm.pa_or_handle;
    cd.arg.params[1].b    = (uint64_t)ca_total;
    cd.arg.params[1].c    = p_shm.cookie;

    int rc = run_tee_call_limit(drv, ta_dir, sfs_dir, &cd, max_user_rpcs);
    drv_shm_free(drv, m_shm.shm_id);
    drv_shm_free(drv, p_shm.shm_id);

    put_str("OPEN_SESSION rc="); put_dec(rc);
    put_str(" tee_ret=0x"); put_hex(cd.arg.ret, 8);
    put_str(" origin="); put_dec(cd.arg.ret_origin);
    put_str(" session=0x"); put_hex(cd.arg.session, 8);
    put_str(" rpcs="); put_dec(cd.rpc_count); put_str("\r\n");

    if (rc == 0 && cd.arg.ret == 0u) {
        if (sess_out) *sess_out = cd.arg.session;
        return 0;
    }
    return -3;
}

static int open_ta_session_ex(HANDLE drv, const char *ta_dir, const char *sfs_dir,
                              const uint8_t ta_uuid[16], uint32_t max_user_rpcs, uint32_t init_task_id, uint32_t *sess_out) {
    return open_ta_session_probe(drv, ta_dir, sfs_dir, ta_uuid, max_user_rpcs, init_task_id, 0u, 0u, sess_out);
}

static int open_ta_session(HANDLE drv, const char *ta_dir, const char *sfs_dir,
                           const uint8_t ta_uuid[16], uint32_t max_user_rpcs, uint32_t *sess_out) {
    return open_ta_session_ex(drv, ta_dir, sfs_dir, ta_uuid, max_user_rpcs, 0u, sess_out);
}

static int open_goodix_session(HANDLE drv, const char *ta_dir, const char *sfs_dir, uint32_t *sess_out) {
    /* Goodix TA UUID: 7b30b820-a9ea-11e5-b1780002a5d5c51b -> RFC4122 big-endian bytes */
    static const uint8_t gf_uuid[16] = {
        0x7b, 0x30, 0xb8, 0x20, 0xa9, 0xea, 0x11, 0xe5,
        0xb1, 0x78, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b
    };
    return open_ta_session(drv, ta_dir, sfs_dir, gf_uuid, 0u, sess_out);
}

static int close_ta_session(HANDLE drv, const char *ta_dir, const char *sfs_dir, uint32_t session) {
    O1TEE_CALL_DATA cd;
    u_memzero(&cd, sizeof(cd));
    cd.arg.cmd        = OPTEE_MSG_CMD_CLOSE_SESSION;
    cd.arg.session    = session;
    cd.arg.num_params = 0u;
    int rc = run_tee_call(drv, ta_dir, sfs_dir, &cd);
    put_str("CLOSE_SESSION sess=0x"); put_hex(session, 8);
    put_str(" rc="); put_dec(rc);
    put_str(" tee_ret=0x"); put_hex(cd.arg.ret, 8); put_str("\r\n");
    return rc;
}

static int gf_invoke_ex(HANDLE drv, const char *ta_dir, const char *sfs_dir,
                        uint32_t session, uint32_t func, uint32_t cmd_id,
                        void *buf, uint32_t buf_len, uint32_t *gf_err_out)
{
    O1TEE_SHM_ALLOC_DATA b_shm;
    if (drv_shm_alloc(drv, O1TEE_SHM_STATIC, buf_len, &b_shm) != 0) return -1;
    drv_shm_write(drv, b_shm.shm_id, 0, buf, buf_len);

    O1TEE_CALL_DATA cd;
    u_memzero(&cd, sizeof(cd));
    cd.arg.cmd        = OPTEE_MSG_CMD_INVOKE_COMMAND;
    cd.arg.func       = func; /* 1 = normal, 3 = test */
    cd.arg.session    = session;
    cd.arg.num_params = 4u;

    /* Match libgf_ca.so 0x0537:
     * param[0] = TMEM_INOUT (buffer, len)
     * param[1] = VALUE_INOUT (a = cmd_id, b = out gf_err)
     * param[2] = TMEM_INPUT (NULL, 0)
     * param[3] = NONE
     */
    cd.arg.params[0].attr = OPTEE_MSG_ATTR_TYPE_TMEM_INOUT;
    cd.arg.params[0].a    = b_shm.pa_or_handle;
    cd.arg.params[0].b    = (uint64_t)buf_len;
    cd.arg.params[0].c    = b_shm.cookie;

    cd.arg.params[1].attr = OPTEE_MSG_ATTR_TYPE_VALUE_INOUT;
    cd.arg.params[1].a    = (uint64_t)cmd_id;
    cd.arg.params[1].b    = 0ULL;

    cd.arg.params[2].attr = OPTEE_MSG_ATTR_TYPE_TMEM_INPUT;
    cd.arg.params[2].a    = 0ULL;
    cd.arg.params[2].b    = 0ULL;
    cd.arg.params[2].c    = 0ULL;

    cd.arg.params[3].attr = OPTEE_MSG_ATTR_TYPE_NONE;

    int rc = run_tee_call(drv, ta_dir, sfs_dir, &cd);
    if (rc == 0) {
        drv_shm_read(drv, b_shm.shm_id, 0, buf, buf_len);
    }
    drv_shm_free(drv, b_shm.shm_id);

    uint32_t gf_err = (uint32_t)cd.arg.params[1].b;
    if (gf_err_out) *gf_err_out = gf_err;
    put_str("GF_INVOKE func="); put_dec(func);
    put_str(" cmd="); put_dec(cmd_id);
    put_str(" rc="); put_dec(rc);
    put_str(" tee_ret=0x"); put_hex(cd.arg.ret, 8);
    put_str(" gf_err="); put_dec(gf_err);
    put_str(" rpcs="); put_dec(cd.rpc_count); put_str("\r\n");
    return (rc == 0 && cd.arg.ret == 0u) ? 0 : -2;
}

static int gf_invoke(HANDLE drv, const char *ta_dir, const char *sfs_dir,
                     uint32_t session, uint32_t cmd_id, void *buf, uint32_t buf_len, uint32_t *gf_err_out)
{
    return gf_invoke_ex(drv, ta_dir, sfs_dir, session, 1u, cmd_id, buf, buf_len, gf_err_out);
}

/* ---------- Goodix Milan Interactive Helpers (enum / enroll / verify / remove) ---------- */

static uint8_t g_gf_irq_buf[0xD058];

static const char *gf_err_name(uint32_t e) {
    switch (e) {
    case 0:    return "GF_SUCCESS";
    case 1003: return "BAD_PARAMS";
    case 1004: return "NO_SPACE";
    case 1005: return "REACH_FINGERS_UPLIMIT";
    case 1006: return "NOT_MATCH";
    case 1007: return "CANCELED";
    case 1008: return "TIMEOUT";
    case 1009: return "PREPROCESS_FAILED";
    case 1011: return "ACQUIRED_PARTIAL";
    case 1012: return "ACQUIRED_IMAGER_DIRTY";
    case 1013: return "DUPLICATE_FINGER";
    case 1045: return "DUPLICATE_AREA";
    case 1052: return "INVALID_FINGER_PRESS";
    case 1054: return "BIO_ASSAY_FAIL";
    case 1055: return "INVALID_HAT_VERSION";
    case 1056: return "INVALID_CHALLENGE";
    case 1057: return "UNTRUSTED_ENROLL";
    case 1064: return "MATCH_FAIL_AND_RETRY";
    case 1065: return "FINGER_NOT_LEAVE";
    case 1094: return "TOO_FAST";
    case 1101: return "ALGO_DIRTY_FINGER";
    case 1102: return "PREPROCESS_FAIL_AND_RETRY";
    case 1110: return "ALGO_PALM_DETECT";
    case 1117: return "TOO_SLOW";
    case 1119: return "ALGO_FAKE";
    default:   return "OTHER";
    }
}

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint64_t rd_u64(const uint8_t *p) {
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}
static void wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
static void wr_u64(uint8_t *p, uint64_t v) {
    wr_u32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr_u32(p + 4, (uint32_t)(v >> 32));
}

static int fp_read_irq_pin(HANDLE drv) {
    O1TEE_FP_HW_DATA hw;
    u_memzero(&hw, sizeof(hw));
    hw.op = O1TEE_FP_READ_IRQ;
    DWORD ret = 0;
    if (!DeviceIoControl(drv, IOCTL_O1TEE_FP_HW, &hw, sizeof(hw), &hw, sizeof(hw), &ret, NULL))
        return -1;
    return (hw.irq_level != 0u) ? 1 : 0;
}

static void print_irq_mask(uint32_t m) {
    put_str("0x"); put_hex(m, 4); put_str("[");
    int first = 1;
    if (m & (1u << 0))  { if (!first) put_str("|"); put_str("RESET"); first = 0; }
    if (m & (1u << 1))  { if (!first) put_str("|"); put_str("FDT_DOWN"); first = 0; }
    if (m & (1u << 2))  { if (!first) put_str("|"); put_str("FDT_UP"); first = 0; }
    if (m & (1u << 7))  { if (!first) put_str("|"); put_str("IMAGE"); first = 0; }
    if (m & (1u << 11)) { if (!first) put_str("|"); put_str("FW_ERR"); first = 0; }
    if (m & (1u << 14)) { if (!first) put_str("|"); put_str("UPDATE_BASE"); first = 0; }
    if (first) put_str("NONE");
    put_str("]");
}

static int gf_handle_irq_once(HANDLE drv, const char *ta_dir, const char *sfs_dir,
                              uint32_t session, uint32_t *out_irq_type, uint32_t *out_op,
                              uint32_t *out_gid, uint32_t *out_fid, uint16_t *out_rem, uint32_t *out_gfe)
{
    u_memzero(g_gf_irq_buf, sizeof(g_gf_irq_buf));
    wr_u32(g_gf_irq_buf + 0x8C, 1u);          /* step = 1 */
    wr_u32(g_gf_irq_buf + 0x9C, 0x200u);      /* 512 */
    wr_u32(g_gf_irq_buf + 0x2B9, 0x02000000u);/* unaligned header matching libgf_hal.so 0x40448 */

    uint32_t gfe = 0;
    int rc = gf_invoke(drv, ta_dir, sfs_dir, session, 1016u, g_gf_irq_buf, sizeof(g_gf_irq_buf), &gfe);
    if (rc != 0) return rc;

    /* Multi-step IRQ loop matching hal_milan_irq (0x405d8..0x4069c & 0x40a78..0x40aa8):
     * - step == 4 or 5 -> re-invoke GF_CMD_IRQ
     * - (irq_type & FDT_DOWN) && step == 2 -> immediately re-invoke GF_CMD_IRQ to capture IMAGE!
     */
    int did_step2 = 0;
    for (int iter = 0; iter < 6 && gfe == 0u; ++iter) {
        uint32_t cur_step = rd_u32(g_gf_irq_buf + 0x8C);
        uint32_t cur_it   = rd_u32(g_gf_irq_buf + 0x60);
        if (cur_step == 4u || cur_step == 5u) {
            rc = gf_invoke(drv, ta_dir, sfs_dir, session, 1016u, g_gf_irq_buf, sizeof(g_gf_irq_buf), &gfe);
            if (rc != 0) return rc;
            continue;
        }
        if ((cur_it & (1u << 1)) && cur_step == 2u && !did_step2) {
            did_step2 = 1;
            put_str("  [FDT_DOWN] step=2 -> capturing fingerprint image...\r\n");
            rc = gf_invoke(drv, ta_dir, sfs_dir, session, 1016u, g_gf_irq_buf, sizeof(g_gf_irq_buf), &gfe);
            if (rc != 0) return rc;
            continue;
        }
        break;
    }

    /* Match-fail-and-retry loop (gf_err == 1064 / 0x428) matching hal_irq_disp 0x40ca0..0x40d44 */
    for (int retry = 0; retry < 5 && gfe == 1064u; ++retry) {
        wr_u32(g_gf_irq_buf + 0x8C, 2u);
        wr_u32(g_gf_irq_buf + 0x90, 0u);
        rc = gf_invoke(drv, ta_dir, sfs_dir, session, 1016u, g_gf_irq_buf, sizeof(g_gf_irq_buf), &gfe);
        if (rc != 0) return rc;
    }

    uint32_t irq_type = rd_u32(g_gf_irq_buf + 0x60);
    uint32_t op       = rd_u32(g_gf_irq_buf + 0x64);
    uint32_t gid      = rd_u32(g_gf_irq_buf + 0x74);
    uint32_t fid      = rd_u32(g_gf_irq_buf + 0x78);
    uint16_t rem      = rd_u16(g_gf_irq_buf + 0x7C);

    put_str("  IRQ_EVT type="); print_irq_mask(irq_type);
    put_str(" op="); put_dec(op);
    put_str(" gfe="); put_dec(gfe); put_str("("); put_str(gf_err_name(gfe)); put_str(")");
    put_str(" gid="); put_dec(gid);
    put_str(" fid=0x"); put_hex(fid, 8);
    put_str(" rem="); put_dec(rem);
    put_str(" step="); put_dec(rd_u32(g_gf_irq_buf + 0x8C));
    put_str("\r\n");

    if (out_irq_type) *out_irq_type = irq_type;
    if (out_op)       *out_op = op;
    if (out_gid)      *out_gid = gid;
    if (out_fid)      *out_fid = fid;
    if (out_rem)      *out_rem = rem;
    if (out_gfe)      *out_gfe = gfe;
    return 0;
}

static int read_file_exact(const char *dir, const char *name, void *dst, uint32_t want_sz) {
    char full[320];
    build_path(full, dir, name);
    HANDLE fh = CreateFileA(full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh == INVALID_HANDLE_VALUE) {
        put_str("  [MODEL] missing file: "); put_str(full); put_str("\r\n");
        return -1;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(fh, dst, want_sz, &got, NULL);
    CloseHandle(fh);
    if (!ok || got != want_sz) {
        put_str("  [MODEL] short read "); put_str(name); put_str(" got="); put_dec(got); put_str("\r\n");
        return -2;
    }
    return 0;
}

static int gf_transport_model_buf(HANDLE drv, const char *ta_dir, const char *sfs_dir,
                                  uint32_t session, const uint8_t *model_buf)
{
    /* Match hal_milan_init_model+0x3c4 (0x3dda0):
     * 5 chunks via GF_CMD_TRANSPORT_DATA (1113), total 0x2490FC -> dispatches GF_CMD_INIT_MODEL (1111)
     */
    const uint32_t total_sz = 0x2490FCu;
    const uint32_t chunk_sz = 0x7CF9Cu;
    const uint32_t last_sz  = 0x5528Cu; /* 4 * 0x7CF9C + 0x5528C = 0x2490FC */
    const uint32_t pkt_sz   = 0x7D008u; /* 0x60 + 0x7CF9C + 0x0C */

    uint8_t *pkt = (uint8_t *)VirtualAlloc(NULL, pkt_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!pkt) return -1;

    int rc = 0;
    for (uint32_t idx = 0; idx < 5u; ++idx) {
        u_memzero(pkt, pkt_sz);
        uint32_t n = (idx == 4u) ? last_sz : chunk_sz;
        u_memcpy(pkt + 0x60, model_buf + idx * chunk_sz, n);
        pkt[0x7CFFCu] = (uint8_t)idx;
        wr_u32(pkt + 0x7D000u, total_sz);
        wr_u32(pkt + 0x7D004u, 1111u); /* GF_CMD_INIT_MODEL */

        uint32_t gfe = 0;
        rc = gf_invoke(drv, ta_dir, sfs_dir, session, 1113u, pkt, pkt_sz, &gfe);
        if (rc != 0 || gfe != 0u) {
            put_str("  [MODEL] chunk "); put_dec(idx); put_str(" failed rc="); put_dec(rc);
            put_str(" gfe="); put_dec(gfe); put_str("\r\n");
            rc = -2;
            break;
        }
    }
    VirtualFree(pkt, 0, MEM_RELEASE);
    return rc;
}

static int gf_init_models(HANDLE drv, const char *ta_dir, const char *sfs_dir,
                          uint32_t session, const uint8_t *det_buf)
{
    uint32_t chip_type    = rd_u32(det_buf + 0x60 + 0x00);
    uint32_t support_palm = rd_u32(det_buf + 0x60 + 0x174);
    uint8_t  support_asp  = det_buf[0x60 + 0x195];
    uint8_t  asp_cap_b    = det_buf[0x60 + 0x1A5];
    put_str("  [MODEL] chip_type=0x"); put_hex(chip_type, 2);
    put_str(" support_asp="); put_dec(support_asp);
    put_str(" asp_cap_b="); put_dec(asp_cap_b);
    put_str(" support_palm="); put_dec(support_palm); put_str("\r\n");

    const uint32_t total_sz = 0x2490FCu;
    uint8_t *mbuf = (uint8_t *)VirtualAlloc(NULL, total_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mbuf) return -1;

    int rc = 0;
    if (support_asp) {
        u_memzero(mbuf, total_sz);
        const char *f1 = asp_cap_b ? "gf_asp_b_1.bin" : "gf_asp_a_1.bin";
        const char *f2 = asp_cap_b ? "gf_asp_b_2.bin" : "gf_asp_a_2.bin";
        put_str("  [MODEL] uploading ASP model ("); put_str(f1); put_str(" + "); put_str(f2); put_str(")...\r\n");
        if (read_file_exact(ta_dir, f1, mbuf + 0x64u, 0xC11E8u) == 0 &&
            read_file_exact(ta_dir, f2, mbuf + 0x1248B0u, 0x124848u) == 0) {
            wr_u32(mbuf + 0x1248ACu, 0xC11E8u);
            wr_u32(mbuf + 0x2490F8u, 0x124848u);
            rc = gf_transport_model_buf(drv, ta_dir, sfs_dir, session, mbuf);
        } else {
            rc = -2;
        }
    }

    if (rc == 0 && support_palm && chip_type == 0x2Eu) {
        u_memzero(mbuf, total_sz);
        put_str("  [MODEL] uploading Palm model (gf_palm_2e.bin)...\r\n");
        if (read_file_exact(ta_dir, "gf_palm_2e.bin", mbuf + 0x64u, 0x48C88u) == 0) {
            wr_u32(mbuf + 0x60u, 1u);
            wr_u32(mbuf + 0x124FE4u, 0x12322u); /* 0x1248AC + 0x738 */
            rc = gf_transport_model_buf(drv, ta_dir, sfs_dir, session, mbuf);
        } else {
            rc = -3;
        }
    }

    VirtualFree(mbuf, 0, MEM_RELEASE);
    return rc;
}

static int gf_session_boot(HANDLE drv, const char *ta_dir, const char *sfs_dir, uint32_t *sess_out) {
    g_quiet_rpc = 1;
    int rc = cmd_probe(drv, 2u);
    if (rc != 0) return rc;

    cmd_fp_hw(drv, O1TEE_FP_POWER_ON, 0);
    cmd_fp_hw(drv, O1TEE_FP_PINCTRL_INIT, 0);
    cmd_fp_hw(drv, O1TEE_FP_RESET, 60);

    uint32_t sess = 0;
    rc = open_goodix_session(drv, ta_dir, sfs_dir, &sess);
    if (rc != 0) return rc;

    uint32_t gfe = 0;
    /* 1. GF_CMD_DETECT_SENSOR (1000) */
    uint8_t det_buf[0x210];
    u_memzero(det_buf, sizeof(det_buf));
    det_buf[520] = 4u;
    rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1000u, det_buf, sizeof(det_buf), &gfe);
    if (rc != 0 || gfe != 0u) { close_ta_session(drv, ta_dir, sfs_dir, sess); return -10; }

    /* 2. GF_CMD_INIT (1001) */
    uint8_t init_buf[0x158];
    u_memzero(init_buf, sizeof(init_buf));
    rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1001u, init_buf, sizeof(init_buf), &gfe);
    if (rc != 0 || gfe != 0u) { close_ta_session(drv, ta_dir, sfs_dir, sess); return -11; }
    put_str("  [INIT] row="); put_dec(rd_u32(init_buf + 0x64));
    put_str(" col="); put_dec(rd_u32(init_buf + 0x68));
    put_str(" nav_row="); put_dec(rd_u32(init_buf + 0x74));
    put_str(" nav_col="); put_dec(rd_u32(init_buf + 0x78)); put_str("\r\n");

    /* 2.5. hal_milan_init_model: upload ASP + Palm models via GF_CMD_TRANSPORT_DATA (1113 -> 1111) */
    rc = gf_init_models(drv, ta_dir, sfs_dir, sess, det_buf);
    if (rc != 0) {
        put_str("  WARN: gf_init_models failed rc="); put_dec(rc); put_str("\r\n");
    }

    /* 3. GF_CMD_INIT_FINISHED (1005) */
    uint8_t fin_buf[0x68];
    u_memzero(fin_buf, sizeof(fin_buf));
    rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1005u, fin_buf, sizeof(fin_buf), &gfe);
    if (rc != 0 || gfe != 0u) { close_ta_session(drv, ta_dir, sfs_dir, sess); return -12; }

    /* 4. GF_CMD_SET_ACTIVE_GROUP (1014): group_id=0, path="/data/vendor/fpc" */
    uint8_t grp_buf[0x264];
    u_memzero(grp_buf, sizeof(grp_buf));
    wr_u32(grp_buf + 0x60, 0u);
    static const char grp_path[] = "/data/vendor/fpc";
    u_memcpy(grp_buf + 0x64, grp_path, sizeof(grp_path));
    rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1014u, grp_buf, sizeof(grp_buf), &gfe);
    if (rc != 0 || gfe != 0u) {
        put_str("  WARN: SET_ACTIVE_GROUP failed gfe="); put_dec(gfe); put_str("\r\n");
    }

    /* Drain any pending reset IRQ if GPIO_005 is already asserted */
    for (int d = 0; d < 3; ++d) {
        int lv = fp_read_irq_pin(drv);
        if (lv <= 0) break;
        put_str("  [BOOT] draining pending IRQ (GPIO5=1)...\r\n");
        uint32_t it = 0;
        if (gf_handle_irq_once(drv, ta_dir, sfs_dir, sess, &it, NULL, NULL, NULL, NULL, NULL) != 0) break;
        if (it == 0u) break;
        Sleep(20);
    }

    *sess_out = sess;
    return 0;
}

static int cmd_gf_enum(HANDLE drv, const char *ta_dir, const char *sfs_dir) {
    uint32_t sess = 0;
    int rc = gf_session_boot(drv, ta_dir, sfs_dir, &sess);
    if (rc != 0) return rc;

    uint8_t ebuf[0xB4];
    u_memzero(ebuf, sizeof(ebuf));
    uint32_t gfe = 0;
    rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1015u, ebuf, sizeof(ebuf), &gfe);
    if (rc == 0 && gfe == 0u) {
        uint32_t cnt = rd_u32(ebuf + 0x60);
        put_str("ENUMERATE count="); put_dec(cnt); put_str("\r\n");
        for (uint32_t i = 0; i < cnt && i < 10u; ++i) {
            uint32_t g = rd_u32(ebuf + 0x64 + i * 4u);
            uint32_t f = rd_u32(ebuf + 0x8C + i * 4u);
            put_str("  ["); put_dec(i); put_str("] group_id="); put_dec(g);
            put_str(" finger_id=0x"); put_hex(f, 8);
            put_str(" ("); put_dec(f); put_str(")\r\n");
        }
    }
    put_str("IRQ pin after enum: "); put_dec(fp_read_irq_pin(drv)); put_str("\r\n");
    close_ta_session(drv, ta_dir, sfs_dir, sess);
    return (rc == 0 && gfe == 0u) ? 0 : 1;
}

static int cmd_gf_remove(HANDLE drv, const char *ta_dir, const char *sfs_dir, uint32_t finger_id, int untrusted) {
    uint32_t sess = 0;
    int rc = gf_session_boot(drv, ta_dir, sfs_dir, &sess);
    if (rc != 0) return rc;

    uint32_t gfe = 0;
    if (untrusted) {
        uint8_t buf[0x60];
        u_memzero(buf, sizeof(buf));
        rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1062u, buf, sizeof(buf), &gfe);
    } else {
        uint8_t buf[0xC0];
        u_memzero(buf, sizeof(buf));
        wr_u32(buf + 0x60, 0u);        /* group_id = 0 */
        wr_u32(buf + 0x64, finger_id); /* finger_id (0 = all in group? or specific) */
        rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1013u, buf, sizeof(buf), &gfe);
    }
    close_ta_session(drv, ta_dir, sfs_dir, sess);
    return (rc == 0 && gfe == 0u) ? 0 : 1;
}

static int cmd_gf_enroll(HANDLE drv, const char *ta_dir, const char *sfs_dir, uint32_t timeout_sec, int force_untrusted) {
    uint32_t sess = 0;
    int rc = gf_session_boot(drv, ta_dir, sfs_dir, &sess);
    if (rc != 0) return rc;

    uint32_t gfe = 0;
    int used_untrusted = 0;

    if (!force_untrusted) {
        /* Try standard PRE_ENROLL + ENROLL first; fall back to TEST_UNTRUSTED_ENROLL if HAT is rejected */
        uint8_t pre_buf[0x68];
        u_memzero(pre_buf, sizeof(pre_buf));
        rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1006u, pre_buf, sizeof(pre_buf), &gfe);
        uint64_t challenge = rd_u64(pre_buf + 0x60);
        put_str("PRE_ENROLL challenge=0x"); put_hex(challenge, 16); put_str("\r\n");

        if (rc == 0 && gfe == 0u) {
            uint8_t enr_buf[0xB0];
            u_memzero(enr_buf, sizeof(enr_buf));
            wr_u32(enr_buf + 0x60, 0u); /* group_id = 0 */
            /* Minimal hw_auth_token_t at +0x6A: version=0, challenge at +0x6B */
            wr_u64(enr_buf + 0x6B, challenge);
            rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1007u, enr_buf, sizeof(enr_buf), &gfe);
            if (rc == 0 && (gfe == 1055u || gfe == 1056u || gfe == 1057u || gfe == 1003u)) {
                put_str("  Standard ENROLL requires Keymaster HAT ("); put_str(gf_err_name(gfe));
                put_str("), switching to GF_CMD_TEST_UNTRUSTED_ENROLL (1060)...\r\n");
                force_untrusted = 1;
            }
        } else {
            force_untrusted = 1;
        }
    }

    if (force_untrusted) {
        uint8_t ubuf[0x60];
        u_memzero(ubuf, sizeof(ubuf));
        rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1060u, ubuf, sizeof(ubuf), &gfe);
        used_untrusted = 1;
    }

    if (rc != 0 || gfe != 0u) {
        put_str("ENROLL start failed rc="); put_dec(rc);
        put_str(" gfe="); put_dec(gfe); put_str("("); put_str(gf_err_name(gfe)); put_str(")\r\n");
        close_ta_session(drv, ta_dir, sfs_dir, sess);
        return 1;
    }

    put_str("\r\n========================================================\r\n");
    put_str("  ENROLL ACTIVE (mode="); put_str(used_untrusted ? "UNTRUSTED_1060" : "STD_1007");
    put_str(") - Place and lift your finger on the power button!\r\n");
    put_str("  Waiting up to "); put_dec(timeout_sec); put_str(" seconds...\r\n");
    put_str("========================================================\r\n");

    uint32_t max_polls = timeout_sec * 50u; /* 20ms per poll */
    int enrolled_ok = 0;
    uint32_t last_gid = 0, last_fid = 0;
    int zero_irq_streak = 0;

    for (uint32_t p = 0; p < max_polls; ++p) {
        int lv = fp_read_irq_pin(drv);
        if (lv > 0) {
            uint32_t it = 0, op = 0, gid = 0, fid = 0, igfe = 0;
            uint16_t rem = 0xFFFFu;
            if (gf_handle_irq_once(drv, ta_dir, sfs_dir, sess, &it, &op, &gid, &fid, &rem, &igfe) != 0)
                break;
            if (it == 0u) {
                zero_irq_streak++;
                if (zero_irq_streak >= 10) {
                    put_str("  [WARN] IRQ stayed high with irq_type=0, stopping.\r\n");
                    break;
                }
                Sleep(50);
                continue;
            }
            zero_irq_streak = 0;

            if ((it & (1u << 7)) && igfe == 0u) {
                last_gid = gid;
                last_fid = fid;
                put_str("  >>> CAPTURE OK! finger_id=0x"); put_hex(fid, 8);
                put_str(" samples_remaining="); put_dec(rem); put_str(" <<<\r\n");
                if (rem == 0u) {
                    enrolled_ok = 1;
                    break;
                }
            } else if ((it & (1u << 7)) && igfe != 0u) {
                put_str("  >>> CAPTURE HINT: "); put_str(gf_err_name(igfe));
                put_str(" ("); put_dec(igfe); put_str(") - lift & press again <<<\r\n");
            }
        }
        Sleep(20);
    }

    if (enrolled_ok) {
        put_str("\r\n>>> ENROLLMENT COMPLETE! Saving template (gid="); put_dec(last_gid);
        put_str(" fid=0x"); put_hex(last_fid, 8); put_str(")... <<<\r\n");
        uint8_t save_buf[0x6C];
        u_memzero(save_buf, sizeof(save_buf));
        wr_u32(save_buf + 0x60, last_gid);
        wr_u32(save_buf + 0x64, last_fid);
        gf_invoke(drv, ta_dir, sfs_dir, sess, 1012u, save_buf, sizeof(save_buf), &gfe);

        if (!used_untrusted) {
            uint8_t post_buf[0x60];
            u_memzero(post_buf, sizeof(post_buf));
            gf_invoke(drv, ta_dir, sfs_dir, sess, 1008u, post_buf, sizeof(post_buf), &gfe);
        }
    } else {
        put_str("\r\n>>> ENROLLMENT TIMEOUT / CANCELLED <<<\r\n");
        uint8_t cbuf[0x60];
        u_memzero(cbuf, sizeof(cbuf));
        gf_invoke_ex(drv, ta_dir, sfs_dir, sess, used_untrusted ? 3u : 1u,
                     used_untrusted ? 1066u : 1009u, cbuf, sizeof(cbuf), &gfe);
    }

    close_ta_session(drv, ta_dir, sfs_dir, sess);
    return enrolled_ok ? 0 : 1;
}

static int cmd_gf_verify(HANDLE drv, const char *ta_dir, const char *sfs_dir, uint32_t timeout_sec, int untrusted) {
    uint32_t sess = 0;
    int rc = gf_session_boot(drv, ta_dir, sfs_dir, &sess);
    if (rc != 0) return rc;

    uint32_t gfe = 0;
    uint8_t abuf[0x78];
    u_memzero(abuf, sizeof(abuf));
    wr_u32(abuf + 0x60, 0u);  /* group_id = 0 */
    wr_u64(abuf + 0x68, 0ULL);/* op_id = 0 */
    if (untrusted) {
        rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1061u, abuf, sizeof(abuf), &gfe);
    } else {
        wr_u32(abuf + 0x70, 0xFFFFFFFFu); /* screen_state = -1 */
        rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1010u, abuf, sizeof(abuf), &gfe);
    }

    if (rc != 0 || gfe != 0u) {
        put_str("AUTHENTICATE start failed rc="); put_dec(rc);
        put_str(" gfe="); put_dec(gfe); put_str("("); put_str(gf_err_name(gfe)); put_str(")\r\n");
        close_ta_session(drv, ta_dir, sfs_dir, sess);
        return 1;
    }

    put_str("\r\n========================================================\r\n");
    put_str("  VERIFY ACTIVE (mode="); put_str(untrusted ? "UNTRUSTED_1061" : "STD_1010");
    put_str(") - Touch your finger to the power button!\r\n");
    put_str("  Waiting up to "); put_dec(timeout_sec); put_str(" seconds...\r\n");
    put_str("========================================================\r\n");

    uint32_t max_polls = timeout_sec * 50u;
    int matched = 0;
    int zero_irq_streak = 0;

    for (uint32_t p = 0; p < max_polls; ++p) {
        int lv = fp_read_irq_pin(drv);
        if (lv > 0) {
            uint32_t it = 0, op = 0, gid = 0, fid = 0, igfe = 0;
            uint16_t rem = 0;
            if (gf_handle_irq_once(drv, ta_dir, sfs_dir, sess, &it, &op, &gid, &fid, &rem, &igfe) != 0)
                break;
            if (it == 0u) {
                zero_irq_streak++;
                if (zero_irq_streak >= 10) break;
                Sleep(50);
                continue;
            }
            zero_irq_streak = 0;

            if (it & (1u << 7)) {
                if (igfe == 0u) {
                    put_str("\r\n  >>> FINGERPRINT MATCHED! group_id="); put_dec(gid);
                    put_str(" finger_id=0x"); put_hex(fid, 8); put_str(" <<<\r\n");
                    /* GF_CMD_AUTHENTICATE_FINISH (1086) */
                    uint8_t afbuf[0xEC];
                    u_memzero(afbuf, sizeof(afbuf));
                    wr_u32(afbuf + 0x64, op);
                    wr_u32(afbuf + 0x68, it);
                    wr_u32(afbuf + 0x6C, gid);
                    wr_u32(afbuf + 0x70, fid);
                    gf_invoke(drv, ta_dir, sfs_dir, sess, 1086u, afbuf, sizeof(afbuf), &gfe);
                    matched = 1;
                    break;
                } else if (igfe == 1006u) {
                    put_str("  >>> NOT MATCH (wrong finger) - try again! <<<\r\n");
                } else {
                    put_str("  >>> VERIFY HINT: "); put_str(gf_err_name(igfe));
                    put_str(" ("); put_dec(igfe); put_str(") <<<\r\n");
                }
            }
        }
        Sleep(20);
    }

    if (!matched) {
        put_str("\r\n>>> VERIFY TIMEOUT / NO MATCH <<<\r\n");
        uint8_t cbuf[0x60];
        u_memzero(cbuf, sizeof(cbuf));
        gf_invoke_ex(drv, ta_dir, sfs_dir, sess, untrusted ? 3u : 1u,
                     untrusted ? 1066u : 1009u, cbuf, sizeof(cbuf), &gfe);
    }

    close_ta_session(drv, ta_dir, sfs_dir, sess);
    return matched ? 0 : 1;
}

static int cmd_gf_demo(HANDLE drv, const char *ta_dir, const char *sfs_dir, uint32_t target_caps) {
    uint32_t sess = 0;
    int rc = gf_session_boot(drv, ta_dir, sfs_dir, &sess);
    if (rc != 0) return rc;

    uint32_t gfe = 0;
    uint8_t ubuf[0x60];
    u_memzero(ubuf, sizeof(ubuf));
    rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1060u, ubuf, sizeof(ubuf), &gfe);
    if (rc != 0 || gfe != 0u) {
        put_str("DEMO: UNTRUSTED_ENROLL failed gfe="); put_dec(gfe); put_str("\r\n");
        close_ta_session(drv, ta_dir, sfs_dir, sess);
        return 1;
    }

    put_str("\r\n========================================================\r\n");
    put_str("  STEP 1/2: ENROLLING ("); put_dec(target_caps);
    put_str(" touches) - Tap & lift the SAME finger on power button!\r\n");
    put_str("========================================================\r\n");

    uint32_t caps = 0;
    uint32_t last_gid = 0, last_fid = 0;
    int zero_streak = 0;
    for (uint32_t p = 0; p < 60u * 50u && caps < target_caps; ++p) {
        if (fp_read_irq_pin(drv) > 0) {
            uint32_t it = 0, op = 0, gid = 0, fid = 0, igfe = 0;
            uint16_t rem = 0xFFFFu;
            if (gf_handle_irq_once(drv, ta_dir, sfs_dir, sess, &it, &op, &gid, &fid, &rem, &igfe) != 0)
                break;
            if (it == 0u) { if (++zero_streak >= 10) break; Sleep(50); continue; }
            zero_streak = 0;
            if ((it & (1u << 7)) && igfe == 0u) {
                caps++;
                last_gid = gid;
                last_fid = fid;
                put_str("  >>> ENROLL CAPTURE "); put_dec(caps); put_str("/"); put_dec(target_caps);
                put_str(" OK! fid=0x"); put_hex(fid, 8); put_str(" rem="); put_dec(rem); put_str(" <<<\r\n");
                if (caps == 1u) {
                    put_str("  irq_buf[0x60..0x9F]: ");
                    for (unsigned k = 0x60u; k < 0xA0u; ++k) put_hex(g_gf_irq_buf[k], 2);
                    put_str("\r\n");
                }
                if (rem == 0u) break;
            }
        }
        Sleep(20);
    }

    if (caps == 0u) {
        put_str("DEMO: no captures, cancelling.\r\n");
        u_memzero(ubuf, sizeof(ubuf));
        gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1066u, ubuf, sizeof(ubuf), &gfe);
        close_ta_session(drv, ta_dir, sfs_dir, sess);
        return 1;
    }

    /* Wait briefly for FDT_UP if finger still down */
    for (int w = 0; w < 40; ++w) {
        if (fp_read_irq_pin(drv) > 0) {
            uint32_t it = 0;
            gf_handle_irq_once(drv, ta_dir, sfs_dir, sess, &it, NULL, NULL, NULL, NULL, NULL);
            if (it & (1u << 2)) break;
        }
        Sleep(25);
    }

    /* Try GF_CMD_SAVE (1012) to see if TA persists untrusted template */
    uint8_t save_buf[0x6C];
    u_memzero(save_buf, sizeof(save_buf));
    wr_u32(save_buf + 0x60, last_gid);
    wr_u32(save_buf + 0x64, last_fid);
    gf_invoke(drv, ta_dir, sfs_dir, sess, 1012u, save_buf, sizeof(save_buf), &gfe);
    put_str("  SAVE(gid="); put_dec(last_gid); put_str(", fid=0x"); put_hex(last_fid, 8);
    put_str(") -> gfe="); put_dec(gfe); put_str("("); put_str(gf_err_name(gfe)); put_str(")\r\n");

    /* STEP 2/2: Immediately switch to TEST_UNTRUSTED_AUTHENTICATE (1061) in the SAME session! */
    uint8_t abuf[0x78];
    u_memzero(abuf, sizeof(abuf));
    wr_u32(abuf + 0x60, last_gid);
    wr_u64(abuf + 0x68, 0ULL);
    rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1061u, abuf, sizeof(abuf), &gfe);
    if (rc != 0 || gfe != 0u) {
        put_str("DEMO: UNTRUSTED_AUTHENTICATE failed gfe="); put_dec(gfe); put_str("\r\n");
        close_ta_session(drv, ta_dir, sfs_dir, sess);
        return 1;
    }

    put_str("\r\n========================================================\r\n");
    put_str("  STEP 2/2: VERIFY LIVE! Touch with ENROLLED finger (or another finger)!\r\n");
    put_str("  Waiting up to 25 seconds (exits on first MATCH or 3 tries)...\r\n");
    put_str("========================================================\r\n");

    int matched = 0;
    int tries = 0;
    zero_streak = 0;
    for (uint32_t p = 0; p < 25u * 50u && tries < 3; ++p) {
        if (fp_read_irq_pin(drv) > 0) {
            uint32_t it = 0, op = 0, gid = 0, fid = 0, igfe = 0;
            uint16_t rem = 0;
            if (gf_handle_irq_once(drv, ta_dir, sfs_dir, sess, &it, &op, &gid, &fid, &rem, &igfe) != 0)
                break;
            if (it == 0u) { if (++zero_streak >= 10) break; Sleep(50); continue; }
            zero_streak = 0;
            if (it & (1u << 7)) {
                tries++;
                if (igfe == 0u) {
                    put_str("\r\n  >>> *** FINGERPRINT MATCHED! *** gid="); put_dec(gid);
                    put_str(" fid=0x"); put_hex(fid, 8); put_str(" <<<\r\n");
                    matched = 1;
                    break;
                } else if (igfe == 1006u) {
                    put_str("  >>> NOT MATCH (different finger!) <<<\r\n");
                } else {
                    put_str("  >>> VERIFY RESULT: "); put_str(gf_err_name(igfe));
                    put_str(" ("); put_dec(igfe); put_str(") <<<\r\n");
                }
            }
        }
        Sleep(20);
    }

    u_memzero(ubuf, sizeof(ubuf));
    gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1066u, ubuf, sizeof(ubuf), &gfe);
    close_ta_session(drv, ta_dir, sfs_dir, sess);
    return matched ? 0 : 1;
}

static int cmd_gf_frr_probe(HANDLE drv, const char *ta_dir, const char *sfs_dir) {
    uint32_t sess = 0;
    int rc = gf_session_boot(drv, ta_dir, sfs_dir, &sess);
    if (rc != 0) return rc;

    uint32_t gfe = 0;
    /* 1. GF_CMD_TEST_FRR_FAR_INIT (1038), size 0xCB68 */
    uint8_t *ibuf = (uint8_t *)VirtualAlloc(NULL, 0xCB68u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (ibuf) {
        u_memzero(ibuf, 0xCB68u);
        wr_u32(ibuf + 0x70, 0u); /* group_id */
        wr_u32(ibuf + 0x78, 1u); /* safe_class */
        wr_u32(ibuf + 0x7C, 8u); /* template_count */
        rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1038u, ibuf, 0xCB68u, &gfe);
        put_str("  FRR_FAR_INIT -> rc="); put_dec(rc); put_str(" gfe="); put_dec(gfe); put_str("\r\n");
        VirtualFree(ibuf, 0, MEM_RELEASE);
    }

    /* 2. Try GF_CMD_TEST_FRR_FAR_RECORD_ENROLL (1040), size 0x60 */
    uint8_t rbuf[0x60];
    u_memzero(rbuf, sizeof(rbuf));
    rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1040u, rbuf, sizeof(rbuf), &gfe);
    put_str("  FRR_FAR_RECORD_ENROLL -> rc="); put_dec(rc); put_str(" gfe="); put_dec(gfe); put_str("\r\n");

    /* 3. Cancel FRR_FAR (1049), size 0x64 */
    uint8_t cbuf[0x64];
    u_memzero(cbuf, sizeof(cbuf));
    rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1049u, cbuf, sizeof(cbuf), &gfe);
    put_str("  FRR_FAR_CANCEL -> rc="); put_dec(rc); put_str(" gfe="); put_dec(gfe); put_str("\r\n");

    /* 4. Try GF_CMD_TEST_FRR_FAR_PLAY_ENROLL (1044), size 0x15268 (with dummy 8-bit image token 0x2bd) */
    uint8_t *pbuf = (uint8_t *)VirtualAlloc(NULL, 0x15268u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (pbuf) {
        u_memzero(pbuf, 0x15268u);
        for (uint32_t i = 0; i < 6000u; ++i) pbuf[0x2D68u + i] = (uint8_t)((i * 37u) & 0xFFu);
        wr_u32(pbuf + 0x43E8u, 0x2BDu); /* 701 = 8-bit preprocessed image */
        rc = gf_invoke_ex(drv, ta_dir, sfs_dir, sess, 3u, 1044u, pbuf, 0x15268u, &gfe);
        put_str("  FRR_FAR_PLAY_ENROLL(dummy) -> rc="); put_dec(rc);
        put_str(" gfe="); put_dec(gfe); put_str("("); put_str(gf_err_name(gfe)); put_str(")\r\n");
        VirtualFree(pbuf, 0, MEM_RELEASE);
    }

    close_ta_session(drv, ta_dir, sfs_dir, sess);
    return 0;
}

static char g_log_buf[8192];
static O1TEE_MEMLOG_DATA g_memlog_buf;

static void cmd_log(HANDLE drv) {
    u_memzero(g_log_buf, sizeof(g_log_buf));
    DWORD ret = 0;
    if (DeviceIoControl(drv, IOCTL_O1TEE_GET_LOG, NULL, 0, g_log_buf, sizeof(g_log_buf) - 1u, &ret, NULL)) {
        DWORD w = 0;
        WriteFile(g_out, g_log_buf, ret, &w, NULL);
    }
}

static int cmd_memlog_off(HANDLE drv, uint32_t cpu, uint64_t off, int use_off) {
    u_memzero(&g_memlog_buf, sizeof(g_memlog_buf));
    g_memlog_buf.cpu_index = cpu;
    if (use_off) {
        g_memlog_buf.pa = off;
        g_memlog_buf.size = 1ULL;
    }
    DWORD ret = 0;
    if (!DeviceIoControl(drv, IOCTL_O1TEE_MEMLOG, &g_memlog_buf, sizeof(g_memlog_buf),
                         &g_memlog_buf, sizeof(g_memlog_buf), &ret, NULL)) {
        put_str("IOCTL_O1TEE_MEMLOG failed err="); put_dec((int64_t)GetLastError()); put_str("\r\n");
        return 1;
    }
    if (!use_off) {
        put_str("MEMLOG err="); put_dec(g_memlog_buf.err);
        put_str(" pa=0x"); put_hex(g_memlog_buf.pa, 12);
        put_str(" sz=0x"); put_hex(g_memlog_buf.size, 8);
        put_str(" text_len="); put_dec(g_memlog_buf.text_len); put_str("\r\n");
        put_str("  hdr[0..7]:");
        for (unsigned i = 0; i < 8u; ++i) { put_str(" "); put_hex(g_memlog_buf.hdr[i], 8); }
        put_str("\r\n--- MITEE MEMLOG TAIL ---\r\n");
    }
    if (g_memlog_buf.text_len > 0u) {
        DWORD w = 0;
        WriteFile(g_out, g_memlog_buf.text, g_memlog_buf.text_len, &w, NULL);
    }
    if (!use_off) put_str("\r\n--- END MEMLOG ---\r\n");
    return (g_memlog_buf.err == 0) ? 0 : 1;
}

static int cmd_memlog(HANDLE drv, uint32_t cpu) {
    return cmd_memlog_off(drv, cpu, 0ULL, 0);
}

static int xsp1_call(HANDLE drv, uint64_t fid, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t out[5]) {
    O1TEE_RAW_FFA_DATA rf;
    u_memzero(&rf, sizeof(rf));
    rf.cpu_index = 0u;
    rf.sp_id = 0x8001u;
    rf.d[0] = fid;
    rf.d[1] = a1;
    rf.d[2] = a2;
    rf.d[3] = a3;
    rf.d[4] = 0ULL;
    DWORD ret = 0;
    if (!DeviceIoControl(drv, IOCTL_O1TEE_RAW_FFA, &rf, sizeof(rf), &rf, sizeof(rf), &ret, NULL))
        return -1;
    if (out) { for (int i = 0; i < 5; ++i) out[i] = rf.d[i]; }
    return rf.err;
}

static int cmd_fp_pins(HANDLE drv, uint32_t cs_func, int apply) {
    static const struct { uint32_t pin, func, cfg; } tbl[6] = {
        {   5u, 0u, (2u << 4) | (2u << 2) }, /* IRQ: GPIO, ds=2, pull-down */
        { 162u, 0u, (2u << 4) | (0u << 2) }, /* RST: GPIO, ds=2, bias-disable */
        { 163u, 1u, (1u << 4) | (0u << 2) }, /* SPI1_CLK: SPI1, ds=1, bias-disable */
        { 164u, 1u, (1u << 4) | (0u << 2) }, /* SPI1_MOSI: SPI1, ds=1, bias-disable */
        { 165u, 1u, (1u << 4) | (0u << 2) }, /* SPI1_MISO: SPI1, ds=1, bias-disable */
        { 166u, 1u, (1u << 4) | (0u << 2) }, /* SPI1_CS: func overridden by cs_func */
    };
    for (unsigned i = 0; i < 6u; ++i) {
        uint64_t r[5] = {0}, c[5] = {0};
        int rc1 = xsp1_call(drv, 0xC3001D02ULL, tbl[i].pin, 0, 0, r); /* IOC_FUNC_GET */
        int rc2 = xsp1_call(drv, 0xC3001D00ULL, tbl[i].pin, 0, 0, c); /* IOC_CFG_GET */
        put_str("PIN "); put_dec(tbl[i].pin);
        put_str(": FUNC rc="); put_dec(rc1); put_str(" d0="); put_hex(r[0], 4);
        put_str(" d1="); put_hex(r[1], 4); put_str(" d2=0x"); put_hex(r[2], 8);
        put_str(" | CFG rc="); put_dec(rc2); put_str(" d0="); put_hex(c[0], 4);
        put_str(" d1="); put_hex(c[1], 4); put_str(" d2=0x"); put_hex(c[2], 8); put_str("\r\n");

        if (apply) {
            uint32_t want_f = (tbl[i].pin == 166u) ? cs_func : tbl[i].func;
            uint32_t nf = ((uint32_t)r[2] & ~7u) | (want_f & 7u);
            uint32_t nc = ((uint32_t)c[2] & ~0xFFu) | (tbl[i].cfg & 0xFFu);
            uint64_t s1[5] = {0}, s2[5] = {0};
            int e1 = xsp1_call(drv, 0xC3001D03ULL, tbl[i].pin, nf, 0, s1);
            int e2 = xsp1_call(drv, 0xC3001D01ULL, tbl[i].pin, nc, 0, s2);
            put_str("  SET func="); put_dec(want_f); put_str(" (0x"); put_hex(nf, 8);
            put_str(") rc="); put_dec(e1); put_str("/d0="); put_hex(s1[0], 4);
            put_str(" cfg=0x"); put_hex(nc, 8);
            put_str(" rc="); put_dec(e2); put_str("/d0="); put_hex(s2[0], 4); put_str("\r\n");
        }
    }
    /* Also check hldo7 status & voltage via xsp1 */
    uint64_t v[5] = {0}, gv[5] = {0};
    int rcv = xsp1_call(drv, 0xC3001C02ULL, 0x23ULL, 0, 0, v);
    int rcgv = xsp1_call(drv, 0xC3001C04ULL, 0x23ULL, 0, 0, gv);
    put_str("HLDO7 IS_EN rc="); put_dec(rcv);
    put_str(" d0="); put_hex(v[0], 4); put_str(" d1="); put_hex(v[1], 8);
    put_str(" d2="); put_hex(v[2], 8);
    put_str(" | GET_VOLT rc="); put_dec(rcgv);
    put_str(" d0="); put_hex(gv[0], 4); put_str(" d1="); put_hex(gv[1], 8);
    put_str(" d2="); put_hex(gv[2], 8); put_str("\r\n");
    return 0;
}

static int cmd_ffa_features(HANDLE drv) {
    static const uint32_t ids[] = {
        0x1u,        /* NPI: Notification Pending Interrupt */
        0x2u,        /* SRI: Schedule Receiver Interrupt */
        0x3u,        /* MEI: Managed Exit Interrupt */
        0x8400006Fu, /* FFA_MSG_SEND_DIRECT_REQ_32 */
        0xC400006Fu, /* FFA_MSG_SEND_DIRECT_REQ_64 */
        0x84000072u, /* FFA_MEM_LEND_32 */
        0x84000073u, /* FFA_MEM_SHARE_32 */
        0x8400007Bu, /* FFA_MEM_FRAG_TX_32 */
    };
    static const char *names[] = {
        "NPI(0x1)", "SRI(0x2)", "MEI(0x3)",
        "DIRECT_REQ_32", "DIRECT_REQ_64", "MEM_LEND_32", "MEM_SHARE_32", "MEM_FRAG_TX_32"
    };
    for (unsigned i = 0; i < 8u; ++i) {
        O1TEE_FFA_FEAT_DATA ff;
        u_memzero(&ff, sizeof(ff));
        ff.feature_id = ids[i];
        DWORD ret = 0;
        if (DeviceIoControl(drv, IOCTL_O1TEE_FFA_FEATURES, &ff, sizeof(ff), &ff, sizeof(ff), &ret, NULL)) {
            put_str("FFA_FEAT "); put_str(names[i]);
            put_str(": x0=0x"); put_hex(ff.out_x0, 8);
            put_str(" x2=0x"); put_hex(ff.out_x2, 8);
            put_str(" (dec="); put_dec((int32_t)ff.out_x2);
            put_str(") x3=0x"); put_hex(ff.out_x3, 8); put_str("\r\n");
        }
    }
    return 0;
}

/* ---------- Argument Parser & Entry ---------- */

static int split_args(char *cmd, char *argv[], int max_args) {
    int argc = 0;
    char *p = cmd;
    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '"') {
            p++;
            argv[argc++] = p;
            while (*p && *p != '"') p++;
            if (*p) *p++ = '\0';
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = '\0';
        }
    }
    return argc;
}

void mainCRTStartup(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    char cmdline[1024];
    const char *raw = GetCommandLineA();
    size_t n = u_strlen(raw);
    if (n >= sizeof(cmdline)) n = sizeof(cmdline) - 1u;
    u_memcpy(cmdline, raw, n);
    cmdline[n] = '\0';

    char *argv[8];
    int argc = split_args(cmdline, argv, 8);
    if (argc < 2) {
        put_str("Usage: o1teectl <probe [cpu]|fp-power-on|fp-reset [ms]|fp-status|open-gf [ta_dir]|detect [ta_dir]|log>\r\n");
        ExitProcess(1);
    }

    HANDLE drv = open_drv();
    if (drv == INVALID_HANDLE_VALUE) ExitProcess(2);

    const char *sub = argv[1];
    const char *ta_dir  = (argc >= 3) ? argv[2] : "C:\\Windows\\O1Drivers\\o1tee_ta_os4";
    const char *sfs_dir = "C:\\Windows\\O1Drivers\\o1tee_sfs";
    int rc = 0;

    if (u_strcmp(sub, "probe") == 0) {
        uint32_t cpu = (argc >= 3) ? parse_u32(argv[2]) : 2u;
        rc = cmd_probe(drv, cpu);
    } else if (u_strcmp(sub, "open-dummy") == 0) {
        rc = cmd_probe(drv, 2u);
        if (rc == 0) {
            static const uint8_t zero_uuid[16] = {0};
            uint32_t sess = 0;
            uint32_t init_tid = (argc >= 3) ? (0xDEAD0000u | (parse_u32(argv[2]) & 0xFFFFu)) : 0u;
            uint32_t hdr_val = (argc >= 4) ? parse_u32(argv[3]) : 0u;
            uint32_t b_val   = (argc >= 5) ? parse_u32(argv[4]) : 0u;
            rc = open_ta_session_probe(drv, ta_dir, sfs_dir, zero_uuid, 1u, init_tid, hdr_val, b_val, &sess);
        }
    } else if (u_strcmp(sub, "close-dummy") == 0) {
        rc = cmd_probe(drv, 2u);
        if (rc == 0) {
            O1TEE_CALL_DATA cd;
            u_memzero(&cd, sizeof(cd));
            cd.arg.cmd        = OPTEE_MSG_CMD_CLOSE_SESSION;
            cd.arg.session    = 0x1234u;
            cd.arg.num_params = 0u;
            rc = run_tee_call(drv, ta_dir, sfs_dir, &cd);
            put_str("CLOSE_DUMMY rc="); put_dec(rc);
            put_str(" tee_ret=0x"); put_hex(cd.arg.ret, 8);
            put_str(" origin="); put_dec(cd.arg.ret_origin);
            put_str(" rpcs="); put_dec(cd.rpc_count); put_str("\r\n");
        }
    } else if (u_strcmp(sub, "fp-power-on") == 0) {
        rc = cmd_fp_hw(drv, O1TEE_FP_POWER_ON, 0);
        if (rc == 0) rc = cmd_fp_hw(drv, O1TEE_FP_PINCTRL_INIT, 0);
        if (rc == 0) rc = cmd_fp_hw(drv, O1TEE_FP_RESET, 20);
    } else if (u_strcmp(sub, "fp-reset") == 0) {
        uint32_t ms = (argc >= 3) ? parse_u32(argv[2]) : 20u;
        rc = cmd_fp_hw(drv, O1TEE_FP_RESET, ms);
    } else if (u_strcmp(sub, "fp-status") == 0) {
        rc = cmd_fp_hw(drv, O1TEE_FP_READ_IRQ, 0);
    } else if (u_strcmp(sub, "open-gf") == 0) {
        rc = cmd_probe(drv, 2u);
        if (rc == 0) {
            uint32_t sess = 0;
            rc = open_goodix_session(drv, ta_dir, sfs_dir, &sess);
        }
    } else if (u_strcmp(sub, "open-ta") == 0) {
        if (argc < 3) {
            put_str("Usage: o1teectl open-ta <uuid> [ta_dir]\r\n");
            rc = 1;
        } else {
            uint8_t u[16];
            if (parse_uuid_str(argv[2], u) != 0) {
                put_str("Invalid UUID\r\n");
                rc = 1;
            } else {
                const char *tdir = (argc >= 4) ? argv[3] : "C:\\Windows\\O1Drivers\\o1tee_ta";
                rc = cmd_probe(drv, 2u);
                if (rc == 0) {
                    uint32_t sess = 0;
                    rc = open_ta_session(drv, tdir, sfs_dir, u, 0u, &sess);
                }
            }
        }
    } else if (u_strcmp(sub, "step-gf") == 0) {
        uint32_t max_r = (argc >= 3) ? parse_u32(argv[2]) : 2u;
        const char *tdir = (argc >= 4) ? argv[3] : "C:\\Windows\\O1Drivers\\o1tee_ta";
        rc = cmd_probe(drv, 2u);
        if (rc == 0) {
            static const uint8_t gf_uuid[16] = {
                0x7b, 0x30, 0xb8, 0x20, 0xa9, 0xea, 0x11, 0xe5,
                0xb1, 0x78, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b
            };
            uint32_t sess = 0;
            rc = open_ta_session(drv, tdir, sfs_dir, gf_uuid, max_r, &sess);
        }
    } else if (u_strcmp(sub, "detect") == 0) {
        rc = cmd_probe(drv, 2u);
        if (rc == 0) {
            cmd_fp_hw(drv, O1TEE_FP_POWER_ON, 0);
            cmd_fp_hw(drv, O1TEE_FP_PINCTRL_INIT, 0);
            cmd_fp_hw(drv, O1TEE_FP_RESET, 60);
            uint32_t sess = 0;
            rc = open_goodix_session(drv, ta_dir, sfs_dir, &sess);
            if (rc == 0) {
                uint8_t det_buf[0x210];
                u_memzero(det_buf, sizeof(det_buf));
                det_buf[520] = 4u; /* retry/mode byte from libgf_hal.so 0x1c7a0 */
                uint32_t gfe = 0;
                rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1000u, det_buf, sizeof(det_buf), &gfe);
                if (rc == 0) {
                    put_str("DETECT_SENSOR hex[0..63]: ");
                    for (unsigned i = 0; i < 64u; ++i) put_hex(det_buf[i], 2);
                    put_str("\r\nDETECT_SENSOR hex[96..127]: ");
                    for (unsigned i = 96u; i < 128u; ++i) put_hex(det_buf[i], 2);
                    put_str("\r\n");
                    if (gfe == 0u) {
                        uint8_t init_buf[0x158];
                        u_memzero(init_buf, sizeof(init_buf));
                        gf_invoke(drv, ta_dir, sfs_dir, sess, 1001u, init_buf, sizeof(init_buf), &gfe);
                        put_str("INIT hex[0..63]: ");
                        for (unsigned i = 0; i < 64u; ++i) put_hex(init_buf[i], 2);
                        put_str("\r\n");
                    }
                }
                close_ta_session(drv, ta_dir, sfs_dir, sess);
            }
        }
    } else if (u_strcmp(sub, "close-range") == 0) {
        rc = cmd_probe(drv, 2u);
        if (rc == 0) {
            uint32_t s_lo = (argc >= 3) ? parse_u32(argv[2]) : 1u;
            uint32_t s_hi = (argc >= 4) ? parse_u32(argv[3]) : 12u;
            for (uint32_t s = s_lo; s <= s_hi; ++s)
                close_ta_session(drv, ta_dir, sfs_dir, s);
        }
    } else if (u_strcmp(sub, "log") == 0) {
        cmd_log(drv);
    } else if (u_strcmp(sub, "memlog") == 0) {
        uint32_t cpu = (argc >= 3) ? parse_u32(argv[2]) : 2u;
        if (argc >= 4) {
            uint64_t off = (uint64_t)parse_u32(argv[3]);
            rc = cmd_memlog_off(drv, cpu, off, 1);
        } else {
            rc = cmd_memlog(drv, cpu);
        }
    } else if (u_strcmp(sub, "fp-gpio") == 0) {
        uint32_t mode = (argc >= 3) ? parse_u32(argv[2]) : 2u;
        rc = cmd_fp_hw(drv, 6u, mode);
    } else if (u_strcmp(sub, "fp-power-off") == 0) {
        rc = cmd_fp_hw(drv, O1TEE_FP_POWER_OFF, 0);
    } else if (u_strcmp(sub, "fp-pins") == 0) {
        rc = cmd_probe(drv, 2u);
        if (rc == 0) {
            uint32_t cs_f = (argc >= 3) ? parse_u32(argv[2]) : 1u;
            int apply = (argc >= 3) ? 1 : 0;
            rc = cmd_fp_pins(drv, cs_f, apply);
        }
    } else if (u_strcmp(sub, "detect-only") == 0) {
        rc = cmd_probe(drv, 2u);
        if (rc == 0) {
            uint32_t sess = 0;
            rc = open_goodix_session(drv, ta_dir, sfs_dir, &sess);
            if (rc == 0) {
                uint8_t det_buf[0x210];
                u_memzero(det_buf, sizeof(det_buf));
                det_buf[520] = 4u;
                uint32_t gfe = 0;
                rc = gf_invoke(drv, ta_dir, sfs_dir, sess, 1000u, det_buf, sizeof(det_buf), &gfe);
                if (rc == 0) {
                    put_str("DETECT_SENSOR hex[0..63]: ");
                    for (unsigned i = 0; i < 64u; ++i) put_hex(det_buf[i], 2);
                    put_str("\r\nDETECT_SENSOR hex[96..127]: ");
                    for (unsigned i = 96u; i < 128u; ++i) put_hex(det_buf[i], 2);
                    put_str("\r\n");
                    if (gfe == 0u) {
                        uint8_t init_buf[0x158];
                        u_memzero(init_buf, sizeof(init_buf));
                        gf_invoke(drv, ta_dir, sfs_dir, sess, 1001u, init_buf, sizeof(init_buf), &gfe);
                        put_str("INIT hex[0..63]: ");
                        for (unsigned i = 0; i < 64u; ++i) put_hex(init_buf[i], 2);
                        put_str("\r\n");
                    }
                }
                close_ta_session(drv, ta_dir, sfs_dir, sess);
            }
        }
    } else if (u_strcmp(sub, "enum") == 0) {
        rc = cmd_gf_enum(drv, ta_dir, sfs_dir);
    } else if (u_strcmp(sub, "enroll") == 0) {
        uint32_t tsec = (argc >= 4) ? parse_u32(argv[3]) : 60u;
        rc = cmd_gf_enroll(drv, ta_dir, sfs_dir, tsec, 0);
    } else if (u_strcmp(sub, "enroll-u") == 0) {
        uint32_t tsec = (argc >= 4) ? parse_u32(argv[3]) : 60u;
        rc = cmd_gf_enroll(drv, ta_dir, sfs_dir, tsec, 1);
    } else if (u_strcmp(sub, "verify") == 0) {
        uint32_t tsec = (argc >= 4) ? parse_u32(argv[3]) : 30u;
        rc = cmd_gf_verify(drv, ta_dir, sfs_dir, tsec, 0);
    } else if (u_strcmp(sub, "verify-u") == 0) {
        uint32_t tsec = (argc >= 4) ? parse_u32(argv[3]) : 30u;
        rc = cmd_gf_verify(drv, ta_dir, sfs_dir, tsec, 1);
    } else if (u_strcmp(sub, "frr-probe") == 0) {
        rc = cmd_gf_frr_probe(drv, ta_dir, sfs_dir);
    } else if (u_strcmp(sub, "demo") == 0) {
        uint32_t ncaps = (argc >= 4) ? parse_u32(argv[3]) : 8u;
        rc = cmd_gf_demo(drv, ta_dir, sfs_dir, ncaps);
    } else if (u_strcmp(sub, "remove") == 0) {
        uint32_t fid = (argc >= 3) ? parse_u32(argv[2]) : 0u;
        const char *tdir = (argc >= 4) ? argv[3] : "C:\\Windows\\O1Drivers\\o1tee_ta_os4";
        rc = cmd_gf_remove(drv, tdir, sfs_dir, fid, 0);
    } else if (u_strcmp(sub, "remove-u") == 0) {
        rc = cmd_gf_remove(drv, ta_dir, sfs_dir, 0u, 1);
    } else if (u_strcmp(sub, "ffa-features") == 0) {
        rc = cmd_ffa_features(drv);
    } else {
        put_str("Unknown command\r\n");
        rc = 1;
    }

    CloseHandle(drv);
    ExitProcess((DWORD)(rc == 0 ? 0 : 1));
}
