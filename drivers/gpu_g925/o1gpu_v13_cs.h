/*
 * o1gpu_v13_cs.h - Mali Arch v13 (Immortalis-G925 MC16 / 5th-Gen Valhall)
 *                  CSF Compute/Fragment Command Encoders & Assembled Valhall Shaders
 *
 * Every opcode, bitfield, and Valhall instruction is bit-verified against upstream
 * Mesa src/panfrost/genxml/v13.xml and src/panfrost/compiler/bifrost/valhall/{ISA.xml,asm.py}.
 *
 * Pure C11 freestanding (0-SIMD, 0-CRT, host-TDD testable).
 */

#ifndef O1GPU_V13_CS_H
#define O1GPU_V13_CS_H

#include <stdint.h>
#include "XringMaliCsfRegs.h"
#include "XringMaliCsfCore.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Mali Arch v13 CS Opcodes (v13.xml: enum CS Opcode) ---- */
#define O1G_V13_CS_OP_RUN_COMPUTE           4U
#define O1G_V13_CS_OP_RUN_FRAGMENT          7U
#define O1G_V13_CS_OP_RUN_FULLSCREEN        8U
#define O1G_V13_CS_OP_FINISH_TILING         9U
#define O1G_V13_CS_OP_FINISH_FRAGMENT       11U
#define O1G_V13_CS_OP_RUN_IDVS2             12U
#define O1G_V13_CS_OP_SET_SB_ENTRY          23U
#define O1G_V13_CS_OP_REQ_RESOURCE          34U

/* ---- Mali Arch v13 Compute SR Registers (v13.xml: enum COMPUTE SR) ---- */
#define O1G_V13_SR_COMPUTE_SRT_0            0U   /* 64-bit r0:r1 */
#define O1G_V13_SR_COMPUTE_FAU_0            8U   /* 64-bit r8:r9 ([55:0]=va, [63:56]=fau_slots_64b) */
#define O1G_V13_SR_COMPUTE_SPD_0            16U  /* 64-bit r16:r17 */
#define O1G_V13_SR_COMPUTE_TSD_0            24U  /* 64-bit r24:r25 */
#define O1G_V13_SR_COMPUTE_GLOBAL_ATTR_OFF  32U  /* r32 */
#define O1G_V13_SR_COMPUTE_WG_SIZE          33U  /* r33 */
#define O1G_V13_SR_COMPUTE_JOB_OFFSET_X     34U  /* r34 */
#define O1G_V13_SR_COMPUTE_JOB_OFFSET_Y     35U  /* r35 */
#define O1G_V13_SR_COMPUTE_JOB_OFFSET_Z     36U  /* r36 */
#define O1G_V13_SR_COMPUTE_JOB_SIZE_X       37U  /* r37 */
#define O1G_V13_SR_COMPUTE_JOB_SIZE_Y       38U  /* r38 */
#define O1G_V13_SR_COMPUTE_JOB_SIZE_Z       39U  /* r39 */

/* ---- Descriptor Constants (v13.xml) ---- */
#define O1G_V13_DESC_TYPE_SHADER            8U
#define O1G_V13_SHADER_STAGE_COMPUTE        1U
#define O1G_V13_SHADER_STAGE_FRAGMENT       2U
#define O1G_V13_SHADER_STAGE_VERTEX         3U

#define O1G_V13_REG_ALLOC_64_PER_THREAD     0U
#define O1G_V13_REG_ALLOC_32_PER_THREAD     2U

/* Compute Preload bits inside Shader Program Descriptor word 1 [15:0] (r48..r63) */
#define O1G_V13_PRELOAD_LOCAL_ID_XY         (1U << 7)  /* r55 */
#define O1G_V13_PRELOAD_LOCAL_ID_Z          (1U << 8)  /* r56 */
#define O1G_V13_PRELOAD_WG_ID_X             (1U << 9)  /* r57 */
#define O1G_V13_PRELOAD_WG_ID_Y             (1U << 10) /* r58 */
#define O1G_V13_PRELOAD_WG_ID_Z             (1U << 11) /* r59 */
#define O1G_V13_PRELOAD_GLOBAL_ID_X         (1U << 12) /* r60 */
#define O1G_V13_PRELOAD_GLOBAL_ID_Y         (1U << 13) /* r61 */
#define O1G_V13_PRELOAD_GLOBAL_ID_Z         (1U << 14) /* r62 */

/* Local Storage WLS Instances: log2(0x80000000) = 31 (0x1F) => NO_WORKGROUP_MEM */
#define O1G_V13_WLS_NO_WORKGROUP_MEM        0x1FU

#define O1G_V13_TASK_AXIS_X                 0U
#define O1G_V13_TASK_AXIS_Y                 1U
#define O1G_V13_TASK_AXIS_Z                 2U

/* ---- 64-bit CS Instruction Encoders (v13.xml) ---- */

