/*
 * o1fp_adapter.c - Windows Biometric Framework (WBF / Windows Hello)
 *                  Sensor Adapter (V1.0) + Engine Adapter (V1.0)
 *                  for Goodix Milan Dubai (0x2E) on Xiaomi Pad 7S Pro (violin)
 *
 * Exports:
 *   WbioQuerySensorInterface
 *   WbioQueryEngineInterface
 *
 * Paired with Microsoft's inbox WinBioStorageAdapter.dll for encrypted,
 * reboot-persistent multi-user / multi-finger template storage.
 */

#include <stddef.h>
#include <stdint.h>
#include "o1fp_tee.h"
#include "o1fp_match.h"

/* ---------- Minimal Win32 Imports (kernel32.dll only) ---------- */

typedef void    *HANDLE;
typedef void    *HMODULE;
typedef uint32_t DWORD;
typedef uint32_t ULONG;
typedef uint16_t USHORT;
typedef uint8_t  UCHAR;
typedef uint8_t  BYTE;
typedef uint8_t  BOOLEAN;
typedef int32_t  BOOL;
typedef int32_t  LONG;
typedef int32_t  HRESULT;
typedef uint16_t WCHAR;

typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} GUID;

typedef struct _OVERLAPPED {
    uintptr_t Internal;
    uintptr_t InternalHigh;
    union {
        struct { DWORD Offset; DWORD OffsetHigh; };
        void *Pointer;
    };
    HANDLE hEvent;
} OVERLAPPED, *LPOVERLAPPED;

typedef struct _CRITICAL_SECTION {
    void     *DebugInfo;
    LONG      LockCount;
    LONG      RecursionCount;
    HANDLE    OwningThread;
    HANDLE    LockSemaphore;
    uintptr_t SpinCount;
} CRITICAL_SECTION;

#define WINAPI
#define FALSE 0
#define TRUE  1
#define HEAP_ZERO_MEMORY 0x00000008u
#define INFINITE         0xFFFFFFFFu

#define S_OK                             ((HRESULT)0x00000000L)
#define E_POINTER                        ((HRESULT)0x80004003L)
#define E_INVALIDARG                     ((HRESULT)0x80070057L)
#define E_OUTOFMEMORY                    ((HRESULT)0x8007000EL)
#define E_FAIL                           ((HRESULT)0x80004005L)
#define E_NOTIMPL                        ((HRESULT)0x80004001L)

#define WINBIO_I_MORE_DATA               ((HRESULT)0x00090001L)
#define WINBIO_E_UNKNOWN_ID              ((HRESULT)0x80098003L)
#define WINBIO_E_CANCELED                ((HRESULT)0x80098004L)
#define WINBIO_E_NO_MATCH                ((HRESULT)0x80098005L)
#define WINBIO_E_CAPTURE_ABORTED         ((HRESULT)0x80098006L)
#define WINBIO_E_ENROLLMENT_IN_PROGRESS  ((HRESULT)0x80098007L)
#define WINBIO_E_BAD_CAPTURE             ((HRESULT)0x80098008L)
#define WINBIO_E_INVALID_CONTROL_CODE    ((HRESULT)0x80098009L)
#define WINBIO_E_UNSUPPORTED_DATA_FORMAT ((HRESULT)0x8009800CL)
#define WINBIO_E_UNSUPPORTED_PURPOSE     ((HRESULT)0x8009800EL)
#define WINBIO_E_INVALID_DEVICE_STATE    ((HRESULT)0x8009800FL)
#define WINBIO_E_DEVICE_FAILURE          ((HRESULT)0x80098014L)
#define WINBIO_E_DATABASE_NO_MORE_RECORDS ((HRESULT)0x80098019L)
#define WINBIO_E_DATABASE_NO_RESULTS      ((HRESULT)0x8009801FL)
#define WINBIO_E_DUPLICATE_ENROLLMENT    ((HRESULT)0x80098021L)
#define WINBIO_E_NO_PREBOOT_IDENTITY     ((HRESULT)0x80098033L)

#define WINBIO_FP_POOR_QUALITY           ((ULONG)0x00000007u)
#define WINBIO_FP_MERGE_FAILURE          ((ULONG)0x0000000Au)

#define WINBIO_ADAPTER_TYPE_SENSOR       1u
#define WINBIO_ADAPTER_TYPE_ENGINE       2u

#define WINBIO_SENSOR_STATUS_READY       3u
#define WINBIO_SENSOR_STATUS_FAILURE     6u
#define WINBIO_SENSOR_BASIC_MODE         1u

#define WINBIO_ID_TYPE_NULL              0u
#define WINBIO_ID_TYPE_WILDCARD          1u
#define WINBIO_ID_TYPE_SID               3u
#define WINBIO_IDENTITY_WILDCARD         0x25066282u
#define WINBIO_SUBTYPE_ANY               0xFFu

#define WINBIO_TYPE_FINGERPRINT          0x00000008u
#define WINBIO_ANSI_381_FORMAT_OWNER     0x001Bu
#define WINBIO_ANSI_381_FORMAT_TYPE      0x0401u

#define WINBIO_DATA_FLAG_RAW             0x20u
#define WINBIO_DATA_FLAG_INTERMEDIATE    0x40u
#define WINBIO_DATA_FLAG_PROCESSED       0x80u

#define WINBIO_CBEFF_HEADER_VERSION      0x11u
#define WINBIO_PATRON_HEADER_VERSION     0x11u
#define WINBIO_BIR_FIELD_BIOMETRIC_TYPE        0x0040u
#define WINBIO_BIR_FIELD_BIOMETRIC_SUBTYPE     0x0080u
#define WINBIO_BIR_FIELD_CBEFF_HEADER_VERSION  0x0100u
#define WINBIO_BIR_FIELD_PATRON_HEADER_VERSION 0x0200u
#define WINBIO_BIR_FIELD_BIOMETRIC_PURPOSE     0x0400u
#define WINBIO_BIR_FIELD_QUALITY               0x1000u

__declspec(dllimport) HANDLE GetProcessHeap(void);
__declspec(dllimport) void  *HeapAlloc(HANDLE hHeap, DWORD dwFlags, size_t dwBytes);
__declspec(dllimport) BOOL   HeapFree(HANDLE hHeap, DWORD dwFlags, void *lpMem);
__declspec(dllimport) HANDLE CreateEventW(void *sa, BOOL manualReset, BOOL initState, const WCHAR *name);
__declspec(dllimport) BOOL   SetEvent(HANDLE hEvent);
__declspec(dllimport) BOOL   ResetEvent(HANDLE hEvent);
__declspec(dllimport) BOOL   CloseHandle(HANDLE h);
__declspec(dllimport) HANDLE CreateThread(void *sa, size_t stack, DWORD (WINAPI *fn)(void *), void *arg, DWORD flags, DWORD *tid);
__declspec(dllimport) DWORD  WaitForSingleObject(HANDLE h, DWORD ms);
__declspec(dllimport) void   InitializeCriticalSection(CRITICAL_SECTION *cs);
__declspec(dllimport) void   DeleteCriticalSection(CRITICAL_SECTION *cs);
__declspec(dllimport) void   EnterCriticalSection(CRITICAL_SECTION *cs);
__declspec(dllimport) void   LeaveCriticalSection(CRITICAL_SECTION *cs);

