/* test_ssp_rom.c — /ssp with the Speech/Sound Cartridge's own firmware and
 * speech (os9_ssp.h, design.md §6.4), from its two ROMs in roms/. They cannot
 * be fetched, so CMake leaves this out where they are not (roms/README.md).
 *
 *   - the ROMs are known by their CRC-32, and one byte off is refused;
 *   - NitrOS-9's `echo HELLO >/ssp`: the 8 allophones pico-coco3's model of the
 *     whole cartridge speaks for it, for the 0.83 s it takes;
 *   - a bare carriage return is a pause, and not a wait for good;
 *   - 600 characters without a space: spoken, and the firmware not wedged;
 *   - skipping ahead (ssc_run) ends where stepping every pass does.
 */

#include "ssp_util.h"
#include "test_util.h"

static uint8_t pic[TMS7000_ROM_SIZE], al2[SP0256_ROM_SIZE];

static bool load(const char *name, uint8_t *buf, size_t len) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", PICO_OS9_ROMS_DIR, name);
    FILE *f = fopen(path, "rb");
    if (f == NULL) return false;
    bool ok = fread(buf, 1, len, f) == len;
    fclose(f);
    return ok;
}

static int test_exact(void) {
    static ssc_t a, b;
    ssc_init(&a, pic);
    ssc_init(&b, pic);
    b.exact = true;
    const char *text = "SPEAK AND SKIP.\r";
    size_t at = 0;
    unsigned differ = 0;
    for (unsigned t = 1; t < 1000u; t++) {
        uint64_t now = (uint64_t)t * 50u * SSC_SP_TICKS_NUM / SSC_SP_TICKS_DEN;
        ssc_run(&a, pic, al2, now);
        ssc_run(&b, pic, al2, now);
        if (a.n_pcm != b.n_pcm || memcmp(a.pcm, b.pcm, a.n_pcm * sizeof(int16_t)) != 0) differ++;
        if (t > 20u && text[at] && (ssc_status(&a) & SSC_ST_BUSY)) {
            ssc_write(&a, (uint8_t)text[at]);
            ssc_write(&b, (uint8_t)text[at++]);
        }
    }
    CHECK(differ == 0u, "%u of 999 runs sounded different", differ);
    CHECK(a.allophones > 8u && a.allophones == b.allophones, "%u and %u allophones", a.allophones, b.allophones);
    CHECK(a.cpu.cycles == b.cpu.cycles && a.cpu.pc == b.cpu.pc && memcmp(a.cpu.rf, b.cpu.rf, 256) == 0,
          "skipping parted the 7040s");
    CHECK(a.skipped > 100u, "only %u passes skipped", a.skipped);
    return 0;
}

static int test_speech(void) {
    rig_t *r = &g_rig;
    rig_init(r, OS9_VM_CPU_6309_NAT, pic, al2);
    if (!rig_shell(r, "nos96309l2v030300coco3_40d_1.dsk")) {
        printf("skip: no NitrOS-9 disk (tools/fetch-os9.sh)\n");
        return TEST_SKIP_CODE;
    }
    CHECK(rig_prompt(r), "no prompt");
    uint32_t a0 = r->ssp.ssc.allophones;
    CHECK(rig_cmd(r, "echo HELLO >/ssp\r"), "echo never came back");
    /* And the pause the firmware begins with, after the open and the close. */
    uint32_t n = r->ssp.ssc.allophones - a0;
    CHECK(n == 10u, "%u allophones for HELLO and two resets", n);
    CHECK(g_spk.sent > 7500u && g_spk.sent < 9800u, "HELLO took %u samples", g_spk.sent);
    int peak = 0;
    for (uint32_t i = 0; i < g_spk.sent; i++) if (abs(g_spk.pcm[i]) > peak) peak = abs(g_spk.pcm[i]);
    CHECK(peak > 10000 && peak < 32767, "HELLO's peak %d", peak);
    printf("HELLO: %u allophones, %u ms, peak %d\n", n, g_spk.sent / 10u, peak);

    uint32_t s0 = g_spk.sent;
    CHECK(rig_cmd(r, "display 0d >/ssp\r"), "a bare carriage return never came back");
    CHECK(r->ssp.resets == 0u && g_spk.sent - s0 < 6000u, "a bare carriage return: %u resets, %u samples",
          r->ssp.resets, g_spk.sent - s0);

    /* Straight to the driver: a longer word than the shell takes. */
    r->ssp_dev.on_open(&r->ssp);
    uint32_t lines = r->ssp.lines;
    memset(&g_spk, 0, sizeof(g_spk));
    unsigned sent = 0;
    for (unsigned i = 0; i < 40000u; i++) {
        while (sent < 600u && r->ssp_dev.tx_ready(&r->ssp))
            r->ssp_dev.tx_byte(&r->ssp, ++sent < 600u ? 'A' : '\r');
        if (sent == 600u && r->ssp_dev.tx_done(&r->ssp)) break;
        os9_ssp_pump(&r->ssp);
        g_spk.played = g_spk.sent;
    }
    CHECK(sent == 600u && r->ssp_dev.tx_done(&r->ssp), "%u of 600 characters taken", sent);
    CHECK(r->ssp.lines - lines == 3u && r->ssp.resets == 0u, "%u lines, %u resets",
          r->ssp.lines - lines, r->ssp.resets);
    CHECK(r->ssp.ssc.allophones > 600u, "%u allophones", r->ssp.ssc.allophones);
    return 0;
}

int main(void) {
    if (!load(OS9_SSP_PIC_NAME, pic, sizeof(pic)) || !load(OS9_SSP_AL2_NAME, al2, sizeof(al2))) {
        printf("skip: no cartridge ROMs in %s\n", PICO_OS9_ROMS_DIR);
        return TEST_SKIP_CODE;
    }
    CHECK(os9_ssp_is_pic(pic, sizeof(pic)) && os9_ssp_is_al2(al2, sizeof(al2)), "the ROMs are not known");
    pic[100] ^= 1u; al2[100] ^= 1u;
    CHECK(!os9_ssp_is_pic(pic, sizeof(pic)) && !os9_ssp_is_al2(al2, sizeof(al2)), "altered ROMs were taken");
    pic[100] ^= 1u; al2[100] ^= 1u;
    if (test_exact()) return 1;
    int rc = test_speech();
    free(g_rig.disk);
    if (rc) return rc;
    TEST_DONE();
}
