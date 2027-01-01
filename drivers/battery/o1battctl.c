/*
 * o1battctl.c - Freestanding Windows 11 ARM64 CLI control & telemetry utility
 *               for XRING O1 Battery & PD DRP Driver (\\.\O1Batt).
 *
 * Links ONLY kernel32.dll (zero CRT, zero floating-point).
 *
 * Commands:
 *   o1battctl [--status]
 *   o1battctl --poll
 *   o1battctl --diag
 *   o1battctl --profile <auto|conservative|standard|fast|pause|resume> [--apply]
 *   o1battctl --custom <icl_ma> <ichg_ma> [--apply]
 *   o1battctl --drp <auto|passthrough|sink|otg> [--swap]
 */

#include <stddef.h>
#include <stdint.h>
#include "o1batt_ioctl.h"
#include "o1batt_mipps.h"

/* Minimal Win32 kernel32.dll ABI */
typedef void    *HANDLE;
typedef uint32_t DWORD;
typedef int32_t  BOOL;
typedef uint16_t WCHAR;

#define INVALID_HANDLE_VALUE        ((HANDLE)(intptr_t)-1)
#define STD_OUTPUT_HANDLE           ((DWORD)-11)
#define GENERIC_READ                0x80000000U
#define GENERIC_WRITE               0x40000000U
#define FILE_SHARE_READ             0x00000001U
#define FILE_SHARE_WRITE            0x00000002U
#define OPEN_EXISTING               3U
#define FILE_ATTRIBUTE_NORMAL       0x00000080U

__declspec(dllimport) HANDLE  GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) BOOL    WriteFile(HANDLE hFile, const void *lpBuffer, DWORD nNumberOfBytesToWrite, DWORD *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) HANDLE  CreateFileW(const WCHAR *lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, void *lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
__declspec(dllimport) BOOL    DeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode, void *lpInBuffer, DWORD nInBufferSize, void *lpOutBuffer, DWORD nOutBufferSize, DWORD *lpBytesReturned, void *lpOverlapped);
__declspec(dllimport) BOOL    CloseHandle(HANDLE hObject);
__declspec(dllimport) DWORD   GetLastError(void);
__declspec(dllimport) const WCHAR *GetCommandLineW(void);
__declspec(dllimport) void    ExitProcess(DWORD uExitCode);

/* Freestanding memory helpers */
void *memset(void *dst, int c, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    size_t i;
    for (i = 0U; i < n; i++) p[i] = (uint8_t)c;
    return dst;
}

static HANDLE g_stdout = NULL;

static void out_raw(const char *s, DWORD n) {
    DWORD w = 0U;
    if (!g_stdout) g_stdout = GetStdHandle(STD_OUTPUT_HANDLE);
    if (g_stdout && g_stdout != INVALID_HANDLE_VALUE && n > 0U) {
        (void)WriteFile(g_stdout, s, n, &w, NULL);
    }
}

static void out_str(const char *s) {
    DWORD n = 0U;
    while (s[n] != '\0') n++;
    out_raw(s, n);
}

static void out_u32(uint32_t v) {
    char buf[16], rev[16];
    DWORD n = 0U, i;
    if (v == 0U) { out_raw("0", 1U); return; }
    while (v > 0U && n < 15U) { rev[n++] = (char)('0' + (v % 10U)); v /= 10U; }
    for (i = 0U; i < n; i++) buf[i] = rev[n - 1U - i];
    out_raw(buf, n);
}

static void out_i32(int32_t v) {
    if (v < 0) {
        out_raw("-", 1U);
        out_u32((uint32_t)(-(int64_t)v));
    } else {
        out_u32((uint32_t)v);
    }
}

static void out_hex(uint32_t v, DWORD digits) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[10];
    DWORD i;
    buf[0] = '0'; buf[1] = 'x';
    for (i = 0U; i < digits; i++) {
        DWORD shift = (digits - 1U - i) * 4U;
        buf[2U + i] = hex[(v >> shift) & 0xFU];
    }
    out_raw(buf, 2U + digits);
}

static int wstr_eq_ascii(const WCHAR *ws, const char *as) {
    size_t i = 0U;
    while (ws[i] != 0U && as[i] != '\0') {
        WCHAR c1 = ws[i];
        WCHAR c2 = (WCHAR)(uint8_t)as[i];
        if (c1 >= 'A' && c1 <= 'Z') c1 = (WCHAR)(c1 - 'A' + 'a');
        if (c2 >= 'A' && c2 <= 'Z') c2 = (WCHAR)(c2 - 'A' + 'a');
        if (c1 != c2) return 0;
        i++;
    }
    return (ws[i] == 0U && as[i] == '\0');
}

