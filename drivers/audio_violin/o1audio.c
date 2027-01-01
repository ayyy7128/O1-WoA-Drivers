/*
 * o1audio.c — Xiaomi Pad 7S Pro (violin / XRING O1) Native Windows 11 ARM64
 *             PortCls WaveRT + Topology Audio Driver (v1.0.2.0 — 6x Speakers + Mic Capture)
 *
 * Binds to ACPI\XRNG0A01, registers native Windows audio endpoints via portcls.sys:
 *   - WaveRT subdevice ("Wave"):
 *       * Render Pin 0: 48 kHz / 16-bit / Stereo PCM -> HiFi5 ADSP TDM7/TDM8 -> 6x CS35L43
 *       * Capture Pin 2: 48 kHz / 16/24/32-bit / Mono & Stereo PCM <- HiFi5 ADSP TDM9_TX <- CS47L92
 *   - Topology subdevice ("Topology"):
 *       * Internal Speaker (KSNODETYPE_SPEAKER) + HW Volume (-45..0 dB -> CS35L43 anti-burn ceiling) + Mute
 *       * Internal Microphone (KSNODETYPE_MICROPHONE) + Mic Volume (-32..+20 dB) + Mic Mute
 *   - IAdapterPowerManagement: unconditionally mutes 6x CS35L43 & stops capture on D3/sleep/shutdown
 *   - Sideband Control Device (\Device\O1AudioViolin): probe/boot/ping/mute/log/mic-status/mic-record
 *
 * Pure freestanding C11, -mgeneral-regs-only, 0 SIMD/FP instructions.
 */

#include <stddef.h>
#include <stdint.h>

#include "o1audio_portcls_abi.h"
#include "o1audio_violin_core.h"

/* =========================================================================
 * NT Kernel Imports (Verified ARM64 Windows 11 26100/26200)
 * ========================================================================= */

__declspec(dllimport) PVOID    ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) void     ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) ULONG    ExSetTimerResolution(ULONG DesiredTime, BOOLEAN SetResolution);
__declspec(dllimport) NTSTATUS IoCreateDevice(PDRIVER_OBJECT Drv, ULONG ExtSz, PUNICODE_STRING Name,
                                              ULONG Type, ULONG Chars, BOOLEAN Excl, PDEVICE_OBJECT *Dev);
__declspec(dllimport) NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING SymLink, PUNICODE_STRING DevName);
__declspec(dllimport) KEVENT  *IoCreateSynchronizationEvent(PUNICODE_STRING EventName, HANDLE *EventHandle);
__declspec(dllimport) void     IoDeleteDevice(PDEVICE_OBJECT Dev);
__declspec(dllimport) NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING SymLink);
__declspec(dllimport) void     IofCompleteRequest(PIRP Irp, char PriorityBoost);
__declspec(dllimport) KIRQL    KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK *SpinLock);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char WaitMode, BOOLEAN Alertable, LARGE_INTEGER *Interval);
__declspec(dllimport) void     KeInitializeEvent(KEVENT *Event, ULONG Type, BOOLEAN State);
__declspec(dllimport) void     KeInitializeMutex(KMUTEX *Mutex, ULONG Level);
__declspec(dllimport) void     KeInitializeSpinLock(KSPIN_LOCK *SpinLock);
__declspec(dllimport) LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *PerformanceFrequency);
__declspec(dllimport) LONG     KeReleaseMutex(KMUTEX *Mutex, BOOLEAN Wait);
__declspec(dllimport) void     KeReleaseSpinLock(KSPIN_LOCK *SpinLock, KIRQL NewIrql);
__declspec(dllimport) void     KeRevertToUserGroupAffinityThread(GROUP_AFFINITY *Prev);
__declspec(dllimport) LONG     KeSetEvent(KEVENT *Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) void     KeSetSystemGroupAffinityThread(GROUP_AFFINITY *Affinity, GROUP_AFFINITY *Prev);
__declspec(dllimport) void     KeStallExecutionProcessor(ULONG Microseconds);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG WaitReason, char WaitMode,
                                                     BOOLEAN Alertable, LARGE_INTEGER *Timeout);
__declspec(dllimport) PVOID    MmMapIoSpace(ULONGLONG PhysicalAddress, SIZE_T NumberOfBytes, ULONG CacheType);
__declspec(dllimport) void     MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) void     ObDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ACCESS_MASK DesiredAccess,
                                                         PVOID ObjectType, char AccessMode,
                                                         PVOID *Object, PVOID HandleInformation);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess,
                                                    POBJECT_ATTRIBUTES ObjectAttributes,
                                                    HANDLE ProcessHandle, PVOID ClientId,
                                                    PKSTART_ROUTINE StartRoutine, PVOID StartContext);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) void     RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ACCESS_MASK DesiredAccess,
                                            POBJECT_ATTRIBUTES ObjectAttributes, IO_STATUS_BLOCK *IoStatusBlock,
                                            LARGE_INTEGER *AllocationSize, ULONG FileAttributes,
                                            ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions,
                                            PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext,
                                           IO_STATUS_BLOCK *IoStatusBlock, PVOID Buffer, ULONG Length,
                                           LARGE_INTEGER *ByteOffset, ULONG *Key);

#define O1A_POOL_TAG 0x41314F56U /* 'VO1A' */
#define O1A_LOG_SIZE 4096U

/* =========================================================================
 * Freestanding Memory & Atomic Helpers (0 SIMD/FP)
 * ========================================================================= */

static void v_memzero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static void v_memcpy(void *dst, const void *src, size_t n) {
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const volatile uint8_t *s = (const volatile uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

void *memset(void *dst, int v, size_t n) {
    volatile uint8_t *b = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) b[i] = (uint8_t)v;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n) {
    v_memcpy(dst, src, n);
    return dst;
}

static inline LONG a_inc32(volatile LONG *p) {
    return __atomic_add_fetch(p, 1, __ATOMIC_ACQ_REL);
}

static inline LONG a_dec32(volatile LONG *p) {
    return __atomic_sub_fetch(p, 1, __ATOMIC_ACQ_REL);
}

static inline LONG a_xchg32(volatile LONG *p, LONG v) {
    return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL);
}

