/*
 * test_o1sensor_host.c - Exhaustive host unit tests for o1sensor.c
 */
#define O1SENSOR_HOST_TEST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "o1sensor.c"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); } \
} while (0)

static uint32_t f2u(float f) {
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static void test_ieee754_decoder(void) {
    /* Accel m/s^2 -> milli-G */
    CHECK(o1s_f32_to_scaled_i32(f2u(0.0f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 0, "accel 0.0");
    CHECK(o1s_f32_to_scaled_i32(f2u(-0.0f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 0, "accel -0.0");
    CHECK(o1s_f32_to_scaled_i32(f2u(9.80665f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 1000, "accel +1G");
    CHECK(o1s_f32_to_scaled_i32(f2u(-9.80665f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == -1000, "accel -1G");
    CHECK(o1s_f32_to_scaled_i32(f2u(4.903325f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 500, "accel +0.5G");
    CHECK(o1s_f32_to_scaled_i32(f2u(-19.6133f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == -2000, "accel -2G");
    CHECK(o1s_f32_to_scaled_i32(f2u(0.00980665f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 1, "accel +1mG");

    /* Gyro rad/s -> milli-deg/s */
    CHECK(o1s_f32_to_scaled_i32(f2u(1.0f), O1S_GYRO_SCALE_NUM, O1S_GYRO_SCALE_DEN) == 57296, "gyro +1 rad/s");
    CHECK(o1s_f32_to_scaled_i32(f2u(-1.0f), O1S_GYRO_SCALE_NUM, O1S_GYRO_SCALE_DEN) == -57296, "gyro -1 rad/s");
    CHECK(o1s_f32_to_scaled_i32(f2u(3.14159265f), O1S_GYRO_SCALE_NUM, O1S_GYRO_SCALE_DEN) == 180000, "gyro +pi rad/s");

    /* Subnormal, NaN, +Inf, -Inf, huge overflow clamp */
    CHECK(o1s_f32_to_scaled_i32(0x00000001U, O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 0, "subnormal -> 0");
    CHECK(o1s_f32_to_scaled_i32(0x7FC00000U, O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 0, "NaN -> 0");
    CHECK(o1s_f32_to_scaled_i32(0x7F800000U, O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 2147483647, "+Inf clamp");
    CHECK(o1s_f32_to_scaled_i32(0xFF800000U, O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == (-2147483647 - 1), "-Inf clamp");
    CHECK(o1s_f32_to_scaled_i32(f2u(1e20f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == 2147483647, "huge + clamp");
    CHECK(o1s_f32_to_scaled_i32(f2u(-1e20f), O1S_ACCEL_SCALE_NUM, O1S_ACCEL_SCALE_DEN) == (-2147483647 - 1), "huge - clamp");
}

static void test_hid_reports_and_descriptor(void) {
    /* Descriptor sanity: balanced Collections (0xA1) vs End Collections (0xC0) */
    int depth = 0;
    size_t i = 0;
    while (i < sizeof(g_o1s_report_desc)) {
        uint8_t b = g_o1s_report_desc[i];
        uint8_t sz_code = b & 0x03U;
        size_t sz = (sz_code == 3U) ? 4U : sz_code;
        if (b == 0xA1U) depth++;
        else if (b == 0xC0U) depth--;
        CHECK(depth >= 0, "HID descriptor depth non-negative");
        i += 1U + sz;
    }
    CHECK(i == sizeof(g_o1s_report_desc), "HID descriptor exact length parse");
    CHECK(depth == 0, "HID descriptor balanced collections");

    /* Feature report pack/apply */
    O1S_SENSOR_HID_STATE st;
    o1s_hid_state_init_accel(&st);
    uint8_t fbuf[O1S_FEATURE_REPORT_LEN];
    CHECK(o1s_pack_feature_report(O1S_REPORT_ID_ACCEL, &st, fbuf, sizeof(fbuf)) == O1S_FEATURE_REPORT_LEN, "pack feature len");
    CHECK(fbuf[0] == 1 && fbuf[1] == O1S_CONN_INTEGRATED && fbuf[2] == O1S_REPORTING_ALL_EVENTS, "pack feature hdr");
    CHECK(o1s_rd32(fbuf + 5) == 20U, "pack feature interval 20ms");

    /* Modify interval & reporting state via SET_FEATURE */
    fbuf[2] = O1S_REPORTING_NO_EVENTS;
    o1s_wr32(fbuf + 5, 5U); /* should clamp to 10ms */
    CHECK(o1s_apply_feature_report(&st, fbuf, sizeof(fbuf)) == 0, "apply feature");
    CHECK(st.reporting_state == O1S_REPORTING_NO_EVENTS, "reporting updated");
    CHECK(st.report_interval_ms == 10U, "interval clamped to 10ms");

    /* Gyro feature state init & pack */
    O1S_SENSOR_HID_STATE gst;
    o1s_hid_state_init_gyro(&gst);
    CHECK(o1s_pack_feature_report(O1S_REPORT_ID_GYRO, &gst, fbuf, sizeof(fbuf)) == O1S_FEATURE_REPORT_LEN, "pack gyro feature len");
    CHECK(fbuf[0] == 2 && (int16_t)o1s_rd16(fbuf + 11) == 2000 && (int16_t)o1s_rd16(fbuf + 13) == -2000, "pack gyro range");

    /* Input report pack */
    uint8_t ibuf[O1S_INPUT_REPORT_LEN];
    CHECK(o1s_pack_input_report(O1S_REPORT_ID_ACCEL, O1S_SSTATE_READY, O1S_SEVENT_DATA_UPDATED,
                                -1000, 0, 1000, ibuf, sizeof(ibuf)) == O1S_INPUT_REPORT_LEN, "pack input len");
    CHECK(ibuf[0] == 1 && ibuf[1] == O1S_SSTATE_READY && ibuf[2] == O1S_SEVENT_DATA_UPDATED, "pack input hdr");
    CHECK((int32_t)o1s_rd32(ibuf + 3) == -1000 && (int32_t)o1s_rd32(ibuf + 11) == 1000, "pack input xyz");
}

static void test_ipc_and_adt_protocol(void) {
    /* 1. getSensorInfo request framing */
    uint8_t adt[48];
    uint32_t n = o1s_build_get_sensor_info_pkt(O1S_ANDROID_SENSOR_ACCEL, adt);
    CHECK(n == 28U, "getSensorInfo pkt len 28");
    CHECK(adt[0] == 0xA3U && adt[1] == 0x01U && o1s_rd16(adt + 2) == 0x18U, "getSensorInfo ADT hdr");
    CHECK(adt[20] == O1S_MSG_KIND_GET_INFO && o1s_rd32(adt + 24) == 1U, "getSensorInfo body");

    /* 2. Enable request framing */
    uint8_t fake_accel_id[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    uint8_t fake_gyro_id[16]  = {16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1};
    n = o1s_build_sensor_enable_pkt(fake_accel_id, O1S_SENSOR_CMD_ENABLE, 20000000ULL, 0ULL, adt);
    CHECK(n == 44U, "enable pkt len 44");
    CHECK(adt[20] == O1S_MSG_KIND_REQ && adt[24] == O1S_SENSOR_CMD_ENABLE && o1s_rd64(adt + 28) == 20000000ULL, "enable body");

    /* 3. SHM RX parsing of getSensorInfo event (event_id=4, 2 entries x 0xD4 = 424 bytes) */
    O1S_PROTO_STATE ps;
    o1s_memzero(&ps, sizeof(ps));
    uint8_t shm[2048];
    o1s_memzero(shm, sizeof(shm));
    uint32_t shm_off = 64U;
    uint32_t body_len = 0x14U + 2U * O1S_GET_INFO_ENTRY_SIZE;
    uint32_t adt_len = 4U + body_len;
    o1s_wr16(shm + shm_off, O1S_IPC_SHM_MAGIC);
    o1s_wr16(shm + shm_off + 2, (uint16_t)adt_len);
    uint8_t *p = shm + shm_off + 4;
    p[0] = 0xA2U; p[1] = 0x01U; o1s_wr16(p + 2, (uint16_t)body_len);
    p[4] = O1S_EVENT_GET_INFO_RSP;
    o1s_wr16(p + 4 + 0x12, (uint16_t)(2U * O1S_GET_INFO_ENTRY_SIZE));
    /* Entry 0 = Accel */
    memcpy(p + 4 + 0x14, fake_accel_id, 16);
    o1s_wr32(p + 4 + 0x14 + 0x90, O1S_ANDROID_SENSOR_ACCEL);
    /* Entry 1 = Gyro */
    memcpy(p + 4 + 0x14 + O1S_GET_INFO_ENTRY_SIZE, fake_gyro_id, 16);
    o1s_wr32(p + 4 + 0x14 + O1S_GET_INFO_ENTRY_SIZE + 0x90, O1S_ANDROID_SENSOR_GYRO);

    uint8_t frame[60];
    o1s_memzero(frame, sizeof(frame));
    frame[0] = 7U;
    frame[1] = O1S_IPC_FLAG_SHM;
    o1s_wr16(frame + 2, O1S_TAG_APP_ROUTER);
    o1s_wr16(frame + 6, 8U);
    o1s_wr32(frame + 8, shm_off);
    o1s_wr32(frame + 12, adt_len + 4U);

    uint16_t out_tag = 0;
    o1s_process_ipc_rx_frame(&ps, frame, shm, sizeof(shm), &out_tag, NULL);
    CHECK(out_tag == O1S_TAG_APP_ROUTER, "SHM tag parsed");
    CHECK(ps.accel_found == 1U && memcmp(ps.accel_id, fake_accel_id, 16) == 0, "Accel UUID discovered");
    CHECK(ps.gyro_found == 1U && memcmp(ps.gyro_id, fake_gyro_id, 16) == 0, "Gyro UUID discovered");
    CHECK((o1s_rd32(shm + shm_off) & 1U) == 0U, "RX SHM bit 0 cleared on release");

    /* 4. Multi-frag RX parsing of 40B Accel data event (4 + 20 + 40 = 64B -> 2 frags: 52 + 12) */
    uint8_t ev[64];
    o1s_memzero(ev, sizeof(ev));
    ev[0] = 0xA2U; ev[1] = 0x01U; o1s_wr16(ev + 2, 60U);
    ev[4] = O1S_EVENT_DATA;
    memcpy(ev + 4 + 2, fake_accel_id, 16);
    o1s_wr16(ev + 4 + 0x12, 40U);
    o1s_wr64(ev + 4 + 0x14 + 0, 123456789ULL);
    o1s_wr32(ev + 4 + 0x14 + 8, f2u(-9.80665f)); /* -1000 mG */
    o1s_wr32(ev + 4 + 0x14 + 12, f2u(0.0f));
    o1s_wr32(ev + 4 + 0x14 + 16, f2u(4.903325f)); /* +500 mG */

    uint8_t f0[60], f1[60];
    o1s_memzero(f0, 60); o1s_memzero(f1, 60);
    f0[0] = 9U; f0[1] = O1S_IPC_FLAG_FRAG | 0U; o1s_wr16(f0 + 2, O1S_TAG_APP_ROUTER); o1s_wr16(f0 + 6, 52U);
    memcpy(f0 + 8, ev, 52U);
    f1[0] = 9U; f1[1] = O1S_IPC_FLAG_FRAG | O1S_IPC_FLAG_LAST | 1U; o1s_wr16(f1 + 2, O1S_TAG_APP_ROUTER); o1s_wr16(f1 + 6, 12U);
    memcpy(f1 + 8, ev + 52, 12U);

    o1s_process_ipc_rx_frame(&ps, f0, shm, sizeof(shm), NULL, NULL);
    CHECK(ps.accel_samples == 0U, "not parsed before last frag");
    o1s_process_ipc_rx_frame(&ps, f1, shm, sizeof(shm), NULL, NULL);
    CHECK(ps.accel_samples == 1U && ps.new_accel_flag == 1U, "multi-frag accel sample parsed");
    /* Android (-1G, 0, +0.5G) -> Windows (+ay, -ax, -az) = (0, +1000, -500) mG */
    CHECK(ps.accel_mg[0] == 0 && ps.accel_mg[1] == 1000 && ps.accel_mg[2] == -500, "accel mG exact");
    CHECK(ps.accel_ts_ns == 123456789ULL, "accel ts exact");

    /* 5. Wakeup-flagged ADT_READY (0xB7 FF 00 00) + wakeup event (0xB2) + xr_ipc total-plen multi-frag + cmd_pad */
    uint8_t rdy_frame[60];
    uint8_t rdy_pay[4] = { 0xB7U, 0xFFU, 0x00U, 0x00U };
    o1s_build_ipc_short(2U, O1S_TAG_APP_ROUTER, 0U, rdy_pay, 4U, rdy_frame);
    o1s_process_ipc_rx_frame(&ps, rdy_frame, NULL, 0, &out_tag, NULL);
    CHECK(out_tag == O1S_TAG_APP_ROUTER && ps.adt_ready == 1U && ps.adt_ready_count == 1U, "ADT_READY 0xB7 FF 00 00 decoded");

    /* Wakeup-flagged multi-frag (0xB2) with xr_ipc total plen=64 on every frag & cmd_pad=2 */
    uint8_t ev_w[66];
    o1s_memzero(ev_w, sizeof(ev_w));
    ev_w[2] = 0xB2U; ev_w[3] = 0x01U; o1s_wr16(ev_w + 4, 60U);
    ev_w[6] = O1S_EVENT_DATA;
    memcpy(ev_w + 6 + 2, fake_accel_id, 16);
    o1s_wr16(ev_w + 6 + 0x12, 40U);
    o1s_wr64(ev_w + 6 + 0x14 + 0, 999999999ULL);
    o1s_wr32(ev_w + 6 + 0x14 + 8, f2u(9.80665f)); /* +1000 mG */
    uint8_t fw0[60], fw1[60];
    o1s_memzero(fw0, 60); o1s_memzero(fw1, 60);
    fw0[0] = 10U; fw0[1] = O1S_IPC_FLAG_FRAG | 0U; o1s_wr16(fw0 + 2, O1S_TAG_APP_ROUTER); fw0[4] = 2U; o1s_wr16(fw0 + 6, 66U);
    memcpy(fw0 + 8, ev_w, 52U);
    fw1[0] = 10U; fw1[1] = O1S_IPC_FLAG_FRAG | O1S_IPC_FLAG_LAST | 1U; o1s_wr16(fw1 + 2, O1S_TAG_APP_ROUTER); fw1[4] = 2U; o1s_wr16(fw1 + 6, 66U);
    memcpy(fw1 + 8, ev_w + 52, 14U);
    o1s_process_ipc_rx_frame(&ps, fw0, shm, sizeof(shm), NULL, NULL);
    o1s_process_ipc_rx_frame(&ps, fw1, shm, sizeof(shm), NULL, NULL);
    /* Android (+1G, 0, 0) upright landscape -> Windows (0, -1000, 0) mG */
    CHECK(ps.accel_samples == 2U && ps.accel_mg[0] == 0 && ps.accel_mg[1] == -1000 && ps.accel_ts_ns == 999999999ULL, "wakeup 0xB2 + total plen + cmd_pad=2 parsed");

    /* 6. Boot ACK packet (0xCB12) & tag=19 sensor-probe packet & xr_ipc short-packet flags=0x10 check */
    uint8_t bf[60];
    uint8_t ack_pay[2] = { 0x12U, 0xCBU };
    o1s_build_ipc_short(1U, O1S_TAG_BOOT, 1U, ack_pay, 2U, bf);
    CHECK((bf[1] & 0x1FU) == O1S_IPC_FLAG_LAST, "short pkt flags has O1S_IPC_FLAG_LAST (0x10)");
    uint16_t boot_ack = 0;
    o1s_process_ipc_rx_frame(&ps, bf, NULL, 0, &out_tag, &boot_ack);
    CHECK(out_tag == O1S_TAG_BOOT && boot_ack == O1S_BOOT_ACK_MAGIC, "boot ack 0xCB12");

    uint8_t dl_frame[60];
    o1s_memzero(dl_frame, sizeof(dl_frame));
    dl_frame[0] = 0x00U; dl_frame[1] = 0x10U; dl_frame[2] = 0x13U; dl_frame[3] = 0x00U;
    dl_frame[4] = 0x01U; dl_frame[5] = 0x20U; dl_frame[6] = 0x0EU; dl_frame[7] = 0x00U;
    dl_frame[8] = 0x01U;
    uint16_t dl_ack = 0xFFFFU;
    o1s_process_ipc_rx_frame(&ps, dl_frame, NULL, 0, &out_tag, &dl_ack);
    CHECK(out_tag == O1S_TAG_SENSOR_DL && dl_ack == 0xFFFFU, "tag=19 sensor probe parsed without false boot_ack");
    CHECK(dl_frame[8] == 0x01U, "tag=19 amg detected bitmask = 1");

    /* 6. bmi3xy APP DTS entry (48B live tablet firmware layout) & SPMI NS fence */
    uint8_t amg[48];
    o1s_build_bmi3xy_app_dts(amg);
    CHECK(o1s_rd16(amg + 0) == 8000U && o1s_rd16(amg + 2) == 0U, "bmi3xy bus_speed_khz=8000 @ +0, chip_id_addr=0 @ +2");
    CHECK(amg[5] == 2U && amg[6] == 10U && amg[4] == 0x41U, "bmi3xy SPI10 chip_id 0x41");
    CHECK(memcmp(amg + 8, "bmi3xy", 7) == 0, "bmi3xy driver_id");
    CHECK(amg[0x17] == 0U, "bmi3xy sensor_index=0 @ +0x17");
    CHECK(amg[0x1C] == 0U && amg[0x1D] == 0U && amg[0x1E] == 0U && amg[0x1F] == 0U, "bmi3xy +0x1C..+0x1F clean zero");
    CHECK(amg[0x2A] == 2U && amg[0x2B] == 4U && amg[0x2C] == 5U && amg[0x2D] == 0x0DU, "bmi3xy 48B orientation & irq @ +0x2A..+0x2D");

    CHECK(o1s_spmi_addr_safe(0x0A00U, 1U) == 1, "SPMI lldo3 safe");
    CHECK(o1s_spmi_addr_safe(0x1FFFU, 1U) == 1, "SPMI 0x1FFF safe");
    CHECK(o1s_spmi_addr_safe(0x2000U, 1U) == 0, "SPMI 0x2000 blocked");
    CHECK(o1s_spmi_addr_safe(0x1FFEU, 4U) == 0, "SPMI straddle blocked");

    /* 7. HyperOS 4.0 (OS4.0.7.0) 4-byte uint32_t sensor_id protocol tests */
    uint8_t adt4[48];
    uint32_t n4 = o1s_build_get_sensor_info_pkt_os4(O1S_ANDROID_SENSOR_ACCEL, adt4);
    CHECK(n4 == 16U, "OS4 getSensorInfo pkt len 16");
    CHECK(adt4[0] == 0xA3U && adt4[1] == 0x01U && o1s_rd16(adt4 + 2) == 0x0CU, "OS4 getSensorInfo ADT hdr");
    CHECK(o1s_rd32(adt4 + 4) == 0x51U && adt4[8] == 2U && o1s_rd16(adt4 + 10) == 4U && o1s_rd32(adt4 + 12) == 1U, "OS4 getSensorInfo body");

    n4 = o1s_build_sensor_enable_pkt_os4(0x00000004U, O1S_SENSOR_CMD_ENABLE, 20000000ULL, 0ULL, adt4);
    CHECK(n4 == 32U, "OS4 enable pkt len 32");
    CHECK(adt4[0] == 0xA3U && o1s_rd16(adt4 + 2) == 0x1CU, "OS4 enable ADT hdr");
    CHECK(o1s_rd32(adt4 + 4) == 4U && adt4[8] == 1U && o1s_rd16(adt4 + 10) == 0x14U, "OS4 enable req hdr");
    CHECK(adt4[12] == 1U && adt4[13] == 0U && o1s_rd16(adt4 + 14) == 0x10U && o1s_rd64(adt4 + 16) == 20000000ULL, "OS4 enable body");

    O1S_PROTO_STATE ps4;
    o1s_memzero(&ps4, sizeof(ps4));
    uint8_t shm4[2048];
    o1s_memzero(shm4, sizeof(shm4));
    uint32_t body4 = 8U + 2U * O1S_GET_INFO_ENTRY_OS4;
    uint32_t adt4_len = 4U + body4;
    o1s_wr16(shm4 + 64, O1S_IPC_SHM_MAGIC);
    o1s_wr16(shm4 + 66, (uint16_t)adt4_len);
    uint8_t *p4 = shm4 + 68;
    p4[0] = 0xA2U; p4[1] = 0x01U; o1s_wr16(p4 + 2, (uint16_t)body4);
    p4[4] = O1S_EVENT_GET_INFO_RSP; p4[5] = 0U;
    o1s_wr16(p4 + 6, (uint16_t)(2U * O1S_GET_INFO_ENTRY_OS4));
    o1s_wr32(p4 + 8, O1S_GET_INFO_ID_OS4);
    /* Entry 0 = Accel id=0x04, type=1 at +0x8C */
    o1s_wr32(p4 + 12 + 0x00, 0x00000004U);
    o1s_wr32(p4 + 12 + 0x84, 142926U); /* version */
    o1s_wr32(p4 + 12 + 0x8C, O1S_ANDROID_SENSOR_ACCEL);
    /* Entry 1 = Gyro id=0x10, type=4 at +0x8C */
    o1s_wr32(p4 + 12 + O1S_GET_INFO_ENTRY_OS4 + 0x00, 0x00000010U);
    o1s_wr32(p4 + 12 + O1S_GET_INFO_ENTRY_OS4 + 0x8C, O1S_ANDROID_SENSOR_GYRO);

    uint8_t fr4[60];
    o1s_memzero(fr4, sizeof(fr4));
    fr4[0] = 3U; fr4[1] = O1S_IPC_FLAG_SHM | O1S_IPC_FLAG_LAST;
    o1s_wr16(fr4 + 2, O1S_TAG_APP_ROUTER); o1s_wr16(fr4 + 6, 8U);
    o1s_wr32(fr4 + 8, 64U); o1s_wr32(fr4 + 12, adt4_len + 4U);
    o1s_process_ipc_rx_frame(&ps4, fr4, shm4, sizeof(shm4), &out_tag, NULL);
    CHECK(ps4.proto_ver == 4U, "OS4 auto-detected");
    CHECK(ps4.accel_found == 1U && o1s_rd32(ps4.accel_id) == 0x04U, "OS4 Accel u32 ID discovered");
    CHECK(ps4.gyro_found == 1U && o1s_rd32(ps4.gyro_id) == 0x10U, "OS4 Gyro u32 ID discovered");

    /* OS4 40B sample event: 4B ADT + 8B ev hdr + 40B sample = 52B -> fits in ONE short IPC burst! */
    uint8_t ev4[52];
    o1s_memzero(ev4, sizeof(ev4));
    ev4[0] = 0xA2U; ev4[1] = 0x01U; o1s_wr16(ev4 + 2, 48U);
    ev4[4] = O1S_EVENT_DATA; ev4[5] = 0U; o1s_wr16(ev4 + 6, 40U); o1s_wr32(ev4 + 8, 0x04U);
    o1s_wr64(ev4 + 12 + 0, 555666777ULL);
    o1s_wr32(ev4 + 12 + 8, f2u(0.0f));
    o1s_wr32(ev4 + 12 + 12, f2u(9.80665f));
    o1s_wr32(ev4 + 12 + 16, f2u(-4.903325f));
    uint8_t sf4[60];
    o1s_build_ipc_short(4U, O1S_TAG_APP_ROUTER, 0U, ev4, 52U, sf4);
    o1s_process_ipc_rx_frame(&ps4, sf4, NULL, 0, NULL, NULL);
    /* Android (0, +1G, -0.5G) -> Windows (+ay, -ax, -az) = (+1000, 0, +500) mG */
    CHECK(ps4.accel_samples == 1U && ps4.accel_mg[0] == 1000 && ps4.accel_mg[1] == 0 && ps4.accel_mg[2] == 500, "OS4 single-burst 52B accel sample parsed");
    CHECK(ps4.accel_ts_ns == 555666777ULL, "OS4 accel ts exact");
}

int main(void) {
    test_ieee754_decoder();
    test_hid_reports_and_descriptor();
    test_ipc_and_adt_protocol();
    printf("test_o1sensor_host: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
