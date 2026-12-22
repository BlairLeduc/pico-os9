/* test_os9_ssp.c — /ssp, the Speech/Sound Cartridge's device (os9_ssp.h,
 * design.md §6.4), and its voice in the synthesizer (os9_audio.h).
 *
 * The cartridge's ROMs are its owner's, so here it runs a firmware and an
 * allophone of the test's own, on the same board and chips: the 7040 keeps each
 * line it is sent in its registers from R16, and at a carriage return loads one
 * allophone, 150 ms of pulses. test_ssp_rom has the real ones.
 *
 *   - the board: skipping ahead (ssc_run) ends where stepping every pass does;
 *   - NitrOS-9's own shell and commands, 6809 and 6309: `echo ... >/ssp` says
 *     the line and returns when it has been heard; `display` sends control
 *     characters, which are spaces, and high bits, which are lost; /ssp cannot
 *     be read (#203); the descriptor is SSP's;
 *   - a line of more than 200 characters is flushed at a space, and one with no
 *     space before the firmware's 254 would be passed;
 *   - two writers take turns, a line each; a signal ends the write with its
 *     number, and the last close stops the speech;
 *   - the synthesizer: speech at its own rate, let begin early by its end, held
 *     back without it, added to a tone, and silent and without a step after.
 */

#include "os9_audio.h"
#include "ssp_util.h"
#include "test_util.h"

static uint8_t pic[TMS7000_ROM_SIZE], al2[SP0256_ROM_SIZE];

static void put_bits(unsigned *pos, unsigned v, unsigned n) {
    for (unsigned i = 0; i < n; i++, (*pos)++)
        if (v >> i & 1u) al2[*pos >> 3] |= (uint8_t)(1u << (*pos & 7u));
}

static void make_roms(void) {
    static const uint8_t code[] = {
        0xA2, 0xFF, 0x09,         /* F000 MOVP %>FF,P9    ports C and D out   */
        0xA2, 0xFF, 0x0B,         /* F003 MOVP %>FF,P11                       */
        0xC5,                     /* F006 CLR B                               */
        0xA7, 0x20, 0x00, 0xFC,   /* F007 BTJZP %>20,P0,F007   INT3's flag?   */
        0x80, 0x04,               /* F00B MOVP P4,A            the byte       */
        0xA2, 0x20, 0x00,         /* F00D MOVP %>20,P0         the flag down  */
        0x5D, 0xE0,               /* F010 CMP %>E0,B                          */
        0xE3, 0x04,               /* F012 JC F018              no more room   */
        0xAB, 0x00, 0x10,         /* F014 STA @>0010(B)                       */
        0xC3,                     /* F017 INC B                               */
        0xA3, 0x7F, 0x08,         /* F018 ANDP %>7F,P8         BUSY cleared   */
        0xA4, 0x80, 0x08,         /* F01B ORP %>80,P8                         */
        0x2D, 0x0D,               /* F01E CMP %>0D,A                          */
        0xE6, 0xE5,               /* F020 JNE F007                            */
        0xA2, 0x00, 0x0A,         /* F022 MOVP %0,P10          allophone 0    */
        0xA3, 0xDF, 0x08,         /* F025 ANDP %>DF,P8         ALD*           */
        0xA4, 0x20, 0x08,         /* F028 ORP %>20,P8                         */
        0xE0, 0xD9,               /* F02B JMP F006                            */
    };
    memcpy(pic, code, sizeof(code));
    pic[0xFFE] = 0xF0;
    pic[0xFFF] = 0x00;
    /* LOADALL, 15 periods of 100 samples (test_sp0256), and a halt. */
    unsigned at = 0;
    put_bits(&at, 15, 4); put_bits(&at, 8, 4);
    put_bits(&at, 0xC5, 8); put_bits(&at, 99, 8);
}

static char g_line[256];
static const char *heard_line(const ssc_t *s) {
    size_t n = 0;
    while (n < 224u && s->cpu.rf[16u + n] != 0x0Du) {
        g_line[n] = (char)s->cpu.rf[16u + n];
        n++;
    }
    g_line[n] = '\0';
    return g_line;
}

/* ---- the board ------------------------------------------------------------ */