/* ---------- Exact WBF ABI Structures (verified against SDK 10.0.26100.0) ---------- */

typedef struct _WINBIO_ADAPTER_INTERFACE_VERSION {
    USHORT MajorVersion;
    USHORT MinorVersion;
} WINBIO_ADAPTER_INTERFACE_VERSION;

typedef struct _WINBIO_VERSION {
    DWORD MajorVersion;
    DWORD MinorVersion;
} WINBIO_VERSION;

typedef struct _WINBIO_REGISTERED_FORMAT {
    USHORT Owner;
    USHORT Type;
} WINBIO_REGISTERED_FORMAT;

typedef struct _WINBIO_IDENTITY {
    ULONG Type;
    union {
        ULONG Null;
        ULONG Wildcard;
        GUID  TemplateGuid;
        struct {
            ULONG Size;
            UCHAR Data[68];
        } AccountSid;
        UCHAR SecureId[32];
    } Value;
} WINBIO_IDENTITY, *PWINBIO_IDENTITY;

typedef struct _WINBIO_STORAGE_RECORD {
    PWINBIO_IDENTITY Identity;
    UCHAR            SubFactor;
    ULONG           *IndexVector;
    size_t           IndexElementCount;
    UCHAR           *TemplateBlob;
    size_t           TemplateBlobSize;
    UCHAR           *PayloadBlob;
    size_t           PayloadBlobSize;
} WINBIO_STORAGE_RECORD, *PWINBIO_STORAGE_RECORD;

typedef struct _WINBIO_BIR_DATA {
    ULONG Size;
    ULONG Offset;
} WINBIO_BIR_DATA;

typedef struct _WINBIO_BIR {
    WINBIO_BIR_DATA HeaderBlock;
    WINBIO_BIR_DATA StandardDataBlock;
    WINBIO_BIR_DATA VendorDataBlock;
    WINBIO_BIR_DATA SignatureBlock;
} WINBIO_BIR, *PWINBIO_BIR;

typedef struct _WINBIO_BIR_HEADER {
    USHORT                   ValidFields;
    UCHAR                    HeaderVersion;
    UCHAR                    PatronHeaderVersion;
    UCHAR                    DataFlags;
    ULONG                    Type;
    UCHAR                    Subtype;
    UCHAR                    Purpose;
    signed char              DataQuality;
    int64_t                  CreationDate;
    struct { int64_t BeginDate; int64_t EndDate; } ValidityPeriod;
    WINBIO_REGISTERED_FORMAT BiometricDataFormat;
    WINBIO_REGISTERED_FORMAT ProductId;
} WINBIO_BIR_HEADER;

typedef struct _WINBIO_BDB_ANSI_381_HEADER {
    uint64_t                 RecordLength;
    ULONG                    FormatIdentifier;
    ULONG                    VersionNumber;
    WINBIO_REGISTERED_FORMAT ProductId;
    USHORT                   CaptureDeviceId;
    USHORT                   ImageAcquisitionLevel;
    USHORT                   HorizontalScanResolution;
    USHORT                   VerticalScanResolution;
    USHORT                   HorizontalImageResolution;
    USHORT                   VerticalImageResolution;
    UCHAR                    ElementCount;
    UCHAR                    ScaleUnits;
    UCHAR                    PixelDepth;
    UCHAR                    ImageCompressionAlg;
    USHORT                   Reserved;
} WINBIO_BDB_ANSI_381_HEADER;

typedef struct _WINBIO_BDB_ANSI_381_RECORD {
    ULONG  BlockLength;
    USHORT HorizontalLineLength;
    USHORT VerticalLineLength;
    UCHAR  Position;
    UCHAR  CountOfViews;
    UCHAR  ViewNumber;
    UCHAR  ImageQuality;
    UCHAR  ImpressionType;
    UCHAR  Reserved;
} WINBIO_BDB_ANSI_381_RECORD;

typedef struct _WINBIO_SENSOR_INTERFACE  WINBIO_SENSOR_INTERFACE,  *PWINBIO_SENSOR_INTERFACE;
typedef struct _WINBIO_ENGINE_INTERFACE  WINBIO_ENGINE_INTERFACE,  *PWINBIO_ENGINE_INTERFACE;
typedef struct _WINBIO_STORAGE_INTERFACE WINBIO_STORAGE_INTERFACE, *PWINBIO_STORAGE_INTERFACE;

typedef struct _WINBIO_PIPELINE {
    HANDLE                    SensorHandle;
    HANDLE                    EngineHandle;
    HANDLE                    StorageHandle;
    PWINBIO_SENSOR_INTERFACE  SensorInterface;
    PWINBIO_ENGINE_INTERFACE  EngineInterface;
    PWINBIO_STORAGE_INTERFACE StorageInterface;
    void                     *SensorContext;
    void                     *EngineContext;
    void                     *StorageContext;
    void                     *FrameworkInterface;
} WINBIO_PIPELINE, *PWINBIO_PIPELINE;

struct _WINBIO_SENSOR_INTERFACE {
    WINBIO_ADAPTER_INTERFACE_VERSION Version;
    ULONG                            Type;
    size_t                           Size;
    GUID                             AdapterId;
    HRESULT (WINAPI *Attach)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *Detach)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *ClearContext)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *QueryStatus)(PWINBIO_PIPELINE, ULONG *);
    HRESULT (WINAPI *Reset)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *SetMode)(PWINBIO_PIPELINE, ULONG);
    HRESULT (WINAPI *SetIndicatorStatus)(PWINBIO_PIPELINE, ULONG);
    HRESULT (WINAPI *GetIndicatorStatus)(PWINBIO_PIPELINE, ULONG *);
    HRESULT (WINAPI *StartCapture)(PWINBIO_PIPELINE, UCHAR, LPOVERLAPPED *);
    HRESULT (WINAPI *FinishCapture)(PWINBIO_PIPELINE, ULONG *);
    HRESULT (WINAPI *ExportSensorData)(PWINBIO_PIPELINE, PWINBIO_BIR *, size_t *);
    HRESULT (WINAPI *Cancel)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *PushDataToEngine)(PWINBIO_PIPELINE, UCHAR, UCHAR, ULONG *);
    HRESULT (WINAPI *ControlUnit)(PWINBIO_PIPELINE, ULONG, UCHAR *, size_t, UCHAR *, size_t, size_t *, ULONG *);
    HRESULT (WINAPI *ControlUnitPrivileged)(PWINBIO_PIPELINE, ULONG, UCHAR *, size_t, UCHAR *, size_t, size_t *, ULONG *);
};

