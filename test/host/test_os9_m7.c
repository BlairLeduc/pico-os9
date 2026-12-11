/* test_os9_m7.c — M7 unit & integration tests:
 *   - Portable audio synthesizer (os9_audio: CoCo 3 SS.Tone freq math, PCM &
 *     2x-oversampled PWM rendering, bell chime decay)
 *   - Real 6809 lwasm module (mod_m7.os9): F$Alarm ($1E), F$TimAlm ($26),
 *     F$VIRQ ($27), SS.Tone ($98) with X preservation, BEL ($07), /t1 SS.ComSt
 *   - Real NitrOS-9 3.3.0 binaries: `setime` -> F$STime RTC callback + `date -t`,
 *     and concurrent `shell i=/t1&` over serial SCF /t1!
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fm_scf.h"
#include "os9_audio.h"
#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_win.h"
#include "test_util.h"

/* ---- Part 1: Portable Audio Synthesizer Unit Tests -------------------- */

static int test_audio_synth(void) {
    /* Pitch conversion (snddrv_cc3.asm: 1789773 / (16*(4096-pitch) + 50)). */
    CHECK(os9_audio_tone_freq_hz(0u) == 0u,      "pitch 0 must be invalid");
    CHECK(os9_audio_tone_freq_hz(4096u) == 0u,   "pitch 4096 must be invalid");
    CHECK(os9_audio_tone_freq_hz(65535u) == 0u,  "pitch 65535 must be invalid");

    uint16_t hz_bell = os9_audio_tone_freq_hz(4000u);
    CHECK(hz_bell >= 1100u && hz_bell <= 1160u,
          "pitch 4000 (NormBell) expected ~1128 Hz, got %u", hz_bell);

    uint16_t hz_a4 = os9_audio_tone_freq_hz(3840u);
    CHECK(hz_a4 >= 420u && hz_a4 <= 445u,
          "pitch 3840 expected ~432 Hz, got %u", hz_a4);

    uint16_t hz_low = os9_audio_tone_freq_hz(1u);
    CHECK(hz_low >= 25u && hz_low <= 30u,
          "pitch 1 expected ~27 Hz, got %u", hz_low);

    os9_audio_synth_t synth;
    os9_audio_init(&synth, 36621u);

    /* Silent idle produces exact zeros. */
    int16_t buf[512];
    os9_audio_render_i16(&synth, buf, 512u);
    for (size_t i = 0; i < 512u; i++) {
        CHECK(buf[i] == 0, "idle sample %zu expected 0, got %d", i, buf[i]);
    }

    /* Queue a 5-tick (~83 ms) tone at pitch=3840 (~432 Hz), vol=63. */
    CHECK(!os9_audio_push_tone(&synth, 0u, 5u, 3840u),   "vol=0 must not queue");
    CHECK(!os9_audio_push_tone(&synth, 63u, 0u, 3840u),  "dur=0 must not queue");
    CHECK(!os9_audio_push_tone(&synth, 63u, 5u, 0u),     "pitch=0 must not queue");
    CHECK(os9_audio_push_tone(&synth, 63u, 5u, 3840u),   "valid tone must queue");
    CHECK(synth.tones_queued == 1u, "tones_queued");

    /* Render 4,096 samples (~112 ms): measure peak & zero crossings, then idle. */
    int16_t tone_pcm[4096];
    os9_audio_render_i16(&synth, tone_pcm, 4096u);
    int32_t peak = 0;
    unsigned zc  = 0;
    for (size_t i = 1; i < 3000u; i++) {
        int32_t v = tone_pcm[i] < 0 ? -tone_pcm[i] : tone_pcm[i];
        if (v > peak) peak = v;
        if ((tone_pcm[i - 1] <= 0 && tone_pcm[i] > 0) ||
            (tone_pcm[i - 1] >= 0 && tone_pcm[i] < 0)) {
            zc++;
        }
    }
    CHECK(peak > 15000, "tone peak too low: %d", peak);
    /* ~432 Hz over 3000/36621 = 0.0819 s -> ~35.4 cycles -> ~71 zero crossings. */
    CHECK(zc >= 55u && zc <= 85u, "tone zero crossings unexpected: %u", zc);
    /* Tail beyond ~3,051 samples must return cleanly to 0. */
    CHECK(tone_pcm[4095] == 0, "tone tail did not return to silence: %d", tone_pcm[4095]);

    /* Bell chime + 2x-oversampled PWM compare output (both 11-bit & 12-bit). */
    CHECK(os9_audio_push_bell(&synth), "bell must queue");
    CHECK(synth.bells_queued == 1u, "bells_queued");
    uint32_t pwm[256];
    os9_audio_render_pwm_2x(&synth, pwm, 128u, 2047u);
    bool non_mid = false;
    for (size_t i = 0; i < 128u; i++) {
        uint32_t w0 = pwm[i * 2u];
        uint32_t w1 = pwm[i * 2u + 1u];
        CHECK(w0 == w1, "2x oversample mismatch at %zu", i);
        uint16_t lo = (uint16_t)(w0 & 0xFFFFu);
        uint16_t hi = (uint16_t)(w0 >> 16);
        CHECK(lo == hi && lo <= 2047u, "11-bit PWM out of range: %u/%u", lo, hi);
        if (lo != 1024u) non_mid = true;
    }
    CHECK(non_mid, "bell PWM stayed flat at mid-scale");

    /* 12-bit PWM check (300 MHz mode, top=4095). */
    os9_audio_render_pwm_2x(&synth, pwm, 128u, 4095u);
    for (size_t i = 0; i < 128u; i++) {
        uint16_t lo = (uint16_t)(pwm[i * 2u] & 0xFFFFu);
        uint16_t hi = (uint16_t)(pwm[i * 2u] >> 16);
        CHECK(lo == hi && lo <= 4095u, "12-bit PWM out of range: %u/%u", lo, hi);
    }

    /* SCF baud/format decoder unit check. */
    CHECK(os9_scf_baud_hz(OS9_BAU_110) == 110u,       "110 baud");
    CHECK(os9_scf_baud_hz(OS9_BAU_9600) == 9600u,     "9600 baud");
    CHECK(os9_scf_baud_hz(OS9_BAU_115200) == 115200u, "115200 baud");
    uint8_t db = 0, sb = 0, par = 0;
    os9_scf_decode_format(OS9_PAR_EVEN, OS9_BAU_9600 | OS9_BAU_WORD7 | OS9_BAU_STOP2,
                          &db, &sb, &par);
    CHECK(db == 7u && sb == 2u && par == 2u, "format decode 7E2 got %u/%u/%u", db, sb, par);
    return 0;
}

