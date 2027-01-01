/*
 * o1audioctl.c — Zero-CRT ARM64 CLI for Xiaomi Pad 7S Pro (violin) Audio Bringup & Mic Diagnostics
 * Usage: o1audioctl.exe [probe | boot | ping | tone | mute | log | mic-status | mic-record <sec> <out.wav>]
 */

#include <stdint.h>
#include "o1audio_violin_ioctl.h"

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
#define CREATE_ALWAYS        2u
#define OPEN_EXISTING        3u
#define MEM_COMMIT           0x1000u
#define MEM_RESERVE          0x2000u
#define MEM_RELEASE          0x8000u
#define PAGE_READWRITE       0x04u

__declspec(dllimport) HANDLE  GetStdHandle(DWORD);
__declspec(dllimport) BOOL    WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
__declspec(dllimport) HANDLE  CreateFileW(const WCHAR *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
__declspec(dllimport) BOOL    DeviceIoControl(HANDLE, DWORD, void *, DWORD, void *, DWORD, DWORD *, void *);
__declspec(dllimport) BOOL    CloseHandle(HANDLE);
__declspec(dllimport) DWORD   GetLastError(void);
__declspec(dllimport) WCHAR  *GetCommandLineW(void);
__declspec(dllimport) void   *VirtualAlloc(void *, uint64_t, DWORD, DWORD);
__declspec(dllimport) BOOL    VirtualFree(void *, uint64_t, DWORD);
__declspec(dllimport) void    ExitProcess(DWORD);

static HANDLE g_out;

static void pstr(const char *s) {
    DWORD n = 0;
    while (s[n]) n++;
    if (n) { DWORD w = 0; WriteFile(g_out, s, n, &w, (void *)0); }
}

static void phex(uint32_t v) {
    static const char hx[] = "0123456789ABCDEF";
    char b[11];
    b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < 8; ++i) b[2 + i] = hx[(v >> ((7 - i) * 4)) & 0xFu];
    b[10] = 0;
    pstr(b);
}

static void pdec(int32_t v) {
    char b[16];
    int p = 0;
    uint32_t u = (v < 0) ? (uint32_t)(-v) : (uint32_t)v;
    if (v < 0) pstr("-");
    if (u == 0u) { pstr("0"); return; }
    while (u) { b[p++] = (char)('0' + (u % 10u)); u /= 10u; }
    while (p > 0) { char c[2] = { b[--p], 0 }; pstr(c); }
}

static int w_contains(const WCHAR *hay, const char *needle) {
    for (int i = 0; hay[i]; ++i) {
        int j = 0;
        while (needle[j]) {
            WCHAR c = hay[i + j];
            if (c >= 'A' && c <= 'Z') c = (WCHAR)(c + 32);
            if (c != (WCHAR)needle[j]) break;
            j++;
        }
        if (!needle[j]) return 1;
    }
    return 0;
}

static const WCHAR *w_find_after(const WCHAR *hay, const char *needle) {
    for (int i = 0; hay[i]; ++i) {
        int j = 0;
        while (needle[j]) {
            WCHAR c = hay[i + j];
            if (c >= 'A' && c <= 'Z') c = (WCHAR)(c + 32);
            if (c != (WCHAR)needle[j]) break;
            j++;
        }
        if (!needle[j]) return &hay[i + j];
    }
    return (const WCHAR *)0;
}

static void put_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static int write_wav_file(const WCHAR *path, uint32_t rate, uint16_t ch, uint16_t bits,
                          const uint8_t *pcm, uint32_t pcm_bytes)
{
    HANDLE f = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, (void *)0, CREATE_ALWAYS, 0u, (HANDLE)0);
    if (f == INVALID_HANDLE_VALUE) return -1;
    uint8_t hdr[44];
    hdr[0]='R'; hdr[1]='I'; hdr[2]='F'; hdr[3]='F';
    put_u32_le(&hdr[4], 36u + pcm_bytes);
    hdr[8]='W'; hdr[9]='A'; hdr[10]='V'; hdr[11]='E';
    hdr[12]='f'; hdr[13]='m'; hdr[14]='t'; hdr[15]=' ';
    put_u32_le(&hdr[16], 16u);
    put_u16_le(&hdr[20], 1u);
    put_u16_le(&hdr[22], ch);
    put_u32_le(&hdr[24], rate);
    uint16_t blk = (uint16_t)(ch * (bits / 8u));
    put_u32_le(&hdr[28], rate * blk);
    put_u16_le(&hdr[32], blk);
    put_u16_le(&hdr[34], bits);
    hdr[36]='d'; hdr[37]='a'; hdr[38]='t'; hdr[39]='a';
    put_u32_le(&hdr[40], pcm_bytes);
    DWORD w = 0;
    BOOL ok = WriteFile(f, hdr, 44u, &w, (void *)0);
    if (ok && pcm_bytes > 0u) ok = WriteFile(f, pcm, pcm_bytes, &w, (void *)0);
    CloseHandle(f);
    return ok ? 0 : -2;
}