struct _WINBIO_ENGINE_INTERFACE {
    WINBIO_ADAPTER_INTERFACE_VERSION Version;
    ULONG                            Type;
    size_t                           Size;
    GUID                             AdapterId;
    HRESULT (WINAPI *Attach)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *Detach)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *ClearContext)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *QueryPreferredFormat)(PWINBIO_PIPELINE, WINBIO_REGISTERED_FORMAT *, GUID *);
    HRESULT (WINAPI *QueryIndexVectorSize)(PWINBIO_PIPELINE, size_t *);
    HRESULT (WINAPI *QueryHashAlgorithms)(PWINBIO_PIPELINE, size_t *, size_t *, UCHAR **);
    HRESULT (WINAPI *SetHashAlgorithm)(PWINBIO_PIPELINE, size_t, UCHAR *);
    HRESULT (WINAPI *QuerySampleHint)(PWINBIO_PIPELINE, size_t *);
    HRESULT (WINAPI *AcceptSampleData)(PWINBIO_PIPELINE, PWINBIO_BIR, size_t, UCHAR, ULONG *);
    HRESULT (WINAPI *ExportEngineData)(PWINBIO_PIPELINE, UCHAR, PWINBIO_BIR *, size_t *);
    HRESULT (WINAPI *VerifyFeatureSet)(PWINBIO_PIPELINE, PWINBIO_IDENTITY, UCHAR, BOOLEAN *, UCHAR **, size_t *, UCHAR **, size_t *, ULONG *);
    HRESULT (WINAPI *IdentifyFeatureSet)(PWINBIO_PIPELINE, PWINBIO_IDENTITY, UCHAR *, UCHAR **, size_t *, UCHAR **, size_t *, ULONG *);
    HRESULT (WINAPI *CreateEnrollment)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *UpdateEnrollment)(PWINBIO_PIPELINE, ULONG *);
    HRESULT (WINAPI *GetEnrollmentStatus)(PWINBIO_PIPELINE, ULONG *);
    HRESULT (WINAPI *GetEnrollmentHash)(PWINBIO_PIPELINE, UCHAR **, size_t *);
    HRESULT (WINAPI *CheckForDuplicate)(PWINBIO_PIPELINE, PWINBIO_IDENTITY, UCHAR *, BOOLEAN *);
    HRESULT (WINAPI *CommitEnrollment)(PWINBIO_PIPELINE, PWINBIO_IDENTITY, UCHAR, UCHAR *, size_t);
    HRESULT (WINAPI *DiscardEnrollment)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *ControlUnit)(PWINBIO_PIPELINE, ULONG, UCHAR *, size_t, UCHAR *, size_t, size_t *, ULONG *);
    HRESULT (WINAPI *ControlUnitPrivileged)(PWINBIO_PIPELINE, ULONG, UCHAR *, size_t, UCHAR *, size_t, size_t *, ULONG *);
};

struct _WINBIO_STORAGE_INTERFACE {
    WINBIO_ADAPTER_INTERFACE_VERSION Version;
    ULONG                            Type;
    size_t                           Size;
    GUID                             AdapterId;
    HRESULT (WINAPI *Attach)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *Detach)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *ClearContext)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *CreateDatabase)(PWINBIO_PIPELINE, GUID *, ULONG, GUID *, const WCHAR *, const WCHAR *, size_t, size_t);
    HRESULT (WINAPI *EraseDatabase)(PWINBIO_PIPELINE, GUID *, const WCHAR *, const WCHAR *);
    HRESULT (WINAPI *OpenDatabase)(PWINBIO_PIPELINE, GUID *, const WCHAR *, const WCHAR *);
    HRESULT (WINAPI *CloseDatabase)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *GetDataFormat)(PWINBIO_PIPELINE, GUID *, WINBIO_VERSION *);
    HRESULT (WINAPI *GetDatabaseSize)(PWINBIO_PIPELINE, size_t *, size_t *);
    HRESULT (WINAPI *AddRecord)(PWINBIO_PIPELINE, PWINBIO_STORAGE_RECORD);
    HRESULT (WINAPI *DeleteRecord)(PWINBIO_PIPELINE, PWINBIO_IDENTITY, UCHAR);
    HRESULT (WINAPI *QueryBySubject)(PWINBIO_PIPELINE, PWINBIO_IDENTITY, UCHAR);
    HRESULT (WINAPI *QueryByContent)(PWINBIO_PIPELINE, UCHAR, ULONG *, size_t);
    HRESULT (WINAPI *GetRecordCount)(PWINBIO_PIPELINE, size_t *);
    HRESULT (WINAPI *FirstRecord)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *NextRecord)(PWINBIO_PIPELINE);
    HRESULT (WINAPI *GetCurrentRecord)(PWINBIO_PIPELINE, PWINBIO_STORAGE_RECORD);
    HRESULT (WINAPI *ControlUnit)(PWINBIO_PIPELINE, ULONG, UCHAR *, size_t, UCHAR *, size_t, size_t *, ULONG *);
    HRESULT (WINAPI *ControlUnitPrivileged)(PWINBIO_PIPELINE, ULONG, UCHAR *, size_t, UCHAR *, size_t, size_t *, ULONG *);
};

/* ---------- Pure C Helpers & FIPS 180-4 SHA-256 ---------- */

static void mzero(void *p, size_t n) { uint8_t *b = (uint8_t *)p; for (size_t i = 0; i < n; ++i) b[i] = 0; }
static void mcpy(void *d, const void *s, size_t n) { uint8_t *a = (uint8_t *)d; const uint8_t *b = (const uint8_t *)s; for (size_t i = 0; i < n; ++i) a[i] = b[i]; }
static int  scmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (int)(uint8_t)*a - (int)(uint8_t)*b; }

static void *wbf_alloc(size_t sz) {
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sz ? sz : 1u);
}
static void wbf_free(void *p) {
    if (p) HeapFree(GetProcessHeap(), 0, p);
}

