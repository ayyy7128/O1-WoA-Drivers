#include <stdint.h>

_Static_assert(sizeof(L"A") == 4, "Expected 16-bit wchar_t for Windows target");

typedef long NTSTATUS;
typedef unsigned long ULONG;
typedef unsigned long long ULONGLONG;
typedef void* PVOID;

typedef struct _UNICODE_STRING {
    unsigned short Length;
    unsigned short MaximumLength;
    unsigned short* Buffer;
} UNICODE_STRING, *PUNICODE_STRING;

typedef struct _RTL_PROCESS_MODULE_INFORMATION {
    PVOID Section;
    PVOID MappedBase;
    PVOID ImageBase;
    ULONG ImageSize;
    ULONG Flags;
    unsigned short LoadOrderIndex;
    unsigned short InitOrderIndex;
    unsigned short LoadCount;
    unsigned short OffsetToFileName;
    unsigned char FullPathName[256];
} RTL_PROCESS_MODULE_INFORMATION;

typedef struct _RTL_PROCESS_MODULES {
    ULONG NumberOfModules;
    RTL_PROCESS_MODULE_INFORMATION Modules[1];
} RTL_PROCESS_MODULES;

typedef struct _SYSTEM_PROCESS_INFO_HEAD {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    long long WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    long long CreateTime;
    long long UserTime;
    long long KernelTime;
    UNICODE_STRING ImageName;
    long BasePriority;
    PVOID UniqueProcessId;
} SYSTEM_PROCESS_INFO_HEAD;

typedef struct _SYSTEM_THREAD_INFO_ITEM {
    long long KernelTime;
    long long UserTime;
    long long CreateTime;
    ULONG WaitTime;
    ULONG Pad0;
    PVOID StartAddress;
    PVOID UniqueProcess;
    PVOID UniqueThread;
    long Priority;
    long BasePriority;
    ULONG ContextSwitches;
    ULONG ThreadState;
    ULONG WaitReason;
    ULONG Pad1;
} SYSTEM_THREAD_INFO_ITEM;

typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length;
    ULONG Pad0;
    PVOID RootDirectory;
    UNICODE_STRING* ObjectName;
    ULONG Attributes;
    ULONG Pad1;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
} OBJECT_ATTRIBUTES;

typedef struct _KEY_VALUE_PARTIAL_INFORMATION {
    ULONG TitleIndex;
    ULONG Type;
    ULONG DataLength;
    unsigned char Data[1];
} KEY_VALUE_PARTIAL_INFORMATION;

typedef struct _IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        PVOID Pointer;
    };
    ULONGLONG Information;
} IO_STATUS_BLOCK;

typedef struct _DIAG_GET_DISK_ATTRIBUTES {
    ULONG Version;
    ULONG Reserved1;
    ULONGLONG Attributes;
} DIAG_GET_DISK_ATTRIBUTES;

__declspec(dllimport) PVOID MmMapIoSpace(ULONGLONG PhysicalAddress, ULONGLONG NumberOfBytes, int CacheType);
__declspec(dllimport) void KeInitializeTimer(PVOID Timer);
__declspec(dllimport) void KeInitializeDpc(PVOID Dpc, PVOID DeferredRoutine, PVOID DeferredContext);
__declspec(dllimport) unsigned char KeSetTimerEx(PVOID Timer, long long DueTime, long Period, PVOID Dpc);
__declspec(dllimport) PVOID ExAllocatePool2(ULONGLONG Flags, ULONGLONG NumberOfBytes, ULONG Tag);
__declspec(dllimport) void ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) void KeStackAttachProcess(PVOID Process, PVOID ApcState);
__declspec(dllimport) void KeUnstackDetachProcess(PVOID ApcState);
__declspec(dllimport) NTSTATUS ZwQuerySystemInformation(ULONG SystemInformationClass, PVOID SystemInformation, ULONG SystemInformationLength, ULONG* ReturnLength);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(PVOID* ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, PVOID ProcessHandle, PVOID ClientId, PVOID StartRoutine, PVOID StartContext);
__declspec(dllimport) NTSTATUS ZwClose(PVOID Handle);
__declspec(dllimport) NTSTATUS ZwCreateKey(PVOID* KeyHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES* ObjectAttributes, ULONG TitleIndex, UNICODE_STRING* Class, ULONG CreateOptions, ULONG* Disposition);
__declspec(dllimport) NTSTATUS ZwSetValueKey(PVOID KeyHandle, UNICODE_STRING* ValueName, ULONG TitleIndex, ULONG Type, PVOID Data, ULONG DataSize);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char WaitMode, unsigned char Alertable, long long* Interval);
__declspec(dllimport) PVOID PsGetCurrentThread(void);
__declspec(dllimport) long KeSetPriorityThread(PVOID Thread, long Priority);
__declspec(dllimport) NTSTATUS PsLookupThreadByThreadId(PVOID ThreadId, PVOID* Thread);
__declspec(dllimport) void ObDereferenceObject(PVOID Object);
__declspec(dllimport) unsigned char MmIsAddressValid(PVOID VirtualAddress);
__declspec(dllimport) void MmUnmapIoSpace(PVOID BaseAddress, ULONGLONG NumberOfBytes);
__declspec(dllimport) NTSTATUS IoGetDeviceObjectPointer(UNICODE_STRING* ObjectName, ULONG DesiredAccess, PVOID* FileObject, PVOID* DeviceObject);
__declspec(dllimport) PVOID IoGetDeviceAttachmentBaseRef(PVOID DeviceObject);
__declspec(dllimport) PVOID IoBuildDeviceIoControlRequest(ULONG IoControlCode, PVOID DeviceObject, PVOID InputBuffer, ULONG InputBufferLength, PVOID OutputBuffer, ULONG OutputBufferLength, unsigned char InternalDeviceIoControl, PVOID Event, IO_STATUS_BLOCK* IoStatusBlock);
__declspec(dllimport) NTSTATUS IofCallDriver(PVOID DeviceObject, PVOID Irp);
__declspec(dllimport) void KeInitializeEvent(PVOID Event, int Type, unsigned char State);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, int WaitReason, char WaitMode, unsigned char Alertable, long long* Timeout);
__declspec(dllimport) ULONG* IoGetConfigurationInformation(void);
__declspec(dllimport) NTSTATUS ZwOpenKey(PVOID* KeyHandle, ULONG DesiredAccess, PVOID ObjectAttributes);
__declspec(dllimport) NTSTATUS ZwQueryValueKey(PVOID KeyHandle, UNICODE_STRING* ValueName, ULONG KeyValueInformationClass, PVOID KeyValueInformation, ULONG Length, ULONG* ResultLength);
__declspec(dllimport) NTSTATUS ZwOpenSymbolicLinkObject(PVOID* LinkHandle, ULONG DesiredAccess, PVOID ObjectAttributes);
__declspec(dllimport) NTSTATUS ZwQuerySymbolicLinkObject(PVOID LinkHandle, UNICODE_STRING* LinkTarget, ULONG* ReturnedLength);

static volatile unsigned char* g_dpu = 0;
static volatile unsigned int* g_fb = 0;
static volatile unsigned char* g_wdt = 0;
static volatile unsigned char* g_ufs_mmio = 0;
static ULONGLONG g_fb_phys = 0x29BFF000ULL;
static ULONG g_width = 3200;
static ULONG g_height = 2136;
static ULONG g_pitch = 3200;
static __attribute__((aligned(16))) unsigned char g_timer[128];
static __attribute__((aligned(16))) unsigned char g_dpc[128];
static volatile ULONG g_ticks = 0;
static PVOID g_buf = 0;
static PVOID g_mod_buf = 0;

static volatile ULONG g_diag_thread_started = 0;
static volatile ULONG g_diag_done = 0;
static volatile ULONG g_diag_round = 0;
static volatile ULONG g_diag_enum_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_svc_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_cfg_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_hs_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_start_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_group_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_sf_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_cfg_flags = 0xFFFFFFFFU;
static volatile ULONG g_diag_hs_val = 0xFFFFFFFFU;
static volatile ULONG g_diag_start_val = 0xFFFFFFFFU;
static volatile ULONG g_diag_sf_val = 0xFFFFFFFFU;
static volatile ULONG g_diag_ff_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_ff_val = 0xFFFFFFFFU;
static volatile ULONG g_diag_disk0_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_rp0_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_dr0_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_p87_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_p88_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_hv1_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_hv2_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_arc0_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_arc88_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_ufse_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_ufse_cnt = 0;
static volatile ULONG g_diag_dske_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_dske_cnt = 0;
static volatile ULONG g_diag_pmge_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_pmge_cnt = 0;
static volatile ULONG g_diag_vmge_st = 0xFFFFFFFFU;
static volatile ULONG g_diag_vmge_cnt = 0;
static volatile ULONG g_diag_io_disk_cnt = 0xFFFFFFFFU;
static volatile ULONG g_ufs_hcs = 0xFFFFFFFFU;
static volatile ULONG g_ufs_hce = 0xFFFFFFFFU;
static volatile ULONG g_ufs_is = 0xFFFFFFFFU;
static volatile ULONG g_ufs_ie = 0xFFFFFFFFU;
static volatile ULONG g_ufs_dbr = 0xFFFFFFFFU;
static volatile ULONG g_ufs_rsr = 0xFFFFFFFFU;
static volatile ULONG g_ufs_tmrsr = 0xFFFFFFFFU;
static volatile ULONG g_ufs_uba = 0xFFFFFFFFU;
static volatile ULONG g_ufs_ubau = 0xFFFFFFFFU;
static volatile ULONG g_ufs_tmba = 0xFFFFFFFFU;
static volatile ULONG g_ufs_tmbau = 0xFFFFFFFFU;
static volatile ULONG g_ufs_uecpa = 0xFFFFFFFFU;
static volatile ULONG g_ufs_uecdl = 0xFFFFFFFFU;
static volatile ULONG g_ufs_uecdme = 0xFFFFFFFFU;
static volatile ULONG g_init_hcs = 0xFFFFFFFFU;
static volatile ULONG g_init_hce = 0xFFFFFFFFU;
static volatile ULONG g_init_uba = 0xFFFFFFFFU;
static volatile ULONG g_init_ubau = 0xFFFFFFFFU;
static volatile ULONG g_init_hss1_rst = 0xFFFFFFFFU;
static volatile ULONG g_init_ufss_rst = 0xFFFFFFFFU;
#define O1_UFS_REG_IS       0x20U
#define O1_UFS_REG_HCS      0x30U
#define O1_UFS_REG_HCE      0x34U
#define O1_UFS_REG_UTRLRSR  0x60U
#define O1_UFS_REG_UTMRLRSR 0x80U
#define O1_UFS_REG_UICCMD   0x90U
#define O1_UFS_REG_ARG1     0x94U
#define O1_UFS_REG_ARG2     0x98U
#define O1_UFS_REG_ARG3     0x9CU
#define O1_UFS_ATTR_PWRMODE 0x1571U
#define O1_UFS_ATTR_TXGEAR  0x1568U
#define O1_UFS_ATTR_RXGEAR  0x1583U
#define O1_UFS_ATTR_TXLANES 0x1560U
#define O1_UFS_ATTR_RXLANES 0x1580U
#define O1_UFS_ATTR_TXTERM  0x1569U
#define O1_UFS_ATTR_RXTERM  0x1584U
#define O1_UFS_ATTR_HSSER   0x156AU
#define O1_UFS_ATTR_TXADAPT 0x15D4U
#define O1_UFS_ATTR_MAXRXHS 0x1587U
static volatile ULONG g_ufs_spd_st = 0;
static volatile ULONG g_ufs_spd_step = 0;
static volatile ULONG g_ufs_spd_hcs_pre = 0xFFFFFFFFU;
static volatile ULONG g_ufs_spd_hcs_post = 0xFFFFFFFFU;
static volatile ULONG g_ufs_pre_pwr = 0xFFFFFFFFU;
static volatile ULONG g_ufs_pre_tx = 0xFFFFFFFFU;
static volatile ULONG g_ufs_pre_rx = 0xFFFFFFFFU;
static volatile ULONG g_ufs_pre_txl = 0xFFFFFFFFU;
static volatile ULONG g_ufs_pre_rxl = 0xFFFFFFFFU;
static volatile ULONG g_ufs_pre_maxrx = 0xFFFFFFFFU;
static volatile ULONG g_ufs_post_pwr = 0xFFFFFFFFU;
static volatile ULONG g_ufs_post_tx = 0xFFFFFFFFU;
static volatile ULONG g_ufs_post_rx = 0xFFFFFFFFU;
static volatile ULONG g_ufs_post_txl = 0xFFFFFFFFU;
static volatile ULONG g_ufs_post_rxl = 0xFFFFFFFFU;
static volatile ULONG g_ufs_i5dc4 = 0xFFFFFFFFU;
static volatile ULONG g_ufs_tel_magic = 0;
static volatile ULONG g_ufs_tel_wp_cnt = 0;
static volatile ULONG g_ufs_tel_ill_cnt = 0;
static volatile ULONG g_ufs_tel_wok_cnt = 0;
static volatile ULONGLONG g_ufs_tel_wp_lba = 0;
static volatile ULONG g_ufs_tel_wp_blk = 0;
static volatile ULONG g_ufs_tel_wp_len = 0;
static volatile ULONG g_ufs_tel_wp_info = 0;
static volatile ULONG g_ufs_tel_ill_info = 0;
static volatile ULONG g_ufs_tel_ms_cnt = 0;
static volatile ULONG g_ufs_tel_wok_lba = 0;
static volatile ULONG g_ufs_tel_wok_blk = 0;
static volatile ULONG g_ufs_tel_wok_len = 0;
static volatile ULONG g_ufs_tel_wok_info = 0;
static volatile ULONG g_ufs_tel_bound_start = 0;
static volatile ULONG g_ufs_tel_bound_end = 0;
static volatile ULONG g_ufs_br0 = 0;
static volatile ULONG g_ufs_br1 = 0;
static volatile ULONG g_ufs_br2 = 0;
static volatile ULONG g_ufs_br3 = 0;
static volatile ULONG g_ufs_cw0 = 0;
static volatile ULONG g_ufs_cw1 = 0;
static volatile ULONG g_ufs_cw2 = 0;
static volatile ULONG g_ufs_cw3 = 0;
static volatile ULONG g_ufs_cw4 = 0;
static volatile ULONG g_ufs_cw5 = 0;
static volatile ULONG g_ufs_cw6 = 0;
static volatile ULONG g_ufs_cw7 = 0;
static volatile ULONG g_diag_vsn_found = 0xFFFFFFFFU;
static volatile ULONG g_diag_vsn_10 = 0xFFFFFFFFU;
static volatile ULONG g_diag_vsn_4c = 0xFFFFFFFFU;
static volatile ULONG g_diag_vsn_178_lo = 0xFFFFFFFFU;
static volatile ULONG g_diag_vsn_178_hi = 0xFFFFFFFFU;
static volatile ULONG g_diag_p1_flg = 0xFFFFFFFFU;
static volatile ULONG g_diag_p1_chr = 0xFFFFFFFFU;
static char g_diag_p1_drv[24] = "-";
static char g_diag_vsn_low[24] = "-";
static char g_diag_svc[32] = "?";
static char g_diag_group[32] = "?";
static char g_diag_ufs_enum0[48] = "-";
static char g_diag_dsk_enum0[48] = "-";
static char g_diag_arc0_tgt[48] = "-";
static char g_diag_arc88_tgt[48] = "-";

#define RW_STK_MAX 8
static volatile ULONG g_rw_dr0_st = 0xFFFFFFFFU;
static volatile ULONG g_rw_dr0_gda = 0xFFFFFFFFU;
static volatile ULONG g_rw_dr0_attr = 0xFFFFFFFFU;
static volatile ULONG g_rw_p0_st = 0xFFFFFFFFU;
static volatile ULONG g_rw_p0_gda = 0xFFFFFFFFU;
static volatile ULONG g_rw_p0_attr = 0xFFFFFFFFU;
static volatile ULONG g_rw_p88_st = 0xFFFFFFFFU;
static volatile ULONG g_rw_p88_gda = 0xFFFFFFFFU;
static volatile ULONG g_rw_p88_attr = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv1_st = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv1_gda = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv1_attr = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv2_st = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv2_gda = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv2_attr = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv2_flags = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv2_chr = 0xFFFFFFFFU;
static volatile ULONG g_rw_p88_flags = 0xFFFFFFFFU;
static volatile ULONG g_rw_p88_chr = 0xFFFFFFFFU;
static volatile ULONG g_rw_hv2_stk_cnt = 0;
static volatile ULONG g_rw_hv2_stk_st[RW_STK_MAX];
static char g_rw_hv2_stk_name[RW_STK_MAX][24];
static volatile ULONG g_rw_p88_stk_cnt = 0;
static volatile ULONG g_rw_p88_stk_st[RW_STK_MAX];
static char g_rw_p88_stk_name[RW_STK_MAX][24];

static volatile ULONGLONG g_ntos_base = 0;
static volatile ULONGLONG g_pte_base = 0;
static volatile ULONGLONG* g_pxe_base = 0;
static volatile ULONGLONG* g_fixed_va = 0;
static volatile ULONGLONG* g_alt_va = 0;
static volatile ULONGLONG* g_alt_pte_ptr = 0;
static ULONGLONG g_slot_fixed = 0;
static ULONGLONG g_slot_alt = 0;
static ULONGLONG g_slot_ptmap = 0;
static ULONGLONG g_slot_patch = 0;
static ULONGLONG g_fixed_pa = 0;
static volatile ULONGLONG g_cur_pa = 0;
static ULONGLONG g_self_orig = 0;
static ULONGLONG g_self_attr = 0x0060000000000F03ULL;
static ULONG g_self_idx = 0;
static ULONG g_drv_idx = 0;
static ULONG g_ntos_idx = 0;
static ULONG g_idx_lo_end = 255U;
static ULONG g_idx_hi_start = 512U;
static ULONG g_hyper_idx = 512U;
static ULONG g_wsle_priv_idx = 512U;
static ULONGLONG g_sys_self_pxe = 0;
static ULONGLONG g_sys_hyper_pxe = 0;
static ULONGLONG g_sys_wsle_pxe = 0;
static volatile ULONG g_mig_proc_cnt = 0;
static volatile ULONG g_mig_page_cnt = 0;
static volatile ULONG g_mig_fail_cnt = 0;
static volatile ULONG g_patch_ready = 0;
static volatile ULONG g_patch_st = 0;
static volatile ULONG g_swap_cnt = 0;
static volatile ULONG g_hf_sync_cnt = 0;
static volatile ULONG g_hf_all_cnt = 0;
static volatile ULONG g_hf_same_cnt = 0;
static volatile ULONG g_hf_cur_missing_cnt = 0;
static volatile ULONG g_hf_pxe_missing_cnt = 0;
static volatile ULONG g_hf_proc_fix_cnt = 0;
static volatile ULONG g_hf_proc_fix_fail = 0;
static volatile ULONG g_hf_last_idx = 0;
static volatile ULONGLONG g_hf_last_cpx = 0;
static volatile ULONGLONG g_hf_last_fpx = 0;
static volatile ULONG g_dpc_sync_cnt = 0;
static volatile ULONG g_priv_save_cnt = 0;
static volatile ULONG g_priv_skip_save_cnt = 0;
static volatile ULONG g_priv_restore_cnt = 0;
static volatile ULONG g_priv_skip_restore_cnt = 0;
static volatile ULONG g_t1_pin_cnt = 0;
static volatile ULONG g_self_sync_cnt = 0;
static volatile ULONG g_glob_save_cnt = 0;
static volatile ULONG g_glob_restore_cnt = 0;
static volatile ULONGLONG g_last_ttbr0 = 0;
static volatile ULONGLONG g_last_ttbr1 = 0;
static volatile ULONGLONG g_orig_tcr = 0;
static volatile ULONGLONG g_last_tcr = 0;
static volatile ULONGLONG g_last_fault_far = 0;
static volatile ULONGLONG g_last_fault_elr = 0;
static volatile ULONG g_last_fault_esr = 0;
static volatile ULONG g_same_fault_streak = 0;
static volatile ULONG g_panic_shown = 0;
static volatile ULONG g_mod_ready = 0;
static volatile ULONG g_last_procs = 0;
static ULONGLONG g_orig_fixed_top[256] = { 1ULL };
static ULONGLONG g_global_top[256] = { 3ULL };
static ULONGLONG g_shadow_written[256] = { 2ULL };
static ULONGLONG g_dyn_orig[256];
static ULONGLONG g_dyn_owner[256];
static volatile ULONG g_dyn_valid[256];
static volatile ULONG g_dyn_active = 0;
static volatile ULONG g_dyn_set_cnt = 0;
static volatile ULONG g_dyn_restore_cnt = 0;
static volatile ULONG g_dyn_stale_restore_cnt = 0;
static volatile ULONG g_dyn_blocked_cnt = 0;
static volatile ULONG g_dyn_last_idx = 0;
static volatile ULONGLONG g_dyn_last_old = 0;
static volatile ULONGLONG g_dyn_last_new = 0;
static volatile ULONGLONG g_dyn_last_owner = 0;

static volatile ULONGLONG g_diag_new_pa = 0;
static volatile ULONGLONG g_diag_tt0_w = 0;
static volatile ULONGLONG g_diag_tt1_w = 0;
static volatile ULONGLONG g_diag_tt0_r = 0;
static volatile ULONGLONG g_diag_tt1_r = 0;
static volatile ULONGLONG g_diag_new486 = 0;
static volatile ULONGLONG g_diag_newself = 0;
static volatile ULONGLONG g_diag_pxe486 = 0;
static volatile ULONGLONG g_diag_fix486 = 0;
static volatile ULONGLONG g_diag_pxe_pa = 0;
static volatile ULONGLONG g_diag_fix_pa_seen = 0;
static volatile ULONG g_diag_new486_ok = 0;
static volatile ULONG g_diag_n6_valid = 0;
static volatile ULONG g_diag_n6_eq_pxe = 0;
static volatile ULONG g_diag_n6_eq_fix = 0;
static volatile ULONG g_diag_n6_cur_only = 0;
static volatile ULONG g_diag_n6_fix_only = 0;
static volatile ULONG g_diag_probe_cnt = 0;
static ULONGLONG g_diag_alt_saved = 0;
static volatile ULONG g_diag_alt_active = 0;

static volatile ULONGLONG* g_fixed2_va = 0;
static ULONGLONG g_fixed2_pa = 0;
static ULONGLONG g_slot_fixed2 = 0;
static volatile ULONGLONG g_kva_src_pa = 0;
static volatile ULONG g_kva_src_ok = 0;
static volatile ULONG g_kva_am = 0;
static volatile ULONG g_kva_bm = 0;
static volatile ULONG g_kva_valid = 0;
static volatile ULONG g_kva_sel = 2;
static volatile ULONGLONG g_kva_self_cur = 0;
static volatile ULONGLONG g_kva_self_a = 0;
static volatile ULONGLONG g_kva_self_b = 0;
static volatile ULONG g_kva_fault_idx = 0;
static volatile ULONG g_kva_fault_ok = 0;
static volatile ULONGLONG g_kva_fault_cur = 0;
static volatile ULONGLONG g_kva_fault_a = 0;
static volatile ULONGLONG g_kva_fault_b = 0;
static volatile ULONG g_kva_new_ok = 0;
static volatile ULONG g_kva_new_am = 0;
static volatile ULONG g_kva_new_bm = 0;

typedef struct _O1_WALK_RESULT {
    ULONG ok;
    ULONG stage;
    ULONG leaf_level;
    ULONGLONG root_desc;
    ULONGLONG l1_desc;
    ULONGLONG l2_desc;
    ULONGLONG l3_desc;
    ULONGLONG leaf_desc;
    ULONGLONG leaf_pa;
} O1_WALK_RESULT;

static volatile ULONG g_walk_calls = 0;
static volatile ULONG g_walk_cur_fail = 0;
static volatile ULONG g_walk_fix_fail = 0;
static volatile ULONG g_walk_root_diff = 0;
static volatile ULONG g_walk_table_diff = 0;
static volatile ULONG g_walk_leaf_diff = 0;
static volatile ULONG g_walk_cur_stage = 0xFF;
static volatile ULONG g_walk_fix_stage = 0xFF;
static volatile ULONG g_walk_cur_leaf = 0;
static volatile ULONG g_walk_fix_leaf = 0;
static volatile ULONGLONG g_walk_cur_root = 0;
static volatile ULONGLONG g_walk_fix_root = 0;
static volatile ULONGLONG g_walk_cur_l1 = 0;
static volatile ULONGLONG g_walk_fix_l1 = 0;
static volatile ULONGLONG g_walk_cur_l2 = 0;
static volatile ULONGLONG g_walk_fix_l2 = 0;
static volatile ULONGLONG g_walk_cur_l3 = 0;
static volatile ULONGLONG g_walk_fix_l3 = 0;
static volatile ULONGLONG g_walk_cur_leaf_desc = 0;
static volatile ULONGLONG g_walk_fix_leaf_desc = 0;
static volatile ULONGLONG g_walk_cur_pa = 0;
static volatile ULONGLONG g_walk_fix_pa = 0;

#define O1_DPC_PAGE_SYNC 0
#define O1_SWAP_GLOBAL_SYNC 0
#define O1_PRIVATE_PAGE_SYNC 0

static __attribute__((aligned(4096))) unsigned char g_slot_fixed_buf[12288] = { 1 };
static __attribute__((aligned(4096))) unsigned char g_slot_alt_buf[12288]   = { 2 };
static __attribute__((aligned(4096))) unsigned char g_slot_ptmap_buf[12288] = { 3 };
static __attribute__((aligned(4096))) unsigned char g_slot_patch_buf[12288] = { 4 };
static __attribute__((aligned(4096))) unsigned char g_slot_fixed2_buf[12288] = { 5 };

static inline ULONGLONG hw_at_s1e1r(ULONGLONG va) {
    ULONGLONG par = 1ULL;
    __asm__ volatile(
        "at s1e1r, %1\n\t"
        "isb\n\t"
        "mrs %0, par_el1"
        : "=r"(par)
        : "r"(va)
        : "memory"
    );
    return par;
}

static inline ULONGLONG pt_next_va(ULONGLONG va) {
    return g_pte_base + (((va & 0x0000FFFFFFFFFFFFULL) >> 12) << 3);
}

static inline int is_global_top_idx(ULONG idx) {
    if (idx < 256U || idx >= 512U || idx == g_self_idx) return 0;
#ifdef O1_V26_PRIV_SYNC
    if (idx == g_hyper_idx || idx == g_wsle_priv_idx) return 0;
#endif
    return 1;
}

static inline int is_pinned_top_idx(ULONG idx) {
    return idx == g_self_idx || idx == g_drv_idx || idx == g_ntos_idx;
}

static ULONG RestoreDynamicTopSlots(void) {
    ULONG restored = 0;
    if (!g_patch_ready || !g_fixed_va) return 0;
    for (ULONG i = 0; i < 256U; i++) {
        if (!g_dyn_valid[i]) continue;
        ULONG idx = 256U + i;
        ULONGLONG orig = g_dyn_orig[i];
        g_fixed_va[idx] = orig;
        g_shadow_written[i] = orig;
        g_dyn_valid[i] = 0;
        g_dyn_owner[i] = 0;
        restored++;
    }
    if (restored) {
        if (g_dyn_active >= restored) g_dyn_active -= restored;
        else g_dyn_active = 0;
        g_dyn_restore_cnt += restored;
        __asm__ volatile(
            "dsb ishst\n\t"
            "tlbi vmalle1is\n\t"
            "dsb ish\n\t"
            "isb"
            :
            :
            : "memory"
        );
    }
    return restored;
}

static void DpuFlushFrame(void);
static void RenderCrashScreen(const char* title, ULONGLONG code, ULONGLONG p1, ULONGLONG p2, ULONGLONG p3, ULONGLONG p4, ULONGLONG lr0, ULONGLONG lr1, ULONGLONG sp_base);
static void DiagSnapshotLive(void);
static void DiagCaptureFaultIndex(ULONG idx, ULONGLONG far_va);
static int O1InstallCurrentPxe(ULONG idx, ULONGLONG value);

extern void O1SwapTrampoline(void);
extern void O1FaultEntryTrampoline(void);
extern void O1BugCheckTrampoline(void);

__asm__(
    ".text\n\t"
    ".globl O1SwapTrampoline\n\t"
    ".p2align 4\n"
    "O1SwapTrampoline:\n\t"
    "stp x29, x30, [sp, #-0x10]!\n\t"
    "mov x29, sp\n\t"
    "ldr x0, [x19, #0x28]\n\t"
    "ldr w1, [x19, #0x30]\n\t"
    "bl O1DoSwapDirectoryTableBase\n\t"
    "ldp x29, x30, [sp], #0x10\n\t"
    "ldp x29, x30, [sp], #0x10\n\t"
    "ldp x19, x20, [sp], #0x10\n\t"
    "autibsp\n\t"
    "ret\n\t"
    "\n\t"
    ".globl O1FaultEntryTrampoline\n\t"
    ".p2align 4\n"
    "O1FaultEntryTrampoline:\n\t"
    "mov x19, x1\n\t"
    "mrs x22, far_el1\n\t"
    "stp x29, x30, [sp, #-0x10]!\n\t"
    "mov x29, sp\n\t"
    "mov x0, x22\n\t"
    "mov x1, x20\n\t"
    "bl O1HandleAnyFault\n\t"
    "ldp x29, x30, [sp], #0x10\n\t"
    "br x0\n\t"
    "\n\t"
    ".globl O1BugCheckTrampoline\n\t"
    ".p2align 4\n"
    "O1BugCheckTrampoline:\n\t"
    "stp x19, x20, [sp, #-0x50]!\n\t"
    "stp x21, x22, [sp, #0x10]\n\t"
    "stp x23, x24, [sp, #0x20]\n\t"
    "stp x25, x26, [sp, #0x30]\n\t"
    "str x27, [sp, #0x40]\n\t"
    "sub sp, sp, #0x50\n\t"
    "stp x0, x1, [sp, #0x00]\n\t"
    "stp x2, x3, [sp, #0x10]\n\t"
    "stp x4, x5, [sp, #0x20]\n\t"
    "stp x29, x30, [sp, #0x30]\n\t"
    "mov x0, sp\n\t"
    "bl O1HandleBugCheck\n\t"
    "mov x8, x0\n\t"
    "ldp x29, x30, [sp, #0x30]\n\t"
    "ldp x4, x5, [sp, #0x20]\n\t"
    "ldp x2, x3, [sp, #0x10]\n\t"
    "ldp x0, x1, [sp, #0x00]\n\t"
    "add sp, sp, #0x50\n\t"
    "br x8\n\t"
);

