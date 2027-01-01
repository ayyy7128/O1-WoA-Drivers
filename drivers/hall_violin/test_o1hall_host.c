/*
 * test_o1hall_host.c — Comprehensive host unit tests for o1hall.c state machine,
 *                      PRJ-060 MMIO guards, HID report formatting, debounce,
 *                      boot-closed suppression, table_hall suppression, and cooldown.
 */

#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define O1HALL_HOST_TEST 1
#include "o1hall.c"

/* Helper to build EXT_PORTA word: active-LOW bits 4 (lid) and 10 (table) */
static uint32_t make_ext(int lid_closed, int table_active)
{
    uint32_t v = 0xFFFF0000u | (1u << O1HALL_LID_GPIO_BIT) | (1u << O1HALL_TABLE_GPIO_BIT);
    if (lid_closed)   v &= ~(1u << O1HALL_LID_GPIO_BIT);
    if (table_active) v &= ~(1u << O1HALL_TABLE_GPIO_BIT);
    return v;
}

static void test_prj060_and_gpio_guards(void)
{
    /* Verified NS offsets for PAD_GPIO_004 (+0x2C) and PAD_GPIO_010 (+0x40) */
    assert(o1hall_ns_mmio_off_is_safe(O1HALL_LPIS_OFF_GPIO_004) == 1);
    assert(o1hall_ns_mmio_off_is_safe(O1HALL_LPIS_OFF_GPIO_010) == 1);
    assert(o1hall_ns_mmio_off_is_safe(0x0000u) == 1);
    assert(o1hall_ns_mmio_off_is_safe(0x07FCu) == 1);

    /* PRJ-060 Red Line: >= 0x800 and unaligned MUST be rejected */
    assert(o1hall_ns_mmio_off_is_safe(0x0800u) == 0);
    assert(o1hall_ns_mmio_off_is_safe(0x0830u) == 0); /* PAD_GPIO_005 secure */
    assert(o1hall_ns_mmio_off_is_safe(0x002Du) == 0); /* unaligned */

    /* LPIS GPIO0 bounds (0x00..0x7C) */
    assert(o1hall_gpio_mmio_off_is_safe(O1HALL_DW_GPIO_DDR_OFF) == 1);
    assert(o1hall_gpio_mmio_off_is_safe(O1HALL_DW_GPIO_EXT_OFF) == 1);
    assert(o1hall_gpio_mmio_off_is_safe(0x0080u) == 0);
    assert(o1hall_gpio_mmio_off_is_safe(0x0052u) == 0);
}

static void test_decode_active_low(void)
{
    uint8_t lid = 9, tbl = 9;
    o1hall_decode_ext_porta(make_ext(0, 0), &lid, &tbl);
    assert(lid == 0 && tbl == 0);

    o1hall_decode_ext_porta(make_ext(1, 0), &lid, &tbl);
    assert(lid == 1 && tbl == 0);

    o1hall_decode_ext_porta(make_ext(0, 1), &lid, &tbl);
    assert(lid == 0 && tbl == 1);

    o1hall_decode_ext_porta(make_ext(1, 1), &lid, &tbl);
    assert(lid == 1 && tbl == 1);
}

