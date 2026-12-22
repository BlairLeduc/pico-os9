/* test_gfx_oracle.c — the window driver against real NitrOS-9, byte for byte.
 *
 * Each test/host/gfx/NAME.gfx is one case recorded by tools/record-gfx.py from
 * NitrOS-9 3.3.0 in XRoar: writes to a window, the error each returned, and
 * screen memory afterwards. The same writes are replayed here and the same
 * things compared. A picture that differs is written to gfx_diff/ in the build
 * tree: NitrOS-9, then pico-os9, then the difference.
 *
 * A case with a `gap` is one pico-os9 is known to fail. It must go on failing:
 * once it passes, the gap is closed and its entry has to say so.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fm_rbf.h"
#include "lock_check.h"
#include "os9_gfx.h"
#include "os9_kernel.h"
#include "os9_win.h"
#include "test_util.h"

static const struct {
    const char *name;
    const char *gap;
} k_cases[] = {
    { "gtext", NULL },      { "gtchar", NULL },     { "ginsdel", NULL },
    { "ginsdel8", NULL },   { "gctrl", NULL },      { "gcurxy", NULL },
    { "gcwarea", NULL },    { "shapes5", NULL },    { "shapes6", NULL },
    { "shapes7", NULL },    { "shapes8", NULL },    { "circles", NULL },
    { "circles-cw", NULL }, { "arcs", NULL },       { "arcs-raw", NULL },
    { "logic", NULL },      { "ffill", NULL },      { "getput", NULL },
    { "goverlay", NULL },   { "toverlay40", NULL }, { "toverlay80", NULL },
    { "ovnest", NULL },     { "govnest", NULL },    { "ovfull", NULL },
    { "ttext40", NULL },    { "tinsdel40", NULL },  { "tctrl40", NULL },
    { "ttext80", NULL },    { "tinsdel80", NULL },  { "tctrl80", NULL },
    { "lines", NULL },
    { "lines5", NULL },
    { "lines8", NULL },
    { "patterns", NULL },
    { "patterns5", NULL },
    { "patterns7", NULL },
    { "patterns8", NULL },
    { "patterns-cw", NULL },
    { "patterns-own5", NULL },
    { "patterns-own6", NULL },
    { "patterns-own8", NULL },
    { "ffill-pat", NULL },
    { "ffill-logic", NULL },
    { "ffill-comb", NULL },
    { "offscreen", NULL },
    { "offscreen-raw", NULL },
    { "offscreen-cw", NULL },
    { "textdraw", NULL },
    { "gpscale", NULL },
    { "gpscale-cw", NULL },
    { "shared", NULL },
    { "split6", NULL },
    { "split7", NULL },
    { "split8", NULL },
    { "split40", NULL },
    { "split80", NULL },
    { "split-first", NULL },
    { "split-first80", NULL },
    { "pointer5", NULL },
    { "pointer6", NULL },
    { "pointer7", NULL },
    { "pointer8", NULL },
    { "pointer-win", NULL },
    { "follow5", NULL },
    { "follow6", NULL },
    { "click5", NULL },
    { "click6", NULL },
    { "tblink", NULL },
    { "tblink40", NULL },
    { "tblink80", NULL },
    { "chars40", NULL },
    { "chars80", NULL },
    { "gchars", NULL },
    { "gchars-224", NULL },
    { "tcursor40", NULL },
    { "tcursor80", NULL },
    { "gcursor5", NULL },
    { "gcursor6", NULL },
    { "gcursor7", NULL },
    { "gcursor8", NULL },
    { "gcursor-font", NULL },
    { "gcursor-move", NULL },
    { "gcursor-tmove", NULL },
    { "gcursor-ov", NULL },
    { "gcursor-win", NULL },
    { "gpbufs", NULL },     { "gpdef", NULL },      { "tall25", NULL },
    { "badesc80", NULL },   { "badesc6", NULL },
    { "joy", NULL },
    { "scinf40", NULL },    { "scinf80", NULL },    { "scinf5", NULL },
    { "scinf6", NULL },     { "scinf7", NULL },     { "scinf8", NULL },
    { "scinf-split", NULL }, { "tpoke40", NULL },   { "tpoke80", NULL },
    { "vtext", NULL },      { "vctrl", NULL },      { "vcursor", NULL },
    { "vescape", NULL },    { "vcase", NULL },      { "vcase-caps", NULL },
    { "vstat", NULL },
    { "vg256", NULL },      { "vg256-circles", NULL }, { "vg256-fill", NULL },
    { "vg128", NULL },      { "vg128-circles", NULL }, { "vg128-fill", NULL },
    { "vgmode", NULL },     { "vgbuf", NULL },
};

enum { OP_WRITE = 1, OP_GETSTT = 2, OP_MOUSE = 3, OP_DUMP = 4, OP_OPEN = 5, OP_CLOSE = 6,
       OP_USE = 7, OP_SETSTT = 9, OP_FILL = 10, OP_INFO = 11, OP_POKE = 12, OP_VDG = 13,
       OP_VGFX = 14, OP_VBUF = 15 };

#define SCREEN_MAX (160u * 200u)

/* ---- NitrOS-9's fonts and patterns, from the released disk ------------- */