ULONGLONG O1HandleBugCheck(ULONGLONG* regs) {
    ULONGLONG daif = 0;
    ULONGLONG old_par = 0;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #0xf\n\tisb" : "=r"(daif) : : "memory");
    __asm__ volatile("mrs %0, par_el1" : "=r"(old_par));
    DiagSnapshotLive();

    ULONGLONG code = regs[0] & 0xFFFFFFFFULL;
    ULONGLONG p1   = regs[1];
    ULONGLONG p2   = regs[2];
    ULONGLONG p3   = regs[3];
    ULONGLONG p4   = regs[4];
    ULONGLONG lr0  = regs[7];
    ULONGLONG orig_sp = ((ULONGLONG)(uintptr_t)regs) + 0xA0ULL;
    ULONGLONG lr1  = 0;
    if ((hw_at_s1e1r(orig_sp + 8ULL) & 1ULL) == 0) {
        lr1 = *(volatile ULONGLONG*)(uintptr_t)(orig_sp + 8ULL);
    }

    if (!g_panic_shown) {
        g_panic_shown = 1;
        RenderCrashScreen("O1DPU V33 BUGCHECK", code, p1, p2, p3, p4, lr0, lr1, orig_sp);
    }

    for (;;) {
        if (g_dpu) {
            volatile unsigned int* scene = (volatile unsigned int*)(g_dpu + 0x300);
            scene[1] |= 1U;
            scene[2] |= 1U;
        }
        if (g_wdt) {
            *(volatile unsigned int*)(g_wdt + 0x0CU) = 0x76U;
        }
        __asm__ volatile("dmb ish\n\twfe" : : : "memory");
    }

    __asm__ volatile("msr par_el1, %0" : : "r"(old_par));
    return g_ntos_base + 0x25CAA8ULL;
}

ULONGLONG O1HandleAnyFault(ULONGLONG far_va, ULONGLONG trap_frame) {
    ULONG spsr = *(volatile ULONG*)(uintptr_t)(trap_frame + 0x90ULL);
    ULONG esr  = *(volatile ULONG*)(uintptr_t)(trap_frame + 0x94ULL);
    ULONGLONG elr = *(volatile ULONGLONG*)(uintptr_t)(trap_frame + 0x148ULL);

    if (far_va >= 0xFFFF800000000000ULL && (spsr & 0xFU) == 0U) {
        void (*el0_fn)(void) = (void (*)(void))(uintptr_t)(g_ntos_base + 0x513308ULL);
        el0_fn();
        return g_ntos_base + 0x2B77D8ULL;
    }

    if (g_patch_ready && g_fixed_va && g_pxe_base && far_va >= 0xFFFF800000000000ULL) {
        ULONGLONG daif = 0;
        ULONGLONG old_par = 0;
        int fast_resolved = 0;
        int need_normal_fault = 0;
        __asm__ volatile("mrs %0, daif\n\tmsr daifset, #0xf\n\tisb" : "=r"(daif) : : "memory");
        __asm__ volatile("mrs %0, par_el1" : "=r"(old_par));
        g_hf_all_cnt++;

        {
            ULONG idx = (ULONG)((far_va >> 39) & 0x1FFULL);
            if (idx >= 256U && idx != g_self_idx) {
                DiagCaptureFaultIndex(idx, far_va);
                ULONGLONG par_pxe = hw_at_s1e1r((ULONGLONG)(uintptr_t)g_pxe_base);
                if ((par_pxe & 1ULL) == 0) {
                    ULONG di = idx - 256U;
                    ULONGLONG cur_pxe = g_pxe_base[idx];
                    ULONGLONG fixed_pxe = g_fixed_va[idx];
                    int changed = 0;
                    g_hf_last_idx = idx;
                    g_hf_last_cpx = cur_pxe;
                    g_hf_last_fpx = fixed_pxe;

#ifdef O1_V27_CLEAN_PRIV
                    if (is_global_top_idx(idx)) {
                        if ((cur_pxe & 1ULL) == 0 && (fixed_pxe & 3ULL) == 3ULL) {
                            if (O1InstallCurrentPxe(idx, fixed_pxe)) {
                                g_hf_proc_fix_cnt++;
                                need_normal_fault = 1;
                            } else {
                                g_hf_proc_fix_fail++;
                            }
                        } else if ((cur_pxe & 3ULL) == 3ULL &&
                                   (fixed_pxe & 1ULL) == 0 &&
                                   !is_pinned_top_idx(idx)) {
                            g_fixed_va[idx] = cur_pxe;
                            g_shadow_written[di] = cur_pxe;
                            g_orig_fixed_top[di] = cur_pxe;
                            g_global_top[di] = cur_pxe;
                            g_hf_sync_cnt++;
                            changed = 1;
                        } else if ((cur_pxe & 1ULL) == 0) {
                            g_hf_cur_missing_cnt++;
                        } else if (cur_pxe == fixed_pxe) {
                            g_hf_same_cnt++;
                        }
                    } else if (!is_pinned_top_idx(idx)) {
                        ULONGLONG want_hw = ((cur_pxe & 3ULL) == 3ULL) ? cur_pxe : 0ULL;
                        if (g_cur_pa == g_fixed_pa) {
                            if (idx == g_hyper_idx) g_sys_hyper_pxe = cur_pxe;
                            else if (idx == g_wsle_priv_idx) g_sys_wsle_pxe = cur_pxe;
                            g_orig_fixed_top[di] = cur_pxe;
                            if ((cur_pxe & 3ULL) != 3ULL) need_normal_fault = 1;
                        } else if (fixed_pxe != want_hw) {
                            g_fixed_va[idx] = want_hw;
                            g_shadow_written[di] = want_hw;
                            g_hf_sync_cnt++;
                            changed = 1;
                            if (want_hw == 0ULL) {
                                g_hf_cur_missing_cnt++;
                                need_normal_fault = 1;
                            }
                        } else if (want_hw == 0ULL) {
                            g_hf_cur_missing_cnt++;
                        } else {
                            g_hf_same_cnt++;
                        }
                    } else {
                        g_dyn_blocked_cnt++;
                    }
#else
#ifdef O1_V26_LAZY_PXE
                    if (cur_pxe == 0x0000300000000000ULL && fixed_pxe == 0 &&
                        (is_global_top_idx(idx) || idx == g_hyper_idx || idx == g_wsle_priv_idx)) {
                        g_fixed_va[idx] = cur_pxe;
                        g_shadow_written[di] = cur_pxe;
                        fixed_pxe = cur_pxe;
                        changed = 1;
                        need_normal_fault = 1;
                    }
#endif

                    if ((cur_pxe & 1ULL) == 0 &&
                        (fixed_pxe & 3ULL) == 3ULL &&
                        is_global_top_idx(idx)) {
                        if (O1InstallCurrentPxe(idx, fixed_pxe)) {
                            g_hf_proc_fix_cnt++;
                            need_normal_fault = 1;
                        } else {
                            g_hf_proc_fix_fail++;
                        }
                    }

                    if (g_dyn_valid[di] && g_dyn_owner[di] != g_cur_pa) {
                        fixed_pxe = g_dyn_orig[di];
                        g_fixed_va[idx] = fixed_pxe;
                        g_shadow_written[di] = fixed_pxe;
                        g_dyn_valid[di] = 0;
                        g_dyn_owner[di] = 0;
                        if (g_dyn_active) g_dyn_active--;
                        g_dyn_stale_restore_cnt++;
                        changed = 1;
                    }

                    if ((cur_pxe & 1ULL) == 0) {
                        g_hf_cur_missing_cnt++;
                    } else if (cur_pxe == fixed_pxe) {
                        g_hf_same_cnt++;
                    } else if (is_pinned_top_idx(idx)) {
                        g_dyn_blocked_cnt++;
#ifdef O1_V26_PRIV_SYNC
                    } else if (!is_global_top_idx(idx)) {
                        g_fixed_va[idx] = cur_pxe;
                        g_shadow_written[di] = cur_pxe;
                        if (g_cur_pa == g_fixed_pa) {
                            g_orig_fixed_top[di] = cur_pxe;
                        }
                        g_hf_sync_cnt++;
                        changed = 1;
#endif
                    } else {
                        if (!g_dyn_valid[di]) {
                            g_dyn_orig[di] = fixed_pxe;
                            g_dyn_owner[di] = g_cur_pa;
                            g_dyn_valid[di] = 1;
                            g_dyn_active++;
                            g_dyn_set_cnt++;
                        }
                        g_dyn_last_idx = idx;
                        g_dyn_last_old = fixed_pxe;
                        g_dyn_last_new = cur_pxe;
                        g_dyn_last_owner = g_cur_pa;
                        g_fixed_va[idx] = cur_pxe;
                        g_shadow_written[di] = cur_pxe;
                        g_hf_sync_cnt++;
                        changed = 1;
                    }
#endif

                    if (changed) {
                        __asm__ volatile(
                            "dsb ishst\n\t"
                            "tlbi vmalle1is\n\t"
                            "ic ialluis\n\t"
                            "dsb ish\n\t"
                            "isb"
                            :
                            :
                            : "memory"
                        );
                        fast_resolved = 1;
                    }
                } else {
                    g_hf_pxe_missing_cnt++;
                }
            }
        }

        __asm__ volatile("msr par_el1, %0" : : "r"(old_par));
        __asm__ volatile("msr daif, %0\n\tisb" : : "r"(daif) : "memory");
        if (fast_resolved && !need_normal_fault) {
            g_same_fault_streak = 0;
            return g_ntos_base + 0x2B787CULL;
        }
    }

#ifndef O1_DISABLE_BUGCHECK_HOOK
    if (far_va >= 0xFFFF800000000000ULL && (spsr & 0xFU) != 0U) {
        if (far_va == g_last_fault_far && elr == g_last_fault_elr) {
            ULONG st = ++g_same_fault_streak;
            if (st >= 256U && !g_panic_shown) {
                ULONGLONG daif = 0;
                ULONGLONG old_par = 0;
                __asm__ volatile("mrs %0, daif\n\tmsr daifset, #0xf\n\tisb" : "=r"(daif) : : "memory");
                __asm__ volatile("mrs %0, par_el1" : "=r"(old_par));
                g_panic_shown = 1;
                ULONGLONG pxe_v = 0;
                ULONGLONG fix_v = 0;
                ULONG fidx = (ULONG)((far_va >> 39) & 0x1FFULL);
                if (g_pxe_base && (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_pxe_base) & 1ULL) == 0) {
                    pxe_v = g_pxe_base[fidx];
                }
                if (g_fixed_va && (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_fixed_va) & 1ULL) == 0) {
                    fix_v = g_fixed_va[fidx];
                }
                RenderCrashScreen("O1DPU V33 FAULT LOOP", esr, far_va, elr, pxe_v, fix_v, elr, *(volatile ULONGLONG*)(uintptr_t)(trap_frame + 0x140ULL), trap_frame);
                __asm__ volatile("msr par_el1, %0" : : "r"(old_par));
                __asm__ volatile("msr daif, %0\n\tisb" : : "r"(daif) : "memory");
            }
        } else {
            g_last_fault_far = far_va;
            g_last_fault_elr = elr;
            g_last_fault_esr = esr;
            g_same_fault_streak = 1U;
        }
    }
#endif

    return g_ntos_base + 0x2B77D8ULL;
}

static void DiagFlushAlt(void) {
    __asm__ volatile(
        "dsb ishst\n\t"
        "tlbi vaae1is, %0\n\t"
        "dsb ish\n\t"
        "isb"
        :
        : "r"(g_slot_alt >> 12)
        : "memory"
    );
}

static int DiagMapAltPage(ULONGLONG pa) {
    if (!g_patch_ready || !g_alt_pte_ptr || !g_alt_va || g_diag_alt_active) return 0;
    pa &= 0x0000FFFFFFFFF000ULL;
    if (pa == 0) return 0;
    g_diag_alt_saved = *g_alt_pte_ptr;
    if ((g_diag_alt_saved & 3ULL) != 3ULL) return 0;
    *g_alt_pte_ptr = g_self_attr | pa;
    g_diag_alt_active = 1;
    DiagFlushAlt();
    return 1;
}

static void DiagUnmapAltPage(void) {
    if (!g_diag_alt_active || !g_alt_pte_ptr) return;
    *g_alt_pte_ptr = g_diag_alt_saved;
    g_diag_alt_active = 0;
    DiagFlushAlt();
}

static int DiagReadPhys64(ULONGLONG pa, ULONGLONG* value) {
    if (!value || !g_patch_ready || !g_alt_va || !g_alt_pte_ptr || g_diag_alt_active) return 0;
    ULONG off = (ULONG)(pa & 0xFFFULL);
    if (off > 0xFF8U) return 0;
    if (!DiagMapAltPage(pa)) return 0;
    if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)g_alt_va) & 1ULL) != 0) {
        DiagUnmapAltPage();
        return 0;
    }
    ULONGLONG va = (ULONGLONG)(uintptr_t)g_alt_va + (ULONGLONG)off;
    *value = *(volatile ULONGLONG*)(uintptr_t)va;
    DiagUnmapAltPage();
    return 1;
}

static void DiagWalkKernelVa(ULONGLONG root_page_pa, ULONGLONG va, O1_WALK_RESULT* r) {
    if (!r) return;
    r->ok = 0;
    r->stage = 0;
    r->leaf_level = 0;
    r->root_desc = 0;
    r->l1_desc = 0;
    r->l2_desc = 0;
    r->l3_desc = 0;
    r->leaf_desc = 0;
    r->leaf_pa = 0;

    if (va < 0xFFFF800000000000ULL) {
        r->stage = 0xEEU;
        return;
    }
    ULONGLONG root_page = root_page_pa & 0x0000FFFFFFFFF000ULL;
    if (root_page == 0) {
        r->stage = 0xEFU;
        return;
    }

    ULONGLONG root_base = root_page + 0x800ULL;
    ULONG root_rel = (ULONG)((va >> 39) & 0xFFULL);
    if (!DiagReadPhys64(root_base + ((ULONGLONG)root_rel << 3), &r->root_desc)) {
        r->stage = 0xE0U;
        return;
    }
    if ((r->root_desc & 1ULL) == 0 || (r->root_desc & 3ULL) != 3ULL) return;

    ULONGLONG table = r->root_desc & 0x0000FFFFFFFFF000ULL;
    ULONG index = (ULONG)((va >> 30) & 0x1FFULL);
    if (!DiagReadPhys64(table + ((ULONGLONG)index << 3), &r->l1_desc)) {
        r->stage = 0xE1U;
        return;
    }
    if ((r->l1_desc & 1ULL) == 0 || (r->l1_desc & 3ULL) == 2ULL) {
        r->stage = 1U;
        return;
    }
    if ((r->l1_desc & 3ULL) == 1ULL) {
        r->ok = 1U;
        r->stage = 4U;
        r->leaf_level = 1U;
        r->leaf_desc = r->l1_desc;
        r->leaf_pa = r->l1_desc & 0x0000FFFFC0000000ULL;
        return;
    }
    if ((r->l1_desc & 3ULL) != 3ULL) {
        r->stage = 1U;
        return;
    }

    table = r->l1_desc & 0x0000FFFFFFFFF000ULL;
    index = (ULONG)((va >> 21) & 0x1FFULL);
    if (!DiagReadPhys64(table + ((ULONGLONG)index << 3), &r->l2_desc)) {
        r->stage = 0xE2U;
        return;
    }
    if ((r->l2_desc & 1ULL) == 0 || (r->l2_desc & 3ULL) == 2ULL) {
        r->stage = 2U;
        return;
    }
    if ((r->l2_desc & 3ULL) == 1ULL) {
        r->ok = 1U;
        r->stage = 5U;
        r->leaf_level = 2U;
        r->leaf_desc = r->l2_desc;
        r->leaf_pa = r->l2_desc & 0x0000FFFFFFE00000ULL;
        return;
    }
    if ((r->l2_desc & 3ULL) != 3ULL) {
        r->stage = 2U;
        return;
    }

    table = r->l2_desc & 0x0000FFFFFFFFF000ULL;
    index = (ULONG)((va >> 12) & 0x1FFULL);
    if (!DiagReadPhys64(table + ((ULONGLONG)index << 3), &r->l3_desc)) {
        r->stage = 0xE3U;
        return;
    }
    if ((r->l3_desc & 1ULL) == 0 || (r->l3_desc & 3ULL) != 3ULL) {
        r->stage = 3U;
        return;
    }

    r->ok = 1U;
    r->stage = 6U;
    r->leaf_level = 3U;
    r->leaf_desc = r->l3_desc;
    r->leaf_pa = r->l3_desc & 0x0000FFFFFFFFF000ULL;
}

static void DiagCaptureWalk(ULONGLONG far_va, ULONGLONG cur_root_pa) {
    O1_WALK_RESULT c;
    O1_WALK_RESULT f;
    DiagWalkKernelVa(cur_root_pa, far_va, &c);
    DiagWalkKernelVa(g_fixed_pa, far_va, &f);

    g_walk_calls++;
    if (!c.ok) g_walk_cur_fail++;
    if (!f.ok) g_walk_fix_fail++;
    if (c.root_desc != f.root_desc) g_walk_root_diff++;
    if (c.l1_desc != f.l1_desc || c.l2_desc != f.l2_desc || c.l3_desc != f.l3_desc) {
        g_walk_table_diff++;
    }
    if (c.leaf_desc != f.leaf_desc || c.leaf_pa != f.leaf_pa) g_walk_leaf_diff++;

    g_walk_cur_stage = c.stage;
    g_walk_fix_stage = f.stage;
    g_walk_cur_leaf = c.leaf_level;
    g_walk_fix_leaf = f.leaf_level;
    g_walk_cur_root = c.root_desc;
    g_walk_fix_root = f.root_desc;
    g_walk_cur_l1 = c.l1_desc;
    g_walk_fix_l1 = f.l1_desc;
    g_walk_cur_l2 = c.l2_desc;
    g_walk_fix_l2 = f.l2_desc;
    g_walk_cur_l3 = c.l3_desc;
    g_walk_fix_l3 = f.l3_desc;
    g_walk_cur_leaf_desc = c.leaf_desc;
    g_walk_fix_leaf_desc = f.leaf_desc;
    g_walk_cur_pa = c.leaf_pa;
    g_walk_fix_pa = f.leaf_pa;
}

static void DiagProbeKernelTable(ULONGLONG root_pa, int update_init, int update_new) {
    ULONG am = 0;
    ULONG bm = 0;
    ULONG valid = 0;
    ULONGLONG src_pa = root_pa & 0x0000FFFFFFFFF000ULL;
    ULONGLONG self_cur = 0;
    ULONGLONG self_a = 0;
    ULONGLONG self_b = 0;

    if (update_init) {
        g_kva_src_pa = src_pa + 0x800ULL;
        g_kva_src_ok = 0;
        g_kva_am = 0;
        g_kva_bm = 0;
        g_kva_valid = 0;
        g_kva_sel = 2;
        g_kva_self_cur = 0;
        g_kva_self_a = 0;
        g_kva_self_b = 0;
    }
    if (update_new) {
        g_kva_new_ok = 0;
        g_kva_new_am = 0;
        g_kva_new_bm = 0;
    }
    if (!g_fixed_va || !g_fixed2_va || !g_alt_va) return;
    if (!DiagMapAltPage(src_pa)) return;

    if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)g_alt_va) & 1ULL) == 0) {
        if (update_init) g_kva_src_ok = 1;
        if (update_new) g_kva_new_ok = 1;
        for (ULONG i = 0; i < 256U; i++) {
            ULONGLONG cur = g_alt_va[256U + i];
            ULONGLONG a = g_fixed_va[256U + i];
            ULONGLONG b = g_fixed2_va[i];
            if ((cur & 1ULL) == 0) continue;
            valid++;
            if (cur == a) am++;
            if (cur == b) bm++;
        }
        if (g_self_idx >= 256U && g_self_idx < 512U) {
            ULONG si = g_self_idx - 256U;
            self_cur = g_alt_va[g_self_idx];
            self_a = g_fixed_va[g_self_idx];
            self_b = g_fixed2_va[si];
        }
    }
    DiagUnmapAltPage();

    if (update_init) {
        g_kva_am = am;
        g_kva_bm = bm;
        g_kva_valid = valid;
        g_kva_self_cur = self_cur;
        g_kva_self_a = self_a;
        g_kva_self_b = self_b;
        if (bm > am + 8U) g_kva_sel = 1;
        else if (am > bm + 8U) g_kva_sel = 0;
    }
    if (update_new) {
        g_kva_new_am = am;
        g_kva_new_bm = bm;
    }
}

static void DiagCaptureFaultIndex(ULONG idx, ULONGLONG far_va) {
    g_kva_fault_idx = idx;
    g_kva_fault_ok = 0;
    g_kva_fault_cur = 0;
    g_kva_fault_a = 0;
    g_kva_fault_b = 0;
    if (idx < 256U || idx >= 512U || !g_fixed_va || !g_fixed2_va) return;

    ULONGLONG ttbr0_now = 0;
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(ttbr0_now));
    ULONGLONG src_pa = ttbr0_now & 0x0000FFFFFFFFF000ULL;
    if (DiagMapAltPage(src_pa)) {
        g_kva_fault_ok = 1;
        ULONG di = idx - 256U;
        if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)(g_alt_va + idx)) & 1ULL) == 0) {
            g_kva_fault_ok = 2;
            g_kva_fault_cur = g_alt_va[idx];
            g_kva_fault_a = g_fixed_va[idx];
            g_kva_fault_b = g_fixed2_va[di];
        }
        DiagUnmapAltPage();
    }

    DiagCaptureWalk(far_va, src_pa);
}

static int O1InstallCurrentPxe(ULONG idx, ULONGLONG value) {
    ULONGLONG ttbr0_now = 0;
    int ok = 0;
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(ttbr0_now));
    ULONGLONG src_pa = ttbr0_now & 0x0000FFFFFFFFF000ULL;
    if (!DiagMapAltPage(src_pa)) return 0;
    if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)g_alt_va) & 1ULL) == 0 &&
        (hw_at_s1e1r((ULONGLONG)(uintptr_t)(g_alt_va + idx)) & 1ULL) == 0 &&
        (g_alt_va[idx] & 1ULL) == 0) {
        g_alt_va[idx] = value;
        __asm__ volatile("dsb ishst" : : : "memory");
        ok = 1;
    }
    DiagUnmapAltPage();
    if (ok) {
        __asm__ volatile(
            "dsb ishst\n\t"
            "tlbi vmalle1is\n\t"
            "dsb ish\n\t"
            "isb"
            :
            :
            : "memory"
        );
    }
    return ok;
}

static void DiagProbeNewRoot(ULONGLONG new_pa, ULONGLONG tt0w, ULONGLONG tt1w) {
    if (!g_patch_ready || !g_fixed_va || !g_pxe_base) return;

    g_diag_new_pa = new_pa;
    g_diag_tt0_w = tt0w;
    g_diag_tt1_w = tt1w;
    g_diag_probe_cnt++;
    g_diag_new486_ok = 0;
    g_diag_new486 = 0;
    g_diag_newself = 0;
    g_diag_fix_pa_seen = g_fixed_pa;

    if (DiagMapAltPage(new_pa)) {
        if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)(g_alt_va + 486U)) & 1ULL) == 0) {
            g_diag_new486_ok = 1;
            g_diag_new486 = g_alt_va[486U];
        }
        if (g_self_idx < 512U &&
            (hw_at_s1e1r((ULONGLONG)(uintptr_t)(g_alt_va + g_self_idx)) & 1ULL) == 0) {
            g_diag_newself = g_alt_va[g_self_idx];
        }
        DiagUnmapAltPage();
    }

    DiagProbeKernelTable(new_pa, 0, 1);

    g_diag_pxe486 = 0;
    g_diag_pxe_pa = 0;
    if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)g_pxe_base) & 1ULL) == 0) {
        g_diag_pxe_pa = hw_at_s1e1r((ULONGLONG)(uintptr_t)g_pxe_base) & 0x0000FFFFFFFFF000ULL;
        g_diag_pxe486 = g_pxe_base[486U];
    }

    g_diag_fix486 = 0;
    if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)g_fixed_va) & 1ULL) == 0) {
        g_diag_fix486 = g_fixed_va[486U];
    }

    if (g_diag_new486_ok) {
        g_diag_n6_valid++;
        if (g_diag_new486 == g_diag_pxe486) g_diag_n6_eq_pxe++;
        if (g_diag_new486 == g_diag_fix486) g_diag_n6_eq_fix++;
        if ((g_diag_new486 & 1ULL) != 0 && (g_diag_fix486 & 1ULL) == 0) g_diag_n6_cur_only++;
        if ((g_diag_new486 & 1ULL) == 0 && (g_diag_fix486 & 1ULL) != 0) g_diag_n6_fix_only++;
    }
}

static void DiagSnapshotLive(void) {
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(g_diag_tt0_r));
    __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(g_diag_tt1_r));
    g_diag_pxe486 = 0;
    g_diag_pxe_pa = 0;
    if (g_pxe_base && (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_pxe_base) & 1ULL) == 0) {
        g_diag_pxe_pa = hw_at_s1e1r((ULONGLONG)(uintptr_t)g_pxe_base) & 0x0000FFFFFFFFF000ULL;
        g_diag_pxe486 = g_pxe_base[486U];
    }
    g_diag_fix486 = 0;
    if (g_fixed_va && (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_fixed_va) & 1ULL) == 0) {
        g_diag_fix486 = g_fixed_va[486U];
    }
    if (g_ufs_mmio && (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_ufs_mmio) & 1ULL) == 0) {
        g_ufs_is     = *(volatile ULONG*)(g_ufs_mmio + 0x20U);
        g_ufs_ie     = *(volatile ULONG*)(g_ufs_mmio + 0x24U);
        g_ufs_hcs    = *(volatile ULONG*)(g_ufs_mmio + 0x30U);
        g_ufs_hce    = *(volatile ULONG*)(g_ufs_mmio + 0x34U);
        g_ufs_uecpa  = *(volatile ULONG*)(g_ufs_mmio + 0x38U);
        g_ufs_uecdl  = *(volatile ULONG*)(g_ufs_mmio + 0x3CU);
        g_ufs_uecdme = *(volatile ULONG*)(g_ufs_mmio + 0x48U);
        g_ufs_uba    = *(volatile ULONG*)(g_ufs_mmio + 0x50U);
        g_ufs_ubau   = *(volatile ULONG*)(g_ufs_mmio + 0x54U);
        g_ufs_dbr    = *(volatile ULONG*)(g_ufs_mmio + 0x58U);
        g_ufs_rsr    = *(volatile ULONG*)(g_ufs_mmio + 0x60U);
        g_ufs_tmba   = *(volatile ULONG*)(g_ufs_mmio + 0x70U);
        g_ufs_tmbau  = *(volatile ULONG*)(g_ufs_mmio + 0x74U);
        g_ufs_tmrsr  = *(volatile ULONG*)(g_ufs_mmio + 0x80U);
    }
    ULONGLONG ttbr0_now = 0;
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(ttbr0_now));
    DiagProbeKernelTable(ttbr0_now, 1, 1);
}

