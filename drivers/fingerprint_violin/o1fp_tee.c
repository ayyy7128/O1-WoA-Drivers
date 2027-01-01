/*
 * o1fp_tee.c - Self-contained Goodix OS4 MiTEE client + embedded supplicant
 *              talking to \\.\O1Tee (o1tee.sys).
 *
 * Uses Win32 APIs directly (no MSVC CRT required).
 */

#include <stddef.h>
#include <stdint.h>
#include "o1fp_tee.h"
#include "../tee_violin/o1tee_ioctl.h"

/* ARM64 Windows stack probe (__chkstk): x15 = number of 16-byte chunks */
#if defined(__aarch64__) && defined(_MSC_VER)
__attribute__((naked)) void __chkstk(void) {
    __asm__ volatile(
        "lsl x16, x15, #4\n"
        "mov x17, sp\n"
        "1:\n"
        "sub x17, x17, #0x1000\n"
        "ldrb wzr, [x17]\n"
        "subs x16, x16, #0x1000\n"
        "b.hi 1b\n"
        "ret\n"
    );
}
#endif

/* ---------- Minimal Win32 Imports ---------- */

typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;

#define INVALID_HANDLE_VALUE  ((HANDLE)(intptr_t)-1)
#define GENERIC_READ          0x80000000u
#define GENERIC_WRITE         0x40000000u
#define FILE_SHARE_READ       0x00000001u
#define FILE_SHARE_WRITE      0x00000002u
#define FILE_SHARE_DELETE     0x00000004u
#define CREATE_ALWAYS         2u
#define OPEN_EXISTING         3u
#define OPEN_ALWAYS           4u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define INVALID_FILE_SIZE     0xFFFFFFFFu
#define MEM_COMMIT            0x00001000u
#define MEM_RESERVE           0x00002000u
#define MEM_RELEASE           0x00008000u
#define PAGE_READWRITE        0x04u
#define FILE_BEGIN            0u
#define FILE_END              2u

__declspec(dllimport) HANDLE CreateFileA(const char *name, DWORD acc, DWORD share, void *sa, DWORD disp, DWORD flags, HANDLE tmpl);
__declspec(dllimport) BOOL   DeviceIoControl(HANDLE h, DWORD code, void *inb, DWORD inl, void *outb, DWORD outl, DWORD *ret, void *ov);
__declspec(dllimport) BOOL   ReadFile(HANDLE hFile, void *buf, DWORD n, DWORD *read, void *ov);
__declspec(dllimport) BOOL   WriteFile(HANDLE hFile, const void *buf, DWORD n, DWORD *written, void *ov);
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
__declspec(dllimport) void   Sleep(DWORD ms);
__declspec(dllimport) DWORD  GetTickCount(void);

#define MAX_OPEN_FILES 32u
#define TA_DIR_DEFAULT  "C:\\Windows\\O1Drivers\\o1tee_ta_os4"
#define SFS_DIR_DEFAULT "C:\\Windows\\O1Drivers\\o1tee_sfs"
#define LOG_FILE_PATH   "C:\\Windows\\O1Drivers\\o1fp_wbf.log"

struct O1FP_TEE_CTX {
    HANDLE   drv;
    uint32_t session;
    uint32_t row;
    uint32_t col;
    uint32_t chip_type;
    HANDLE   sfs_handles[MAX_OPEN_FILES];
    uint8_t  irq_buf[0xD058];
};

/* ---------- Utility ---------- */

static void mzero(void *p, size_t n) { uint8_t *b = (uint8_t *)p; for (size_t i = 0; i < n; ++i) b[i] = 0; }
static void mcpy(void *d, const void *s, size_t n) { uint8_t *a = (uint8_t *)d; const uint8_t *b = (const uint8_t *)s; for (size_t i = 0; i < n; ++i) a[i] = b[i]; }
static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu); p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu); p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static size_t fmt_dec(char *dst, int64_t v) {
    char tmp[24];
    size_t n = 0, out = 0;
    uint64_t u;
    if (v < 0) { dst[out++] = '-'; u = (uint64_t)(-v); }
    else u = (uint64_t)v;
    if (u == 0) { dst[out++] = '0'; return out; }
    while (u > 0 && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n > 0) dst[out++] = tmp[--n];
    return out;
}

void o1fp_log(const char *msg) {
    HANDLE f = CreateFileA(LOG_FILE_PATH, GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    SetFilePointer(f, 0, NULL, FILE_END);
    char line[384];
    size_t pos = 0;
    line[pos++] = '[';
    pos += fmt_dec(line + pos, (int64_t)GetTickCount());
    line[pos++] = ']'; line[pos++] = ' ';
    for (size_t i = 0; msg[i] && pos + 3u < sizeof(line); ++i) line[pos++] = msg[i];
    line[pos++] = '\r'; line[pos++] = '\n';
    DWORD w = 0;
    WriteFile(f, line, (DWORD)pos, &w, NULL);
    CloseHandle(f);
}

void o1fp_log_kv(const char *tag, int64_t v1, int64_t v2, int64_t v3) {
    char buf[256];
    size_t p = 0;
    for (size_t i = 0; tag[i] && p < 140u; ++i) buf[p++] = tag[i];
    buf[p++] = ' ';
    p += fmt_dec(buf + p, v1); buf[p++] = ' ';
    p += fmt_dec(buf + p, v2); buf[p++] = ' ';
    p += fmt_dec(buf + p, v3); buf[p] = '\0';
    o1fp_log(buf);
}

static void fmt_uuid(const uint8_t u[16], char out[40]) {
    static const char hx[] = "0123456789abcdef";
    int pos = 0;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8) out[pos++] = '-';
        out[pos++] = hx[(u[i] >> 4) & 0xF];
        out[pos++] = hx[u[i] & 0xF];
    }
    out[pos] = '\0';
}