static int test_board(void) {
    static ssc_t a, b;
    static int16_t pa[40000], pb[40000];
    size_t na = 0, nb = 0;
    ssc_init(&a, pic);
    ssc_init(&b, pic);
    b.exact = true;
    for (unsigned t = 1; t < 800u; t++) {
        uint64_t now = (uint64_t)t * 40u * SSC_SP_TICKS_NUM / SSC_SP_TICKS_DEN;
        for (int i = 0; i < 2; i++) {
            ssc_t *s = i ? &b : &a;
            ssc_run(s, pic, al2, now);
            if ((t % 100u) == 50u) ssc_write(s, 0x0D);
            memcpy((i ? pb + nb : pa + na), s->pcm, s->n_pcm * sizeof(int16_t));
            *(i ? &nb : &na) += s->n_pcm;
        }
    }
    CHECK(na == nb && na >= 799u * 40u && na <= 799u * 40u + 2u, "%zu and %zu samples", na, nb);
    CHECK(memcmp(pa, pb, na * sizeof(int16_t)) == 0, "skipping ahead changed the sound");
    CHECK(a.allophones == 8u && b.allophones == 8u, "%u and %u allophones", a.allophones, b.allophones);
    CHECK(a.cpu.cycles == b.cpu.cycles && a.cpu.pc == b.cpu.pc &&
          a.cpu.instructions == b.cpu.instructions, "skipping parted the 7040s");
    CHECK(a.skipped > 100u && b.skipped == 0u, "skipped %u and %u passes", a.skipped, b.skipped);

    int32_t last = ssc_mix(-8192);
    CHECK(last > -32767 && ssc_mix(8191) < 32767, "the mix reached a rail");
    CHECK(ssc_mix(188) == 188 * 32 && ssc_mix(0) == 0, "speech's body mixed to %d", ssc_mix(188));
    for (int32_t v = -8191; v <= 8191; v++) {
        int32_t m = ssc_mix(v);
        if (m < last || m - last > 32 || m != -ssc_mix(-v)) {
            CHECK(false, "the mix not smooth and odd at %d", v);
            break;
        }
        last = m;
    }
    CHECK(!os9_ssp_is_pic(pic, sizeof(pic)) && !os9_ssp_is_al2(al2, sizeof(al2)),
          "the test's own ROMs taken for the cartridge's");
    return 0;
}

/* ---- NitrOS-9 --------------------------------------------------------------- */