static void test_debounce_win_l_and_wake(void)
{
    O1HALL_LOGIC st;
    O1HALL_HID_REPORT reps[O1HALL_MAX_EVENTS_PER_TICK];
    o1hall_logic_init(&st);

    /* Seed open */
    assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    assert(st.initialized == 1u && st.lid_stable == 0u && st.boot_suppressed == 0u);

    /* 60ms glitch (3 ticks < 80ms) must NOT trigger close */
    for (int i = 0; i < 3; ++i) {
        assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
        assert(st.lid_stable == 0u);
    }
    /* Return open resets debounce */
    assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    assert(st.lid_debounce_ms == 0u && st.close_count == 0u);

    /* Stable 80ms close (4 ticks of 20ms) -> Win+L press on 4th tick */
    for (int i = 0; i < 3; ++i) {
        assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    }
    uint32_t n = o1hall_logic_step(&st, make_ext(1, 0), 20u, reps);
    assert(n == 1u);
    assert(st.lid_stable == 1u && st.close_count == 1u);
    assert(reps[0].len == O1HALL_HID_KBD_REPORT_BYTES);
    assert(reps[0].bytes[0] == O1HALL_HID_REPORT_ID_KEYBOARD);
    assert(reps[0].bytes[1] == O1HALL_HID_KBD_MOD_LGUI); /* 0x08 */
    assert(reps[0].bytes[2] == 0x00u);
    assert(reps[0].bytes[3] == O1HALL_HID_KBD_KEY_L);    /* 0x0F */

    /* Hold 40ms: tick +20ms still held, tick +40ms emits clean release */
    assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    n = o1hall_logic_step(&st, make_ext(1, 0), 20u, reps);
    assert(n == 1u);
    assert(reps[0].len == O1HALL_HID_KBD_REPORT_BYTES);
    assert(reps[0].bytes[0] == O1HALL_HID_REPORT_ID_KEYBOARD);
    assert(reps[0].bytes[1] == 0x00u && reps[0].bytes[3] == 0x00u);

    /* Open for 80ms -> Left Shift wake tap (0x02) held 30ms then released */
    for (int i = 0; i < 3; ++i) {
        assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    }
    n = o1hall_logic_step(&st, make_ext(0, 0), 20u, reps);
    assert(n == 1u);
    assert(st.lid_stable == 0u && st.open_count == 1u);
    assert(reps[0].len == O1HALL_HID_KBD_REPORT_BYTES);
    assert(reps[0].bytes[0] == O1HALL_HID_REPORT_ID_KEYBOARD);
    assert(reps[0].bytes[1] == O1HALL_HID_KBD_MOD_LSHIFT);
    assert(reps[0].bytes[3] == 0x00u);

    /* Release after >= 30ms (on 10ms ticks: +10, +20 still held; +30 releases) */
    assert(o1hall_logic_step(&st, make_ext(0, 0), 10u, reps) == 0u);
    assert(o1hall_logic_step(&st, make_ext(0, 0), 10u, reps) == 0u);
    n = o1hall_logic_step(&st, make_ext(0, 0), 10u, reps);
    assert(n == 1u);
    assert(reps[0].bytes[0] == O1HALL_HID_REPORT_ID_KEYBOARD);
    assert(reps[0].bytes[1] == 0x00u && reps[0].bytes[3] == 0x00u);
}

static void test_boot_closed_suppression(void)
{
    O1HALL_LOGIC st;
    O1HALL_HID_REPORT reps[O1HALL_MAX_EVENTS_PER_TICK];
    o1hall_logic_init(&st);

    /* Boot with cover already closed */
    assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    assert(st.boot_suppressed == 1u && st.lid_stable == 1u && st.close_count == 0u);

    /* Staying closed for 2 seconds emits ZERO reports */
    for (int i = 0; i < 100; ++i) {
        assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    }
    assert(st.close_count == 0u && st.boot_suppressed == 1u);

    /* First open clears boot_suppressed without spurious wake tap */
    for (int i = 0; i < 4; ++i) {
        assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    }
    assert(st.lid_stable == 0u && st.boot_suppressed == 0u && st.open_count == 1u);

    /* Subsequent close triggers Win+L normally */
    for (int i = 0; i < 3; ++i) {
        assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    }
    uint32_t n = o1hall_logic_step(&st, make_ext(1, 0), 20u, reps);
    assert(n == 1u && reps[0].bytes[1] == O1HALL_HID_KBD_MOD_LGUI && reps[0].bytes[3] == O1HALL_HID_KBD_KEY_L);
}

static void test_close_action_sleep_and_monitor_only(void)
{
    O1HALL_LOGIC st;
    O1HALL_HID_REPORT reps[O1HALL_MAX_EVENTS_PER_TICK];
    o1hall_logic_init(&st);
    st.close_action = O1HALL_CLOSE_ACTION_SYS_SLEEP;
    st.wake_on_open = 0u;

    assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    for (int i = 0; i < 3; ++i) {
        assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    }
    uint32_t n = o1hall_logic_step(&st, make_ext(1, 0), 20u, reps);
    assert(n == 2u);
    assert(reps[0].len == O1HALL_HID_SYS_REPORT_BYTES);
    assert(reps[0].bytes[0] == O1HALL_HID_REPORT_ID_SYSTEM);
    assert(reps[0].bytes[1] == O1HALL_HID_SYS_SLEEP);
    assert(reps[1].len == O1HALL_HID_SYS_REPORT_BYTES);
    assert(reps[1].bytes[0] == O1HALL_HID_REPORT_ID_SYSTEM);
    assert(reps[1].bytes[1] == 0x00u);

    /* Open with WakeOnOpen=0 emits 0 reports */
    for (int i = 0; i < 4; ++i) {
        assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    }
    assert(st.open_count == 1u);

    /* Wait out cooldown, switch to CloseAction=0 (monitor-only) */
    for (int i = 0; i < 60; ++i) {
        assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    }
    st.close_action = O1HALL_CLOSE_ACTION_NONE;
    for (int i = 0; i < 4; ++i) {
        assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    }
    assert(st.close_count == 2u);
}