static void build_path(char *dst, const char *dir, const char *rel) {
    size_t n = 0;
    while (dir[n]) { dst[n] = dir[n]; n++; }
    if (n > 0 && dst[n - 1] != '\\' && dst[n - 1] != '/') dst[n++] = '\\';
    while (*rel == '/' || *rel == '\\') rel++;
    while (*rel) { dst[n++] = (*rel == '/') ? '\\' : *rel; rel++; }
    dst[n] = '\0';
}

/* ---------- \\.\O1Tee IOCTL Helpers ---------- */

static int drv_shm_alloc(HANDLE h, uint32_t kind, uint32_t size, O1TEE_SHM_ALLOC_DATA *out) {
    mzero(out, sizeof(*out));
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
    uint32_t chunk_max = 256u * 1024u;
    uint8_t *tmp = (uint8_t *)VirtualAlloc(NULL, sizeof(O1TEE_SHM_RW_HDR) + chunk_max, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!tmp) return -1;
    uint32_t done = 0;
    int rc = 0;
    while (done < len) {
        uint32_t n = len - done;
        if (n > chunk_max) n = chunk_max;
        O1TEE_SHM_RW_HDR *hdr = (O1TEE_SHM_RW_HDR *)tmp;
        hdr->shm_id = shm_id; hdr->offset = offset + done; hdr->length = n; hdr->status = 0;
        mcpy(tmp + sizeof(O1TEE_SHM_RW_HDR), (const uint8_t *)data + done, n);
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
        hdr->shm_id = shm_id; hdr->offset = offset + done; hdr->length = n; hdr->status = 0;
        DWORD ret = 0;
        if (!DeviceIoControl(h, IOCTL_O1TEE_SHM_READ, tmp, sizeof(O1TEE_SHM_RW_HDR),
                             tmp, sizeof(O1TEE_SHM_RW_HDR) + n, &ret, NULL) || hdr->status != 0) {
            rc = hdr->status ? hdr->status : -2;
            break;
        }
        mcpy((uint8_t *)data + done, tmp + sizeof(O1TEE_SHM_RW_HDR), n);
        done += n;
    }
    VirtualFree(tmp, 0, MEM_RELEASE);
    return rc;
}

static uint32_t shm_resolve_param(HANDLE drv, const O1TEE_MSG_PARAM *p, uint32_t *off_out) {
    if (off_out) *off_out = 0u;
    uint32_t ty = (uint32_t)(p->attr & 0xFFu);
    O1TEE_SHM_ALLOC_DATA q;
    mzero(&q, sizeof(q));
    q.cookie = p->c;
    if (ty == OPTEE_MSG_ATTR_TYPE_TMEM_INPUT || ty == OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT || ty == OPTEE_MSG_ATTR_TYPE_TMEM_INOUT) {
        q.pa_or_handle = p->a;
    }
    DWORD ret = 0;
    if (DeviceIoControl(drv, IOCTL_O1TEE_SHM_FIND, &q, sizeof(q), &q, sizeof(q), &ret, NULL) && q.status == 0) {
        if (off_out) {
            if (ty == OPTEE_MSG_ATTR_TYPE_FMEM_INPUT || ty == OPTEE_MSG_ATTR_TYPE_FMEM_OUTPUT || ty == OPTEE_MSG_ATTR_TYPE_FMEM_INOUT) {
                *off_out = (uint32_t)p->a;
            } else if (p->a >= q.pa_or_handle) {
                *off_out = (uint32_t)(p->a - q.pa_or_handle);
            }
        }
        return q.shm_id;
    }
    return 0u;
}