/* ---- Part 2: 6809 Assembly Module Test (mod_m7.os9) ------------------- */

typedef struct {
    unsigned bell_count;
    unsigned tone_count;
    uint8_t  last_vol;
    uint8_t  last_dur;
    uint16_t last_pitch;
    unsigned comst_count;
    uint8_t  last_par;
    uint8_t  last_bau;
} m7_cb_state_t;

static void cb_bell(void *ctx) {
    ((m7_cb_state_t *)ctx)->bell_count++;
}

static void cb_tone(void *ctx, uint8_t vol, uint8_t dur, uint16_t pitch) {
    m7_cb_state_t *st = (m7_cb_state_t *)ctx;
    st->tone_count++;
    st->last_vol   = vol;
    st->last_dur   = dur;
    st->last_pitch = pitch;
}

static void cb_comst(void *ctx, uint8_t par, uint8_t bau) {
    m7_cb_state_t *st = (m7_cb_state_t *)ctx;
    st->comst_count++;
    st->last_par = par;
    st->last_bau = bau;
}

static uint8_t *load_file_alloc(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return NULL;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

static int test_m7_syscalls_6809(void) {
    char mod_path[512];
    snprintf(mod_path, sizeof(mod_path), "%s/mod_m7.os9", PICO_OS9_TEST_BIN_DIR);
    size_t mod_len = 0;
    uint8_t *mod_bin = load_file_alloc(mod_path, &mod_len);
    if (!mod_bin) {
        fprintf(stderr, "SKIP: %s not found (lwasm absent?)\n", mod_path);
        return 77;
    }

    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_io_t      io;
    static os9_win_mgr_t wm;
    static os9_scf_dev_t t1;

    m7_cb_state_t st;
    memset(&st, 0, sizeof(st));

    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6809);
    os9_time_t t0 = {
        .year = 126u, .month = 12u, .day = 11u,
        .hour = 10u,  .min = 0u,    .sec = 59u, .tick = 0u
    };
    os9_kernel_set_time(&k, &t0);
    os9_kernel_set_bell_cb(&k, cb_bell, &st);

    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    os9_win_mgr_set_bell(&wm, cb_bell, &st);
    os9_win_mgr_set_tone(&wm, cb_tone, &st);

    os9_io_init(&io);
    os9_io_attach_kernel(&io, &k);
    CHECK(os9_io_register_win_mgr(&io, &wm), "register win_mgr");

    os9_scf_dev_init(&t1, NULL, NULL, 80u, 24u, false);
    t1.drv_ctx  = &st;
    t1.on_comst = cb_comst;
    CHECK(os9_io_register_scf(&io, "t1", &t1) >= 0, "register /t1");

    int mod_idx = OS9_MOD_INVALID;
    uint8_t err = os9_mod_load_buffer(&k.moddir, &k.mem, mod_bin, mod_len, false, &mod_idx);
    free(mod_bin);
    CHECK(err == OS9_E_OK, "install mod_m7 failed: err #%u", err);

    uint8_t pid = os9_kernel_spawn(&k, "TestM7", 0u, 0u, "\r", 1u, &err);
    CHECK(pid != 0u, "spawn TestM7 failed: err #%u", err);
    CHECK(os9_io_init_proc(&io, &k, pid, "/term", NULL, NULL) == OS9_E_OK,
          "init_proc TestM7");

    /* Run until TestM7 exits, ticking clock every scheduler step. */
    unsigned ticks = 0;
    while (os9_kernel_active_procs(&k) > 0u && ticks < 20000u) {
        (void)os9_kernel_step(&k, 20000u);
        os9_kernel_tick(&k);
        ticks++;
    }
    CHECK(os9_kernel_active_procs(&k) == 0u, "TestM7 timed out after %u ticks", ticks);
    CHECK(k.last_root_exit_status == 0u,
          "TestM7 failed at step %u (fault=%d pc=$%04X)",
          (unsigned)k.last_root_exit_status,
          (int)k.last_fault_reason, k.last_fault_pc);

    /* Verify hardware callbacks fired accurately! */
    CHECK(st.bell_count == 2u, "expected 2 bells (F$Alarm bell + $07 BEL), got %u", st.bell_count);
    CHECK(st.tone_count == 1u, "expected 1 SS.Tone call, got %u", st.tone_count);
    CHECK(st.last_vol == 63u && st.last_dur == 5u && st.last_pitch == 3840u,
          "SS.Tone params mismatch: vol=%u dur=%u pitch=%u",
          st.last_vol, st.last_dur, st.last_pitch);
    CHECK(st.comst_count == 1u && st.last_par == 0x60u && st.last_bau == 0x06u,
          "SS.ComSt callback mismatch: cnt=%u par=$%02X bau=$%02X",
          st.comst_count, st.last_par, st.last_bau);
    return 0;
}