static uint32_t ror32(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static void sha256_compute(const uint8_t *data, size_t len, uint8_t out[32]) {
    static const uint32_t k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    uint64_t total_bits = (uint64_t)len * 8ULL;
    size_t pos = 0;
    uint8_t blk[64];
    int pad_done = 0;

    while (!pad_done) {
        size_t rem = (pos < len) ? (len - pos) : 0u;
        if (rem >= 64u) {
            mcpy(blk, data + pos, 64u);
            pos += 64u;
        } else {
            mzero(blk, 64u);
            if (rem > 0u) mcpy(blk, data + pos, rem);
            if (pos <= len) {
                blk[rem] = 0x80u;
                pos = len + 1u;
                if (rem <= 55u) {
                    for (int i = 0; i < 8; ++i) blk[63 - i] = (uint8_t)(total_bits >> (i * 8));
                    pad_done = 1;
                }
            } else {
                for (int i = 0; i < 8; ++i) blk[63 - i] = (uint8_t)(total_bits >> (i * 8));
                pad_done = 1;
            }
        }
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = ((uint32_t)blk[i*4] << 24) | ((uint32_t)blk[i*4+1] << 16) |
                   ((uint32_t)blk[i*4+2] << 8) | (uint32_t)blk[i*4+3];
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = ror32(w[i-15], 7) ^ ror32(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = ror32(w[i-2], 17) ^ ror32(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0], b=h[1], c=h[2], d=h[3], e=h[4], f=h[5], g=h[6], hh=h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    for (int i = 0; i < 8; ++i) {
        out[i*4+0] = (uint8_t)(h[i] >> 24);
        out[i*4+1] = (uint8_t)(h[i] >> 16);
        out[i*4+2] = (uint8_t)(h[i] >> 8);
        out[i*4+3] = (uint8_t)(h[i]);
    }
}

/* ---------- Shared Goodix TEE Singleton ---------- */

static CRITICAL_SECTION g_tee_cs;
static int              g_cs_inited = 0;
static O1FP_TEE_CTX    *g_tee = NULL;
static int              g_tee_refs = 0;

static O1FP_TEE_CTX *shared_tee_acquire(void) {
    EnterCriticalSection(&g_tee_cs);
    if (!g_tee) {
        if (o1fp_tee_open(&g_tee) != 0) {
            g_tee = NULL;
        }
    }
    if (g_tee) g_tee_refs++;
    O1FP_TEE_CTX *ret = g_tee;
    LeaveCriticalSection(&g_tee_cs);
    return ret;
}

static void shared_tee_release(void) {
    EnterCriticalSection(&g_tee_cs);
    if (g_tee_refs > 0) g_tee_refs--;
    if (g_tee_refs == 0 && g_tee) {
        o1fp_tee_close(g_tee);
        g_tee = NULL;
    }
    LeaveCriticalSection(&g_tee_cs);
}

/* Vendor format GUID matching o1fp.inf Database Format GUID */
static const GUID g_VendorFormatGuid = {
    0x7B30B820u, 0xA9EAu, 0x11E5u,
    { 0xB1u, 0x78u, 0x00u, 0x02u, 0xA5u, 0xD5u, 0xC5u, 0x1Bu }
};

/* ---------- BIR Builder (ANSI-381 StandardDataBlock + O1FP_FRAME VendorDataBlock) ---------- */

static size_t align8(size_t v) { return (v + 7u) & ~((size_t)7u); }

static PWINBIO_BIR build_sample_bir(const O1FP_FRAME *frame, UCHAR purpose, UCHAR flags, size_t *out_sz) {
    size_t off_hdr = align8(sizeof(WINBIO_BIR));
    size_t off_std = align8(off_hdr + sizeof(WINBIO_BIR_HEADER));
    size_t std_sz  = sizeof(WINBIO_BDB_ANSI_381_HEADER) + sizeof(WINBIO_BDB_ANSI_381_RECORD) + O1FP_IMG_PIXELS;
    size_t off_vnd = align8(off_std + std_sz);
    size_t vnd_sz  = sizeof(O1FP_FRAME);
    size_t total   = align8(off_vnd + vnd_sz);

    uint8_t *buf = (uint8_t *)wbf_alloc(total);
    if (!buf) return NULL;

    WINBIO_BIR *bir = (WINBIO_BIR *)buf;
    bir->HeaderBlock.Offset       = (ULONG)off_hdr;
    bir->HeaderBlock.Size         = (ULONG)sizeof(WINBIO_BIR_HEADER);
    bir->StandardDataBlock.Offset = (ULONG)off_std;
    bir->StandardDataBlock.Size   = (ULONG)std_sz;
    bir->VendorDataBlock.Offset   = (ULONG)off_vnd;
    bir->VendorDataBlock.Size     = (ULONG)vnd_sz;

    WINBIO_BIR_HEADER *hdr = (WINBIO_BIR_HEADER *)(buf + off_hdr);
    hdr->ValidFields = WINBIO_BIR_FIELD_CBEFF_HEADER_VERSION |
                       WINBIO_BIR_FIELD_PATRON_HEADER_VERSION |
                       WINBIO_BIR_FIELD_BIOMETRIC_TYPE |
                       WINBIO_BIR_FIELD_BIOMETRIC_SUBTYPE |
                       WINBIO_BIR_FIELD_BIOMETRIC_PURPOSE |
                       WINBIO_BIR_FIELD_QUALITY;
    hdr->HeaderVersion             = WINBIO_CBEFF_HEADER_VERSION;
    hdr->PatronHeaderVersion       = WINBIO_PATRON_HEADER_VERSION;
    hdr->DataFlags                 = flags ? flags : WINBIO_DATA_FLAG_RAW;
    hdr->Type                      = WINBIO_TYPE_FINGERPRINT;
    hdr->Subtype                   = 0u;
    hdr->Purpose                   = purpose;
    uint32_t q = o1fp_frame_quality(frame->pixels);
    hdr->DataQuality               = (signed char)(q > 100u ? 100u : q);
    hdr->BiometricDataFormat.Owner = WINBIO_ANSI_381_FORMAT_OWNER;
    hdr->BiometricDataFormat.Type  = WINBIO_ANSI_381_FORMAT_TYPE;
    hdr->ProductId.Owner           = WINBIO_ANSI_381_FORMAT_OWNER;
    hdr->ProductId.Type            = 0x002Eu;

    WINBIO_BDB_ANSI_381_HEADER *ah = (WINBIO_BDB_ANSI_381_HEADER *)(buf + off_std);
    ah->RecordLength              = (uint64_t)std_sz;
    ah->FormatIdentifier          = 0x46495200u; /* "FIR\0" */
    ah->VersionNumber             = 0x30313000u; /* "010\0" */
    ah->ProductId                 = hdr->ProductId;
    ah->ImageAcquisitionLevel     = 30u;
    ah->HorizontalScanResolution  = 508u;
    ah->VerticalScanResolution    = 508u;
    ah->HorizontalImageResolution = 508u;
    ah->VerticalImageResolution   = 508u;
    ah->ElementCount              = 1u;
    ah->ScaleUnits                = 1u; /* pixels per inch */
    ah->PixelDepth                = 8u;
    ah->ImageCompressionAlg       = 0u; /* uncompressed */

    WINBIO_BDB_ANSI_381_RECORD *ar = (WINBIO_BDB_ANSI_381_RECORD *)(buf + off_std + sizeof(WINBIO_BDB_ANSI_381_HEADER));
    ar->BlockLength          = (ULONG)(sizeof(WINBIO_BDB_ANSI_381_RECORD) + O1FP_IMG_PIXELS);
    ar->HorizontalLineLength = (USHORT)O1FP_IMG_W;
    ar->VerticalLineLength   = (USHORT)O1FP_IMG_H;
    ar->Position             = 0u;
    ar->CountOfViews         = 1u;
    ar->ViewNumber           = 1u;
    ar->ImageQuality         = 254u;
    ar->ImpressionType       = 0u;
    mcpy((uint8_t *)ar + sizeof(WINBIO_BDB_ANSI_381_RECORD), frame->pixels, O1FP_IMG_PIXELS);

    mcpy(buf + off_vnd, frame, sizeof(O1FP_FRAME));
    if (out_sz) *out_sz = total;
    return bir;
}

/* ============================================================================
 *  SENSOR ADAPTER (V1.0)
 * ============================================================================ */

typedef struct O1FP_SENSOR_CTX {
    O1FP_TEE_CTX *tee;
    OVERLAPPED    ov;
    HANDLE        worker;
    volatile long cancel_flag;
    UCHAR         capture_purpose;
    int           capture_rc;
    O1FP_FRAME    last_frame;
    int           has_frame;
} O1FP_SENSOR_CTX;

static DWORD WINAPI sensor_capture_worker(void *arg) {
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)arg;
    sc->has_frame = 0;
    EnterCriticalSection(&g_tee_cs);
    if (sc->tee) {
        sc->capture_rc = o1fp_tee_capture_frame(sc->tee, &sc->last_frame, &sc->cancel_flag, 0u, 1);
        if (sc->capture_rc == 0 && sc->last_frame.gf_err == 0u) {
            sc->has_frame = 1;
        }
    } else {
        sc->capture_rc = -10;
    }
    LeaveCriticalSection(&g_tee_cs);
    o1fp_log_kv("SensorWorker done rc/gfe/qual", sc->capture_rc, sc->last_frame.gf_err, sc->last_frame.quality);
    SetEvent(sc->ov.hEvent);
    return 0;
}

static HRESULT WINAPI SensorAttach(PWINBIO_PIPELINE p) {
    if (!p) return E_POINTER;
    o1fp_log("SensorAttach");
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)wbf_alloc(sizeof(O1FP_SENSOR_CTX));
    if (!sc) return E_OUTOFMEMORY;
    sc->ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!sc->ov.hEvent) { wbf_free(sc); return E_OUTOFMEMORY; }
    sc->tee = shared_tee_acquire();
    if (!sc->tee) {
        o1fp_log("SensorAttach: shared_tee_acquire failed");
        CloseHandle(sc->ov.hEvent);
        wbf_free(sc);
        return WINBIO_E_DEVICE_FAILURE;
    }
    p->SensorContext = sc;
    return S_OK;
}