static inline LONG a_load32(const volatile LONG *p) {
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static inline void a_store32(volatile LONG *p, LONG v) {
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}

/* =========================================================================
 * Guarded MMIO
 * ========================================================================= */

typedef struct {
    volatile uint8_t *va;
    SIZE_T            len;
    uint32_t          safe_limit;
} O1V_MMIO;

static int v_map(O1V_MMIO *m, uint64_t pa, SIZE_T len, uint32_t safe_limit) {
    m->va = (volatile uint8_t *)MmMapIoSpace(pa, len, (ULONG)MmNonCached);
    m->len = m->va ? len : 0u;
    m->safe_limit = m->va ? safe_limit : 0u;
    return m->va != NULL;
}

static void v_unmap(O1V_MMIO *m) {
    if (m->va) {
        MmUnmapIoSpace((PVOID)m->va, m->len);
        m->va = NULL;
        m->len = 0u;
        m->safe_limit = 0u;
    }
}

static inline uint32_t v_rd32(const O1V_MMIO *m, uint32_t off) {
    if (!m || !m->va || off + 4u > m->safe_limit) return 0xDEAD0600u;
    uint32_t val = *(const volatile uint32_t *)(m->va + off);
    __asm__ volatile("dsb ld" ::: "memory");
    return val;
}

static inline void v_wr32(const O1V_MMIO *m, uint32_t off, uint32_t val) {
    if (!m || !m->va || off + 4u > m->safe_limit) return;
    __asm__ volatile("dsb st" ::: "memory");
    *(volatile uint32_t *)(m->va + off) = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

/* =========================================================================
 * Adapter & Subdevice Contexts
 * ========================================================================= */

#define O1A_SAMPLE_RATE         48000U
#define O1A_CHANNELS            2U
#define O1A_BITS_PER_SAMPLE     16U
#define O1A_BLOCK_ALIGN         4U
#define O1A_BYTES_PER_SEC       (O1A_SAMPLE_RATE * O1A_BLOCK_ALIGN) /* 192000 */
#define O1A_ADSP_PERIOD_FRAMES  960U                                /* 20 ms */
#define O1A_ADSP_PERIOD_BYTES   (O1A_ADSP_PERIOD_FRAMES * 4U)       /* 3840 B */
#define O1A_ADSP_PERIODS        8U                                  /* 160 ms ring */
#define O1A_ADSP_PREFILL        2U                                  /* 40 ms prefill */
#define O1A_ADSP_DDR_PA         0x49290000ULL
#define O1A_ADSP_DDR_SIZE       65536U

#define O1A_VOL_MIN_DB_FIXED    (-45 * 65536) /* -45.0 dB (ideal Windows audio-taper dynamic range) */
#define O1A_VOL_MAX_DB_FIXED    (0)           /*   0.0 dB -> -9.0 dB on CS35L43 */
#define O1A_VOL_STEP_DB_FIXED   (16384)       /*   0.25 dB fine step */
#define O1A_VOL_DEFAULT_FIXED   (-12 * 65536) /* -12.0 dB -> -21.0 dB on CS35L43 */

#define O1A_MIC_VOL_MIN_FIXED   (-32 * 65536) /* -32.0 dB */
#define O1A_MIC_VOL_MAX_FIXED   (20 * 65536)  /* +20.0 dB */
#define O1A_MIC_VOL_STEP_FIXED  (32768)       /*   0.5 dB step (matches Madera ADC digital vol) */
#define O1A_MIC_VOL_DEFAULT     (0)           /*   0.0 dB */

#define O1A_MAX_NOTIF_EVENTS    8U

typedef struct _O1AUDIO_ADAPTER O1AUDIO_ADAPTER;
typedef struct _O1WAVE_STREAM   O1WAVE_STREAM;

typedef struct _O1MINIPORT_WAVE {
    const IMiniportWaveRTVtbl *lpVtbl;
    volatile LONG              refCount;
    O1AUDIO_ADAPTER           *adapter;
    PPORTWAVERT                port;
} O1MINIPORT_WAVE;

typedef struct _O1MINIPORT_TOPO {
    const IMiniportTopologyVtbl *lpVtbl;
    volatile LONG                refCount;
    O1AUDIO_ADAPTER             *adapter;
    PPORTTOPOLOGY                port;
} O1MINIPORT_TOPO;

typedef struct _O1POWER_MGMT {
    const IAdapterPowerManagementVtbl *lpVtbl;
    volatile LONG                      refCount;
    O1AUDIO_ADAPTER                   *adapter;
} O1POWER_MGMT;

struct _O1WAVE_STREAM {
    const IMiniportWaveRTStreamNotificationVtbl *lpVtbl;
    volatile LONG       refCount;
    O1AUDIO_ADAPTER    *adapter;
    PPORTWAVERTSTREAM   portStream;
    int                 isCapture;
    ULONG               channels;
    ULONG               bitsPerSample;
    ULONG               blockAlign;

    PMDL                mdl;
    uint8_t            *waveVa;
    ULONG               waveBufSize;
    ULONG               notifCount;

    KSSTATE             state;
    KSPIN_LOCK          lock;
    ULONGLONG           playOffset;
    ULONGLONG           writeOffset;

    PKEVENT             notifEvents[O1A_MAX_NOTIF_EVENTS];
    ULONG               notifEventCount;

    HANDLE              threadHandle;
    PVOID               threadObj;
    KEVENT              wakeEvent;
    KEVENT              idleEvent;
    volatile LONG       threadStop;
    volatile LONG       streamRunning;
    int                 timerBoosted;

    uint8_t             adspStage[O1A_ADSP_PERIOD_BYTES];
    ULONG               adspStageFill;
    uint32_t            adspWrPeriods;
    uint32_t            capRdPeriods;
};

struct _O1AUDIO_ADAPTER {
    PDEVICE_OBJECT      fdo;
    KMUTEX              hwLock;
    int                 hwMapped;
    int                 hwReady;
    int                 hwStreaming;
    int                 ampsPowered;
    volatile LONG       faultTripped;

    /* CS47L92 Mic & ADSP Capture state */
    int                 micProbed;
    int                 micReady;
    int                 micActive;
    int                 capStreaming;
    uint16_t            micDevId;
    uint16_t            micBootRaw;
    uint32_t            i2c2ClkOk;
    uint32_t            i2c2CompType;
    int32_t             ffaPin227Rc;
    int32_t             ffaPin228Rc;
    int32_t             micLastErr;
    uint16_t            ffaHostId;
    uint32_t            capPeriodsRx;
    uint32_t            capPeakAbs;
    uint32_t            capRms;

    O1V_MMIO            blks[O1V_BLK_COUNT];
    O1V_MMIO            perirIoc;
    O1V_MMIO            gpioPeri;
    O1V_MMIO            i2c0;
    O1V_MMIO            i2c1;
    O1V_MMIO            i2c2;
    uint32_t            lastAbrtSrc;

    volatile uint8_t   *adspDdrVa;
    uint32_t            adspDdrPa;
    volatile uint8_t   *adspCapDdrVa;
    uint32_t            adspCapDdrPa;

    HANDLE              spmiSyncHandle;
    KEVENT             *spmiSyncEvent;
    O1VOps              ops;

    /* Shared Topology volume / mute state (atomic-safe) */
    volatile LONG       winVolFixed[2];
    volatile LONG       muted;
    volatile LONG       volDirty;
    volatile LONG       micVolFixed[2];
    volatile LONG       micMuted;
    volatile LONG       micVolDirty;

    /* Embedded subdevice objects */
    O1MINIPORT_WAVE     miniWave;
    O1MINIPORT_TOPO     miniTopo;
    O1POWER_MGMT        powerMgmt;
    O1WAVE_STREAM      *activeStream;
    O1WAVE_STREAM      *activeCaptureStream;

    /* Ring log for diagnostics & C:\Windows\O1Drivers\o1audio.log */
    uint32_t            logLen;
    char                logBuf[O1A_LOG_SIZE];
};

static O1AUDIO_ADAPTER  g_adapter;
static PDEVICE_OBJECT   g_controlDo            = NULL;
static PDRIVER_DISPATCH g_origCreateDispatch   = NULL;
static PDRIVER_DISPATCH g_origCloseDispatch    = NULL;
static PDRIVER_DISPATCH g_origIoctlDispatch    = NULL;
static PDRIVER_DISPATCH g_origPnpDispatch      = NULL;
static PDRIVER_DISPATCH g_origShutdownDispatch = NULL;

/* =========================================================================
 * Diagnostic Ring Logger + Best-Effort C:\Windows\O1Drivers\o1audio.log
 * ========================================================================= */

static void v_log_ch(O1AUDIO_ADAPTER *e, char c) {
    if (e->logLen + 1u < O1A_LOG_SIZE) {
        e->logBuf[e->logLen++] = c;
        e->logBuf[e->logLen] = '\0';
    }
}

static void v_log_str(O1AUDIO_ADAPTER *e, const char *s) {
    while (*s) v_log_ch(e, *s++);
}

static void v_log_hex(O1AUDIO_ADAPTER *e, uint32_t v, unsigned digits) {
    static const char hx[] = "0123456789ABCDEF";
    for (unsigned i = digits; i > 0u; --i) {
        v_log_ch(e, hx[(v >> ((i - 1u) * 4u)) & 0xFu]);
    }
}

static void v_log_dec(O1AUDIO_ADAPTER *e, int32_t v) {
    char tmp[16];
    unsigned n = 0u;
    uint32_t u = (v < 0) ? (uint32_t)(-v) : (uint32_t)v;
    if (v < 0) v_log_ch(e, '-');
    if (u == 0u) { v_log_ch(e, '0'); return; }
    while (u > 0u && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (n > 0u) v_log_ch(e, tmp[--n]);
}

static void v_log_flush_file(O1AUDIO_ADAPTER *e) {
    if (!e || e->logLen == 0u) return;
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Windows\\O1Drivers\\o1audio.log");
    OBJECT_ATTRIBUTES oa;
    v_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    HANDLE fh = NULL;
    IO_STATUS_BLOCK iosb;
    v_memzero(&iosb, sizeof(iosb));
    NTSTATUS st = ZwCreateFile(&fh, FILE_WRITE_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                               FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF,
                               FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0u);
    if (NT_SUCCESS(st) && fh) {
        (void)ZwWriteFile(fh, NULL, NULL, NULL, &iosb, e->logBuf, e->logLen, NULL, NULL);
        (void)ZwClose(fh);
    }
}

/* Map Windows 1/65536 dB [-64 dB..0 dB] to CS35L43 eighth-dB [-632..-120],
 * strictly clamped to hard anti-burn ceiling CS35L43_DIG_VOL_SAFE_MAX_8DB (-15.0 dB). */
static int32_t o1_win_vol_to_cs35l43_8db(LONG win_fixed) {
    if (win_fixed > O1A_VOL_MAX_DB_FIXED) win_fixed = O1A_VOL_MAX_DB_FIXED;
    if (win_fixed < O1A_VOL_MIN_DB_FIXED) win_fixed = O1A_VOL_MIN_DB_FIXED;
    int32_t rel8 = (int32_t)(win_fixed / 8192);
    int32_t hw8 = CS35L43_DIG_VOL_SAFE_MAX_8DB + rel8;
    if (hw8 > CS35L43_DIG_VOL_SAFE_MAX_8DB) hw8 = CS35L43_DIG_VOL_SAFE_MAX_8DB;
    if (hw8 < -816) hw8 = -816;
    return hw8;
}

static int32_t o1_adapter_cur_vol_8db(const O1AUDIO_ADAPTER *a) {
    LONG l = a_load32(&a->winVolFixed[0]);
    LONG r = a_load32(&a->winVolFixed[1]);
    LONG avg = (l / 2) + (r / 2);
    return o1_win_vol_to_cs35l43_8db(avg);
}

/* =========================================================================
 * Hardware Ops Callbacks (Proven Live on Xiaomi Pad 7S Pro)
 * ========================================================================= */

static void v_delay_us(void *ctx, uint32_t us) {
    (void)ctx;
    if (us >= 2000u) {
        LARGE_INTEGER li;
        li.QuadPart = -((LONGLONG)us * 10LL);
        (void)KeDelayExecutionThread(0, 0, &li);
    } else if (us > 0u) {
        KeStallExecutionProcessor(us);
    }
}

static uint32_t cb_mmio_rd32(void *ctx, O1VBlk blk, uint32_t off) {
    O1AUDIO_ADAPTER *e = (O1AUDIO_ADAPTER *)ctx;
    if (blk >= O1V_BLK_COUNT || !o1v_mmio_offset_safe(blk, off)) return 0xDEAD0600u;
    return v_rd32(&e->blks[blk], off);
}

static void cb_mmio_wr32(void *ctx, O1VBlk blk, uint32_t off, uint32_t val) {
    O1AUDIO_ADAPTER *e = (O1AUDIO_ADAPTER *)ctx;
    if (blk >= O1V_BLK_COUNT || !o1v_mmio_offset_safe(blk, off)) return;
    v_wr32(&e->blks[blk], off, val);
}

static int cb_gpio_set(void *ctx, uint32_t gpio, int high) {
    O1AUDIO_ADAPTER *e = (O1AUDIO_ADAPTER *)ctx;
    uint32_t bank_off = 0u, bit = 0u;
    if (gpio >= 81u && gpio <= 112u)       { bank_off = 0x000u; bit = gpio - 81u; }
    else if (gpio >= 113u && gpio <= 144u) { bank_off = 0x080u; bit = gpio - 113u; }
    else if (gpio >= 145u && gpio <= 170u) { bank_off = 0x100u; bit = gpio - 145u; }
    else return -1;

    uint32_t sub = bit & 15u;
    uint32_t dr_off = bank_off + ((bit < 16u) ? 0x08u : 0x0Cu);
    uint32_t dr_val = (1u << (sub + 16u)) | (high ? (1u << sub) : 0u);
    v_wr32(&e->gpioPeri, dr_off, dr_val);
    uint32_t ddr = v_rd32(&e->gpioPeri, bank_off + 0x04u);
    v_wr32(&e->gpioPeri, bank_off + 0x04u, ddr | (1u << bit));
    return 0;
}

static int dw_i2c_set_en(const O1V_MMIO *b, int en) {
    v_wr32(b, 0x6Cu, en ? 1u : 0u);
    for (uint32_t i = 0; i < 400u; ++i) {
        if ((v_rd32(b, 0x9Cu) & 1u) == (uint32_t)(en ? 1u : 0u)) return 1;
        KeStallExecutionProcessor(10u);
    }
    return 0;
}

static int dw_i2c_xfer_raw(O1AUDIO_ADAPTER *e, const O1V_MMIO *b, uint8_t addr7,
                           const uint8_t *tx, uint32_t tx_len,
                           uint8_t *rx, uint32_t rx_len)
{
    e->lastAbrtSrc = 0u;
    if (!b || !b->va) return -1;
    if (v_rd32(b, 0xFCu) != 0x44570140u) return -2;
    for (uint32_t i = 0; i < 2000u; ++i) {
        if ((v_rd32(b, 0x70u) & 0x21u) == 0u) break;
        KeStallExecutionProcessor(10u);
    }
    if (!dw_i2c_set_en(b, 0)) return -3;
    v_wr32(b, 0x30u, 0u);
    v_wr32(b, 0x00u, 0x65u); /* Fast Master 400kHz + Restart + SlaveDis */
    v_wr32(b, 0x1Cu, 0x58u);
    v_wr32(b, 0x20u, 0xA4u);
    v_wr32(b, 0x04u, (uint32_t)(addr7 & 0x7Fu));
    (void)v_rd32(b, 0x9Cu);
    (void)v_rd32(b, 0x40u);
    if (!dw_i2c_set_en(b, 1)) return -4;
    for (uint32_t i = 0; i < 64u && v_rd32(b, 0x78u) != 0u; ++i) (void)v_rd32(b, 0x10u);

    int aborted = 0;
    for (uint32_t i = 0; i < tx_len; ++i) {
        uint32_t wait = 0u;
        while ((v_rd32(b, 0x70u) & (1u << 1)) == 0u && wait < 2000u) {
            if (v_rd32(b, 0x34u) & (1u << 6)) { e->lastAbrtSrc = v_rd32(b, 0x80u); (void)v_rd32(b, 0x54u); aborted = 1; break; }
            KeStallExecutionProcessor(10u);
            wait++;
        }
        if (aborted || wait >= 2000u) { aborted = 1; break; }
        uint32_t cmd = (uint32_t)tx[i];
        if (rx_len == 0u && i + 1u == tx_len) cmd |= 0x200u;
        v_wr32(b, 0x10u, cmd);
    }

    uint32_t r_issued = 0u, r_got = 0u, elapsed = 0u;
    while (!aborted && r_got < rx_len && elapsed < 30000u) {
        if (v_rd32(b, 0x34u) & (1u << 6)) { e->lastAbrtSrc = v_rd32(b, 0x80u); (void)v_rd32(b, 0x54u); aborted = 1; break; }
        while (r_issued < rx_len && (r_issued - r_got) < 8u) {
            uint32_t cmd = 0x100u;
            if (r_issued == 0u) cmd |= 0x400u;
            if (r_issued + 1u == rx_len) cmd |= 0x200u;
            v_wr32(b, 0x10u, cmd);
            r_issued++;
        }
        int got = 0;
        while (r_got < rx_len && (v_rd32(b, 0x70u) & (1u << 3))) {
            rx[r_got++] = (uint8_t)(v_rd32(b, 0x10u) & 0xFFu);
            got = 1;
        }
        if (!got && r_got < rx_len) { KeStallExecutionProcessor(10u); elapsed += 10u; }
    }

    int ok = 0;
    if (!aborted && r_got == rx_len) {
        for (uint32_t s = 0; s < 2500u; ++s) {
            uint32_t raw = v_rd32(b, 0x34u);
            if (raw & (1u << 6)) { e->lastAbrtSrc = v_rd32(b, 0x80u); (void)v_rd32(b, 0x54u); break; }
            uint32_t st = v_rd32(b, 0x70u);
            if ((raw & (1u << 9)) && (st & (1u << 5)) == 0u) { ok = 1; break; }
            KeStallExecutionProcessor(10u);
        }
    }
    if (!ok && e->lastAbrtSrc == 0u) e->lastAbrtSrc = v_rd32(b, 0x80u) | (v_rd32(b, 0x70u) << 16);
    (void)v_rd32(b, 0x40u);
    (void)dw_i2c_set_en(b, 0);
    return ok ? 0 : -5;
}

static int cb_i2c_rd32_be(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t *out) {
    O1AUDIO_ADAPTER *e = (O1AUDIO_ADAPTER *)ctx;
    if (!out || !o1v_i2c_allowed(bus, addr7)) return -1;
    const O1V_MMIO *b = (bus == 0u) ? &e->i2c0 : &e->i2c1;
    uint8_t tx[4] = {
        (uint8_t)(reg32 >> 24), (uint8_t)(reg32 >> 16),
        (uint8_t)(reg32 >> 8),  (uint8_t)(reg32)
    };
    uint8_t rx[4] = { 0, 0, 0, 0 };
    int rc = dw_i2c_xfer_raw(e, b, addr7, tx, 4u, rx, 4u);
    if (rc == 0) {
        *out = ((uint32_t)rx[0] << 24) | ((uint32_t)rx[1] << 16) |
               ((uint32_t)rx[2] << 8)  | ((uint32_t)rx[3]);
    }
    return rc;
}

static int cb_i2c_wr32_be(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint32_t val) {
    O1AUDIO_ADAPTER *e = (O1AUDIO_ADAPTER *)ctx;
    if (!o1v_i2c_allowed(bus, addr7)) return -1;
    const O1V_MMIO *b = (bus == 0u) ? &e->i2c0 : &e->i2c1;
    uint8_t tx[8] = {
        (uint8_t)(reg32 >> 24), (uint8_t)(reg32 >> 16),
        (uint8_t)(reg32 >> 8),  (uint8_t)(reg32),
        (uint8_t)(val >> 24),   (uint8_t)(val >> 16),
        (uint8_t)(val >> 8),    (uint8_t)(val)
    };
    return dw_i2c_xfer_raw(e, b, addr7, tx, 8u, NULL, 0u);
}

/* CS47L92 (Madera) on dw_i2c2: 32-bit BE reg addr (4 B) + 16-bit BE data (2 B) */
static int cb_i2c_rd16_be32(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint16_t *out) {
    O1AUDIO_ADAPTER *e = (O1AUDIO_ADAPTER *)ctx;
    if (!out || bus != 2u || !o1v_i2c_allowed(bus, addr7)) return -1;
    uint8_t tx[4] = {
        (uint8_t)(reg32 >> 24), (uint8_t)(reg32 >> 16),
        (uint8_t)(reg32 >> 8),  (uint8_t)(reg32)
    };
    uint8_t rx[2] = { 0, 0 };
    int rc = dw_i2c_xfer_raw(e, &e->i2c2, addr7, tx, 4u, rx, 2u);
    if (rc == 0) {
        *out = (uint16_t)(((uint16_t)rx[0] << 8) | (uint16_t)rx[1]);
    }
    return rc;
}

static int cb_i2c_wr16_be32(void *ctx, uint8_t bus, uint8_t addr7, uint32_t reg32, uint16_t val) {
    O1AUDIO_ADAPTER *e = (O1AUDIO_ADAPTER *)ctx;
    if (bus != 2u || !o1v_i2c_allowed(bus, addr7)) return -1;
    uint8_t tx[6] = {
        (uint8_t)(reg32 >> 24), (uint8_t)(reg32 >> 16),
        (uint8_t)(reg32 >> 8),  (uint8_t)(reg32),
        (uint8_t)(val >> 8),    (uint8_t)(val)
    };
    return dw_i2c_xfer_raw(e, &e->i2c2, addr7, tx, 6u, NULL, 0u);
}

/* xsp1 (0x8001) FF-A SMC helper — exact proven sequence from o1tee.c, CPU0-pinned under O1SpmiFfaSync */
static void v_ffa_smc_raw(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7,
                          uint64_t out[8])
{
    register uint64_t x0 __asm__("x0") = a0;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    register uint64_t x4 __asm__("x4") = a4;
    register uint64_t x5 __asm__("x5") = a5;
    register uint64_t x6 __asm__("x6") = a6;
    register uint64_t x7 __asm__("x7") = a7;
    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
                       "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
                     :: "memory");
    out[0] = x0; out[1] = x1; out[2] = x2; out[3] = x3;
    out[4] = x4; out[5] = x5; out[6] = x6; out[7] = x7;
}

static void v_spmi_lock(O1AUDIO_ADAPTER *e);
static void v_spmi_unlock(O1AUDIO_ADAPTER *e);

static int cb_ffa_pinmux_set(void *ctx, uint32_t pad, uint32_t func) {
    O1AUDIO_ADAPTER *e = (O1AUDIO_ADAPTER *)ctx;
    uint64_t out[8];
    GROUP_AFFINITY ga, prev;
    v_memzero(&ga, sizeof(ga));
    v_memzero(&prev, sizeof(prev));
    ga.Mask = 1ULL; /* CPU0 */
    ga.Group = 0u;

    v_spmi_lock(e);
    KeSetSystemGroupAffinityThread(&ga, &prev);

    if (e->ffaHostId == 0u) {
        v_ffa_smc_raw(O1V_FFA_VERSION_32, 0x00010001ULL, 0, 0, 0, 0, 0, 0, out);
        v_ffa_smc_raw(O1V_FFA_ID_GET_32, 0, 0, 0, 0, 0, 0, 0, out);
        if ((uint32_t)out[0] == (uint32_t)O1V_FFA_SUCCESS_32) {
            e->ffaHostId = (uint16_t)(out[2] & 0xFFFFu);
        }
    }

    uint64_t route = ((uint64_t)e->ffaHostId << 16) | (uint64_t)O1V_FFA_XSP1_ID;
    v_ffa_smc_raw(O1V_FFA_DIRECT_REQ_64, route, 0,
                  O1V_FFA_FID_IOC_FUNC_SET, (uint64_t)pad, (uint64_t)func, 0, 0, out);
    for (unsigned i = 0; i < 64u && (uint32_t)out[0] == (uint32_t)O1V_FFA_INTERRUPT_32; ++i) {
        uint64_t run_arg = out[1] ? out[1] : ((uint64_t)O1V_FFA_XSP1_ID << 16);
        v_ffa_smc_raw(O1V_FFA_RUN_32, run_arg, 0, 0, 0, 0, 0, 0, out);
    }

    KeRevertToUserGroupAffinityThread(&prev);
    v_spmi_unlock(e);

    if (out[0] != O1V_FFA_DIRECT_RESP_64) {
        return (out[0] == O1V_FFA_ERROR_32) ? (int)(int32_t)out[2] : -100;
    }
    return (int)(int32_t)out[3];
}

static int v_enable_i2c_clk(O1AUDIO_ADAPTER *e, uint32_t bit) {
    uint32_t mask = 1u << bit;
    O1V_MMIO *crg = &e->blks[O1V_BLK_PERI_CRG];
    if ((v_rd32(crg, 0x018u) & mask) == 0u) v_wr32(crg, 0x010u, mask);
    if ((v_rd32(crg, 0x028u) & mask) == 0u) v_wr32(crg, 0x020u, mask);
    if ((v_rd32(crg, 0x118u) & mask) == 0u) v_wr32(crg, 0x110u, mask);
    if ((v_rd32(crg, 0x128u) & mask) == 0u) v_wr32(crg, 0x120u, mask);
    KeStallExecutionProcessor(100u);
    uint32_t all = v_rd32(crg, 0x018u) & v_rd32(crg, 0x028u) &
                   v_rd32(crg, 0x118u) & v_rd32(crg, 0x128u);
    return (all & mask) != 0u;
}

static void v_spmi_lock(O1AUDIO_ADAPTER *e) {
    if (e->spmiSyncEvent) {
        LARGE_INTEGER to;
        to.QuadPart = -5000000LL;
        (void)KeWaitForSingleObject(e->spmiSyncEvent, 0, 0, 0, &to);
    }
}

static void v_spmi_unlock(O1AUDIO_ADAPTER *e) {
    if (e->spmiSyncEvent) (void)KeSetEvent(e->spmiSyncEvent, 0, 0);
}

static int v_send_adsp_msg(O1AUDIO_ADAPTER *e, const uint8_t *msg, uint32_t len) {
    int rc = o1v_ipc_ring_put(&e->ops, msg, len);
    if (rc != 0) return rc;
    return o1v_ipcm_send_doorbell(&e->ops, msg, len);
}

/* =========================================================================
 * Hardware Bringup (Probe, ADSP Boot, I2S7/I2S8 Mux, Stream Start/Stop)
 * ========================================================================= */

static void v_hw_bringup_locked(O1AUDIO_ADAPTER *e) {
    if (!e->hwMapped) return;

    /* 1. Enable PMIC mldo8 via NS SPMI Ch1 under O1SpmiFfaSync */
    uint8_t mldo[4] = { 0, 0, 0, 0 };
    v_spmi_lock(e);
    if (o1v_spmi_read(&e->ops, O1V_SPMI_USID_MPMIC, O1V_SPMI_REG_MLDO8_EN, mldo, 4u) == 0) {
        if ((mldo[0] & 1u) == 0u) {
            (void)o1v_spmi_write1(&e->ops, O1V_SPMI_USID_MPMIC, O1V_SPMI_REG_MLDO8_EN, (uint8_t)(mldo[0] | 1u));
        }
    }
    v_spmi_unlock(e);
    v_delay_us(e, 2000u);

    /* 2. Enable I2C0/I2C1 clocks & PRJ-060 safe (<0x800) pinmux */
    (void)v_enable_i2c_clk(e, 0u);
    (void)v_enable_i2c_clk(e, 1u);

    static const uint32_t ioc_i2c_offs[4] = {
        O1V_PERIR_IOC_I2C0_SCL, O1V_PERIR_IOC_I2C0_SDA,
        O1V_PERIR_IOC_I2C1_SCL, O1V_PERIR_IOC_I2C1_SDA
    };
    for (int i = 0; i < 4; ++i) {
        uint32_t v = v_rd32(&e->perirIoc, ioc_i2c_offs[i]);
        v_wr32(&e->perirIoc, ioc_i2c_offs[i], (v & ~0xFFu) | 0x10u);
    }

    uint32_t v;
    v = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO155);          cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO155,          (v & ~7u) | 0u);
    v = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO109);          cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO109,          (v & ~7u) | 0u);
    v = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO110);          cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO110,          (v & ~7u) | 0u);
    v = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO122);          cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO122,          (v & ~7u) | 0u);
    v = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO116_I2C0_SCL); cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO116_I2C0_SCL, (v & ~7u) | 1u);
    v = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO117_I2C0_SDA); cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO117_I2C0_SDA, (v & ~7u) | 1u);
    v = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO120_I2C1_SCL); cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO120_I2C1_SCL, (v & ~7u) | 1u);
    v = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO121_I2C1_SDA); cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO121_I2C1_SDA, (v & ~7u) | 1u);

    /* 3. Enable level shifters + reset pulse & unconditionally mute all 6x CS35L43 */
    (void)cb_gpio_set(e, O1V_GPIO_AMP_EN0, 1);
    (void)cb_gpio_set(e, O1V_GPIO_AMP_EN1, 1);
    (void)cb_gpio_set(e, O1V_GPIO_AMP_EN2, 1);
    (void)cb_gpio_set(e, O1V_GPIO_AMP_RESET, 0);
    v_delay_us(e, 2500u);
    (void)cb_gpio_set(e, O1V_GPIO_AMP_RESET, 1);
    v_delay_us(e, 5000u);
    o1v_cs35l43_mute_all(&e->ops);
    e->ampsPowered = 0;

    /* 4. Mux I2S7 (GPIO_041..044) & I2S8 (GPIO_045..048) to func 2 on LPIS_IOM (<0x800 safe) */
    for (uint32_t i = 0; i < 4u; ++i) {
        uint32_t off7 = O1V_LPIS_IOM_I2S7_BASE + i * 4u;
        uint32_t off8 = O1V_LPIS_IOM_I2S8_BASE + i * 4u;
        uint32_t v7 = cb_mmio_rd32(e, O1V_BLK_LPIS_IOM, off7);
        uint32_t v8 = cb_mmio_rd32(e, O1V_BLK_LPIS_IOM, off8);
        cb_mmio_wr32(e, O1V_BLK_LPIS_IOM, off7, (v7 & ~7u) | 2u);
        cb_mmio_wr32(e, O1V_BLK_LPIS_IOM, off8, (v8 & ~7u) | 2u);
    }

    /* 5. Idempotent HiFi5 ADSP boot (skip copy if already running with a0 in {1,2}) */
    uint32_t a0 = cb_mmio_rd32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_STATUS);
    if (a0 != 1u && a0 != 2u) {
        o1v_ipc_ring_init(&e->ops);
        volatile uint64_t *src = (volatile uint64_t *)MmMapIoSpace(O1V_PA_ADSP_IMG, O1V_ADSP_IMG_SIZE, 0u);
        volatile uint64_t *dst = (volatile uint64_t *)MmMapIoSpace(O1V_PA_ADSP_RUN, O1V_ADSP_IMG_SIZE, 0u);
        if (src && dst && (src[0] & 0xFFFFFFFFULL) != 0ULL) {
            uint32_t nq = O1V_ADSP_IMG_SIZE / 8u;
            for (uint32_t i = 0; i < nq; ++i) dst[i] = src[i];
            __asm__ volatile("dsb sy" ::: "memory");
            MmUnmapIoSpace((PVOID)src, O1V_ADSP_IMG_SIZE);
            MmUnmapIoSpace((PVOID)dst, O1V_ADSP_IMG_SIZE);

            cb_mmio_wr32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_VOTE, 1u);
            uint32_t ack = 0u;
            if (o1v_vote_asp(&e->ops, 1u, &ack) == 0) {
                for (uint32_t ms = 0; ms < 1000u; ++ms) {
                    a0 = cb_mmio_rd32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_STATUS);
                    if (a0 == 1u || a0 == 2u) break;
                    v_delay_us(e, 2000u);
                }
            }
        } else {
            if (src) MmUnmapIoSpace((PVOID)src, O1V_ADSP_IMG_SIZE);
            if (dst) MmUnmapIoSpace((PVOID)dst, O1V_ADSP_IMG_SIZE);
        }
    }

    (void)o1v_ipc_rx_drain(&e->ops, NULL);
    e->hwReady = (a0 == 1u || a0 == 2u) ? 1 : 0;

    /* 6. Resilient CS47L92 Internal Mic bringup (dw_i2c2 @ 0x1A, MCLK1, I2S9/TDM9).
     * Never breaks speaker playback if CS47L92 fails to respond. */
    e->micProbed = 0;
    e->micReady  = 0;
    e->micActive = 0;
    e->micLastErr = 0;
    if (e->i2c2.va) {
        e->i2c2ClkOk = (uint32_t)v_enable_i2c_clk(e, 2u);
        e->i2c2CompType = v_rd32(&e->i2c2, 0xFCu);
        /* PRJ-060 SAFE: PAD_GPIO_227/228 (>= 0x800) strictly via xsp1 FF-A */
        e->ffaPin227Rc = cb_ffa_pinmux_set(e, O1V_PAD_I2C2_SCL, 1u);
        e->ffaPin228Rc = cb_ffa_pinmux_set(e, O1V_PAD_I2C2_SDA, 1u);
        /* PRJ-060 SAFE (< 0x800): PAD_GPIO_081 -> GPIO (CS47L92 RESET) */
        uint32_t g81 = cb_mmio_rd32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO081);
        cb_mmio_wr32(e, O1V_BLK_PERI_IOM, O1V_PERI_IOM_GPIO081, (g81 & ~7u) | 0u);
        /* PRJ-060 SAFE (< 0x800): 12.288 MHz MCLK1 (CDC_CLK) + I2S9/TDM9 pins */
        o1v_enable_mclk1_and_i2s9(&e->ops);

        uint16_t devid = 0u, boot_raw = 0u;
        int mrc = o1v_cs47l92_probe_init(&e->ops, &devid, &boot_raw);
        e->micDevId   = devid;
        e->micBootRaw = boot_raw;
        e->micProbed  = (devid >= 0x6360u && devid <= 0x6371u) ? 1 : 0;
        e->micReady   = (mrc == 0) ? 1 : 0;
        e->micLastErr = mrc;

        uint16_t fll_raw2 = 0u, cp_ctl = 0u, cp_v = 0u, gp5 = 0u, gp7 = 0u;
        (void)o1v_cs47l92_rd(&e->ops, CS47L92_REG_IRQ1_RAW_STATUS_2, &fll_raw2);
        (void)o1v_cs47l92_rd(&e->ops, CS47L92_REG_MIC_CHARGE_PUMP_CTL, &cp_ctl);
        (void)o1v_cs47l92_rd(&e->ops, CS47L92_REG_MIC_CHARGE_PUMP_1, &cp_v);
        (void)o1v_cs47l92_rd(&e->ops, CS47L92_REG_GPIO5_CTRL_1, &gp5);
        (void)o1v_cs47l92_rd(&e->ops, CS47L92_REG_GPIO7_CTRL_1, &gp7);
        uint32_t lms_ro  = cb_mmio_rd32(e, O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC_RO);
        uint32_t lms_gt  = cb_mmio_rd32(e, O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC_GT);
        uint32_t lms_div = cb_mmio_rd32(e, O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC_DIV);
        uint32_t lms_mux = cb_mmio_rd32(e, O1V_BLK_LMS_CRG, O1V_LMS_CRG_CLK_CODEC_MUX);

        v_log_str(e, "[o1audio v1.0.2.7] ADSP_ready="); v_log_dec(e, e->hwReady);
        v_log_str(e, " I2C2_clk="); v_log_dec(e, (int32_t)e->i2c2ClkOk);
        v_log_str(e, " comp=0x"); v_log_hex(e, e->i2c2CompType, 8u);
        v_log_str(e, " ffa227="); v_log_dec(e, e->ffaPin227Rc);
        v_log_str(e, " ffa228="); v_log_dec(e, e->ffaPin228Rc);
        v_log_str(e, " CS47L92_id=0x"); v_log_hex(e, (uint32_t)devid, 4u);
        v_log_str(e, " boot=0x"); v_log_hex(e, (uint32_t)boot_raw, 4u);
        v_log_str(e, " fll2=0x"); v_log_hex(e, (uint32_t)fll_raw2, 4u);
        v_log_str(e, " cp="); v_log_hex(e, (uint32_t)cp_ctl, 4u);
        v_log_str(e, "/"); v_log_hex(e, (uint32_t)cp_v, 4u);
        v_log_str(e, " aifp="); v_log_hex(e, (uint32_t)gp5, 4u);
        v_log_str(e, "/"); v_log_hex(e, (uint32_t)gp7, 4u);
        v_log_str(e, " lms="); v_log_hex(e, lms_ro, 8u);
        v_log_str(e, "/"); v_log_hex(e, lms_gt, 8u);
        v_log_str(e, "/"); v_log_hex(e, lms_div, 8u);
        v_log_str(e, "/"); v_log_hex(e, lms_mux, 8u);
        v_log_str(e, " rc="); v_log_dec(e, mrc);
        v_log_str(e, " abrt=0x"); v_log_hex(e, e->lastAbrtSrc, 8u);
        v_log_str(e, "\r\n");
        v_log_flush_file(e);
    } else {
        e->micLastErr = -1;
        v_log_str(e, "[o1audio v1.0.2.0] I2C2 MMIO map failed; mic degraded\r\n");
        v_log_flush_file(e);
    }
}