static void test_table_hall_suppression(void)
{
    O1HALL_LOGIC st;
    O1HALL_HID_REPORT reps[O1HALL_MAX_EVENTS_PER_TICK];
    o1hall_logic_init(&st);

    assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);

    /* Simultaneous table_hall + lid_hall assertion: table_hall debounces first and suppresses lid close */
    for (int i = 0; i < 4; ++i) {
        assert(o1hall_logic_step(&st, make_ext(1, 1), 20u, reps) == 0u);
    }
    assert(st.table_stable == 1u && st.table_count == 1u);
    assert(st.lid_stable == 1u && st.close_count == 1u);
    assert(st.close_suppressed_table_cnt == 1u);

    /* Lid open while table_active=1 also does not emit spurious wake tap */
    for (int i = 0; i < 4; ++i) {
        assert(o1hall_logic_step(&st, make_ext(0, 1), 20u, reps) == 0u);
    }
    assert(st.open_count == 1u);

    /* Disable IgnoreWhenTable -> lid close now emits Win+L even with table_active=1 */
    st.ignore_when_table = 0u;
    for (int i = 0; i < 3; ++i) {
        assert(o1hall_logic_step(&st, make_ext(1, 1), 20u, reps) == 0u);
    }
    uint32_t n = o1hall_logic_step(&st, make_ext(1, 1), 20u, reps);
    assert(n == 1u && reps[0].bytes[0] == O1HALL_HID_REPORT_ID_KEYBOARD);
    assert(reps[0].bytes[1] == O1HALL_HID_KBD_MOD_LGUI && reps[0].bytes[3] == O1HALL_HID_KBD_KEY_L);
}

static void test_cooldown_anti_bounce_storm(void)
{
    O1HALL_LOGIC st;
    O1HALL_HID_REPORT reps[O1HALL_MAX_EVENTS_PER_TICK];
    o1hall_logic_init(&st);
    st.wake_on_open = 0u;

    assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);

    /* First close triggers Win+L + starts 1000ms cooldown */
    for (int i = 0; i < 3; ++i) assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 1u);
    /* Release Win+L after 40ms */
    assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 1u);

    /* Quickly open (80ms) and close again (80ms): still well inside 1000ms cooldown! */
    for (int i = 0; i < 4; ++i) assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    for (int i = 0; i < 4; ++i) assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    assert(st.close_count == 2u && st.close_suppressed_cooldown_cnt == 1u);

    /* Open and let cooldown fully expire (> 1000ms) */
    for (int i = 0; i < 4; ++i) assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    for (int i = 0; i < 50; ++i) assert(o1hall_logic_step(&st, make_ext(0, 0), 20u, reps) == 0u);
    assert(st.close_cooldown_ms_left == 0u);

    /* Next close triggers Win+L again */
    for (int i = 0; i < 3; ++i) assert(o1hall_logic_step(&st, make_ext(1, 0), 20u, reps) == 0u);
    uint32_t n = o1hall_logic_step(&st, make_ext(1, 0), 20u, reps);
    assert(n == 1u && reps[0].bytes[1] == O1HALL_HID_KBD_MOD_LGUI && reps[0].bytes[3] == O1HALL_HID_KBD_KEY_L);
    assert(st.close_count == 3u && st.close_suppressed_cooldown_cnt == 1u);
}

static void test_hid_descriptor_sanity(void)
{
    /* Verify report descriptor contains Report IDs 1, 2, 3 and System Sleep usage 0x82 */
    int found_id1 = 0, found_id2 = 0, found_id3 = 0, found_sleep = 0;
    for (size_t i = 0; i + 1 < sizeof(g_o1hall_report_desc); ++i) {
        if (g_o1hall_report_desc[i] == 0x85 && g_o1hall_report_desc[i + 1] == 1) found_id1 = 1;
        if (g_o1hall_report_desc[i] == 0x85 && g_o1hall_report_desc[i + 1] == 2) found_id2 = 1;
        if (g_o1hall_report_desc[i] == 0x85 && g_o1hall_report_desc[i + 1] == 3) found_id3 = 1;
        if (g_o1hall_report_desc[i] == 0x09 && g_o1hall_report_desc[i + 1] == 0x82) found_sleep = 1;
    }
    assert(found_id1 && found_id2 && found_id3 && found_sleep);
}

int main(void)
{
    test_prj060_and_gpio_guards();
    test_decode_active_low();
    test_debounce_win_l_and_wake();
    test_boot_closed_suppression();
    test_close_action_sleep_and_monitor_only();
    test_table_hall_suppression();
    test_cooldown_anti_bounce_storm();
    test_hid_descriptor_sanity();
    printf("[PASS Gate 1] test_o1hall_host: all 8 unit test suites passed!\n");
    return 0;
}