static int test_shell(const char *img, os9_vm_cpu_mode_t cpu) {
    rig_t *r = &g_rig;
    rig_init(r, cpu, pic, al2);
    if (!rig_shell(r, img)) {
        printf("skip: no %s (tools/fetch-os9.sh)\n", img);
        return TEST_SKIP_CODE;
    }
    CHECK(rig_prompt(r), "no prompt");

    unsigned t0 = r->ticks;
    CHECK(rig_cmd(r, "echo I can talk. >/ssp\r"), "echo never came back");
    CHECK(strcmp(heard_line(&r->ssp.ssc), "I can talk.") == 0 ||
          strcmp(heard_line(&r->ssp.ssc), "I can talk. ") == 0, "heard \"%s\"", g_line);
    CHECK(strstr(r->out, "Error") == NULL, "echo: %s", r->out);
    CHECK(r->ssp.lines == 1u && r->ssp.ssc.allophones == 1u, "%u lines, %u allophones",
          r->ssp.lines, r->ssp.ssc.allophones);
    CHECK(g_spk.sent >= 1450u && g_spk.sent <= 2600u, "%u samples of 150 ms and a tail", g_spk.sent);
    CHECK(g_spk.sent == g_spk.played, "back at the prompt with %u samples unheard",
          g_spk.sent - g_spk.played);
    CHECK(r->ticks - t0 >= 9u, "back after %u ticks of 150 ms", r->ticks - t0);

    /* H, bit 7 and a, a line feed, b, and a carriage return. */
    CHECK(rig_cmd(r, "display 48 e1 0a 62 0d >/ssp\r"), "display never came back");
    CHECK(strcmp(heard_line(&r->ssp.ssc), "Ha b") == 0, "display heard as \"%s\"", g_line);

    CHECK(rig_cmd(r, "list /ssp\r"), "list never came back");
    CHECK(strstr(r->out, "Error #203") != NULL, "reading /ssp: %s", r->out);
    CHECK(rig_cmd(r, "xmode /ssp\r"), "xmode never came back");
    CHECK(strstr(r->out, "ddr=SSPak hpn=07 hpa=FF7D") != NULL, "xmode: %s", r->out);
    CHECK(strstr(r->out, "alf=00") != NULL && strstr(r->out, "eko=00") != NULL, "xmode: %s", r->out);

    /* The keyboard's Ctrl+C reaches the speaking command, and it stops. */
    uint32_t lines = r->ssp.lines;
    rig_type(r, "echo stop me >/ssp\r");
    for (unsigned i = 0; i < 100000u && r->ssp.state != OS9_SSP_TALK; i++) (void)rig_step(r);
    CHECK(r->ssp.state == OS9_SSP_TALK && r->ssp.lines == lines + 1u, "never began to speak");
    for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
        if (r->io.waits[i].active && r->io.waits[i].is_write)
            (void)os9_kernel_send_signal(&r->k, r->k.procs[i].pid, OS9_S_INTRPT);
    }
    CHECK(rig_prompt(r), "the shell never came back from the signal");
    CHECK(strstr(r->out, "Error #003") != NULL, "a stopped echo: %s", r->out);
    CHECK(r->ssp.ssc.sp.sby && r->ssp.opens == 0u && r->ssp_dev.busy_pid == 0u,
          "stopped: standing by %d, %u open, busy %u", r->ssp.ssc.sp.sby, r->ssp.opens,
          r->ssp_dev.busy_pid);
    CHECK(rig_cmd(r, "echo again >/ssp\r"), "echo after a stop never came back");
    CHECK(strncmp(heard_line(&r->ssp.ssc), "again", 5) == 0, "after a stop heard \"%s\"", g_line);
    CHECK(r->ssp.resets == 0u, "%u resets of a stuck board", r->ssp.resets);
    return 0;
}

/* ---- the driver, from processes made by hand -------------------------------- */

static os9_proc_t *make_proc(rig_t *r, unsigned slot, const char *text, size_t len) {
    os9_proc_t *p = &r->k.procs[slot];
    p->state = OS9_PROC_READY;
    p->pid   = (uint8_t)(slot + 2u);
    os9_vm_init(&p->vm, OS9_VM_CPU_6809);
    uint16_t blk = os9_mem_alloc(&r->k.mem, OS9_BLK_RAM_IN_USE, true);
    os9_vm_map_slot(&p->vm, 0u, blk, os9_mem_ptr(&r->k.mem, blk), OS9_DAT_PROT_RW);
    (void)os9_vm_copy_to_guest(&p->vm, 0x100u, "/ssp\r", 5u);
    (void)os9_vm_copy_to_guest(&p->vm, 0x200u, text, (uint16_t)len);
    p->vm.cpu.a = OS9_MODE_WRITE;
    p->vm.cpu.x = 0x100u;
    (void)r->k.io.on_io_call(&r->k, p, OS9_I_OPEN, r->k.io.ctx);
    return p;
}

static bool write_text(rig_t *r, os9_proc_t *p, size_t len, uint8_t call) {
    p->vm.cpu.a = 0u;
    p->vm.cpu.x = 0x200u;
    p->vm.cpu.y = (uint16_t)len;
    return r->k.io.on_io_call(&r->k, p, call, r->k.io.ctx);
}

/* The pump alone, until `p` can go on; the ticks it took. */
static unsigned pump_until_ready(rig_t *r, const os9_proc_t *p) {
    unsigned n = 0;
    while (p->state == OS9_PROC_WAIT_IO && n < 20000u) {
        os9_ssp_pump(&r->ssp);
        os9_io_scf_pump_tx(&r->io, &r->k, &r->ssp_dev);
        if ((n++ & 7u) == 0u) spk_tick(&g_spk);   /* slower than the pump */
    }
    CHECK(p->state != OS9_PROC_READY || g_spk.sent == g_spk.played, "ready with %u samples unheard",
          g_spk.sent - g_spk.played);
    return n;
}