static NTSTATUS v_hw_init(O1AUDIO_ADAPTER *e) {
    if (e->hwMapped) return STATUS_SUCCESS;

    int ok = 1;
    ok &= v_map(&e->blks[O1V_BLK_PERI_CRG],   O1V_PA_PERI_CRG,      0x1000u, 0x800u);
    ok &= v_map(&e->blks[O1V_BLK_PERI_IOM],   O1V_PA_PERI_IOM,      0x1000u, 0x800u);
    ok &= v_map(&e->blks[O1V_BLK_LPIS_IOM],   O1V_PA_LPIS_IOM,      0x1000u, 0x800u);
    ok &= v_map(&e->blks[O1V_BLK_LPIS_ACTRL], O1V_PA_LPIS_ACTRL,    0x1000u, 0x1000u);
    ok &= v_map(&e->blks[O1V_BLK_VOTE_MNG],   O1V_PA_VOTE_MNG_M1,   0x1000u, 0x1000u);
    ok &= v_map(&e->blks[O1V_BLK_IPC1_NS],    O1V_PA_PERI_IPC1_NS,  0x1000u, 0x1000u);
    ok &= v_map(&e->blks[O1V_BLK_SPMI],       O1V_PA_SPMI,          0x1000u, 0x1000u);
    ok &= v_map(&e->blks[O1V_BLK_IPC_RING],   O1V_PA_ADSP_IPC_RING, O1V_ADSP_IPC_RING_SIZE, O1V_ADSP_IPC_RING_SIZE);
    ok &= v_map(&e->blks[O1V_BLK_LMS_CRG],    O1V_PA_LMS_CRG,       0x1000u, 0x800u);
    ok &= v_map(&e->perirIoc,                 0xEC139000ULL,        0x1000u, 0x800u);
    ok &= v_map(&e->gpioPeri,                 O1V_PA_GPIO_PERI,     0x1000u, 0x1000u);
    ok &= v_map(&e->i2c0,                     O1V_PA_I2C0,          0x1000u, 0x1000u);
    ok &= v_map(&e->i2c1,                     O1V_PA_I2C1,          0x1000u, 0x1000u);

    /* Persistent shared DDR stream buffer at rsv_mem_adsp_share 0x49290000 (MmWriteCombined) */
    e->adspDdrVa = (volatile uint8_t *)MmMapIoSpace(O1A_ADSP_DDR_PA, O1A_ADSP_DDR_SIZE, (ULONG)MmWriteCombined);
    e->adspDdrPa = (uint32_t)O1A_ADSP_DDR_PA;
    ok &= (e->adspDdrVa != NULL);

    /* Non-fatal optional mic resources: dw_i2c2 + disjoint capture DDR ring (0x492A0000) */
    (void)v_map(&e->i2c2, O1V_PA_I2C2, 0x1000u, 0x1000u);
    e->adspCapDdrVa = (volatile uint8_t *)MmMapIoSpace(O1V_PA_ADSP_CAP_DDR, O1V_ADSP_CAP_DDR_SIZE, (ULONG)MmWriteCombined);
    e->adspCapDdrPa = (uint32_t)O1V_PA_ADSP_CAP_DDR;

    if (!ok) {
        if (e->adspCapDdrVa) { MmUnmapIoSpace((PVOID)e->adspCapDdrVa, O1V_ADSP_CAP_DDR_SIZE); e->adspCapDdrVa = NULL; }
        v_unmap(&e->i2c2);
        if (e->adspDdrVa) { MmUnmapIoSpace((PVOID)e->adspDdrVa, O1A_ADSP_DDR_SIZE); e->adspDdrVa = NULL; }
        for (int i = 0; i < O1V_BLK_COUNT; ++i) v_unmap(&e->blks[i]);
        v_unmap(&e->perirIoc); v_unmap(&e->gpioPeri); v_unmap(&e->i2c0); v_unmap(&e->i2c1);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    UNICODE_STRING spmiName;
    RtlInitUnicodeString(&spmiName, L"\\BaseNamedObjects\\O1SpmiFfaSync");
    e->spmiSyncEvent = IoCreateSynchronizationEvent(&spmiName, &e->spmiSyncHandle);

    e->ops.ctx            = e;
    e->ops.mmio_rd32      = cb_mmio_rd32;
    e->ops.mmio_wr32      = cb_mmio_wr32;
    e->ops.i2c_rd32_be    = cb_i2c_rd32_be;
    e->ops.i2c_wr32_be    = cb_i2c_wr32_be;
    e->ops.gpio_set       = cb_gpio_set;
    e->ops.delay_us       = v_delay_us;
    e->ops.i2c_rd16_be32  = cb_i2c_rd16_be32;
    e->ops.i2c_wr16_be32  = cb_i2c_wr16_be32;
    e->ops.ffa_pinmux_set = cb_ffa_pinmux_set;

    e->hwMapped = 1;
    v_hw_bringup_locked(e);
    return STATUS_SUCCESS;
}

static void v_hw_stream_stop_locked(O1AUDIO_ADAPTER *e) {
    if (!e->hwMapped) return;
    o1v_cs35l43_mute_all(&e->ops);
    e->ampsPowered = 0;
    if (e->hwStreaming) {
        uint8_t cmd_msg[8];
        o1v_build_stream_cmd8(cmd_msg, 3u, 9u); /* stop/pause */
        (void)v_send_adsp_msg(e, cmd_msg, sizeof(cmd_msg));
        v_delay_us(e, 8000u);
        o1v_build_stream_cmd8(cmd_msg, 1u, 0u); /* shutdown */
        (void)v_send_adsp_msg(e, cmd_msg, sizeof(cmd_msg));
        v_delay_us(e, 5000u);
        (void)o1v_ipc_rx_drain(&e->ops, NULL);
        e->hwStreaming = 0;
    }
}

static int v_hw_stream_start_locked(O1AUDIO_ADAPTER *e, uint32_t *init_wr_periods) {
    if (!e->hwMapped || !e->adspDdrVa) return -1;
    if (!e->hwReady) {
        v_hw_bringup_locked(e);
        if (!e->hwReady) return -2;
    }
    if (e->hwStreaming) v_hw_stream_stop_locked(e);
    a_store32(&e->faultTripped, 0);

    /* Zero 64 KiB shared DDR using aligned 32-bit stores */
    volatile uint32_t *zbuf = (volatile uint32_t *)e->adspDdrVa;
    for (uint32_t i = 0; i < (O1A_ADSP_DDR_SIZE / 4u); ++i) zbuf[i] = 0u;

    uint32_t hdr_pa  = e->adspDdrPa;
    uint32_t ring_pa = hdr_pa + 0x20u;
    uint32_t prefill = O1A_ADSP_PREFILL; /* 2 periods = 40 ms initial silence */

    /* Write header carefully: byte-by-byte for unaligned +0x09..+0x0C */
    *(volatile uint32_t *)(e->adspDdrVa + 0x04u) = prefill;
    e->adspDdrVa[0x09u] = (uint8_t)(O1A_ADSP_PERIOD_BYTES & 0xFFu);
    e->adspDdrVa[0x0Au] = (uint8_t)((O1A_ADSP_PERIOD_BYTES >> 8) & 0xFFu);
    e->adspDdrVa[0x0Bu] = (uint8_t)((O1A_ADSP_PERIOD_BYTES >> 16) & 0xFFu);
    e->adspDdrVa[0x0Cu] = (uint8_t)((O1A_ADSP_PERIOD_BYTES >> 24) & 0xFFu);
    __asm__ volatile("dsb sy" ::: "memory");

    (void)o1v_ipc_rx_drain(&e->ops, NULL);

    uint8_t startup_msg[129];
    o1v_build_stream_startup(startup_msg, hdr_pa, ring_pa, O1A_ADSP_PERIOD_BYTES, (uint16_t)O1A_ADSP_PERIODS);
    if (v_send_adsp_msg(e, startup_msg, sizeof(startup_msg)) != 0) return -3;
    v_delay_us(e, 15000u);
    (void)o1v_ipc_rx_drain(&e->ops, NULL);

    uint8_t cmd_msg[8];
    o1v_build_stream_cmd8(cmd_msg, 3u, 3u); /* start */
    if (v_send_adsp_msg(e, cmd_msg, sizeof(cmd_msg)) != 0) return -4;
    v_delay_us(e, 15000u);
    (void)o1v_ipc_rx_drain(&e->ops, NULL);

    e->hwStreaming = 1;
    if (init_wr_periods) *init_wr_periods = prefill;

    /* Enable 6x CS35L43 if not muted, strictly clamped <= -15.0 dB */
    if (!a_load32(&e->muted)) {
        int32_t vol8 = o1_adapter_cur_vol_8db(e);
        for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) {
            (void)o1v_cs35l43_enable_one_safe(&e->ops, O1V_AMPS[i].bus, O1V_AMPS[i].addr7,
                                              O1V_AMPS[i].slot, vol8);
        }
        e->ampsPowered = 1;
    } else {
        o1v_cs35l43_mute_all(&e->ops);
        e->ampsPowered = 0;
    }
    a_store32(&e->volDirty, 0);
    return 0;
}

static void v_hw_apply_volume_locked(O1AUDIO_ADAPTER *e) {
    if (!e->hwMapped || !e->hwStreaming || a_load32(&e->faultTripped)) return;
    if (a_load32(&e->muted)) {
        if (e->ampsPowered) {
            for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) {
                (void)cb_i2c_wr32_be(e, O1V_AMPS[i].bus, O1V_AMPS[i].addr7,
                                     CS35L43_REG_AMP_DIG_VOL, CS35L43_DIG_VOL_MUTE_VAL);
            }
        }
        return;
    }
    int32_t vol8 = o1_adapter_cur_vol_8db(e);
    if (!e->ampsPowered) {
        for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) {
            (void)o1v_cs35l43_enable_one_safe(&e->ops, O1V_AMPS[i].bus, O1V_AMPS[i].addr7,
                                              O1V_AMPS[i].slot, vol8);
        }
        e->ampsPowered = 1;
    } else {
        uint32_t reg_val = o1v_cs35l43_encode_safe_vol(vol8);
        for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) {
            (void)cb_i2c_wr32_be(e, O1V_AMPS[i].bus, O1V_AMPS[i].addr7,
                                 CS35L43_REG_AMP_DIG_VOL, reg_val);
        }
    }
}

static void v_hw_cap_stop_locked(O1AUDIO_ADAPTER *e) {
    if (!e->hwMapped) return;
    if (e->capStreaming) {
        uint8_t cmd_msg[8];
        o1v_build_capture_cmd8(cmd_msg, 3u, 9u); /* stop/pause */
        (void)v_send_adsp_msg(e, cmd_msg, sizeof(cmd_msg));
        v_delay_us(e, 8000u);
        o1v_build_capture_cmd8(cmd_msg, 1u, 0u); /* shutdown */
        (void)v_send_adsp_msg(e, cmd_msg, sizeof(cmd_msg));
        v_delay_us(e, 5000u);
        (void)o1v_ipc_rx_drain(&e->ops, NULL);
        e->capStreaming = 0;
    }
    if (e->micActive && e->micReady) {
        (void)o1v_cs47l92_stop_mic(&e->ops);
    }
    e->micActive = 0;
}