static void handle_rpc(O1FP_TEE_CTX *ctx, O1TEE_MSG_ARG *arg) {
    HANDLE drv = ctx->drv;
    if (arg->cmd == OPTEE_MSG_RPC_CMD_LOAD_TA) {
        uint8_t uuid[16];
        mcpy(uuid, &arg->params[0].a, 8);
        mcpy(uuid + 8, &arg->params[0].b, 8);
        char uname[40], path[260];
        fmt_uuid(uuid, uname);
        build_path(path, TA_DIR_DEFAULT, uname);
        size_t pl = slen(path);
        path[pl] = '.'; path[pl+1] = 't'; path[pl+2] = 'a'; path[pl+3] = '\0';

        HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) { arg->ret = 0xFFFF0008u; return; }
        DWORD fsz = GetFileSize(f, NULL);
        if (fsz == INVALID_FILE_SIZE) { CloseHandle(f); arg->ret = 0xFFFF0000u; return; }

        uint64_t buf_sz = arg->params[1].b;
        uint64_t p1_attr = arg->params[1].attr & 0xFFu;
        uint64_t file_off = (arg->num_params >= 3u) ? arg->params[2].a : 0ULL;

        if (p1_attr == 0u || buf_sz == 0ULL ||
            (p1_attr == OPTEE_MSG_ATTR_TYPE_TMEM_OUTPUT && arg->params[1].a == 0ULL)) {
            CloseHandle(f);
            arg->params[1].b = (uint64_t)fsz;
            arg->ret = 0u;
            return;
        }
        if (file_off >= (uint64_t)fsz) { CloseHandle(f); arg->params[1].b = 0ULL; arg->ret = 0u; return; }
        uint64_t remain = (uint64_t)fsz - file_off;
        uint32_t to_read = (remain < buf_sz) ? (uint32_t)remain : (uint32_t)buf_sz;
        uint32_t soff = 0u;
        uint32_t sid = shm_resolve_param(drv, &arg->params[1], &soff);
        if (sid == 0u) { CloseHandle(f); arg->ret = 0xFFFF0006u; return; }
        uint8_t *buf = (uint8_t *)VirtualAlloc(NULL, to_read, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!buf) { CloseHandle(f); arg->ret = 0xFFFF000Cu; return; }
        SetFilePointer(f, (int32_t)file_off, NULL, FILE_BEGIN);
        DWORD rd = 0;
        BOOL ok = ReadFile(f, buf, to_read, &rd, NULL);
        CloseHandle(f);
        if (!ok || rd == 0u) { VirtualFree(buf, 0, MEM_RELEASE); arg->ret = 0xFFFF0000u; return; }
        int wrc = drv_shm_write(drv, sid, soff, buf, rd);
        VirtualFree(buf, 0, MEM_RELEASE);
        arg->params[1].b = (uint64_t)rd;
        arg->ret = (wrc == 0) ? 0u : 0xFFFF0000u;
        return;
    }

    if (arg->cmd == OPTEE_MSG_RPC_CMD_FS) {
        uint32_t fcmd = (uint32_t)arg->params[0].a;
        CreateDirectoryA(SFS_DIR_DEFAULT, NULL);
        if (fcmd == 0u || fcmd == 1u) {
            uint32_t soff = 0u, sid = shm_resolve_param(drv, &arg->params[1], &soff);
            uint32_t nlen = (uint32_t)arg->params[1].b;
            char fname[260], full[300];
            if (nlen >= sizeof(fname)) nlen = sizeof(fname) - 1u;
            mzero(fname, sizeof(fname));
            if (drv_shm_read(drv, sid, soff, fname, nlen) != 0) { arg->ret = 0xFFFF0006u; return; }
            build_path(full, SFS_DIR_DEFAULT, fname);
            DWORD disp = (fcmd == 1u) ? CREATE_ALWAYS : OPEN_EXISTING;
            HANDLE fh = CreateFileA(full, GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, disp, FILE_ATTRIBUTE_NORMAL, NULL);
            if (fh == INVALID_HANDLE_VALUE) { arg->ret = (fcmd == 0u) ? 0xFFFF0008u : 0xFFFF0000u; return; }
            uint32_t fd = 0u;
            for (uint32_t i = 1u; i < MAX_OPEN_FILES; ++i) {
                if (!ctx->sfs_handles[i]) { ctx->sfs_handles[i] = fh; fd = i; break; }
            }
            if (fd == 0u) { CloseHandle(fh); arg->ret = 0xFFFF000Cu; return; }
            arg->params[2].a = (uint64_t)fd;
            arg->ret = 0u;
            return;
        } else if (fcmd == 2u) {
            uint32_t fd = (uint32_t)arg->params[0].b;
            if (fd > 0u && fd < MAX_OPEN_FILES && ctx->sfs_handles[fd]) {
                CloseHandle(ctx->sfs_handles[fd]);
                ctx->sfs_handles[fd] = NULL;
            }
            arg->ret = 0u;
            return;
        } else if (fcmd == 3u) {
            uint32_t fd = (uint32_t)arg->params[0].b;
            int32_t off = (int32_t)arg->params[0].c;
            uint32_t soff = 0u, sid = shm_resolve_param(drv, &arg->params[1], &soff);
            uint32_t len = (uint32_t)arg->params[1].b;
            if (fd == 0u || fd >= MAX_OPEN_FILES || !ctx->sfs_handles[fd]) { arg->ret = 0xFFFF0006u; return; }
            uint8_t *tmp = (uint8_t *)VirtualAlloc(NULL, len ? len : 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!tmp) { arg->ret = 0xFFFF000Cu; return; }
            SetFilePointer(ctx->sfs_handles[fd], off, NULL, FILE_BEGIN);
            DWORD rd = 0;
            BOOL ok = ReadFile(ctx->sfs_handles[fd], tmp, len, &rd, NULL);
            if (ok && rd > 0u) drv_shm_write(drv, sid, soff, tmp, rd);
            VirtualFree(tmp, 0, MEM_RELEASE);
            arg->params[1].b = (uint64_t)rd;
            arg->ret = ok ? 0u : 0xFFFF0000u;
            return;
        } else if (fcmd == 4u || fcmd == 12u) {
            uint32_t fd = (uint32_t)arg->params[0].b;
            int32_t off = (int32_t)arg->params[0].c;
            uint32_t soff = 0u, sid = shm_resolve_param(drv, &arg->params[1], &soff);
            uint32_t len = (uint32_t)arg->params[1].b;
            if (fd == 0u || fd >= MAX_OPEN_FILES || !ctx->sfs_handles[fd]) { arg->ret = 0xFFFF0006u; return; }
            uint8_t *tmp = (uint8_t *)VirtualAlloc(NULL, len ? len : 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!tmp) { arg->ret = 0xFFFF000Cu; return; }
            int rrc = drv_shm_read(drv, sid, soff, tmp, len);
            DWORD wr = 0;
            BOOL ok = (rrc == 0);
            if (ok) {
                SetFilePointer(ctx->sfs_handles[fd], off, NULL, FILE_BEGIN);
                ok = WriteFile(ctx->sfs_handles[fd], tmp, len, &wr, NULL);
            }
            VirtualFree(tmp, 0, MEM_RELEASE);
            arg->ret = ok ? 0u : 0xFFFF0000u;
            return;
        } else if (fcmd == 11u) {
            arg->ret = 0u;
            return;
        } else if (fcmd == 5u) {
            uint32_t fd = (uint32_t)arg->params[0].b;
            int32_t len = (int32_t)arg->params[0].c;
            if (fd > 0u && fd < MAX_OPEN_FILES && ctx->sfs_handles[fd]) {
                SetFilePointer(ctx->sfs_handles[fd], len, NULL, FILE_BEGIN);
                SetEndOfFile(ctx->sfs_handles[fd]);
                arg->ret = 0u;
            } else arg->ret = 0xFFFF0006u;
            return;
        } else if (fcmd == 6u) {
            uint32_t soff = 0u, sid = shm_resolve_param(drv, &arg->params[1], &soff);
            uint32_t nlen = (uint32_t)arg->params[1].b;
            char fname[260], full[300];
            if (nlen >= sizeof(fname)) nlen = sizeof(fname) - 1u;
            mzero(fname, sizeof(fname));
            if (drv_shm_read(drv, sid, soff, fname, nlen) == 0) {
                build_path(full, SFS_DIR_DEFAULT, fname);
                arg->ret = DeleteFileA(full) ? 0u : 0xFFFF0008u;
            } else arg->ret = 0xFFFF0006u;
            return;
        } else if (fcmd == 7u) {
            char f1[260], f2[260], p1[300], p2[300];
            mzero(f1, sizeof(f1)); mzero(f2, sizeof(f2));
            uint32_t l1 = (uint32_t)arg->params[1].b; if (l1 >= sizeof(f1)) l1 = sizeof(f1)-1u;
            uint32_t l2 = (uint32_t)arg->params[2].b; if (l2 >= sizeof(f2)) l2 = sizeof(f2)-1u;
            uint32_t s1 = 0u, s2 = 0u;
            uint32_t id1 = shm_resolve_param(drv, &arg->params[1], &s1);
            uint32_t id2 = shm_resolve_param(drv, &arg->params[2], &s2);
            drv_shm_read(drv, id1, s1, f1, l1);
            drv_shm_read(drv, id2, s2, f2, l2);
            build_path(p1, SFS_DIR_DEFAULT, f1);
            build_path(p2, SFS_DIR_DEFAULT, f2);
            arg->ret = MoveFileExA(p1, p2, 1u) ? 0u : 0xFFFF0008u;
            return;
        }
        arg->ret = 0xFFFF000Au;
        return;
    }

    if (arg->cmd == OPTEE_MSG_RPC_CMD_RPMB) { arg->ret = 0xFFFF0008u; return; }
    arg->ret = 0xFFFF000Au;
}