static HRESULT WINAPI SensorDetach(PWINBIO_PIPELINE p) {
    if (!p) return E_POINTER;
    o1fp_log("SensorDetach");
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)p->SensorContext;
    if (sc) {
        sc->cancel_flag = 1;
        if (sc->worker) {
            WaitForSingleObject(sc->worker, 3000u);
            CloseHandle(sc->worker);
            sc->worker = NULL;
        }
        if (sc->ov.hEvent) { CloseHandle(sc->ov.hEvent); sc->ov.hEvent = NULL; }
        if (sc->tee) { shared_tee_release(); sc->tee = NULL; }
        wbf_free(sc);
        p->SensorContext = NULL;
    }
    return S_OK;
}

static HRESULT WINAPI SensorClearContext(PWINBIO_PIPELINE p) {
    if (!p || !p->SensorContext) return E_POINTER;
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)p->SensorContext;
    sc->has_frame = 0;
    mzero(&sc->last_frame, sizeof(sc->last_frame));
    return S_OK;
}

static HRESULT WINAPI SensorQueryStatus(PWINBIO_PIPELINE p, ULONG *status) {
    if (!p || !status) return E_POINTER;
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)p->SensorContext;
    *status = (sc && sc->tee) ? WINBIO_SENSOR_STATUS_READY : WINBIO_SENSOR_STATUS_FAILURE;
    return S_OK;
}

static HRESULT WINAPI SensorCancel(PWINBIO_PIPELINE p) {
    if (!p || !p->SensorContext) return E_POINTER;
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)p->SensorContext;
    o1fp_log("SensorCancel");
    sc->cancel_flag = 1;
    if (sc->worker) {
        WaitForSingleObject(sc->worker, 2000u);
        CloseHandle(sc->worker);
        sc->worker = NULL;
    }
    SetEvent(sc->ov.hEvent);
    return S_OK;
}

static HRESULT WINAPI SensorReset(PWINBIO_PIPELINE p) {
    SensorCancel(p);
    return SensorClearContext(p);
}

static HRESULT WINAPI SensorSetMode(PWINBIO_PIPELINE p, ULONG mode) {
    (void)p;
    return (mode == WINBIO_SENSOR_BASIC_MODE) ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI SensorSetIndicator(PWINBIO_PIPELINE p, ULONG st) { (void)p; (void)st; return E_NOTIMPL; }
static HRESULT WINAPI SensorGetIndicator(PWINBIO_PIPELINE p, ULONG *st) { (void)p; (void)st; return E_NOTIMPL; }

static HRESULT WINAPI SensorStartCapture(PWINBIO_PIPELINE p, UCHAR purpose, LPOVERLAPPED *ov) {
    if (!p || !p->SensorContext || !ov) return E_POINTER;
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)p->SensorContext;
    o1fp_log_kv("SensorStartCapture purpose", purpose, 0, 0);

    if (sc->worker) {
        sc->cancel_flag = 1;
        WaitForSingleObject(sc->worker, 2000u);
        CloseHandle(sc->worker);
        sc->worker = NULL;
    }
    sc->cancel_flag     = 0;
    sc->capture_purpose = purpose;
    sc->capture_rc      = 0;
    sc->has_frame       = 0;
    ResetEvent(sc->ov.hEvent);
    sc->ov.Internal     = 0;
    sc->ov.InternalHigh = 0;

    DWORD tid = 0;
    sc->worker = CreateThread(NULL, 0, sensor_capture_worker, sc, 0, &tid);
    if (!sc->worker) return E_OUTOFMEMORY;

    *ov = &sc->ov;
    return S_OK;
}

static HRESULT WINAPI SensorFinishCapture(PWINBIO_PIPELINE p, ULONG *reject_detail) {
    if (!p || !p->SensorContext || !reject_detail) return E_POINTER;
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)p->SensorContext;
    *reject_detail = 0u;

    if (sc->worker) {
        WaitForSingleObject(sc->worker, INFINITE);
        CloseHandle(sc->worker);
        sc->worker = NULL;
    }
    if (sc->capture_rc == 1) return WINBIO_E_CANCELED;
    if (sc->capture_rc < 0)  return WINBIO_E_CAPTURE_ABORTED;
    if (!sc->has_frame || o1fp_frame_quality(sc->last_frame.pixels) < 8u) {
        *reject_detail = WINBIO_FP_POOR_QUALITY;
        return WINBIO_E_BAD_CAPTURE;
    }
    return S_OK;
}

static HRESULT WINAPI SensorExportSensorData(PWINBIO_PIPELINE p, PWINBIO_BIR *sample_buf, size_t *sample_sz) {
    if (!p || !p->SensorContext || !sample_buf || !sample_sz) return E_POINTER;
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)p->SensorContext;
    if (!sc->has_frame) return WINBIO_E_BAD_CAPTURE;
    PWINBIO_BIR bir = build_sample_bir(&sc->last_frame, sc->capture_purpose, WINBIO_DATA_FLAG_RAW, sample_sz);
    if (!bir) return E_OUTOFMEMORY;
    *sample_buf = bir;
    return S_OK;
}

static HRESULT WINAPI SensorPushDataToEngine(PWINBIO_PIPELINE p, UCHAR purpose, UCHAR flags, ULONG *reject_detail) {
    if (!p || !p->SensorContext || !p->EngineInterface || !reject_detail) return E_POINTER;
    O1FP_SENSOR_CTX *sc = (O1FP_SENSOR_CTX *)p->SensorContext;
    if (!sc->has_frame) { *reject_detail = WINBIO_FP_POOR_QUALITY; return WINBIO_E_BAD_CAPTURE; }

    size_t bir_sz = 0;
    PWINBIO_BIR bir = build_sample_bir(&sc->last_frame, purpose, flags, &bir_sz);
    if (!bir) return E_OUTOFMEMORY;
    HRESULT hr = p->EngineInterface->AcceptSampleData(p, bir, bir_sz, purpose, reject_detail);
    wbf_free(bir);
    return hr;
}