static uint32_t wstr_to_u32(const WCHAR *ws) {
    uint32_t v = 0U;
    size_t i = 0U;
    while (ws[i] >= '0' && ws[i] <= '9') {
        v = v * 10U + (uint32_t)(ws[i] - '0');
        i++;
    }
    return v;
}

/* Simple whitespace/quote tokenizer for GetCommandLineW */
static int parse_args(const WCHAR *cmd, WCHAR args[12][48]) {
    int argc = 0;
    size_t i = 0U;
    while (cmd[i] != 0U && argc < 12) {
        int in_q = 0;
        size_t o = 0U;
        while (cmd[i] == ' ' || cmd[i] == '\t') i++;
        if (cmd[i] == 0U) break;
        while (cmd[i] != 0U) {
            if (cmd[i] == '"') {
                in_q = !in_q;
                i++;
                continue;
            }
            if (!in_q && (cmd[i] == ' ' || cmd[i] == '\t')) break;
            if (o + 1U < 48U) args[argc][o++] = cmd[i];
            i++;
        }
        args[argc][o] = 0U;
        argc++;
    }
    return argc;
}

static const char *board_name(uint32_t id) {
    if (id == O1BATT_BOARD_JINGHU) return "jinghu (Xiaomi Pad 7 Ultra, O80)";
    if (id == O1BATT_BOARD_DIJUN)  return "dijun (Xiaomi 15S Pro, O2S)";
    if (id == O1BATT_BOARD_VIOLIN) return "violin (Xiaomi Pad 7S Pro, O81A)";
    return "unknown";
}

static const char *topo_name(uint32_t t) {
    if (t == O1BATT_TOPO_DIJUN_1S)      return "1S standalone bq27z561";
    if (t == O1BATT_TOPO_JINGHU_2S)     return "2S series bq27z561";
    if (t == O1BATT_TOPO_DUAL_PARALLEL) return "1S2P dual-parallel bq27z561";
    return "auto";
}

static const char *jeita_name(uint32_t z) {
    switch (z) {
    case O1BATT_JEITA_COLD_STOP: return "COLD_STOP (<0C)";
    case O1BATT_JEITA_COOL:      return "COOL (0..10C)";
    case O1BATT_JEITA_NORMAL:    return "NORMAL (10..45C)";
    case O1BATT_JEITA_WARM:      return "WARM (45..52C)";
    case O1BATT_JEITA_HOT_STOP:  return "HOT_STOP (>52C)";
    default:                     return "UNKNOWN";
    }
}

static const char *chg_stat_name(uint32_t s) {
    switch (s) {
    case O1BATT_CHG_STAT_NONE:      return "NO_CHG";
    case O1BATT_CHG_STAT_TRICKLE:   return "TRICKLE";
    case O1BATT_CHG_STAT_PRECHG:    return "PRECHG";
    case O1BATT_CHG_STAT_CC:        return "FAST_CC";
    case O1BATT_CHG_STAT_CV:        return "TAPER_CV";
    case O1BATT_CHG_STAT_TERM_FULL: return "FULL_TERM";
    default:                        return "UNKNOWN";
    }
}