static int test_lines(void) {
    rig_t *r = &g_rig;
    char text[700];

    /* 203 characters to the space after 200, which speaks; then the rest. */
    rig_init(r, OS9_VM_CPU_6809, pic, al2);
    memset(text, 'a', sizeof(text));
    text[202] = ' ';
    text[230] = '\r';
    os9_proc_t *p = make_proc(r, 0, text, 231);
    CHECK(!write_text(r, p, 231, OS9_I_WRITLN), "231 characters did not wait");
    (void)pump_until_ready(r, p);
    CHECK(p->state == OS9_PROC_READY && !(p->vm.cpu.cc & MC6809_CC_C) && p->vm.cpu.y == 231u,
          "231 characters: Y=%u", p->vm.cpu.y);
    CHECK(r->ssp.lines == 2u, "a space past 200 characters: %u lines", r->ssp.lines);
    CHECK(strlen(heard_line(&r->ssp.ssc)) == 27u, "the second line of %zu", strlen(g_line));

    /* No space at all: spoken short of what the firmware holds, none lost. */
    rig_init(r, OS9_VM_CPU_6809, pic, al2);
    memset(text, 'a', sizeof(text));
    text[599] = '\r';
    p = make_proc(r, 0, text, 600);
    (void)write_text(r, p, 600, OS9_I_WRITE);
    (void)pump_until_ready(r, p);
    CHECK(p->state == OS9_PROC_READY && p->vm.cpu.y == 600u, "600 characters: Y=%u", p->vm.cpu.y);
    CHECK(r->ssp.lines == 3u, "599 characters without a space: %u lines", r->ssp.lines);
    CHECK(strlen(heard_line(&r->ssp.ssc)) == 599u - 2u * 249u, "the last line of %zu", strlen(g_line));

    /* I$WritLn stops at its carriage return, and does not go on when it wakes. */
    rig_init(r, OS9_VM_CPU_6809, pic, al2);
    p = make_proc(r, 0, "one\rtwo\r", 8);
    (void)write_text(r, p, 8, OS9_I_WRITLN);
    (void)pump_until_ready(r, p);
    CHECK(p->vm.cpu.y == 4u && r->ssp.lines == 1u && strcmp(heard_line(&r->ssp.ssc), "one") == 0,
          "I$WritLn sent %u, %u lines, \"%s\"", p->vm.cpu.y, r->ssp.lines, g_line);

    /* The other calls: SSPak answers none, SCF only SS.Opt. */
    p->vm.cpu.a = 0u;
    p->vm.cpu.b = OS9_SS_READY;
    (void)r->k.io.on_io_call(&r->k, p, OS9_I_GETSTT, r->k.io.ctx);
    CHECK((p->vm.cpu.cc & MC6809_CC_C) && p->vm.cpu.b == OS9_E_UNKSVC, "SS.Ready: %u", p->vm.cpu.b);
    return 0;
}