static int v_hw_cap_start_locked(O1AUDIO_ADAPTER *e, uint32_t *ack_up, uint32_t *ack_st) {
    if (ack_up) *ack_up = 0u;
    if (ack_st) *ack_st = 0u;
    if (!e->hwMapped || !e->adspCapDdrVa) return -1;
    if (!e->hwReady) {
        v_hw_bringup_locked(e);
        if (!e->hwReady) return -2;
    }
    if (e->capStreaming) v_hw_cap_stop_locked(e);

    /* Ensure MCLK1 + I2S9/TDM9 mux + CS47L92 mic path are active */
    o1v_enable_mclk1_and_i2s9(&e->ops);
    if (e->micReady) {
        LONG mv = (a_load32(&e->micVolFixed[0]) / 2) + (a_load32(&e->micVolFixed[1]) / 2);
        int mm = (a_load32(&e->micMuted) != 0);
        if (o1v_cs47l92_start_mic(&e->ops, mv, mm) == 0) {
            e->micActive = 1;
        }
    }

    /* Zero 64 KiB capture DDR ring and post O1A_ADSP_PERIODS (8) free slots at hdr_pa+0x00
     * (matches xring_audio.ko::fk_acore_capture_copy -> fk_acore_stream_data_recv) */
    volatile uint32_t *zbuf = (volatile uint32_t *)e->adspCapDdrVa;
    for (uint32_t i = 0; i < (O1V_ADSP_CAP_DDR_SIZE / 4u); ++i) zbuf[i] = 0u;

    uint32_t hdr_pa  = e->adspCapDdrPa;
    uint32_t ring_pa = hdr_pa + 0x20u;
    *(volatile uint32_t *)(e->adspCapDdrVa + 0x00u) = O1A_ADSP_PERIODS;
    e->adspCapDdrVa[0x09u] = (uint8_t)(O1A_ADSP_PERIOD_BYTES & 0xFFu);
    e->adspCapDdrVa[0x0Au] = (uint8_t)((O1A_ADSP_PERIOD_BYTES >> 8) & 0xFFu);
    e->adspCapDdrVa[0x0Bu] = (uint8_t)((O1A_ADSP_PERIOD_BYTES >> 16) & 0xFFu);
    e->adspCapDdrVa[0x0Cu] = (uint8_t)((O1A_ADSP_PERIOD_BYTES >> 24) & 0xFFu);
    __asm__ volatile("dsb sy" ::: "memory");

    (void)o1v_ipc_rx_drain(&e->ops, NULL);

    uint8_t startup_msg[129];
    uint32_t rx_up[4] = { 0 }, rx_st[4] = { 0 };
    o1v_build_capture_startup(startup_msg, hdr_pa, ring_pa, O1A_ADSP_PERIOD_BYTES, (uint16_t)O1A_ADSP_PERIODS);
    if (v_send_adsp_msg(e, startup_msg, sizeof(startup_msg)) != 0) {
        e->micLastErr = -20;
        return -3;
    }
    if (ack_up) *ack_up = 1u;
    v_delay_us(e, 20000u);
    uint32_t n_up = o1v_ipc_rx_drain(&e->ops, rx_up);

    uint8_t cmd_msg[8];
    o1v_build_capture_cmd8(cmd_msg, 3u, 3u); /* start */
    if (v_send_adsp_msg(e, cmd_msg, sizeof(cmd_msg)) != 0) {
        e->micLastErr = -21;
        v_log_str(e, "[o1audio cap] START fail n_up="); v_log_dec(e, (int32_t)n_up);
        v_log_str(e, " rx_up="); v_log_hex(e, rx_up[0], 8u); v_log_str(e, "/"); v_log_hex(e, rx_up[1], 8u);
        v_log_str(e, "\r\n"); v_log_flush_file(e);
        return -4;
    }
    if (ack_st) *ack_st = 1u;
    v_delay_us(e, 20000u);
    uint32_t n_st = o1v_ipc_rx_drain(&e->ops, rx_st);
    v_log_str(e, "[o1audio cap] START ok n_up="); v_log_dec(e, (int32_t)n_up);
    v_log_str(e, " rx_up="); v_log_hex(e, rx_up[0], 8u); v_log_str(e, "/"); v_log_hex(e, rx_up[1], 8u);
    v_log_str(e, " n_st="); v_log_dec(e, (int32_t)n_st);
    v_log_str(e, " rx_st="); v_log_hex(e, rx_st[0], 8u); v_log_str(e, "/"); v_log_hex(e, rx_st[1], 8u);
    v_log_str(e, "\r\n"); v_log_flush_file(e);

    e->capStreaming = 1;
    a_store32(&e->micVolDirty, 0);
    return 0;
}

static void v_hw_apply_mic_volume_locked(O1AUDIO_ADAPTER *e) {
    if (!e->hwMapped || !e->micReady) return;
    LONG mv = (a_load32(&e->micVolFixed[0]) / 2) + (a_load32(&e->micVolFixed[1]) / 2);
    int mm = (a_load32(&e->micMuted) != 0);
    (void)o1v_cs47l92_set_mic_vol_mute(&e->ops, mv, mm);
}

static void v_hw_cleanup(O1AUDIO_ADAPTER *e) {
    (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
    if (e->hwMapped) {
        v_hw_cap_stop_locked(e);
        v_hw_stream_stop_locked(e);
        if (e->adspCapDdrVa) {
            MmUnmapIoSpace((PVOID)e->adspCapDdrVa, O1V_ADSP_CAP_DDR_SIZE);
            e->adspCapDdrVa = NULL;
        }
        v_unmap(&e->i2c2);
        if (e->adspDdrVa) {
            MmUnmapIoSpace((PVOID)e->adspDdrVa, O1A_ADSP_DDR_SIZE);
            e->adspDdrVa = NULL;
        }
        for (int i = 0; i < O1V_BLK_COUNT; ++i) v_unmap(&e->blks[i]);
        v_unmap(&e->perirIoc);
        v_unmap(&e->gpioPeri);
        v_unmap(&e->i2c0);
        v_unmap(&e->i2c1);
        if (e->spmiSyncHandle) {
            ZwClose(e->spmiSyncHandle);
            e->spmiSyncHandle = NULL;
            e->spmiSyncEvent = NULL;
        }
        e->hwMapped = 0;
        e->hwReady = 0;
        e->micReady = 0;
    }
    (void)KeReleaseMutex(&e->hwLock, 0);
}

/* =========================================================================
 * WaveRT Real-Time PCM Pump Thread (QPC-paced, 4 ms tick, 20 ms ADSP ring)
 * ========================================================================= */

static void o1_push_adsp_period(O1WAVE_STREAM *s) {
    O1AUDIO_ADAPTER *e = s->adapter;
    if (!e->adspDdrVa || !e->hwStreaming) return;

    uint32_t slot = s->adspWrPeriods % O1A_ADSP_PERIODS;
    volatile uint32_t *dst = (volatile uint32_t *)(e->adspDdrVa + 0x20u + slot * O1A_ADSP_PERIOD_BYTES);
    const uint32_t *src = (const uint32_t *)s->adspStage;
    const uint32_t nwords = O1A_ADSP_PERIOD_BYTES / 4u;
    for (uint32_t i = 0; i < nwords; ++i) dst[i] = src[i];

    __asm__ volatile("dsb sy" ::: "memory");
    s->adspWrPeriods++;
    *(volatile uint32_t *)(e->adspDdrVa + 0x04u) = s->adspWrPeriods;
    __asm__ volatile("dsb sy" ::: "memory");

    (void)o1v_ipc_rx_drain(&e->ops, NULL);
}

static void o1_pull_adsp_capture_period(O1WAVE_STREAM *s, int16_t out_s16[O1A_ADSP_PERIOD_FRAMES * 2u], int *got_hw) {
    O1AUDIO_ADAPTER *e = s->adapter;
    if (got_hw) *got_hw = 0;
    if (e->adspCapDdrVa && e->capStreaming) {
        __asm__ volatile("dsb ld" ::: "memory");
        uint32_t wptr = *(const volatile uint32_t *)(e->adspCapDdrVa + 0x04u);
        if (wptr != s->capRdPeriods) {
            if (wptr - s->capRdPeriods > O1A_ADSP_PERIODS) {
                s->capRdPeriods = wptr - 1u;
            }
            uint32_t slot = s->capRdPeriods % O1A_ADSP_PERIODS;
            const volatile uint32_t *src = (const volatile uint32_t *)(e->adspCapDdrVa + 0x20u + slot * O1A_ADSP_PERIOD_BYTES);
            uint32_t *dst = (uint32_t *)out_s16;
            const uint32_t nwords = O1A_ADSP_PERIOD_BYTES / 4u;
            for (uint32_t i = 0; i < nwords; ++i) dst[i] = src[i];
            __asm__ volatile("dsb sy" ::: "memory");
            s->capRdPeriods++;
            *(volatile uint32_t *)(e->adspCapDdrVa + 0x00u) = s->capRdPeriods + O1A_ADSP_PERIODS;
            __asm__ volatile("dsb sy" ::: "memory");
            e->capPeriodsRx++;
            (void)o1v_ipc_rx_drain(&e->ops, NULL);
            if (got_hw) *got_hw = 1;
            return;
        }
    }
    /* Graceful silence if ADSP hasn't produced a new period yet */
    v_memzero(out_s16, O1A_ADSP_PERIOD_BYTES);
}

static void o1_pump_thread_proc(PVOID ctx) {
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)ctx;
    O1AUDIO_ADAPTER *e = s->adapter;

    while (!a_load32(&s->threadStop)) {
        if (!a_load32(&s->streamRunning)) {
            KeSetEvent(&s->idleEvent, 0, 0);
            LARGE_INTEGER to;
            to.QuadPart = -500000LL; /* 50 ms */
            (void)KeWaitForSingleObject(&s->wakeEvent, 0, 0, 0, &to);
            continue;
        }

        /* Active streaming loop */
        LARGE_INTEGER qpcFreq, qpcStart;
        qpcStart = KeQueryPerformanceCounter(&qpcFreq);
        if (qpcFreq.QuadPart <= 0) qpcFreq.QuadPart = 10000000LL;

        if (s->isCapture) {
            ULONGLONG runFrames = 0ULL;
            ULONGLONG lastNotifIdx = 0ULL;
            ULONG stageReadFrames = O1A_ADSP_PERIOD_FRAMES; /* empty -> pull first period */
            int16_t *stageS16 = (int16_t *)s->adspStage;
            ULONG blkAlign = s->blockAlign ? s->blockAlign : 4u;

            while (a_load32(&s->streamRunning) && !a_load32(&s->threadStop)) {
                LARGE_INTEGER sleepLi;
                sleepLi.QuadPart = -40000LL; /* 4 ms */
                (void)KeDelayExecutionThread(0, 0, &sleepLi);
                if (!a_load32(&s->streamRunning) || a_load32(&s->threadStop)) break;

                LARGE_INTEGER qpcNow = KeQueryPerformanceCounter(NULL);
                ULONGLONG dt = (qpcNow.QuadPart > qpcStart.QuadPart)
                               ? (ULONGLONG)(qpcNow.QuadPart - qpcStart.QuadPart) : 0ULL;
                ULONGLONG freq = (ULONGLONG)qpcFreq.QuadPart;
                ULONGLONG targetFrames = (dt / freq) * O1A_SAMPLE_RATE + ((dt % freq) * O1A_SAMPLE_RATE) / freq;

                if (targetFrames > runFrames) {
                    ULONGLONG deltaFrames = targetFrames - runFrames;
                    if (deltaFrames > 3840ULL) { /* cap 80 ms */
                        deltaFrames = 3840ULL;
                        runFrames = targetFrames - deltaFrames;
                    }

                    ULONG bufSz = s->waveBufSize;
                    uint8_t *va = s->waveVa;
                    int mutedNow = (a_load32(&e->micMuted) != 0);

                    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->lock);
                    ULONGLONG wrPos = s->writeOffset;
                    KeReleaseSpinLock(&s->lock, irql);

                    ULONGLONG remFrames = deltaFrames;
                    while (remFrames > 0ULL && va && bufSz >= blkAlign) {
                        if (stageReadFrames >= O1A_ADSP_PERIOD_FRAMES) {
                            int got_hw = 0;
                            o1_pull_adsp_capture_period(s, stageS16, &got_hw);
                            stageReadFrames = 0u;
                        }
                        ULONG avail = O1A_ADSP_PERIOD_FRAMES - stageReadFrames;
                        ULONG take = (remFrames < (ULONGLONG)avail) ? (ULONG)remFrames : avail;
                        uint32_t pk = 0u, rms = 0u;
                        wrPos = (ULONGLONG)o1v_capture_convert_pcm(
                            &stageS16[stageReadFrames * 2u], take,
                            va, bufSz, (ULONG)(wrPos % bufSz),
                            s->channels, s->bitsPerSample, 32768u, mutedNow,
                            &pk, &rms);
                        if (pk > 0u || rms > 0u) {
                            e->capPeakAbs = pk;
                            e->capRms     = rms;
                        }
                        stageReadFrames += take;
                        remFrames -= take;
                    }
                    runFrames += deltaFrames;
                    ULONGLONG runBytes = runFrames * (ULONGLONG)blkAlign;

                    PKEVENT evCopy[O1A_MAX_NOTIF_EVENTS];
                    ULONG evCnt = 0u;
                    int shouldNotify = 0;
                    irql = KeAcquireSpinLockRaiseToDpc(&s->lock);
                    s->writeOffset = wrPos;
                    s->playOffset  = wrPos;
                    if (s->notifCount > 0u && bufSz > 0u) {
                        ULONG periodBytes = bufSz / s->notifCount;
                        if (periodBytes > 0u) {
                            ULONGLONG idx = runBytes / (ULONGLONG)periodBytes;
                            if (idx > lastNotifIdx) {
                                lastNotifIdx = idx;
                                shouldNotify = 1;
                                evCnt = s->notifEventCount;
                                for (ULONG k = 0; k < evCnt && k < O1A_MAX_NOTIF_EVENTS; ++k) {
                                    evCopy[k] = s->notifEvents[k];
                                }
                            }
                        }
                    }
                    KeReleaseSpinLock(&s->lock, irql);

                    if (shouldNotify) {
                        for (ULONG k = 0; k < evCnt; ++k) {
                            if (evCopy[k]) (void)KeSetEvent(evCopy[k], 0, 0);
                        }
                    }
                }

                if (a_xchg32(&e->micVolDirty, 0) != 0) {
                    (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
                    v_hw_apply_mic_volume_locked(e);
                    (void)KeReleaseMutex(&e->hwLock, 0);
                }
            }
            KeSetEvent(&s->idleEvent, 0, 0);
            continue;
        }

        ULONGLONG runBytes = 0ULL;
        ULONGLONG lastNotifIdx = 0ULL;
        uint32_t  periodsSent = 0u;
        s->adspStageFill = 0u;

        while (a_load32(&s->streamRunning) && !a_load32(&s->threadStop)) {
            LARGE_INTEGER sleepLi;
            sleepLi.QuadPart = -40000LL; /* 4 ms */
            (void)KeDelayExecutionThread(0, 0, &sleepLi);

            if (!a_load32(&s->streamRunning) || a_load32(&s->threadStop)) break;

            LARGE_INTEGER qpcNow = KeQueryPerformanceCounter(NULL);
            ULONGLONG dt = (qpcNow.QuadPart > qpcStart.QuadPart)
                           ? (ULONGLONG)(qpcNow.QuadPart - qpcStart.QuadPart)
                           : 0ULL;
            /* Avoid 64-bit overflow: split seconds + remainder */
            ULONGLONG freq = (ULONGLONG)qpcFreq.QuadPart;
            ULONGLONG wholeSec = dt / freq;
            ULONGLONG remTicks = dt % freq;
            ULONGLONG targetFrames = wholeSec * O1A_SAMPLE_RATE + (remTicks * O1A_SAMPLE_RATE) / freq;
            ULONGLONG targetBytes = targetFrames * O1A_BLOCK_ALIGN;

            if (targetBytes > runBytes) {
                ULONGLONG delta = targetBytes - runBytes;
                if (delta > 15360ULL) { /* Cap catch-up to 80 ms to avoid burst stall */
                    delta = 15360ULL;
                    runBytes = targetBytes - delta;
                }

                ULONG bufSz = s->waveBufSize;
                uint8_t *va = s->waveVa;
                int mutedNow = (a_load32(&e->muted) != 0) || (a_load32(&e->faultTripped) != 0);

                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->lock);
                ULONGLONG playPos = s->playOffset;
                KeReleaseSpinLock(&s->lock, irql);

                ULONGLONG rem = delta;
                while (rem > 0ULL && va && bufSz >= O1A_BLOCK_ALIGN) {
                    ULONG space = O1A_ADSP_PERIOD_BYTES - s->adspStageFill;
                    ULONG take = (rem < (ULONGLONG)space) ? (ULONG)rem : space;

                    /* Copy cyclically from WaveRT buffer into 3840-byte ADSP staging period */
                    ULONG copied = 0u;
                    while (copied < take) {
                        ULONG off = (ULONG)(playPos % bufSz);
                        ULONG contig = bufSz - off;
                        ULONG n = (take - copied < contig) ? (take - copied) : contig;
                        if (mutedNow) {
                            v_memzero(&s->adspStage[s->adspStageFill + copied], n);
                        } else {
                            v_memcpy(&s->adspStage[s->adspStageFill + copied], va + off, n);
                        }
                        playPos = (playPos + n) % bufSz;
                        copied += n;
                    }
                    s->adspStageFill += take;
                    rem -= take;

                    if (s->adspStageFill == O1A_ADSP_PERIOD_BYTES) {
                        o1_push_adsp_period(s);
                        s->adspStageFill = 0u;
                        periodsSent++;
                    }
                }
                runBytes += delta;

                /* Publish updated WaveRT play/write cursors & snapshot notification events */
                PKEVENT evCopy[O1A_MAX_NOTIF_EVENTS];
                ULONG evCnt = 0u;
                int shouldNotify = 0;

                irql = KeAcquireSpinLockRaiseToDpc(&s->lock);
                s->playOffset = playPos;
                if (bufSz > 0u) {
                    /* Write cursor slightly ahead (10 ms = 1920 B) or 1/2 buffer if smaller */
                    ULONG lead = (bufSz >= 3840u) ? 1920u : (bufSz / 2u);
                    s->writeOffset = (playPos + lead) % bufSz;
                }
                if (s->notifCount > 0u && bufSz > 0u) {
                    ULONG periodBytes = bufSz / s->notifCount;
                    if (periodBytes > 0u) {
                        ULONGLONG idx = runBytes / (ULONGLONG)periodBytes;
                        if (idx > lastNotifIdx) {
                            lastNotifIdx = idx;
                            shouldNotify = 1;
                            evCnt = s->notifEventCount;
                            for (ULONG k = 0; k < evCnt && k < O1A_MAX_NOTIF_EVENTS; ++k) {
                                evCopy[k] = s->notifEvents[k];
                            }
                        }
                    }
                }
                KeReleaseSpinLock(&s->lock, irql);

                if (shouldNotify) {
                    for (ULONG k = 0; k < evCnt; ++k) {
                        if (evCopy[k]) (void)KeSetEvent(evCopy[k], 0, 0);
                    }
                }
            }

            /* Apply pending Topology volume/mute changes cleanly on PASSIVE_LEVEL */
            if (a_xchg32(&e->volDirty, 0) != 0) {
                (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
                v_hw_apply_volume_locked(e);
                (void)KeReleaseMutex(&e->hwLock, 0);
            }

            /* Every ~200 ms (10 ADSP periods), check CS35L43 critical fault bits */
            if (periodsSent >= 10u && !a_load32(&e->faultTripped)) {
                periodsSent = 0u;
                (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
                if (e->hwStreaming && e->ampsPowered) {
                    for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) {
                        uint32_t irq = 0u;
                        if (cb_i2c_rd32_be(e, O1V_AMPS[i].bus, O1V_AMPS[i].addr7,
                                           CS35L43_REG_IRQ1_STATUS1, &irq) == 0) {
                            if (irq & CS35L43_FAULT_CRIT_MASK) {
                                a_store32(&e->faultTripped, 1);
                                o1v_cs35l43_mute_all(&e->ops);
                                e->ampsPowered = 0;
                                break;
                            }
                        }
                    }
                }
                (void)KeReleaseMutex(&e->hwLock, 0);
            }
        }
        KeSetEvent(&s->idleEvent, 0, 0);
    }

    KeSetEvent(&s->idleEvent, 0, 0);
    (void)PsTerminateSystemThread(STATUS_SUCCESS);
}