static void print_status(const O1BATT_STATUS_INFO *s) {
    int32_t tc_whole = s->temp_centi_c / 100;
    int32_t tc_frac  = s->temp_centi_c % 100;
    if (tc_frac < 0) tc_frac = -tc_frac;

    out_str("=== XRING O1 Battery & PD Status ===\r\n");
    out_str("  Board         : "); out_str(board_name(s->board_id)); out_str("\r\n");
    out_str("  Topology      : "); out_str(topo_name(s->topology));
    out_str(" ("); out_u32(s->series_cells); out_str("S, battc=");
    out_str(s->battc_registered ? "YES" : "NO"); out_str(")\r\n");
    out_str("  Sources       : "); out_hex(s->active_sources, 4U);
    out_str("  PowerState: "); out_hex(s->power_state, 2U); out_str("\r\n");

    out_str("  Pack Voltage  : "); out_u32(s->voltage_mv); out_str(" mV\r\n");
    out_str("  Pack Current  : "); out_i32(s->current_ma); out_str(" mA (avg ");
    out_i32(s->avg_current_ma); out_str(" mA, power "); out_i32(s->power_mw); out_str(" mW)\r\n");
    out_str("  SoC / SoH     : "); out_u32(s->soc_pct); out_str("% / ");
    out_u32(s->soh_pct); out_str("%  (Cycles: "); out_u32(s->cycle_count); out_str(")\r\n");
    out_str("  Capacity mAh  : RM="); out_u32(s->remaining_mah);
    out_str(" / FCC="); out_u32(s->full_charge_mah);
    out_str(" / DC="); out_u32(s->design_mah); out_str(" mAh\r\n");
    out_str("  Energy mWh    : RM="); out_u32(s->remaining_mwh);
    out_str(" / FCC="); out_u32(s->full_charge_mwh);
    out_str(" / DC="); out_u32(s->design_mwh); out_str(" mWh\r\n");
    out_str("  Temperature   : "); out_i32(tc_whole); out_str(".");
    if (tc_frac < 10) out_str("0");
    out_i32(tc_frac); out_str(" C ("); out_u32(s->temp_dk); out_str(" dK)  JEITA=");
    out_str(jeita_name(s->jeita_zone)); out_str("\r\n");

    out_str("  SC6601A @0x61 : online="); out_u32(s->sc_online);
    out_str(" state="); out_str(chg_stat_name(s->sc_chg_stat));
    out_str(" VBUS="); out_u32(s->vbus_mv); out_str("mV IBUS="); out_u32(s->ibus_ma);
    out_str("mA VBAT_PMIC="); out_u32(s->sc_vbat_mv); out_str("mV Tdie=");
    out_i32(s->sc_die_temp_c); out_str("C\r\n");

    out_str("  Charge Policy : profile="); out_u32(s->charge_profile);
    out_str(" ICL="); out_u32(s->applied_icl_ma); out_str("mA ICHG=");
    out_u32(s->applied_ichg_ma); out_str("mA CHG_EN="); out_u32(s->chg_enabled);
    out_str(" clamps="); out_hex(s->clamp_flags, 4U); out_str("\r\n");

    out_str("  USB-C PD DRP  : mode="); out_u32(s->drp_mode);
    out_str(" PR="); out_str(s->pd_power_role ? "SRC" : "SNK");
    out_str(" DR="); out_str(s->pd_data_role ? "DFP(Host)" : "UFP");
    out_str(" CC="); out_str(s->pd_orientation ? "CC2" : "CC1");
    out_str(" contract="); out_u32(s->pd_contract_mv); out_str("mV/");
    out_u32(s->pd_contract_ma); out_str("mA flags="); out_hex(s->pd_flags, 4U); out_str("\r\n");

    out_str("  Health Stats  : polls="); out_u32(s->poll_count);
    out_str(" i2c20_err="); out_u32(s->i2c20_errors);
    out_str(" i2c6_err="); out_u32(s->i2c6_errors);
    out_str(" recoveries="); out_u32(s->i2c_recoveries); out_str("\r\n");
}