static int test_writers(void) {
    rig_t *r = &g_rig;
    rig_init(r, OS9_VM_CPU_6809, pic, al2);
    static const char one[] = "the first of them says this\r", two[] = "and the second this\r";
    os9_proc_t *a = make_proc(r, 0, one, sizeof(one) - 1u);
    os9_proc_t *b = make_proc(r, 1, two, sizeof(two) - 1u);
    CHECK(r->ssp.opens == 2u, "%u open", r->ssp.opens);
    CHECK(!write_text(r, a, sizeof(one) - 1u, OS9_I_WRITLN), "the first did not wait");
    CHECK(!write_text(r, b, sizeof(two) - 1u, OS9_I_WRITLN), "the second did not wait");
    (void)pump_until_ready(r, a);
    CHECK(strcmp(heard_line(&r->ssp.ssc), "the first of them says this") == 0, "first heard \"%s\"", g_line);
    CHECK(b->state == OS9_PROC_WAIT_IO, "the second finished with the first");
    (void)pump_until_ready(r, b);
    CHECK(strcmp(heard_line(&r->ssp.ssc), "and the second this") == 0, "then \"%s\"", g_line);

    /* A signal makes a writer ready before the pump comes round again, and the
     * write still ends with its number. */
    (void)write_text(r, a, sizeof(one) - 1u, OS9_I_WRITLN);
    for (unsigned i = 0; i < 1000u && r->ssp.state != OS9_SSP_TALK; i++) {
        os9_ssp_pump(&r->ssp);
        os9_io_scf_pump_tx(&r->io, &r->k, &r->ssp_dev);
        spk_tick(&g_spk);
    }
    CHECK(a->state == OS9_PROC_WAIT_IO, "not waiting for its speech");
    (void)os9_kernel_send_signal(&r->k, a->pid, 9u);
    os9_io_scf_pump_tx(&r->io, &r->k, &r->ssp_dev);
    CHECK(a->state == OS9_PROC_READY && a->pending_sig == 9u, "the signal did not wake it");
    r->k.io.on_io_cancel(&r->k, a, 9u, r->k.io.ctx);
    CHECK((a->vm.cpu.cc & MC6809_CC_C) && a->vm.cpu.b == 9u, "the write ended with %u, carry %u",
          a->vm.cpu.b, a->vm.cpu.cc & MC6809_CC_C);
    CHECK(r->ssp_dev.busy_pid == 0u, "still busy for %u", r->ssp_dev.busy_pid);

    /* Speech goes on while the second has it open; the last close stops it. */
    a->vm.cpu.a = b->vm.cpu.a = 0u;
    (void)r->k.io.on_io_call(&r->k, a, OS9_I_CLOSE, r->k.io.ctx);
    CHECK(r->ssp.state == OS9_SSP_TALK, "one close of two stopped it");
    (void)r->k.io.on_io_call(&r->k, b, OS9_I_CLOSE, r->k.io.ctx);
    CHECK(r->ssp.state == OS9_SSP_BOOT && r->ssp.ssc.sp.sby, "the last close did not stop it");
    return 0;
}

/* A board that takes nothing is reset, and does not hold its writer for good. */
static int test_stuck(void) {
    static uint8_t dead[TMS7000_ROM_SIZE];
    dead[0] = 0xE0; dead[1] = 0xFE;   /* JMP to itself */
    dead[0xFFE] = 0xF0;
    rig_t *r = &g_rig;
    rig_init(r, OS9_VM_CPU_6809, dead, al2);
    os9_proc_t *p = make_proc(r, 0, "x\r", 2);
    (void)write_text(r, p, 2, OS9_I_WRITLN);
    unsigned n = pump_until_ready(r, p);
    CHECK(p->state == OS9_PROC_READY && r->ssp.resets == 1u, "a dead board: %u pumps, %u resets", n,
          r->ssp.resets);
    return 0;
}

/* ---- the voice -------------------------------------------------------------- */