static bool disk_read(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    FILE *f = (FILE *)ctx;
    return fseek(f, (long)(lsn * OS9_SECTOR_SIZE), SEEK_SET) == 0 &&
           fread(buf, 1u, OS9_SECTOR_SIZE, f) == OS9_SECTOR_SIZE;
}

static bool disk_write(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    (void)ctx;
    (void)lsn;
    (void)buf;
    return false;
}

/* What the recorder's startup does: merge these to a window. */
static int load_buffers(os9_win_t *w) {
    static const char *const k_files[] = {
        "sys/stdfonts", "sys/stdptrs", "sys/stdpats_2", "sys/stdpats_4", "sys/stdpats_16",
    };
    static os9_rbf_cache_t cache;
    static os9_rbf_vol_t   vol;
    FILE *f = fopen(PICO_OS9_ROMS_DIR "/nos96309l2v030300coco3_40d_1.dsk", "rb");
    if (f == NULL) {
        fprintf(stderr, "SKIP: no NitrOS-9 disk in roms/ (run tools/setup.sh)\n");
        exit(TEST_SKIP_CODE);
    }
    os9_block_dev_t dev = { .ctx = f, .total_sectors = 1440u, .read_only = true,
                            .read_sector = disk_read, .write_sector = disk_write };
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_mount(&vol, &cache, 0u, 0u, &dev) == OS9_E_OK, "mount the disk");
    for (size_t i = 0; i < sizeof(k_files) / sizeof(k_files[0]); i++) {
        os9_rbf_path_t p;
        CHECK(os9_rbf_open(&vol, vol.dd_dir, k_files[i], OS9_MODE_READ, &p) == OS9_E_OK,
              "open %s", k_files[i]);
        uint8_t  buf[256];
        uint16_t got = 0u;
        while (os9_rbf_read(&p, buf, sizeof(buf), false, &got) == OS9_E_OK && got > 0u) {
            for (uint16_t b = 0; b < got; b++) {
                CHECK(os9_win_put_byte(w, NULL, buf[b]) == OS9_E_OK, "load %s", k_files[i]);
            }
        }
        (void)os9_rbf_close(&p, NULL);
    }
    os9_rbf_unmount(&vol);
    fclose(f);
    return 0;
}

/* ---- Replay ------------------------------------------------------------ */

/* The GIME's code for a character: these three are not where ASCII has them. */
static uint8_t gime_char(uint8_t ch) {
    if (ch == 0x7Fu) return 0xFFu; /* never stored: it would show as nothing */
    return (ch == '^') ? 0x60u : (ch == '_') ? 0x7Fu : (ch == '`') ? 0x27u : ch;
}

/* The window's screen as a CoCo 3 holds it: packed pixels with the pointer and
 * the text cursor in them, which pico-os9 puts on only as it displays them, or a character and
 * a GIME attribute (blink, underline, 3 bits each of colour) for each cell. */