static void print_diag(const O1BATT_DIAG_INFO *d) {
    out_str("=== XRING O1 Battery Raw Diagnostics ===\r\n");
    out_str("  FG Master     : valid="); out_u32(d->fg_master_valid);
    out_str(" v="); out_u32(d->fg_master_mv); out_str("mV i="); out_i32(d->fg_master_ma);
    out_str("mA soc="); out_u32(d->fg_master_soc); out_str("%\r\n");
    out_str("  FG Slave      : valid="); out_u32(d->fg_slave_valid);
    out_str(" v="); out_u32(d->fg_slave_mv); out_str("mV i="); out_i32(d->fg_slave_ma);
    out_str("mA soc="); out_u32(d->fg_slave_soc); out_str("%\r\n");
    out_str("  SC6601A Regs  : ID="); out_hex(d->sc_dev_id, 2U);
    out_str(" OVP="); out_hex(d->sc_reg_ovp, 2U);
    out_str(" HK="); out_hex(d->sc_hk_stat, 2U);
    out_str(" HK2="); out_hex(d->sc_reg_hk_ctrl2, 2U);
    out_str(" ADC="); out_hex(d->sc_reg_adc_ctrl, 2U);
    out_str(" S0="); out_hex(d->sc_chg_stat0, 2U);
    out_str(" S1="); out_hex(d->sc_chg_stat1, 2U);
    out_str(" VINDPM="); out_hex(d->sc_reg_vindpm, 2U);
    out_str(" ICL="); out_hex(d->sc_reg_iindpm, 2U);
    out_str(" ICHG="); out_hex(d->sc_reg_ichg, 2U);
    out_str(" CTRL="); out_hex(d->sc_reg_chg_ctrl, 2U);
    out_str(" FLT="); out_hex(d->sc_chg_fault, 4U); out_str("\r\n");
    out_str("  SC8585 @0x6E  : ID="); out_hex(d->sc8585_dev_id, 2U);
    out_str(" UOVP="); out_hex(d->sc8585_usb_ovp, 2U);
    out_str(" BOVP="); out_hex(d->sc8585_bus_out_ovp, 2U);
    out_str(" CTRL1="); out_hex(d->sc8585_ctrl1, 2U);
    out_str(" OVPSTAT="); out_hex(d->sc8585_ovpgate_stat, 2U);
    out_str(" ovp14="); out_u32(d->ovp14_verified);
    out_str(" GPIO[210/212/229/107/119]=");
    out_u32((d->gpio_raw_bits >> 0) & 1U); out_str("/");
    out_u32((d->gpio_raw_bits >> 1) & 1U); out_str("/");
    out_u32((d->gpio_raw_bits >> 2) & 1U); out_str("/");
    out_u32((d->gpio_raw_bits >> 3) & 1U); out_str("/");
    out_u32((d->gpio_raw_bits >> 4) & 1U); out_str("\r\n");
    out_str("  TCPC @0x62    : VID="); out_hex(d->tcpc_vid, 4U);
    out_str(" PID="); out_hex(d->tcpc_pid, 4U);
    out_str(" ROLE="); out_hex(d->tcpc_role_ctrl, 2U);
    out_str(" CC="); out_hex(d->tcpc_cc_status, 2U);
    out_str(" PWR="); out_hex(d->tcpc_pwr_status, 2U);
    out_str(" RXDET="); out_hex(d->tcpc_rx_detect, 2U); out_str("\r\n");
    out_str("  Safety Guards : prj060_blk="); out_u32(d->prj060_blocked);
    out_str(" sc_reg_blk="); out_u32(d->forbidden_reg_blocked);
    out_str(" i2c6_to="); out_u32(d->i2c6_lock_timeouts);
    out_str(" spmi_to="); out_u32(d->spmi_lock_timeouts); out_str("\r\n");
    out_str("  I2C Aborts    : i2c20="); out_hex(d->i2c20_last_abrt, 8U);
    out_str(" (rec="); out_u32(d->i2c20_recoveries);
    out_str(") i2c6="); out_hex(d->i2c6_last_abrt, 8U);
    out_str(" (rec="); out_u32(d->i2c6_recoveries);
    out_str(") battc_notifies="); out_u32(d->battc_status_notifies); out_str("\r\n");
}

static void out_nl(void) {
    static const char crlf[2] = { 0x0D, 0x0A };
    out_raw(crlf, 2U);
}

static const char *mipps_state_name(uint32_t s) {
    switch (s) {
    case MIPPS_AUTH_IDLE:             return "IDLE";
    case MIPPS_AUTH_OK:               return "OK (VERIFIED)";
    case MIPPS_AUTH_NO_PD:            return "NO_PD";
    case MIPPS_AUTH_DR_SWAP_FAIL:     return "DR_SWAP_FAIL";
    case MIPPS_AUTH_DISCOVER_ID_FAIL: return "DISCOVER_ID_FAIL";
    case MIPPS_AUTH_NOT_XIAOMI:       return "NOT_XIAOMI";
    case MIPPS_AUTH_UVDM_TIMEOUT:     return "UVDM_TIMEOUT";
    case MIPPS_AUTH_DIGEST_MISMATCH:  return "DIGEST_MISMATCH";
    case MIPPS_AUTH_REVERSE_FAIL:     return "REVERSE_FAIL";
    default:                          return "UNKNOWN";
    }
}

static void print_pdo_list(const char *label, const uint32_t *pdos, uint32_t count) {
    uint32_t i;
    out_str("  "); out_str(label); out_str(" ("); out_u32(count); out_str("):"); out_nl();
    for (i = 0U; i < count && i < 7U; i++) {
        uint32_t min_mv = 0U, max_mv = 0U, max_ma = 0U, is_pps = 0U;
        uint32_t stype = o1batt_pd_decode_pdo(pdos[i], &min_mv, &max_mv, &max_ma, &is_pps);
        out_str("    PDO["); out_u32(i + 1U); out_str("] "); out_hex(pdos[i], 8U); out_str("  ");
        if (stype == 0U) {
            out_str("FIXED "); out_u32(max_mv); out_str("mV / "); out_u32(max_ma); out_str("mA (");
            out_u32((max_mv / 100U) * (max_ma / 10U) / 1000U); out_str("W)"); out_nl();
        } else if (is_pps) {
            out_str("PPS   "); out_u32(min_mv); out_str("-"); out_u32(max_mv);
            out_str("mV / "); out_u32(max_ma); out_str("mA (");
            out_u32((max_mv / 100U) * (max_ma / 10U) / 1000U); out_str("W)"); out_nl();
        } else {
            out_str("TYPE="); out_u32(stype); out_nl();
        }
    }
}