static int test_voice(void) {
    static os9_audio_synth_t s, t;
    static int16_t in[1000], out[8000], tone[8000];
    os9_audio_init(&s, 40000u);
    os9_audio_speech_rate(&s, 10000u);
    CHECK(os9_audio_speech_room(&s) == OS9_SPEECH_RING, "room for %u", os9_audio_speech_room(&s));
    for (int i = 0; i < 1000; i++) in[i] = (int16_t)(8000 - (i % 100) * 80);
    in[999] = 4000;

    /* Held back below OS9_SPEECH_START, and let go by the end. */
    os9_audio_speech_push(&s, in, OS9_SPEECH_START - 1u);
    os9_audio_render_i16(&s, out, 100);
    for (int i = 0; i < 100; i++) if (out[i]) { CHECK(false, "began at %d, too soon", i); break; }
    os9_audio_speech_push(&s, in + OS9_SPEECH_START - 1u, 1000u - (OS9_SPEECH_START - 1u));
    CHECK(os9_audio_speech_room(&s) == OS9_SPEECH_RING - 1000u, "room for %u", os9_audio_speech_room(&s));
    os9_audio_speech_end(&s);
    CHECK(os9_audio_speech_pending(&s), "nothing pending");

    /* Four frames a sample, straight between them; then no more, and no step. */
    os9_audio_render_i16(&s, out, 8000);
    int off = -1;
    for (int i = 0; i < 16 && off < 0; i++) if (out[i] == 8000) off = i;
    CHECK(off >= 0, "the first sample never came");
    if (off >= 0) {
        for (int i = 0; i + 1 < 1000; i++) {
            int a = in[i], b = in[i + 1], f = off + 4 * i;
            if (abs(out[f] - a) > 1 || abs(out[f + 2] - (a + b) / 2) > 2) {
                CHECK(false, "sample %d: %d and %d, not %d and %d", i, out[f], out[f + 2], a, (a + b) / 2);
                break;
            }
        }
    }
    CHECK(!os9_audio_speech_pending(&s) && s.sp_underruns == 0u, "%u underruns", s.sp_underruns);
    CHECK(out[7999] == 0, "left at %d", out[7999]);
    for (int i = (off > 0 ? off : 0) + 4 * 999 + 1; i < 8000; i++)
        if (abs(out[i] - out[i - 1]) > 130) { CHECK(false, "a step of %d at %d", out[i] - out[i - 1], i); break; }

    /* Fewer than OS9_SPEECH_START, and no more to come. */
    os9_audio_speech_push(&s, in, 100u);
    os9_audio_speech_end(&s);
    os9_audio_render_i16(&s, out, 1000);
    CHECK(!os9_audio_speech_pending(&s), "a short sound never played");

    /* With a tone, the two added. */
    os9_audio_init(&t, 40000u);
    os9_audio_init(&s, 40000u);
    os9_audio_speech_rate(&s, 10000u);
    (void)os9_audio_push_tone(&t, 20u, 6u, 3000u);
    (void)os9_audio_push_tone(&s, 20u, 6u, 3000u);
    os9_audio_speech_push(&s, in, 1000u);
    os9_audio_render_i16(&t, tone, 3000);
    os9_audio_render_i16(&s, out, 3000);
    for (int i = 8; i < 3000; i++) {
        int sp = out[i] - tone[i];
        if (sp < 0 || sp > 8000) { CHECK(false, "tone and speech at %d: %d over %d", i, out[i], tone[i]); break; }
    }
    /* Starved with more to come: counted. */
    os9_audio_render_i16(&s, out, 8000);
    CHECK(s.sp_underruns == 1u, "%u underruns", s.sp_underruns);
    return 0;
}

/* The synthesizer itself as the speaker, and a caller that comes round only every
 * 12 ms, as the board's does with another program busy: never dry. */
static os9_audio_synth_t g_syn;
static uint32_t syn_room(void *c) { return os9_audio_speech_room(c); }
static void syn_push(void *c, const int16_t *p, uint32_t n) { os9_audio_speech_push(c, p, n); }
static void syn_end(void *c) { os9_audio_speech_end(c); }
static bool syn_pending(void *c) { return os9_audio_speech_pending(c); }

static int test_slow_caller(void) {
    static os9_ssp_t d;
    static os9_scf_dev_t dev;
    static int16_t out[480];
    os9_audio_init(&g_syn, 40000u);
    os9_audio_speech_rate(&g_syn, SSC_SAMPLE_HZ);
    os9_ssp_out_t o = { &g_syn, syn_room, syn_push, syn_end, syn_pending };
    os9_ssp_init(&d, pic, al2, &o, &dev);
    dev.on_open(&d);
    for (int line = 0; line < 3; line++) {
        dev.tx_byte(&d, 'x');
        dev.tx_byte(&d, '\r');
        unsigned n = 0;
        while (!dev.tx_done(&d) && n++ < 1000u) {
            os9_ssp_pump(&d);
            os9_audio_render_i16(&g_syn, out, 480);
        }
        CHECK(n < 1000u, "line %d never finished", line);
    }
    CHECK(d.lines == 3u && g_syn.sp_underruns == 0u, "%u lines, dry %u times", d.lines,
          g_syn.sp_underruns);
    return 0;
}

int main(void) {
    make_roms();
    if (test_board()) return 1;
    if (test_voice()) return 1;
    if (test_lines()) return 1;
    if (test_writers()) return 1;
    if (test_stuck()) return 1;
    if (test_slow_caller()) return 1;
    int rc = test_shell("nos96809l2v030300coco3_40d_1.dsk", OS9_VM_CPU_6809);
    if (rc == 0) rc = test_shell("nos96309l2v030300coco3_40d_1.dsk", OS9_VM_CPU_6309_NAT);
    free(g_rig.disk);
    if (rc == 1 || test_failures) return 1;
    if (rc) return rc;
    TEST_DONE();
}