static int run_tee_call(O1FP_TEE_CTX *ctx, O1TEE_CALL_DATA *cd) {
    DWORD ret = 0;
    if (!DeviceIoControl(ctx->drv, IOCTL_O1TEE_CALL_START, cd, sizeof(*cd), cd, sizeof(*cd), &ret, NULL))
        return -1;
    while (cd->state == O1TEE_CALL_RPC_PENDING) {
        handle_rpc(ctx, &cd->arg);
        if (!DeviceIoControl(ctx->drv, IOCTL_O1TEE_CALL_RESUME, cd, sizeof(*cd), cd, sizeof(*cd), &ret, NULL))
            return -2;
    }
    return (cd->state == O1TEE_CALL_DONE) ? 0 : (cd->err ? cd->err : -3);
}

static int gf_invoke_ex(O1FP_TEE_CTX *ctx, uint32_t func, uint32_t cmd_id,
                        void *buf, uint32_t buf_len, uint32_t *gf_err_out)
{
    O1TEE_SHM_ALLOC_DATA b_shm;
    if (drv_shm_alloc(ctx->drv, O1TEE_SHM_STATIC, buf_len, &b_shm) != 0) return -1;
    drv_shm_write(ctx->drv, b_shm.shm_id, 0, buf, buf_len);

    O1TEE_CALL_DATA cd;
    mzero(&cd, sizeof(cd));
    cd.arg.cmd        = OPTEE_MSG_CMD_INVOKE_COMMAND;
    cd.arg.func       = func;
    cd.arg.session    = ctx->session;
    cd.arg.num_params = 4u;

    cd.arg.params[0].attr = OPTEE_MSG_ATTR_TYPE_TMEM_INOUT;
    cd.arg.params[0].a    = b_shm.pa_or_handle;
    cd.arg.params[0].b    = (uint64_t)buf_len;
    cd.arg.params[0].c    = b_shm.cookie;

    cd.arg.params[1].attr = OPTEE_MSG_ATTR_TYPE_VALUE_INOUT;
    cd.arg.params[1].a    = (uint64_t)cmd_id;
    cd.arg.params[1].b    = 0ULL;

    cd.arg.params[2].attr = OPTEE_MSG_ATTR_TYPE_TMEM_INPUT;
    cd.arg.params[3].attr = OPTEE_MSG_ATTR_TYPE_NONE;

    int rc = run_tee_call(ctx, &cd);
    if (rc == 0) drv_shm_read(ctx->drv, b_shm.shm_id, 0, buf, buf_len);
    drv_shm_free(ctx->drv, b_shm.shm_id);

    uint32_t gfe = (uint32_t)cd.arg.params[1].b;
    if (gf_err_out) *gf_err_out = gfe;
    return (rc == 0 && cd.arg.ret == 0u) ? 0 : -2;
}