static void print_mipps(const O1BATT_MIPPS_INFO *m) {
    out_str("=== PD 3.0 & Xiaomi MIPPS Auth Status ==="); out_nl();
    out_str("  Auth State    : "); out_str(mipps_state_name(m->auth_state));
    out_str(" (step="); out_u32(m->fail_step);
    out_str(", PD_Rev="); out_u32(m->pd_rev);
    out_str(".0, ver="); out_u32(m->verified);
    out_str(", rev_auth="); out_u32(m->reverse_auth_ok); out_str(")"); out_nl();
    out_str("  Adapter ID    : SVID="); out_hex(m->svid, 4U);
    out_str(" adapter_id="); out_hex(m->adapter_id, 4U);
    out_str(" key_idx="); out_u32(m->key_idx);
    out_str(" last_rx="); out_hex(m->last_rx_hdr, 8U); out_nl();
    out_str("  Discover ID   : ");
    out_hex(m->discover_id_vdos[0], 8U); out_str(" ");
    out_hex(m->discover_id_vdos[1], 8U); out_str(" ");
    out_hex(m->discover_id_vdos[2], 8U); out_str(" ");
    out_hex(m->discover_id_vdos[3], 8U); out_nl();
    out_str("  TA Telemetry  : ver="); out_hex(m->ta_version, 8U);
    out_str(" V="); out_u32(m->ta_voltage_uv / 1000U); out_str("mV T=");
    out_u32(m->ta_temp_d10 / 10U); out_str("C"); out_nl();
    out_str("  Max PPS APDO  : "); out_u32(m->max_pps_mv); out_str("mV / ");
    out_u32(m->max_pps_ma); out_str("mA ("); out_u32(m->max_pps_mw / 1000U); out_str("W)"); out_nl();
    print_pdo_list("Pre-Auth PDOs ", m->pre_pdos, m->pre_pdo_count);
    print_pdo_list("Post-Auth PDOs", m->post_pdos, m->post_pdo_count);
}

static const char *cp_state_name(uint32_t s) {
    switch (s) {
        case O1BATT_CP_STATE_OFF:      return "OFF";
        case O1BATT_CP_STATE_PREP:     return "PREP";
        case O1BATT_CP_STATE_RAMP:     return "RAMP";
        case O1BATT_CP_STATE_CC:       return "CC";
        case O1BATT_CP_STATE_CV:       return "CV";
        case O1BATT_CP_STATE_TEARDOWN: return "TEARDOWN";
        default:                       return "UNKNOWN";
    }
}

static const char *cp_exit_name(uint32_t e) {
    switch (e) {
        case O1BATT_CP_EXIT_NONE:       return "NONE";
        case O1BATT_CP_EXIT_USER_OFF:   return "USER_OFF";
        case O1BATT_CP_EXIT_DETACHED:   return "DETACHED";
        case O1BATT_CP_EXIT_NO_APDO:    return "NO_APDO";
        case O1BATT_CP_EXIT_VBAT_FULL:  return "VBAT_FULL";
        case O1BATT_CP_EXIT_JEITA:      return "JEITA";
        case O1BATT_CP_EXIT_TDIE_HOT:   return "TDIE_HOT";
        case O1BATT_CP_EXIT_CP_FAULT:   return "CP_FAULT";
        case O1BATT_CP_EXIT_PPS_REJECT: return "PPS_REJECT";
        case O1BATT_CP_EXIT_I2C_ERR:    return "I2C_ERR";
        case O1BATT_CP_EXIT_OVP_FAIL:   return "OVP_FAIL";
        case O1BATT_CP_EXIT_IBUS_LOW:   return "IBUS_LOW";
        default:                        return "OTHER";
    }
}

static const char *cp_req_name(uint32_t r) {
    switch (r) {
        case O1BATT_CP_REQ_OFF:  return "OFF";
        case O1BATT_CP_REQ_2TO1: return "2:1";
        case O1BATT_CP_REQ_4TO1: return "4:1";
        case O1BATT_CP_REQ_AUTO: return "AUTO";
        default:                 return "?";
    }
}