void mainCRTStartup(void) {
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    WCHAR *cmd = GetCommandLineW();

    HANDLE h = CreateFileW(O1AUD_DEVICE_PATH_W, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, (void *)0,
                           OPEN_EXISTING, 0u, (HANDLE)0);
    if (h == INVALID_HANDLE_VALUE) {
        pstr("ERROR: Cannot open \\\\.\\O1AudioViolin (err=");
        pdec((int32_t)GetLastError());
        pstr(")\r\n");
        ExitProcess(1u);
    }

    DWORD ret = 0;
    if (w_contains(cmd, "boot")) {
        O1AudBootResult r;
        if (!DeviceIoControl(h, IOCTL_O1AUD_ADSP_BOOT, (void *)0, 0, &r, sizeof(r), &ret, (void *)0)) {
            pstr("IOCTL_O1AUD_ADSP_BOOT failed err="); pdec((int32_t)GetLastError()); pstr("\r\n");
        } else {
            pstr("=== ADSP BOOT ===\r\n");
            pstr("rc="); pdec(r.rc);
            pstr(" pre_a0="); phex(r.pre_status_a0);
            pstr(" post_a0="); phex(r.post_status_a0);
            pstr(" vote_ack="); phex(r.vote_ack_word);
            pstr(" poll_ms="); pdec((int32_t)r.poll_ms); pstr("\r\n");
            pstr("img0="); phex(r.img_first_word);
            pstr(" run0="); phex(r.run_first_word);
            pstr(" tx_wr="); pdec((int32_t)r.ipc_tx_wr_idx);
            pstr(" rx_wr="); pdec((int32_t)r.ipc_rx_wr_idx);
            pstr(" rx_cnt="); pdec((int32_t)r.ipc_rx_count); pstr("\r\n");
            pstr("ipcm_mis="); phex(r.ipcm_mis);
            pstr(" ipcm_ris="); phex(r.ipcm_ris); pstr("\r\n");
        }
    } else if (w_contains(cmd, "ping")) {
        O1AudPingResult r;
        if (!DeviceIoControl(h, IOCTL_O1AUD_ADSP_PING, (void *)0, 0, &r, sizeof(r), &ret, (void *)0)) {
            pstr("IOCTL_O1AUD_ADSP_PING failed err="); pdec((int32_t)GetLastError()); pstr("\r\n");
        } else {
            pstr("=== ADSP PING ===\r\n");
            pstr("rc="); pdec(r.rc);
            pstr(" tx_ack="); pdec((int32_t)r.tx_ack_ok);
            pstr(" rx_seen="); pdec((int32_t)r.rx_seen);
            pstr(" tx_cnt="); pdec((int32_t)r.tx_count);
            pstr(" rx_cnt="); pdec((int32_t)r.rx_count_before); pstr("->"); pdec((int32_t)r.rx_count_after);
            pstr(" a0="); phex(r.lpis_actrl_a0); pstr("\r\n");
            pstr("rx_dat:");
            for (int i = 0; i < 6; ++i) { pstr(" "); phex(r.ipcm_rx_words[i]); }
            pstr("\r\n");
        }
    } else if (w_contains(cmd, "tone")) {
        O1AudToneResult r;
        pstr("Playing safe 440Hz tone (-18 dB, 1.5s) on 6x CS35L43...\r\n");
        if (!DeviceIoControl(h, IOCTL_O1AUD_PLAY_TONE, (void *)0, 0, &r, sizeof(r), &ret, (void *)0)) {
            pstr("IOCTL_O1AUD_PLAY_TONE failed err="); pdec((int32_t)GetLastError()); pstr("\r\n");
        } else {
            pstr("=== TONE RESULT ===\r\n");
            pstr("rc="); pdec(r.rc);
            pstr(" ring_pa="); phex(r.ring_pa);
            pstr(" ack(up/st/sp)="); pdec((int32_t)r.startup_ack); pstr("/");
            pdec((int32_t)r.start_ack); pstr("/"); pdec((int32_t)r.stop_ack); pstr("\r\n");
            pstr("amps_en="); pdec((int32_t)r.amps_enabled); pstr("/6");
            pstr(" periods="); pdec((int32_t)r.periods_pushed);
            pstr(" rx="); pdec((int32_t)r.rx_count_before); pstr("->"); pdec((int32_t)r.rx_count_after);
            pstr(" fault="); phex(r.fault_abort); pstr("\r\n");
            pstr("hdr:");
            for (int i = 0; i < 8; ++i) { pstr(" "); phex(r.hdr_words[i]); }
            pstr("\r\nrx_dat:");
            for (int i = 0; i < 4; ++i) { pstr(" "); phex(r.rx_last_words[i]); }
            pstr("\r\namp_irq:");
            for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) { pstr(" "); phex(r.amp_irq_after[i]); }
            pstr("\r\n");
        }
    } else if (w_contains(cmd, "mic-status")) {
        O1AudMicStatusResult r;
        if (!DeviceIoControl(h, IOCTL_O1AUD_MIC_STATUS, (void *)0, 0, &r, sizeof(r), &ret, (void *)0)) {
            pstr("IOCTL_O1AUD_MIC_STATUS failed err="); pdec((int32_t)GetLastError()); pstr("\r\n");
        } else {
            pstr("=== CS47L92 MIC STATUS ===\r\n");
            pstr("probed="); pdec((int32_t)r.codec_probed);
            pstr(" ready="); pdec((int32_t)r.codec_ready);
            pstr(" active="); pdec((int32_t)r.codec_active);
            pstr(" devid="); phex(r.codec_devid);
            pstr(" last_err="); pdec(r.last_err); pstr("\r\n");
            pstr("I2C2 clk="); pdec((int32_t)r.i2c2_clk_ok);
            pstr(" comp="); phex(r.i2c2_comp_type);
            pstr(" ffa(227/228)="); pdec(r.ffa_pin227_rc); pstr("/"); pdec(r.ffa_pin228_rc); pstr("\r\n");
            pstr("BOOT_RAW="); phex(r.irq1_raw_status1);
            pstr(" FLL1="); phex(r.fll1_ctrl1); pstr("/"); phex(r.fll1_ctrl2);
            pstr(" SYSCLK="); phex(r.sysclk_ctrl1);
            pstr(" SR1="); phex(r.sample_rate1); pstr("\r\n");
            pstr("IN_EN="); phex(r.input_enables);
            pstr(" IN1L="); phex(r.in1l_ctrl); pstr(" vol="); phex(r.in1l_dig_vol);
            pstr(" IN2L="); phex(r.in2l_ctrl); pstr(" vol="); phex(r.in2l_dig_vol); pstr("\r\n");
            pstr("AIF1TX_EN="); phex(r.aif1_tx_enables);
            pstr(" SRC="); phex(r.aif1tx1_src); pstr("/"); phex(r.aif1tx2_src);
            pstr("/"); phex(r.aif1tx3_src); pstr("/"); phex(r.aif1tx4_src); pstr("\r\n");
            pstr("ADSP_CAP active="); pdec((int32_t)r.cap_active);
            pstr(" pa="); phex(r.cap_ring_pa);
            pstr(" periods="); pdec((int32_t)r.cap_periods_rx);
            pstr(" rptr/wptr="); pdec((int32_t)r.cap_hdr_rptr); pstr("/"); pdec((int32_t)r.cap_hdr_wptr); pstr("\r\n");
            pstr("LEVEL peak="); pdec((int32_t)r.cap_peak_abs);
            pstr(" rms="); pdec((int32_t)r.cap_rms);
            pstr(" mic_vol_q16="); pdec(r.mic_vol_q16);
            pstr(" muted="); pdec((int32_t)r.mic_muted); pstr("\r\n");
        }
    } else if (w_contains(cmd, "mic-record")) {
        const WCHAR *p = w_find_after(cmd, "mic-record");
        uint32_t secs = 2u;
        WCHAR outPath[260];
        outPath[0] = 0;
        if (p) {
            while (*p == ' ' || *p == '\t') p++;
            if (*p >= '0' && *p <= '9') {
                secs = 0u;
                while (*p >= '0' && *p <= '9') { secs = secs * 10u + (uint32_t)(*p - '0'); p++; }
            }
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '"') p++;
            int k = 0;
            while (*p && *p != '"' && *p != ' ' && *p != '\t' && k < 259) outPath[k++] = *p++;
            outPath[k] = 0;
        }
        if (secs < 1u) secs = 1u;
        if (secs > 5u) secs = 5u;
        uint32_t dur_ms = secs * 1000u;
        uint32_t buf_sz = (uint32_t)sizeof(O1AudMicCaptureHeader) + O1AUD_MIC_CAP_RATE * 4u * secs + 8192u;
        uint8_t *buf = (uint8_t *)VirtualAlloc((void *)0, buf_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!buf) {
            pstr("ERROR: VirtualAlloc failed\r\n");
        } else {
            O1AudMicCaptureReq req;
            req.duration_ms = dur_ms;
            req.channels    = 2u;
            pstr("Recording "); pdec((int32_t)secs); pstr("s (48kHz 16-bit stereo) from CS47L92 + TDM9_TX...\r\n");
            if (!DeviceIoControl(h, IOCTL_O1AUD_MIC_CAPTURE, &req, sizeof(req), buf, buf_sz, &ret, (void *)0)) {
                pstr("IOCTL_O1AUD_MIC_CAPTURE failed err="); pdec((int32_t)GetLastError()); pstr("\r\n");
            } else {
                const O1AudMicCaptureHeader *hdr = (const O1AudMicCaptureHeader *)buf;
                pstr("=== MIC CAPTURE RESULT ===\r\n");
                pstr("rc="); pdec(hdr->rc);
                pstr(" ack(up/st/sp)="); pdec((int32_t)hdr->startup_ack); pstr("/");
                pdec((int32_t)hdr->start_ack); pstr("/"); pdec((int32_t)hdr->stop_ack);
                pstr(" periods="); pdec((int32_t)hdr->periods_captured);
                pstr(" bytes="); pdec((int32_t)hdr->data_bytes); pstr("\r\n");
                pstr("peak="); pdec((int32_t)hdr->peak_abs);
                pstr(" rms="); pdec((int32_t)hdr->rms); pstr("\r\n");
                if (outPath[0] != 0 && hdr->data_bytes > 0u) {
                    int wrc = write_wav_file(outPath, hdr->sample_rate, (uint16_t)hdr->channels,
                                             (uint16_t)hdr->bits_per_sample, buf + sizeof(O1AudMicCaptureHeader),
                                             hdr->data_bytes);
                    pstr("WAV write rc="); pdec(wrc); pstr("\r\n");
                }
            }
            VirtualFree(buf, 0, MEM_RELEASE);
        }
    } else if (w_contains(cmd, "mute")) {
        DeviceIoControl(h, IOCTL_O1AUD_MUTE_ALL, (void *)0, 0, (void *)0, 0, &ret, (void *)0);
        pstr("All 6x CS35L43 muted.\r\n");
    } else if (w_contains(cmd, "log")) {
        static char buf[8192];
        if (DeviceIoControl(h, IOCTL_O1AUD_GET_LOG, (void *)0, 0, buf, sizeof(buf), &ret, (void *)0)) {
            pstr(buf);
        }
    } else {
        O1AudProbeResult r;
        if (!DeviceIoControl(h, IOCTL_O1AUD_PROBE, (void *)0, 0, &r, sizeof(r), &ret, (void *)0)) {
            pstr("IOCTL_O1AUD_PROBE failed err="); pdec((int32_t)GetLastError()); pstr("\r\n");
        } else {
            pstr("=== VIOLIN AUDIO PROBE ===\r\n");
            pstr("ADSP_IMG[0..3]: ");
            for (int i = 0; i < 4; ++i) { phex(r.adsp_img_words[i]); pstr(" "); }
            pstr("nz_4k="); pdec((int32_t)r.adsp_img_nonzero); pstr("\r\n");
            pstr("LPIS_ACTRL a0="); phex(r.lpis_actrl_a0);
            pstr(" b0="); phex(r.lpis_actrl_b0); pstr("\r\n");
            pstr("mldo8 rc="); pdec(r.mldo8_rc);
            pstr(" regs="); phex(r.mldo8_regs); pstr("\r\n");
            pstr("I2C0 clk="); pdec((int32_t)r.i2c0_clk_ok);
            pstr(" comp="); phex(r.i2c0_comp_type);
            pstr(" | I2C1 clk="); pdec((int32_t)r.i2c1_clk_ok);
            pstr(" comp="); phex(r.i2c1_comp_type); pstr("\r\n");
            pstr("Amps found: "); pdec((int32_t)r.amps_found); pstr("/6\r\n");
            for (uint32_t i = 0; i < O1AUD_VIOLIN_AMP_COUNT; ++i) {
                pstr("  "); pstr(r.amps[i].name);
                pstr(" (I2C"); pdec(r.amps[i].bus);
                pstr(" "); phex(r.amps[i].addr7);
                pstr("): ok="); pdec(r.amps[i].ok);
                pstr(" DEVID="); phex(r.amps[i].devid);
                pstr(" REV4="); phex(r.amps[i].revid4);
                pstr(" REV8="); phex(r.amps[i].revid8);
                pstr(" IRQ="); phex(r.amps[i].irq_status);
                pstr("\r\n");
            }
        }
    }

    CloseHandle(h);
    ExitProcess(0u);
}