static HRESULT WINAPI SensorControlUnit(PWINBIO_PIPELINE p, ULONG c, UCHAR *sb, size_t ss, UCHAR *rb, size_t rs, size_t *rds, ULONG *os) {
    (void)p; (void)c; (void)sb; (void)ss; (void)rb; (void)rs; (void)rds; (void)os;
    return WINBIO_E_INVALID_CONTROL_CODE;
}

/* ============================================================================
 *  ENGINE ADAPTER (V1.0)
 * ============================================================================ */

typedef struct O1FP_ENGINE_CTX {
    int           has_feature;
    uint8_t       feature_img[O1FP_NPX];
    int           enrolling;
    O1FP_TEMPLATE enroll_tpl;
} O1FP_ENGINE_CTX;

static HRESULT WINAPI EngineAttach(PWINBIO_PIPELINE p) {
    if (!p) return E_POINTER;
    o1fp_log("EngineAttach");
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)wbf_alloc(sizeof(O1FP_ENGINE_CTX));
    if (!ec) return E_OUTOFMEMORY;
    p->EngineContext = ec;
    return S_OK;
}

static HRESULT WINAPI EngineDetach(PWINBIO_PIPELINE p) {
    if (!p) return E_POINTER;
    o1fp_log("EngineDetach");
    if (p->EngineContext) { wbf_free(p->EngineContext); p->EngineContext = NULL; }
    return S_OK;
}

static HRESULT WINAPI EngineClearContext(PWINBIO_PIPELINE p) {
    if (!p || !p->EngineContext) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    ec->has_feature = 0;
    ec->enrolling   = 0;
    mzero(ec->feature_img, sizeof(ec->feature_img));
    mzero(&ec->enroll_tpl, sizeof(ec->enroll_tpl));
    return S_OK;
}

static HRESULT WINAPI EngineQueryPreferredFormat(PWINBIO_PIPELINE p, WINBIO_REGISTERED_FORMAT *std_fmt, GUID *vnd_fmt) {
    (void)p;
    if (!std_fmt || !vnd_fmt) return E_POINTER;
    std_fmt->Owner = WINBIO_ANSI_381_FORMAT_OWNER;
    std_fmt->Type  = WINBIO_ANSI_381_FORMAT_TYPE;
    *vnd_fmt       = g_VendorFormatGuid;
    return S_OK;
}

static HRESULT WINAPI EngineQueryIndexVectorSize(PWINBIO_PIPELINE p, size_t *cnt) {
    (void)p;
    if (!cnt) return E_POINTER;
    *cnt = 0u;
    return S_OK;
}

static const char g_sha256_oid[] = "2.16.840.1.101.3.4.2.1";

static HRESULT WINAPI EngineQueryHashAlgorithms(PWINBIO_PIPELINE p, size_t *cnt, size_t *buf_sz, UCHAR **buf) {
    (void)p;
    if (!cnt || !buf_sz || !buf) return E_POINTER;
    size_t sz = sizeof(g_sha256_oid) + 1u; /* double-NUL terminated */
    UCHAR *out = (UCHAR *)wbf_alloc(sz);
    if (!out) return E_OUTOFMEMORY;
    mcpy(out, g_sha256_oid, sizeof(g_sha256_oid));
    out[sz - 1u] = 0;
    *cnt    = 1u;
    *buf_sz = sz;
    *buf    = out;
    return S_OK;
}