static void print_cp(const O1BATT_CP_INFO *c) {
    uint32_t total_ibus = c->master_ibus_ma + c->slave_ibus_ma;
    uint32_t vref = (c->master_vbus_mv > 0U) ? c->master_vbus_mv : c->pps_req_mv;
    out_str("=== Dual SC8585 Charge Pump & PPS/MIPPS Engine ==="); out_nl();
    out_str("  State         : "); out_str(cp_state_name(c->state));
    out_str(" (req="); out_str(cp_req_name(c->req_mode));
    out_str(", ratio="); out_u32(c->active_ratio); out_str(":1");
    out_str(", exit="); out_str(cp_exit_name(c->exit_reason)); out_str(")"); out_nl();
    out_str("  PPS APDO      : PDO["); out_u32(c->apdo_pos);
    out_str("] "); out_u32(c->apdo_min_mv); out_str("-"); out_u32(c->apdo_max_mv);
    out_str("mV / "); out_u32(c->apdo_max_ma); out_str("mA"); out_nl();
    out_str("  PPS Request   : "); out_u32(c->pps_req_mv); out_str("mV / ");
    out_u32(c->pps_req_ma); out_str("mA (cap ibus="); out_u32(c->max_ibus_cap_ma);
    out_str("mA, ibat="); out_u32(c->max_ibat_cap_ma); out_str("mA)"); out_nl();
    out_str("  PPS Stats     : keepalive="); out_u32(c->pps_keepalive_cnt);
    out_str(" est_Pin="); out_u32((total_ibus * vref) / 1000000U);
    out_str("W total_IBUS="); out_u32(total_ibus); out_str("mA"); out_nl();
    out_str("  Master (0x6E) : present="); out_u32(c->master_present);
    out_str(" CHG_EN="); out_u32(c->master_chg_en);
    out_str(" MODE="); out_hex(c->master_mode_reg, 2U);
    out_str(" VBUS="); out_u32(c->master_vbus_mv); out_str("mV");
    out_str(" IBUS="); out_u32(c->master_ibus_ma); out_str("mA");
    out_str(" VBAT="); out_u32(c->master_vbat_mv); out_str("mV");
    out_str(" Tdie="); out_u32(c->master_tdie_c); out_str("C");
    out_str(" FLT="); out_hex(c->master_fault, 8U); out_nl();
    out_str("  Slave  (0x6F) : present="); out_u32(c->slave_present);
    out_str(" CHG_EN="); out_u32(c->slave_chg_en);
    out_str(" MODE="); out_hex(c->slave_mode_reg, 2U);
    out_str(" VBUS="); out_u32(c->slave_vbus_mv); out_str("mV");
    out_str(" IBUS="); out_u32(c->slave_ibus_ma); out_str("mA");
    out_str(" VBAT="); out_u32(c->slave_vbat_mv); out_str("mV");
    out_str(" Tdie="); out_u32(c->slave_tdie_c); out_str("C");
    out_str(" FLT="); out_hex(c->slave_fault, 8U); out_nl();
}

static void print_usage(void) {
    out_str("Usage: o1battctl [command]\r\n"
            "  --status                               Show battery, charger & PD DRP telemetry\r\n"
            "  --poll                                 Force immediate hardware poll & show status\r\n"
            "  --diag                                 Show raw registers & safety guard counters\r\n"
            "  --profile <auto|conservative|standard|fast|pause|resume> [--apply]\r\n"
            "  --custom <icl_ma> <ichg_ma> [--apply]  Set clamped custom charge limits\r\n"
            "  --drp <auto|passthrough|sink|otg> [--swap]\r\n");
}