static inline uint64_t o1g_v13_cs_req_resource(
    uint8_t compute, uint8_t fragment, uint8_t tiler, uint8_t idvs)
{
    return ((uint64_t)O1G_V13_CS_OP_REQ_RESOURCE << 56U) |
           ((uint64_t)(compute  ? 1U : 0U) << 0U) |
           ((uint64_t)(fragment ? 1U : 0U) << 1U) |
           ((uint64_t)(tiler    ? 1U : 0U) << 2U) |
           ((uint64_t)(idvs     ? 1U : 0U) << 3U);
}

static inline uint64_t o1g_v13_cs_set_sb_entry(uint8_t ep_entry, uint8_t other_entry)
{
    return ((uint64_t)O1G_V13_CS_OP_SET_SB_ENTRY << 56U) |
           ((uint64_t)(other_entry & 0xFU) << 4U) |
           ((uint64_t)(ep_entry & 0xFU));
}

static inline uint64_t o1g_v13_cs_run_compute(
    uint16_t task_increment,
    uint8_t  task_axis,
    uint8_t  ep_limit,
    uint8_t  srt_sel,
    uint8_t  spd_sel,
    uint8_t  tsd_sel,
    uint8_t  fau_sel)
{
    return ((uint64_t)O1G_V13_CS_OP_RUN_COMPUTE << 56U) |
           ((uint64_t)(fau_sel & 3U) << 46U) |
           ((uint64_t)(tsd_sel & 3U) << 44U) |
           ((uint64_t)(spd_sel & 3U) << 42U) |
           ((uint64_t)(srt_sel & 3U) << 40U) |
           ((uint64_t)ep_limit << 16U) |
           ((uint64_t)(task_axis & 3U) << 14U) |
           ((uint64_t)(task_increment & 0x3FFFU));
}

static inline uint32_t o1g_v13_pack_wg_size(
    uint32_t wg_x, uint32_t wg_y, uint32_t wg_z, uint8_t allow_merge)
{
    uint32_t x = (wg_x > 0U) ? ((wg_x - 1U) & 0x3FFU) : 0U;
    uint32_t y = (wg_y > 0U) ? ((wg_y - 1U) & 0x3FFU) : 0U;
    uint32_t z = (wg_z > 0U) ? ((wg_z - 1U) & 0x3FFU) : 0U;
    return x | (y << 10U) | (z << 20U) | (allow_merge ? (1U << 31U) : 0U);
}

/* Pack 32-byte Shader Program Descriptor (32-byte aligned in GPU VA) */
static inline void o1g_v13_pack_spd_compute(
    uint32_t out_u32[8],
    uint64_t binary_gpu_va,
    uint16_t preload_r48_r63,
    uint32_t reg_alloc)
{
    for (unsigned i = 0; i < 8u; ++i) out_u32[i] = 0U;
    out_u32[0] = O1G_V13_DESC_TYPE_SHADER |
                 (O1G_V13_SHADER_STAGE_COMPUTE << 4U) |
                 ((reg_alloc & 3U) << 30U);
    out_u32[1] = (uint32_t)preload_r48_r63; /* Max Warps [31:16] = 0 (unlimited) */
    out_u32[2] = (uint32_t)(binary_gpu_va & 0xFFFFFFFFULL);
    out_u32[3] = (uint32_t)(binary_gpu_va >> 32U);
}

/* Pack 32-byte Local Storage Descriptor (64-byte aligned in GPU VA, no TLS/WLS) */
static inline void o1g_v13_pack_tsd_empty(uint32_t out_u32[8])
{
    for (unsigned i = 0; i < 8u; ++i) out_u32[i] = 0U;
    out_u32[1] = O1G_V13_WLS_NO_WORKGROUP_MEM;
}

/*
 * Emit a complete Mali Arch v13 Compute Dispatch Command Stream (18 qwords = 144 bytes).
 * Uses SR[0..39] cleanly and preserves kernel-reserved top registers [124..127].
 * Returns number of 64-bit instructions emitted (18).
 */
#define O1G_V13_COMPUTE_DISPATCH_QWORDS 18U