/* ---- Part 3: Real NitrOS-9 3.3.0 setime/date & concurrent shell i=/t1& - */

typedef struct {
    uint8_t *data;
    size_t   size;
} mem_disk_t;

static bool mem_disk_read(void *ctx, uint32_t lsn, uint8_t *buf) {
    mem_disk_t *d = (mem_disk_t *)ctx;
    size_t off = (size_t)lsn * OS9_SECTOR_SIZE;
    if (off + OS9_SECTOR_SIZE > d->size) return false;
    memcpy(buf, d->data + off, OS9_SECTOR_SIZE);
    return true;
}

static bool mem_disk_write(void *ctx, uint32_t lsn, const uint8_t *buf) {
    (void)ctx; (void)lsn; (void)buf;
    return false;
}

typedef struct {
    char   buf[8192];
    size_t len;
} str_sink_t;

static void sink_tx(void *ctx, uint8_t ch) {
    str_sink_t *s = (str_sink_t *)ctx;
    if (ch == 0u) return;
    if (s->len + 1u < sizeof(s->buf)) {
        s->buf[s->len++] = (char)ch;
        s->buf[s->len]   = '\0';
    }
}

typedef struct {
    unsigned   calls;
    os9_time_t last;
} stime_rec_t;

static void on_stime_rec(os9_kernel_t *k, const os9_time_t *t, void *ctx) {
    (void)k;
    stime_rec_t *r = (stime_rec_t *)ctx;
    r->calls++;
    r->last = *t;
}

