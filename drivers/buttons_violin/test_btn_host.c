#define O1BTN_HOST_TEST 1
#include "o1btn.c"
#include <assert.h>
#include <stdio.h>

static void test_report_descriptor(void)
{
    /* Verify Consumer Control (0x0C/0x01) + System Control (0x01/0x80) descriptor structure */
    size_t len = sizeof(g_o1btn_report_desc);
    assert(len == 60u);

    int depth = 0, tlc_count = 0;
    int saw_rid1 = 0, saw_rid2 = 0;
    int saw_vol_up = 0, saw_vol_dn = 0, saw_pwr = 0, saw_sleep = 0, saw_wake = 0;
    uint32_t cur_rid = 0, cur_rsize = 0, cur_rcnt = 0, bits_rid1 = 0, bits_rid2 = 0;
    uint32_t cur_up = 0;

    for (size_t i = 0; i < len; ) {
        uint8_t b = g_o1btn_report_desc[i++];
        uint8_t sz = (b & 3u);
        if (sz == 3u) sz = 4u;
        uint8_t tag = (b >> 2);
        uint32_t val = 0;
        for (uint8_t k = 0; k < sz; ++k) {
            assert(i < len);
            val |= ((uint32_t)g_o1btn_report_desc[i++] << (k * 8u));
        }
        if (tag == 0x28u) { /* Collection */
            if (depth == 0) tlc_count++;
            depth++;
        } else if (tag == 0x30u) { /* End Collection */
            depth--;
            assert(depth >= 0);
        } else if (tag == 0x01u) { /* Usage Page */
            cur_up = val;
        } else if (tag == 0x02u) { /* Usage */
            if (cur_up == 0x0Cu && val == 0xE9u) saw_vol_up = 1;
            if (cur_up == 0x0Cu && val == 0xEAu) saw_vol_dn = 1;
            if (cur_up == 0x01u && val == 0x81u) saw_pwr = 1;
            if (cur_up == 0x01u && val == 0x82u) saw_sleep = 1;
            if (cur_up == 0x01u && val == 0x83u) saw_wake = 1;
        } else if (tag == 0x21u) { /* Report ID */
            cur_rid = val;
            if (val == BTN_RID_CONSUMER) saw_rid1 = 1;
            if (val == BTN_RID_SYSCTRL)  saw_rid2 = 1;
        } else if (tag == 0x1Du) { /* Report Size */
            cur_rsize = val;
        } else if (tag == 0x25u) { /* Report Count */
            cur_rcnt = val;
        } else if (tag == 0x20u) { /* Input */
            if (cur_rid == BTN_RID_CONSUMER) bits_rid1 += cur_rsize * cur_rcnt;
            if (cur_rid == BTN_RID_SYSCTRL)  bits_rid2 += cur_rsize * cur_rcnt;
        }
    }
    assert(depth == 0);
    assert(tlc_count == 2);
    assert(saw_rid1 && saw_rid2);
    assert(saw_vol_up && saw_vol_dn && saw_pwr && saw_sleep && saw_wake);
    assert(bits_rid1 == 8u);
    assert(bits_rid2 == 8u);
    printf("[PASS] o1btn HID descriptor: 2 TLCs (Consumer 0xE9/0xEA + SysCtrl 0x81/0x82/0x83), 8b each\n");
}

static void test_spmi_cmd_and_decode(void)
{
    /* Verify SPMI Ch1 read command format matches o1touch/o1pogo/O1PmicKeyDxe */
    uint32_t cmd = btn_build_spmi_read_cmd(SPMI_SID, PMIC_REG_PCTRL_STATUS3);
    assert(cmd == 0x8F0E0438u);

    /* Stage-2A proved idle PCTRL_STATUS3 = 0x39 (bits 5:3 HIGH = all released) */
    assert(btn_decode_pmic_active_low(0x39u) == 0u);
    assert(btn_decode_pmic_active_low(0x29u) == (1u << BTN_IDX_VOL_UP));   /* bit4 LOW */
    assert(btn_decode_pmic_active_low(0x31u) == (1u << BTN_IDX_VOL_DOWN)); /* bit3 LOW */
    assert(btn_decode_pmic_active_low(0x19u) == (1u << BTN_IDX_POWER));    /* bit5 LOW */
    assert(btn_decode_pmic_active_low(0x01u) == 0x07u);                    /* all 3 LOW */
    printf("[PASS] SPMI Ch1 cmd=0x%08X & PCTRL_STATUS3(0x0E04) active-LOW decode verified\n", cmd);
}