static void o1_stream_stop_pump(O1WAVE_STREAM *s, int reset_pos) {
    O1AUDIO_ADAPTER *e = s->adapter;
    if (a_load32(&s->streamRunning)) {
        KeInitializeEvent(&s->idleEvent, 0 /* NotificationEvent */, 0);
        a_store32(&s->streamRunning, 0);
        KeSetEvent(&s->wakeEvent, 0, 0);
        LARGE_INTEGER to;
        to.QuadPart = -10000000LL; /* 1 s max */
        (void)KeWaitForSingleObject(&s->idleEvent, 0, 0, 0, &to);
    }
    if (s->timerBoosted) {
        (void)ExSetTimerResolution(5000u, 0);
        s->timerBoosted = 0;
    }
    (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
    if (s->isCapture) {
        v_hw_cap_stop_locked(e);
    } else {
        v_hw_stream_stop_locked(e);
    }
    (void)KeReleaseMutex(&e->hwLock, 0);

    if (reset_pos) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->lock);
        s->playOffset = 0ULL;
        s->writeOffset = 0ULL;
        KeReleaseSpinLock(&s->lock, irql);
    }
}

/* =========================================================================
 * IMiniportWaveRTStream + IMiniportWaveRTStreamNotification Implementation
 * ========================================================================= */

static int o1_validate_format_ex(PKSDATAFORMAT fmt, BOOLEAN capture, ULONG *outCh, ULONG *outBits) {
    if (!fmt || fmt->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX)) return 0;
    if (!o1_guid_eq(&fmt->MajorFormat, &O1_KSDATAFORMAT_TYPE_AUDIO)) return 0;
    if (!o1_guid_eq(&fmt->SubFormat, &O1_KSDATAFORMAT_SUBTYPE_PCM)) return 0;
    if (!o1_guid_eq(&fmt->Specifier, &O1_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)) return 0;

    const KSDATAFORMAT_WAVEFORMATEX *wf = (const KSDATAFORMAT_WAVEFORMATEX *)fmt;
    const WAVEFORMATEX *w = &wf->WaveFormatEx;
    if (w->nSamplesPerSec != O1A_SAMPLE_RATE) return 0;

    if (!capture) {
        if (w->nChannels != O1A_CHANNELS || w->wBitsPerSample != O1A_BITS_PER_SAMPLE) return 0;
    } else {
        if (w->nChannels != 1u && w->nChannels != 2u) return 0;
        if (w->wBitsPerSample != 16u && w->wBitsPerSample != 24u && w->wBitsPerSample != 32u) return 0;
    }

    int ok = 0;
    if (w->wFormatTag == WAVE_FORMAT_PCM) ok = 1;
    else if (w->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->FormatSize >= sizeof(KSDATAFORMAT_WAVEFORMATEXTENSIBLE)) {
        const KSDATAFORMAT_WAVEFORMATEXTENSIBLE *wfe = (const KSDATAFORMAT_WAVEFORMATEXTENSIBLE *)fmt;
        if (o1_guid_eq(&wfe->WaveFormatExt.SubFormat, &O1_KSDATAFORMAT_SUBTYPE_PCM)) ok = 1;
    }
    if (ok) {
        if (outCh) *outCh = w->nChannels;
        if (outBits) *outBits = w->wBitsPerSample;
    }
    return ok;
}

static NTSTATUS Stream_QueryInterface(PVOID This, REFIID riid, PVOID *ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    if (o1_is_iunknown(riid) ||
        o1_guid_eq(riid, &O1_IID_IMiniportWaveRTStream) ||
        o1_guid_eq(riid, &O1_IID_IMiniportWaveRTStreamNotification)) {
        *ppv = s;
        a_inc32(&s->refCount);
        return STATUS_SUCCESS;
    }
    return E_NOINTERFACE;
}

static ULONG Stream_AddRef(PVOID This) {
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    return (ULONG)a_inc32(&s->refCount);
}

static ULONG Stream_Release(PVOID This) {
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    LONG r = a_dec32(&s->refCount);
    if (r == 0) {
        o1_stream_stop_pump(s, 1);
        if (s->threadObj) {
            a_store32(&s->threadStop, 1);
            KeSetEvent(&s->wakeEvent, 0, 0);
            LARGE_INTEGER to;
            to.QuadPart = -20000000LL; /* 2 s */
            (void)KeWaitForSingleObject(s->threadObj, 0, 0, 0, &to);
            ObDereferenceObject(s->threadObj);
            s->threadObj = NULL;
        }
        if (s->threadHandle) {
            (void)ZwClose(s->threadHandle);
            s->threadHandle = NULL;
        }
        if (s->waveVa && s->mdl && s->portStream) {
            s->portStream->lpVtbl->UnmapAllocatedPages(s->portStream, s->waveVa, s->mdl);
            s->portStream->lpVtbl->FreePagesFromMdl(s->portStream, s->mdl);
            s->waveVa = NULL;
            s->mdl = NULL;
        }
        if (s->portStream) {
            s->portStream->lpVtbl->Release(s->portStream);
            s->portStream = NULL;
        }
        if (s->adapter) {
            if (!s->isCapture && s->adapter->activeStream == s) s->adapter->activeStream = NULL;
            if (s->isCapture && s->adapter->activeCaptureStream == s) s->adapter->activeCaptureStream = NULL;
        }
        ExFreePoolWithTag(s, O1A_POOL_TAG);
    }
    return (ULONG)r;
}

static NTSTATUS Stream_SetFormat(PVOID This, PKSDATAFORMAT DataFormat) {
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    ULONG ch = 0u, bits = 0u;
    if (!o1_validate_format_ex(DataFormat, s->isCapture ? 1u : 0u, &ch, &bits)) return STATUS_NO_MATCH;
    s->channels      = ch;
    s->bitsPerSample = bits;
    s->blockAlign    = ch * (bits / 8u);
    return STATUS_SUCCESS;
}