static void pump_until_idle(os9_kernel_t *k, os9_io_t *io, os9_scf_dev_t *wait_dev,
                            unsigned max_iters) {
    unsigned idle = 0u;
    for (unsigned i = 0; i < max_iters; i++) {
        bool ran = os9_kernel_step(k, 4096u);
        if ((i & 7u) == 0u) os9_kernel_tick(k);
        if (!ran) {
            if (wait_dev == NULL || os9_io_scf_has_waiter(io, wait_dev)) {
                idle++;
                if (idle >= 12u) break;
            }
        } else {
            idle = 0u;
        }
    }
}

static void feed_cmd(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev, const char *s) {
    while (*s) {
        os9_io_scf_feed(io, k, dev, (uint8_t)*s++);
    }
    pump_until_idle(k, io, dev, 8000u);
}

static int test_nitros9_setime_and_t1_shell(void) {
    char dsk_path[512];
    snprintf(dsk_path, sizeof(dsk_path), "%s/nos96309l2v030300coco3_40d_1.dsk",
             PICO_OS9_ROMS_DIR);
    size_t dsk_len = 0;
    uint8_t *dsk_data = load_file_alloc(dsk_path, &dsk_len);
    if (!dsk_data) {
        fprintf(stderr, "SKIP: %s not found (run tools/fetch-os9.sh)\n", dsk_path);
        return 77;
    }

    static uint8_t       ram[128u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_io_t      io;
    static os9_win_mgr_t wm;
    static os9_rbf_vol_t h0;
    static os9_scf_dev_t t1;

    str_sink_t term_out, t1_out;
    memset(&term_out, 0, sizeof(term_out));
    memset(&t1_out,   0, sizeof(t1_out));
    stime_rec_t srec;
    memset(&srec, 0, sizeof(srec));

    os9_kernel_init(&k, ram, 128u, OS9_VM_CPU_6309_NAT);
    os9_kernel_set_stime_cb(&k, on_stime_rec, &srec);

    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    wm.wins[0].raw_tx     = sink_tx;
    wm.wins[0].raw_tx_ctx = &term_out;

    os9_io_init(&io);
    os9_io_attach_kernel(&io, &k);
    CHECK(os9_io_register_win_mgr(&io, &wm), "register win_mgr");

    os9_scf_dev_init(&t1, sink_tx, &t1_out, 80u, 24u, false);
    CHECK(os9_io_register_scf(&io, "t1", &t1) >= 0, "register /t1");

    mem_disk_t md = { .data = dsk_data, .size = dsk_len };
    os9_block_dev_t bdev = {
        .ctx           = &md,
        .total_sectors = (uint32_t)(dsk_len / OS9_SECTOR_SIZE),
        .read_only     = true,
        .read_sector   = mem_disk_read,
        .write_sector  = mem_disk_write,
        .flush         = NULL,
    };
    CHECK(os9_rbf_mount(&h0, &io.rbf_cache, 0u, 0u, &bdev) == OS9_E_OK, "mount /h0");
    CHECK(os9_io_register_rbf(&io, "h0", &h0, true) >= 0, "register /h0");

    int smod = OS9_MOD_INVALID;
    CHECK(os9_io_load_module_file(&io, &k, "/h0/cmds/shell", &smod) == OS9_E_OK,
          "load /h0/cmds/shell");
    const os9_mod_entry_t *me = &k.moddir.entries[smod];
    char sname[OS9_MOD_NAME_MAX + 1u];
    memcpy(sname, me->name, me->name_len);
    sname[me->name_len] = '\0';

    uint8_t err = OS9_E_OK;
    uint8_t pid = os9_kernel_spawn(&k, sname, 0u, 0u, "\r", 1u, &err);
    CHECK(pid != 0u, "spawn shell err #%u", err);
    CHECK(os9_io_init_proc(&io, &k, pid, "/term", "/h0", "/h0/cmds") == OS9_E_OK,
          "init_proc shell");

    /* 1. Wait for /term Shell+ prompt. */
    pump_until_idle(&k, &io, &wm.wins[0].scf, 6000u);
    CHECK(strstr(term_out.buf, "/h0:") != NULL, "shell prompt missing: %s", term_out.buf);

    /* 2. Run real NitrOS-9 `setime 2026/12/11 14:35:20` + `date -t` on /term! */
    feed_cmd(&io, &k, &wm.wins[0].scf, "setime 2026/12/11 14:35:20\r");
    CHECK(srec.calls == 1u, "F$STime callback count expected 1, got %u", srec.calls);
    CHECK(srec.last.year == 126u && srec.last.month == 12u && srec.last.day == 11u &&
          srec.last.hour == 14u && srec.last.min == 35u && srec.last.sec == 20u,
          "F$STime value mismatch: %u-%u-%u %u:%u:%u",
          1900u + srec.last.year, srec.last.month, srec.last.day,
          srec.last.hour, srec.last.min, srec.last.sec);

    feed_cmd(&io, &k, &wm.wins[0].scf, "date -t\r");
    CHECK(strstr(term_out.buf, "December 11, 2026  14:35:2") != NULL,
          "date -t output mismatch:\n%s", term_out.buf);

    /* 3. Launch a second concurrent OS-9 shell on serial /t1: `shell i=/t1&`! */
    feed_cmd(&io, &k, &wm.wins[0].scf, "shell i=/t1&\r");
    pump_until_idle(&k, &io, &t1, 6000u);
    CHECK(strstr(t1_out.buf, "{t1|") != NULL,
          "concurrent shell on /t1 did not print prompt:\n%s", t1_out.buf);

    /* 4. Run commands on /t1 and /term concurrently! */
    feed_cmd(&io, &k, &t1, "echo HELLO_FROM_T1\r");
    feed_cmd(&io, &k, &t1, "date\r");
    CHECK(strstr(t1_out.buf, "HELLO_FROM_T1") != NULL, "/t1 echo missing:\n%s", t1_out.buf);
    CHECK(strstr(t1_out.buf, "December 11, 2026") != NULL, "/t1 date missing:\n%s", t1_out.buf);
    feed_cmd(&io, &k, &t1, "ex\r");

    feed_cmd(&io, &k, &wm.wins[0].scf, "echo STILL_ON_TERM\r");
    CHECK(strstr(term_out.buf, "STILL_ON_TERM") != NULL, "/term echo missing");
    feed_cmd(&io, &k, &wm.wins[0].scf, "ex\r");

    /* Let both shells finish exiting cleanly. */
    for (unsigned i = 0; i < 4000u && os9_kernel_active_procs(&k) > 0u; i++) {
        (void)os9_kernel_step(&k, 8192u);
    }
    CHECK(os9_kernel_active_procs(&k) == 0u,
          "shells did not exit cleanly (remaining=%u)", os9_kernel_active_procs(&k));

    free(dsk_data);
    return 0;
}

int main(void) {
    int rc = test_audio_synth();
    if (rc != 0) return rc;

    rc = test_m7_syscalls_6809();
    if (rc != 0) return rc;

    rc = test_nitros9_setime_and_t1_shell();
    if (rc != 0) return rc;

    TEST_DONE();
}