static int fp_hw_op(HANDLE drv, uint32_t op, uint32_t arg, O1TEE_FP_HW_DATA *out_hw) {
    O1TEE_FP_HW_DATA hw;
    mzero(&hw, sizeof(hw));
    hw.op = op; hw.arg0 = arg;
    DWORD ret = 0;
    if (!DeviceIoControl(drv, IOCTL_O1TEE_FP_HW, &hw, sizeof(hw), &hw, sizeof(hw), &ret, NULL))
        return -1;
    if (out_hw) *out_hw = hw;
    return hw.status;
}

static int read_model_file(const char *name, void *dst, uint32_t want_sz) {
    char full[320];
    build_path(full, TA_DIR_DEFAULT, name);
    HANDLE fh = CreateFileA(full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (fh == INVALID_HANDLE_VALUE) return -1;
    DWORD got = 0;
    BOOL ok = ReadFile(fh, dst, want_sz, &got, NULL);
    CloseHandle(fh);
    return (ok && got == want_sz) ? 0 : -2;
}

static int transport_model(O1FP_TEE_CTX *ctx, const uint8_t *model_buf) {
    const uint32_t total_sz = 0x2490FCu;
    const uint32_t chunk_sz = 0x7CF9Cu;
    const uint32_t last_sz  = 0x5528Cu;
    const uint32_t pkt_sz   = 0x7D008u;

    uint8_t *pkt = (uint8_t *)VirtualAlloc(NULL, pkt_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!pkt) return -1;
    int rc = 0;
    for (uint32_t idx = 0; idx < 5u; ++idx) {
        mzero(pkt, pkt_sz);
        uint32_t n = (idx == 4u) ? last_sz : chunk_sz;
        mcpy(pkt + 0x60, model_buf + idx * chunk_sz, n);
        pkt[0x7CFFCu] = (uint8_t)idx;
        wr_u32(pkt + 0x7D000u, total_sz);
        wr_u32(pkt + 0x7D004u, 1111u);
        uint32_t gfe = 0;
        rc = gf_invoke_ex(ctx, 1u, 1113u, pkt, pkt_sz, &gfe);
        if (rc != 0 || gfe != 0u) { rc = -2; break; }
    }
    VirtualFree(pkt, 0, MEM_RELEASE);
    return rc;
}

static int handle_irq_once(O1FP_TEE_CTX *ctx, uint32_t *out_it, uint32_t *out_op, uint32_t *out_gfe) {
    mzero(ctx->irq_buf, sizeof(ctx->irq_buf));
    wr_u32(ctx->irq_buf + 0x8C, 1u);
    wr_u32(ctx->irq_buf + 0x9C, 0x200u);
    wr_u32(ctx->irq_buf + 0x2B9, 0x02000000u);

    uint32_t gfe = 0;
    int rc = gf_invoke_ex(ctx, 1u, 1016u, ctx->irq_buf, sizeof(ctx->irq_buf), &gfe);
    if (rc != 0) return rc;

    int did_step2 = 0;
    for (int iter = 0; iter < 6 && gfe == 0u; ++iter) {
        uint32_t st = rd_u32(ctx->irq_buf + 0x8C);
        uint32_t it = rd_u32(ctx->irq_buf + 0x60);
        if (st == 4u || st == 5u) {
            rc = gf_invoke_ex(ctx, 1u, 1016u, ctx->irq_buf, sizeof(ctx->irq_buf), &gfe);
            if (rc != 0) return rc;
            continue;
        }
        if ((it & (1u << 1)) && st == 2u && !did_step2) {
            did_step2 = 1;
            rc = gf_invoke_ex(ctx, 1u, 1016u, ctx->irq_buf, sizeof(ctx->irq_buf), &gfe);
            if (rc != 0) return rc;
            continue;
        }
        break;
    }

    if (out_it)  *out_it  = rd_u32(ctx->irq_buf + 0x60);
    if (out_op)  *out_op  = rd_u32(ctx->irq_buf + 0x64);
    if (out_gfe) *out_gfe = gfe;
    return 0;
}

/* ---------- Public API ---------- */

int o1fp_tee_open(O1FP_TEE_CTX **out_ctx) {
    *out_ctx = NULL;
    O1FP_TEE_CTX *ctx = (O1FP_TEE_CTX *)VirtualAlloc(NULL, sizeof(O1FP_TEE_CTX), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!ctx) return -1;
    mzero(ctx, sizeof(*ctx));

    /* Retry up to 15s during boot in case WbioSrvc starts before o1tee.sys finishes creating \\.\O1Tee */
    DWORD last_err = 0;
    for (int attempt = 0; attempt < 30; ++attempt) {
        ctx->drv = CreateFileA(O1TEE_WIN32_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (ctx->drv != INVALID_HANDLE_VALUE) break;
        last_err = GetLastError();
        if (last_err != 2u && last_err != 3u && last_err != 5u && last_err != 32u) break;
        Sleep(500u);
    }
    if (ctx->drv == INVALID_HANDLE_VALUE) {
        o1fp_log_kv("tee_open: CreateFile \\\\.\\O1Tee fail", (int64_t)last_err, 0, 0);
        VirtualFree(ctx, 0, MEM_RELEASE);
        return -2;
    }

    O1TEE_PROBE_DATA pd;
    mzero(&pd, sizeof(pd));
    pd.cpu_index = 2u;
    DWORD ret = 0;
    if (!DeviceIoControl(ctx->drv, IOCTL_O1TEE_PROBE, &pd, sizeof(pd), &pd, sizeof(pd), &ret, NULL) || pd.probe_err != 0) {
        o1fp_log_kv("tee_open: PROBE fail", pd.probe_stage, pd.probe_err, 0);
        CloseHandle(ctx->drv);
        VirtualFree(ctx, 0, MEM_RELEASE);
        return -3;
    }

    fp_hw_op(ctx->drv, O1TEE_FP_POWER_ON, 0, NULL);
    fp_hw_op(ctx->drv, O1TEE_FP_PINCTRL_INIT, 0, NULL);
    fp_hw_op(ctx->drv, O1TEE_FP_RESET, 60, NULL);

    /* Open Goodix TA session with MiTEE meta (36B TMEM) + OS4 8B hash_len + ca_path */
    static const uint8_t gf_uuid[16] = {
        0x7b, 0x30, 0xb8, 0x20, 0xa9, 0xea, 0x11, 0xe5,
        0xb1, 0x78, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b
    };
    static const char ca_path[] = "/vendor/bin/hw/mfp-daemon";
    uint8_t meta[36];
    mzero(meta, sizeof(meta));
    mcpy(meta, gf_uuid, 16);

    uint8_t ca_buf[144];
    mzero(ca_buf, sizeof(ca_buf));
    mcpy(ca_buf + 8, ca_path, sizeof(ca_path) - 1u);
    uint32_t ca_len = (uint32_t)(8u + (sizeof(ca_path) - 1u));

    O1TEE_SHM_ALLOC_DATA m_shm, ca_shm;
    if (drv_shm_alloc(ctx->drv, O1TEE_SHM_STATIC, 64u, &m_shm) != 0) {
        CloseHandle(ctx->drv); VirtualFree(ctx, 0, MEM_RELEASE); return -4;
    }
    if (drv_shm_alloc(ctx->drv, O1TEE_SHM_STATIC, 256u, &ca_shm) != 0) {
        drv_shm_free(ctx->drv, m_shm.shm_id);
        CloseHandle(ctx->drv); VirtualFree(ctx, 0, MEM_RELEASE); return -4;
    }
    drv_shm_write(ctx->drv, m_shm.shm_id, 0, meta, sizeof(meta));
    drv_shm_write(ctx->drv, ca_shm.shm_id, 0, ca_buf, sizeof(ca_buf));

    O1TEE_CALL_DATA cd;
    mzero(&cd, sizeof(cd));
    cd.arg.cmd        = OPTEE_MSG_CMD_OPEN_SESSION;
    cd.arg.num_params = 2u;
    cd.arg.params[0].attr = OPTEE_MSG_ATTR_TYPE_TMEM_INPUT | OPTEE_MSG_ATTR_META;
    cd.arg.params[0].a    = m_shm.pa_or_handle;
    cd.arg.params[0].b    = 36ULL;
    cd.arg.params[0].c    = m_shm.cookie;
    cd.arg.params[1].attr = OPTEE_MSG_ATTR_TYPE_TMEM_INPUT | OPTEE_MSG_ATTR_META;
    cd.arg.params[1].a    = ca_shm.pa_or_handle;
    cd.arg.params[1].b    = (uint64_t)ca_len;
    cd.arg.params[1].c    = ca_shm.cookie;

    int rc = run_tee_call(ctx, &cd);
    drv_shm_free(ctx->drv, m_shm.shm_id);
    drv_shm_free(ctx->drv, ca_shm.shm_id);
    if (rc != 0 || cd.arg.ret != 0u) {
        o1fp_log_kv("tee_open: OPEN_SESSION fail", rc, (int64_t)cd.arg.ret, 0);
        CloseHandle(ctx->drv); VirtualFree(ctx, 0, MEM_RELEASE); return -5;
    }
    ctx->session = cd.arg.session;

    /* 1. DETECT_SENSOR (1000) */
    uint8_t det_buf[0x210];
    mzero(det_buf, sizeof(det_buf));
    det_buf[520] = 4u;
    uint32_t gfe = 0;
    if (gf_invoke_ex(ctx, 1u, 1000u, det_buf, sizeof(det_buf), &gfe) != 0 || gfe != 0u) {
        o1fp_log_kv("tee_open: DETECT fail", gfe, 0, 0);
        o1fp_tee_close(ctx); return -6;
    }
    ctx->chip_type = rd_u32(det_buf + 0x60);

    /* 2. INIT (1001) */
    uint8_t init_buf[0x158];
    mzero(init_buf, sizeof(init_buf));
    if (gf_invoke_ex(ctx, 1u, 1001u, init_buf, sizeof(init_buf), &gfe) != 0 || gfe != 0u) {
        o1fp_log_kv("tee_open: INIT fail", gfe, 0, 0);
        o1fp_tee_close(ctx); return -7;
    }
    ctx->row = rd_u32(init_buf + 0x64);
    ctx->col = rd_u32(init_buf + 0x68);

    /* 3. Upload ASP + Palm ML models (1113 -> 1111) */
    uint32_t support_palm = rd_u32(det_buf + 0x60 + 0x174);
    uint8_t  support_asp  = det_buf[0x60 + 0x195];
    uint8_t  asp_cap_b    = det_buf[0x60 + 0x1A5];
    uint8_t *mbuf = (uint8_t *)VirtualAlloc(NULL, 0x2490FCu, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mbuf) { o1fp_tee_close(ctx); return -8; }
    if (support_asp) {
        mzero(mbuf, 0x2490FCu);
        const char *f1 = asp_cap_b ? "gf_asp_b_1.bin" : "gf_asp_a_1.bin";
        const char *f2 = asp_cap_b ? "gf_asp_b_2.bin" : "gf_asp_a_2.bin";
        if (read_model_file(f1, mbuf + 0x64u, 0xC11E8u) != 0 ||
            read_model_file(f2, mbuf + 0x1248B0u, 0x124848u) != 0) {
            VirtualFree(mbuf, 0, MEM_RELEASE); o1fp_tee_close(ctx); return -9;
        }
        wr_u32(mbuf + 0x1248ACu, 0xC11E8u);
        wr_u32(mbuf + 0x2490F8u, 0x124848u);
        if (transport_model(ctx, mbuf) != 0) {
            VirtualFree(mbuf, 0, MEM_RELEASE); o1fp_tee_close(ctx); return -10;
        }
    }
    if (support_palm && ctx->chip_type == 0x2Eu) {
        mzero(mbuf, 0x2490FCu);
        if (read_model_file("gf_palm_2e.bin", mbuf + 0x64u, 0x48C88u) == 0) {
            wr_u32(mbuf + 0x60u, 1u);
            wr_u32(mbuf + 0x124FE4u, 0x12322u);
            transport_model(ctx, mbuf);
        }
    }
    VirtualFree(mbuf, 0, MEM_RELEASE);

    /* 4. INIT_FINISHED (1005) */
    uint8_t fin_buf[0x68];
    mzero(fin_buf, sizeof(fin_buf));
    if (gf_invoke_ex(ctx, 1u, 1005u, fin_buf, sizeof(fin_buf), &gfe) != 0 || gfe != 0u) {
        o1fp_log_kv("tee_open: INIT_FINISHED fail", gfe, 0, 0);
        o1fp_tee_close(ctx); return -11;
    }

    /* 5. SET_ACTIVE_GROUP (1014) */
    uint8_t grp_buf[0x264];
    mzero(grp_buf, sizeof(grp_buf));
    static const char grp_path[] = "/data/vendor/fpc";
    mcpy(grp_buf + 0x64, grp_path, sizeof(grp_path));
    gf_invoke_ex(ctx, 1u, 1014u, grp_buf, sizeof(grp_buf), &gfe);

    /* 6. Drain any pending reset IRQ if GPIO_005 is asserted */
    for (int d = 0; d < 3; ++d) {
        O1TEE_FP_HW_DATA hw;
        if (fp_hw_op(ctx->drv, O1TEE_FP_READ_IRQ, 0, &hw) != 0 || hw.irq_level == 0u) break;
        uint32_t it = 0;
        if (handle_irq_once(ctx, &it, NULL, NULL) != 0 || it == 0u) break;
        Sleep(20);
    }

    o1fp_log_kv("tee_open: READY row/col/sess", ctx->row, ctx->col, ctx->session);
    *out_ctx = ctx;
    return 0;
}

void o1fp_tee_close(O1FP_TEE_CTX *ctx) {
    if (!ctx) return;
    if (ctx->drv && ctx->drv != INVALID_HANDLE_VALUE && ctx->session != 0u) {
        O1TEE_CALL_DATA cd;
        mzero(&cd, sizeof(cd));
        cd.arg.cmd     = OPTEE_MSG_CMD_CLOSE_SESSION;
        cd.arg.session = ctx->session;
        run_tee_call(ctx, &cd);
        ctx->session = 0u;
    }
    for (uint32_t i = 1u; i < MAX_OPEN_FILES; ++i) {
        if (ctx->sfs_handles[i]) { CloseHandle(ctx->sfs_handles[i]); ctx->sfs_handles[i] = NULL; }
    }
    if (ctx->drv && ctx->drv != INVALID_HANDLE_VALUE) {
        CloseHandle(ctx->drv);
        ctx->drv = INVALID_HANDLE_VALUE;
    }
    VirtualFree(ctx, 0, MEM_RELEASE);
}

int o1fp_tee_capture_frame(O1FP_TEE_CTX *ctx, O1FP_FRAME *out_frame,
                           volatile long *cancel_flag, uint32_t timeout_ms, int use_bmp_cmd)
{
    if (!ctx || !out_frame) return -1;
    mzero(out_frame, sizeof(*out_frame));

    uint32_t start_cmd  = use_bmp_cmd ? 1068u : 1040u; /* TEST_BMP_DATA (1068) vs FRR_FAR_RECORD_ENROLL (1040) */
    uint32_t cancel_cmd = use_bmp_cmd ? 1066u : 1049u; /* TEST_CANCEL (1066) vs FRR_FAR_CANCEL (1049) */

    uint8_t sbuf[0x64];
    mzero(sbuf, sizeof(sbuf));
    uint32_t gfe = 0;
    int rc = gf_invoke_ex(ctx, 3u, start_cmd, sbuf, 0x60u, &gfe);
    if (rc != 0 || gfe != 0u) {
        o1fp_log_kv("tee_cap: start fail cmd/rc/gfe", start_cmd, rc, gfe);
        return -2;
    }

    uint32_t elapsed = 0;
    int result = 2; /* timeout */
    int zero_streak = 0;

    while (timeout_ms == 0u || elapsed < timeout_ms) {
        if (cancel_flag && *cancel_flag != 0) {
            result = 1; /* canceled */
            break;
        }
        O1TEE_FP_HW_DATA hw;
        if (fp_hw_op(ctx->drv, O1TEE_FP_READ_IRQ, 0, &hw) == 0 && hw.irq_level != 0u) {
            uint32_t it = 0, op = 0, igfe = 0;
            if (handle_irq_once(ctx, &it, &op, &igfe) != 0) {
                o1fp_log_kv("tee_cap: handle_irq_once fail", start_cmd, 0, 0);
                result = -3;
                break;
            }
            o1fp_log_kv("tee_cap: irq it/op/gfe", it, op, igfe);
            if (it == 0u) {
                if (++zero_streak >= 10) { Sleep(50); zero_streak = 0; }
                Sleep(20);
                elapsed += 20;
                continue;
            }
            zero_streak = 0;

            if (it & (1u << 7)) { /* IMAGE */
                out_frame->gf_err   = igfe;
                out_frame->irq_type = it;
                out_frame->op_code  = op;
                if (use_bmp_cmd) {
                    /* hal_notify_test_bmp_data (0x27d38..0x27d58):
                     * x21 = irq_buf + 0x2E8; bmp at +0x60, quality at +0x16E0, area at +0x16E4 */
                    mcpy(out_frame->pixels, ctx->irq_buf + 0x2E8u + 0x60u, O1FP_IMG_PIXELS);
                    out_frame->quality    = rd_u32(ctx->irq_buf + 0x2E8u + 0x16E0u);
                    out_frame->valid_area = rd_u32(ctx->irq_buf + 0x2E8u + 0x16E4u);
                } else {
                    /* hal_notify_test_frr_far_record_enroll (0x285d8..0x28608):
                     * x22 = irq_buf + 0x2E8; 8-bit bmp at +0x2D68, quality at +0x4438, area at +0x443C */
                    mcpy(out_frame->pixels, ctx->irq_buf + 0x2E8u + 0x2D68u, O1FP_IMG_PIXELS);
                    out_frame->quality    = rd_u32(ctx->irq_buf + 0x2E8u + 0x4438u);
                    out_frame->valid_area = rd_u32(ctx->irq_buf + 0x2E8u + 0x443Cu);
                }
                result = 0;
                /* Wait briefly for finger-up so next capture starts cleanly */
                for (int w = 0; w < 30; ++w) {
                    if (cancel_flag && *cancel_flag != 0) break;
                    if (fp_hw_op(ctx->drv, O1TEE_FP_READ_IRQ, 0, &hw) == 0 && hw.irq_level != 0u) {
                        uint32_t u_it = 0;
                        handle_irq_once(ctx, &u_it, NULL, NULL);
                        if (u_it & (1u << 2)) break; /* FDT_UP */
                    }
                    Sleep(20);
                }
                break;
            }
        }
        Sleep(20);
        elapsed += 20;
    }

    mzero(sbuf, sizeof(sbuf));
    gf_invoke_ex(ctx, 3u, cancel_cmd, sbuf, (cancel_cmd == 1049u) ? 0x64u : 0x60u, &gfe);
    return result;
}