static NTSTATUS Stream_SetState(PVOID This, KSSTATE State) {
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    O1AUDIO_ADAPTER *e = s->adapter;

    if (State == s->state) return STATUS_SUCCESS;

    if (State == KSSTATE_RUN) {
        ULONG blkAlign = s->blockAlign ? s->blockAlign : O1A_BLOCK_ALIGN;
        if (!s->waveVa || s->waveBufSize < blkAlign) return STATUS_INVALID_DEVICE_STATE;

        if (s->isCapture) {
            (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
            int rc = v_hw_cap_start_locked(e, NULL, NULL);
            (void)KeReleaseMutex(&e->hwLock, 0);
            /* Graceful degradation: if codec/ADSP unavailable, still run pump with silence */
            (void)rc;
            s->capRdPeriods = 0u;
        } else {
            (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
            uint32_t wrp = O1A_ADSP_PREFILL;
            int rc = v_hw_stream_start_locked(e, &wrp);
            (void)KeReleaseMutex(&e->hwLock, 0);
            if (rc != 0) return STATUS_UNSUCCESSFUL;
            s->adspWrPeriods = wrp;
        }

        if (!s->timerBoosted) {
            (void)ExSetTimerResolution(5000u, 1);
            s->timerBoosted = 1;
        }
        KeInitializeEvent(&s->idleEvent, 0, 0);
        a_store32(&s->streamRunning, 1);
        KeSetEvent(&s->wakeEvent, 0, 0);
    } else if (State == KSSTATE_PAUSE || State == KSSTATE_ACQUIRE || State == KSSTATE_STOP) {
        o1_stream_stop_pump(s, (State == KSSTATE_STOP) ? 1 : 0);
    }

    s->state = State;
    return STATUS_SUCCESS;
}

static NTSTATUS Stream_GetPosition(PVOID This, PKSAUDIO_POSITION Position) {
    if (!Position) return STATUS_INVALID_PARAMETER;
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->lock);
    Position->PlayOffset  = s->playOffset;
    Position->WriteOffset = s->writeOffset;
    KeReleaseSpinLock(&s->lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS Stream_AllocateInternal(O1WAVE_STREAM *s, ULONG NotificationCount,
                                        ULONG RequestedSize, PMDL *AudioBufferMdl,
                                        ULONG *ActualSize, ULONG *OffsetFromFirstPage,
                                        MEMORY_CACHING_TYPE *CacheType)
{
    if (!AudioBufferMdl || !ActualSize || !OffsetFromFirstPage || !CacheType || !s->portStream) {
        return STATUS_INVALID_PARAMETER;
    }
    if (s->mdl) {
        o1_stream_stop_pump(s, 1);
        if (s->waveVa) s->portStream->lpVtbl->UnmapAllocatedPages(s->portStream, s->waveVa, s->mdl);
        s->portStream->lpVtbl->FreePagesFromMdl(s->portStream, s->mdl);
        s->waveVa = NULL;
        s->mdl = NULL;
        s->waveBufSize = 0u;
    }

    /* Round RequestedSize cleanly to frame & notification-count alignment */
    ULONG blkAlign = s->blockAlign ? s->blockAlign : O1A_BLOCK_ALIGN;
    ULONG align = blkAlign;
    if (NotificationCount > 0u) align = NotificationCount * blkAlign;
    ULONG actual = RequestedSize;
    if (actual < 3840u) actual = 3840u;        /* min 20 ms */
    if (actual > 262144u) actual = 262144u;    /* max 256 KiB */
    actual = ((actual + align - 1u) / align) * align;
    SIZE_T allocBytes = (SIZE_T)((actual + 4095u) & ~4095u);

    PHYSICAL_ADDRESS highAddr;
    highAddr.QuadPart = 0xFFFFFFFFFFFFFFFFLL;
    PMDL mdl = s->portStream->lpVtbl->AllocatePagesForMdl(s->portStream, highAddr, allocBytes);
    if (!mdl) return STATUS_INSUFFICIENT_RESOURCES;

    uint8_t *va = (uint8_t *)s->portStream->lpVtbl->MapAllocatedPages(s->portStream, mdl, MmCached);
    if (!va) {
        s->portStream->lpVtbl->FreePagesFromMdl(s->portStream, mdl);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    v_memzero(va, allocBytes);

    s->mdl = mdl;
    s->waveVa = va;
    s->waveBufSize = actual;
    s->notifCount = NotificationCount;
    s->playOffset = 0ULL;
    s->writeOffset = 0ULL;

    *AudioBufferMdl = mdl;
    *ActualSize = actual;
    *OffsetFromFirstPage = 0u;
    *CacheType = MmCached;
    return STATUS_SUCCESS;
}

static NTSTATUS Stream_AllocateAudioBuffer(PVOID This, ULONG RequestedSize, PMDL *AudioBufferMdl,
                                           ULONG *ActualSize, ULONG *OffsetFromFirstPage,
                                           MEMORY_CACHING_TYPE *CacheType)
{
    return Stream_AllocateInternal((O1WAVE_STREAM *)This, 0u, RequestedSize, AudioBufferMdl,
                                   ActualSize, OffsetFromFirstPage, CacheType);
}

static void Stream_FreeAudioBuffer(PVOID This, PMDL AudioBufferMdl, ULONG BufferSize) {
    (void)BufferSize;
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    o1_stream_stop_pump(s, 1);
    if (AudioBufferMdl && s->portStream) {
        if (s->waveVa && s->mdl == AudioBufferMdl) {
            s->portStream->lpVtbl->UnmapAllocatedPages(s->portStream, s->waveVa, AudioBufferMdl);
            s->waveVa = NULL;
        }
        s->portStream->lpVtbl->FreePagesFromMdl(s->portStream, AudioBufferMdl);
        if (s->mdl == AudioBufferMdl) {
            s->mdl = NULL;
            s->waveBufSize = 0u;
        }
    }
}

static void Stream_GetHWLatency(PVOID This, KSRTAUDIO_HWLATENCY *hwLatency) {
    (void)This;
    if (hwLatency) {
        hwLatency->FifoSize     = O1A_ADSP_PERIOD_BYTES; /* 3840 B = 20 ms */
        hwLatency->ChipsetDelay = 0u;
        hwLatency->CodecDelay   = 20u;
    }
}

static NTSTATUS Stream_GetPositionRegister(PVOID This, KSRTAUDIO_HWREGISTER *Register) {
    (void)This; (void)Register;
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS Stream_GetClockRegister(PVOID This, KSRTAUDIO_HWREGISTER *Register) {
    (void)This; (void)Register;
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS Stream_AllocateBufferWithNotification(PVOID This, ULONG NotificationCount,
                                                      ULONG RequestedSize, PMDL *AudioBufferMdl,
                                                      ULONG *ActualSize, ULONG *OffsetFromFirstPage,
                                                      MEMORY_CACHING_TYPE *CacheType)
{
    if (NotificationCount == 0u || NotificationCount > 16u) return STATUS_INVALID_PARAMETER;
    return Stream_AllocateInternal((O1WAVE_STREAM *)This, NotificationCount, RequestedSize,
                                   AudioBufferMdl, ActualSize, OffsetFromFirstPage, CacheType);
}

static void Stream_FreeBufferWithNotification(PVOID This, PMDL AudioBufferMdl, ULONG BufferSize) {
    Stream_FreeAudioBuffer(This, AudioBufferMdl, BufferSize);
}

static NTSTATUS Stream_RegisterNotificationEvent(PVOID This, PKEVENT NotificationEvent) {
    if (!NotificationEvent) return STATUS_INVALID_PARAMETER;
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->lock);
    for (ULONG i = 0; i < s->notifEventCount; ++i) {
        if (s->notifEvents[i] == NotificationEvent) {
            KeReleaseSpinLock(&s->lock, irql);
            return STATUS_SUCCESS;
        }
    }
    if (s->notifEventCount >= O1A_MAX_NOTIF_EVENTS) {
        KeReleaseSpinLock(&s->lock, irql);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    s->notifEvents[s->notifEventCount++] = NotificationEvent;
    KeReleaseSpinLock(&s->lock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS Stream_UnregisterNotificationEvent(PVOID This, PKEVENT NotificationEvent) {
    if (!NotificationEvent) return STATUS_INVALID_PARAMETER;
    O1WAVE_STREAM *s = (O1WAVE_STREAM *)This;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->lock);
    for (ULONG i = 0; i < s->notifEventCount; ++i) {
        if (s->notifEvents[i] == NotificationEvent) {
            for (ULONG j = i + 1u; j < s->notifEventCount; ++j) {
                s->notifEvents[j - 1u] = s->notifEvents[j];
            }
            s->notifEventCount--;
            s->notifEvents[s->notifEventCount] = NULL;
            break;
        }
    }
    KeReleaseSpinLock(&s->lock, irql);
    return STATUS_SUCCESS;
}

static const IMiniportWaveRTStreamNotificationVtbl g_StreamVtbl = {
    Stream_QueryInterface,
    Stream_AddRef,
    Stream_Release,
    Stream_SetFormat,
    Stream_SetState,
    Stream_GetPosition,
    Stream_AllocateAudioBuffer,
    Stream_FreeAudioBuffer,
    Stream_GetHWLatency,
    Stream_GetPositionRegister,
    Stream_GetClockRegister,
    Stream_AllocateBufferWithNotification,
    Stream_FreeBufferWithNotification,
    Stream_RegisterNotificationEvent,
    Stream_UnregisterNotificationEvent
};

/* =========================================================================
 * WaveRT Filter Descriptor & IMiniportWaveRT Implementation
 * ========================================================================= */

static KSDATARANGE_AUDIO g_WavePinDataRangesStream[] = {
    {
        {
            {
                sizeof(KSDATARANGE_AUDIO),
                0u,
                0u,
                0u,
                /* MajorFormat */ { 0x73647561u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u } },
                /* SubFormat   */ { 0x00000001u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u } },
                /* Specifier   */ { 0x05589F81u, 0xC356u, 0x11CEu, { 0xBFu, 0x01u, 0x00u, 0xAAu, 0x00u, 0x55u, 0x59u, 0x5Au } }
            }
        },
        O1A_CHANNELS,
        O1A_BITS_PER_SAMPLE,
        O1A_BITS_PER_SAMPLE,
        O1A_SAMPLE_RATE,
        O1A_SAMPLE_RATE
    }
};

static const PKSDATARANGE g_WavePinDataRangePtrsStream[] = {
    (PKSDATARANGE)&g_WavePinDataRangesStream[0]
};

static KSDATARANGE_AUDIO g_WavePinDataRangesCapture[] = {
    {
        {
            {
                sizeof(KSDATARANGE_AUDIO),
                0u,
                0u,
                0u,
                /* MajorFormat */ { 0x73647561u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u } },
                /* SubFormat   */ { 0x00000001u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u } },
                /* Specifier   */ { 0x05589F81u, 0xC356u, 0x11CEu, { 0xBFu, 0x01u, 0x00u, 0xAAu, 0x00u, 0x55u, 0x59u, 0x5Au } }
            }
        },
        2u,               /* MaximumChannels: supports Mono (1ch) and Stereo (2ch) */
        16u,              /* MinimumBitsPerSample: 16-bit */
        32u,              /* MaximumBitsPerSample: 16/24/32-bit */
        O1A_SAMPLE_RATE,
        O1A_SAMPLE_RATE
    }
};

static const PKSDATARANGE g_WavePinDataRangePtrsCapture[] = {
    (PKSDATARANGE)&g_WavePinDataRangesCapture[0]
};

static KSDATARANGE g_PinDataRangesAnalog[] = {
    {
        {
            sizeof(KSDATARANGE),
            0u,
            0u,
            0u,
            /* MajorFormat */ { 0x73647561u, 0x0000u, 0x0010u, { 0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u } },
            /* SubFormat   */ { 0x6DBA3190u, 0x67BDu, 0x11CFu, { 0xA0u, 0xF7u, 0x00u, 0x20u, 0xAFu, 0xD1u, 0x56u, 0xE4u } },
            /* Specifier   */ { 0x0F6417D6u, 0xC318u, 0x11D0u, { 0xA4u, 0x3Fu, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u } }
        }
    }
};

static const PKSDATARANGE g_PinDataRangePtrsAnalog[] = {
    &g_PinDataRangesAnalog[0]
};

static const PCPIN_DESCRIPTOR g_WavePins[] = {
    /* Pin 0: Wave Render Sink */
    {
        1u, 1u, 0u,
        NULL,
        {
            0u, NULL,
            0u, NULL,
            1u, g_WavePinDataRangePtrsStream,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_SINK,
            &O1_KSCATEGORY_AUDIO,
            NULL,
            { 0LL }
        }
    },
    /* Pin 1: Wave Bridge Output -> Topology Pin 0 */
    {
        0u, 0u, 0u,
        NULL,
        {
            0u, NULL,
            0u, NULL,
            1u, g_PinDataRangePtrsAnalog,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &O1_KSCATEGORY_AUDIO,
            NULL,
            { 0LL }
        }
    },
    /* Pin 2: Wave Capture Host Pin (OUT, SINK) */
    {
        1u, 1u, 0u,
        NULL,
        {
            0u, NULL,
            0u, NULL,
            1u, g_WavePinDataRangePtrsCapture,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_SINK,
            &O1_KSCATEGORY_AUDIO,
            NULL,
            { 0LL }
        }
    },
    /* Pin 3: Wave Capture Bridge Input <- Topology Pin 3 */
    {
        0u, 0u, 0u,
        NULL,
        {
            0u, NULL,
            0u, NULL,
            1u, g_PinDataRangePtrsAnalog,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &O1_KSCATEGORY_AUDIO,
            NULL,
            { 0LL }
        }
    }
};

static const PCNODE_DESCRIPTOR g_WaveNodes[] = {
    { 0u, NULL, &O1_KSNODETYPE_DAC, NULL },
    { 0u, NULL, &O1_KSNODETYPE_ADC, NULL }
};

static const PCCONNECTION_DESCRIPTOR g_WaveConnections[] = {
    { KSFILTER_NODE, 0u, 0u, 1u }, /* Render Host Pin 0 -> DAC In */
    { 0u, 0u, KSFILTER_NODE, 1u }, /* DAC Out -> Render Bridge Pin 1 */
    { KSFILTER_NODE, 3u, 1u, 1u }, /* Capture Bridge Pin 3 -> ADC In */
    { 1u, 0u, KSFILTER_NODE, 2u }  /* ADC Out -> Capture Host Pin 2 */
};

static const GUID g_WaveCategories[] = {
    { 0x6994AD04u, 0x93EFu, 0x11D0u, { 0xA3u, 0xCCu, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u } }, /* AUDIO */
    { 0x65E8773Eu, 0x8F56u, 0x11D0u, { 0xA3u, 0xB9u, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u } }, /* RENDER */
    { 0x65E8773Du, 0x8F56u, 0x11D0u, { 0xA3u, 0xB9u, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u } }, /* CAPTURE */
    { 0xEB115FFCu, 0x10C8u, 0x4964u, { 0x83u, 0x1Du, 0x6Du, 0xCBu, 0x02u, 0xE6u, 0xF2u, 0x3Fu } }  /* REALTIME */
};

static PCFILTER_DESCRIPTOR g_WaveFilterDesc = {
    0u,
    NULL,
    sizeof(PCPIN_DESCRIPTOR),
    4u,
    g_WavePins,
    sizeof(PCNODE_DESCRIPTOR),
    2u,
    g_WaveNodes,
    4u,
    g_WaveConnections,
    4u,
    g_WaveCategories
};

static NTSTATUS Wave_QueryInterface(PVOID This, REFIID riid, PVOID *ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    O1MINIPORT_WAVE *w = (O1MINIPORT_WAVE *)This;
    if (o1_is_iunknown(riid) || o1_guid_eq(riid, &O1_IID_IMiniport) || o1_guid_eq(riid, &O1_IID_IMiniportWaveRT)) {
        *ppv = w;
        a_inc32(&w->refCount);
        return STATUS_SUCCESS;
    }
    return E_NOINTERFACE;
}

static ULONG Wave_AddRef(PVOID This) {
    O1MINIPORT_WAVE *w = (O1MINIPORT_WAVE *)This;
    return (ULONG)a_inc32(&w->refCount);
}

static ULONG Wave_Release(PVOID This) {
    O1MINIPORT_WAVE *w = (O1MINIPORT_WAVE *)This;
    LONG r = a_dec32(&w->refCount);
    if (r == 0 && w->port) {
        w->port->lpVtbl->Release(w->port);
        w->port = NULL;
    }
    return (ULONG)r;
}

static NTSTATUS Wave_GetDescription(PVOID This, PPCFILTER_DESCRIPTOR *Description) {
    (void)This;
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_WaveFilterDesc;
    return STATUS_SUCCESS;
}

static NTSTATUS Wave_DataRangeIntersection(PVOID This, ULONG PinId, PKSDATARANGE DataRange,
                                           PKSDATARANGE MatchingDataRange, ULONG OutputBufferLength,
                                           PVOID ResultantFormat, ULONG *ResultantFormatLength)
{
    (void)This; (void)MatchingDataRange;
    if ((PinId != 0u && PinId != 2u) || !DataRange || !ResultantFormatLength) return STATUS_INVALID_PARAMETER;
    if (!o1_guid_eq(&DataRange->MajorFormat, &O1_KSDATAFORMAT_TYPE_AUDIO)) return STATUS_NO_MATCH;

    ULONG ch = O1A_CHANNELS;
    ULONG bits = O1A_BITS_PER_SAMPLE;
    if (DataRange->FormatSize >= sizeof(KSDATARANGE_AUDIO)) {
        const KSDATARANGE_AUDIO *a = (const KSDATARANGE_AUDIO *)DataRange;
        if (a->MinimumSampleFrequency > O1A_SAMPLE_RATE || a->MaximumSampleFrequency < O1A_SAMPLE_RATE) {
            return STATUS_NO_MATCH;
        }
        if (PinId == 0u) {
            if (a->MaximumChannels < O1A_CHANNELS ||
                a->MinimumBitsPerSample > O1A_BITS_PER_SAMPLE || a->MaximumBitsPerSample < O1A_BITS_PER_SAMPLE) {
                return STATUS_NO_MATCH;
            }
        } else {
            /* Capture Pin 2: prefer 2ch 16-bit, allow 1ch or 24/32-bit if requested */
            if (a->MaximumChannels < 1u) return STATUS_NO_MATCH;
            ch = (a->MaximumChannels >= 2u) ? 2u : 1u;
            if (a->MinimumBitsPerSample <= 16u && a->MaximumBitsPerSample >= 16u) bits = 16u;
            else if (a->MinimumBitsPerSample <= 24u && a->MaximumBitsPerSample >= 24u) bits = 24u;
            else if (a->MinimumBitsPerSample <= 32u && a->MaximumBitsPerSample >= 32u) bits = 32u;
            else return STATUS_NO_MATCH;
        }
    }

    const ULONG need = (ULONG)sizeof(KSDATAFORMAT_WAVEFORMATEX);
    *ResultantFormatLength = need;
    if (OutputBufferLength == 0u) return STATUS_BUFFER_OVERFLOW;
    if (OutputBufferLength < need || !ResultantFormat) return STATUS_BUFFER_TOO_SMALL;

    ULONG blkAlign = ch * (bits / 8u);
    KSDATAFORMAT_WAVEFORMATEX *out = (KSDATAFORMAT_WAVEFORMATEX *)ResultantFormat;
    v_memzero(out, sizeof(*out));
    out->DataFormat.FormatSize   = need;
    out->DataFormat.SampleSize   = blkAlign;
    out->DataFormat.MajorFormat  = O1_KSDATAFORMAT_TYPE_AUDIO;
    out->DataFormat.SubFormat    = O1_KSDATAFORMAT_SUBTYPE_PCM;
    out->DataFormat.Specifier    = O1_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    out->WaveFormatEx.wFormatTag      = WAVE_FORMAT_PCM;
    out->WaveFormatEx.nChannels       = (WORD)ch;
    out->WaveFormatEx.nSamplesPerSec  = O1A_SAMPLE_RATE;
    out->WaveFormatEx.nAvgBytesPerSec = O1A_SAMPLE_RATE * blkAlign;
    out->WaveFormatEx.nBlockAlign     = (WORD)blkAlign;
    out->WaveFormatEx.wBitsPerSample  = (WORD)bits;
    out->WaveFormatEx.cbSize          = 0u;
    return STATUS_SUCCESS;
}

static NTSTATUS Wave_Init(PVOID This, PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTWAVERT Port) {
    (void)UnknownAdapter; (void)ResourceList;
    O1MINIPORT_WAVE *w = (O1MINIPORT_WAVE *)This;
    if (!Port) return STATUS_INVALID_PARAMETER;
    w->port = Port;
    Port->lpVtbl->AddRef(Port);
    return STATUS_SUCCESS;
}

static NTSTATUS Wave_NewStream(PVOID This, PMINIPORTWAVERTSTREAM *Stream, PPORTWAVERTSTREAM PortStream,
                               ULONG Pin, BOOLEAN Capture, PKSDATAFORMAT DataFormat)
{
    O1MINIPORT_WAVE *w = (O1MINIPORT_WAVE *)This;
    if (!Stream || !PortStream) return STATUS_INVALID_PARAMETER;
    if (!Capture && Pin != 0u) return STATUS_INVALID_PARAMETER;
    if (Capture && Pin != 2u)  return STATUS_INVALID_PARAMETER;
    ULONG ch = 0u, bits = 0u;
    if (!o1_validate_format_ex(DataFormat, Capture, &ch, &bits)) return STATUS_NO_MATCH;

    O1WAVE_STREAM *s = (O1WAVE_STREAM *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(O1WAVE_STREAM), O1A_POOL_TAG);
    if (!s) return STATUS_INSUFFICIENT_RESOURCES;
    v_memzero(s, sizeof(*s));

    s->lpVtbl        = &g_StreamVtbl;
    s->refCount      = 1;
    s->adapter       = w->adapter;
    s->portStream    = PortStream;
    s->isCapture     = Capture ? 1 : 0;
    s->channels      = ch;
    s->bitsPerSample = bits;
    s->blockAlign    = ch * (bits / 8u);
    s->state         = KSSTATE_STOP;
    PortStream->lpVtbl->AddRef(PortStream);
    KeInitializeSpinLock(&s->lock);
    KeInitializeEvent(&s->wakeEvent, 1 /* SynchronizationEvent */, 0);
    KeInitializeEvent(&s->idleEvent, 0 /* NotificationEvent */, 1);

    OBJECT_ATTRIBUTES oa;
    v_memzero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.Attributes = OBJ_KERNEL_HANDLE;

    NTSTATUS st = PsCreateSystemThread(&s->threadHandle, THREAD_ALL_ACCESS, &oa, NULL, NULL, o1_pump_thread_proc, s);
    if (!NT_SUCCESS(st)) {
        PortStream->lpVtbl->Release(PortStream);
        ExFreePoolWithTag(s, O1A_POOL_TAG);
        return st;
    }
    (void)ObReferenceObjectByHandle(s->threadHandle, THREAD_ALL_ACCESS, NULL, 0, &s->threadObj, NULL);

    if (Capture) {
        w->adapter->activeCaptureStream = s;
    } else {
        w->adapter->activeStream = s;
    }
    *Stream = (PMINIPORTWAVERTSTREAM)s;
    return STATUS_SUCCESS;
}

static NTSTATUS Wave_GetDeviceDescription(PVOID This, PDEVICE_DESCRIPTION DeviceDescription) {
    (void)This;
    if (!DeviceDescription) return STATUS_INVALID_PARAMETER;
    v_memzero(DeviceDescription, sizeof(DEVICE_DESCRIPTION));
    DeviceDescription->Master            = 1u;
    DeviceDescription->ScatterGather     = 1u;
    DeviceDescription->Dma32BitAddresses = 1u;
    DeviceDescription->InterfaceType     = PCIBus;
    DeviceDescription->MaximumLength     = 0xFFFFFFFFu;
    return STATUS_SUCCESS;
}

static const IMiniportWaveRTVtbl g_WaveVtbl = {
    Wave_QueryInterface,
    Wave_AddRef,
    Wave_Release,
    Wave_GetDescription,
    Wave_DataRangeIntersection,
    Wave_Init,
    Wave_NewStream,
    Wave_GetDeviceDescription
};

/* =========================================================================
 * Topology Property Handlers (Volume, Mute, CPU Resources, Jack Description)
 * ========================================================================= */

static NTSTATUS Topo_HandleVolume(PPCPROPERTY_REQUEST req) {
    O1AUDIO_ADAPTER *e = &g_adapter;
    int isMic = (req->Node == 2u) ? 1 : 0;
    LONG minVol  = isMic ? O1A_MIC_VOL_MIN_FIXED  : O1A_VOL_MIN_DB_FIXED;
    LONG maxVol  = isMic ? O1A_MIC_VOL_MAX_FIXED  : O1A_VOL_MAX_DB_FIXED;
    ULONG stepV  = isMic ? O1A_MIC_VOL_STEP_FIXED : O1A_VOL_STEP_DB_FIXED;
    volatile LONG *volArr = isMic ? e->micVolFixed : e->winVolFixed;
    volatile LONG *dirtyP = isMic ? &e->micVolDirty : &e->volDirty;

    if (req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        const ULONG total = (ULONG)(sizeof(KSPROPERTY_DESCRIPTION) +
                                    sizeof(KSPROPERTY_MEMBERSHEADER) +
                                    2u * sizeof(KSPROPERTY_STEPPING_LONG));
        if (req->ValueSize == sizeof(ULONG) && req->Value) {
            *(ULONG *)req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            return STATUS_SUCCESS;
        }
        if (req->ValueSize == sizeof(KSPROPERTY_DESCRIPTION) && req->Value) {
            PKSPROPERTY_DESCRIPTION d = (PKSPROPERTY_DESCRIPTION)req->Value;
            v_memzero(d, sizeof(*d));
            d->AccessFlags      = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            d->DescriptionSize  = total;
            d->PropTypeSet.Set  = O1_KSPROPTYPESETID_General;
            d->PropTypeSet.Id   = VT_I4;
            d->MembersListCount = 1u;
            return STATUS_SUCCESS;
        }
        if (req->ValueSize >= total && req->Value) {
            PKSPROPERTY_DESCRIPTION d = (PKSPROPERTY_DESCRIPTION)req->Value;
            v_memzero(d, total);
            d->AccessFlags      = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            d->DescriptionSize  = total;
            d->PropTypeSet.Set  = O1_KSPROPTYPESETID_General;
            d->PropTypeSet.Id   = VT_I4;
            d->MembersListCount = 1u;

            PKSPROPERTY_MEMBERSHEADER m = (PKSPROPERTY_MEMBERSHEADER)(d + 1);
            m->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
            m->MembersSize  = sizeof(KSPROPERTY_STEPPING_LONG);
            m->MembersCount = 2u;
            m->Flags        = KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_MULTICHANNEL |
                              KSPROPERTY_MEMBER_FLAG_BASICSUPPORT_UNIFORM;

            PKSPROPERTY_STEPPING_LONG r = (PKSPROPERTY_STEPPING_LONG)(m + 1);
            for (ULONG i = 0; i < 2u; ++i) {
                r[i].SteppingDelta        = stepV;
                r[i].Reserved             = 0u;
                r[i].Bounds.SignedMinimum = minVol;
                r[i].Bounds.SignedMaximum = maxVol;
            }
            req->ValueSize = total;
            return STATUS_SUCCESS;
        }
        req->ValueSize = total;
        return (req->ValueSize == 0u) ? STATUS_BUFFER_OVERFLOW : STATUS_BUFFER_TOO_SMALL;
    }

    if (!req->Value || req->ValueSize < sizeof(LONG)) {
        req->ValueSize = sizeof(LONG);
        return STATUS_BUFFER_TOO_SMALL;
    }

    LONG ch = -1;
    if (req->Instance && req->InstanceSize >= sizeof(LONG)) ch = *(const LONG *)req->Instance;

    if (req->Verb & KSPROPERTY_TYPE_GET) {
        ULONG idx = (ch == 1) ? 1u : 0u;
        *(LONG *)req->Value = a_load32(&volArr[idx]);
        req->ValueSize = sizeof(LONG);
        return STATUS_SUCCESS;
    }
    if (req->Verb & KSPROPERTY_TYPE_SET) {
        LONG val = *(const LONG *)req->Value;
        if (val > maxVol) val = maxVol;
        if (val < minVol) val = minVol;
        if (ch == 0) {
            a_store32(&volArr[0], val);
        } else if (ch == 1) {
            a_store32(&volArr[1], val);
        } else {
            a_store32(&volArr[0], val);
            a_store32(&volArr[1], val);
        }
        a_store32(dirtyP, 1);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS Topo_HandleMute(PPCPROPERTY_REQUEST req) {
    O1AUDIO_ADAPTER *e = &g_adapter;
    int isMic = (req->Node == 3u) ? 1 : 0;
    volatile LONG *muteP  = isMic ? &e->micMuted    : &e->muted;
    volatile LONG *dirtyP = isMic ? &e->micVolDirty : &e->volDirty;

    if (req->Verb & KSPROPERTY_TYPE_BASICSUPPORT) {
        if (req->ValueSize == sizeof(ULONG) && req->Value) {
            *(ULONG *)req->Value = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            return STATUS_SUCCESS;
        }
        if (req->ValueSize >= sizeof(KSPROPERTY_DESCRIPTION) && req->Value) {
            PKSPROPERTY_DESCRIPTION d = (PKSPROPERTY_DESCRIPTION)req->Value;
            v_memzero(d, sizeof(*d));
            d->AccessFlags      = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET | KSPROPERTY_TYPE_BASICSUPPORT;
            d->DescriptionSize  = sizeof(KSPROPERTY_DESCRIPTION);
            d->PropTypeSet.Set  = O1_KSPROPTYPESETID_General;
            d->PropTypeSet.Id   = VT_BOOL;
            d->MembersListCount = 0u;
            req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
            return STATUS_SUCCESS;
        }
        req->ValueSize = sizeof(KSPROPERTY_DESCRIPTION);
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (!req->Value || req->ValueSize < sizeof(BOOL)) {
        req->ValueSize = sizeof(BOOL);
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (req->Verb & KSPROPERTY_TYPE_GET) {
        *(BOOL *)req->Value = a_load32(muteP) ? 1 : 0;
        req->ValueSize = sizeof(BOOL);
        return STATUS_SUCCESS;
    }
    if (req->Verb & KSPROPERTY_TYPE_SET) {
        LONG m = (*(const BOOL *)req->Value) ? 1 : 0;
        a_store32(muteP, m);
        a_store32(dirtyP, 1);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS Topo_HandleCpuResources(PPCPROPERTY_REQUEST req) {
    if (req->Verb & KSPROPERTY_TYPE_GET) {
        if (!req->Value || req->ValueSize < sizeof(ULONG)) {
            req->ValueSize = sizeof(ULONG);
            return STATUS_BUFFER_TOO_SMALL;
        }
        *(ULONG *)req->Value = KSAUDIO_CPU_RESOURCES_NOT_HOST_CPU;
        req->ValueSize = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS Topo_HandleJackDescription(PPCPROPERTY_REQUEST req) {
    if (req->Verb & KSPROPERTY_TYPE_GET) {
        const ULONG need = (ULONG)sizeof(KSJACK_DESCRIPTION);
        if (req->ValueSize == 0u) {
            req->ValueSize = need;
            return STATUS_BUFFER_OVERFLOW;
        }
        if (!req->Value || req->ValueSize < need) {
            req->ValueSize = need;
            return STATUS_BUFFER_TOO_SMALL;
        }
        PKSJACK_DESCRIPTION j = (PKSJACK_DESCRIPTION)req->Value;
        j->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
        j->Color          = 0x00000000u;
        j->ConnectionType = 3u; /* eConnTypeAtapiInternal */
        j->GeoLocation    = 9u; /* eGeoLocInsideMobileLid */
        j->GenLocation    = 0u; /* eGenLocPrimaryBox */
        j->PortConnection = 1u; /* ePortConnIntegratedDevice */
        j->IsConnected    = 1;
        req->ValueSize = need;
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

/* =========================================================================
 * Topology Filter Descriptor & IMiniportTopology Implementation
 * ========================================================================= */

static const PCPROPERTY_ITEM g_TopoVolProps[] = {
    {
        &O1_KSPROPSETID_Audio,
        KSPROPERTY_AUDIO_VOLUMELEVEL,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        Topo_HandleVolume
    },
    {
        &O1_KSPROPSETID_Audio,
        KSPROPERTY_AUDIO_CPU_RESOURCES,
        PCPROPERTY_ITEM_FLAG_GET,
        Topo_HandleCpuResources
    }
};

static const PCAUTOMATION_TABLE g_TopoVolAutomation = {
    sizeof(PCPROPERTY_ITEM), 2u, g_TopoVolProps,
    0u, 0u, NULL,
    0u, 0u, NULL,
    0u
};

static const PCPROPERTY_ITEM g_TopoMuteProps[] = {
    {
        &O1_KSPROPSETID_Audio,
        KSPROPERTY_AUDIO_MUTE,
        PCPROPERTY_ITEM_FLAG_GET | PCPROPERTY_ITEM_FLAG_SET | PCPROPERTY_ITEM_FLAG_BASICSUPPORT,
        Topo_HandleMute
    },
    {
        &O1_KSPROPSETID_Audio,
        KSPROPERTY_AUDIO_CPU_RESOURCES,
        PCPROPERTY_ITEM_FLAG_GET,
        Topo_HandleCpuResources
    }
};

static const PCAUTOMATION_TABLE g_TopoMuteAutomation = {
    sizeof(PCPROPERTY_ITEM), 2u, g_TopoMuteProps,
    0u, 0u, NULL,
    0u, 0u, NULL,
    0u
};

static const PCPROPERTY_ITEM g_TopoFilterProps[] = {
    {
        &O1_KSPROPSETID_Jack,
        KSPROPERTY_JACK_DESCRIPTION,
        PCPROPERTY_ITEM_FLAG_GET,
        Topo_HandleJackDescription
    }
};

static const PCAUTOMATION_TABLE g_TopoFilterAutomation = {
    sizeof(PCPROPERTY_ITEM), 1u, g_TopoFilterProps,
    0u, 0u, NULL,
    0u, 0u, NULL,
    0u
};

static const PCPIN_DESCRIPTOR g_TopoPins[] = {
    /* Pin 0: Render Bridge Input <- WaveRT Pin 1 */
    {
        0u, 0u, 0u,
        NULL,
        {
            0u, NULL,
            0u, NULL,
            1u, g_PinDataRangePtrsAnalog,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &O1_KSCATEGORY_AUDIO,
            NULL,
            { 0LL }
        }
    },
    /* Pin 1: Internal Speaker Bridge Output */
    {
        0u, 0u, 0u,
        NULL,
        {
            0u, NULL,
            0u, NULL,
            1u, g_PinDataRangePtrsAnalog,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &O1_KSNODETYPE_SPEAKER,
            NULL,
            { 0LL }
        }
    },
    /* Pin 2: Internal Microphone Physical Input */
    {
        0u, 0u, 0u,
        NULL,
        {
            0u, NULL,
            0u, NULL,
            1u, g_PinDataRangePtrsAnalog,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            &O1_KSNODETYPE_MICROPHONE,
            NULL,
            { 0LL }
        }
    },
    /* Pin 3: Capture Bridge Output -> WaveRT Pin 3 */
    {
        0u, 0u, 0u,
        NULL,
        {
            0u, NULL,
            0u, NULL,
            1u, g_PinDataRangePtrsAnalog,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            &O1_KSCATEGORY_AUDIO,
            NULL,
            { 0LL }
        }
    }
};

static const PCNODE_DESCRIPTOR g_TopoNodes[] = {
    { 0u, &g_TopoVolAutomation,  &O1_KSNODETYPE_VOLUME, &O1_KSAUDFNAME_MASTER_VOLUME }, /* Node 0 */
    { 0u, &g_TopoMuteAutomation, &O1_KSNODETYPE_MUTE,   &O1_KSAUDFNAME_MASTER_MUTE   }, /* Node 1 */
    { 0u, &g_TopoVolAutomation,  &O1_KSNODETYPE_VOLUME, &O1_KSAUDFNAME_MIC_VOLUME    }, /* Node 2 */
    { 0u, &g_TopoMuteAutomation, &O1_KSNODETYPE_MUTE,   &O1_KSAUDFNAME_MIC_MUTE      }  /* Node 3 */
};

static const PCCONNECTION_DESCRIPTOR g_TopoConnections[] = {
    { KSFILTER_NODE, 0u, 0u, 1u }, /* Pin 0 -> Speaker Volume In  */
    { 0u, 0u, 1u, 1u },            /* Speaker Volume Out -> Speaker Mute In */
    { 1u, 0u, KSFILTER_NODE, 1u }, /* Speaker Mute Out -> Speaker Pin 1 */
    { KSFILTER_NODE, 2u, 2u, 1u }, /* Mic Pin 2 -> Mic Volume In */
    { 2u, 0u, 3u, 1u },            /* Mic Volume Out -> Mic Mute In */
    { 3u, 0u, KSFILTER_NODE, 3u }  /* Mic Mute Out -> Capture Bridge Pin 3 */
};

static const GUID g_TopoCategories[] = {
    { 0x6994AD04u, 0x93EFu, 0x11D0u, { 0xA3u, 0xCCu, 0x00u, 0xA0u, 0xC9u, 0x22u, 0x31u, 0x96u } }, /* AUDIO */
    { 0xDDA54A40u, 0x1E4Cu, 0x11D1u, { 0xA0u, 0x50u, 0x40u, 0x57u, 0x05u, 0xC1u, 0x00u, 0x00u } }  /* TOPOLOGY */
};

static PCFILTER_DESCRIPTOR g_TopoFilterDesc = {
    0u,
    &g_TopoFilterAutomation,
    sizeof(PCPIN_DESCRIPTOR),
    4u,
    g_TopoPins,
    sizeof(PCNODE_DESCRIPTOR),
    4u,
    g_TopoNodes,
    6u,
    g_TopoConnections,
    2u,
    g_TopoCategories
};

static NTSTATUS Topo_QueryInterface(PVOID This, REFIID riid, PVOID *ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    O1MINIPORT_TOPO *t = (O1MINIPORT_TOPO *)This;
    if (o1_is_iunknown(riid) || o1_guid_eq(riid, &O1_IID_IMiniport) || o1_guid_eq(riid, &O1_IID_IMiniportTopology)) {
        *ppv = t;
        a_inc32(&t->refCount);
        return STATUS_SUCCESS;
    }
    return E_NOINTERFACE;
}

static ULONG Topo_AddRef(PVOID This) {
    O1MINIPORT_TOPO *t = (O1MINIPORT_TOPO *)This;
    return (ULONG)a_inc32(&t->refCount);
}

static ULONG Topo_Release(PVOID This) {
    O1MINIPORT_TOPO *t = (O1MINIPORT_TOPO *)This;
    LONG r = a_dec32(&t->refCount);
    if (r == 0 && t->port) {
        t->port->lpVtbl->Release(t->port);
        t->port = NULL;
    }
    return (ULONG)r;
}

static NTSTATUS Topo_GetDescription(PVOID This, PPCFILTER_DESCRIPTOR *Description) {
    (void)This;
    if (!Description) return STATUS_INVALID_PARAMETER;
    *Description = &g_TopoFilterDesc;
    return STATUS_SUCCESS;
}

static NTSTATUS Topo_DataRangeIntersection(PVOID This, ULONG PinId, PKSDATARANGE DataRange,
                                           PKSDATARANGE MatchingDataRange, ULONG OutputBufferLength,
                                           PVOID ResultantFormat, ULONG *ResultantFormatLength)
{
    (void)This; (void)PinId; (void)DataRange; (void)MatchingDataRange;
    (void)OutputBufferLength; (void)ResultantFormat; (void)ResultantFormatLength;
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS Topo_Init(PVOID This, PUNKNOWN UnknownAdapter, PRESOURCELIST ResourceList, PPORTTOPOLOGY Port) {
    (void)UnknownAdapter; (void)ResourceList;
    O1MINIPORT_TOPO *t = (O1MINIPORT_TOPO *)This;
    if (!Port) return STATUS_INVALID_PARAMETER;
    t->port = Port;
    Port->lpVtbl->AddRef(Port);
    return STATUS_SUCCESS;
}

static const IMiniportTopologyVtbl g_TopoVtbl = {
    Topo_QueryInterface,
    Topo_AddRef,
    Topo_Release,
    Topo_GetDescription,
    Topo_DataRangeIntersection,
    Topo_Init
};

/* =========================================================================
 * IAdapterPowerManagement (Unconditional Mute on Sleep/D3, Re-verify on D0)
 * ========================================================================= */

static NTSTATUS Pwr_QueryInterface(PVOID This, REFIID riid, PVOID *ppv) {
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    O1POWER_MGMT *p = (O1POWER_MGMT *)This;
    if (o1_is_iunknown(riid) || o1_guid_eq(riid, &O1_IID_IAdapterPowerManagement)) {
        *ppv = p;
        a_inc32(&p->refCount);
        return STATUS_SUCCESS;
    }
    return E_NOINTERFACE;
}

static ULONG Pwr_AddRef(PVOID This) {
    O1POWER_MGMT *p = (O1POWER_MGMT *)This;
    return (ULONG)a_inc32(&p->refCount);
}

static ULONG Pwr_Release(PVOID This) {
    O1POWER_MGMT *p = (O1POWER_MGMT *)This;
    return (ULONG)a_dec32(&p->refCount);
}

static void Pwr_PowerChangeState(PVOID This, POWER_STATE NewState) {
    O1POWER_MGMT *p = (O1POWER_MGMT *)This;
    O1AUDIO_ADAPTER *e = p->adapter;
    if (!e || !e->hwMapped) return;

    if (NewState.DeviceState == PowerDeviceD0) {
        (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
        v_hw_bringup_locked(e);
        (void)KeReleaseMutex(&e->hwLock, 0);
    } else {
        if (e->activeCaptureStream) o1_stream_stop_pump(e->activeCaptureStream, 0);
        if (e->activeStream) o1_stream_stop_pump(e->activeStream, 0);
        (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
        v_hw_cap_stop_locked(e);
        v_hw_stream_stop_locked(e);
        (void)KeReleaseMutex(&e->hwLock, 0);
    }
}

static NTSTATUS Pwr_QueryPowerChangeState(PVOID This, POWER_STATE NewStateQuery) {
    (void)This; (void)NewStateQuery;
    return STATUS_SUCCESS;
}

static NTSTATUS Pwr_QueryDeviceCapabilities(PVOID This, PVOID PowerDeviceCaps) {
    (void)This; (void)PowerDeviceCaps;
    return STATUS_SUCCESS;
}

static const IAdapterPowerManagementVtbl g_PwrVtbl = {
    Pwr_QueryInterface,
    Pwr_AddRef,
    Pwr_Release,
    Pwr_PowerChangeState,
    Pwr_QueryPowerChangeState,
    Pwr_QueryDeviceCapabilities
};

/* =========================================================================
 * PortCls Adapter Lifecycle (StartDevice, AddDevice, PnP/Shutdown Wrapper)
 * ========================================================================= */

static NTSTATUS O1StartDevice(PDEVICE_OBJECT DeviceObject, PIRP Irp, PRESOURCELIST ResourceList) {
    O1AUDIO_ADAPTER *e = &g_adapter;
    e->fdo = DeviceObject;

    (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
    NTSTATUS st = v_hw_init(e);
    (void)KeReleaseMutex(&e->hwLock, 0);
    if (!NT_SUCCESS(st)) return st;

    /* 1. Register IAdapterPowerManagement for sleep/shutdown amp safety */
    e->powerMgmt.lpVtbl   = &g_PwrVtbl;
    e->powerMgmt.refCount = 1;
    e->powerMgmt.adapter  = e;
    (void)PcRegisterAdapterPowerManagement((PUNKNOWN)&e->powerMgmt, DeviceObject);

    /* 2. Create & register WaveRT subdevice ("Wave") */
    PPORT portWave = NULL;
    st = PcNewPort(&portWave, &O1_CLSID_PortWaveRT);
    if (!NT_SUCCESS(st) || !portWave) return NT_SUCCESS(st) ? STATUS_INSUFFICIENT_RESOURCES : st;

    e->miniWave.lpVtbl   = &g_WaveVtbl;
    e->miniWave.refCount = 1;
    e->miniWave.adapter  = e;
    e->miniWave.port     = NULL;

    st = portWave->lpVtbl->Init(portWave, DeviceObject, Irp, (PUNKNOWN)&e->miniWave, NULL, ResourceList);
    if (!NT_SUCCESS(st)) {
        portWave->lpVtbl->Release(portWave);
        return st;
    }
    st = PcRegisterSubdevice(DeviceObject, L"Wave", (PUNKNOWN)portWave);
    if (!NT_SUCCESS(st)) {
        portWave->lpVtbl->Release(portWave);
        return st;
    }

    /* 3. Create & register Topology subdevice ("Topology") */
    PPORT portTopo = NULL;
    st = PcNewPort(&portTopo, &O1_CLSID_PortTopology);
    if (!NT_SUCCESS(st) || !portTopo) {
        portWave->lpVtbl->Release(portWave);
        return NT_SUCCESS(st) ? STATUS_INSUFFICIENT_RESOURCES : st;
    }

    e->miniTopo.lpVtbl   = &g_TopoVtbl;
    e->miniTopo.refCount = 1;
    e->miniTopo.adapter  = e;
    e->miniTopo.port     = NULL;

    st = portTopo->lpVtbl->Init(portTopo, DeviceObject, Irp, (PUNKNOWN)&e->miniTopo, NULL, ResourceList);
    if (!NT_SUCCESS(st)) {
        portTopo->lpVtbl->Release(portTopo);
        portWave->lpVtbl->Release(portWave);
        return st;
    }
    st = PcRegisterSubdevice(DeviceObject, L"Topology", (PUNKNOWN)portTopo);
    if (!NT_SUCCESS(st)) {
        portTopo->lpVtbl->Release(portTopo);
        portWave->lpVtbl->Release(portWave);
        return st;
    }

    /* 4. Connect WaveRT render bridge (1) -> Topology render bridge (0),
     *    and Topology capture bridge (3) -> WaveRT capture bridge (3) */
    st = PcRegisterPhysicalConnection(DeviceObject, (PUNKNOWN)portWave, 1u, (PUNKNOWN)portTopo, 0u);
    if (NT_SUCCESS(st)) {
        st = PcRegisterPhysicalConnection(DeviceObject, (PUNKNOWN)portTopo, 3u, (PUNKNOWN)portWave, 3u);
    }

    portTopo->lpVtbl->Release(portTopo);
    portWave->lpVtbl->Release(portWave);
    return st;
}

static NTSTATUS O1AddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PhysicalDeviceObject) {
    return PcAddAdapterDevice(DriverObject, PhysicalDeviceObject, O1StartDevice, 4u, 0u);
}

/* =========================================================================
 * Sideband Control Device (\Device\O1AudioViolin) for o1audioctl.exe
 * ========================================================================= */

static NTSTATUS O1ControlIoctl(PIRP Irp) {
    IO_STACK_LOCATION *sl = Irp->Tail.Overlay.CurrentStackLocation;
    ULONG code = sl->Parameters.DeviceIoControl.IoControlCode;
    ULONG inLen = sl->Parameters.DeviceIoControl.InputBufferLength;
    ULONG outLen = sl->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = Irp->AssociatedIrp.SystemBuffer;
    O1AUDIO_ADAPTER *e = &g_adapter;
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0u;

    if (code == IOCTL_O1AUD_PROBE) {
        if (!buf || outLen < sizeof(O1AudProbeResult)) { st = STATUS_BUFFER_TOO_SMALL; goto done; }
        O1AudProbeResult *r = (O1AudProbeResult *)buf;
        v_memzero(r, sizeof(*r));
        (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
        if (e->hwMapped) {
            r->lpis_actrl_a0  = cb_mmio_rd32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_STATUS);
            r->lpis_actrl_b0  = cb_mmio_rd32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_VOTE);
            r->i2c0_clk_ok    = (uint32_t)v_enable_i2c_clk(e, 0u);
            r->i2c1_clk_ok    = (uint32_t)v_enable_i2c_clk(e, 1u);
            r->i2c0_comp_type = v_rd32(&e->i2c0, 0xFCu);
            r->i2c1_comp_type = v_rd32(&e->i2c1, 0xFCu);
            uint8_t mb[4] = { 0 };
            v_spmi_lock(e);
            r->mldo8_rc = o1v_spmi_read(&e->ops, O1V_SPMI_USID_MPMIC, O1V_SPMI_REG_MLDO8_EN, mb, 4u);
            v_spmi_unlock(e);
            r->mldo8_regs = (uint32_t)mb[0] | ((uint32_t)mb[1] << 8) | ((uint32_t)mb[2] << 16) | ((uint32_t)mb[3] << 24);
            (void)o1v_cs35l43_probe_all(&e->ops, r);
        }
        (void)KeReleaseMutex(&e->hwLock, 0);
        info = sizeof(O1AudProbeResult);
    } else if (code == IOCTL_O1AUD_ADSP_BOOT) {
        if (!buf || outLen < sizeof(O1AudBootResult)) { st = STATUS_BUFFER_TOO_SMALL; goto done; }
        O1AudBootResult *r = (O1AudBootResult *)buf;
        v_memzero(r, sizeof(*r));
        (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
        if (e->hwMapped) {
            r->pre_status_a0 = cb_mmio_rd32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_STATUS);
            /* If TX doorbell is stuck (ADSP wedged), power-cycle ASP cleanly via VoteMng */
            if (cb_mmio_rd32(e, O1V_BLK_IPC1_NS, O1V_IPCM_SEND(O1V_IPCM_TX_MBOX)) != 0u) {
                uint32_t ack0 = 0u;
                cb_mmio_wr32(e, O1V_BLK_IPC1_NS, O1V_IPCM_SEND(O1V_IPCM_TX_MBOX), 0u);
                (void)o1v_vote_asp(&e->ops, 0u, &ack0);
                cb_mmio_wr32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_VOTE, 0u);
                v_delay_us(e, 30000u);
                cb_mmio_wr32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_STATUS, 0u);
            }
            v_hw_bringup_locked(e);
            r->post_status_a0 = cb_mmio_rd32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_STATUS);
            r->ipc_tx_wr_idx  = cb_mmio_rd32(e, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x0Cu);
            r->ipc_rx_wr_idx  = cb_mmio_rd32(e, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x0Cu);
            r->ipc_rx_count   = cb_mmio_rd32(e, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x08u);
            r->ipcm_mis       = cb_mmio_rd32(e, O1V_BLK_IPC1_NS, O1V_IPCM_MIS(O1V_IPCM_RX_SRC_CHN));
            r->ipcm_ris       = cb_mmio_rd32(e, O1V_BLK_IPC1_NS, O1V_IPCM_RIS(O1V_IPCM_RX_SRC_CHN));
            r->rc             = e->hwReady ? 0 : -1;
        } else {
            r->rc = -2;
        }
        (void)KeReleaseMutex(&e->hwLock, 0);
        info = sizeof(O1AudBootResult);
    } else if (code == IOCTL_O1AUD_ADSP_PING) {
        if (!buf || outLen < sizeof(O1AudPingResult)) { st = STATUS_BUFFER_TOO_SMALL; goto done; }
        O1AudPingResult *r = (O1AudPingResult *)buf;
        v_memzero(r, sizeof(*r));
        (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
        if (e->hwMapped) {
            r->rx_count_before = cb_mmio_rd32(e, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x08u);
            uint8_t ping[8] = { 0x08u, 0x00u, 0x01u, 0x00u, 0x08u, 0x00u, 0x00u, 0x00u };
            r->rc = v_send_adsp_msg(e, ping, sizeof(ping));
            r->tx_ack_ok = (r->rc == 0) ? 1u : 0u;
            v_delay_us(e, 15000u);
            uint32_t lastw[4] = { 0 };
            (void)o1v_ipc_rx_drain(&e->ops, lastw);
            for (int i = 0; i < 4; ++i) r->ipcm_rx_words[i] = lastw[i];
            r->tx_count       = cb_mmio_rd32(e, O1V_BLK_IPC_RING, O1V_IPC_TX_HDR_OFF + 0x08u);
            r->rx_count_after = cb_mmio_rd32(e, O1V_BLK_IPC_RING, O1V_IPC_RX_HDR_OFF + 0x08u);
            r->rx_seen        = (r->rx_count_after > r->rx_count_before) ? 1u : 0u;
            r->lpis_actrl_a0  = cb_mmio_rd32(e, O1V_BLK_LPIS_ACTRL, O1V_LPIS_ACTRL_ADSP_STATUS);
        } else {
            r->rc = -2;
        }
        (void)KeReleaseMutex(&e->hwLock, 0);
        info = sizeof(O1AudPingResult);
    } else if (code == IOCTL_O1AUD_MUTE_ALL) {
        (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
        if (e->hwMapped) { o1v_cs35l43_mute_all(&e->ops); e->ampsPowered = 0; }
        (void)KeReleaseMutex(&e->hwLock, 0);
    } else if (code == IOCTL_O1AUD_GET_LOG) {
        if (!buf || outLen < 2u) { st = STATUS_BUFFER_TOO_SMALL; goto done; }
        ULONG n = e->logLen;
        if (n + 1u > outLen) n = outLen - 1u;
        v_memcpy(buf, e->logBuf, n);
        ((char *)buf)[n] = '\0';
        info = n + 1u;
    } else if (code == IOCTL_O1AUD_MIC_STATUS) {
        if (!buf || outLen < sizeof(O1AudMicStatusResult)) { st = STATUS_BUFFER_TOO_SMALL; goto done; }
        O1AudMicStatusResult *r = (O1AudMicStatusResult *)buf;
        v_memzero(r, sizeof(*r));
        (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
        r->codec_probed   = (uint32_t)e->micProbed;
        r->codec_ready    = (uint32_t)e->micReady;
        r->codec_active   = (uint32_t)e->micActive;
        r->codec_devid    = (uint32_t)e->micDevId;
        r->i2c2_clk_ok    = e->i2c2ClkOk;
        r->i2c2_comp_type = e->i2c2CompType;
        r->ffa_pin227_rc  = e->ffaPin227Rc;
        r->ffa_pin228_rc  = e->ffaPin228Rc;
        r->cap_active     = (uint32_t)e->capStreaming;
        r->cap_ring_pa    = e->adspCapDdrPa;
        r->cap_periods_rx = e->capPeriodsRx;
        r->cap_peak_abs   = e->capPeakAbs;
        r->cap_rms        = e->capRms;
        r->mic_vol_q16    = (a_load32(&e->micVolFixed[0]) / 2) + (a_load32(&e->micVolFixed[1]) / 2);
        r->mic_muted      = (uint32_t)(a_load32(&e->micMuted) ? 1u : 0u);
        r->last_err       = e->micLastErr;
        if (e->hwMapped && e->adspCapDdrVa) {
            r->cap_hdr_rptr = *(const volatile uint32_t *)(e->adspCapDdrVa + 0x00u);
            r->cap_hdr_wptr = *(const volatile uint32_t *)(e->adspCapDdrVa + 0x04u);
        }
        if (e->hwMapped && e->i2c2.va && e->micProbed) {
            o1v_cs47l92_read_status(&e->ops, r);
        }
        (void)KeReleaseMutex(&e->hwLock, 0);
        info = sizeof(O1AudMicStatusResult);
    } else if (code == IOCTL_O1AUD_MIC_CAPTURE) {
        if (!buf || outLen < sizeof(O1AudMicCaptureHeader)) { st = STATUS_BUFFER_TOO_SMALL; goto done; }
        uint32_t dur_ms = 1000u, ch = 2u;
        if (inLen >= sizeof(O1AudMicCaptureReq)) {
            const O1AudMicCaptureReq *req = (const O1AudMicCaptureReq *)buf;
            dur_ms = req->duration_ms;
            ch     = req->channels;
        }
        if (dur_ms < 100u) dur_ms = 100u;
        if (dur_ms > O1AUD_MIC_CAP_MAX_MS) dur_ms = O1AUD_MIC_CAP_MAX_MS;
        if (ch != 1u && ch != 2u) ch = 2u;

        uint32_t periods_want = (dur_ms + 19u) / 20u;
        uint32_t bytes_per_period = O1A_ADSP_PERIOD_FRAMES * ch * 2u;
        uint32_t max_pcm = outLen - (uint32_t)sizeof(O1AudMicCaptureHeader);
        if (periods_want * bytes_per_period > max_pcm) {
            periods_want = max_pcm / bytes_per_period;
        }

        O1AudMicCaptureHeader *hdr = (O1AudMicCaptureHeader *)buf;
        v_memzero(hdr, sizeof(*hdr));
        hdr->sample_rate     = O1A_SAMPLE_RATE;
        hdr->channels        = ch;
        hdr->bits_per_sample = 16u;

        (void)KeWaitForSingleObject(&e->hwLock, 0, 0, 0, NULL);
        if (!e->hwMapped || !e->adspCapDdrVa) {
            hdr->rc = -1;
        } else if (e->activeCaptureStream && a_load32(&e->activeCaptureStream->streamRunning)) {
            hdr->rc = -2; /* WASAPI capture active */
        } else {
            int rc = v_hw_cap_start_locked(e, &hdr->startup_ack, &hdr->start_ack);
            hdr->rc = rc;
            if (rc == 0 && periods_want > 0u) {
                uint8_t *pcmDst = (uint8_t *)(hdr + 1);
                uint32_t rd_p = 0u, got_p = 0u, peak_all = 0u;
                uint64_t rms_acc = 0u;
                int16_t tmp_s16[O1A_ADSP_PERIOD_FRAMES * 2u];

                for (uint32_t wait_ms = 0u; got_p < periods_want && wait_ms < (dur_ms + 1500u); wait_ms += 10u) {
                    v_delay_us(e, 10000u);
                    __asm__ volatile("dsb ld" ::: "memory");
                    uint32_t wptr = *(const volatile uint32_t *)(e->adspCapDdrVa + 0x04u);
                    while (rd_p != wptr && got_p < periods_want) {
                        uint32_t slot = rd_p % O1A_ADSP_PERIODS;
                        const volatile uint32_t *src = (const volatile uint32_t *)(e->adspCapDdrVa + 0x20u + slot * O1A_ADSP_PERIOD_BYTES);
                        uint32_t *dst32 = (uint32_t *)tmp_s16;
                        for (uint32_t k = 0; k < O1A_ADSP_PERIOD_BYTES / 4u; ++k) dst32[k] = src[k];
                        rd_p++;
                        *(volatile uint32_t *)(e->adspCapDdrVa + 0x00u) = rd_p + O1A_ADSP_PERIODS;
                        __asm__ volatile("dsb sy" ::: "memory");

                        uint32_t pk = 0u, rms = 0u;
                        (void)o1v_capture_convert_pcm(tmp_s16, O1A_ADSP_PERIOD_FRAMES,
                                                      pcmDst + got_p * bytes_per_period,
                                                      bytes_per_period, 0u, ch, 16u, 32768u, 0,
                                                      &pk, &rms);
                        if (pk > peak_all) peak_all = pk;
                        rms_acc += rms;
                        got_p++;
                        e->capPeriodsRx++;
                    }
                    (void)o1v_ipc_rx_drain(&e->ops, NULL);
                }
                hdr->periods_captured = got_p;
                hdr->data_bytes       = got_p * bytes_per_period;
                hdr->peak_abs         = peak_all;
                hdr->rms              = (got_p > 0u) ? (uint32_t)(rms_acc / got_p) : 0u;
                e->capPeakAbs         = hdr->peak_abs;
                e->capRms             = hdr->rms;
            }
            v_hw_cap_stop_locked(e);
            hdr->stop_ack = 1u;
        }
        (void)KeReleaseMutex(&e->hwLock, 0);
        info = sizeof(O1AudMicCaptureHeader) + hdr->data_bytes;
    } else {
        st = STATUS_INVALID_DEVICE_REQUEST;
    }

done:
    Irp->IoStatus.Status      = st;
    Irp->IoStatus.Information = info;
    IofCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS O1CreateDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    if (DeviceObject == g_controlDo) {
        Irp->IoStatus.Status      = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0u;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    return g_origCreateDispatch ? g_origCreateDispatch(DeviceObject, Irp) : PcDispatchIrp(DeviceObject, Irp);
}

static NTSTATUS O1CloseDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    if (DeviceObject == g_controlDo) {
        Irp->IoStatus.Status      = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0u;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    return g_origCloseDispatch ? g_origCloseDispatch(DeviceObject, Irp) : PcDispatchIrp(DeviceObject, Irp);
}

static NTSTATUS O1IoctlDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    if (DeviceObject == g_controlDo) {
        return O1ControlIoctl(Irp);
    }
    return g_origIoctlDispatch ? g_origIoctlDispatch(DeviceObject, Irp) : PcDispatchIrp(DeviceObject, Irp);
}

static NTSTATUS O1PnpDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    if (DeviceObject == g_controlDo) {
        Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
        Irp->IoStatus.Information = 0u;
        IofCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_NOT_SUPPORTED;
    }
    const uint8_t *irpBytes = (const uint8_t *)Irp;
    const uint8_t *sl = *(const uint8_t * const *)(irpBytes + 0xB8u);
    uint8_t mn = sl ? sl[1] : 0xFFu;

    if (mn == IRP_MN_REMOVE_DEVICE || mn == IRP_MN_SURPRISE_REMOVAL || mn == IRP_MN_STOP_DEVICE) {
        if (g_adapter.activeCaptureStream) {
            o1_stream_stop_pump(g_adapter.activeCaptureStream, 1);
        }
        if (g_adapter.activeStream) {
            o1_stream_stop_pump(g_adapter.activeStream, 1);
        }
        v_hw_cleanup(&g_adapter);
        if (mn == IRP_MN_REMOVE_DEVICE && g_controlDo) {
            UNICODE_STRING dosName;
            RtlInitUnicodeString(&dosName, O1AUD_DOS_DEVICE_NAME_W);
            (void)IoDeleteSymbolicLink(&dosName);
            IoDeleteDevice(g_controlDo);
            g_controlDo = NULL;
        }
    }
    return g_origPnpDispatch ? g_origPnpDispatch(DeviceObject, Irp) : PcDispatchIrp(DeviceObject, Irp);
}

static NTSTATUS O1ShutdownDispatch(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    if (g_adapter.hwMapped) {
        o1v_cs35l43_mute_all(&g_adapter.ops);
        if (g_adapter.micActive && g_adapter.micReady) {
            (void)o1v_cs47l92_stop_mic(&g_adapter.ops);
        }
    }
    return g_origShutdownDispatch ? g_origShutdownDispatch(DeviceObject, Irp) : PcDispatchIrp(DeviceObject, Irp);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    v_memzero(&g_adapter, sizeof(g_adapter));
    KeInitializeMutex(&g_adapter.hwLock, 0u);
    g_adapter.winVolFixed[0] = O1A_VOL_DEFAULT_FIXED;
    g_adapter.winVolFixed[1] = O1A_VOL_DEFAULT_FIXED;
    g_adapter.muted          = 0;
    g_adapter.volDirty       = 0;
    g_adapter.micVolFixed[0] = O1A_MIC_VOL_DEFAULT;
    g_adapter.micVolFixed[1] = O1A_MIC_VOL_DEFAULT;
    g_adapter.micMuted       = 0;
    g_adapter.micVolDirty    = 0;

    NTSTATUS st = PcInitializeAdapterDriver(DriverObject, RegistryPath, O1AddDevice);
    if (NT_SUCCESS(st)) {
        g_origCreateDispatch   = DriverObject->MajorFunction[IRP_MJ_CREATE];
        g_origCloseDispatch    = DriverObject->MajorFunction[IRP_MJ_CLOSE];
        g_origIoctlDispatch    = DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL];
        g_origPnpDispatch      = DriverObject->MajorFunction[IRP_MJ_PNP];
        g_origShutdownDispatch = DriverObject->MajorFunction[IRP_MJ_SHUTDOWN];

        DriverObject->MajorFunction[IRP_MJ_CREATE]         = O1CreateDispatch;
        DriverObject->MajorFunction[IRP_MJ_CLOSE]          = O1CloseDispatch;
        DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = O1IoctlDispatch;
        DriverObject->MajorFunction[IRP_MJ_PNP]            = O1PnpDispatch;
        if (g_origShutdownDispatch) {
            DriverObject->MajorFunction[IRP_MJ_SHUTDOWN] = O1ShutdownDispatch;
        }

        /* Best-effort sideband control device for o1audioctl.exe */
        UNICODE_STRING devName, dosName;
        RtlInitUnicodeString(&devName, O1AUD_NT_DEVICE_NAME_W);
        RtlInitUnicodeString(&dosName, O1AUD_DOS_DEVICE_NAME_W);
        PDEVICE_OBJECT cdo = NULL;
        if (NT_SUCCESS(IoCreateDevice(DriverObject, 0u, &devName, FILE_DEVICE_UNKNOWN, 0u, 0u, &cdo)) && cdo) {
            cdo->Flags |= DO_BUFFERED_IO;
            cdo->Flags &= ~DO_DEVICE_INITIALIZING;
            if (NT_SUCCESS(IoCreateSymbolicLink(&dosName, &devName))) {
                g_controlDo = cdo;
            } else {
                IoDeleteDevice(cdo);
            }
        }
    }
    return st;
}