static void test_debounce_and_reports(void)
{
    BTN_STATE st;
    BTN_STEP_OUT out;

    /* 1. Boot with Power already held (0x19): must ignore until released once */
    btn_state_init(&st, 0x19u);
    assert(st.ignore_until_rel[BTN_IDX_POWER] == 1u);
    assert(st.ignore_until_rel[BTN_IDX_VOL_UP] == 0u);
    btn_state_step(&st, 0x19u, &out);
    assert(out.report_count == 0u);
    btn_state_step(&st, 0x19u, &out);
    assert(out.report_count == 0u);

    /* Release Power (0x39) -> clears ignore flag, emits nothing */
    btn_state_step(&st, 0x39u, &out);
    assert(st.ignore_until_rel[BTN_IDX_POWER] == 0u);
    assert(out.report_count == 0u);

    /* 2. Single-tick glitch on VolUp must be rejected */
    btn_state_step(&st, 0x29u, &out);
    assert(out.report_count == 0u);
    btn_state_step(&st, 0x39u, &out);
    assert(out.report_count == 0u);

    /* 3. Two-tick press on VolUp -> emits Consumer [0x01, 0x01] */
    btn_state_step(&st, 0x29u, &out);
    assert(out.report_count == 0u);
    btn_state_step(&st, 0x29u, &out);
    assert(out.report_count == 1u);
    assert(out.reports[0].len == 2u);
    assert(out.reports[0].data[0] == BTN_RID_CONSUMER && out.reports[0].data[1] == BTN_CONSUMER_VOL_UP);

    /* Held steady -> no duplicate report */
    btn_state_step(&st, 0x29u, &out);
    assert(out.report_count == 0u);

    /* 4. Release VolUp (2 ticks) -> emits Consumer [0x01, 0x00] */
    btn_state_step(&st, 0x39u, &out);
    assert(out.report_count == 0u);
    btn_state_step(&st, 0x39u, &out);
    assert(out.report_count == 1u);
    assert(out.reports[0].data[0] == BTN_RID_CONSUMER && out.reports[0].data[1] == 0x00u);

    /* 5. Simultaneous Power + VolDown press -> emits BOTH Consumer [0x01, 0x02] and SysCtrl [0x02, 0x01] */
    btn_state_step(&st, 0x11u, &out);
    assert(out.report_count == 0u);
    btn_state_step(&st, 0x11u, &out);
    assert(out.report_count == 2u);
    assert(out.reports[0].data[0] == BTN_RID_CONSUMER && out.reports[0].data[1] == BTN_CONSUMER_VOL_DOWN);
    assert(out.reports[1].data[0] == BTN_RID_SYSCTRL  && out.reports[1].data[1] == BTN_SYSCTRL_POWER_DOWN);

    /* 6. Forced release on stop -> clears both reports */
    btn_state_release_all(&st, &out);
    assert(out.report_count == 2u);
    assert(out.reports[0].data[0] == BTN_RID_CONSUMER && out.reports[0].data[1] == 0x00u);
    assert(out.reports[1].data[0] == BTN_RID_SYSCTRL  && out.reports[1].data[1] == 0x00u);
    printf("[PASS] Debounce, startup-held suppression, combo & stop-release state machine verified\n");
}

int main(void)
{
    test_report_descriptor();
    test_spmi_cmd_and_decode();
    test_debounce_and_reports();
    return 0;
}