static inline uint32_t o1g_v13_emit_compute_dispatch(
    uint64_t *cs,
    uint64_t  srt_gpu_va,
    uint64_t  fau_gpu_va,
    uint8_t   fau_slots_64b,
    uint64_t  spd_gpu_va,
    uint64_t  tsd_gpu_va,
    uint32_t  wg_x,
    uint32_t  wg_y,
    uint32_t  wg_z,
    uint32_t  job_x,
    uint32_t  job_y,
    uint32_t  job_z,
    uint16_t  task_increment,
    uint8_t   task_axis)
{
    uint32_t n = 0U;
    uint32_t fau_hi = (uint32_t)((fau_gpu_va >> 32U) & 0x00FFFFFFULL) |
                      ((uint32_t)fau_slots_64b << 24U);

    cs[n++] = xring_mali_cs_move48(O1G_V13_SR_COMPUTE_SRT_0, srt_gpu_va);
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_FAU_0, (uint32_t)(fau_gpu_va & 0xFFFFFFFFULL));
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_FAU_0 + 1U, fau_hi);
    cs[n++] = xring_mali_cs_move48(O1G_V13_SR_COMPUTE_SPD_0, spd_gpu_va);
    cs[n++] = xring_mali_cs_move48(O1G_V13_SR_COMPUTE_TSD_0, tsd_gpu_va);
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_GLOBAL_ATTR_OFF, 0U);
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_WG_SIZE, o1g_v13_pack_wg_size(wg_x, wg_y, wg_z, 0U));
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_JOB_OFFSET_X, 0U);
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_JOB_OFFSET_Y, 0U);
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_JOB_OFFSET_Z, 0U);
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_JOB_SIZE_X, job_x);
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_JOB_SIZE_Y, job_y);
    cs[n++] = xring_mali_cs_move32(O1G_V13_SR_COMPUTE_JOB_SIZE_Z, job_z);
    cs[n++] = o1g_v13_cs_req_resource(1U, 0U, 0U, 0U);
    cs[n++] = o1g_v13_cs_set_sb_entry(0U, 0U);
    cs[n++] = o1g_v13_cs_run_compute(task_increment, task_axis, 0U, 0U, 0U, 0U, 0U);
    cs[n++] = xring_mali_cs_wait(0xFFFFU);
    cs[n++] = o1g_v13_cs_req_resource(0U, 0U, 0U, 0U);
    return n;
}

/* =========================================================================
 * Pre-Assembled 5th-Gen Valhall Compute Shaders (Mesa valhall/asm.py)
 * ========================================================================= */

/*
 * Shader 1: 1D Parallel Compute Verification (7 instructions = 56 bytes)
 *   FAU u0 (bytes 0..7): uint64_t out_base_gpu_va
 *   Preload: r60 (global_invocation_id.x)
 *   Action:  out[gid] = gid * 3 + 0x13370000
 */
static const uint64_t g_o1g_valhall_compute_verify_1d[7] = {
    0x0110C000000003C0ULL,  /* IADD_IMM.i32 r0, 0x0, #0x3 */
    0x00A0C100000A003CULL,  /* IMUL.i32 r1, r60, r0 */
    0x0110C41337000001ULL,  /* IADD_IMM.i32 r4, r1, #0x13370000 */
    0x01A3C20020273C80ULL,  /* SHADDX.u64 r2, u0, r60.w0, shift:2 */
    0x0061440218000002ULL,  /* STORE.i32.slot0 @r4, r2, offset:0 */
    0x0800C00000000000ULL,  /* NOP.wait0 */
    0x7800C00000000000ULL,  /* NOP.end */
};

/*
 * Shader 2: 2D Procedural BGRA8 Image Renderer (16 instructions = 128 bytes)
 *   FAU u0 (bytes 0..7):   uint64_t fb_base_gpu_va
 *   FAU u1 (bytes 8..11):  uint32_t width
 *   Preload: r60 (x), r61 (y)
 *   Action:  fb[y * width + x] = 0xFF000000 | ((x&0xFF)<<16) | ((y&0xFF)<<8) | ((x^y)&0xFF)
 */
static const uint64_t g_o1g_valhall_render_2d_bgra[16] = {
    0x00A0C000000A823DULL,  /* IMUL.i32 r0, r61, u1 */
    0x00A0C00000003C00ULL,  /* IADD.u32 r0, r0, r60 */
    0x01A3C20020270080ULL,  /* SHADDX.u64 r2, u0, r0.w0, shift:2 */
    0x0110C5000000FFC0ULL,  /* IADD_IMM.i32 r5, 0x0, #0x000000FF */
    0x00B4C601023DC03CULL,  /* LSHIFT_XOR.i32 r6, r60, 0x0, r61 */
    0x00B4C6010005C006ULL,  /* LSHIFT_AND.i32 r6, r6, 0x0, r5 */
    0x0110C700000008C0ULL,  /* IADD_IMM.i32 r7, 0x0, #0x00000008 */
    0x00B4C8010005C03DULL,  /* LSHIFT_AND.i32 r8, r61, 0x0, r5 */
    0x00B4C60101060708ULL,  /* LSHIFT_OR.i32 r6, r8, r7, r6 */
    0x0110C700000010C0ULL,  /* IADD_IMM.i32 r7, 0x0, #0x00000010 */
    0x00B4C9010005C03CULL,  /* LSHIFT_AND.i32 r9, r60, 0x0, r5 */
    0x00B4C60101060709ULL,  /* LSHIFT_OR.i32 r6, r9, r7, r6 */
    0x0110C4FF00000006ULL,  /* IADD_IMM.i32 r4, r6, #0xFF000000 */
    0x0061440218000002ULL,  /* STORE.i32.slot0 @r4, r2, offset:0 */
    0x0800C00000000000ULL,  /* NOP.wait0 */
    0x7800C00000000000ULL,  /* NOP.end */
};

#ifdef __cplusplus
}
#endif

#endif /* O1GPU_V13_CS_H */