void O1DoSwapDirectoryTableBase(ULONGLONG newDirBase, ULONG newAsid) {
    ULONGLONG daif = 0;
    ULONGLONG old_par = 0;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #0xf\n\tisb" : "=r"(daif) : : "memory");
    __asm__ volatile("mrs %0, par_el1" : "=r"(old_par));

    ULONGLONG new_pa = newDirBase & 0x0000FFFFFFFFF000ULL;
    ULONGLONG asid_shift = ((ULONGLONG)newAsid) << 48;
    ULONGLONG ttbr0_val = newDirBase | asid_shift;
    ULONGLONG ttbr1_req = (newDirBase + 0x800ULL) | asid_shift;

#ifdef O1_V27_CLEAN_PRIV
    g_diag_new_pa = new_pa;
    g_diag_tt0_w = ttbr0_val;
    g_diag_tt1_w = ttbr1_req;
    g_diag_probe_cnt++;
    g_diag_fix_pa_seen = g_fixed_pa;

    if (g_patch_ready && g_fixed_va && new_pa != 0 && g_cur_pa == g_fixed_pa) {
        if (g_self_idx >= 256U && g_self_idx < 512U) {
            ULONGLONG cur_self = g_fixed_va[g_self_idx];
            if ((cur_self & 3ULL) == 3ULL &&
                (cur_self & 0x0000FFFFFFFFF000ULL) == g_fixed_pa) {
                g_sys_self_pxe = cur_self;
            }
        }
        if (g_hyper_idx >= 256U && g_hyper_idx < 512U) {
            g_sys_hyper_pxe = g_fixed_va[g_hyper_idx];
            g_orig_fixed_top[g_hyper_idx - 256U] = g_sys_hyper_pxe;
        }
        if (g_wsle_priv_idx >= 256U && g_wsle_priv_idx < 512U) {
            g_sys_wsle_pxe = g_fixed_va[g_wsle_priv_idx];
            g_orig_fixed_top[g_wsle_priv_idx - 256U] = g_sys_wsle_pxe;
        }
    }
#else
    DiagProbeNewRoot(new_pa, ttbr0_val, ttbr1_req);

    if (g_patch_ready && g_fixed_va && new_pa != 0) {
        if (g_cur_pa == g_fixed_pa) {
            for (ULONG i = 0; i < 256U; i++) {
                ULONG idx = 256U + i;
                if (idx == g_self_idx) {
                    g_orig_fixed_top[i] = g_self_orig;
                } else {
                    ULONGLONG cur_hw = g_fixed_va[idx];
                    int is_glob = is_global_top_idx(idx);
                    if (!is_glob || (cur_hw & 1ULL) != 0 || (g_orig_fixed_top[i] & 1ULL) == 0) {
                        g_orig_fixed_top[i] = cur_hw;
                    }
                    if (is_glob && (cur_hw & 1ULL) != 0) {
                        g_global_top[i] = cur_hw;
                    }
                }
            }
        } else if (O1_SWAP_GLOBAL_SYNC) {
            /* TTBR1 is pinned to the fixed table, so global slots are only ever
             * updated there. Capture newly populated globals before any switch
             * can replace them with a stale per-process snapshot. */
            for (ULONG i = 0; i < 256U; i++) {
                ULONG idx = 256U + i;
                if (idx == g_self_idx || !is_global_top_idx(idx)) continue;
                ULONGLONG cur_hw = g_fixed_va[idx];
                if ((cur_hw & 1ULL) != 0) {
                    if (g_global_top[i] != cur_hw) {
                        g_global_top[i] = cur_hw;
                        g_glob_save_cnt++;
                    }
                } else if ((g_global_top[i] & 1ULL) != 0) {
                    g_fixed_va[idx] = g_global_top[i];
                    g_shadow_written[i] = g_global_top[i];
                    g_glob_restore_cnt++;
                }
            }
        }
    }

    if (g_patch_ready && g_fixed_va && g_cur_pa != 0 && new_pa != 0 && new_pa != g_cur_pa) {
        RestoreDynamicTopSlots();
    }
#endif

    __asm__ volatile(
        "msr ttbr0_el1, %0\n\t"
        "isb\n\t"
        "msr ttbr1_el1, %1\n\t"
        "isb"
        :
        : "r"(ttbr0_val), "r"(ttbr1_req)
        : "memory"
    );
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(g_diag_tt0_r));
    __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(g_diag_tt1_r));

    if (g_patch_ready && g_fixed_va && g_alt_va && g_alt_pte_ptr && new_pa != 0) {
        ULONGLONG actual_ttbr1 = 0;
        __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(actual_ttbr1));
        ULONGLONG actual_t1_pa = actual_ttbr1 & 0x0000FFFFFFFFF000ULL;

        if (actual_t1_pa == g_fixed_pa) {
            g_t1_pin_cnt++;
#ifdef O1_V27_CLEAN_PRIV
            if (g_cur_pa != 0 && g_cur_pa != g_fixed_pa) {
                g_priv_skip_save_cnt++;
            }

            if (new_pa == g_fixed_pa) {
                if (g_hyper_idx >= 256U && g_hyper_idx < 512U &&
                    !is_pinned_top_idx(g_hyper_idx)) {
                    if (g_fixed_va[g_hyper_idx] != g_sys_hyper_pxe) {
                        g_fixed_va[g_hyper_idx] = g_sys_hyper_pxe;
                        g_shadow_written[g_hyper_idx - 256U] = g_sys_hyper_pxe;
                    }
                }
                if (g_wsle_priv_idx >= 256U && g_wsle_priv_idx < 512U &&
                    !is_pinned_top_idx(g_wsle_priv_idx)) {
                    if (g_fixed_va[g_wsle_priv_idx] != g_sys_wsle_pxe) {
                        g_fixed_va[g_wsle_priv_idx] = g_sys_wsle_pxe;
                        g_shadow_written[g_wsle_priv_idx - 256U] = g_sys_wsle_pxe;
                    }
                }
                {
                    ULONGLONG sys_self = ((g_sys_self_pxe & 3ULL) == 3ULL) ? g_sys_self_pxe : g_self_orig;
                    if (g_fixed_va[g_self_idx] != sys_self) {
                        g_fixed_va[g_self_idx] = sys_self;
                        g_self_sync_cnt++;
                    }
                }
            } else {
                if ((g_hyper_idx >= 256U && g_hyper_idx < 512U) ||
                    (g_wsle_priv_idx >= 256U && g_wsle_priv_idx < 512U)) {
                    if (DiagMapAltPage(new_pa)) {
                        if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)g_alt_va) & 1ULL) == 0) {
                            const ULONG priv_slots[2] = { g_hyper_idx, g_wsle_priv_idx };
                            for (ULONG slot_index = 0; slot_index < 2U; slot_index++) {
                                ULONG idx = priv_slots[slot_index];
                                if (idx < 256U || idx >= 512U) continue;
                                if (is_pinned_top_idx(idx)) continue;
                                ULONG di = idx - 256U;
                                ULONGLONG raw_v = g_alt_va[idx];
                                ULONGLONG hw_v = ((raw_v & 3ULL) == 3ULL) ? raw_v : 0ULL;
                                if (g_fixed_va[idx] != hw_v) {
                                    g_fixed_va[idx] = hw_v;
                                    g_shadow_written[di] = hw_v;
                                }
                            }
                            g_priv_restore_cnt++;
                        }
                        DiagUnmapAltPage();
                    }
                }
                {
                    ULONGLONG self_pte = g_self_attr | new_pa;
                    if (g_fixed_va[g_self_idx] != self_pte) {
                        g_fixed_va[g_self_idx] = self_pte;
                        g_self_sync_cnt++;
                    }
                }
            }
#else
            /* TTBR1 stays pinned to the fixed table on this platform. Persist the
             * outgoing process's private top-level slots back into its own page
             * directory before the fixed table gets overwritten by the next one. */
            if (g_cur_pa != 0 && g_cur_pa != g_fixed_pa) {
                if (O1_PRIVATE_PAGE_SYNC) {
                    *g_alt_pte_ptr = g_self_attr | g_cur_pa;
                    ULONGLONG save_inv = g_slot_alt >> 12;
                    __asm__ volatile(
                        "dsb ishst\n\t"
                        "tlbi vaae1is, %0\n\t"
                        "dsb ish\n\t"
                        "isb"
                        :
                        : "r"(save_inv)
                        : "memory"
                    );
                    for (ULONG i = 0; i < 256U; i++) {
                        ULONG idx = 256U + i;
                        if (idx == g_self_idx || is_global_top_idx(idx)) continue;
                        g_alt_va[idx] = g_fixed_va[idx];
                    }
                    __asm__ volatile("dsb ishst" : : : "memory");
                    g_priv_save_cnt++;
                } else {
                    g_priv_skip_save_cnt++;
                }
            }

            if (new_pa == g_fixed_pa) {
                for (ULONG i = 0; i < 256U; i++) {
                    ULONG idx = 256U + i;
                    ULONGLONG v;
                    if (idx == g_self_idx) {
                        v = g_self_orig;
                    } else if (is_global_top_idx(idx)) {
                        v = g_global_top[i];
                        if ((v & 1ULL) == 0 && (g_fixed_va[idx] & 1ULL) != 0) v = g_fixed_va[idx];
                        if ((v & 1ULL) == 0 && (g_orig_fixed_top[i] & 1ULL) != 0) v = g_orig_fixed_top[i];
                        if ((v & 1ULL) == 0) continue;
                        g_global_top[i] = v;
                        g_orig_fixed_top[i] = v;
                    } else {
                        v = g_orig_fixed_top[i];
                        if ((v & 1ULL) == 0 && (idx == g_drv_idx || idx == g_ntos_idx)) continue;
                    }
                    g_fixed_va[idx] = v;
                    g_shadow_written[i] = v;
                }
            } else {
#ifdef O1_V26_PRIV_SYNC
                if ((g_hyper_idx >= 256U && g_hyper_idx < 512U) ||
                    (g_wsle_priv_idx >= 256U && g_wsle_priv_idx < 512U)) {
                    if (DiagMapAltPage(new_pa)) {
                        if ((hw_at_s1e1r((ULONGLONG)(uintptr_t)g_alt_va) & 1ULL) == 0) {
                            const ULONG priv_slots[2] = { g_hyper_idx, g_wsle_priv_idx };
                            for (ULONG slot_index = 0; slot_index < 2U; slot_index++) {
                                ULONG idx = priv_slots[slot_index];
                                if (idx < 256U || idx >= 512U) continue;
                                if (idx == g_self_idx || idx == g_drv_idx || idx == g_ntos_idx) continue;
                                ULONG di = idx - 256U;
                                ULONGLONG v = g_alt_va[idx];
                                if (g_fixed_va[idx] != v) {
                                    g_fixed_va[idx] = v;
                                    g_shadow_written[di] = v;
                                }
                            }
                            g_priv_restore_cnt++;
                        }
                        DiagUnmapAltPage();
                    }
                }
#else
                if (O1_PRIVATE_PAGE_SYNC) {
                    *g_alt_pte_ptr = g_self_attr | new_pa;
                    ULONGLONG inv_page = g_slot_alt >> 12;
                    __asm__ volatile(
                        "dsb ishst\n\t"
                        "tlbi vaae1is, %0\n\t"
                        "dsb ish\n\t"
                        "isb"
                        :
                        : "r"(inv_page)
                        : "memory"
                    );

                    if ((g_alt_va[g_self_idx] & 1ULL) == 0) {
                        g_alt_va[g_self_idx] = g_self_attr | new_pa;
                    }

                    for (ULONG i = 0; i < 256U; i++) {
                        ULONG idx = 256U + i;
                        ULONGLONG v = g_alt_va[idx];
                        if (idx == g_self_idx) {
                            v = (v & ~0x0000FFFFFFFFF000ULL) | new_pa;
                            if ((v & 3ULL) != 3ULL) v = g_self_attr | new_pa;
                        } else if (is_global_top_idx(idx)) {
                            ULONGLONG gv = g_global_top[i];
                            if ((gv & 1ULL) == 0 && (g_fixed_va[idx] & 1ULL) != 0) gv = g_fixed_va[idx];
                            if ((gv & 1ULL) == 0 && (g_orig_fixed_top[i] & 1ULL) != 0) gv = g_orig_fixed_top[i];
                            if ((gv & 1ULL) == 0 && (v & 1ULL) != 0) gv = v;
                            if ((gv & 1ULL) != 0) {
                                v = gv;
                                g_global_top[i] = gv;
                                g_alt_va[idx] = gv;
                            } else {
                                v = g_fixed_va[idx];
                            }
                        }
                        g_fixed_va[idx] = v;
                        g_shadow_written[i] = v;
                    }
                    g_priv_restore_cnt++;
                } else {
                    g_priv_skip_restore_cnt++;
                }
#endif
            }

            {
                ULONGLONG self_pte = (new_pa == g_fixed_pa)
                    ? g_self_orig
                    : (g_self_attr | new_pa);
                if (g_fixed_va[g_self_idx] != self_pte) {
                    g_fixed_va[g_self_idx] = self_pte;
                    g_self_sync_cnt++;
                }
            }
#endif

            __asm__ volatile(
                "dsb ishst\n\t"
                "tlbi vmalle1is\n\t"
                "dsb ish\n\t"
                "isb"
                :
                :
                : "memory"
            );
            g_cur_pa = new_pa;
            g_swap_cnt++;
            g_last_ttbr0 = ttbr0_val;
            g_last_ttbr1 = actual_ttbr1;
        }
    }

    __asm__ volatile("msr par_el1, %0" : : "r"(old_par));
    __asm__ volatile("msr daif, %0\n\tisb" : : "r"(daif) : "memory");
}

static ULONGLONG pick_4k_slot(unsigned char* raw_buf) {
    ULONGLONG base = ((ULONGLONG)(uintptr_t)raw_buf + 0xFFFULL) & ~0xFFFULL;
    ULONGLONG slot = base + 0x1000ULL;
    *(volatile ULONGLONG*)(uintptr_t)slot = 0x5A5A5A5A5A5A5A5AULL;
    ULONGLONG pte_va = pt_next_va(slot);
    ULONGLONG pde_va = pt_next_va(pte_va);
    if (!MmIsAddressValid((PVOID)(uintptr_t)pde_va) || !MmIsAddressValid((PVOID)(uintptr_t)pte_va)) {
        return 0;
    }
    ULONGLONG pde = *(volatile ULONGLONG*)(uintptr_t)pde_va;
    ULONGLONG pte = *(volatile ULONGLONG*)(uintptr_t)pte_va;
    if ((pde & 3ULL) != 3ULL || (pte & 3ULL) != 3ULL) {
        PVOID pool = ExAllocatePool2(0x40ULL, 0x3000ULL, 0x5450314FU);
        if (!pool) return 0;
        slot = (((ULONGLONG)(uintptr_t)pool + 0xFFFULL) & ~0xFFFULL) + 0x1000ULL;
        *(volatile ULONGLONG*)(uintptr_t)slot = 0xA5A5A5A5A5A5A5A5ULL;
        pte_va = pt_next_va(slot);
        pde_va = pt_next_va(pte_va);
        if (!MmIsAddressValid((PVOID)(uintptr_t)pde_va) || !MmIsAddressValid((PVOID)(uintptr_t)pte_va)) {
            return 0;
        }
        pde = *(volatile ULONGLONG*)(uintptr_t)pde_va;
        pte = *(volatile ULONGLONG*)(uintptr_t)pte_va;
        if ((pde & 3ULL) != 3ULL || (pte & 3ULL) != 3ULL) return 0;
    }
    return slot;
}

typedef struct _INSN_PATCH_ITEM {
    unsigned int rva;
    unsigned int expected;
    unsigned int replacement;
} INSN_PATCH_ITEM;

static const INSN_PATCH_ITEM g_tlb_patches[] = {
    /* KeFlushSingleTb / KiFlushCurrentTb / KeFlushMultipleRangeTb: mrs x8, TTBR1_EL1 -> mrs x8, TTBR0_EL1 */
    { 0x271084U, 0xD5382028U, 0xD5382008U },
    { 0x4376D0U, 0xD5382028U, 0xD5382008U },
    { 0x29C7ECU, 0xD5382028U, 0xD5382008U },
    /* +0x279000 page: tlbi aside1, x9 -> tlbi vmalle1is */
    { 0x279420U, 0xD5088749U, 0xD508831FU },
    { 0x27942CU, 0xD5088749U, 0xD508831FU },
    { 0x27944CU, 0xD5088749U, 0xD508831FU },
    { 0x279458U, 0xD5088749U, 0xD508831FU },
    /* +0x29C000 page: tlbi aside1is, x9/x8 -> tlbi vmalle1is */
    { 0x29C800U, 0xD5088349U, 0xD508831FU },
    { 0x29C80CU, 0xD5088349U, 0xD508831FU },
    { 0x29C8A0U, 0xD5088349U, 0xD508831FU },
    { 0x29C8ACU, 0xD5088349U, 0xD508831FU },
    { 0x29C8C8U, 0xD5088348U, 0xD508831FU },
    { 0x29C8D4U, 0xD5088348U, 0xD508831FU },
    { 0x29C8F8U, 0xD5088348U, 0xD508831FU },
    { 0x29C904U, 0xD5088348U, 0xD508831FU },
    /* +0x29CB08: tlbi vale1is, x8 -> tlbi vaale1is, x8; tlbi vae1is, x9 -> tlbi vaae1is, x9 */
    { 0x29CB1CU, 0xD50883A8U, 0xD50883E8U },
    { 0x29CB28U, 0xD50883A8U, 0xD50883E8U },
    { 0x29CB48U, 0xD50883A8U, 0xD50883E8U },
    { 0x29CB54U, 0xD50883A8U, 0xD50883E8U },
    { 0x29CB94U, 0xD5088329U, 0xD5088369U },
    { 0x29CBA0U, 0xD5088329U, 0xD5088369U },
    { 0x29CBBCU, 0xD5088329U, 0xD5088369U },
    { 0x29CBC8U, 0xD5088329U, 0xD5088369U },
    /* +0x29CBF0: tlbi vale1, x8 -> tlbi vaale1is, x8; tlbi vae1, x9 -> tlbi vaae1is, x9 */
    { 0x29CC0CU, 0xD50887A8U, 0xD50883E8U },
    { 0x29CC18U, 0xD50887A8U, 0xD50883E8U },
    { 0x29CC68U, 0xD5088729U, 0xD5088369U },
    { 0x29CC74U, 0xD5088729U, 0xD5088369U },
    { 0x29CCA8U, 0xD5088729U, 0xD5088369U },
    { 0x29CCB4U, 0xD5088729U, 0xD5088369U },
    { 0x29CCCCU, 0xD50887A8U, 0xD50883E8U },
    { 0x29CCD8U, 0xD50887A8U, 0xD50883E8U }
};

static void InitTtbr1LockBypass(void) {
    ULONGLONG daif = 0;
    ULONGLONG old_par = 0;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #0xf\n\tisb" : "=r"(daif) : : "memory");
    __asm__ volatile("mrs %0, par_el1" : "=r"(old_par));

    ULONGLONG nb1 = ((ULONGLONG)(uintptr_t)&MmMapIoSpace) - 0x5D4A00ULL;
    ULONGLONG nb2 = ((ULONGLONG)(uintptr_t)&MmUnmapIoSpace) - 0x39DE20ULL;
    if (nb1 != nb2 || (nb1 & 0xFFFULL) != 0 || !MmIsAddressValid((PVOID)(uintptr_t)nb1)) {
        g_patch_st = 0xE1U;
        goto out;
    }
    if (*(volatile unsigned short*)(uintptr_t)nb1 != 0x5A4DU) {
        g_patch_st = 0xE2U;
        goto out;
    }
    g_ntos_base = nb1;

    if (!MmIsAddressValid((PVOID)(uintptr_t)(nb1 + 0x3A20D0ULL))) {
        g_patch_st = 0xE3U;
        goto out;
    }
    ULONGLONG pb = *(volatile ULONGLONG*)(uintptr_t)(nb1 + 0x3A20D0ULL);
    if ((pb & 0xFFFF000000000FFFULL) != 0xFFFF000000000000ULL) {
        g_patch_st = 0xE4U;
        goto out;
    }
    g_pte_base = pb;

    ULONGLONG l1 = pt_next_va(pb);
    ULONGLONG l2 = pt_next_va(l1);
    ULONGLONG l3 = pt_next_va(l2) & ~0xFFFULL;
    ULONGLONG self_va = pt_next_va(l3);
    if (!MmIsAddressValid((PVOID)(uintptr_t)l3) || !MmIsAddressValid((PVOID)(uintptr_t)self_va)) {
        g_patch_st = 0xE5U;
        goto out;
    }
    g_pxe_base = (volatile ULONGLONG*)(uintptr_t)l3;
    g_self_idx = (ULONG)((self_va - l3) >> 3);
    g_drv_idx  = (ULONG)((((ULONGLONG)(uintptr_t)&InitTtbr1LockBypass) >> 39) & 0x1FFULL);
    g_ntos_idx = (ULONG)((nb1 >> 39) & 0x1FFULL);
#ifdef O1_V26_PRIV_SYNC
    if (MmIsAddressValid((PVOID)(uintptr_t)(nb1 + 0xC41380ULL)) &&
        MmIsAddressValid((PVOID)(uintptr_t)(nb1 + 0xC41390ULL))) {
        ULONGLONG hs_base = *(volatile ULONGLONG*)(uintptr_t)(nb1 + 0xC41380ULL);
        ULONGLONG hs_end  = *(volatile ULONGLONG*)(uintptr_t)(nb1 + 0xC41390ULL);
        ULONG hs_idx0 = (ULONG)((hs_base >> 39) & 0x1FFULL);
        ULONG hs_idx1 = (ULONG)((hs_end >> 39) & 0x1FFULL);
        if (hs_base >= 0xFFFF800000000000ULL && hs_idx0 == hs_idx1 &&
            hs_idx0 >= 256U && hs_idx0 < 512U && hs_idx0 != g_self_idx) {
            g_hyper_idx = hs_idx0;
        }
    }
    if (MmIsAddressValid((PVOID)(uintptr_t)(nb1 + 0xE09A88ULL)) &&
        MmIsAddressValid((PVOID)(uintptr_t)(nb1 + 0xC41398ULL))) {
        ULONGLONG mm_flags = *(volatile ULONGLONG*)(uintptr_t)(nb1 + 0xE09A88ULL);
        if ((mm_flags & (1ULL << 21)) != 0) {
            ULONGLONG ws_base = *(volatile ULONGLONG*)(uintptr_t)(nb1 + 0xC41398ULL);
            ULONG ws_idx = (ULONG)((ws_base >> 39) & 0x1FFULL);
            if (ws_base >= 0xFFFF800000000000ULL && ws_idx >= 256U && ws_idx < 512U &&
                ws_idx != g_self_idx && ws_idx != g_hyper_idx) {
                g_wsle_priv_idx = ws_idx;
            }
        }
    }
#endif
    ULONGLONG ttbr1_now = 0;
    __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(ttbr1_now));
    g_fixed_pa = ttbr1_now & 0x0000FFFFFFFFF000ULL;
    g_cur_pa   = g_fixed_pa;
    g_last_ttbr1 = ttbr1_now;
    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(g_last_ttbr0));
    {
        ULONGLONG tcr_now = 0;
        __asm__ volatile("mrs %0, tcr_el1" : "=r"(tcr_now));
        g_orig_tcr = tcr_now;
        if ((tcr_now & (1ULL << 22)) != 0) {
            ULONGLONG tcr_new = tcr_now & ~(1ULL << 22);
            __asm__ volatile(
                "msr tcr_el1, %0\n\t"
                "isb\n\t"
                "tlbi vmalle1is\n\t"
                "dsb ish\n\t"
                "isb"
                :
                : "r"(tcr_new)
                : "memory"
            );
        }
        __asm__ volatile("mrs %0, tcr_el1" : "=r"(g_last_tcr));
    }

    g_self_orig = *(volatile ULONGLONG*)(uintptr_t)self_va;
    if ((g_self_orig & 3ULL) == 3ULL) {
        g_self_attr = (g_self_orig & ~0x0010FFFFFFFFF000ULL);
    }

    g_slot_fixed = pick_4k_slot(g_slot_fixed_buf);
    g_slot_alt   = pick_4k_slot(g_slot_alt_buf);
    g_slot_ptmap = pick_4k_slot(g_slot_ptmap_buf);
    g_slot_patch = pick_4k_slot(g_slot_patch_buf);
    g_slot_fixed2 = pick_4k_slot(g_slot_fixed2_buf);
    if (!g_slot_fixed || !g_slot_alt || !g_slot_ptmap || !g_slot_patch || !g_slot_fixed2) {
        g_patch_st = 0xE6U;
        goto out;
    }

    /* 1. Map g_slot_fixed permanently to g_fixed_pa */
    *(volatile ULONGLONG*)(uintptr_t)pt_next_va(g_slot_fixed) = g_self_attr | g_fixed_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_fixed >> 12) : "memory");
    g_fixed_va = (volatile ULONGLONG*)(uintptr_t)g_slot_fixed;

    if (g_fixed_va[g_self_idx] != g_self_orig) {
        g_patch_st = 0xE7U;
        goto out;
    }

    g_fixed2_pa = g_fixed_pa + 0x1000ULL;
    *(volatile ULONGLONG*)(uintptr_t)pt_next_va(g_slot_fixed2) = g_self_attr | g_fixed2_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_fixed2 >> 12) : "memory");
    g_fixed2_va = (volatile ULONGLONG*)(uintptr_t)g_slot_fixed2;

    for (ULONG i = 0; i < 256U; i++) {
        g_orig_fixed_top[i] = g_fixed_va[256U + i];
        g_global_top[i] = g_fixed_va[256U + i];
        g_shadow_written[i] = g_fixed_va[256U + i];
    }
    g_sys_self_pxe = g_self_orig;
    if (g_hyper_idx >= 256U && g_hyper_idx < 512U) {
        g_sys_hyper_pxe = g_fixed_va[g_hyper_idx];
    }
    if (g_wsle_priv_idx >= 256U && g_wsle_priv_idx < 512U) {
        g_sys_wsle_pxe = g_fixed_va[g_wsle_priv_idx];
    }

    /* 2. Map g_slot_ptmap permanently to the L3 PTE page backing g_slot_alt */
    ULONGLONG alt_pte_va = pt_next_va(g_slot_alt);
    ULONGLONG par_alt_pt = hw_at_s1e1r(alt_pte_va);
    if ((par_alt_pt & 1ULL) != 0) {
        g_patch_st = 0xE8U;
        goto out;
    }
    ULONGLONG alt_pt_pa = par_alt_pt & 0x0000FFFFFFFFF000ULL;
    ULONG alt_pt_idx = (ULONG)((alt_pte_va & 0xFFFULL) >> 3);
    *(volatile ULONGLONG*)(uintptr_t)pt_next_va(g_slot_ptmap) = g_self_attr | alt_pt_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_ptmap >> 12) : "memory");
    g_alt_pte_ptr = ((volatile ULONGLONG*)(uintptr_t)g_slot_ptmap) + alt_pt_idx;
    g_alt_va      = (volatile ULONGLONG*)(uintptr_t)g_slot_alt;

    /* 3. Temporarily map ntoskrnl + 0x279000 RW via g_slot_patch and install 5-insn trampoline at +0x498 */
    ULONGLONG target_va = nb1 + 0x279498ULL;
    ULONGLONG hf_va     = nb1 + 0x2B77C4ULL;
#ifndef O1_DISABLE_BUGCHECK_HOOK
    ULONGLONG bc_va     = nb1 + 0x25CA94ULL;
#endif
    ULONGLONG par_code = hw_at_s1e1r(target_va);
    ULONGLONG par_hf   = hw_at_s1e1r(hf_va);
#ifndef O1_DISABLE_BUGCHECK_HOOK
    ULONGLONG par_bc   = hw_at_s1e1r(bc_va);
    if ((par_code & 1ULL) != 0 || (par_hf & 1ULL) != 0 || (par_bc & 1ULL) != 0) {
#else
    if ((par_code & 1ULL) != 0 || (par_hf & 1ULL) != 0) {
#endif
        g_patch_st = 0xE9U;
        goto out;
    }
    ULONGLONG code_pa = par_code & 0x0000FFFFFFFFF000ULL;
    ULONGLONG hf_pa   = par_hf   & 0x0000FFFFFFFFF000ULL;
#ifndef O1_DISABLE_BUGCHECK_HOOK
    ULONGLONG bc_pa   = par_bc   & 0x0000FFFFFFFFF000ULL;
#endif
    volatile ULONGLONG* patch_pte_p = (volatile ULONGLONG*)(uintptr_t)pt_next_va(g_slot_patch);
    ULONGLONG orig_patch_pte = *patch_pte_p;

    /* Verify all 31 TLB/ASID single-instruction patch sites before modifying anything */
    for (ULONG pi = 0; pi < (ULONG)(sizeof(g_tlb_patches) / sizeof(g_tlb_patches[0])); pi++) {
        ULONGLONG p_va = nb1 + (ULONGLONG)g_tlb_patches[pi].rva;
        ULONGLONG p_par = hw_at_s1e1r(p_va);
        if ((p_par & 1ULL) != 0) {
            *patch_pte_p = orig_patch_pte;
            __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
            g_patch_st = 0xED00U | pi;
            goto out;
        }
        unsigned int cur_insn = *(volatile unsigned int*)(uintptr_t)p_va;
        if (cur_insn != g_tlb_patches[pi].expected) {
            *patch_pte_p = orig_patch_pte;
            __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
            g_patch_st = 0xEE00U | pi;
            goto out;
        }
    }

    /* Verify KiDataAbortException entry (+0x2B77C4) */
    *patch_pte_p = g_self_attr | hf_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
    volatile unsigned int* rw_hf = (volatile unsigned int*)(uintptr_t)(g_slot_patch + (hf_va & 0xFFFULL));
    if (rw_hf[0] != 0xAA0103F3U ||
        rw_hf[1] != 0xD5386016U ||
        rw_hf[2] != 0xB25143E8U ||
        rw_hf[3] != 0xEB0802DFU ||
        rw_hf[4] != 0x54001062U) {
        *patch_pte_p = orig_patch_pte;
        __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
        g_patch_st = 0xEBU;
        goto out;
    }

    /* Verify KeBugCheck2 entry (+0x25CA94) */
#ifndef O1_DISABLE_BUGCHECK_HOOK
    *patch_pte_p = g_self_attr | bc_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
    volatile unsigned int* rw_bc = (volatile unsigned int*)(uintptr_t)(g_slot_patch + (bc_va & 0xFFFULL));
    if (rw_bc[0] != 0xA9BB53F3U ||
        rw_bc[1] != 0xA9015BF5U ||
        rw_bc[2] != 0xA90263F7U ||
        rw_bc[3] != 0xA9036BF9U ||
        rw_bc[4] != 0xF90023FBU) {
        *patch_pte_p = orig_patch_pte;
        __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
        g_patch_st = 0xECU;
        goto out;
    }
#endif

    *patch_pte_p = g_self_attr | code_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");

    volatile unsigned int* rw_insns = (volatile unsigned int*)(uintptr_t)(g_slot_patch + (target_va & 0xFFFULL));
    if (rw_insns[0] != 0xF940166AU ||
        rw_insns[1] != 0xB9403269U ||
        rw_insns[2] != 0xAA09C148U ||
        rw_insns[3] != 0xD5182008U ||
        rw_insns[4] != 0xD5033FDFU) {
        *patch_pte_p = orig_patch_pte;
        __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
        g_patch_st = 0xEAU;
        goto out;
    }

    g_patch_ready = 1;
    __asm__ volatile("dmb ish" : : : "memory");

    /* Apply all 31 TLB/ASID single-instruction patches */
    {
        ULONGLONG mapped_pa = ~0ULL;
        for (ULONG pi = 0; pi < (ULONG)(sizeof(g_tlb_patches) / sizeof(g_tlb_patches[0])); pi++) {
            ULONGLONG p_va = nb1 + (ULONGLONG)g_tlb_patches[pi].rva;
            ULONGLONG p_pa = hw_at_s1e1r(p_va) & 0x0000FFFFFFFFF000ULL;
            if (p_pa != mapped_pa) {
                *patch_pte_p = g_self_attr | p_pa;
                __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
                mapped_pa = p_pa;
            }
            ULONGLONG rw_p = g_slot_patch + (p_va & 0xFFFULL);
            *(volatile unsigned int*)(uintptr_t)rw_p = g_tlb_patches[pi].replacement;
            __asm__ volatile(
                "dc civac, %0\n\t"
                "dc civac, %1"
                :
                : "r"(rw_p), "r"(p_va)
                : "memory"
            );
        }
        __asm__ volatile(
            "dsb ish\n\t"
            "ic ialluis\n\t"
            "dsb ish\n\t"
            "isb"
            :
            :
            : "memory"
        );
    }

    *patch_pte_p = g_self_attr | code_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
    rw_insns = (volatile unsigned int*)(uintptr_t)(g_slot_patch + (target_va & 0xFFFULL));

    ULONGLONG tramp = (ULONGLONG)(uintptr_t)&O1SwapTrampoline;
    rw_insns[0] = 0xD2800008U | (((unsigned int)((tramp >>  0) & 0xFFFFULL)) << 5);
    rw_insns[1] = 0xF2A00008U | (((unsigned int)((tramp >> 16) & 0xFFFFULL)) << 5);
    rw_insns[2] = 0xF2C00008U | (((unsigned int)((tramp >> 32) & 0xFFFFULL)) << 5);
    rw_insns[3] = 0xF2E00008U | (((unsigned int)((tramp >> 48) & 0xFFFFULL)) << 5);
    rw_insns[4] = 0xD61F0100U;

    ULONGLONG rw_addr = (ULONGLONG)(uintptr_t)rw_insns;
    ULONGLONG rw_addr2 = rw_addr + 32ULL;
    ULONGLONG rx_addr = target_va;
    ULONGLONG rx_addr2 = target_va + 32ULL;
    __asm__ volatile(
        "dc civac, %0\n\t"
        "dc civac, %1\n\t"
        "dc civac, %2\n\t"
        "dc civac, %3\n\t"
        "dsb ish\n\t"
        "ic ialluis\n\t"
        "dsb ish\n\t"
        "isb"
        :
        : "r"(rw_addr), "r"(rw_addr2), "r"(rx_addr), "r"(rx_addr2)
        : "memory"
    );

    *patch_pte_p = g_self_attr | hf_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
    rw_hf = (volatile unsigned int*)(uintptr_t)(g_slot_patch + (hf_va & 0xFFFULL));
    ULONGLONG hf_tramp = (ULONGLONG)(uintptr_t)&O1FaultEntryTrampoline;
    rw_hf[0] = 0xD2800008U | (((unsigned int)((hf_tramp >>  0) & 0xFFFFULL)) << 5);
    rw_hf[1] = 0xF2A00008U | (((unsigned int)((hf_tramp >> 16) & 0xFFFFULL)) << 5);
    rw_hf[2] = 0xF2C00008U | (((unsigned int)((hf_tramp >> 32) & 0xFFFFULL)) << 5);
    rw_hf[3] = 0xF2E00008U | (((unsigned int)((hf_tramp >> 48) & 0xFFFFULL)) << 5);
    rw_hf[4] = 0xD61F0100U;

    ULONGLONG hf_rw1 = (ULONGLONG)(uintptr_t)rw_hf;
    ULONGLONG hf_rw2 = hf_rw1 + 32ULL;
    ULONGLONG hf_rx1 = hf_va;
    ULONGLONG hf_rx2 = hf_va + 32ULL;
    __asm__ volatile(
        "dc civac, %0\n\t"
        "dc civac, %1\n\t"
        "dc civac, %2\n\t"
        "dc civac, %3\n\t"
        "dsb ish\n\t"
        "ic ialluis\n\t"
        "dsb ish\n\t"
        "isb"
        :
        : "r"(hf_rw1), "r"(hf_rw2), "r"(hf_rx1), "r"(hf_rx2)
        : "memory"
    );

#ifndef O1_DISABLE_BUGCHECK_HOOK
    *patch_pte_p = g_self_attr | bc_pa;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
    rw_bc = (volatile unsigned int*)(uintptr_t)(g_slot_patch + (bc_va & 0xFFFULL));
    ULONGLONG bc_tramp = (ULONGLONG)(uintptr_t)&O1BugCheckTrampoline;
    rw_bc[0] = 0xD2800008U | (((unsigned int)((bc_tramp >>  0) & 0xFFFFULL)) << 5);
    rw_bc[1] = 0xF2A00008U | (((unsigned int)((bc_tramp >> 16) & 0xFFFFULL)) << 5);
    rw_bc[2] = 0xF2C00008U | (((unsigned int)((bc_tramp >> 32) & 0xFFFFULL)) << 5);
    rw_bc[3] = 0xF2E00008U | (((unsigned int)((bc_tramp >> 48) & 0xFFFFULL)) << 5);
    rw_bc[4] = 0xD61F0100U;

    ULONGLONG bc_rw1 = (ULONGLONG)(uintptr_t)rw_bc;
    ULONGLONG bc_rw2 = bc_rw1 + 32ULL;
    ULONGLONG bc_rx1 = bc_va;
    ULONGLONG bc_rx2 = bc_va + 32ULL;
    __asm__ volatile(
        "dc civac, %0\n\t"
        "dc civac, %1\n\t"
        "dc civac, %2\n\t"
        "dc civac, %3\n\t"
        "dsb ish\n\t"
        "ic ialluis\n\t"
        "dsb ish\n\t"
        "isb"
        :
        : "r"(bc_rw1), "r"(bc_rw2), "r"(bc_rx1), "r"(bc_rx2)
        : "memory"
    );
#endif

    *patch_pte_p = orig_patch_pte;
    __asm__ volatile("dsb ishst\n\ttlbi vaae1is, %0\n\tdsb ish\n\tisb" : : "r"(g_slot_patch >> 12) : "memory");
    __asm__ volatile("tlbi vmalle1is\n\tdsb ish\n\tisb" : : : "memory");
    g_patch_st = 0x12U;
    DiagProbeKernelTable(g_last_ttbr0, 1, 1);

out:
    __asm__ volatile("msr par_el1, %0" : : "r"(old_par));
    __asm__ volatile("msr daif, %0\n\tisb" : : "r"(daif) : "memory");
}