static size_t screen_bytes(const os9_win_t *w, uint8_t *out, size_t size) {
    if (w->is_gfx) {
        size_t have = (size_t)w->gfx.stride * w->gfx.height;
        if (size > have) return 0u;
        memcpy(out, w->gfx.pixels, size);
        os9_gfx_pointer_t ptr;
        if (w->scr == os9_win_active(w->mgr)->scr && os9_win_pointer(w->mgr, &ptr)) {
            for (size_t bit = 0; bit < size * 8u; bit += w->gfx.bpp) {
                size_t   px = bit / w->gfx.bpp;
                unsigned v  = os9_gfx_pointer_bits(&ptr, &w->gfx, (int32_t)(px % w->gfx.width),
                                                   (int32_t)(px / w->gfx.width));
                out[bit >> 3] ^= (uint8_t)(v << (8u - w->gfx.bpp - (bit & 7u)));
            }
        }
        os9_gfx_cursor_t cur;
        if (w->scr == os9_win_active(w->mgr)->scr && os9_win_gfx_cursor(w->mgr, &cur)) {
            for (size_t bit = 0; bit < size * 8u; bit += w->gfx.bpp) {
                size_t   px = bit / w->gfx.bpp;
                unsigned v  = os9_gfx_cursor_bits(&cur, &w->gfx, (int32_t)(px % w->gfx.width),
                                                  (int32_t)(px / w->gfx.width));
                out[bit >> 3] ^= (uint8_t)(v << (8u - w->gfx.bpp - (bit & 7u)));
            }
        }
        return size;
    }
    size_t           n    = 0u;
    const os9_win_t *on   = os9_win_active(w->mgr);
    const bool       here = w->scr == on->scr;
    for (unsigned r = 0; r < w->text.rows; r++) {
        for (unsigned c = 0; c < w->text.cols && n + 2u <= size; c++) {
            uint8_t a  = w->scr->text.attr[r][c];
            bool    ul = ((w->scr->text.ul[r][c >> 3] >> (c & 7u)) & 1u) != 0u;
            out[n++] = gime_char(w->scr->text.ch[r][c]);
            bool    bl = ((w->scr->text.bl[r][c >> 3] >> (c & 7u)) & 1u) != 0u;
            if (here && on->text.cursor_on && r == on->text.cy && c == on->text.cx) {
                a = (uint8_t)((a >> 4) | (a << 4));
            }
            out[n++] = (uint8_t)((bl ? 0x80u : 0u) | (ul ? 0x40u : 0u) | ((a & 7u) << 3) | ((a >> 4) & 7u));
        }
    }
    return n;
}

static size_t unpack(const uint8_t *in, size_t len, uint8_t *out, size_t max) {
    size_t i = 0u, n = 0u;
    while (i < len) {
        uint8_t h     = in[i++];
        bool    run   = h >= 128u;
        size_t  count = run ? h - 126u : h + 1u;
        if (n + count > max || i + (run ? 1u : count) > len) return 0u;
        if (run) {
            memset(&out[n], in[i++], count);
        } else {
            memcpy(&out[n], &in[i], count);
            i += count;
        }
        n += count;
    }
    return n;
}

static void write_picture(const char *name, unsigned dump, uint8_t sty,
                          const uint8_t *want, const uint8_t *got, size_t size) {
    static const uint8_t k_rgb[8][3] = {
        { 255, 255, 255 }, { 0, 0, 160 }, { 0, 0, 0 },   { 0, 170, 0 },
        { 200, 0, 0 },     { 230, 230, 0 }, { 200, 0, 200 }, { 0, 200, 200 },
    };
    const os9_sty_info_t *info = os9_sty_lookup(sty);
    if (info == NULL || !info->is_gfx) return;
    unsigned bpp = info->bpp, width = info->width;
    unsigned height = (unsigned)(size * 8u / bpp / width);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s-%u.ppm", PICO_OS9_GFX_DIFF_DIR, name, dump);
    FILE *f = fopen(path, "wb");
    if (f == NULL) return;
    fprintf(f, "P6\n%u %u\n255\n", width * 3u, height);
    for (unsigned y = 0; y < height; y++) {
        for (unsigned part = 0; part < 3u; part++) {
            for (unsigned x = 0; x < width; x++) {
                size_t   bit   = (size_t)(y * width + x) * bpp;
                unsigned shift = 8u - bpp - (unsigned)(bit & 7u);
                unsigned a     = (want[bit >> 3] >> shift) & ((1u << bpp) - 1u);
                unsigned b     = (got[bit >> 3] >> shift) & ((1u << bpp) - 1u);
                const uint8_t same[3] = { 225, 225, 225 }, diff[3] = { 255, 0, 0 };
                fwrite(part == 0u ? k_rgb[a & 7u] : part == 1u ? k_rgb[b & 7u]
                                  : a == b ? same : diff, 1u, 3u, f);
            }
        }
    }
    fclose(f);
    fprintf(stderr, "    picture: %s\n", path);
}