void mainCRTStartup(void) {
    WCHAR argv[12][48];
    int argc = parse_args(GetCommandLineW(), argv);
    HANDLE hdev;
    DWORD ret = 0U;

    if (argc >= 2 && (wstr_eq_ascii(argv[1], "--help") || wstr_eq_ascii(argv[1], "-h"))) {
        print_usage();
        ExitProcess(0U);
    }

    hdev = CreateFileW(
        O1BATT_USER_PATH, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL
    );
    if (hdev == INVALID_HANDLE_VALUE) {
        out_str("ERROR: Failed to open \\\\.\\O1Batt (Win32 err=");
        out_u32(GetLastError());
        out_str(")\r\n");
        ExitProcess(1U);
    }

    if (argc < 2 || wstr_eq_ascii(argv[1], "--status") || wstr_eq_ascii(argv[1], "--poll")) {
        O1BATT_STATUS_INFO st;
        DWORD code = (argc >= 2 && wstr_eq_ascii(argv[1], "--poll"))
                     ? IOCTL_O1BATT_FORCE_POLL : IOCTL_O1BATT_GET_STATUS;
        memset(&st, 0, sizeof(st));
        if (!DeviceIoControl(hdev, code, NULL, 0U, &st, (DWORD)sizeof(st), &ret, NULL)) {
            out_str("ERROR: IOCTL status failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        print_status(&st);
    } else if (wstr_eq_ascii(argv[1], "--diag")) {
        O1BATT_DIAG_INFO dg;
        memset(&dg, 0, sizeof(dg));
        if (!DeviceIoControl(hdev, IOCTL_O1BATT_GET_DIAG, NULL, 0U, &dg, (DWORD)sizeof(dg), &ret, NULL)) {
            out_str("ERROR: IOCTL_O1BATT_GET_DIAG failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        print_diag(&dg);
    } else if (wstr_eq_ascii(argv[1], "--mipps") || wstr_eq_ascii(argv[1], "--mipps-auth")) {
        O1BATT_MIPPS_INFO mi;
        DWORD code = wstr_eq_ascii(argv[1], "--mipps-auth") ? IOCTL_O1BATT_RUN_MIPPS_AUTH : IOCTL_O1BATT_GET_MIPPS;
        memset(&mi, 0, sizeof(mi));
        if (!DeviceIoControl(hdev, code, NULL, 0U, &mi, (DWORD)sizeof(mi), &ret, NULL)) {
            out_str("ERROR: IOCTL MIPPS failed (err="); out_u32(GetLastError()); out_str(")"); out_nl();
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        print_mipps(&mi);
    } else if (wstr_eq_ascii(argv[1], "--cp")) {
        O1BATT_CP_INFO ci;
        memset(&ci, 0, sizeof(ci));
        if (argc >= 3) {
            O1BATT_CP_MODE_REQ req;
            memset(&req, 0, sizeof(req));
            req.abi_version = O1BATT_ABI_VERSION;
            if (wstr_eq_ascii(argv[2], "off"))       req.req_mode = O1BATT_CP_REQ_OFF;
            else if (wstr_eq_ascii(argv[2], "auto")) req.req_mode = O1BATT_CP_REQ_AUTO;
            else if (wstr_eq_ascii(argv[2], "2to1")) req.req_mode = O1BATT_CP_REQ_2TO1;
            else if (wstr_eq_ascii(argv[2], "4to1")) req.req_mode = O1BATT_CP_REQ_4TO1;
            else { print_usage(); CloseHandle(hdev); ExitProcess(3U); }
            if (argc >= 4) req.max_ibus_ma = wstr_to_u32(argv[3]);
            if (argc >= 5) req.max_ibat_ma = wstr_to_u32(argv[4]);
            if (!DeviceIoControl(hdev, IOCTL_O1BATT_SET_CP_MODE, &req, (DWORD)sizeof(req), &ci, (DWORD)sizeof(ci), &ret, NULL)) {
                out_str("ERROR: IOCTL_O1BATT_SET_CP_MODE failed (err="); out_u32(GetLastError()); out_str(")"); out_nl();
                CloseHandle(hdev);
                ExitProcess(2U);
            }
        } else {
            if (!DeviceIoControl(hdev, IOCTL_O1BATT_GET_CP, NULL, 0U, &ci, (DWORD)sizeof(ci), &ret, NULL)) {
                out_str("ERROR: IOCTL_O1BATT_GET_CP failed (err="); out_u32(GetLastError()); out_str(")"); out_nl();
                CloseHandle(hdev);
                ExitProcess(2U);
            }
        }
        print_cp(&ci);
    } else if (wstr_eq_ascii(argv[1], "--profile") && argc >= 3) {
        O1BATT_CHARGE_POLICY_REQ req;
        O1BATT_CHARGE_POLICY_RESP resp;
        memset(&req, 0, sizeof(req));
        memset(&resp, 0, sizeof(resp));
        req.abi_version = O1BATT_ABI_VERSION;
        if (wstr_eq_ascii(argv[2], "auto"))              req.profile = O1BATT_PROFILE_AUTO;
        else if (wstr_eq_ascii(argv[2], "conservative")) req.profile = O1BATT_PROFILE_CONSERVATIVE_500MA;
        else if (wstr_eq_ascii(argv[2], "standard"))     req.profile = O1BATT_PROFILE_STANDARD_1500MA;
        else if (wstr_eq_ascii(argv[2], "fast"))         req.profile = O1BATT_PROFILE_FAST_3000MA;
        else if (wstr_eq_ascii(argv[2], "pause"))        req.profile = O1BATT_PROFILE_PAUSE_CHARGE;
        else if (wstr_eq_ascii(argv[2], "resume"))       req.profile = O1BATT_PROFILE_RESUME_CHARGE;
        else { print_usage(); CloseHandle(hdev); ExitProcess(3U); }
        if (argc >= 4 && wstr_eq_ascii(argv[3], "--apply")) req.apply_to_hw = 1U;

        if (!DeviceIoControl(hdev, IOCTL_O1BATT_SET_CHARGE_POLICY, &req, (DWORD)sizeof(req), &resp, (DWORD)sizeof(resp), &ret, NULL)) {
            out_str("ERROR: IOCTL_O1BATT_SET_CHARGE_POLICY failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        out_str("Charge Policy Applied: ICL="); out_u32(resp.applied_icl_ma);
        out_str("mA ICHG="); out_u32(resp.applied_ichg_ma);
        out_str("mA CHG_EN="); out_u32(resp.chg_enabled);
        out_str(" JEITA="); out_str(jeita_name(resp.jeita_zone));
        out_str(" clamps="); out_hex(resp.clamp_flags, 4U);
        out_str(" hw_rc="); out_u32(resp.hw_write_status); out_str("\r\n");
    } else if (wstr_eq_ascii(argv[1], "--custom") && argc >= 4) {
        O1BATT_CHARGE_POLICY_REQ req;
        O1BATT_CHARGE_POLICY_RESP resp;
        memset(&req, 0, sizeof(req));
        memset(&resp, 0, sizeof(resp));
        req.abi_version       = O1BATT_ABI_VERSION;
        req.profile           = O1BATT_PROFILE_CUSTOM;
        req.requested_icl_ma  = wstr_to_u32(argv[2]);
        req.requested_ichg_ma = wstr_to_u32(argv[3]);
        if (argc >= 5 && wstr_eq_ascii(argv[4], "--apply")) req.apply_to_hw = 1U;

        if (!DeviceIoControl(hdev, IOCTL_O1BATT_SET_CHARGE_POLICY, &req, (DWORD)sizeof(req), &resp, (DWORD)sizeof(resp), &ret, NULL)) {
            out_str("ERROR: IOCTL_O1BATT_SET_CHARGE_POLICY failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        out_str("Custom Policy Applied: ICL="); out_u32(resp.applied_icl_ma);
        out_str("mA ICHG="); out_u32(resp.applied_ichg_ma);
        out_str("mA CHG_EN="); out_u32(resp.chg_enabled);
        out_str(" clamps="); out_hex(resp.clamp_flags, 4U);
        out_str(" hw_rc="); out_u32(resp.hw_write_status); out_str("\r\n");
    } else if (wstr_eq_ascii(argv[1], "--drp") && argc >= 3) {
        O1BATT_DRP_MODE_REQ req;
        O1BATT_DRP_MODE_RESP resp;
        memset(&req, 0, sizeof(req));
        memset(&resp, 0, sizeof(resp));
        req.abi_version = O1BATT_ABI_VERSION;
        if (wstr_eq_ascii(argv[2], "auto"))             req.drp_mode = O1BATT_DRP_AUTO;
        else if (wstr_eq_ascii(argv[2], "passthrough")) req.drp_mode = O1BATT_DRP_SINK_HOST_PASSTHRU;
        else if (wstr_eq_ascii(argv[2], "sink"))        req.drp_mode = O1BATT_DRP_FORCE_SINK;
        else if (wstr_eq_ascii(argv[2], "otg"))         req.drp_mode = O1BATT_DRP_OTG_SOURCE_5V_SAFE;
        else { print_usage(); CloseHandle(hdev); ExitProcess(3U); }
        if (argc >= 4 && wstr_eq_ascii(argv[3], "--swap")) req.request_dr_swap = 1U;

        if (!DeviceIoControl(hdev, IOCTL_O1BATT_SET_DRP_MODE, &req, (DWORD)sizeof(req), &resp, (DWORD)sizeof(resp), &ret, NULL)) {
            out_str("ERROR: IOCTL_O1BATT_SET_DRP_MODE failed (err="); out_u32(GetLastError()); out_str(")\r\n");
            CloseHandle(hdev);
            ExitProcess(2U);
        }
        out_str("PD DRP Updated: mode="); out_u32(resp.active_drp_mode);
        out_str(" PR="); out_str(resp.pd_power_role ? "SRC" : "SNK");
        out_str(" DR="); out_str(resp.pd_data_role ? "DFP(Host)" : "UFP");
        out_str(" OTG="); out_u32(resp.otg_boost_on);
        out_str(" contract="); out_u32(resp.pd_contract_mv); out_str("mV/");
        out_u32(resp.pd_contract_ma); out_str("mA flags="); out_hex(resp.pd_flags, 4U);
        out_str(" rc="); out_u32(resp.action_status); out_str("\r\n");
    } else {
        print_usage();
        CloseHandle(hdev);
        ExitProcess(3U);
    }

    CloseHandle(hdev);
    ExitProcess(0U);
}