#ifdef O1_V27_CLEAN_PRIV
typedef NTSTATUS (*PFN_MiMakeHyperRangeAccessible)(ULONGLONG StartVa, ULONGLONG EndVa, ULONGLONG* ChargedPages);

typedef struct _O1_MIG_PAGE_ITEM {
    ULONGLONG va;
    ULONG has_data;
    ULONG charge_off;
} O1_MIG_PAGE_ITEM;

#define O1_MAX_MIG_PAGES 32U

static int O1QueryHyperLeafInCurrentContext(ULONGLONG va, ULONGLONG* out_pde, ULONGLONG* out_pte, int* out_resident) {
    if (!out_pde || !out_pte || !out_resident || !g_pte_base) return 0;
    ULONGLONG l3_va = pt_next_va(va);
    ULONGLONG l2_va = pt_next_va(l3_va);
    ULONGLONG l1_va = pt_next_va(l2_va);
    ULONGLONG l0_va = pt_next_va(l1_va);
    ULONGLONG daif = 0, old_par = 0;
    ULONGLONG pde = 0, pte = 0;
    int ok = 0, res = 0;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #0xf\n\tisb" : "=r"(daif) : : "memory");
    __asm__ volatile("mrs %0, par_el1" : "=r"(old_par));
    if ((hw_at_s1e1r(l0_va) & 1ULL) == 0 && ((*(volatile ULONGLONG*)(uintptr_t)l0_va) & 3ULL) == 3ULL &&
        (hw_at_s1e1r(l1_va) & 1ULL) == 0 && ((*(volatile ULONGLONG*)(uintptr_t)l1_va) & 3ULL) == 3ULL &&
        (hw_at_s1e1r(l2_va) & 1ULL) == 0) {
        pde = *(volatile ULONGLONG*)(uintptr_t)l2_va;
        ok = 1;
        if ((pde & 3ULL) == 3ULL && (hw_at_s1e1r(l3_va) & 1ULL) == 0) {
            pte = *(volatile ULONGLONG*)(uintptr_t)l3_va;
            if ((pte & 1ULL) != 0 && (hw_at_s1e1r(va) & 1ULL) == 0) {
                res = 1;
            }
        }
    }
    __asm__ volatile("msr par_el1, %0" : : "r"(old_par));
    __asm__ volatile("msr daif, %0\n\tisb" : : "r"(daif) : "memory");
    *out_pde = pde;
    *out_pte = pte;
    *out_resident = res;
    return ok;
}

static int O1ReadPhys64Safe(ULONGLONG pa, ULONGLONG* out_val) {
    ULONGLONG daif = 0, old_par = 0;
    int ok = 0;
    __asm__ volatile("mrs %0, daif\n\tmsr daifset, #0xf\n\tisb" : "=r"(daif) : : "memory");
    __asm__ volatile("mrs %0, par_el1" : "=r"(old_par));
    ok = DiagReadPhys64(pa, out_val);
    __asm__ volatile("msr par_el1, %0" : : "r"(old_par));
    __asm__ volatile("msr daif, %0\n\tisb" : : "r"(daif) : "memory");
    return ok;
}

static void MigratePreBootProcessHyperSpace(void) {
    if (!g_patch_ready || g_ntos_base == 0 || g_cur_pa != g_fixed_pa) return;
    if (g_hyper_idx < 256U || g_hyper_idx >= 512U) return;

    ULONGLONG fn_va = g_ntos_base + 0x3D8BD0ULL;
    ULONGLONG list_head = g_ntos_base + 0xC3FA98ULL;
    if (!MmIsAddressValid((PVOID)(uintptr_t)fn_va) ||
        !MmIsAddressValid((PVOID)(uintptr_t)list_head)) {
        g_mig_fail_cnt++;
        return;
    }
    volatile unsigned int* fn_ins = (volatile unsigned int*)(uintptr_t)fn_va;
    if (fn_ins[0] != 0xD503237FU || fn_ins[1] != 0xA9BB53F3U) {
        g_mig_fail_cnt++;
        return;
    }
    PFN_MiMakeHyperRangeAccessible fn_make_hyper = (PFN_MiMakeHyperRangeAccessible)(uintptr_t)fn_va;

    ULONGLONG first = *(volatile ULONGLONG*)(uintptr_t)list_head;
    if (first == list_head || first < 0xFFFF800000000000ULL ||
        !MmIsAddressValid((PVOID)(uintptr_t)(first + 8ULL)) ||
        *(volatile ULONGLONG*)(uintptr_t)(first + 8ULL) != list_head) {
        g_mig_fail_cnt++;
        return;
    }

    ULONGLONG target_eps[8];
    ULONG target_cnt = 0;
    ULONGLONG cur = first;
    for (ULONG step = 0; step < 24U && cur != list_head && target_cnt < 8U; step++) {
        if (cur < 0xFFFF800000000000ULL || !MmIsAddressValid((PVOID)(uintptr_t)cur)) break;
        ULONGLONG ep = cur - 0x600ULL;
        if (MmIsAddressValid((PVOID)(uintptr_t)(ep + 0x28ULL)) &&
            MmIsAddressValid((PVOID)(uintptr_t)(ep + 0x410ULL))) {
            ULONGLONG dtb = (*(volatile ULONGLONG*)(uintptr_t)(ep + 0x28ULL)) & 0x0000FFFFFFFFF000ULL;
            if (dtb != 0 && dtb != g_fixed_pa) {
                ULONGLONG hs_pxe = ~0ULL;
                if (O1ReadPhys64Safe(dtb + ((ULONGLONG)g_hyper_idx << 3), &hs_pxe) &&
                    (hs_pxe & 1ULL) == 0) {
                    target_eps[target_cnt++] = ep;
                }
            }
        }
        cur = *(volatile ULONGLONG*)(uintptr_t)cur;
    }

    if (target_cnt == 0) return;

    unsigned char* snap_buf = (unsigned char*)ExAllocatePool2(0x40ULL, (ULONGLONG)O1_MAX_MIG_PAGES * 4096ULL, 0x474D314FU);
    if (!snap_buf) {
        g_mig_fail_cnt++;
        return;
    }

    for (ULONG ti = 0; ti < target_cnt; ti++) {
        ULONGLONG ep = target_eps[ti];
        ULONGLONG vm_sh = *(volatile ULONGLONG*)(uintptr_t)(ep + 0x410ULL);
        if (vm_sh < 0xFFFF800000000000ULL ||
            !MmIsAddressValid((PVOID)(uintptr_t)(vm_sh + 0x580ULL)) ||
            !MmIsAddressValid((PVOID)(uintptr_t)(vm_sh + 0x7E0ULL))) {
            g_mig_fail_cnt++;
            continue;
        }

        ULONGLONG ranges_va[5];
        ULONGLONG ranges_bytes[5];
        ULONG ranges_charge_off[5];
        ULONG range_cnt = 0;

        ULONGLONG num_vb = *(volatile ULONGLONG*)(uintptr_t)(vm_sh + 1624ULL);
        if (num_vb > 3ULL) num_vb = 3ULL;
        for (ULONGLONG k = 0; k < num_vb; k++) {
            ULONGLONG off = 0x580ULL + k * 0x48ULL;
            ULONGLONG bits = *(volatile ULONGLONG*)(uintptr_t)(vm_sh + off);
            ULONGLONG bva  = *(volatile ULONGLONG*)(uintptr_t)(vm_sh + off + 8ULL);
            if (bits != 0 && ((bva >> 39) & 0x1FFULL) == (ULONGLONG)g_hyper_idx) {
                ranges_va[range_cnt] = bva;
                ranges_bytes[range_cnt] = (bits + 7ULL) >> 3;
                ranges_charge_off[range_cnt] = 1632U;
                range_cnt++;
            }
        }
        for (ULONG pk = 0; pk < 2U; pk++) {
            ULONGLONG off = 0x7C0ULL + (ULONGLONG)pk * 0x10ULL;
            ULONG chg_off = 0x7E8U + pk * 8U;
            ULONGLONG prior_chg = *(volatile ULONGLONG*)(uintptr_t)(vm_sh + (ULONGLONG)chg_off);
            ULONGLONG bits = *(volatile ULONGLONG*)(uintptr_t)(vm_sh + off);
            ULONGLONG bva  = *(volatile ULONGLONG*)(uintptr_t)(vm_sh + off + 8ULL);
            if (prior_chg != 0 && bits != 0 && ((bva >> 39) & 0x1FFULL) == (ULONGLONG)g_hyper_idx) {
                ranges_va[range_cnt] = bva;
                ranges_bytes[range_cnt] = (bits + 7ULL) >> 3;
                ranges_charge_off[range_cnt] = chg_off;
                range_cnt++;
            }
        }

        O1_MIG_PAGE_ITEM pages[O1_MAX_MIG_PAGES];
        ULONG page_cnt = 0;
        for (ULONG r = 0; r < range_cnt && page_cnt < O1_MAX_MIG_PAGES; r++) {
            ULONGLONG start_pg = ranges_va[r] & ~0xFFFULL;
            ULONGLONG end_va = ranges_va[r] + ranges_bytes[r] - 1ULL;
            ULONGLONG end_pg = end_va & ~0xFFFULL;
            if (end_pg < start_pg) continue;
            for (ULONGLONG pva = start_pg; pva <= end_pg && page_cnt < O1_MAX_MIG_PAGES; ) {
                ULONGLONG pde = 0, pte = 0;
                int res = 0;
                if (!O1QueryHyperLeafInCurrentContext(pva, &pde, &pte, &res)) {
                    pva += 0x1000ULL;
                    continue;
                }
                if ((pde & 3ULL) != 3ULL) {
                    ULONGLONG next_2m = (pva + 0x200000ULL) & ~0x1FFFFFULL;
                    if (next_2m <= pva) break;
                    pva = next_2m;
                    continue;
                }
                if (pte != 0) {
                    int dup = 0;
                    for (ULONG d = 0; d < page_cnt; d++) {
                        if (pages[d].va == pva) { dup = 1; break; }
                    }
                    if (!dup) {
                        pages[page_cnt].va = pva;
                        pages[page_cnt].has_data = (ULONG)res;
                        pages[page_cnt].charge_off = ranges_charge_off[r];
                        if (res) {
                            const volatile ULONGLONG* src = (const volatile ULONGLONG*)(uintptr_t)pva;
                            ULONGLONG* dst = (ULONGLONG*)(snap_buf + ((ULONGLONG)page_cnt << 12));
                            for (ULONG q = 0; q < 512U; q++) {
                                dst[q] = src[q];
                            }
                        }
                        page_cnt++;
                    }
                }
                if (pva == end_pg) break;
                pva += 0x1000ULL;
            }
        }

        if (page_cnt == 0) continue;

        __attribute__((aligned(16))) unsigned char apc_state[64];
        for (ULONG z = 0; z < sizeof(apc_state); z++) apc_state[z] = 0;
        KeStackAttachProcess((PVOID)(uintptr_t)ep, apc_state);
        for (ULONG p = 0; p < page_cnt; p++) {
            ULONGLONG charged = 0;
            ULONGLONG pva = pages[p].va;
            NTSTATUS st = fn_make_hyper(pva, pva + 0xFFFULL, &charged);
            if (st >= 0) {
                if (charged != 0) {
                    *(volatile ULONGLONG*)(uintptr_t)(vm_sh + (ULONGLONG)pages[p].charge_off) += charged;
                }
                if (pages[p].has_data) {
                    volatile ULONGLONG* dst = (volatile ULONGLONG*)(uintptr_t)pva;
                    const ULONGLONG* src = (const ULONGLONG*)(snap_buf + ((ULONGLONG)p << 12));
                    for (ULONG q = 0; q < 512U; q++) {
                        dst[q] = src[q];
                    }
                }
                g_mig_page_cnt++;
            } else {
                g_mig_fail_cnt++;
            }
        }
        KeUnstackDetachProcess(apc_state);
        g_mig_proc_cnt++;
    }

    ExFreePoolWithTag(snap_buf, 0x474D314FU);
}
#endif

static const unsigned int g_rch_offsets[10] = {
    0x01000U, 0x02000U, 0x0B000U, 0x0C000U, 0x0D000U,
    0x0E000U, 0x10000U, 0x11000U, 0x12000U, 0x13000U
};

static const unsigned char font5x7[][5] = {
    {0x00,0x00,0x00,0x00,0x00},
    {0x3E,0x51,0x49,0x45,0x3E},
    {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},
    {0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39},
    {0x3C,0x4A,0x49,0x49,0x30},
    {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},
    {0x06,0x49,0x49,0x29,0x1E},
    {0x7E,0x11,0x11,0x11,0x7E},
    {0x7F,0x49,0x49,0x49,0x36},
    {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},
    {0x7F,0x49,0x49,0x49,0x41},
    {0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},
    {0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},
    {0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F},
    {0x7F,0x04,0x08,0x10,0x7F},
    {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},
    {0x3E,0x41,0x51,0x21,0x5E},
    {0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},
    {0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},
    {0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},
    {0x61,0x51,0x49,0x45,0x43},
    {0x00,0x60,0x60,0x00,0x00},
    {0x00,0x36,0x36,0x00,0x00},
    {0x08,0x08,0x08,0x08,0x08},
    {0x40,0x40,0x40,0x40,0x40},
    {0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00},
    {0x20,0x10,0x08,0x04,0x02},
    {0x08,0x08,0x3E,0x08,0x08},
    {0x2A,0x1C,0x7F,0x1C,0x2A}
};

static int glyph_idx(char c) {
    if (c >= 48 && c <= 57) return 1 + (c - 48);
    if (c >= 65 && c <= 90) return 11 + (c - 65);
    if (c >= 97 && c <= 122) return 11 + (c - 97);
    if (c == 46) return 37;
    if (c == 58) return 38;
    if (c == 45) return 39;
    if (c == 95) return 40;
    if (c == 40) return 41;
    if (c == 41) return 42;
    if (c == 47) return 43;
    if (c == 43) return 44;
    if (c == 42) return 45;
    return 0;
}

static void fill_rect(int x, int y, int w, int h, unsigned int color) {
    if (!g_fb) return;
    for (int py = y; py < y + h && py < (int)g_height; py++) {
        if (py < 0) continue;
        volatile unsigned int* row = g_fb + (ULONGLONG)py * g_pitch;
        for (int px = x; px < x + w && px < (int)g_width; px++) {
            if (px >= 0) row[px] = color;
        }
    }
}

static void draw_char(int x, int y, char c, unsigned int fg) {
    if (!g_fb) return;
    int gi = glyph_idx(c);
    for (int col = 0; col < 5; col++) {
        unsigned char bits = font5x7[gi][col];
        for (int row = 0; row < 7; row++) {
            unsigned int color = (bits & (1U << row)) ? fg : 0xFF101018U;
            for (int sy = 0; sy < 2; sy++) {
                int py = y + row * 2 + sy;
                if (py < 0 || py >= (int)g_height) continue;
                volatile unsigned int* dst = g_fb + (ULONGLONG)py * g_pitch;
                for (int sx = 0; sx < 2; sx++) {
                    int px = x + col * 2 + sx;
                    if (px >= 0 && px < (int)g_width) dst[px] = color;
                }
            }
        }
    }
}

static int draw_str(int x, int y, const char* s, unsigned int fg, int max_chars) {
    int count = 0;
    while (*s && count < max_chars && x < (int)g_width - 16) {
        draw_char(x, y, *s++, fg);
        x += 12;
        count++;
    }
    return x;
}

static int draw_u64_dec(int x, int y, ULONGLONG v, unsigned int fg) {
    char buf[24];
    int i = 0;
    if (v == 0) {
        buf[i++] = 48;
    } else {
        char tmp[24];
        int j = 0;
        while (v > 0 && j < 22) {
            tmp[j++] = (char)(48 + (v % 10ULL));
            v /= 10ULL;
        }
        while (j > 0) buf[i++] = tmp[--j];
    }
    buf[i] = 0;
    return draw_str(x, y, buf, fg, 24);
}

static int draw_u64_hex(int x, int y, ULONGLONG v, unsigned int fg) {
    char buf[20];
    buf[0] = 48;
    buf[1] = 88;
    for (int i = 0; i < 8; i++) {
        unsigned int nib = (unsigned int)((v >> ((7 - i) * 4)) & 0xFU);
        buf[2 + i] = (char)(nib < 10 ? (48 + nib) : (65 + (nib - 10)));
    }
    buf[10] = 0;
    return draw_str(x, y, buf, fg, 20);
}

static int draw_hex8(int x, int y, ULONG v, unsigned int fg) {
    char buf[12];
    for (int i = 0; i < 8; i++) {
        unsigned int nib = (unsigned int)((v >> ((7 - i) * 4)) & 0xFU);
        buf[i] = (char)(nib < 10 ? (48 + nib) : (65 + (nib - 10)));
    }
    buf[8] = 0;
    return draw_str(x, y, buf, fg, 10);
}

static int draw_hex4(int x, int y, ULONG v, unsigned int fg) {
    char buf[6];
    for (int i = 0; i < 4; i++) {
        unsigned int nib = (unsigned int)((v >> ((3 - i) * 4)) & 0xFU);
        buf[i] = (char)(nib < 10 ? (48 + nib) : (65 + (nib - 10)));
    }
    buf[4] = 0;
    return draw_str(x, y, buf, fg, 6);
}

static int draw_u8_mode(int x, int y, ULONG v, unsigned int fg) {
    if (v > 0xFFU) return draw_str(x, y, "--", fg, 2);
    static const char hx[] = "0123456789ABCDEF";
    char buf[3];
    buf[0] = hx[(v >> 4) & 0xFU];
    buf[1] = hx[v & 0xFU];
    buf[2] = 0;
    return draw_str(x, y, buf, fg, 2);
}

static int draw_u32_small(int x, int y, ULONG v, unsigned int fg) {
    if (v == 0xFFFFFFFFU) return draw_str(x, y, "--", fg, 2);
    return draw_u64_dec(x, y, v, fg);
}

static int draw_st_short(int x, int y, ULONG st) {
    if (st == 0U) {
        return draw_str(x, y, "OK", 0xFF00FF66U, 4);
    }
    return draw_hex8(x, y, st, 0xFFFF7755U);
}

static int draw_hex64(int x, int y, ULONGLONG v, unsigned int fg) {
    char buf[24];
    buf[0] = 48;
    buf[1] = 88;
    for (int i = 0; i < 16; i++) {
        unsigned int nib = (unsigned int)((v >> ((15 - i) * 4)) & 0xFU);
        buf[2 + i] = (char)(nib < 10 ? (48 + nib) : (65 + (nib - 10)));
    }
    buf[18] = 0;
    return draw_str(x, y, buf, fg, 24);
}

static void DpuFlushFrame(void) {
    if (g_dpu && (hw_at_s1e1r((ULONGLONG)(uintptr_t)(g_dpu + 0x300)) & 1ULL) == 0) {
        volatile unsigned int* scene = (volatile unsigned int*)(g_dpu + 0x300);
        scene[1] |= 1U;
        scene[2] |= 1U;
        __asm__ volatile("dsb sy" : : : "memory");
    }
}

static ULONGLONG strip_pac_kva(ULONGLONG addr) {
    if ((addr & 0x0000800000000000ULL) != 0) {
        return addr | 0xFFFF800000000000ULL;
    }
    return addr;
}

static int read_kernel_u64(ULONGLONG addr, ULONGLONG* value) {
    if (addr < 0xFFFF800000000000ULL) return 0;
    if ((hw_at_s1e1r(addr) & 1ULL) != 0) return 0;
    if ((hw_at_s1e1r(addr + 7ULL) & 1ULL) != 0) return 0;
    *value = *(volatile ULONGLONG*)(uintptr_t)addr;
    return 1;
}

static int read_kernel_u32(ULONGLONG addr, ULONG* value) {
    if (addr < 0xFFFF800000000000ULL) return 0;
    if ((hw_at_s1e1r(addr) & 1ULL) != 0) return 0;
    if ((hw_at_s1e1r(addr + 3ULL) & 1ULL) != 0) return 0;
    *value = *(volatile ULONG*)(uintptr_t)addr;
    return 1;
}

static int draw_mod_sym(int x, int y, ULONGLONG raw_addr, unsigned int fg) {
    ULONGLONG addr = strip_pac_kva(raw_addr);
    if (addr >= g_ntos_base && addr < g_ntos_base + 0x1250000ULL) {
        x = draw_str(x, y, "NTOS+", fg, 8);
        return draw_u64_hex(x, y, addr - g_ntos_base, 0xFFFFFFFFU);
    }
    /* Walk PsLoadedModuleList (RVA 0xD6A7E0) directly so even just-loaded drivers resolve */
    if (g_ntos_base) {
        ULONGLONG head = g_ntos_base + 0xD6A7E0ULL;
        if ((hw_at_s1e1r(head) & 1ULL) == 0) {
            ULONGLONG cur = *(volatile ULONGLONG*)(uintptr_t)head;
            for (int step = 0; step < 256 && cur != 0 && cur != head; step++) {
                if ((hw_at_s1e1r(cur) & 1ULL) != 0 || (hw_at_s1e1r(cur + 0x67ULL) & 1ULL) != 0) break;
                ULONGLONG base = *(volatile ULONGLONG*)(uintptr_t)(cur + 0x30ULL);
                ULONG sz = *(volatile ULONG*)(uintptr_t)(cur + 0x40ULL);
                if (addr >= base && addr < base + (ULONGLONG)sz) {
                    unsigned short len = *(volatile unsigned short*)(uintptr_t)(cur + 0x58ULL);
                    ULONGLONG buf_p = *(volatile ULONGLONG*)(uintptr_t)(cur + 0x60ULL);
                    if (len > 0 && buf_p != 0 && (hw_at_s1e1r(buf_p) & 1ULL) == 0 && (hw_at_s1e1r(buf_p + len - 1ULL) & 1ULL) == 0) {
                        char name[24];
                        int chars = len / 2;
                        if (chars > 20) chars = 20;
                        const volatile unsigned short* ws = (const volatile unsigned short*)(uintptr_t)buf_p;
                        for (int c = 0; c < chars; c++) {
                            unsigned short wc = ws[c];
                            name[c] = (wc < 128U) ? (char)wc : 63;
                        }
                        name[chars] = 0;
                        x = draw_str(x, y, name, fg, 22);
                        x = draw_str(x, y, "+", fg, 2);
                        return draw_u64_hex(x, y, addr - base, 0xFFFFFFFFU);
                    }
                }
                cur = *(volatile ULONGLONG*)(uintptr_t)cur;
            }
        }
    }
    if (g_mod_ready && g_mod_buf && (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_mod_buf) & 1ULL) == 0) {
        RTL_PROCESS_MODULES* mods = (RTL_PROCESS_MODULES*)g_mod_buf;
        ULONG cnt = mods->NumberOfModules;
        if (cnt > 256U) cnt = 256U;
        for (ULONG i = 0; i < cnt; i++) {
            ULONGLONG m_addr = (ULONGLONG)(uintptr_t)&mods->Modules[i];
            if ((hw_at_s1e1r(m_addr) & 1ULL) != 0 || (hw_at_s1e1r(m_addr + sizeof(RTL_PROCESS_MODULE_INFORMATION) - 1ULL) & 1ULL) != 0) {
                break;
            }
            ULONGLONG base = (ULONGLONG)(uintptr_t)mods->Modules[i].ImageBase;
            ULONG sz = mods->Modules[i].ImageSize;
            if (addr >= base && addr < base + (ULONGLONG)sz) {
                unsigned short off = mods->Modules[i].OffsetToFileName;
                if (off < 240U) {
                    const char* fn = (const char*)&mods->Modules[i].FullPathName[off];
                    x = draw_str(x, y, fn, fg, 20);
                    x = draw_str(x, y, "+", fg, 2);
                    return draw_u64_hex(x, y, addr - base, 0xFFFFFFFFU);
                }
            }
        }
    }
    return draw_hex64(x, y, addr, 0xFFFFFFFFU);
}

static void diag_zero(PVOID p, ULONG n) {
    unsigned char* b = (unsigned char*)p;
    for (ULONG i = 0; i < n; i++) b[i] = 0;
}

#define DIAG_USTR(u, lit) do { \
    (u).Length = (unsigned short)(sizeof(lit) - 2); \
    (u).MaximumLength = (unsigned short)sizeof(lit); \
    (u).Buffer = (unsigned short*)(lit); \
} while (0)