static HRESULT WINAPI EngineSetHashAlgorithm(PWINBIO_PIPELINE p, size_t sz, UCHAR *oid) {
    (void)p; (void)sz;
    if (!oid) return E_POINTER;
    return (scmp((const char *)oid, g_sha256_oid) == 0) ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI EngineQuerySampleHint(PWINBIO_PIPELINE p, size_t *hint) {
    (void)p;
    if (!hint) return E_POINTER;
    *hint = (size_t)O1FP_MAX_VIEWS;
    return S_OK;
}

static HRESULT WINAPI EngineAcceptSampleData(PWINBIO_PIPELINE p, PWINBIO_BIR bir, size_t bir_sz,
                                             UCHAR purpose, ULONG *reject_detail)
{
    (void)purpose;
    if (!p || !p->EngineContext || !bir || !reject_detail) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    *reject_detail = 0u;
    ec->has_feature = 0;

    if (bir_sz < sizeof(WINBIO_BIR)) return E_INVALIDARG;
    const uint8_t *base = (const uint8_t *)bir;
    const uint8_t *img = NULL;

    if (bir->VendorDataBlock.Size >= sizeof(O1FP_FRAME) &&
        (size_t)bir->VendorDataBlock.Offset + sizeof(O1FP_FRAME) <= bir_sz) {
        const O1FP_FRAME *fr = (const O1FP_FRAME *)(base + bir->VendorDataBlock.Offset);
        img = fr->pixels;
    } else if (bir->StandardDataBlock.Size >= sizeof(WINBIO_BDB_ANSI_381_HEADER) + sizeof(WINBIO_BDB_ANSI_381_RECORD) + O1FP_NPX &&
               (size_t)bir->StandardDataBlock.Offset + bir->StandardDataBlock.Size <= bir_sz) {
        img = base + bir->StandardDataBlock.Offset + sizeof(WINBIO_BDB_ANSI_381_HEADER) + sizeof(WINBIO_BDB_ANSI_381_RECORD);
    }
    if (!img) return WINBIO_E_UNSUPPORTED_DATA_FORMAT;

    uint32_t q = o1fp_frame_quality(img);
    o1fp_log_kv("EngineAcceptSampleData qual", q, 0, 0);
    if (q < 8u) {
        *reject_detail = WINBIO_FP_POOR_QUALITY;
        return WINBIO_E_BAD_CAPTURE;
    }
    mcpy(ec->feature_img, img, O1FP_NPX);
    ec->has_feature = 1;
    return S_OK;
}

static HRESULT WINAPI EngineExportEngineData(PWINBIO_PIPELINE p, UCHAR flags, PWINBIO_BIR *out_bir, size_t *out_sz) {
    (void)p; (void)flags; (void)out_bir; (void)out_sz;
    return E_NOTIMPL;
}

static HRESULT engine_match_storage(PWINBIO_PIPELINE p, PWINBIO_IDENTITY query_id, UCHAR query_sub,
                                    PWINBIO_IDENTITY out_id, UCHAR *out_sub,
                                    UCHAR **out_payload, size_t *out_payload_sz,
                                    UCHAR **out_hash, size_t *out_hash_sz, int *out_score)
{
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    if (!p->StorageInterface || !ec->has_feature) return WINBIO_E_BAD_CAPTURE;

    HRESULT hr = p->StorageInterface->QueryBySubject(p, query_id, query_sub);
    if (hr == WINBIO_E_DATABASE_NO_RESULTS || hr == WINBIO_E_DATABASE_NO_MORE_RECORDS) {
        o1fp_log("engine_match_storage: empty DB -> WINBIO_E_UNKNOWN_ID");
        return WINBIO_E_UNKNOWN_ID;
    }
    if (hr < 0) return hr;
    hr = p->StorageInterface->FirstRecord(p);
    if (hr == WINBIO_E_DATABASE_NO_MORE_RECORDS || hr == WINBIO_E_DATABASE_NO_RESULTS || hr < 0)
        return WINBIO_E_UNKNOWN_ID;

    int best_score = 0;
    WINBIO_IDENTITY best_id;
    mzero(&best_id, sizeof(best_id));
    UCHAR best_sub = 0;
    uint8_t best_hash[32];
    mzero(best_hash, sizeof(best_hash));
    UCHAR *best_pay = NULL;
    size_t best_pay_sz = 0;

    while (hr == S_OK) {
        WINBIO_STORAGE_RECORD rec;
        mzero(&rec, sizeof(rec));
        if (p->StorageInterface->GetCurrentRecord(p, &rec) == S_OK) {
            if (rec.TemplateBlob && rec.TemplateBlobSize >= sizeof(O1FP_TEMPLATE)) {
                const O1FP_TEMPLATE *tpl = (const O1FP_TEMPLATE *)rec.TemplateBlob;
                int sc = o1fp_match_template(ec->feature_img, tpl);
                o1fp_log_kv("  match rec sub/score/cnt", rec.SubFactor, sc, tpl->count);
                if (sc > best_score) {
                    best_score = sc;
                    if (rec.Identity) best_id = *rec.Identity;
                    best_sub = rec.SubFactor;
                    sha256_compute(rec.TemplateBlob, rec.TemplateBlobSize, best_hash);
                    if (best_pay) { wbf_free(best_pay); best_pay = NULL; best_pay_sz = 0; }
                    if (rec.PayloadBlob && rec.PayloadBlobSize > 0u) {
                        best_pay = (UCHAR *)wbf_alloc(rec.PayloadBlobSize);
                        if (best_pay) { mcpy(best_pay, rec.PayloadBlob, rec.PayloadBlobSize); best_pay_sz = rec.PayloadBlobSize; }
                    }
                }
            }
        }
        hr = p->StorageInterface->NextRecord(p);
    }

    if (out_score) *out_score = best_score;
    o1fp_log_kv("engine_match_storage best/thresh", best_score, O1FP_MATCH_THRESHOLD, best_sub);
    if (best_score < O1FP_MATCH_THRESHOLD) {
        if (best_pay) wbf_free(best_pay);
        return WINBIO_E_UNKNOWN_ID;
    }

    if (out_id)  *out_id  = best_id;
    if (out_sub) *out_sub = best_sub;
    if (out_payload && out_payload_sz) {
        *out_payload    = best_pay;
        *out_payload_sz = best_pay_sz;
    } else if (best_pay) {
        wbf_free(best_pay);
    }
    if (out_hash && out_hash_sz) {
        UCHAR *hb = (UCHAR *)wbf_alloc(32u);
        if (!hb) return E_OUTOFMEMORY;
        mcpy(hb, best_hash, 32u);
        *out_hash    = hb;
        *out_hash_sz = 32u;
    }
    return S_OK;
}

static HRESULT WINAPI EngineVerifyFeatureSet(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, UCHAR sub,
                                             BOOLEAN *match, UCHAR **pay, size_t *pay_sz,
                                             UCHAR **hash, size_t *hash_sz, ULONG *reject_detail)
{
    if (!p || !p->EngineContext || !id || !match || !reject_detail) return E_POINTER;
    *match = FALSE;
    *reject_detail = 0u;
    if (pay) *pay = NULL;
    if (pay_sz) *pay_sz = 0u;
    if (hash) *hash = NULL;
    if (hash_sz) *hash_sz = 0u;

    int score = 0;
    HRESULT hr = engine_match_storage(p, id, sub, NULL, NULL, pay, pay_sz, hash, hash_sz, &score);
    if (hr == S_OK) { *match = TRUE; return S_OK; }
    if (hr == WINBIO_E_UNKNOWN_ID) return S_OK; /* *match stays FALSE */
    return hr;
}

static HRESULT WINAPI EngineIdentifyFeatureSet(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, UCHAR *sub,
                                               UCHAR **pay, size_t *pay_sz,
                                               UCHAR **hash, size_t *hash_sz, ULONG *reject_detail)
{
    if (!p || !p->EngineContext || !id || !sub || !reject_detail) return E_POINTER;
    *reject_detail = 0u;
    if (pay) *pay = NULL;
    if (pay_sz) *pay_sz = 0u;
    if (hash) *hash = NULL;
    if (hash_sz) *hash_sz = 0u;

    WINBIO_IDENTITY wild;
    mzero(&wild, sizeof(wild));
    wild.Type = WINBIO_ID_TYPE_WILDCARD;
    wild.Value.Wildcard = WINBIO_IDENTITY_WILDCARD;

    int score = 0;
    return engine_match_storage(p, &wild, WINBIO_SUBTYPE_ANY, id, sub, pay, pay_sz, hash, hash_sz, &score);
}

static HRESULT WINAPI EngineCreateEnrollment(PWINBIO_PIPELINE p) {
    if (!p || !p->EngineContext) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    o1fp_log("EngineCreateEnrollment");
    o1fp_template_init(&ec->enroll_tpl);
    ec->enrolling = 1;
    return S_OK;
}

static HRESULT WINAPI EngineUpdateEnrollment(PWINBIO_PIPELINE p, ULONG *reject_detail) {
    if (!p || !p->EngineContext || !reject_detail) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    *reject_detail = 0u;
    if (!ec->enrolling) return WINBIO_E_INVALID_DEVICE_STATE;
    if (!ec->has_feature) { *reject_detail = WINBIO_FP_POOR_QUALITY; return WINBIO_E_BAD_CAPTURE; }

    int rc = o1fp_template_add(&ec->enroll_tpl, ec->feature_img);
    o1fp_log_kv("EngineUpdateEnrollment count/max/rc", ec->enroll_tpl.count, O1FP_MAX_VIEWS, rc);
    if (rc != 0) { *reject_detail = WINBIO_FP_MERGE_FAILURE; return WINBIO_E_BAD_CAPTURE; }

    return (ec->enroll_tpl.count < O1FP_MAX_VIEWS) ? WINBIO_I_MORE_DATA : S_OK;
}

static HRESULT WINAPI EngineGetEnrollmentStatus(PWINBIO_PIPELINE p, ULONG *reject_detail) {
    if (!p || !p->EngineContext || !reject_detail) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    *reject_detail = 0u;
    if (!ec->enrolling) return WINBIO_E_INVALID_DEVICE_STATE;
    return (ec->enroll_tpl.count < O1FP_MAX_VIEWS) ? WINBIO_I_MORE_DATA : S_OK;
}

static HRESULT WINAPI EngineGetEnrollmentHash(PWINBIO_PIPELINE p, UCHAR **hash, size_t *hash_sz) {
    if (!p || !p->EngineContext || !hash || !hash_sz) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    if (!ec->enrolling || ec->enroll_tpl.count == 0u) return WINBIO_E_INVALID_DEVICE_STATE;
    UCHAR *hb = (UCHAR *)wbf_alloc(32u);
    if (!hb) return E_OUTOFMEMORY;
    sha256_compute((const uint8_t *)&ec->enroll_tpl, sizeof(ec->enroll_tpl), hb);
    *hash    = hb;
    *hash_sz = 32u;
    return S_OK;
}

static HRESULT WINAPI EngineCheckForDuplicate(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, UCHAR *sub, BOOLEAN *dup) {
    if (!p || !p->EngineContext || !id || !sub || !dup) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    *dup = FALSE;
    mzero(id, sizeof(*id));
    *sub = 0u;

    if (!p->StorageInterface || !ec->enrolling || ec->enroll_tpl.count == 0u) return S_OK;

    WINBIO_IDENTITY wild;
    mzero(&wild, sizeof(wild));
    wild.Type = WINBIO_ID_TYPE_WILDCARD;
    wild.Value.Wildcard = WINBIO_IDENTITY_WILDCARD;

    HRESULT hr = p->StorageInterface->QueryBySubject(p, &wild, WINBIO_SUBTYPE_ANY);
    if (hr < 0) return S_OK;
    hr = p->StorageInterface->FirstRecord(p);
    while (hr == S_OK) {
        WINBIO_STORAGE_RECORD rec;
        mzero(&rec, sizeof(rec));
        if (p->StorageInterface->GetCurrentRecord(p, &rec) == S_OK &&
            rec.TemplateBlob && rec.TemplateBlobSize >= sizeof(O1FP_TEMPLATE)) {
            const O1FP_TEMPLATE *existing = (const O1FP_TEMPLATE *)rec.TemplateBlob;
            /* Check first & middle view of new enrollment against existing template */
            int s0 = o1fp_match_template(ec->enroll_tpl.views[0], existing);
            int s1 = (ec->enroll_tpl.count > 1u)
                     ? o1fp_match_template(ec->enroll_tpl.views[ec->enroll_tpl.count / 2u], existing) : 0;
            if (s0 >= O1FP_MATCH_THRESHOLD + 80 && s1 >= O1FP_MATCH_THRESHOLD + 80) {
                if (rec.Identity) *id = *rec.Identity;
                *sub = rec.SubFactor;
                *dup = TRUE;
                break;
            }
        }
        hr = p->StorageInterface->NextRecord(p);
    }
    return S_OK;
}

static HRESULT WINAPI EngineCommitEnrollment(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, UCHAR sub,
                                             UCHAR *payload, size_t payload_sz)
{
    if (!p || !p->EngineContext || !p->StorageInterface || !id) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    if (!ec->enrolling || ec->enroll_tpl.count == 0u) return WINBIO_E_INVALID_DEVICE_STATE;

    WINBIO_STORAGE_RECORD rec;
    mzero(&rec, sizeof(rec));
    rec.Identity         = id;
    rec.SubFactor        = sub;
    rec.IndexVector      = NULL;
    rec.IndexElementCount = 0u;
    rec.TemplateBlob     = (UCHAR *)&ec->enroll_tpl;
    rec.TemplateBlobSize = sizeof(ec->enroll_tpl);
    rec.PayloadBlob      = payload;
    rec.PayloadBlobSize  = payload_sz;

    HRESULT hr = p->StorageInterface->AddRecord(p, &rec);
    o1fp_log_kv("EngineCommitEnrollment sub/hr/cnt", sub, hr, ec->enroll_tpl.count);
    ec->enrolling = 0;
    return hr;
}

static HRESULT WINAPI EngineDiscardEnrollment(PWINBIO_PIPELINE p) {
    if (!p || !p->EngineContext) return E_POINTER;
    O1FP_ENGINE_CTX *ec = (O1FP_ENGINE_CTX *)p->EngineContext;
    o1fp_log("EngineDiscardEnrollment");
    ec->enrolling = 0;
    mzero(&ec->enroll_tpl, sizeof(ec->enroll_tpl));
    return S_OK;
}

static HRESULT WINAPI EngineControlUnit(PWINBIO_PIPELINE p, ULONG c, UCHAR *sb, size_t ss, UCHAR *rb, size_t rs, size_t *rds, ULONG *os) {
    (void)p; (void)c; (void)sb; (void)ss; (void)rb; (void)rs; (void)rds; (void)os;
    return WINBIO_E_INVALID_CONTROL_CODE;
}

/* ---------- Interface Tables & DLL Exports ---------- */

static WINBIO_SENSOR_INTERFACE g_SensorInterface = {
    { 1u, 0u },
    WINBIO_ADAPTER_TYPE_SENSOR,
    sizeof(WINBIO_SENSOR_INTERFACE),
    { 0x7B30B821u, 0xA9EAu, 0x11E5u, { 0xB1u, 0x78u, 0x00u, 0x02u, 0xA5u, 0xD5u, 0xC5u, 0x1Bu } },
    SensorAttach,
    SensorDetach,
    SensorClearContext,
    SensorQueryStatus,
    SensorReset,
    SensorSetMode,
    SensorSetIndicator,
    SensorGetIndicator,
    SensorStartCapture,
    SensorFinishCapture,
    SensorExportSensorData,
    SensorCancel,
    SensorPushDataToEngine,
    SensorControlUnit,
    SensorControlUnit
};

static WINBIO_ENGINE_INTERFACE g_EngineInterface = {
    { 1u, 0u },
    WINBIO_ADAPTER_TYPE_ENGINE,
    sizeof(WINBIO_ENGINE_INTERFACE),
    { 0x7B30B822u, 0xA9EAu, 0x11E5u, { 0xB1u, 0x78u, 0x00u, 0x02u, 0xA5u, 0xD5u, 0xC5u, 0x1Bu } },
    EngineAttach,
    EngineDetach,
    EngineClearContext,
    EngineQueryPreferredFormat,
    EngineQueryIndexVectorSize,
    EngineQueryHashAlgorithms,
    EngineSetHashAlgorithm,
    EngineQuerySampleHint,
    EngineAcceptSampleData,
    EngineExportEngineData,
    EngineVerifyFeatureSet,
    EngineIdentifyFeatureSet,
    EngineCreateEnrollment,
    EngineUpdateEnrollment,
    EngineGetEnrollmentStatus,
    EngineGetEnrollmentHash,
    EngineCheckForDuplicate,
    EngineCommitEnrollment,
    EngineDiscardEnrollment,
    EngineControlUnit,
    EngineControlUnit
};

__declspec(dllexport) HRESULT WINAPI WbioQuerySensorInterface(PWINBIO_SENSOR_INTERFACE *out) {
    if (!out) return E_POINTER;
    *out = &g_SensorInterface;
    return S_OK;
}

__declspec(dllexport) HRESULT WINAPI WbioQueryEngineInterface(PWINBIO_ENGINE_INTERFACE *out) {
    if (!out) return E_POINTER;
    *out = &g_EngineInterface;
    return S_OK;
}

BOOL WINAPI DllMainCRTStartup(HMODULE hMod, DWORD reason, void *reserved) {
    (void)hMod; (void)reserved;
    if (reason == 1u) { /* DLL_PROCESS_ATTACH */
        if (!g_cs_inited) {
            InitializeCriticalSection(&g_tee_cs);
            g_cs_inited = 1;
        }
    } else if (reason == 0u) { /* DLL_PROCESS_DETACH */
        if (g_cs_inited) {
            DeleteCriticalSection(&g_tee_cs);
            g_cs_inited = 0;
        }
    }
    return TRUE;
}