static unsigned be16(const uint8_t *p) {
    return (unsigned)(p[0] << 8) | p[1];
}

/* The recorder is one process, which selects only its current window. */
static os9_win_t *selected_win(void *ctx, const os9_proc_t *p) {
    (void)p;
    return *(os9_win_t **)ctx;
}

/* F$ClrBlk, of one that a status call mapped. */
static void clr_blk(os9_kernel_t *k, os9_proc_t *p, uint16_t at) {
    const unsigned slot = at / OS9_BLOCK_SIZE;
    if ((p->held_slots & (1u << slot)) != 0u) os9_mem_release(&k->mem, p->vm.dat.block[slot]);
    p->held_slots &= (uint8_t)~(1u << slot);
    os9_vm_unmap_slot(&p->vm, slot);
}

/* Replay one recording. Returns how many things differed, or -1 if the file
 * cannot be read. `say` reports each difference. */
static int replay(const char *name, bool say) {
    static uint8_t       ram[128u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static os9_proc_t    proc;
    static os9_win_t    *selected;
    static uint8_t       rec[65536], want[SCREEN_MAX], got[SCREEN_MAX];

    char path[512];
    snprintf(path, sizeof(path), "%s/%s.gfx", PICO_OS9_GFX_DIR, name);
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "%s: cannot open\n", path);
        return -1;
    }
    size_t len = fread(rec, 1u, sizeof(rec), f);
    fclose(f);
    if (len < 5u || len == sizeof(rec) || memcmp(rec, "PGFX", 4u) != 0) {
        fprintf(stderr, "%s: not a recording\n", path);
        return -1;
    }
    uint8_t sty = rec[4];

    os9_kernel_init(&k, ram, 128u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    memset(&proc, 0, sizeof(proc));
    for (unsigned d = 0; d < OS9_DAT_SLOTS; d++) os9_vm_unmap_slot(&proc.vm, d);
    /* Opened and closed as the recorder's startup does: an open window holds one
     * of CoWin's window tables, which overlays take too. */
    os9_win_on_open(os9_win_get(&wm, 7u));
    if (load_buffers(os9_win_get(&wm, 7u)) != 0) return -1;
    os9_win_on_close(os9_win_get(&wm, 7u));

    os9_win_t *w     = os9_win_get(&wm, 1u);
    os9_win_on_open(w);
    selected         = w;
    wm.selected_win  = selected_win;
    wm.selected_ctx  = &selected;
    int        bad   = 0;
    unsigned   dumps = 0u, writes = 0u, stats = 0u;
    static uint8_t vgfx[OS9_VDGFX_BYTES]; /* the last such screen: the next is what differs */
    memset(vgfx, 0, sizeof(vgfx));
    size_t     i     = 5u;
    while (i + 3u <= len) {
        uint8_t        op = rec[i];
        unsigned       n  = be16(&rec[i + 1u]);
        const uint8_t *pl = &rec[i + 3u];
        i += 3u + n;
        if (op == OP_USE) {
            w = os9_win_get(&wm, (uint8_t)(1u + pl[0]));
            continue;
        }
        if (op == OP_MOUSE) { /* X, Y, button A, button B */
            if (pl[4] == 0u) os9_win_mouse_button(&wm, 0u, false);
            if (pl[5] == 0u) os9_win_mouse_button(&wm, 1u, false);
            os9_win_mouse_move(&wm, (int16_t)((int)be16(&pl[0]) - wm.mouse.x),
                               (int16_t)((int)be16(&pl[2]) - wm.mouse.y));
            if (pl[4] != 0u) os9_win_mouse_button(&wm, 0u, true);
            if (pl[5] != 0u) os9_win_mouse_button(&wm, 1u, true);
            continue;
        }
        uint8_t err = OS9_E_OK, want_err = rec[i++];
        switch (op) {
        case OP_WRITE:
            writes++;
            for (unsigned b = 0; b < n && err == OS9_E_OK; b++) {
                err = os9_win_put_byte(w, &proc, pl[b]);
                if (b > 0u && pl[b - 1u] == 0x1Bu && pl[b] == 0x21u) selected = w; /* Select */
            }
            break;
        case OP_GETSTT: {
            stats++;
            proc.vm.cpu.a = pl[0] == OS9_SS_JOY ? 0xFFu : 0u;   /* SS.Joy has to set it */
            proc.vm.cpu.b = pl[0];
            proc.vm.cpu.x = (uint16_t)be16(&pl[1]);
            proc.vm.cpu.y = (uint16_t)be16(&pl[3]);
            err = os9_win_getstt(w, &proc, pl[0]);
            /* D is an answer only from SS.FBRgs, and A from SS.Joy and, on a VDG screen,
             * SS.Cursr (vcase has the characters it gives); from the rest it is
             * the path's number and the code. */
            unsigned wd = be16(&rec[i]), wx = be16(&rec[i + 2u]), wy = be16(&rec[i + 4u]);
            unsigned d  = (unsigned)(proc.vm.cpu.a << 8) | proc.vm.cpu.b;
            if (pl[0] == OS9_SS_JOY) d = (d & 0xFF00u) | (wd & 0x00FFu);
            else if (pl[0] == OS9_SS_CURSR && w->is_vdg) d = (d & 0xFF00u) | (wd & 0x00FFu);
            else if (pl[0] != OS9_SS_FBRGS) d = wd;
            if (err == OS9_E_OK && (d != wd || proc.vm.cpu.x != wx || proc.vm.cpu.y != wy)) {
                bad++;
                if (say) {
                    fprintf(stderr, "  %s: GetStat $%02X gave D=%04X X=%u Y=%u, "
                            "NitrOS-9 D=%04X X=%u Y=%u\n", name, pl[0], d, proc.vm.cpu.x,
                            proc.vm.cpu.y, wd, wx, wy);
                }
            }
            i += 6u;
            break;
        }
        case OP_SETSTT:
            proc.vm.cpu.x = (uint16_t)be16(&pl[1]);
            proc.vm.cpu.y = (uint16_t)be16(&pl[3]);
            err = os9_win_setstt(w, &proc, pl[0], &k);
            break;
        case OP_DUMP: {
            size_t size = be16(pl), packed = be16(&rec[i]);
            dumps++;
            if (size > SCREEN_MAX || unpack(&rec[i + 2u], packed, want, SCREEN_MAX) != size) {
                fprintf(stderr, "%s: a bad dump\n", path);
                return -1;
            }
            i += 2u + packed;
            os9_win_mouse_tick(&wm); /* takes in what was poked */
            size_t   have = screen_bytes(w, got, size);
            if (!w->is_gfx && w->scr->text.vram != NULL &&
                memcmp(w->scr->text.vram, want, size) != 0) {
                bad++;
                if (say) fprintf(stderr, "  %s: screen %u, as a program maps it, differs\n",
                                 name, dumps);
            }
            size_t   diff = 0u, first = 0u;
            for (size_t b = 0; !w->is_gfx && b < size; b += 2u) want[b] &= 0x7Fu;
            for (size_t b = 0; b < size; b++) {
                if (b >= have || want[b] != got[b]) {
                    if (diff++ == 0u) first = b;
                }
            }
            if (diff != 0u) {
                bad++;
                if (say) {
                    fprintf(stderr, "  %s: screen %u differs in %zu of %zu bytes, first at %zu "
                            "($%02X, NitrOS-9 $%02X)\n",
                            name, dumps, diff, size, first, got[first], want[first]);
                    if (have == size) write_picture(name, dumps, sty, want, got, size);
                }
            }
            break;
        }
        case OP_FILL: { /* group, buffer, bytes: as SS.MpGPB would have it written */
            os9_gp_buf_t *b = os9_gp_find(&wm.gp, pl[0], pl[1]);
            if (b == NULL || n < 2u || n - 2u > b->data_bytes) {
                err = OS9_E_BADBUF;
            } else {
                memcpy(b->data, &pl[2], n - 2u);
            }
            break;
        }
        case OP_INFO: { /* SS.ScInf: A, X, Y and U; B is wherever the block is */
            stats++;
            proc.vm.cpu.a = proc.vm.cpu.b = 0xEEu;
            proc.vm.cpu.x = proc.vm.cpu.y = proc.vm.cpu.u = 0xEEEEu;
            err = os9_win_getstt(w, &proc, OS9_SS_SCINF);
            unsigned wa = rec[i], wx = be16(&rec[i + 1u]), wy = be16(&rec[i + 3u]),
                     wu = be16(&rec[i + 5u]);
            if (err == OS9_E_OK && (proc.vm.cpu.a != wa || proc.vm.cpu.x != wx ||
                                    proc.vm.cpu.y != wy || proc.vm.cpu.u != wu)) {
                bad++;
                if (say) {
                    fprintf(stderr, "  %s: SS.ScInf %u gave A=%u X=%u Y=%04X U=%04X, "
                            "NitrOS-9 A=%u X=%u Y=%04X U=%04X\n", name, stats, proc.vm.cpu.a,
                            proc.vm.cpu.x, proc.vm.cpu.y, proc.vm.cpu.u, wa, wx, wy, wu);
                }
            }
            i += 7u;
            break;
        }
        case OP_POKE: { /* offset, bytes: where SS.ScInf says, held as F$MapBlk does */
            err = os9_win_getstt(w, &proc, OS9_SS_SCINF);
            if (err == OS9_E_OK) {
                uint16_t blk = proc.vm.cpu.b;
                (void)os9_mem_hold(&k.mem, blk);
                memcpy(os9_mem_ptr(&k.mem, blk) + be16(pl), &pl[2], n - 2u);
                os9_mem_release(&k.mem, blk);
            }
            break;
        }
        case OP_VDG: { /* SS.AlfaS: A, the cursor's offset, and what it maps */
            stats++;
            proc.vm.cpu.a = 0xEEu;
            err = os9_win_getstt(w, &proc, OS9_SS_ALFAS);
            unsigned wa = rec[i], wc = be16(&rec[i + 1u]);
            i += 3u;
            if (want_err != OS9_E_OK) break;
            size_t packed = be16(&rec[i]);
            if (unpack(&rec[i + 2u], packed, want, SCREEN_MAX) != OS9_VDG_BYTES) {
                fprintf(stderr, "%s: a bad VDG screen\n", path);
                return -1;
            }
            i += 2u + packed;
            if (err != OS9_E_OK) break;
            uint16_t at = proc.vm.cpu.x;
            for (uint16_t b = 0; b < OS9_VDG_BYTES; b++) {
                (void)os9_vm_read8(&proc.vm, (uint16_t)(at + b), &got[b]);
            }
            size_t first = 0u;
            while (first < OS9_VDG_BYTES && got[first] == want[first]) first++;
            if (first < OS9_VDG_BYTES || proc.vm.cpu.a != wa ||
                (uint16_t)(proc.vm.cpu.y - at) != wc) {
                bad++;
                if (say) {
                    fprintf(stderr, "  %s: after write %u, A=%u and the cursor at %u, NitrOS-9 "
                            "A=%u at %u; screen the same up to %zu\n", name, writes,
                            proc.vm.cpu.a, (unsigned)(uint16_t)(proc.vm.cpu.y - at), wa, wc, first);
                }
            }
            break;
        }
        case OP_VGFX: { /* SS.DStat: A, Y, and the screen it maps */
            stats++;
            err = os9_win_getstt(w, &proc, OS9_SS_DSTAT);
            unsigned wa = rec[i], wy = be16(&rec[i + 1u]);
            i += 3u;
            if (want_err != OS9_E_OK) break;
            size_t packed = be16(&rec[i]);
            if (unpack(&rec[i + 2u], packed, want, SCREEN_MAX) != sizeof(vgfx)) {
                fprintf(stderr, "%s: a bad graphics screen\n", path);
                return -1;
            }
            i += 2u + packed;
            size_t diff = 0u, first = 0u;
            if (err != OS9_E_OK) break;
            uint16_t at = proc.vm.cpu.x;
            for (uint16_t b = 0; b < sizeof(vgfx); b++) {
                vgfx[b] ^= want[b];
                (void)os9_vm_read8(&proc.vm, (uint16_t)(at + b), &got[b]);
                if (got[b] != vgfx[b] && diff++ == 0u) first = b;
            }
            clr_blk(&k, &proc, at);
            if (diff != 0u || proc.vm.cpu.a != wa || proc.vm.cpu.y != wy) {
                bad++;
                if (say) {
                    fprintf(stderr, "  %s: after write %u, SS.DStat gave A=%u Y=%04X, NitrOS-9 A=%u "
                            "Y=%04X; %zu bytes differ, the first %zu ($%02X, NitrOS-9 $%02X)\n",
                            name, writes, proc.vm.cpu.a, proc.vm.cpu.y, wa, wy, diff, first,
                            got[first], vgfx[first]);
                }
            }
            break;
        }
        case OP_VBUF: { /* SS.AAGBf: Y, the buffer's number */
            stats++;
            err = os9_win_setstt(w, &proc, OS9_SS_AAGBF, &k);
            unsigned wn = rec[i++];
            if (err != OS9_E_OK || want_err != OS9_E_OK) break;
            clr_blk(&k, &proc, proc.vm.cpu.x);
            if (proc.vm.cpu.y != wn) {
                bad++;
                if (say) fprintf(stderr, "  %s: buffer %u, NitrOS-9 %u\n", name, proc.vm.cpu.y, wn);
            }
            break;
        }
        case OP_OPEN: {
            /* /w6 and /w5 are VDG screens, as the recorder's xmode made them. Which
             * device it is does not show, so they take their slot's window here. */
            os9_win_t *o = os9_win_get(&wm, (uint8_t)(1u + pl[0]));
            if (n >= 4u && pl[3] == '6') o->scf.default_opts[OS9_SCF_PAR] = 1u;
            if (n >= 4u && pl[3] == '5') o->scf.default_opts[OS9_SCF_PAR] = 0u;
            os9_win_on_open(o);
            break;
        }
        case OP_CLOSE:
            os9_win_on_close(os9_win_get(&wm, (uint8_t)(1u + pl[0])));
            break;
        default:
            break;
        }
        if (err != want_err) {
            bad++;
            if (say) {
                fprintf(stderr, "  %s: write %u gave error %u, NitrOS-9 %u\n",
                        name, writes, err, want_err);
            }
        }
    }
    if (lock_check_end() != 0u) {
        fprintf(stderr, "  %s: the lock was not held as it has to be\n", name);
        return -1;
    }
    if (dumps == 0u && stats == 0u) {
        fprintf(stderr, "%s: nothing to compare\n", path);
        return -1;
    }
    return bad;
}

int main(void) {
    unsigned same = 0u, gaps = 0u;
    for (size_t i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        const char *name = k_cases[i].name, *gap = k_cases[i].gap;
        int bad = replay(name, gap == NULL);
        CHECK(bad >= 0, "%s did not replay", name);
        if (gap == NULL) {
            CHECK(bad == 0, "%s is not what NitrOS-9 draws", name);
            same += bad == 0;
        } else {
            CHECK(bad != 0, "%s now matches NitrOS-9: take its gap out of the table", name);
            printf("known gap: %s: %s\n", name, gap);
            gaps++;
        }
    }
    printf("%u cases the same as NitrOS-9, %u known gaps\n", same, gaps);
    TEST_DONE();
}