static int diag_tail_match_ci(const char* path, const char* want) {
    int plen = 0, wlen = 0;
    while (path[plen]) plen++;
    while (want[wlen]) wlen++;
    if (wlen == 0 || plen < wlen) return 0;
    for (int i = 0; i < wlen; i++) {
        char a = path[plen - wlen + i];
        char b = want[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

static int find_loaded_module(const char* name) {
    if (!g_ntos_base) return 0;
    ULONGLONG head = g_ntos_base + 0xD6A7E0ULL;
    if ((hw_at_s1e1r(head) & 1ULL) != 0) return 0;
    ULONGLONG cur = *(volatile ULONGLONG*)(uintptr_t)head;
    for (int step = 0; step < 512 && cur != 0 && cur != head; step++) {
        if ((hw_at_s1e1r(cur) & 1ULL) != 0 || (hw_at_s1e1r(cur + 0x67ULL) & 1ULL) != 0) break;
        unsigned short len = *(volatile unsigned short*)(uintptr_t)(cur + 0x58ULL);
        ULONGLONG buf_p = *(volatile ULONGLONG*)(uintptr_t)(cur + 0x60ULL);
        if (len > 0 && len < 512 && buf_p != 0 &&
            (hw_at_s1e1r(buf_p) & 1ULL) == 0 &&
            (hw_at_s1e1r(buf_p + len - 1ULL) & 1ULL) == 0) {
            char path[160];
            int chars = len / 2;
            if (chars > 150) chars = 150;
            const volatile unsigned short* ws = (const volatile unsigned short*)(uintptr_t)buf_p;
            for (int c = 0; c < chars; c++) {
                unsigned short wc = ws[c];
                path[c] = (wc > 0 && wc < 128) ? (char)wc : '?';
            }
            path[chars] = 0;
            if (diag_tail_match_ci(path, name)) {
                if (diag_tail_match_ci(name, "storufs.sys")) {
                    ULONGLONG base = *(volatile ULONGLONG*)(uintptr_t)(cur + 0x30ULL);
                    if (base >= 0xFFFF800000000000ULL && (hw_at_s1e1r(base + 0x5DC4ULL) & 1ULL) == 0) {
                        g_ufs_i5dc4 = *(volatile ULONG*)(uintptr_t)(base + 0x5DC4ULL);
                    }
                    if (base >= 0xFFFF800000000000ULL &&
                        (hw_at_s1e1r(base + 0x1524CULL) & 1ULL) == 0 &&
                        (hw_at_s1e1r(base + 0x15274ULL) & 1ULL) == 0) {
                        g_ufs_br0 = *(volatile ULONG*)(uintptr_t)(base + 0x1524CULL);
                        g_ufs_br1 = *(volatile ULONG*)(uintptr_t)(base + 0x15254ULL);
                        g_ufs_br2 = *(volatile ULONG*)(uintptr_t)(base + 0x15260ULL);
                        g_ufs_br3 = *(volatile ULONG*)(uintptr_t)(base + 0x15274ULL);
                    }
                    if (base >= 0xFFFF800000000000ULL &&
                        (hw_at_s1e1r(base + 0x171C0ULL) & 1ULL) == 0 &&
                        (hw_at_s1e1r(base + 0x171DFULL) & 1ULL) == 0) {
                        g_ufs_cw0 = *(volatile ULONG*)(uintptr_t)(base + 0x171C0ULL);
                        g_ufs_cw1 = *(volatile ULONG*)(uintptr_t)(base + 0x171C4ULL);
                        g_ufs_cw2 = *(volatile ULONG*)(uintptr_t)(base + 0x171C8ULL);
                        g_ufs_cw3 = *(volatile ULONG*)(uintptr_t)(base + 0x171CCULL);
                        g_ufs_cw4 = *(volatile ULONG*)(uintptr_t)(base + 0x171D0ULL);
                        g_ufs_cw5 = *(volatile ULONG*)(uintptr_t)(base + 0x171D4ULL);
                        g_ufs_cw6 = *(volatile ULONG*)(uintptr_t)(base + 0x171D8ULL);
                        g_ufs_cw7 = *(volatile ULONG*)(uintptr_t)(base + 0x171DCULL);
                    }
                    if (base >= 0xFFFF800000000000ULL &&
                        (hw_at_s1e1r(base + 0x182B0ULL) & 1ULL) == 0 &&
                        (hw_at_s1e1r(base + 0x182EFULL) & 1ULL) == 0 &&
                        *(volatile ULONG*)(uintptr_t)(base + 0x182B0ULL) == 0x47333756U) {
                        g_ufs_tel_magic    = *(volatile ULONG*)(uintptr_t)(base + 0x182B0ULL);
                        g_ufs_tel_wp_cnt   = *(volatile ULONG*)(uintptr_t)(base + 0x182B4ULL);
                        g_ufs_tel_ill_cnt  = *(volatile ULONG*)(uintptr_t)(base + 0x182B8ULL);
                        g_ufs_tel_wok_cnt  = *(volatile ULONG*)(uintptr_t)(base + 0x182BCULL);
                        g_ufs_tel_wp_lba   = *(volatile ULONGLONG*)(uintptr_t)(base + 0x182C0ULL);
                        g_ufs_tel_wp_blk   = *(volatile ULONG*)(uintptr_t)(base + 0x182C8ULL);
                        g_ufs_tel_wp_len   = *(volatile ULONG*)(uintptr_t)(base + 0x182CCULL);
                        g_ufs_tel_wp_info  = *(volatile ULONG*)(uintptr_t)(base + 0x182D0ULL);
                        g_ufs_tel_ill_info = *(volatile ULONG*)(uintptr_t)(base + 0x182D4ULL);
                        g_ufs_tel_wok_blk  = *(volatile ULONG*)(uintptr_t)(base + 0x182D8ULL);
                        g_ufs_tel_wok_lba  = *(volatile ULONG*)(uintptr_t)(base + 0x182DCULL);
                        g_ufs_tel_wok_len  = *(volatile ULONG*)(uintptr_t)(base + 0x182E0ULL);
                        g_ufs_tel_wok_info = *(volatile ULONG*)(uintptr_t)(base + 0x182E4ULL);
                        g_ufs_tel_bound_start = *(volatile ULONG*)(uintptr_t)(base + 0x182E8ULL);
                        g_ufs_tel_bound_end   = *(volatile ULONG*)(uintptr_t)(base + 0x182ECULL);
                        g_ufs_tel_ms_cnt   = 0;
                    } else if (base >= 0xFFFF800000000000ULL &&
                        (hw_at_s1e1r(base + 0x18300ULL) & 1ULL) == 0 &&
                        (hw_at_s1e1r(base + 0x1832FULL) & 1ULL) == 0 &&
                        *(volatile ULONG*)(uintptr_t)(base + 0x18300ULL) == 0x37463733U) {
                        g_ufs_tel_magic    = *(volatile ULONG*)(uintptr_t)(base + 0x18300ULL);
                        g_ufs_tel_wp_cnt   = *(volatile ULONG*)(uintptr_t)(base + 0x18304ULL);
                        g_ufs_tel_ill_cnt  = *(volatile ULONG*)(uintptr_t)(base + 0x18308ULL);
                        g_ufs_tel_wok_cnt  = *(volatile ULONG*)(uintptr_t)(base + 0x1830CULL);
                        g_ufs_tel_wp_lba   = *(volatile ULONGLONG*)(uintptr_t)(base + 0x18310ULL);
                        g_ufs_tel_wp_blk   = *(volatile ULONG*)(uintptr_t)(base + 0x18318ULL);
                        g_ufs_tel_wp_len   = *(volatile ULONG*)(uintptr_t)(base + 0x1831CULL);
                        g_ufs_tel_wp_info  = *(volatile ULONG*)(uintptr_t)(base + 0x18320ULL);
                        g_ufs_tel_ill_info = *(volatile ULONG*)(uintptr_t)(base + 0x18324ULL);
                        g_ufs_tel_ms_cnt   = *(volatile ULONG*)(uintptr_t)(base + 0x18328ULL);
                        g_ufs_tel_wok_lba  = *(volatile ULONG*)(uintptr_t)(base + 0x1832CULL);
                        g_ufs_tel_wok_blk  = 0;
                        g_ufs_tel_wok_len  = 0;
                        g_ufs_tel_wok_info = 0;
                    }
                }
                return 1;
            }
        }
        cur = *(volatile ULONGLONG*)(uintptr_t)cur;
    }
    return 0;
}

static void diag_query_dword(PVOID hkey, UNICODE_STRING* vn, volatile ULONG* out_st, volatile ULONG* out_val) {
    unsigned char buf[64];
    ULONG ret = 0;
    NTSTATUS st = ZwQueryValueKey(hkey, vn, 2, buf, sizeof(buf), &ret);
    *out_st = (ULONG)st;
    if (st >= 0) {
        KEY_VALUE_PARTIAL_INFORMATION* info = (KEY_VALUE_PARTIAL_INFORMATION*)buf;
        if (info->Type == 4 && info->DataLength >= 4) {
            *out_val = *(ULONG*)info->Data;
        }
    }
}

static void diag_query_string(PVOID hkey, UNICODE_STRING* vn, volatile ULONG* out_st, char* out, int out_cap) {
    unsigned char buf[128];
    ULONG ret = 0;
    NTSTATUS st = ZwQueryValueKey(hkey, vn, 2, buf, sizeof(buf), &ret);
    *out_st = (ULONG)st;
    out[0] = 0;
    if (st >= 0) {
        KEY_VALUE_PARTIAL_INFORMATION* info = (KEY_VALUE_PARTIAL_INFORMATION*)buf;
        if (info->Type == 1 && info->DataLength >= 2) {
            int n = (int)(info->DataLength / 2);
            if (n > out_cap - 1) n = out_cap - 1;
            const unsigned short* ws = (const unsigned short*)info->Data;
            int o = 0;
            for (int i = 0; i < n; i++) {
                unsigned short ch = ws[i];
                if (ch == 0) break;
                if (ch == '\\') out[o++] = '/';
                else out[o++] = (ch >= 32 && ch < 127) ? (char)ch : '?';
            }
            out[o] = 0;
        }
    }
}

static PVOID diag_open_key(UNICODE_STRING* path, volatile ULONG* out_st) {
    OBJECT_ATTRIBUTES oa;
    diag_zero(&oa, sizeof(oa));
    oa.Length = (ULONG)sizeof(oa);
    oa.ObjectName = path;
    oa.Attributes = 0x40;
    PVOID h = 0;
    NTSTATUS st = ZwOpenKey(&h, 0x20019, &oa);
    *out_st = (ULONG)st;
    return (st >= 0) ? h : 0;
}

static ULONG diag_probe_dev(UNICODE_STRING* dev_name) {
    PVOID file_obj = 0, dev_obj = 0;
    NTSTATUS st = IoGetDeviceObjectPointer(dev_name, 0x80, &file_obj, &dev_obj);
    if (st >= 0 && file_obj) ObDereferenceObject(file_obj);
    return (ULONG)st;
}

static void diag_probe_symlink(UNICODE_STRING* link_name, volatile ULONG* out_st, char* out_tgt, int out_cap) {
    OBJECT_ATTRIBUTES oa;
    diag_zero(&oa, sizeof(oa));
    oa.Length = (ULONG)sizeof(oa);
    oa.ObjectName = link_name;
    oa.Attributes = 0x40;
    PVOID h = 0;
    NTSTATUS st = ZwOpenSymbolicLinkObject(&h, 1, &oa);
    *out_st = (ULONG)st;
    out_tgt[0] = '-';
    out_tgt[1] = 0;
    if (st >= 0 && h) {
        unsigned short wbuf[96];
        UNICODE_STRING u;
        u.Length = 0;
        u.MaximumLength = (unsigned short)sizeof(wbuf);
        u.Buffer = wbuf;
        ULONG ret = 0;
        if (ZwQuerySymbolicLinkObject(h, &u, &ret) >= 0 && u.Length >= 2) {
            int n = (int)(u.Length / 2);
            if (n > out_cap - 1) n = out_cap - 1;
            int o = 0;
            for (int i = 0; i < n; i++) {
                unsigned short wc = wbuf[i];
                if (wc == 0) break;
                if (wc == '\\') out_tgt[o++] = '/';
                else out_tgt[o++] = (wc >= 32 && wc < 127) ? (char)wc : '?';
            }
            out_tgt[o] = 0;
        }
        ZwClose(h);
    }
}

static void diag_probe_svc_enum(UNICODE_STRING* enum_key, volatile ULONG* out_st, volatile ULONG* out_cnt, char* out0, int out0_cap) {
    *out_cnt = 0;
    if (out0 && out0_cap >= 2) {
        out0[0] = '-';
        out0[1] = 0;
    }
    PVOID h = diag_open_key(enum_key, out_st);
    if (h) {
        UNICODE_STRING vn;
        volatile ULONG tmp_st = 0;
        DIAG_USTR(vn, L"Count");
        diag_query_dword(h, &vn, &tmp_st, out_cnt);
        if (out0 && out0_cap >= 2) {
            DIAG_USTR(vn, L"0");
            diag_query_string(h, &vn, &tmp_st, out0, out0_cap);
            if (out0[0] == 0) {
                out0[0] = '-';
                out0[1] = 0;
            }
        }
        ZwClose(h);
    }
}

static void DiagThread(PVOID Context) {
    (void)Context;
    for (int round = 1; round <= 12; round++) {
        long long delay = -20000000LL;
        KeDelayExecutionThread(0, 0, &delay);

        ULONG* cfg_info = IoGetConfigurationInformation();
        if (cfg_info) g_diag_io_disk_cnt = cfg_info[0];

        if (g_ufs_mmio) {
            g_ufs_is     = *(volatile ULONG*)(g_ufs_mmio + 0x20U);
            g_ufs_ie     = *(volatile ULONG*)(g_ufs_mmio + 0x24U);
            g_ufs_hcs    = *(volatile ULONG*)(g_ufs_mmio + 0x30U);
            g_ufs_hce    = *(volatile ULONG*)(g_ufs_mmio + 0x34U);
            g_ufs_uecpa  = *(volatile ULONG*)(g_ufs_mmio + 0x38U);
            g_ufs_uecdl  = *(volatile ULONG*)(g_ufs_mmio + 0x3CU);
            g_ufs_uecdme = *(volatile ULONG*)(g_ufs_mmio + 0x48U);
            g_ufs_uba    = *(volatile ULONG*)(g_ufs_mmio + 0x50U);
            g_ufs_ubau   = *(volatile ULONG*)(g_ufs_mmio + 0x54U);
            g_ufs_dbr    = *(volatile ULONG*)(g_ufs_mmio + 0x58U);
            g_ufs_rsr    = *(volatile ULONG*)(g_ufs_mmio + 0x60U);
            g_ufs_tmba   = *(volatile ULONG*)(g_ufs_mmio + 0x70U);
            g_ufs_tmbau  = *(volatile ULONG*)(g_ufs_mmio + 0x74U);
            g_ufs_tmrsr  = *(volatile ULONG*)(g_ufs_mmio + 0x80U);
        }

        UNICODE_STRING u_name;
        DIAG_USTR(u_name, L"\\Device\\RaidPort0");
        g_diag_rp0_st = diag_probe_dev(&u_name);
        DIAG_USTR(u_name, L"\\Device\\Harddisk0\\DR0");
        g_diag_dr0_st = diag_probe_dev(&u_name);
        DIAG_USTR(u_name, L"\\Device\\Harddisk0\\Partition0");
        g_diag_disk0_st = diag_probe_dev(&u_name);
        DIAG_USTR(u_name, L"\\Device\\Harddisk0\\Partition87");
        g_diag_p87_st = diag_probe_dev(&u_name);
        DIAG_USTR(u_name, L"\\Device\\Harddisk0\\Partition88");
        g_diag_p88_st = diag_probe_dev(&u_name);
        DIAG_USTR(u_name, L"\\Device\\HarddiskVolume1");
        g_diag_hv1_st = diag_probe_dev(&u_name);
        DIAG_USTR(u_name, L"\\Device\\HarddiskVolume2");
        g_diag_hv2_st = diag_probe_dev(&u_name);

        DIAG_USTR(u_name, L"\\ArcName\\multi(0)disk(0)rdisk(0)");
        diag_probe_symlink(&u_name, &g_diag_arc0_st, g_diag_arc0_tgt, (int)sizeof(g_diag_arc0_tgt));
        DIAG_USTR(u_name, L"\\ArcName\\multi(0)disk(0)rdisk(0)partition(88)");
        diag_probe_symlink(&u_name, &g_diag_arc88_st, g_diag_arc88_tgt, (int)sizeof(g_diag_arc88_tgt));

        UNICODE_STRING path;
        UNICODE_STRING vn;
        PVOID h;

        DIAG_USTR(path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\storufs\\Enum");
        diag_probe_svc_enum(&path, &g_diag_ufse_st, &g_diag_ufse_cnt, g_diag_ufs_enum0, (int)sizeof(g_diag_ufs_enum0));
        DIAG_USTR(path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\disk\\Enum");
        diag_probe_svc_enum(&path, &g_diag_dske_st, &g_diag_dske_cnt, g_diag_dsk_enum0, (int)sizeof(g_diag_dsk_enum0));
        DIAG_USTR(path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\partmgr\\Enum");
        diag_probe_svc_enum(&path, &g_diag_pmge_st, &g_diag_pmge_cnt, 0, 0);
        DIAG_USTR(path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\volmgr\\Enum");
        diag_probe_svc_enum(&path, &g_diag_vmge_st, &g_diag_vmge_cnt, 0, 0);

        DIAG_USTR(path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Enum\\ACPI\\QCOM24A5\\0");
        g_diag_svc[0] = 0;
        g_diag_cfg_flags = 0xFFFFFFFFU;
        h = diag_open_key(&path, &g_diag_enum_st);
        if (h) {
            DIAG_USTR(vn, L"Service");
            diag_query_string(h, &vn, &g_diag_svc_st, g_diag_svc, (int)sizeof(g_diag_svc));
            DIAG_USTR(vn, L"ConfigFlags");
            diag_query_dword(h, &vn, &g_diag_cfg_st, &g_diag_cfg_flags);
            ZwClose(h);
        } else {
            g_diag_svc_st = 0xFFFFFFFFU;
            g_diag_cfg_st = 0xFFFFFFFFU;
        }

        DIAG_USTR(path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Enum\\ACPI\\QCOM24A5\\0\\Device Parameters");
        g_diag_hs_val = 0xFFFFFFFFU;
        g_diag_ff_val = 0xFFFFFFFFU;
        h = diag_open_key(&path, &g_diag_hs_st);
        if (h) {
            DIAG_USTR(vn, L"HSSeries");
            diag_query_dword(h, &vn, &g_diag_hs_st, &g_diag_hs_val);
            DIAG_USTR(vn, L"FeatureFlags");
            diag_query_dword(h, &vn, &g_diag_ff_st, &g_diag_ff_val);
            ZwClose(h);
        }

        DIAG_USTR(path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\storufs");
        g_diag_group[0] = 0;
        g_diag_start_val = 0xFFFFFFFFU;
        h = diag_open_key(&path, &g_diag_start_st);
        if (h) {
            DIAG_USTR(vn, L"Start");
            diag_query_dword(h, &vn, &g_diag_start_st, &g_diag_start_val);
            DIAG_USTR(vn, L"Group");
            diag_query_string(h, &vn, &g_diag_group_st, g_diag_group, (int)sizeof(g_diag_group));
            ZwClose(h);
        } else {
            g_diag_group_st = 0xFFFFFFFFU;
        }

        DIAG_USTR(path, L"\\Registry\\Machine\\System\\DriverDatabase\\DriverPackages\\storufs.inf_arm64_18a72f47f9ca6027");
        g_diag_sf_val = 0xFFFFFFFFU;
        h = diag_open_key(&path, &g_diag_sf_st);
        if (h) {
            DIAG_USTR(vn, L"StatusFlags");
            diag_query_dword(h, &vn, &g_diag_sf_st, &g_diag_sf_val);
            ZwClose(h);
        }

        g_diag_round = (ULONG)round;
        g_diag_done = 1;
    }
}

static int diag_read_drv_name(ULONGLONG dev_obj, char* out, int out_cap) {
    if (out_cap < 2) return 0;
    out[0] = '?';
    out[1] = 0;
    if (dev_obj < 0xFFFF800000000000ULL) return 0;
    if ((hw_at_s1e1r(dev_obj) & 1ULL) != 0 || (hw_at_s1e1r(dev_obj + 0x0FULL) & 1ULL) != 0) return 0;
    if (*(volatile unsigned short*)(uintptr_t)dev_obj != 3U) return 0;
    ULONGLONG drv = *(volatile ULONGLONG*)(uintptr_t)(dev_obj + 0x08ULL);
    if (drv < 0xFFFF800000000000ULL) return 0;
    if ((hw_at_s1e1r(drv + 0x38ULL) & 1ULL) != 0 || (hw_at_s1e1r(drv + 0x47ULL) & 1ULL) != 0) return 0;
    unsigned short nlen = *(volatile unsigned short*)(uintptr_t)(drv + 0x38ULL);
    ULONGLONG nbuf = *(volatile ULONGLONG*)(uintptr_t)(drv + 0x40ULL);
    if (nlen < 2 || nlen > 128 || nbuf < 0xFFFF800000000000ULL) return 0;
    if ((hw_at_s1e1r(nbuf) & 1ULL) != 0 || (hw_at_s1e1r(nbuf + (ULONGLONG)nlen - 1ULL) & 1ULL) != 0) return 0;
    int chars = nlen / 2;
    int start = 0;
    for (int k = 0; k < chars; k++) {
        if (*(volatile unsigned short*)(uintptr_t)(nbuf + (ULONGLONG)k * 2ULL) == '\\') start = k + 1;
    }
    int o = 0;
    for (int k = start; k < chars && o < out_cap - 1; k++) {
        unsigned short wc = *(volatile unsigned short*)(uintptr_t)(nbuf + (ULONGLONG)k * 2ULL);
        if (wc == 0) break;
        out[o++] = (wc >= 32 && wc < 127) ? (char)wc : '?';
    }
    out[o] = 0;
    return o;
}

static ULONG diag_rw_ioctl(PVOID dev_obj, ULONG code, PVOID out_buf, ULONG out_len) {
    IO_STATUS_BLOCK iosb;
    unsigned char event[128] __attribute__((aligned(16)));
    diag_zero(&iosb, sizeof(iosb));
    diag_zero(event, sizeof(event));
    KeInitializeEvent(event, 0, 0);
    PVOID irp = IoBuildDeviceIoControlRequest(
        code, dev_obj, 0, 0, out_buf, out_len, 0, event, &iosb
    );
    if (!irp) return 0xC000009AU;
    NTSTATUS call_st = IofCallDriver(dev_obj, irp);
    if ((ULONG)call_st == 0x00000103U) {
        KeWaitForSingleObject(event, 0, 0, 0, 0);
    }
    ULONG result = (ULONG)iosb.Status;
    if (result == 0x00000103U || (result == 0U && (long)call_st < 0)) {
        result = (ULONG)call_st;
    }
    return result;
}

static ULONG diag_rw_writable(PVOID dev_obj) {
    return diag_rw_ioctl(dev_obj, 0x00070024U, 0, 0);
}

static ULONG diag_rw_get_attrs(PVOID dev_obj, volatile ULONG* out_attr) {
    DIAG_GET_DISK_ATTRIBUTES da;
    diag_zero(&da, sizeof(da));
    ULONG st = diag_rw_ioctl(dev_obj, 0x000700F0U, &da, (ULONG)sizeof(da));
    if (out_attr) {
        *out_attr = (st == 0U) ? (ULONG)da.Attributes : 0xFFFFFFFFU;
    }
    return st;
}

static void diag_rw_capture_stack(
    PVOID dev_obj,
    volatile ULONG* out_cnt,
    volatile ULONG* out_st,
    char names[RW_STK_MAX][24]
) {
    PVOID base_obj = IoGetDeviceAttachmentBaseRef(dev_obj);
    PVOID cur = base_obj ? base_obj : dev_obj;
    ULONG n = 0;
    while (cur && n < RW_STK_MAX) {
        ULONGLONG addr = (ULONGLONG)(uintptr_t)cur;
        if (addr < 0xFFFF800000000000ULL ||
            (hw_at_s1e1r(addr) & 1ULL) != 0 ||
            (hw_at_s1e1r(addr + 0x3FULL) & 1ULL) != 0 ||
            *(volatile unsigned short*)(uintptr_t)cur != 3U) {
            break;
        }
        char dname[24];
        diag_read_drv_name(addr, dname, 23);
        if (!dname[0]) {
            dname[0] = '?';
            dname[1] = 0;
        }
        for (int k = 0; k < 23; k++) {
            names[n][k] = dname[k];
            if (!dname[k]) break;
        }
        names[n][23] = 0;
        int nlen = 0;
        while (nlen < 23 && names[n][nlen]) nlen++;
        if (nlen > 4 && names[n][nlen - 4] == '.' &&
            (names[n][nlen - 3] == 's' || names[n][nlen - 3] == 'S') &&
            (names[n][nlen - 2] == 'y' || names[n][nlen - 2] == 'Y') &&
            (names[n][nlen - 1] == 's' || names[n][nlen - 1] == 'S')) {
            names[n][nlen - 4] = 0;
        }
        out_st[n] = diag_rw_writable(cur);
        n++;
        cur = *(volatile PVOID*)(uintptr_t)(cur + 0x18ULL);
    }
    if (base_obj) ObDereferenceObject(base_obj);
    *out_cnt = n;
}

static void diag_rw_probe_name(
    const unsigned short* name_chars,
    unsigned short name_bytes,
    volatile ULONG* out_st,
    volatile ULONG* out_gda,
    volatile ULONG* out_attr,
    volatile ULONG* out_flags,
    volatile ULONG* out_chr,
    volatile ULONG* out_stk_cnt,
    volatile ULONG* out_stk_st,
    char out_stk_name[RW_STK_MAX][24]
) {
    UNICODE_STRING un;
    un.Length = name_bytes;
    un.MaximumLength = (unsigned short)(name_bytes + 2);
    un.Buffer = (unsigned short*)name_chars;
    PVOID file_obj = 0;
    PVOID dev_obj = 0;
    NTSTATUS open_st = IoGetDeviceObjectPointer(&un, 0x80, &file_obj, &dev_obj);
    if (open_st < 0 || !file_obj || !dev_obj) {
        if (file_obj) ObDereferenceObject(file_obj);
        return;
    }
    if (out_flags) *out_flags = *(volatile ULONG*)(uintptr_t)((unsigned char*)dev_obj + 0x30U);
    if (out_chr) *out_chr = *(volatile ULONG*)(uintptr_t)((unsigned char*)dev_obj + 0x34U);
    *out_st = diag_rw_writable(dev_obj);
    *out_gda = diag_rw_get_attrs(dev_obj, out_attr);
    if (out_stk_cnt && out_stk_st) {
        diag_rw_capture_stack(dev_obj, out_stk_cnt, out_stk_st, out_stk_name);
    }
    ObDereferenceObject(file_obj);
}

static void RwProbeThread(PVOID Context) {
    (void)Context;
    for (int round = 0; round < 60; round++) {
        long long delay = (round < 20) ? -500000LL : -1000000LL;
        KeDelayExecutionThread(0, 0, &delay);
        diag_rw_probe_name(
            L"\\Device\\Harddisk0\\DR0",
            (unsigned short)(sizeof(L"\\Device\\Harddisk0\\DR0") - 2),
            &g_rw_dr0_st, &g_rw_dr0_gda, &g_rw_dr0_attr,
            0, 0, 0, 0, 0
        );
        diag_rw_probe_name(
            L"\\Device\\Harddisk0\\Partition0",
            (unsigned short)(sizeof(L"\\Device\\Harddisk0\\Partition0") - 2),
            &g_rw_p0_st, &g_rw_p0_gda, &g_rw_p0_attr,
            0, 0, 0, 0, 0
        );
        diag_rw_probe_name(
            L"\\Device\\Harddisk0\\Partition88",
            (unsigned short)(sizeof(L"\\Device\\Harddisk0\\Partition88") - 2),
            &g_rw_p88_st, &g_rw_p88_gda, &g_rw_p88_attr,
            &g_rw_p88_flags, &g_rw_p88_chr,
            &g_rw_p88_stk_cnt, g_rw_p88_stk_st, g_rw_p88_stk_name
        );
        diag_rw_probe_name(
            L"\\Device\\HarddiskVolume1",
            (unsigned short)(sizeof(L"\\Device\\HarddiskVolume1") - 2),
            &g_rw_hv1_st, &g_rw_hv1_gda, &g_rw_hv1_attr,
            0, 0, 0, 0, 0
        );
        diag_rw_probe_name(
            L"\\Device\\HarddiskVolume2",
            (unsigned short)(sizeof(L"\\Device\\HarddiskVolume2") - 2),
            &g_rw_hv2_st, &g_rw_hv2_gda, &g_rw_hv2_attr,
            &g_rw_hv2_flags, &g_rw_hv2_chr,
            &g_rw_hv2_stk_cnt, g_rw_hv2_stk_st, g_rw_hv2_stk_name
        );
    }
}

static void RenderCrashScreen(const char* title, ULONGLONG code, ULONGLONG p1, ULONGLONG p2, ULONGLONG p3, ULONGLONG p4, ULONGLONG lr0, ULONGLONG lr1, ULONGLONG sp_base) {
    if (!g_fb || (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_fb) & 1ULL) != 0) return;

    fill_rect(12, 252, 2550, 340, 0xFF280808U);
    int y = 260;
    int x = draw_str(20, y, title, 0xFFFF5555U, 28);
    x = draw_str(x + 16, y, "CODE:", 0xFFFFEE55U, 8);
    x = draw_u64_hex(x, y, code, 0xFFFFFFFFU);
    x = draw_str(x + 16, y, "P1:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, p1, 0xFFFFFFFFU);
    x = draw_str(x + 16, y, "PROCS:", 0xFF00FF66U, 8);
    x = draw_u64_dec(x, y, g_last_procs, 0xFFFFFFFFU);
    x = draw_str(x + 16, y, "SWP:", 0xFF00FF66U, 8);
    x = draw_u64_dec(x, y, g_swap_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 16, y, "HF:", 0xFF00FF66U, 6);
    x = draw_u64_dec(x, y, g_hf_sync_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "PF:", 0xFF00FF66U, 6);
    x = draw_u64_dec(x, y, g_hf_proc_fix_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "MIG:", 0xFF00FF66U, 6);
    x = draw_u64_dec(x, y, g_mig_proc_cnt, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_u64_dec(x, y, g_mig_page_cnt, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    draw_u64_dec(x, y, g_mig_fail_cnt, 0xFFFFFFFFU);

    y += 24;
    ULONG fault_insn = 0;
    int er_valid = 0;
    ULONGLONG er_cand = p2;
    ULONGLONG ctx_cand = p3;
    ULONGLONG er_flags = 0, er_pc = 0, er_nparams = 0;
    ULONGLONG er_i0 = 0, er_i1 = 0, er_i2 = 0;
    if ((code & 0xFFULL) == 0x7EULL &&
        p3 >= 0xFFFF800000000000ULL &&
        (hw_at_s1e1r(p3) & 1ULL) == 0 &&
        (hw_at_s1e1r(p3 + 0x30ULL) & 1ULL) == 0 &&
        *(volatile ULONG*)(uintptr_t)p3 == (ULONG)(p1 & 0xFFFFFFFFULL)) {
        er_cand = p3;
        ctx_cand = p4;
    }
    if (er_cand >= 0xFFFF800000000000ULL &&
        (hw_at_s1e1r(er_cand) & 1ULL) == 0 &&
        (hw_at_s1e1r(er_cand + 0x30ULL) & 1ULL) == 0 &&
        *(volatile ULONG*)(uintptr_t)er_cand == (ULONG)(p1 & 0xFFFFFFFFULL)) {
        er_valid = 1;
        er_flags = *(volatile ULONG*)(uintptr_t)(er_cand + 0x04ULL);
        er_pc = *(volatile ULONGLONG*)(uintptr_t)(er_cand + 0x10ULL);
        er_nparams = *(volatile ULONG*)(uintptr_t)(er_cand + 0x18ULL);
        er_i0 = *(volatile ULONGLONG*)(uintptr_t)(er_cand + 0x20ULL);
        er_i1 = *(volatile ULONGLONG*)(uintptr_t)(er_cand + 0x28ULL);
        er_i2 = *(volatile ULONGLONG*)(uintptr_t)(er_cand + 0x30ULL);
        if (er_pc != 0 && (hw_at_s1e1r(er_pc) & 1ULL) == 0) {
            fault_insn = *(volatile ULONG*)(uintptr_t)er_pc;
        }
    } else if (p2 != 0 && (hw_at_s1e1r(p2) & 1ULL) == 0) {
        fault_insn = *(volatile ULONG*)(uintptr_t)p2;
    }
    x = draw_str(20, y, "P2:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, p2, 0xFFFFFFFFU);
    if (er_valid) {
        x = draw_str(x + 12, y, "ERPC:", 0xFFFFAA00U, 6);
        x = draw_hex64(x, y, er_pc, 0xFFFFFFFFU);
        x = draw_str(x + 10, y, "INSN:", 0xFFFFAA00U, 6);
        x = draw_u64_hex(x, y, fault_insn, 0xFFFFFFFFU);
        x = draw_str(x + 12, y, "FLG:", 0xFFFFAA00U, 6);
        x = draw_u64_hex(x, y, er_flags, 0xFFFFFFFFU);
    } else {
        x = draw_str(x + 12, y, "(", 0xFFFFAA00U, 2);
        x = draw_mod_sym(x, y, p2, 0xFFFFAA00U);
        x = draw_str(x, y, ") INSN:", 0xFFFFAA00U, 10);
        x = draw_u64_hex(x, y, fault_insn, 0xFFFFFFFFU);
    }
    x = draw_str(x + 16, y, "NTOS:", 0xFF88CCFFU, 8);
    draw_hex64(x, y, g_ntos_base, 0xFFFFFFFFU);

    y += 24;
    ULONGLONG ex_op = er_valid ? er_i0 : 0xFFULL;
    ULONGLONG ex_va = er_valid ? er_i1 : 0;
    ULONGLONG ex_i2 = er_valid ? er_i2 : 0;
    if (!er_valid && p3 >= 0xFFFF800000000000ULL && (hw_at_s1e1r(p3 + 0x28ULL) & 1ULL) == 0) {
        ex_op = *(volatile ULONGLONG*)(uintptr_t)(p3 + 0x20ULL);
        ex_va = *(volatile ULONGLONG*)(uintptr_t)(p3 + 0x28ULL);
        ex_i2 = *(volatile ULONGLONG*)(uintptr_t)(p3 + 0x30ULL);
    }
    ULONGLONG ex_pxe = 0, ex_fix = 0, ex_sys = 0;
    ULONG ex_idx = (ULONG)((ex_va >> 39) & 0x1FFULL);
    if (g_pxe_base && (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_pxe_base) & 1ULL) == 0) ex_pxe = g_pxe_base[ex_idx];
    if (g_fixed_va && (hw_at_s1e1r((ULONGLONG)(uintptr_t)g_fixed_va) & 1ULL) == 0) ex_fix = g_fixed_va[ex_idx];
    if (ex_idx >= 256U) ex_sys = g_orig_fixed_top[ex_idx - 256U];
    x = draw_str(20, y, "I0:", 0xFFFFEE55U, 4);
    x = draw_u64_dec(x, y, ex_op, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "EXVA:", 0xFFFFEE55U, 8);
    x = draw_hex64(x, y, ex_va, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "I2:", 0xFFFFEE55U, 4);
    x = draw_hex64(x, y, ex_i2, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "PXE:", 0xFF66FFCCU, 6);
    x = draw_hex64(x, y, ex_pxe, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "SYS:", 0xFF66FFCCU, 6);
    draw_hex64(x, y, ex_sys, 0xFFFFFFFFU);

    y += 24;
    ULONGLONG ctx_base = er_valid ? ctx_cand : p4;
    ULONGLONG ctx_lr = lr0, ctx_sp = sp_base, ctx_pc = 0;
    ULONGLONG ctx_x0 = 0, ctx_x1 = 0, ctx_x8 = 0, ctx_x9 = 0;
    ULONGLONG ctx_x10 = 0, ctx_x11 = 0, ctx_x13 = 0;
    ULONGLONG ctx_x19 = 0, ctx_x20 = 0, ctx_x21 = 0, ctx_x29 = 0;
    ULONG ctx_spsr = 0;
    if (ctx_base >= 0xFFFF800000000000ULL && read_kernel_u64(ctx_base + 0x108ULL, &ctx_pc)) {
        read_kernel_u32(ctx_base + 0x04ULL, &ctx_spsr);
        read_kernel_u64(ctx_base + 0x08ULL, &ctx_x0);
        read_kernel_u64(ctx_base + 0x10ULL, &ctx_x1);
        read_kernel_u64(ctx_base + 0x48ULL, &ctx_x8);
        read_kernel_u64(ctx_base + 0x50ULL, &ctx_x9);
        read_kernel_u64(ctx_base + 0x58ULL, &ctx_x10);
        read_kernel_u64(ctx_base + 0x60ULL, &ctx_x11);
        read_kernel_u64(ctx_base + 0x70ULL, &ctx_x13);
        read_kernel_u64(ctx_base + 0xA0ULL, &ctx_x19);
        read_kernel_u64(ctx_base + 0xA8ULL, &ctx_x20);
        read_kernel_u64(ctx_base + 0xB0ULL, &ctx_x21);
        read_kernel_u64(ctx_base + 0xF0ULL, &ctx_x29);
        read_kernel_u64(ctx_base + 0xF8ULL, &ctx_lr);
        read_kernel_u64(ctx_base + 0x100ULL, &ctx_sp);
    }
    x = draw_str(20, y, "CTLR:", 0xFF66FFCCU, 8);
    x = draw_mod_sym(x, y, ctx_lr, 0xFF66FFCCU);
    x = draw_str(x + 14, y, "X0:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, ctx_x0, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "X8:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, ctx_x8, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "EPC:", 0xFFFFEE55U, 6);
    x = draw_hex64(x, y, ctx_pc, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "ESP:", 0xFFFFEE55U, 6);
    x = draw_hex64(x, y, ctx_sp, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "SPSR:", 0xFFFFEE55U, 8);
    draw_u64_hex(x, y, ctx_spsr, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "FIXPXE:", 0xFFFFAA88U, 10);
    x = draw_hex64(x, y, ex_fix, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "FIXPA:", 0xFFFFAA88U, 8);
    x = draw_hex64(x, y, g_fixed_pa, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "CURPA:", 0xFFFFEE55U, 8);
    x = draw_hex64(x, y, g_cur_pa, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "TCR:", 0xFFFFAA88U, 6);
    x = draw_hex64(x, y, g_last_tcr, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "LR1:", 0xFFFFAA88U, 6);
    draw_mod_sym(x, y, lr1, 0xFFFFAA88U);

    y += 24;
    x = draw_str(20, y, "SELF:", 0xFF66FFCCU, 6);
    x = draw_hex64(x, y, g_self_orig, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "ATTR:", 0xFF66FFCCU, 6);
    x = draw_hex64(x, y, g_self_attr, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "PIN:", 0xFFFFAA88U, 6);
    x = draw_u64_dec(x, y, g_t1_pin_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "PSV:", 0xFFFFAA88U, 6);
    x = draw_u64_dec(x, y, g_priv_skip_save_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "PRS:", 0xFFFFAA88U, 6);
    x = draw_u64_dec(x, y, g_priv_skip_restore_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "SSY:", 0xFF66FFCCU, 6);
    draw_u64_dec(x, y, g_self_sync_cnt, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "FIDX:", 0xFFFFAA88U, 8);
    x = draw_u64_dec(x, y, g_hf_last_idx, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "CPX:", 0xFF66FFCCU, 6);
    x = draw_hex64(x, y, g_hf_last_cpx, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "FPX:", 0xFF66FFCCU, 6);
    x = draw_hex64(x, y, g_hf_last_fpx, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "HFA:", 0xFFFFAA88U, 6);
    x = draw_u64_dec(x, y, g_hf_all_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "HFX:", 0xFFFFAA88U, 6);
    draw_u64_dec(x, y, g_hf_sync_cnt, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN0 NPA:", 0xFF66FFCCU, 10);
    x = draw_hex64(x, y, g_diag_new_pa, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "T0W:", 0xFF88CCFFU, 5);
    x = draw_hex64(x, y, g_diag_tt0_w, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "T1W:", 0xFF88CCFFU, 5);
    draw_hex64(x, y, g_diag_tt1_w, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN1 T0R:", 0xFFFFEE55U, 10);
    x = draw_hex64(x, y, g_diag_tt0_r, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "T1R:", 0xFFFFEE55U, 5);
    x = draw_hex64(x, y, g_diag_tt1_r, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "N486:", 0xFF88CCFFU, 6);
    draw_hex64(x, y, g_diag_new486, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN2 KVAOK:", 0xFF66FFCCU, 10);
    x = draw_u64_dec(x, y, g_kva_src_ok, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "AM:", 0xFF88CCFFU, 3);
    x = draw_u64_dec(x, y, g_kva_am, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "BM:", 0xFF88CCFFU, 3);
    x = draw_u64_dec(x, y, g_kva_bm, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "SEL:", 0xFF88CCFFU, 4);
    x = draw_u64_dec(x, y, g_kva_sel, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "NAM:", 0xFF88CCFFU, 4);
    x = draw_u64_dec(x, y, g_kva_new_am, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "NBM:", 0xFF88CCFFU, 4);
    draw_u64_dec(x, y, g_kva_new_bm, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN3 SFC:", 0xFF66FFCCU, 8);
    x = draw_hex64(x, y, g_kva_self_cur, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "SFA:", 0xFF88CCFFU, 4);
    x = draw_hex64(x, y, g_kva_self_a, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "SFB:", 0xFF88CCFFU, 4);
    draw_hex64(x, y, g_kva_self_b, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN4 FI:", 0xFF66FFCCU, 7);
    x = draw_u64_dec(x, y, g_kva_fault_idx, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "OK:", 0xFF88CCFFU, 3);
    x = draw_u64_dec(x, y, g_kva_fault_ok, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "CC:", 0xFF88CCFFU, 3);
    x = draw_hex64(x, y, g_kva_fault_cur, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "CA:", 0xFF88CCFFU, 3);
    x = draw_hex64(x, y, g_kva_fault_a, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "CB:", 0xFF88CCFFU, 3);
    draw_hex64(x, y, g_kva_fault_b, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN5 WST C:", 0xFF66FFCCU, 11);
    x = draw_u64_hex(x, y, g_walk_cur_stage, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "F:", 0xFF88CCFFU, 2);
    x = draw_u64_hex(x, y, g_walk_fix_stage, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "CL:", 0xFF88CCFFU, 3);
    x = draw_u64_dec(x, y, g_walk_cur_leaf, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "FL:", 0xFF88CCFFU, 3);
    x = draw_u64_dec(x, y, g_walk_fix_leaf, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "N:", 0xFFFFAA88U, 2);
    x = draw_u64_dec(x, y, g_walk_calls, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "CF:", 0xFFFFAA88U, 3);
    x = draw_u64_dec(x, y, g_walk_cur_fail, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "FF:", 0xFFFFAA88U, 3);
    x = draw_u64_dec(x, y, g_walk_fix_fail, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "RMD:", 0xFFFFAA88U, 4);
    x = draw_u64_dec(x, y, g_walk_root_diff, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "TMD:", 0xFFFFAA88U, 4);
    x = draw_u64_dec(x, y, g_walk_table_diff, 0xFFFFFFFFU);
    x = draw_str(x + 10, y, "PMD:", 0xFFFFAA88U, 4);
    draw_u64_dec(x, y, g_walk_leaf_diff, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN6 RDE C:", 0xFF66FFCCU, 11);
    x = draw_hex64(x, y, g_walk_cur_root, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "F:", 0xFF88CCFFU, 2);
    draw_hex64(x, y, g_walk_fix_root, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN7 L1D C:", 0xFF66FFCCU, 11);
    x = draw_hex64(x, y, g_walk_cur_l1, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "F:", 0xFF88CCFFU, 2);
    draw_hex64(x, y, g_walk_fix_l1, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN8 L2D C:", 0xFF66FFCCU, 11);
    x = draw_hex64(x, y, g_walk_cur_l2, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "F:", 0xFF88CCFFU, 2);
    draw_hex64(x, y, g_walk_fix_l2, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN9 L3D C:", 0xFF66FFCCU, 11);
    x = draw_hex64(x, y, g_walk_cur_l3, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "F:", 0xFF88CCFFU, 2);
    draw_hex64(x, y, g_walk_fix_l3, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN10 PTE C:", 0xFF66FFCCU, 12);
    x = draw_hex64(x, y, g_walk_cur_leaf_desc, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "F:", 0xFF88CCFFU, 2);
    draw_hex64(x, y, g_walk_fix_leaf_desc, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DGN11 PA C:", 0xFF66FFCCU, 11);
    x = draw_hex64(x, y, g_walk_cur_pa, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "F:", 0xFF88CCFFU, 2);
    draw_hex64(x, y, g_walk_fix_pa, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DYN:", 0xFF66FFCCU, 8);
    x = draw_u64_dec(x, y, g_dyn_active, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "DSY:", 0xFFFFAA88U, 6);
    x = draw_u64_dec(x, y, g_dyn_set_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "DRS:", 0xFF66FFCCU, 6);
    x = draw_u64_dec(x, y, g_dyn_restore_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "DMM:", 0xFFFFAA88U, 6);
    x = draw_u64_dec(x, y, g_dyn_stale_restore_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "DBK:", 0xFFFFAA88U, 6);
    draw_u64_dec(x, y, g_dyn_blocked_cnt, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "DLI:", 0xFFFFAA88U, 8);
    x = draw_u64_dec(x, y, g_dyn_last_idx, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "DOLD:", 0xFF66FFCCU, 6);
    x = draw_hex64(x, y, g_dyn_last_old, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "DNEW:", 0xFF66FFCCU, 6);
    x = draw_hex64(x, y, g_dyn_last_new, 0xFFFFFFFFU);
    x = draw_str(x + 12, y, "DOWN:", 0xFF66FFCCU, 6);
    draw_hex64(x, y, g_dyn_last_owner, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "CTX1:", 0xFFFFEE55U, 6);
    x = draw_str(x + 12, y, "X1:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, ctx_x1, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "X9:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, ctx_x9, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "X10:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, ctx_x10, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "X11:", 0xFF88CCFFU, 6);
    draw_hex64(x, y, ctx_x11, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "CTX2:", 0xFFFFEE55U, 6);
    x = draw_str(x + 12, y, "X13:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, ctx_x13, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "X19:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, ctx_x19, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "X20:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, ctx_x20, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "X21:", 0xFF88CCFFU, 6);
    draw_hex64(x, y, ctx_x21, 0xFFFFFFFFU);

    y += 24;
    ULONGLONG m20_00 = 0, m20_08 = 0, m20_10 = 0, m20_18 = 0, m20_20 = 0, m20_28 = 0;
    ULONG m20_24 = 0;
    if (ctx_x20 != 0) {
        read_kernel_u64(ctx_x20 + 0x00ULL, &m20_00);
        read_kernel_u64(ctx_x20 + 0x08ULL, &m20_08);
        read_kernel_u64(ctx_x20 + 0x10ULL, &m20_10);
        read_kernel_u64(ctx_x20 + 0x18ULL, &m20_18);
        read_kernel_u64(ctx_x20 + 0x20ULL, &m20_20);
        read_kernel_u32(ctx_x20 + 0x24ULL, &m20_24);
        read_kernel_u64(ctx_x20 + 0x28ULL, &m20_28);
    }
    x = draw_str(20, y, "M20:", 0xFF66FFCCU, 6);
    x = draw_str(x + 10, y, "+00:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, m20_00, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "+08:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, m20_08, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "+10:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, m20_10, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "+20:", 0xFF88CCFFU, 6);
    draw_hex64(x, y, m20_20, 0xFFFFFFFFU);

    y += 24;
    ULONGLONG m19_10 = 0, m19_80 = 0, m19_88 = 0, m19_90 = 0;
    if (ctx_x19 != 0) {
        read_kernel_u64(ctx_x19 + 0x10ULL, &m19_10);
        read_kernel_u64(ctx_x19 + 0x80ULL, &m19_80);
        read_kernel_u64(ctx_x19 + 0x88ULL, &m19_88);
        read_kernel_u64(ctx_x19 + 0x90ULL, &m19_90);
    }
    x = draw_str(20, y, "M19:", 0xFF66FFCCU, 6);
    x = draw_str(x + 10, y, "+10:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, m19_10, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "+80:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, m19_80, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "+88:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, m19_88, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "+90:", 0xFF88CCFFU, 6);
    draw_hex64(x, y, m19_90, 0xFFFFFFFFU);

    y += 24;
    ULONGLONG pfn_db = 0;
    int pfn_db_ok = 0;
    if (g_ntos_base && read_kernel_u64(g_ntos_base + 0xE09BE8ULL, &pfn_db) &&
        pfn_db >= 0xFFFF800000000000ULL) {
        pfn_db_ok = 1;
    } else {
        pfn_db = 0xFFFFDE0000000000ULL;
    }
    ULONGLONG pfn_delta = ctx_x20 - pfn_db;
    ULONGLONG pfn_idx = 0;
    int pfn_ok = 0;
    if (ctx_x20 >= pfn_db && (pfn_delta % 0x30ULL) == 0) {
        pfn_idx = pfn_delta / 0x30ULL;
        pfn_ok = (pfn_idx < 0x10000000ULL);
    }
    ULONGLONG pfn_flink = m20_10 & 0xFFFFFFFFFULL;
    ULONGLONG pfn_blink = ((m20_10 >> 36) & 0xFFFFFFFULL) << 16;
    pfn_blink |= (m20_24 & 0xFFFFULL);
    int head_match = (m19_88 == ctx_x20);
    int tail_match = (m19_90 == ctx_x20);
    x = draw_str(20, y, "PFD:", 0xFF66FFCCU, 6);
    x = draw_hex64(x, y, pfn_db, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "DBOK:", 0xFF88CCFFU, 6);
    x = draw_u64_dec(x, y, (ULONGLONG)pfn_db_ok, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "IDX:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, pfn_idx, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "POK:", 0xFF88CCFFU, 6);
    draw_u64_dec(x, y, (ULONGLONG)pfn_ok, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "FLK:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, pfn_flink, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "BLK:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, pfn_blink, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "HMT:", 0xFF88CCFFU, 6);
    x = draw_u64_dec(x, y, (ULONGLONG)head_match, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "TMT:", 0xFF88CCFFU, 6);
    draw_u64_dec(x, y, (ULONGLONG)tail_match, 0xFFFFFFFFU);

    y += 24;
    x = draw_str(20, y, "N20:", 0xFF66FFCCU, 6);
    x = draw_str(x + 10, y, "+18:", 0xFF88CCFFU, 6);
    x = draw_hex64(x, y, m20_18, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "+24:", 0xFF88CCFFU, 6);
    x = draw_u64_hex(x, y, (ULONGLONG)m20_24, 0xFFFFFFFFU);
    x = draw_str(x + 14, y, "+28:", 0xFF88CCFFU, 6);
    draw_hex64(x, y, m20_28, 0xFFFFFFFFU);

    y += 24;
    ULONGLONG bt_fp = ctx_x29;
    for (int row = 0; row < 2; row++) {
        if (row != 0) y += 24;
        x = 20;
        for (int col = 0; col < 3; col++) {
            int bt_index = row * 3 + col;
            char bt_label[5] = { 'B', 'T', (char)(48 + bt_index), ':', 0 };
            x = draw_str(x, y, bt_label, 0xFF00FF66U, 4);
            ULONGLONG prev_fp = 0, ret_addr = 0;
            if (!read_kernel_u64(bt_fp, &prev_fp) ||
                !read_kernel_u64(bt_fp + 8ULL, &ret_addr)) {
                draw_str(x + 10, y, "--", 0xFFFF9955U, 2);
                break;
            }
            ret_addr = strip_pac_kva(ret_addr);
            if (ret_addr < 0xFFFFF80000000000ULL || ret_addr >= 0xFFFFF98000000000ULL) {
                draw_str(x + 10, y, "BAD", 0xFFFF5555U, 4);
                break;
            }
            x = draw_mod_sym(x + 10, y, ret_addr, 0xFFFFFFFFU);
            x += 18;
            if (prev_fp <= bt_fp || (prev_fp - bt_fp) > 0x20000ULL) break;
            bt_fp = prev_fp;
        }
    }

    {
        /* Portrait-safe storage, writable-probe, stack and firewall telemetry panel */
        int dy = (int)g_height - 496;
        if (dy < 930) dy = 930;
        int panel_w = (int)g_width - 24;
        if (panel_w > 1416) panel_w = 1416;
        fill_rect(12, dy, panel_w, 472, 0xFF102030U);
        g_diag_vsn_found = 0xFFFFFFFFU;
        g_diag_vsn_10 = 0xFFFFFFFFU;
        g_diag_vsn_4c = 0xFFFFFFFFU;
        g_diag_vsn_178_lo = 0xFFFFFFFFU;
        g_diag_vsn_178_hi = 0xFFFFFFFFU;
        g_diag_p1_flg = 0xFFFFFFFFU;
        g_diag_p1_chr = 0xFFFFFFFFU;
        g_diag_p1_drv[0] = '-'; g_diag_p1_drv[1] = 0;
        g_diag_vsn_low[0] = '-'; g_diag_vsn_low[1] = 0;

        int p1_is_dev = (p1 >= 0xFFFF800000000000ULL &&
                         (hw_at_s1e1r(p1) & 1ULL) == 0 &&
                         (hw_at_s1e1r(p1 + 0x37ULL) & 1ULL) == 0 &&
                         *(volatile unsigned short*)(uintptr_t)p1 == 3U);
        char arc_buf[130];
        int arc_len = 0;
        int arc_ok = 0;
        if (!p1_is_dev &&
            p1 >= 0xFFFF800000000000ULL &&
            (hw_at_s1e1r(p1) & 1ULL) == 0 &&
            (hw_at_s1e1r(p1 + 15ULL) & 1ULL) == 0) {
            unsigned short slen = *(volatile unsigned short*)(uintptr_t)p1;
            unsigned short smax = *(volatile unsigned short*)(uintptr_t)(p1 + 2ULL);
            ULONGLONG sbuf = *(volatile ULONGLONG*)(uintptr_t)(p1 + 8ULL);
            if (slen >= 2 && slen <= 256 && smax >= slen &&
                sbuf >= 0xFFFF800000000000ULL &&
                (hw_at_s1e1r(sbuf) & 1ULL) == 0 &&
                (hw_at_s1e1r(sbuf + (ULONGLONG)slen - 1ULL) & 1ULL) == 0) {
                arc_ok = 1;
                int chars = slen / 2;
                if (chars > 120) chars = 120;
                for (int i = 0; i < chars; i++) {
                    unsigned short wc = *(volatile unsigned short*)(uintptr_t)(sbuf + (ULONGLONG)i * 2ULL);
                    if (wc == 0) break;
                    if (wc == '\\') arc_buf[arc_len++] = '/';
                    else arc_buf[arc_len++] = (wc >= 32 && wc < 127) ? (char)wc : '?';
                }
                arc_buf[arc_len] = 0;
                if (arc_len == 0) arc_ok = 0;
            }
        }
        int ax = draw_str(16, dy + 4, "ARC:", 0xFF88CCFFU, 4);
        if (p1_is_dev) {
            ax = draw_str(16, dy + 4, "DEV F:", 0xFFFFEE55U, 6);
            ULONG p1_flg = *(volatile ULONG*)(uintptr_t)(p1 + 0x30ULL);
            ULONG p1_chr = *(volatile ULONG*)(uintptr_t)(p1 + 0x34ULL);
            g_diag_p1_flg = p1_flg;
            g_diag_p1_chr = p1_chr;
            int sx = ax;
            sx = draw_hex8(sx, dy + 4, p1_flg, 0xFFFFFFFFU);
            sx = draw_str(sx + 6, dy + 4, "C:", 0xFFFFEE55U, 2);
            sx = draw_hex8(sx, dy + 4, p1_chr, 0xFFFFFFFFU);
            sx = draw_str(sx + 6, dy + 4, "STK:", 0xFF66FFCCU, 4);
            ULONGLONG cur_dev = p1;
            for (int depth = 0; depth < 6 && cur_dev >= 0xFFFF800000000000ULL; depth++) {
                if ((hw_at_s1e1r(cur_dev) & 1ULL) != 0 || (hw_at_s1e1r(cur_dev + 0x37ULL) & 1ULL) != 0) break;
                if (*(volatile unsigned short*)(uintptr_t)cur_dev != 3U) break;
                if (depth > 0) sx = draw_str(sx, dy + 4, ">", 0xFF88CCFFU, 1);
                char dname[20];
                diag_read_drv_name(cur_dev, dname, 18);
                if (depth == 0) {
                    int k = 0;
                    while (dname[k] && k < 23) { g_diag_p1_drv[k] = dname[k]; k++; }
                    g_diag_p1_drv[k] = 0;
                }
                int is_vsn = (dname[0] == 'v' && dname[1] == 'o' && dname[2] == 'l' &&
                              dname[3] == 's' && dname[4] == 'n' && dname[5] == 'a' && dname[6] == 'p');
                sx = draw_str(sx, dy + 4, dname, is_vsn ? 0xFFFFEE55U : 0xFFFFFFFFU, 14);
                if (is_vsn && g_diag_vsn_found == 0xFFFFFFFFU) {
                    g_diag_vsn_found = 0;
                    ULONGLONG ext = *(volatile ULONGLONG*)(uintptr_t)(cur_dev + 0x40ULL);
                    if (ext >= 0xFFFF800000000000ULL &&
                        (hw_at_s1e1r(ext) & 1ULL) == 0 &&
                        (hw_at_s1e1r(ext + 0x17FULL) & 1ULL) == 0) {
                        g_diag_vsn_found = 1;
                        g_diag_vsn_10 = *(volatile ULONG*)(uintptr_t)(ext + 0x10ULL);
                        g_diag_vsn_4c = *(volatile ULONG*)(uintptr_t)(ext + 0x4CULL);
                        ULONGLONG e178 = *(volatile ULONGLONG*)(uintptr_t)(ext + 0x178ULL);
                        g_diag_vsn_178_lo = (ULONG)(e178 & 0xFFFFFFFFULL);
                        g_diag_vsn_178_hi = (ULONG)(e178 >> 32);
                        ULONGLONG low = *(volatile ULONGLONG*)(uintptr_t)(ext + 0x20ULL);
                        char lname[20];
                        diag_read_drv_name(low, lname, 18);
                        int k = 0;
                        while (lname[k] && k < 23) { g_diag_vsn_low[k] = lname[k]; k++; }
                        g_diag_vsn_low[k] = 0;
                    }
                }
                cur_dev = *(volatile ULONGLONG*)(uintptr_t)(cur_dev + 0x18ULL);
            }
            if (g_diag_vsn_found == 0xFFFFFFFFU) g_diag_vsn_found = 0;
        } else if (arc_ok) {
            draw_str(ax, dy + 4, arc_buf, 0xFFFFFFFFU, 96);
        } else {
            draw_str(ax, dy + 4, "(P1 NOT DEVICE)", 0xFFFFAA00U, 24);
        }

        int my = dy + 26;
        int mx = 16;
        mx = draw_str(mx, my, "MOD SP:", 0xFF88CCFFU, 7);
        mx = draw_u64_dec(mx, my, find_loaded_module("storport.sys"), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "UFS:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, find_loaded_module("storufs.sys"), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "DSK:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, find_loaded_module("disk.sys"), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "PMG:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, find_loaded_module("partmgr.sys"), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "VMG:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, find_loaded_module("volmgr.sys"), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "VMX:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, find_loaded_module("volmgrx.sys"), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "MNT:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, find_loaded_module("mountmgr.sys"), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "EHC:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, find_loaded_module("EhStorClass.sys"), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "DCNT:", 0xFFFFEE55U, 5);
        if (g_diag_io_disk_cnt == 0xFFFFFFFFU) mx = draw_str(mx, my, "?", 0xFFFFAA00U, 2);
        else mx = draw_u64_dec(mx, my, g_diag_io_disk_cnt, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "RND:", 0xFF66FFCCU, 4);
        draw_u64_dec(mx, my, g_diag_round, 0xFFFFFFFFU);

        my = dy + 48;
        mx = 16;
        mx = draw_str(mx, my, "INIT HCS:", 0xFFFFAA55U, 9);
        mx = draw_hex8(mx, my, g_init_hcs, 0xFFFFFFFFU);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_u64_dec(mx, my, g_init_hce == 0xFFFFFFFFU ? 9ULL : (ULONGLONG)(g_init_hce & 0xFU), 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "UBA:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_init_ubau, 0xFFFFFFFFU);
        mx = draw_str(mx, my, ":", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_init_uba, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "RST:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_init_hss1_rst, 0xFFFFFFFFU);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_init_ufss_rst, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "P:", 0xFFFFEE55U, 2);
        draw_hex8(mx, my, g_ufs_i5dc4, 0xFFFFFFFFU);

        my = dy + 70;
        mx = 16;
        mx = draw_str(mx, my, "UFS0 HCS:", 0xFF66FFCCU, 9);
        mx = draw_hex8(mx, my, g_ufs_hcs, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "HCE:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_ufs_hce, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "IS:", 0xFF88CCFFU, 3);
        mx = draw_hex8(mx, my, g_ufs_is, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "IE:", 0xFF88CCFFU, 3);
        mx = draw_hex8(mx, my, g_ufs_ie, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "DBR:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_ufs_dbr, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "RSR:", 0xFFFFEE55U, 4);
        mx = draw_u64_dec(mx, my, g_ufs_rsr & 0xFU, 0xFFFFFFFFU);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        draw_u64_dec(mx, my, g_ufs_tmrsr & 0xFU, 0xFFFFFFFFU);

        my = dy + 92;
        mx = 16;
        mx = draw_str(mx, my, "UFS1 UBA:", 0xFF66FFCCU, 9);
        mx = draw_hex8(mx, my, g_ufs_ubau, 0xFFFFFFFFU);
        mx = draw_str(mx, my, ":", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_uba, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "TM:", 0xFF88CCFFU, 3);
        mx = draw_hex8(mx, my, g_ufs_tmbau, 0xFFFFFFFFU);
        mx = draw_str(mx, my, ":", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_tmba, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "UEC:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_ufs_uecpa, 0xFFFFFFFFU);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_uecdl, 0xFFFFFFFFU);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        draw_hex8(mx, my, g_ufs_uecdme, 0xFFFFFFFFU);

        my = dy + 114;
        mx = 16;
        mx = draw_str(mx, my, "SCNT UFS:", 0xFFFFEE55U, 9);
        mx = draw_st_short(mx, my, g_diag_ufse_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_u64_dec(mx, my, g_diag_ufse_cnt, 0xFFFFFFFFU);
        mx = draw_str(mx + 10, my, "DSK:", 0xFFFFEE55U, 4);
        mx = draw_st_short(mx, my, g_diag_dske_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_u64_dec(mx, my, g_diag_dske_cnt, 0xFFFFFFFFU);
        mx = draw_str(mx + 10, my, "PMG:", 0xFFFFEE55U, 4);
        mx = draw_st_short(mx, my, g_diag_pmge_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_u64_dec(mx, my, g_diag_pmge_cnt, 0xFFFFFFFFU);
        mx = draw_str(mx + 10, my, "VMG:", 0xFFFFEE55U, 4);
        mx = draw_st_short(mx, my, g_diag_vmge_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        draw_u64_dec(mx, my, g_diag_vmge_cnt, 0xFFFFFFFFU);

        my = dy + 136;
        mx = 16;
        mx = draw_str(mx, my, "SENM U0:", 0xFF88CCFFU, 8);
        mx = draw_str(mx, my, g_diag_ufs_enum0, 0xFFFFFFFFU, 34);
        mx = draw_str(mx + 10, my, "D0:", 0xFF88CCFFU, 3);
        draw_str(mx, my, g_diag_dsk_enum0, 0xFFFFFFFFU, 44);

        my = dy + 158;
        mx = 16;
        mx = draw_str(mx, my, "DEV1 RP0:", 0xFF66FFCCU, 9);
        mx = draw_st_short(mx, my, g_diag_rp0_st);
        mx = draw_str(mx + 10, my, "DR0:", 0xFF88CCFFU, 4);
        mx = draw_st_short(mx, my, g_diag_dr0_st);
        mx = draw_str(mx + 10, my, "P0:", 0xFF88CCFFU, 3);
        mx = draw_st_short(mx, my, g_diag_disk0_st);
        mx = draw_str(mx + 10, my, "P87:", 0xFF88CCFFU, 4);
        mx = draw_st_short(mx, my, g_diag_p87_st);
        mx = draw_str(mx + 10, my, "P88:", 0xFF88CCFFU, 4);
        draw_st_short(mx, my, g_diag_p88_st);

        my = dy + 180;
        mx = 16;
        mx = draw_str(mx, my, "DEV2 HV1:", 0xFF66FFCCU, 9);
        mx = draw_st_short(mx, my, g_diag_hv1_st);
        mx = draw_str(mx + 10, my, "HV2:", 0xFF88CCFFU, 4);
        mx = draw_st_short(mx, my, g_diag_hv2_st);
        mx = draw_str(mx + 10, my, "A0:", 0xFFFFEE55U, 3);
        mx = draw_st_short(mx, my, g_diag_arc0_st);
        mx = draw_str(mx, my, "->", 0xFF88CCFFU, 2);
        mx = draw_str(mx, my, g_diag_arc0_tgt, 0xFFFFFFFFU, 28);
        mx = draw_str(mx + 10, my, "A88:", 0xFFFFEE55U, 4);
        draw_st_short(mx, my, g_diag_arc88_st);

        my = dy + 202;
        mx = 16;
        mx = draw_str(mx, my, "AT88:", 0xFFFFEE55U, 5);
        mx = draw_str(mx, my, g_diag_arc88_tgt, 0xFFFFFFFFU, 32);
        mx = draw_str(mx + 8, my, "CFG:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_diag_cfg_flags, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "FF:", 0xFF88CCFFU, 3);
        mx = draw_hex8(mx, my, g_diag_ff_val, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "HS:", 0xFF88CCFFU, 3);
        mx = draw_u64_dec(mx, my, g_diag_hs_val == 0xFFFFFFFFU ? 99ULL : (ULONGLONG)g_diag_hs_val, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "SF:", 0xFF88CCFFU, 3);
        draw_hex8(mx, my, g_diag_sf_val, 0xFFFFFFFFU);

        my = dy + 224;
        mx = 16;
        if (g_diag_vsn_found == 0xFFFFFFFFU) {
            draw_str(mx, my, "VSN N/A", 0xFFFFEE55U, 24);
        } else {
            mx = draw_str(mx, my, "VSN F:", 0xFFFFEE55U, 6);
            mx = draw_u64_dec(mx, my, g_diag_vsn_found, 0xFFFFFFFFU);
            mx = draw_str(mx + 6, my, "10:", 0xFF88CCFFU, 3);
            mx = draw_hex8(mx, my, g_diag_vsn_10, 0xFFFFFFFFU);
            mx = draw_str(mx + 6, my, "4C:", 0xFF88CCFFU, 3);
            mx = draw_hex8(mx, my, g_diag_vsn_4c, 0xFFFFFFFFU);
            mx = draw_str(mx + 6, my, "178:", 0xFF88CCFFU, 4);
            mx = draw_hex8(mx, my, g_diag_vsn_178_hi, 0xFFFFFFFFU);
            mx = draw_str(mx, my, ":", 0xFF88CCFFU, 1);
            mx = draw_hex8(mx, my, g_diag_vsn_178_lo, 0xFFFFFFFFU);
            mx = draw_str(mx + 6, my, "LOW:", 0xFF88CCFFU, 4);
            draw_str(mx, my, g_diag_vsn_low, 0xFFFFFFFFU, 14);
        }

        my = dy + 246;
        mx = 16;
        int m_vsn = find_loaded_module("volsnap.sys");
        int m_fve = find_loaded_module("fvevol.sys");
        int m_rdb = find_loaded_module("rdyboost.sys");
        int m_ior = find_loaded_module("iorate.sys");
        mx = draw_str(mx, my, "MOD2 P1:", 0xFF66FFCCU, 8);
        mx = draw_str(mx, my, g_diag_p1_drv, 0xFFFFFFFFU, 12);
        mx = draw_str(mx + 6, my, "VSN:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, (ULONGLONG)m_vsn, 0xFFFFFFFFU);
        mx = draw_str(mx + 6, my, "FVE:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, (ULONGLONG)m_fve, 0xFFFFFFFFU);
        mx = draw_str(mx + 6, my, "RDB:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, (ULONGLONG)m_rdb, 0xFFFFFFFFU);
        mx = draw_str(mx + 6, my, "IOR:", 0xFF88CCFFU, 4);
        mx = draw_u64_dec(mx, my, (ULONGLONG)m_ior, 0xFFFFFFFFU);
        mx = draw_str(mx + 6, my, "F:", 0xFFFFEE55U, 2);
        mx = draw_hex8(mx, my, g_diag_p1_flg, 0xFFFFFFFFU);
        mx = draw_str(mx, my, " C:", 0xFFFFEE55U, 3);
        draw_hex8(mx, my, g_diag_p1_chr, 0xFFFFFFFFU);

        my = dy + 268;
        mx = 16;
        mx = draw_str(mx, my, "RW1 D0:", 0xFF88CCFFU, 7);
        mx = draw_st_short(mx, my, g_rw_dr0_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_rw_dr0_attr, 0xFFFFFFFFU);
        mx = draw_str(mx + 6, my, "P0:", 0xFF88CCFFU, 3);
        mx = draw_st_short(mx, my, g_rw_p0_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_rw_p0_attr, 0xFFFFFFFFU);
        mx = draw_str(mx + 6, my, "P88:", 0xFF88CCFFU, 4);
        mx = draw_st_short(mx, my, g_rw_p88_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        draw_hex8(mx, my, g_rw_p88_attr, 0xFFFFFFFFU);

        my = dy + 290;
        mx = 16;
        mx = draw_str(mx, my, "RW2 H1:", 0xFF88CCFFU, 7);
        mx = draw_st_short(mx, my, g_rw_hv1_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_rw_hv1_attr, 0xFFFFFFFFU);
        mx = draw_str(mx + 6, my, "H2:", 0xFF88CCFFU, 3);
        mx = draw_st_short(mx, my, g_rw_hv2_st);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_rw_hv2_attr, 0xFFFFFFFFU);
        mx = draw_str(mx + 6, my, "F2:", 0xFFFFEE55U, 3);
        mx = draw_hex8(mx, my, g_rw_hv2_flags, 0xFFFFFFFFU);
        mx = draw_str(mx + 4, my, "C2:", 0xFFFFEE55U, 3);
        draw_hex8(mx, my, g_rw_hv2_chr, 0xFFFFFFFFU);

        my = dy + 312;
        mx = draw_str(16, my, "STK H2:", 0xFF66FFCCU, 7);
        if (g_rw_hv2_stk_cnt == 0) {
            draw_str(mx, my, "--", 0xFFFFAA00U, 2);
        } else {
            for (ULONG i = 0; i < g_rw_hv2_stk_cnt && i < RW_STK_MAX; i++) {
                if (i) mx = draw_str(mx, my, ">", 0xFF88CCFFU, 1);
                mx = draw_str(mx, my, g_rw_hv2_stk_name[i], 0xFFFFFFFFU, 14);
                mx = draw_str(mx, my, "=", 0xFF88CCFFU, 1);
                mx = draw_st_short(mx, my, g_rw_hv2_stk_st[i]);
            }
        }

        my = dy + 334;
        mx = draw_str(16, my, "STK P88:", 0xFF66FFCCU, 8);
        if (g_rw_p88_stk_cnt == 0) {
            draw_str(mx, my, "--", 0xFFFFAA00U, 2);
        } else {
            for (ULONG i = 0; i < g_rw_p88_stk_cnt && i < RW_STK_MAX; i++) {
                if (i) mx = draw_str(mx, my, ">", 0xFF88CCFFU, 1);
                mx = draw_str(mx, my, g_rw_p88_stk_name[i], 0xFFFFFFFFU, 14);
                mx = draw_str(mx, my, "=", 0xFF88CCFFU, 1);
                mx = draw_st_short(mx, my, g_rw_p88_stk_st[i]);
            }
        }

        my = dy + 356;
        mx = 16;
        mx = draw_str(mx, my, "FW1 M:", 0xFFFFAA55U, 6);
        mx = draw_hex8(mx, my, g_ufs_tel_magic, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "WP:", 0xFFFF5555U, 3);
        mx = draw_u64_dec(mx, my, g_ufs_tel_wp_cnt, g_ufs_tel_wp_cnt ? 0xFFFF5555U : 0xFF00FF66U);
        mx = draw_str(mx + 8, my, "WOK:", 0xFF00FF66U, 4);
        mx = draw_u64_dec(mx, my, g_ufs_tel_wok_cnt, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "IL:", 0xFFFFEE55U, 3);
        mx = draw_u64_dec(mx, my, g_ufs_tel_ill_cnt, 0xFFFFFFFFU);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_tel_ill_info, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "BR:", 0xFF88CCFFU, 3);
        mx = draw_hex8(mx, my, g_ufs_br0, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_br1, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_br2, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        draw_hex8(mx, my, g_ufs_br3, 0xFFFFFF66U);

        my = dy + 378;
        mx = 16;
        mx = draw_str(mx, my, "FW2 WP LBA:", 0xFFFFAA55U, 11);
        mx = draw_hex64(mx, my, g_ufs_tel_wp_lba, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "BLK:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_ufs_tel_wp_blk, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "LEN:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_ufs_tel_wp_len, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "INF:", 0xFFFFEE55U, 4);
        draw_hex8(mx, my, g_ufs_tel_wp_info, 0xFFFFFFFFU);

        my = dy + 400;
        mx = 16;
        mx = draw_str(
            mx, my,
            (g_ufs_tel_wok_cnt == 0) ? "FW3 DBG LBA:" : "FW3 OK LBA:",
            (g_ufs_tel_wok_cnt == 0) ? 0xFFFFAA55U : 0xFF66FFCCU,
            12
        );
        mx = draw_hex8(mx, my, g_ufs_tel_wok_lba, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "BLK:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_ufs_tel_wok_blk, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "LEN:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_ufs_tel_wok_len, 0xFFFFFFFFU);
        mx = draw_str(mx + 8, my, "INF:", 0xFFFFEE55U, 4);
        draw_hex8(mx, my, g_ufs_tel_wok_info, 0xFFFFFFFFU);

        my = dy + 422;
        mx = 16;
        mx = draw_str(mx, my, "CW:", 0xFF88CCFFU, 3);
        mx = draw_hex8(mx, my, g_ufs_cw0, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_cw1, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_cw2, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_cw3, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_cw4, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_cw5, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        mx = draw_hex8(mx, my, g_ufs_cw6, 0xFFFFFF66U);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        draw_hex8(mx, my, g_ufs_cw7, 0xFFFFFF66U);

        my = dy + 444;
        mx = 16;
        mx = draw_str(mx, my, "BND:", 0xFF88CCFFU, 4);
        mx = draw_hex8(mx, my, g_ufs_tel_bound_start, 0xFF66FFCCU);
        mx = draw_str(mx, my, "/", 0xFF88CCFFU, 1);
        draw_hex8(mx, my, g_ufs_tel_bound_end, 0xFF66FFCCU);
    }

    DpuFlushFrame();

    ULONGLONG frq = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frq));
    if (frq < 1000000ULL || frq > 1000000000ULL) frq = 19200000ULL;
    ULONGLONG step = frq / 20ULL;
    for (int i = 0; i < 400; i++) {
        ULONGLONG t0 = 0, t1 = 0;
        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t0));
        do {
            __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t1));
        } while ((t1 - t0) < step);
        DpuFlushFrame();
    }
}

static void DrawUfsHud(int x, int y) {
    x = draw_str(x, y, "UFS S:", 0xFF88CCFFU, 6);
    x = draw_u64_dec(x, y, g_ufs_spd_st, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "K:", 0xFF88CCFFU, 2);
    x = draw_u64_dec(x, y, g_ufs_spd_step, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "P:", 0xFF88CCFFU, 2);
    x = draw_u8_mode(x, y, g_ufs_pre_pwr, 0xFFFFFF66U);
    x = draw_str(x, y, ">", 0xFF88CCFFU, 1);
    x = draw_u8_mode(x, y, g_ufs_post_pwr, 0xFF00FF66U);
    x = draw_str(x + 6, y, "G:", 0xFF88CCFFU, 2);
    x = draw_u32_small(x, y, g_ufs_pre_tx, 0xFFFFFF66U);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_u32_small(x, y, g_ufs_pre_rx, 0xFFFFFF66U);
    x = draw_str(x, y, ">", 0xFF88CCFFU, 1);
    x = draw_u32_small(x, y, g_ufs_post_tx, 0xFF00FF66U);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_u32_small(x, y, g_ufs_post_rx, 0xFF00FF66U);
    x = draw_str(x + 6, y, "L:", 0xFF88CCFFU, 2);
    x = draw_u32_small(x, y, g_ufs_pre_txl, 0xFFFFFF66U);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_u32_small(x, y, g_ufs_pre_rxl, 0xFFFFFF66U);
    x = draw_str(x, y, ">", 0xFF88CCFFU, 1);
    x = draw_u32_small(x, y, g_ufs_post_txl, 0xFF00FF66U);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_u32_small(x, y, g_ufs_post_rxl, 0xFF00FF66U);
    x = draw_str(x + 6, y, "H:", 0xFF88CCFFU, 2);
    x = draw_hex8(x, y, g_ufs_spd_hcs_pre, 0xFFFFFFFFU);
    x = draw_str(x, y, ">", 0xFF88CCFFU, 1);
    draw_hex8(x, y, g_ufs_spd_hcs_post, 0xFFFFFFFFU);
}

static void DrawHudFrame(ULONG procCount, ULONG thrTotal, char procTail[3][20]) {
    if (!g_fb) return;
    fill_rect(48, 136, 1344, 40, 0xFF101018U);
    int x = draw_str(52, 138, "O1V23 T:", 0xFF00FF66U, 9);
    x = draw_u64_dec(x, 138, g_ticks, 0xFFFFFFFFU);
    x = draw_str(x + 8, 138, "P:", 0xFF00FF66U, 2);
    x = draw_u64_dec(x, 138, procCount, 0xFFFFFFFFU);
    x = draw_str(x + 8, 138, "TH:", 0xFF00FF66U, 3);
    x = draw_u64_dec(x, 138, thrTotal, 0xFFFFFFFFU);
    x = draw_str(x + 8, 138, "SW:", 0xFFFFAA00U, 3);
    x = draw_u64_dec(x, 138, g_swap_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, 138, "D334:", 0xFF88CCFFU, 5);
    ULONG d334 = g_dpu ? *(volatile ULONG*)(g_dpu + 0x334U) : 0xFFFFFFFFU;
    x = draw_hex8(x, 138, d334, 0xFFFFFFFFU);
    x = draw_str(x + 8, 138, "L:", 0xFF88CCFFU, 2);
    x = draw_str(x, 138, procTail[0], 0xFF66FFCCU, 12);
    x = draw_str(x, 138, "/", 0xFFFFFFFFU, 1);
    x = draw_str(x, 138, procTail[1], 0xFF66FFCCU, 12);
    x = draw_str(x, 138, "/", 0xFFFFFFFFU, 1);
    draw_str(x, 138, procTail[2], 0xFF66FFCCU, 12);
    DrawUfsHud(52, 158);
    DpuFlushFrame();
}

static void WorkerThread(PVOID Context) {
    (void)Context;
    KeSetPriorityThread(PsGetCurrentThread(), 31);
    long long delay = -5000000LL;
    for (;;) {
        KeDelayExecutionThread(0, 0, &delay);
        if (!g_fb || g_panic_shown) continue;

        ULONG retLen = 0;
        NTSTATUS st = -1;
        if (g_buf) st = ZwQuerySystemInformation(5, g_buf, 262144, &retLen);
        ULONG procCount = 0;
        ULONG thrTotal = 0;
        char procTail[3][20];
        procTail[0][0] = 0;
        procTail[1][0] = 0;
        procTail[2][0] = 0;
        if (g_buf && st >= 0) {
            unsigned char* p = (unsigned char*)g_buf;
            unsigned char* end = p + 262144;
            while (p + sizeof(SYSTEM_PROCESS_INFO_HEAD) <= end) {
                SYSTEM_PROCESS_INFO_HEAD* pi = (SYSTEM_PROCESS_INFO_HEAD*)p;
                if (pi->ImageName.Buffer && pi->ImageName.Length > 0) {
                    for (int k = 0; k < 20; k++) {
                        procTail[0][k] = procTail[1][k];
                        procTail[1][k] = procTail[2][k];
                    }
                    int chars = pi->ImageName.Length / 2;
                    if (chars > 12) chars = 12;
                    int ni = 0;
                    for (int c = 0; c < chars; c++) {
                        unsigned short wc = pi->ImageName.Buffer[c];
                        if (wc == 46) break;
                        procTail[2][ni++] = (wc < 128) ? (char)wc : 63;
                    }
                    procTail[2][ni] = 0;
                }
                procCount++;
                thrTotal += pi->NumberOfThreads;
                if (pi->NextEntryOffset == 0) break;
                p += pi->NextEntryOffset;
            }
        }
        g_last_procs = procCount;
        DrawHudFrame(procCount, thrTotal, procTail);
    }
}

static void DpuDpcRoutine(PVOID Dpc, PVOID DeferredContext, PVOID SysArg1, PVOID SysArg2) {
    (void)Dpc; (void)DeferredContext; (void)SysArg1; (void)SysArg2;
    ++g_ticks;

    if (g_wdt && ((g_ticks & 0x3FU) == 0U)) {
        *(volatile unsigned int*)(g_wdt + 0x0CU) = 0x76U;
    }

    /* The per-process directory is not authoritative for global kernel slots.
     * Only copy valid entries; a zero there must never erase a live global. */
    if (O1_DPC_PAGE_SYNC && g_patch_ready && g_fixed_va) {
        ULONGLONG daif = 0;
        ULONGLONG old_par = 0;
        int changed = 0;
        __asm__ volatile("mrs %0, daif\n\tmsr daifset, #0xf\n\tisb" : "=r"(daif) : : "memory");
        __asm__ volatile("mrs %0, par_el1" : "=r"(old_par));

        for (ULONG i = 0; i < 256U; i++) {
            ULONG idx = 256U + i;
            if (idx == g_self_idx || !is_global_top_idx(idx)) continue;
            if ((g_fixed_va[idx] & 1ULL) == 0 && (g_global_top[i] & 1ULL) != 0) {
                g_fixed_va[idx] = g_global_top[i];
                g_shadow_written[i] = g_global_top[i];
                g_glob_restore_cnt++;
                changed = 1;
            }
        }

        if (g_pxe_base && g_cur_pa != 0) {
            ULONGLONG par_pxe = hw_at_s1e1r((ULONGLONG)(uintptr_t)g_pxe_base);
            if ((par_pxe & 1ULL) == 0) {
                for (ULONG idx = 256U; idx < 512U; idx++) {
                    if (idx == g_self_idx) continue;
                    ULONGLONG v = g_pxe_base[idx];
                    if ((v & 1ULL) == 0) continue;
                    if (is_global_top_idx(idx)) {
                        ULONG i = idx - 256U;
                        if ((g_fixed_va[idx] & 1ULL) == 0 && (g_global_top[i] & 1ULL) == 0) {
                            g_fixed_va[idx] = v;
                            g_shadow_written[i] = v;
                            g_global_top[i] = v;
                            changed = 1;
                        }
                        continue;
                    }
                    if (g_fixed_va[idx] != v) {
                        g_fixed_va[idx] = v;
                        g_shadow_written[idx - 256U] = v;
                        changed = 1;
                    }
                }
            }
        }
        if (changed) {
            __asm__ volatile("dsb ishst\n\ttlbi vmalle1is\n\tdsb ish\n\tisb" : : : "memory");
            g_dpc_sync_cnt++;
        }
        __asm__ volatile("msr par_el1, %0" : : "r"(old_par));
        __asm__ volatile("msr daif, %0\n\tisb" : : "r"(daif) : "memory");
    }

    if (g_dpu) {
        volatile unsigned int* scene = (volatile unsigned int*)(g_dpu + 0x300);
        scene[1] |= 1U;
        scene[2] |= 1U;
    }
}

static void DiscoverFbFromDpu(void) {
    if (!g_dpu) return;
    unsigned int sceneRchEn = *(volatile unsigned int*)(g_dpu + 0x300);
    unsigned int mixerWh = *(volatile unsigned int*)(g_dpu + 0x18004);
    if ((mixerWh & 0xFFFFU) >= 640U && ((mixerWh >> 16) & 0xFFFFU) >= 480U) {
        g_width = mixerWh & 0xFFFFU;
        g_height = (mixerWh >> 16) & 0xFFFFU;
        g_pitch = g_width;
    }
    for (int i = 0; i < 10; i++) {
        if ((sceneRchEn & (1U << i)) == 0) continue;
        volatile unsigned char* rch = g_dpu + g_rch_offsets[i];
        unsigned int mode = *(volatile unsigned int*)(rch + 0x00);
        unsigned int lo = *(volatile unsigned int*)(rch + 0x34);
        unsigned int hi = (*(volatile unsigned int*)(rch + 0x38)) & 0xFFFU;
        ULONGLONG addr = ((ULONGLONG)hi << 32) | (ULONGLONG)lo;
        unsigned int stride = (*(volatile unsigned int*)(rch + 0x4C)) & 0xFFFFU;
        if ((mode & 1U) == 0 && addr >= 0x24200000ULL && addr < 0x34200000ULL &&
            stride >= g_width * 4U && (stride % 4U) == 0) {
            g_fb_phys = addr;
            g_pitch = stride / 4U;
            break;
        }
    }
}

static ULONGLONG ufs_cntpct(void) {
    ULONGLONG v = 0;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
}

static ULONG ufs_cntfrq(void) {
    ULONGLONG f = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    if (f < 1000000ULL || f > 1000000000ULL) f = 19200000ULL;
    return (ULONG)f;
}

static ULONG ufs_rd(ULONG reg_off) {
    return *(volatile ULONG*)(g_ufs_mmio + reg_off);
}

static void ufs_wr(ULONG reg_off, ULONG val) {
    *(volatile ULONG*)(g_ufs_mmio + reg_off) = val;
    __asm__ volatile("dsb sy" : : : "memory");
}

static int ufs_wait_mask(ULONG reg_off, ULONG mask, ULONG want, ULONG timeout_us, ULONG frq) {
    ULONGLONG start = ufs_cntpct();
    ULONGLONG span = (ULONGLONG)(frq / 1000000ULL) * (ULONGLONG)timeout_us;
    ULONGLONG spins = 0;
    if (span < 1000ULL) span = 1000ULL;
    for (;;) {
        if ((ufs_rd(reg_off) & mask) == want) return 1;
        if ((ufs_cntpct() - start) >= span) return 0;
        if (++spins > 100000000ULL) return 0;
        __asm__ volatile("yield" : : : "memory");
    }
}

static int ufs_dme_get(ULONG attr, ULONG* out, ULONG frq) {
    if (!g_ufs_mmio || !out) return 0;
    if ((ufs_rd(O1_UFS_REG_HCE) & 1U) == 0U) return 0;
    if (!ufs_wait_mask(O1_UFS_REG_HCS, 0x8U, 0x8U, 200000U, frq)) return 0;
    ufs_wr(O1_UFS_REG_IS, 0x410U);
    ufs_wr(O1_UFS_REG_ARG1, attr << 16);
    ufs_wr(O1_UFS_REG_ARG2, 0U);
    ufs_wr(O1_UFS_REG_ARG3, 0U);
    ufs_wr(O1_UFS_REG_UICCMD, 0x01U);
    if (!ufs_wait_mask(O1_UFS_REG_IS, 0x400U, 0x400U, 200000U, frq)) return 0;
    ULONG a2 = ufs_rd(O1_UFS_REG_ARG2);
    ULONG a3 = ufs_rd(O1_UFS_REG_ARG3);
    ufs_wr(O1_UFS_REG_IS, 0x400U);
    if ((a2 & 0xFFU) != 0U) return 0;
    *out = a3;
    return 1;
}

static int ufs_dme_set(ULONG attr, ULONG val, ULONG frq) {
    if (!g_ufs_mmio) return 0;
    if ((ufs_rd(O1_UFS_REG_HCE) & 1U) == 0U) return 0;
    if (!ufs_wait_mask(O1_UFS_REG_HCS, 0x8U, 0x8U, 200000U, frq)) return 0;
    ufs_wr(O1_UFS_REG_IS, 0x410U);
    ufs_wr(O1_UFS_REG_ARG1, attr << 16);
    ufs_wr(O1_UFS_REG_ARG2, 0U);
    ufs_wr(O1_UFS_REG_ARG3, val);
    ufs_wr(O1_UFS_REG_UICCMD, 0x02U);
    if (!ufs_wait_mask(O1_UFS_REG_IS, 0x400U, 0x400U, 300000U, frq)) return 0;
    ULONG a2 = ufs_rd(O1_UFS_REG_ARG2);
    ufs_wr(O1_UFS_REG_IS, 0x400U);
    return (a2 & 0xFFU) == 0U;
}

static int ufs_dme_set_pwr(ULONG val, ULONG frq) {
    if (!g_ufs_mmio) return 0;
    if ((ufs_rd(O1_UFS_REG_HCE) & 1U) == 0U) return 0;
    if (!ufs_wait_mask(O1_UFS_REG_HCS, 0x8U, 0x8U, 200000U, frq)) return 0;
    ufs_wr(O1_UFS_REG_IS, 0x410U);
    ufs_wr(O1_UFS_REG_ARG1, O1_UFS_ATTR_PWRMODE << 16);
    ufs_wr(O1_UFS_REG_ARG2, 0U);
    ufs_wr(O1_UFS_REG_ARG3, val);
    ufs_wr(O1_UFS_REG_UICCMD, 0x02U);
    if (!ufs_wait_mask(O1_UFS_REG_IS, 0x400U, 0x400U, 500000U, frq)) return 0;
    if (!ufs_wait_mask(O1_UFS_REG_IS, 0x10U, 0x10U, 1000000U, frq)) return 0;
    ULONG a2 = ufs_rd(O1_UFS_REG_ARG2);
    ULONG hcs = ufs_rd(O1_UFS_REG_HCS);
    ufs_wr(O1_UFS_REG_IS, 0x410U);
    g_ufs_spd_hcs_post = hcs;
    if ((a2 & 0xFFU) != 0U) return 0;
    if ((hcs & 0x700U) != 0x100U) return 0;
    if ((hcs & 1U) == 0U) return 0;
    return 1;
}

static int ufs_read_mode(
    volatile ULONG* pwr, volatile ULONG* tx, volatile ULONG* rx,
    volatile ULONG* txl, volatile ULONG* rxl, volatile ULONG* maxrx, ULONG frq
) {
    ULONG v = 0;
    if (!ufs_dme_get(O1_UFS_ATTR_PWRMODE, &v, frq)) return 0;
    *pwr = v;
    if (!ufs_dme_get(O1_UFS_ATTR_TXGEAR, &v, frq)) return 0;
    *tx = v;
    if (!ufs_dme_get(O1_UFS_ATTR_RXGEAR, &v, frq)) return 0;
    *rx = v;
    if (!ufs_dme_get(O1_UFS_ATTR_TXLANES, &v, frq)) return 0;
    *txl = v;
    if (!ufs_dme_get(O1_UFS_ATTR_RXLANES, &v, frq)) return 0;
    *rxl = v;
    if (maxrx) {
        if (!ufs_dme_get(O1_UFS_ATTR_MAXRXHS, &v, frq)) return 0;
        *maxrx = v;
    }
    return 1;
}

static void UfsEarlySpeedInit(void) {
    ULONG frq, hce, hcs, utrlrsr, utmrlrsr;
    ULONG st = 0;
    ULONG step = 0;
    if (!g_ufs_mmio) {
        g_ufs_spd_st = 8U;
        return;
    }
    frq = ufs_cntfrq();
    hce = ufs_rd(O1_UFS_REG_HCE);
    hcs = ufs_rd(O1_UFS_REG_HCS);
    utrlrsr = ufs_rd(O1_UFS_REG_UTRLRSR);
    utmrlrsr = ufs_rd(O1_UFS_REG_UTMRLRSR);
    g_ufs_spd_hcs_pre = hcs;
    g_ufs_spd_hcs_post = hcs;
    if ((hce & 1U) != 1U || (hcs & 9U) != 9U || utrlrsr != 0U || utmrlrsr != 0U) {
        g_ufs_spd_st = 3U;
        return;
    }
    if (!ufs_read_mode(&g_ufs_pre_pwr, &g_ufs_pre_tx, &g_ufs_pre_rx,
                       &g_ufs_pre_txl, &g_ufs_pre_rxl, &g_ufs_pre_maxrx, frq)) {
        g_ufs_spd_st = 4U;
        g_ufs_spd_hcs_post = ufs_rd(O1_UFS_REG_HCS);
        return;
    }
    if ((g_ufs_pre_pwr & 0x77U) == 0x11U && (g_ufs_pre_tx & 0xFFU) >= 3U) {
        g_ufs_post_pwr = g_ufs_pre_pwr;
        g_ufs_post_tx = g_ufs_pre_tx;
        g_ufs_post_rx = g_ufs_pre_rx;
        g_ufs_post_txl = g_ufs_pre_txl;
        g_ufs_post_rxl = g_ufs_pre_rxl;
        g_ufs_spd_st = 1U;
        return;
    }
    step = 1U;
    g_ufs_spd_step = step;
    if (!ufs_dme_set(O1_UFS_ATTR_TXADAPT, 3U, frq)) st = 5U;
    if (!st) { step = 2U; g_ufs_spd_step = step; if (!ufs_dme_set(O1_UFS_ATTR_RXGEAR, 3U, frq)) st = 5U; }
    if (!st) { step = 3U; g_ufs_spd_step = step; if (!ufs_dme_set(O1_UFS_ATTR_RXLANES, 2U, frq)) st = 5U; }
    if (!st) { step = 4U; g_ufs_spd_step = step; if (!ufs_dme_set(O1_UFS_ATTR_RXTERM, 1U, frq)) st = 5U; }
    if (!st) { step = 5U; g_ufs_spd_step = step; if (!ufs_dme_set(O1_UFS_ATTR_TXGEAR, 3U, frq)) st = 5U; }
    if (!st) { step = 6U; g_ufs_spd_step = step; if (!ufs_dme_set(O1_UFS_ATTR_TXTERM, 1U, frq)) st = 5U; }
    if (!st) { step = 7U; g_ufs_spd_step = step; if (!ufs_dme_set(O1_UFS_ATTR_TXLANES, 2U, frq)) st = 5U; }
    if (!st) { step = 8U; g_ufs_spd_step = step; if (!ufs_dme_set(O1_UFS_ATTR_HSSER, 2U, frq)) st = 5U; }
    if (!st) { step = 9U; g_ufs_spd_step = step; if (!ufs_dme_set_pwr(0x11U, frq)) st = 6U; }
    if (!st) st = 2U;
    g_ufs_spd_st = st;
    g_ufs_spd_hcs_post = ufs_rd(O1_UFS_REG_HCS);
    if (ufs_read_mode(&g_ufs_post_pwr, &g_ufs_post_tx, &g_ufs_post_rx,
                      &g_ufs_post_txl, &g_ufs_post_rxl, (volatile ULONG*)0, frq)) {
        g_ufs_spd_hcs_post = ufs_rd(O1_UFS_REG_HCS);
    } else if (st == 2U) {
        g_ufs_spd_st = 7U;
    }
}

#ifdef O1_V25_TELEMETRY
typedef struct _O1_V25_HW_SNAP {
    ULONG hci_cap;
    ULONG hci_ahit;
    ULONG hci_is;
    ULONG hci_ie;
    ULONG hci_hcs;
    ULONG hci_hce;
    ULONG hci_uecpa;
    ULONG hci_uecdl;
    ULONG hci_utriacr;
    ULONG hci_utrldbr;
    ULONG hci_utrlrsr;
    ULONG hci_hclkdiv;
    ULONG crg_gt0;
    ULONG crg_st0;
    ULONG crg_gt2;
    ULONG crg_st2;
    ULONG crg_rst0;
    ULONG crg_div0;
    ULONG crg_div1;
    ULONG crg_div2;
    ULONG crg_pstat0;
    ULONG crg_pstat1;
    ULONG crg_afs4;
    ULONG crg_afs5;
    ULONG sct_00;
    ULONG sct_08;
    ULONG sct_20;
    ULONG sct_28;
    ULONG sct_60;
} O1_V25_HW_SNAP;

typedef struct _O1_V37J_SNAP {
    ULONG found;
    ULONG magic;
    ULONG init_cnt;
    ULONG linkup_retry_cnt;
    ULONG resetbus_cnt;
    ULONG d3c0_cnt;
    ULONG adapter_ctrl_mask;
    ULONG init_w20;
    ULONG dme_fail_mask;
    ULONG pa_pwrmode;
    ULONG pa_txgear;
    ULONG pa_rxgear;
    ULONG pa_txlanes;
    ULONG pa_rxlanes;
    ULONG pa_hsseries;
    ULONG mmio_hcs;
    ULONG mmio_hce;
    ULONG mmio_ahit;
    ULONG mmio_hclkdiv;
    ULONG mmio_utriacr;
    ULONG mmio_uecpa;
    ULONG mmio_uecdl;
    ULONG mmio_cap;
    ULONG hba_ff;
    ULONG probe_done_cnt;
    ULONG fw_wp_cnt;
    ULONG fw_ill_cnt;
    ULONG fw_wok_cnt;
} O1_V37J_SNAP;

static O1_V25_HW_SNAP g_v25_pre;
static O1_V25_HW_SNAP g_v25_post;
static O1_V37J_SNAP g_v25_storufs;

static void V25DrawBannerStage(const char* stageText, int stageLen) {
    if (!g_fb) return;
    fill_rect(48, 66, 980, 26, 0xFF101018U);
    int x = draw_str(56, 70, "O1DPU V25B TEL WDT:", 0xFF00FF66U, 19);
    x = draw_str(x, 70, g_wdt ? "ON " : "OFF ", g_wdt ? 0xFFFFAA00U : 0xFFFF5555U, g_wdt ? 3 : 4);
    draw_str(x, 70, stageText, 0xFF88CCFFU, stageLen);
}

static void V25SampleHci(O1_V25_HW_SNAP* out) {
    if (!out || !g_ufs_mmio) return;
    out->hci_cap     = *(volatile ULONG*)(g_ufs_mmio + 0x00U);
    out->hci_ahit    = *(volatile ULONG*)(g_ufs_mmio + 0x18U);
    out->hci_is      = *(volatile ULONG*)(g_ufs_mmio + 0x20U);
    out->hci_ie      = *(volatile ULONG*)(g_ufs_mmio + 0x24U);
    out->hci_hcs     = *(volatile ULONG*)(g_ufs_mmio + 0x30U);
    out->hci_hce     = *(volatile ULONG*)(g_ufs_mmio + 0x34U);
    out->hci_uecpa   = *(volatile ULONG*)(g_ufs_mmio + 0x38U);
    out->hci_uecdl   = *(volatile ULONG*)(g_ufs_mmio + 0x3CU);
    out->hci_utriacr = *(volatile ULONG*)(g_ufs_mmio + 0x4CU);
    out->hci_utrldbr = *(volatile ULONG*)(g_ufs_mmio + 0x58U);
    out->hci_utrlrsr = *(volatile ULONG*)(g_ufs_mmio + 0x60U);
    out->hci_hclkdiv = *(volatile ULONG*)(g_ufs_mmio + 0xFCU);
}

static void V25SampleCrg(O1_V25_HW_SNAP* out) {
    if (!out) return;
    volatile unsigned char* crg = (volatile unsigned char*)MmMapIoSpace(0xE1A83000ULL, 0x800ULL, 0);
    if (crg) {
        out->crg_gt0    = *(volatile ULONG*)(crg + 0x008U);
        out->crg_st0    = *(volatile ULONG*)(crg + 0x00CU);
        out->crg_gt2    = *(volatile ULONG*)(crg + 0x018U);
        out->crg_st2    = *(volatile ULONG*)(crg + 0x01CU);
        out->crg_rst0   = *(volatile ULONG*)(crg + 0x028U);
        out->crg_div0   = *(volatile ULONG*)(crg + 0x040U);
        out->crg_div1   = *(volatile ULONG*)(crg + 0x044U);
        out->crg_div2   = *(volatile ULONG*)(crg + 0x048U);
        out->crg_pstat0 = *(volatile ULONG*)(crg + 0x070U);
        out->crg_pstat1 = *(volatile ULONG*)(crg + 0x520U);
        out->crg_afs4   = *(volatile ULONG*)(crg + 0x600U);
        out->crg_afs5   = *(volatile ULONG*)(crg + 0x604U);
        MmUnmapIoSpace((PVOID)crg, 0x800ULL);
    }
}

static void V25SampleSctrl(O1_V25_HW_SNAP* out) {
    if (!out) return;
    volatile unsigned char* sct = (volatile unsigned char*)MmMapIoSpace(0xE1A50000ULL, 0x100ULL, 0);
    if (sct) {
        out->sct_00 = *(volatile ULONG*)(sct + 0x00U);
        out->sct_08 = *(volatile ULONG*)(sct + 0x08U);
        out->sct_20 = *(volatile ULONG*)(sct + 0x20U);
        out->sct_28 = *(volatile ULONG*)(sct + 0x28U);
        out->sct_60 = *(volatile ULONG*)(sct + 0x60U);
        MmUnmapIoSpace((PVOID)sct, 0x100ULL);
    }
}

static void V25SampleHardware(O1_V25_HW_SNAP* out) {
    V25SampleHci(out);
    V25SampleCrg(out);
    V25SampleSctrl(out);
}

static int V25ReadStorufsTelemetry(O1_V37J_SNAP* out) {
    if (!out || !g_mod_buf) return 0;
    ULONG retLen = 0;
    NTSTATUS st = ZwQuerySystemInformation(11U, g_mod_buf, 262144U, &retLen);
    if (st < 0) return 0;
    RTL_PROCESS_MODULES* mods = (RTL_PROCESS_MODULES*)g_mod_buf;
    ULONG n = mods->NumberOfModules;
    if (n > 800U) n = 800U;
    ULONGLONG base = 0;
    for (ULONG i = 0; i < n; i++) {
        char path[256];
        for (int c = 0; c < 255; c++) {
            unsigned char ch = mods->Modules[i].FullPathName[c];
            path[c] = (char)ch;
            if (ch == 0) break;
        }
        path[255] = 0;
        if (diag_tail_match_ci(path, "storufs.sys")) {
            base = (ULONGLONG)(uintptr_t)mods->Modules[i].ImageBase;
            break;
        }
    }
    if (base < 0xFFFF800000000000ULL) {
        out->found = 0;
        return 0;
    }
    out->found = 1;
    ULONGLONG fw_va = base + 0x182B0ULL;
    if (MmIsAddressValid((PVOID)(uintptr_t)fw_va) &&
        MmIsAddressValid((PVOID)(uintptr_t)(fw_va + 0x10ULL)) &&
        (hw_at_s1e1r(fw_va) & 1ULL) == 0) {
        if (*(volatile ULONG*)(uintptr_t)(fw_va + 0x00ULL) == 0x47333756U) {
            out->fw_wp_cnt  = *(volatile ULONG*)(uintptr_t)(fw_va + 0x04ULL);
            out->fw_ill_cnt = *(volatile ULONG*)(uintptr_t)(fw_va + 0x08ULL);
            out->fw_wok_cnt = *(volatile ULONG*)(uintptr_t)(fw_va + 0x0CULL);
        }
    }
    ULONGLONG tel_va = base + 0x18300ULL;
    if (!MmIsAddressValid((PVOID)(uintptr_t)tel_va) ||
        !MmIsAddressValid((PVOID)(uintptr_t)(tel_va + 0x5CULL)) ||
        (hw_at_s1e1r(tel_va) & 1ULL) != 0 ||
        (hw_at_s1e1r(tel_va + 0x5CULL) & 1ULL) != 0) {
        return 0;
    }
    const volatile ULONG* t = (const volatile ULONG*)(uintptr_t)tel_va;
    out->magic             = t[0];
    out->init_cnt          = t[1];
    out->linkup_retry_cnt  = t[2];
    out->resetbus_cnt      = t[3];
    out->d3c0_cnt          = t[4];
    out->adapter_ctrl_mask = t[5];
    out->init_w20          = t[6];
    out->dme_fail_mask     = t[7];
    out->pa_pwrmode        = t[8];
    out->pa_txgear         = t[9];
    out->pa_rxgear         = t[10];
    out->pa_txlanes        = t[11];
    out->pa_rxlanes        = t[12];
    out->pa_hsseries       = t[13];
    out->mmio_hcs          = t[14];
    out->mmio_hce          = t[15];
    out->mmio_ahit         = t[16];
    out->mmio_hclkdiv      = t[17];
    out->mmio_utriacr      = t[18];
    out->mmio_uecpa        = t[19];
    out->mmio_uecdl        = t[20];
    out->mmio_cap          = t[21];
    out->hba_ff            = t[22];
    out->probe_done_cnt    = t[23];
    return (out->magic == 0x4A373356U) ? 1 : 0;
}

static void V25DrawStaticPanel(ULONG passNo) {
    if (!g_fb) return;
    int bx = 48;
    int by = 96;
    int bw = ((int)g_width > 120) ? ((int)g_width - 96) : 1344;
    if (bw > 1344) bw = 1344;
    fill_rect(bx, by, bw, 168, 0xFF101018U);

    int y = by + 6;
    int x = draw_str(bx + 8, y, "V25#", 0xFF00FF66U, 4);
    x = draw_u64_dec(x, y, passNo, 0xFF00FF66U);
    x = draw_str(x + 8, y, "M:", 0xFF88CCFFU, 2);
    x = draw_hex8(x, y, g_v25_storufs.magic, (g_v25_storufs.magic == 0x4A373356U) ? 0xFF00FF66U : 0xFFFF5555U);
    x = draw_str(x + 8, y, "P:", 0xFFFFEE55U, 2);
    x = draw_u8_mode(x, y, g_v25_storufs.pa_pwrmode, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "G:", 0xFFFFEE55U, 2);
    x = draw_u8_mode(x, y, g_v25_storufs.pa_txgear, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_u8_mode(x, y, g_v25_storufs.pa_rxgear, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "L:", 0xFFFFEE55U, 2);
    x = draw_u8_mode(x, y, g_v25_storufs.pa_txlanes, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_u8_mode(x, y, g_v25_storufs.pa_rxlanes, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "HS:", 0xFF88CCFFU, 3);
    x = draw_u8_mode(x, y, g_v25_storufs.pa_hsseries, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "DF:", 0xFF88CCFFU, 3);
    x = draw_u8_mode(x, y, g_v25_storufs.dme_fail_mask, (g_v25_storufs.dme_fail_mask == 0) ? 0xFF00FF66U : 0xFFFF5555U);
    x = draw_str(x + 8, y, "W20:", 0xFF88CCFFU, 4);
    x = draw_hex8(x, y, g_v25_storufs.init_w20, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "FF:", 0xFF88CCFFU, 3);
    draw_hex4(x, y, g_v25_storufs.hba_ff, 0xFFFFFFFFU);

    y += 22;
    x = draw_str(bx + 8, y, "CNT INI:", 0xFF66FFCCU, 8);
    x = draw_u64_dec(x, y, g_v25_storufs.init_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "LKR:", 0xFF66FFCCU, 4);
    x = draw_u64_dec(x, y, g_v25_storufs.linkup_retry_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "RST:", 0xFF66FFCCU, 4);
    x = draw_u64_dec(x, y, g_v25_storufs.resetbus_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "D3C:", 0xFF66FFCCU, 4);
    x = draw_u64_dec(x, y, g_v25_storufs.d3c0_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "ACTL:", 0xFFFFEE55U, 5);
    x = draw_hex8(x, y, g_v25_storufs.adapter_ctrl_mask, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "PRB:", 0xFF88CCFFU, 4);
    x = draw_u64_dec(x, y, g_v25_storufs.probe_done_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "WOK:", 0xFF00FF66U, 4);
    x = draw_u64_dec(x, y, g_v25_storufs.fw_wok_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "WP:", 0xFFFF5555U, 3);
    x = draw_u64_dec(x, y, g_v25_storufs.fw_wp_cnt, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "IL:", 0xFFFFAA00U, 3);
    draw_u64_dec(x, y, g_v25_storufs.fw_ill_cnt, 0xFFFFFFFFU);

    y += 22;
    x = draw_str(bx + 8, y, "INIT HCS:", 0xFFFFAA55U, 9);
    x = draw_hex8(x, y, g_v25_storufs.mmio_hcs, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "HCE:", 0xFF88CCFFU, 4);
    x = draw_hex4(x, y, g_v25_storufs.mmio_hce, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "AH:", 0xFF88CCFFU, 3);
    x = draw_hex8(x, y, g_v25_storufs.mmio_ahit, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "HCLK:", 0xFFFFEE55U, 5);
    x = draw_hex4(x, y, g_v25_storufs.mmio_hclkdiv, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "UTR:", 0xFF88CCFFU, 4);
    x = draw_hex8(x, y, g_v25_storufs.mmio_utriacr, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "UEC:", 0xFF88CCFFU, 4);
    x = draw_hex8(x, y, g_v25_storufs.mmio_uecpa, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    draw_hex8(x, y, g_v25_storufs.mmio_uecdl, 0xFFFFFFFFU);

    y += 22;
    x = draw_str(bx + 8, y, "HCI HCS:", 0xFF66FFCCU, 8);
    x = draw_hex8(x, y, g_v25_pre.hci_hcs, 0xFFFFFFFFU);
    x = draw_str(x, y, ">", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_post.hci_hcs, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "HCLK:", 0xFFFFEE55U, 5);
    x = draw_hex4(x, y, g_v25_pre.hci_hclkdiv, 0xFFFFFFFFU);
    x = draw_str(x, y, ">", 0xFF88CCFFU, 1);
    x = draw_hex4(x, y, g_v25_post.hci_hclkdiv, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "AH:", 0xFF88CCFFU, 3);
    x = draw_hex8(x, y, g_v25_post.hci_ahit, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "IE:", 0xFF88CCFFU, 3);
    x = draw_hex8(x, y, g_v25_post.hci_ie, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "UEC:", 0xFF88CCFFU, 4);
    x = draw_hex8(x, y, g_v25_post.hci_uecpa, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    draw_hex8(x, y, g_v25_post.hci_uecdl, 0xFFFFFFFFU);

    y += 22;
    x = draw_str(bx + 8, y, "DIV PRE:", 0xFFFFAA55U, 8);
    x = draw_hex8(x, y, g_v25_pre.crg_div0, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_pre.crg_div1, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_pre.crg_div2, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "PST:", 0xFF66FFCCU, 4);
    x = draw_hex8(x, y, g_v25_post.crg_div0, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_post.crg_div1, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_post.crg_div2, 0xFFFFFFFFU);
    x = draw_str(x + 8, y, "ST0:", 0xFF88CCFFU, 4);
    x = draw_hex8(x, y, g_v25_post.crg_st0, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "ST2:", 0xFF88CCFFU, 4);
    draw_hex8(x, y, g_v25_post.crg_st2, 0xFFFFFFFFU);

    y += 22;
    x = draw_str(bx + 8, y, "CRG PS0/1:", 0xFFFFAA55U, 10);
    x = draw_hex8(x, y, g_v25_pre.crg_pstat0, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex4(x, y, g_v25_pre.crg_pstat1, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "PST:", 0xFF66FFCCU, 4);
    x = draw_hex8(x, y, g_v25_post.crg_pstat0, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex4(x, y, g_v25_post.crg_pstat1, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "A45:", 0xFF88CCFFU, 4);
    x = draw_hex4(x, y, g_v25_post.crg_afs4, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex4(x, y, g_v25_post.crg_afs5, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "R0:", 0xFF88CCFFU, 3);
    x = draw_hex8(x, y, g_v25_post.crg_rst0, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "G0:", 0xFF88CCFFU, 3);
    draw_hex8(x, y, g_v25_post.crg_gt0, 0xFFFFFFFFU);

    y += 22;
    x = draw_str(bx + 8, y, "SCT PRE:", 0xFFFFAA55U, 8);
    x = draw_hex8(x, y, g_v25_pre.sct_00, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_pre.sct_20, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_pre.sct_28, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "PST:", 0xFF66FFCCU, 4);
    x = draw_hex8(x, y, g_v25_post.sct_00, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_post.sct_20, 0xFFFFFFFFU);
    x = draw_str(x, y, "/", 0xFF88CCFFU, 1);
    x = draw_hex8(x, y, g_v25_post.sct_28, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "S60:", 0xFF88CCFFU, 4);
    x = draw_hex8(x, y, g_v25_post.sct_60, 0xFFFFFFFFU);
    x = draw_str(x + 6, y, "B:", 0xFF88CCFFU, 2);
    draw_u64_dec(x, y, g_v25_storufs.found, 0xFF00FF66U);
}

static void V25OneShotTelemetryThread(PVOID Ctx) {
    (void)Ctx;
    KeSetPriorityThread(PsGetCurrentThread(), 8);
    long long iv150ms = -1500000LL;
    long long iv50ms  = -500000LL;
    long long iv15 = -150000000LL;
    long long iv5  = -50000000LL;
    long long iv20 = -200000000LL;

    KeDelayExecutionThread(0, 0, &iv150ms);
    V25DrawBannerStage("[S1:HCI]", 8);
    KeDelayExecutionThread(0, 0, &iv50ms);
    V25SampleHci(&g_v25_pre);

    V25DrawBannerStage("[S2:CRG]", 8);
    KeDelayExecutionThread(0, 0, &iv50ms);
    V25SampleCrg(&g_v25_pre);

    V25DrawBannerStage("[S3:SCT]", 8);
    KeDelayExecutionThread(0, 0, &iv50ms);
    V25SampleSctrl(&g_v25_pre);

    V25DrawBannerStage("[S4:WAIT 15S]", 13);
    KeDelayExecutionThread(0, 0, &iv15);
    for (int retry = 0; retry < 3; retry++) {
        if (V25ReadStorufsTelemetry(&g_v25_storufs)) break;
        KeDelayExecutionThread(0, 0, &iv5);
    }
    V25SampleHardware(&g_v25_post);
    V25DrawStaticPanel(1U);
    V25DrawBannerStage("[P1 DONE, WAIT 20S]", 19);

    KeDelayExecutionThread(0, 0, &iv20);
    V25ReadStorufsTelemetry(&g_v25_storufs);
    V25SampleHardware(&g_v25_post);
    V25DrawStaticPanel(2U);
    V25DrawBannerStage("[P2 DONE]", 9);
}
#endif

NTSTATUS DriverEntry(PVOID DriverObject, PUNICODE_STRING RegistryPath) {
    (void)DriverObject; (void)RegistryPath;
    g_dpu = (volatile unsigned char*)MmMapIoSpace(0xE7000000ULL, 0x20000ULL, 0);
    if (!g_dpu) return (NTSTATUS)0xC0000001L;
    g_wdt = (volatile unsigned char*)MmMapIoSpace(0x0EC00C000ULL, 0x1000ULL, 0);
    g_ufs_mmio = (volatile unsigned char*)MmMapIoSpace(0xE1A40000ULL, 0x1000ULL, 0);
    if (g_ufs_mmio) {
        g_init_hcs  = *(volatile ULONG*)(g_ufs_mmio + 0x30U);
        g_init_hce  = *(volatile ULONG*)(g_ufs_mmio + 0x34U);
        g_init_uba  = *(volatile ULONG*)(g_ufs_mmio + 0x50U);
        g_init_ubau = *(volatile ULONG*)(g_ufs_mmio + 0x54U);
    }
    {
        volatile unsigned char* ufss = (volatile unsigned char*)MmMapIoSpace(0xE1A50000ULL, 0x100ULL, 0);
        if (ufss) {
            g_init_ufss_rst = *(volatile ULONG*)(ufss + 0x08U);
            MmUnmapIoSpace((PVOID)ufss, 0x100ULL);
        }
        volatile unsigned char* hss1 = (volatile unsigned char*)MmMapIoSpace(0xE1A83000ULL, 0x100ULL, 0);
        if (hss1) {
            g_init_hss1_rst = *(volatile ULONG*)(hss1 + 0x28U);
            MmUnmapIoSpace((PVOID)hss1, 0x100ULL);
        }
    }

    DiscoverFbFromDpu();
    ULONGLONG fbSize = (ULONGLONG)g_pitch * (ULONGLONG)g_height * 4ULL;
    g_fb = (volatile unsigned int*)MmMapIoSpace(g_fb_phys, fbSize, 0);
    g_buf = ExAllocatePool2(0x40ULL, 262144ULL, 0x5550444FU);
    g_mod_buf = ExAllocatePool2(0x40ULL, 262144ULL, 0x4D555044U);

#ifndef O1_DISABLE_KERNEL_PATCH
    InitTtbr1LockBypass();
#ifdef O1_V27_CLEAN_PRIV
    MigratePreBootProcessHyperSpace();
#endif
#endif

    KeInitializeDpc(g_dpc, (PVOID)DpuDpcRoutine, 0);
    KeInitializeTimer(g_timer);
    KeSetTimerEx(g_timer, -100000LL, 16, g_dpc);

#ifdef O1_REGISTER_DRVSVC
    {
        static const unsigned short kSvcPath[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\O1DrvSvc";
        static const unsigned short kValType[] = L"Type";
        static const unsigned short kValStart[] = L"Start";
        static const unsigned short kValErr[] = L"ErrorControl";
        static const unsigned short kValImg[] = L"ImagePath";
        static const unsigned short kValObj[] = L"ObjectName";
        static const unsigned short kValDisp[] = L"DisplayName";
        static const unsigned short kImgData[] = L"\\SystemRoot\\System32\\o1drvsvc.exe";
        static const unsigned short kObjData[] = L"LocalSystem";
        static const unsigned short kDispData[] = L"XRING O1 P0 Driver Auto-Installer";
        UNICODE_STRING usPath = { (unsigned short)(sizeof(kSvcPath) - 2), (unsigned short)sizeof(kSvcPath), (unsigned short*)kSvcPath };
        OBJECT_ATTRIBUTES oa = { sizeof(OBJECT_ATTRIBUTES), 0, 0, &usPath, 0x00000240U, 0, 0, 0 };
        PVOID hKey = 0;
        ULONG disp = 0;
        if (ZwCreateKey(&hKey, 0x000F003FU, &oa, 0, 0, 0, &disp) >= 0 && hKey) {
            ULONG vType = 0x10U, vStart = 2U, vErr = 1U;
            UNICODE_STRING u1 = { (unsigned short)(sizeof(kValType) - 2), (unsigned short)sizeof(kValType), (unsigned short*)kValType };
            UNICODE_STRING u2 = { (unsigned short)(sizeof(kValStart) - 2), (unsigned short)sizeof(kValStart), (unsigned short*)kValStart };
            UNICODE_STRING u3 = { (unsigned short)(sizeof(kValErr) - 2), (unsigned short)sizeof(kValErr), (unsigned short*)kValErr };
            UNICODE_STRING u4 = { (unsigned short)(sizeof(kValImg) - 2), (unsigned short)sizeof(kValImg), (unsigned short*)kValImg };
            UNICODE_STRING u5 = { (unsigned short)(sizeof(kValObj) - 2), (unsigned short)sizeof(kValObj), (unsigned short*)kValObj };
            UNICODE_STRING u6 = { (unsigned short)(sizeof(kValDisp) - 2), (unsigned short)sizeof(kValDisp), (unsigned short*)kValDisp };
            ZwSetValueKey(hKey, &u1, 0, 4U, &vType, sizeof(vType));
            ZwSetValueKey(hKey, &u2, 0, 4U, &vStart, sizeof(vStart));
            ZwSetValueKey(hKey, &u3, 0, 4U, &vErr, sizeof(vErr));
            ZwSetValueKey(hKey, &u4, 0, 2U, (PVOID)kImgData, sizeof(kImgData));
            ZwSetValueKey(hKey, &u5, 0, 1U, (PVOID)kObjData, sizeof(kObjData));
            ZwSetValueKey(hKey, &u6, 0, 1U, (PVOID)kDispData, sizeof(kDispData));
            ZwClose(hKey);
        }
    }
#endif

#ifdef O1_V25_TELEMETRY
    V25DrawBannerStage("[S0:BOOT]", 9);
    {
        PVOID hThread = 0;
        if (PsCreateSystemThread(&hThread, 0x001F03FFU, 0, 0, 0, (PVOID)V25OneShotTelemetryThread, 0) >= 0 && hThread) {
            ZwClose(hThread);
        }
    }
#else
    if (g_fb) {
        fill_rect(48, 66, 620, 26, 0xFF101018U);
#ifdef O1_DISABLE_KERNEL_PATCH
#ifdef O1_REGISTER_DRVSVC
        int x = draw_str(56, 70, "O1DPU V30 P0  WDT: ", 0xFF00FFFFU, 19);
#else
        int x = draw_str(56, 70, "O1DPU V29 SMP WDT: ", 0xFF00FFFFU, 19);
#endif
#else
        int x = draw_str(56, 70, "O1DPU V28 PRIV WDT:", 0xFF00FF66U, 19);
#endif
        draw_str(x, 70, g_wdt ? "FEED ON" : "FEED OFF", 0xFFFFAA00U, 8);
    }
#endif

    return 0;
}

__declspec(dllexport) PVOID g_reloc_anchor = (PVOID)&DriverEntry;
