/* test_os9_win.c — M6 unit & real NitrOS-9 3.3.0 integration tests for
 * multi-window console (/term, /w, /w1../w7), CoCo 3 WindInt/GrfDrv 2D
 * graphics, Get/Put buffers, native 320x320 16c/256c/RGB565 modes,
 * real wcreate, and concurrent shells (design.md §6.1, §7 M6, §8 #9).
 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "os9_gfx.h"
#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_keymap.h"
#include "os9_win.h"
#include "lock_check.h"
#include "test_util.h"

/* ---- Helpers ---------------------------------------------------------- */

static void win_send(os9_win_t *w, const uint8_t *bytes, size_t len) {
    for (size_t i = 0; i < len; i++) {
        uint8_t err = os9_win_put_byte(w, NULL, bytes[i]);
        if (err != OS9_E_OK) {
            fprintf(stderr, "win_send failed at byte %zu (0x%02X): err #%u\n",
                    i, bytes[i], (unsigned)err);
            exit(1);
        }
    }
}

/* The first error, as a write that stops there would return it. */
static uint8_t send_err(os9_win_t *w, const uint8_t *bytes, size_t len) {
    for (size_t i = 0; i < len; i++) {
        uint8_t err = os9_win_put_byte(w, NULL, bytes[i]);
        if (err != OS9_E_OK) return err;
    }
    return OS9_E_OK;
}

static uint32_t fnv1a_panel(os9_win_mgr_t *mgr, const os9_win_status_info_t *st) {
    uint32_t h = 2166136261u;
    uint16_t line[OS9_PANEL_W];
    for (uint16_t y = 0; y < OS9_PANEL_H; y++) {
        os9_win_render_panel_scanline(mgr, st, y, line);
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            h ^= (uint32_t)(line[x] & 0xFFu);
            h *= 16777619u;
            h ^= (uint32_t)(line[x] >> 8);
            h *= 16777619u;
        }
    }
    return h;
}

static bool text_contains(const os9_console_fb_t *fb, const char *needle) {
    size_t nlen = strlen(needle);
    for (uint8_t r = 0; r < fb->rows; r++) {
        if (nlen > fb->cols) continue;
        for (uint8_t c = 0; c <= (uint8_t)(fb->cols - nlen); c++) {
            if (memcmp(&fb->scr->ch[r][c], needle, nlen) == 0) {
                return true;
            }
        }
    }
    return false;
}

/* ---- Part 1: CoCo 3 Palette, Screen Types, Primitives & Get/Put ------- */

static int test_graphics_and_windows_unit(void) {
    static uint8_t       ram[128u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;

    os9_kernel_init(&k, ram, 128u, OS9_VM_CPU_6309_NAT);
    uint16_t free0 = k.mem.free_blocks;

    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);

    /* CoCo 3 6-bit RGB palette conversion (cowin.asm L02F3/L02F7). */
    CHECK(os9_coco3_to_rgb565(0x3Fu) == OS9_RGB565(255, 255, 255), "0x3F != white");
    CHECK(os9_coco3_to_rgb565(0x00u) == OS9_RGB565(0, 0, 0),       "0x00 != black");
    CHECK(os9_coco3_to_rgb565(0x24u) == OS9_RGB565(255, 0, 0),     "0x24 != red");
    CHECK(os9_coco3_to_rgb565(0x12u) == OS9_RGB565(0, 255, 0),     "0x12 != green");
    CHECK(os9_coco3_to_rgb565(0x09u) == OS9_RGB565(0, 0, 255),     "0x09 != blue");
    CHECK(os9_coco3_to_rgb565(0x36u) == OS9_RGB565(255, 255, 0),   "0x36 != yellow");
    CHECK(os9_coco3_to_rgb565(0x1Bu) == OS9_RGB565(0, 255, 255),   "0x1B != cyan");
    CHECK(os9_coco3_to_rgb565(0x2Du) == OS9_RGB565(255, 0, 255),   "0x2D != magenta");

    /* Window 0 (/term) pre-defined as 53x32 native text. */
    os9_win_t *w0 = os9_win_get(&wm, 0u);
    CHECK(w0->defined && !w0->is_gfx && w0->sty == OS9_STY_PC_53X32, "/term init");
    CHECK(w0->cw_w == 53u && w0->cw_h == 32u, "/term dims %ux%u", w0->cw_w, w0->cw_h);

    /* Status bar toggles native text rows 32 -> 31 -> 32 cleanly AND preserves cursor! */
    os9_cfb_goto(&w0->text, 13u, 7u);
    os9_win_set_status_bar(&wm, true);
    CHECK(w0->cw_h == 31u && w0->scf.rows == 31u, "status bar should set 31 rows");
    CHECK(w0->text.cx == 13u && w0->text.cy == 7u,
          "status bar on must preserve cursor (got %u,%u)", w0->text.cx, w0->text.cy);
    os9_win_set_status_bar(&wm, false);
    CHECK(w0->cw_h == 32u && w0->scf.rows == 32u, "status bar off should restore 32 rows");
    CHECK(w0->text.cx == 13u && w0->text.cy == 7u,
          "status bar off must preserve cursor (got %u,%u)", w0->text.cx, w0->text.cy);
    os9_cfb_goto(&w0->text, 0u, 0u);

    /* Window 1: CoCo 3 STy 8 (320x192 16-color, 4 x 8 KB VidRAM blocks). */
    os9_win_t *w1 = os9_win_get(&wm, 1u);
    const uint8_t dwset_sty8[] = {
        0x1B, 0x20, OS9_STY_GFX_320_16, 0, 0, 40, 24, 4, 2, 1
    };
    win_send(w1, dwset_sty8, sizeof(dwset_sty8));
    CHECK(w1->defined && w1->is_gfx && w1->sty == OS9_STY_GFX_320_16, "STy 8 DWSet");
    CHECK(w1->gfx.num_blks == 4u, "STy 8 should use 4 blocks, got %u", w1->gfx.num_blks);
    CHECK(k.mem.free_blocks == free0 - 4u, "VidRAM accounting mismatch");
    CHECK(k.mem.flags[w1->gfx.first_blk] == OS9_BLK_VID_RAM, "block flag != OS9_BLK_VID_RAM");
    /* F$GBlkMp shows them as RAM in use, as GrfDrv's F$AlHRAM leaves them: EOU's
     * Thexder finds its window's screen by blocks that went from 0 to $01. */
    for (uint16_t j = 0; j < 4u; j++) {
        CHECK(os9_mem_blkmap_flag(&k.mem, (uint16_t)(w1->gfx.first_blk + j)) ==
              OS9_BLK_RAM_IN_USE, "F$GBlkMp shows screen block %u as $%02X", j,
              os9_mem_blkmap_flag(&k.mem, (uint16_t)(w1->gfx.first_blk + j)));
    }
    CHECK(w1->has_unread, "background output on /w1 should set has_unread");

    /* Selecting /w1 clears has_unread. */
    CHECK(os9_win_select(&wm, 1u), "select /w1");
    CHECK(!w1->has_unread && wm.active_win == 1u, "select should clear has_unread");

    /* A screen a program has mapped with F$MapBlk (which holds its blocks) is
     * written without a write call, so it is drawn whole each time, as an
     * SS.AScrn screen is; and only while it is mapped. */
    {
        bool is_text = true, full = false, st = false;
        (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
        CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u && !is_text,
              "an unchanged screen is not drawn again");
        uint16_t blk = (uint16_t)(w1->gfx.first_blk + 2u);
        CHECK(os9_mem_hold(&k.mem, blk), "hold a screen block, as F$MapBlk does");
        os9_mem_ptr(&k.mem, blk)[100] = 0x5Au;
        CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0x000FFFFFu,
              "a mapped screen is not drawn whole");
        CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0x000FFFFFu,
              "a mapped screen is drawn whole only once");
        os9_mem_release(&k.mem, blk);
        CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0x000FFFFFu,
              "a screen let go is not drawn once more");
        CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u,
              "an unmapped screen is still drawn whole");
        /* Held, written and let go between two frames: no frame saw it held, and
         * what was written is still drawn. */
        CHECK(os9_mem_hold(&k.mem, blk), "hold it again");
        os9_mem_ptr(&k.mem, blk)[100] = 0u;
        os9_mem_release(&k.mem, blk);
        CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0x000FFFFFu,
              "what was written while it was held, between frames, is not drawn");
        CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u,
              "and is drawn more than once");
    }

    /* ScaleSw=ON by default on CoCo 3 STy 8: virtual (200, 50) -> physical (100, 50). */
    const uint8_t draw_seq[] = {
        /* SetDPtr(200, 50) -> phys (100, 50) */
        0x1B, 0x40, 0x00, 200, 0x00, 50,
        /* Box to (400, 150) -> phys (200, 150) in fg=4 (red) */
        0x1B, 0x48, 0x01, 0x90, 0x00, 150,
        /* FColor 3 (green), SetDPtr(300, 100) -> phys (150, 100), FFill interior! */
        0x1B, 0x32, 3,
        0x1B, 0x40, 0x01, 0x2C, 0x00, 100,
        0x1B, 0x4F,
        /* FColor 5 (yellow), Circle R=40 -> rx=20, ry=20 at (150, 100) */
        0x1B, 0x32, 5,
        0x1B, 0x50, 0x00, 40,
        /* FColor 6 (magenta), Filled Circle R=16 at (150, 100) */
        0x1B, 0x32, 6,
        0x1B, 0x53, 0x00, 16,
    };
    win_send(w1, draw_seq, sizeof(draw_seq));

    /* Verify exact pixel results! */
    CHECK(os9_gfx_get_pixel(&w1->gfx, 100, 50)  == 4u, "Box corner should be red (4)");
    CHECK(os9_gfx_get_pixel(&w1->gfx, 200, 150) == 4u, "Box opposite corner should be red (4)");
    CHECK(os9_gfx_get_pixel(&w1->gfx, 99,  50)  == 2u, "Outside box should remain bg black (2)");
    CHECK(os9_gfx_get_pixel(&w1->gfx, 105, 55)  == 3u, "FFill interior should be green (3)");
    CHECK(os9_gfx_get_pixel(&w1->gfx, 150, 100) == 6u, "FCircle center should be magenta (6)");
    CHECK(os9_gfx_get_pixel(&w1->gfx, 170, 100) == 5u, "Circle rim should be yellow (5)");

    /* Verify vertical centering + border color on 320x320 RGB565 panel scanline. */
    uint16_t line[OS9_PANEL_W];
    os9_win_render_panel_scanline(&wm, NULL, 0u, line);
    CHECK(line[0] == os9_coco3_to_rgb565(0x09u), "top border should be CoCo blue (pal[1])");
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(w1->gfx.y_offset + 100u), line);
    CHECK(line[150] == os9_coco3_to_rgb565(0x2Du), "panel center should be magenta");
    CHECK(line[100] == os9_coco3_to_rgb565(0x24u), "panel box edge should be red");

    /* Arc test: upper semicircle only (clip line from (-40, 0) to (40, 0)). */
    const uint8_t arc_seq[] = {
        0x1B, 0x35, 0x00,                   /* ScaleSw OFF (1:1 pixels) */
        0x1B, 0x32, 7,                      /* FColor 7 (cyan)          */
        0x1B, 0x40, 0x00, 50, 0x00, 100,    /* SetDPtr (50, 100)        */
        0x1B, 0x52,                         /* Arc                      */
        0x00, 20, 0x00, 20,                 /* Rx=20, Ry=20             */
        0xFF, 0xEC, 0x00, 0x00,             /* Xo1=-20, Yo1=0           */
        0x00, 0x14, 0x00, 0x00,             /* Xo2=+20, Yo2=0           */
    };
    win_send(w1, arc_seq, sizeof(arc_seq));
    CHECK(os9_gfx_get_pixel(&w1->gfx, 50, 120) == 7u ||
          os9_gfx_get_pixel(&w1->gfx, 50, 80)  == 7u, "Arc should draw visible half");
    CHECK(os9_gfx_get_pixel(&w1->gfx, 50, 120) != os9_gfx_get_pixel(&w1->gfx, 50, 80),
          "Arc should clip opposite half");

    /* GetBlk / PutBlk / LSet XOR test (ScaleSw=OFF). */
    const uint8_t gp_seq[] = {
        /* GetBlk grp=10 buf=1 at (100, 50) size (16, 16) */
        0x1B, 0x2C, 10, 1, 0x00, 100, 0x00, 50, 0x00, 16, 0x00, 16,
        /* PutBlk grp=10 buf=1 at (10, 10) with LSet=NONE */
        0x1B, 0x2F, OS9_LSET_NONE,
        0x1B, 0x2D, 10, 1, 0x00, 10, 0x00, 10,
    };
    win_send(w1, gp_seq, sizeof(gp_seq));
    CHECK(os9_gfx_get_pixel(&w1->gfx, 10, 10) == 4u, "PutBlk corner should be red (4)");
    CHECK(os9_gfx_get_pixel(&w1->gfx, 15, 15) == 3u, "PutBlk interior should be green (3)");

    /* XOR PutBlk over itself cancels pixels to 0! */
    const uint8_t xor_seq[] = {
        0x1B, 0x2F, OS9_LSET_XOR,
        0x1B, 0x2D, 10, 1, 0x00, 10, 0x00, 10,
        0x1B, 0x2F, OS9_LSET_NONE,
    };
    win_send(w1, xor_seq, sizeof(xor_seq));
    CHECK(os9_gfx_get_pixel(&w1->gfx, 10, 10) == 0u, "XOR PutBlk should zero corner");
    CHECK(os9_gfx_get_pixel(&w1->gfx, 15, 15) == 0u, "XOR PutBlk should zero interior");

    /* GPLoad streaming test (grp=10 buf=2, STy 8, 4x2 pixels = 4 bytes). */
    const uint8_t gpload_seq[] = {
        0x1B, 0x2B, 10, 2, OS9_STY_GFX_320_16,
        0x00, 4, 0x00, 2, 0x00, 4,
        0x12, 0x34, 0x56, 0x78,
        0x1B, 0x2D, 10, 2, 0x00, 2, 0x00, 2,
    };
    win_send(w1, gpload_seq, sizeof(gpload_seq));
    CHECK(os9_gfx_get_pixel(&w1->gfx, 2, 2) == 1u &&
          os9_gfx_get_pixel(&w1->gfx, 3, 2) == 2u &&
          os9_gfx_get_pixel(&w1->gfx, 4, 2) == 3u &&
          os9_gfx_get_pixel(&w1->gfx, 5, 2) == 4u &&
          os9_gfx_get_pixel(&w1->gfx, 2, 3) == 5u &&
          os9_gfx_get_pixel(&w1->gfx, 5, 3) == 8u, "GPLoad + PutBlk mismatch");

    /* OWSet / OWEnd overlay save & restore on graphics surface. */
    uint16_t before_ov = os9_gfx_get_pixel(&w1->gfx, 150, 100);
    const uint8_t ov_open[] = { 0x1B, 0x22, 1, 16, 10, 8, 6, 0, 7 }; /* save=1, bg=7 */
    win_send(w1, ov_open, sizeof(ov_open));
    CHECK(os9_gfx_get_pixel(&w1->gfx, 150, 100) == 7u, "OWSet should clear overlay to bg=7");
    const uint8_t ov_close[] = { 0x1B, 0x23 };
    win_send(w1, ov_close, sizeof(ov_close));
    CHECK(os9_gfx_get_pixel(&w1->gfx, 150, 100) == before_ov, "OWEnd must restore saved pixels");

    /* KillBuf + DWEnd must free ALL VidRAM blocks back to free0! */
    const uint8_t cleanup[] = { 0x1B, 0x2A, 10, 0, 0x1B, 0x24 };
    win_send(w1, cleanup, sizeof(cleanup));
    CHECK(!w1->defined && !w1->is_gfx, "DWEnd should undefine /w1");
    CHECK(k.mem.free_blocks == free0,
          "all VidRAM blocks must be freed after KillBuf+DWEnd (%u vs %u)",
          k.mem.free_blocks, free0);

    /* ---- Native PicoCalc 320x320 256-color (STy 21) & RGB565 (STy 22) ---- */
    os9_win_t *w2 = os9_win_get(&wm, 2u);
    const uint8_t dw21[] = {
        0x1B, 0x20, OS9_STY_PC_256C, 0, 0, 40, 32, 200, 0, 0,
        /* Custom Pal256[200] = RGB(0x20, 0xD0, 0x90) */
        0x1B, 0x60, 200, 0x20, 0xD0, 0x90,
        /* Bar (10, 10) .. (309, 309) in color 200 */
        0x1B, 0x40, 0x00, 10, 0x00, 10,
        0x1B, 0x4A, 0x01, 0x35, 0x01, 0x35,
    };
    win_send(w2, dw21, sizeof(dw21));
    CHECK(w2->is_gfx && w2->sty == OS9_STY_PC_256C && w2->gfx.num_blks == 13u, "STy 21 alloc");
    CHECK(os9_gfx_get_pixel(&w2->gfx, 100, 100) == 200u, "STy 21 bar pixel");
    os9_win_select(&wm, 2u);
    os9_win_render_panel_scanline(&wm, NULL, 100u, line);
    CHECK(line[100] == OS9_RGB565(0x20, 0xD0, 0x90), "STy 21 custom Pal256 RGB565 mismatch");
    CHECK(line[0]   == 0u, "STy 21 border pixel should be 0");

    os9_win_t *w3 = os9_win_get(&wm, 3u);
    uint16_t teal = OS9_RGB565(0x18, 0xE0, 0xC8);
    const uint8_t dw22[] = {
        0x1B, 0x20, OS9_STY_PC_RGB565, 0, 0, 40, 32, 15, 0, 0,
        0x1B, 0x61, (uint8_t)(teal >> 8), (uint8_t)(teal & 0xFFu),
        0x1B, 0x40, 0x00, 160, 0x00, 160,
        0x1B, 0x53, 0x00, 60, /* Filled circle R=60 */
    };
    win_send(w3, dw22, sizeof(dw22));
    CHECK(w3->is_gfx && w3->sty == OS9_STY_PC_RGB565 && w3->gfx.num_blks == 25u, "STy 22 alloc");
    os9_win_select(&wm, 3u);
    os9_win_render_panel_scanline(&wm, NULL, 160u, line);
    CHECK(line[160] == teal && line[219] == teal && line[230] == 0u,
          "STy 22 RGB565 filled circle mismatch");

    /* Status bar composite check (renders cleanly without crashing, changes bottom 10 rows). */
    os9_win_status_info_t st = { 85u, false, 19u, 45u, 7900u };
    uint32_t h_no_bar = fnv1a_panel(&wm, &st);
    os9_win_set_status_bar(&wm, true);
    uint32_t h_bar = fnv1a_panel(&wm, &st);
    CHECK(h_no_bar != h_bar, "status bar must visibly update bottom 10px");

    /* Clean up w2, w3 and verify zero leaks. */
    const uint8_t dwend[] = { 0x1B, 0x24 };
    win_send(w2, dwend, sizeof(dwend));
    win_send(w3, dwend, sizeof(dwend));
    CHECK(k.mem.free_blocks == free0, "zero VidRAM leaks after STy 21+22 DWEnd");

    /* Verify GetStt/SetStt (SS.ScTyp, SS.ScSiz, SS.Palet, SS.DfPal, SS.FBRgs, SS.Cursr, SS.MpGPB). */
    os9_proc_t *p = &k.procs[0];
    memset(p, 0, sizeof(*p));
    p->pid = 2u;
    os9_vm_init(&p->vm, OS9_VM_CPU_6309_NAT);
    uint16_t pblk = os9_mem_alloc(&k.mem, OS9_BLK_RAM_IN_USE, true);
    os9_vm_map_slot(&p->vm, 0u, pblk, os9_mem_ptr(&k.mem, pblk), OS9_DAT_PROT_RW);

    CHECK(os9_win_getstt(w0, p, OS9_SS_SCTYP) == OS9_E_OK && p->vm.cpu.a == OS9_STY_PC_53X32,
          "SS.ScTyp on /term");
    CHECK(os9_win_getstt(w0, p, OS9_SS_SCSIZ) == OS9_E_OK &&
          p->vm.cpu.x == 53u && p->vm.cpu.y == 31u, "SS.ScSiz on /term with status bar");
    p->vm.cpu.x = 0x0100u;
    CHECK(os9_win_getstt(w0, p, OS9_SS_PALET) == OS9_E_OK, "SS.Palet GetStat");
    uint8_t pal0 = 0u;
    CHECK(os9_vm_read8(&p->vm, 0x0100u, &pal0) && pal0 == 0x3Fu, "SS.Palet[0] == 0x3F");
    CHECK(os9_win_getstt(w0, p, OS9_SS_FBRGS) == OS9_E_OK &&
          p->vm.cpu.a == 15u && p->vm.cpu.b == 0u, "SS.FBRgs on /term");
    CHECK(os9_win_getstt(w0, p, OS9_SS_CURSR) == OS9_E_OK &&
          p->vm.cpu.x >= 0x20u && p->vm.cpu.y >= 0x20u, "SS.Cursr on /term");

    /* SS.MpGPB map + write + unmap round-trip! */
    const uint8_t defgp[] = { 0x1B, 0x29, 20, 1, 0x01, 0x00 }; /* grp=20 buf=1 len=256 */
    win_send(w0, defgp, sizeof(defgp));
    p->vm.cpu.x = (uint16_t)((20u << 8) | 1u);
    p->vm.cpu.y = 1u; /* map */
    CHECK(os9_win_setstt(w0, p, OS9_SS_MPGPB, &k) == OS9_E_OK, "SS.MpGPB map");
    uint16_t mapped_addr = p->vm.cpu.x;
    CHECK(p->vm.cpu.y == 256u && (mapped_addr & 0x1FFFu) == 0u, "SS.MpGPB addr/len");
    CHECK(os9_vm_write8(&p->vm, mapped_addr, 0xA5u), "write into mapped GP buffer");
    os9_gp_buf_t *gpb = os9_gp_find(&wm.gp, 20u, 1u);
    CHECK(gpb != NULL && gpb->data[0] == 0xA5u, "mapped GP buffer write reflected in backing");
    p->vm.cpu.x = (uint16_t)((20u << 8) | 1u);
    p->vm.cpu.y = 0u; /* unmap */
    CHECK(os9_win_setstt(w0, p, OS9_SS_MPGPB, &k) == OS9_E_OK, "SS.MpGPB unmap");
    os9_gp_kill(&wm.gp, &k.mem, 20u, 1u);
    os9_mem_free(&k.mem, pblk);
    CHECK(k.mem.free_blocks == free0, "zero leaks after SS.MpGPB test");
    return 0;
}

/* ---- Part 2: Real NitrOS-9 3.3.0 wcreate + Concurrent Multi-Window Shells */

typedef struct {
    uint8_t *data;
    uint32_t sectors;
} mem_img_t;

static bool mem_read(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_img_t *m = (mem_img_t *)ctx;
    if (lsn >= m->sectors) return false;
    memcpy(buf, &m->data[(size_t)lsn * OS9_SECTOR_SIZE], OS9_SECTOR_SIZE);
    return true;
}

static bool mem_write(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_img_t *m = (mem_img_t *)ctx;
    if (lsn >= m->sectors) return false;
    memcpy(&m->data[(size_t)lsn * OS9_SECTOR_SIZE], buf, OS9_SECTOR_SIZE);
    return true;
}

static uint8_t *load_file_bytes(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long sz = ftell(fp);
    if (sz <= 0) { fclose(fp); return NULL; }
    rewind(fp);
    uint8_t *buf = malloc((size_t)sz);
    if (buf == NULL) { fclose(fp); return NULL; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf); fclose(fp); return NULL;
    }
    fclose(fp);
    *out_len = (size_t)sz;
    return buf;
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

static void feed_cmd(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev, const char *cmd) {
    for (size_t i = 0; cmd[i] != '\0'; i++) {
        os9_io_scf_feed(io, k, dev, (uint8_t)cmd[i]);
    }
    pump_until_idle(k, io, dev, 6000u);
}

typedef struct {
    uint8_t        *ram, *img;
    os9_kernel_t   *k;
    os9_io_t       *io;
    os9_win_mgr_t  *wm;
    os9_rbf_vol_t  *vol;
    mem_img_t       mimg;
    os9_block_dev_t bdev;
    char            shell[OS9_MOD_NAME_MAX + 1u];
} booted_t;

/* NitrOS-9's own shell on /term, from a released disk; 77 if it is not here. */
static int boot_nitros9(booted_t *b, const char *disk_name, os9_vm_cpu_mode_t cpu_mode) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", PICO_OS9_ROMS_DIR, disk_name);
    size_t img_len = 0u;
    b->img = load_file_bytes(path, &img_len);
    if (b->img == NULL) {
        return 77; /* disk absent -> skip */
    }

    uint8_t       *ram = b->ram = calloc(256u, OS9_BLOCK_SIZE);
    os9_kernel_t  *k   = b->k   = calloc(1, sizeof(*k));
    os9_io_t      *io  = b->io  = calloc(1, sizeof(*io));
    os9_win_mgr_t *wm  = b->wm  = calloc(1, sizeof(*wm));
    os9_rbf_vol_t *vol = b->vol = calloc(1, sizeof(*vol));
    CHECK(ram && k && io && wm && vol, "alloc host buffers");

    os9_kernel_init(k, ram, 256u, cpu_mode);
    os9_mem_mark_not_ram(&k->mem, 255u);
    os9_io_init(io);
    os9_io_attach_kernel(io, k);

    os9_win_mgr_init(wm, &k->mem, k, OS9_STY_PC_53X32);
    lock_check_start(wm);
    CHECK(os9_io_register_win_mgr(io, wm), "register window manager");

    b->mimg = (mem_img_t){ b->img, (uint32_t)(img_len / OS9_SECTOR_SIZE) };
    b->bdev = (os9_block_dev_t){
        .ctx = &b->mimg, .total_sectors = b->mimg.sectors, .read_only = false,
        .read_sector = mem_read, .write_sector = mem_write, .flush = NULL,
    };
    CHECK(os9_rbf_mount(vol, &io->rbf_cache, 0u, 0u, &b->bdev) == OS9_E_OK, "mount /h0");
    os9_io_register_rbf(io, "h0", vol, true);

    CHECK(os9_io_install_dev_descriptors(io, k), "the descriptors, for xmode");

    int shell_mod = OS9_MOD_INVALID;
    CHECK(os9_io_load_module_file(io, k, "/h0/cmds/shell", &shell_mod) == OS9_E_OK,
          "load /h0/cmds/shell");
    const os9_mod_entry_t *me = &k->moddir.entries[shell_mod];
    char *mod_name = b->shell;
    memcpy(mod_name, me->name, me->name_len);
    mod_name[me->name_len] = '\0';

    /* 1. Boot primary shell on /term. */
    uint8_t err = OS9_E_OK;
    uint8_t pid0 = os9_kernel_spawn(k, mod_name, 0u, 0u, "\r", 1u, &err);
    CHECK(pid0 != 0u, "spawn /term shell");
    CHECK(os9_io_init_proc(io, k, pid0, "/term", "/h0", "/h0/cmds") == OS9_E_OK, "init /term");
    pump_until_idle(k, io, &wm->wins[0].scf, 6000u);
    CHECK(text_contains(&wm->wins[0].text, "Shell+ v2.2a"), "/term shell banner missing");
    return 0;
}

static int shut_down(booted_t *b) {
    os9_rbf_unmount(b->vol);
    free(b->vol);
    CHECK(lock_check_end() == 0u, "the lock was not held as it has to be");
    free(b->wm);
    free(b->io);
    free(b->k);
    free(b->ram);
    free(b->img);
    return 0;
}

/* BASIC09 draws the CoCo 2's graphics with GFX, which is on the 80-track disk: the codes,
 * SS.DStat for a pixel's colour, and the screen's address. */
static int test_basic09_gfx(void) {
    static booted_t b;
    int             rc = boot_nitros9(&b, "nos96809l2v030300coco3_80d.dsk", OS9_VM_CPU_6809);
    if (rc != 0) return rc;
    os9_win_t *w = &b.wm->wins[6];
    feed_cmd(b.io, b.k, &b.wm->wins[0].scf, "xmode /w6 par=1 pag=10\rshell i=/w6&\r");
    pump_until_idle(b.k, b.io, &w->scf, 6000u);
    CHECK(w->is_vdg, "/w6 is not a VDG screen");
    feed_cmd(b.io, b.k, &w->scf, "load gfx\rbasic09 #8k\r");
    feed_cmd(b.io, b.k, &w->scf,
             "e draw\r"
             " DIM c,at:INTEGER\r"
             " RUN GFX(\"MODE\",1,2)\r"
             " RUN GFX(\"CLEAR\",3)\r"
             " RUN GFX(\"LINE\",0,0,255,191)\r"
             " RUN GFX(\"MOVE\",128,96)\r"
             " RUN GFX(\"CIRCLE\",40)\r"
             " RUN GFX(\"POINT\",200,20)\r"
             " RUN GFX(\"GCOLR\",200,20,c)\r"
             " PRINT c\r"
             " RUN GFX(\"GLOC\",at)\r"
             " POKE at,27\r"
             " END\r"
             "q\r");
    feed_cmd(b.io, b.k, &w->scf, "run draw\r");
    const uint8_t *g = w->vdg.gfx.pix;
    CHECK(g != NULL && w->vdg_view.pix == g, "GFX shows no graphics");
    CHECK(g[0] == 27u, "nothing at the address GFX gave: $%02X", g[0]);
    CHECK((g[31] & 3u) == 2u && (g[191u * 32u] & 0xC0u) == 0x80u, "GFX's line is not there");
    CHECK(g[171u * 32u + 25u] == 0xBFu, "nor its point: $%02X", g[171u * 32u + 25u]);
    CHECK((g[55u * 32u + 16u] & 0xC0u) == 0x80u && (g[135u * 32u + 16u] & 0xC0u) == 0x80u,
          "nor its circle");
    bool two = false; /* the 2 that was printed */
    for (unsigned i = 0; i < OS9_VDG_BYTES - 1u; i++) {
        two |= memcmp(w->vdg.scr + i, "\x72\x60", 2u) == 0 && i % OS9_VDG_COLS == 0u;
    }
    CHECK(two, "GCOLR did not say 2");
    feed_cmd(b.io, b.k, &w->scf, "e done\r RUN GFX(\"QUIT\")\r END\rq\rrun done\r");
    CHECK(w->vdg.gfx.pix == NULL && w->vdg_view.pix == NULL, "QUIT leaves it");
    return shut_down(&b);
}

static int test_nitros9_multiwindow(const char *disk_name, os9_vm_cpu_mode_t cpu_mode) {
    static booted_t b;
    int             rc = boot_nitros9(&b, disk_name, cpu_mode);
    if (rc != 0) return rc;
    os9_kernel_t  *k   = b.k;
    os9_io_t      *io  = b.io;
    os9_win_mgr_t *wm  = b.wm;
    const char    *mod_name = b.shell;
    uint8_t        err = OS9_E_OK;

    /* 2. Spawn concurrent shells on /w4 and /w5! */
    uint8_t pid4 = os9_kernel_spawn(k, mod_name, 0u, 0u, "\r", 1u, &err);
    uint8_t pid5 = os9_kernel_spawn(k, mod_name, 0u, 0u, "\r", 1u, &err);
    CHECK(pid4 != 0u && pid5 != 0u, "spawn /w4 and /w5 shells");
    CHECK(os9_io_init_proc(io, k, pid4, "/w4", "/h0", "/h0/cmds") == OS9_E_OK, "init /w4");
    CHECK(os9_io_init_proc(io, k, pid5, "/w5", "/h0", "/h0/cmds") == OS9_E_OK, "init /w5");
    pump_until_idle(k, io, &wm->wins[4].scf, 6000u);
    pump_until_idle(k, io, &wm->wins[5].scf, 6000u);
    CHECK(text_contains(&wm->wins[4].text, "Shell+ v2.2a"), "/w4 shell banner missing");
    CHECK(text_contains(&wm->wins[5].text, "Shell+ v2.2a"), "/w5 shell banner missing");
    CHECK(wm->wins[4].has_unread && wm->wins[5].has_unread, "bg shells should set has_unread");

    /* Feed independent commands into all 3 concurrent shells! */
    feed_cmd(io, k, &wm->wins[0].scf, "echo ALPHA_TERM\r");
    feed_cmd(io, k, &wm->wins[4].scf, "echo BETA_WIN4\r");
    feed_cmd(io, k, &wm->wins[5].scf, "echo GAMMA_WIN5\r");

    CHECK(text_contains(&wm->wins[0].text, "ALPHA_TERM"), "/term missing ALPHA_TERM");
    CHECK(!text_contains(&wm->wins[0].text, "BETA_WIN4"), "/term leaked /w4 output");
    CHECK(text_contains(&wm->wins[4].text, "BETA_WIN4"),  "/w4 missing BETA_WIN4");
    CHECK(text_contains(&wm->wins[5].text, "GAMMA_WIN5"), "/w5 missing GAMMA_WIN5");

    /* Verify launching a background shell via real OS-9 Shell+ syntax `shell i=/w6&`! */
    feed_cmd(io, k, &wm->wins[0].scf, "shell i=/w6&\r");
    pump_until_idle(k, io, &wm->wins[6].scf, 6000u);
    CHECK(text_contains(&wm->wins[6].text, "Shell+ v2.2a"), "`shell i=/w6&` did not boot on /w6");
    feed_cmd(io, k, &wm->wins[6].scf, "echo DELTA_BG\r");
    CHECK(text_contains(&wm->wins[6].text, "DELTA_BG"), "/w6 background shell failed echo");
    (void)os9_win_select(wm, 6u);
    feed_cmd(io, k, &wm->wins[6].scf, "ex\r");
    /* Its window goes with its last path, as CoWin's Term does a DWEnd, and the next is
     * displayed: /w7 is not there, so /term. */
    CHECK(!wm->wins[6].defined && wm->wins[6].open_refs == 0u, "/w6 is left behind");
    CHECK(wm->active_win == 0u && wm->wins[0].defined, "/term is not displayed (%u)",
          wm->active_win);

    /* Its shell on a VDG screen, by xmode; and a window again, by xmode. */
    feed_cmd(io, k, &wm->wins[0].scf, "xmode /w6 par=1 pag=10\rshell i=/w6&\r");
    pump_until_idle(k, io, &wm->wins[6].scf, 6000u);
    feed_cmd(io, k, &wm->wins[6].scf, "echo on the vdg\r");
    CHECK(wm->wins[6].is_vdg, "xmode /w6 par=1 did not make it a VDG screen");
    bool echoed = false;
    for (unsigned r = 0; wm->wins[6].is_vdg && r < OS9_VDG_ROWS; r++) {
        echoed |= memcmp(wm->wins[6].vdg.scr + r * OS9_VDG_COLS,
                         "\x0f\x0e\x60\x14\x08\x05\x60\x16\x04\x07\x60", 11u) == 0;
    }
    CHECK(echoed, "nothing from echo on the VDG screen");
    feed_cmd(io, k, &wm->wins[6].scf, "ex\r");
    CHECK(!wm->wins[6].is_vdg && !wm->wins[6].defined, "the VDG screen is left behind");
    feed_cmd(io, k, &wm->wins[0].scf, "xmode /w6 par=80 pag=18\recho back >/w6\r");
    CHECK(!wm->wins[6].is_vdg, "xmode /w6 par=80 did not make it a window");

    /* 3. Execute REAL NitrOS-9 `wcreate` binary from /term to create:
     *    - /w1 as CoCo 3 STy 8 (320x192 16-color)
     *    - /w2 as PicoCalc native STy 21 (320x320 256-color)
     *    - /w3 as PicoCalc native STy 22 (320x320 RGB565) */
    feed_cmd(io, k, &wm->wins[0].scf, "wcreate /w1 -s=8 0 0 40 24 4 2 1\r");
    CHECK(wm->wins[1].defined && wm->wins[1].is_gfx &&
          wm->wins[1].sty == OS9_STY_GFX_320_16,
          "real wcreate /w1 -s=8 failed (defined=%d sty=%u)",
          wm->wins[1].defined, wm->wins[1].sty);

    /* Draw a red box + green fill on /w1 using REAL NitrOS-9 `display` command! */
    feed_cmd(io, k, &wm->wins[0].scf,
             "display 1b 40 00 64 00 32 1b 48 01 90 00 96 >/w1\r");
    CHECK(os9_gfx_get_pixel(&wm->wins[1].gfx, 50, 50)   == 4u, "display Box corner (50,50)");
    CHECK(os9_gfx_get_pixel(&wm->wins[1].gfx, 200, 150) == 4u, "display Box corner (200,150)");
    CHECK(os9_gfx_get_pixel(&wm->wins[1].gfx, 100, 100) == 2u, "display Box interior untouched");

    /* Native 256-color STy 21 via real wcreate + display! */
    feed_cmd(io, k, &wm->wins[0].scf, "wcreate /w2 -s=21 0 0 40 32 196 0 0\r");
    CHECK(wm->wins[2].defined && wm->wins[2].is_gfx &&
          wm->wins[2].sty == OS9_STY_PC_256C,
          "real wcreate /w2 -s=21 failed");
    feed_cmd(io, k, &wm->wins[0].scf,
             "display 1b 40 00 20 00 20 1b 4a 00 60 00 60 >/w2\r");
    CHECK(os9_gfx_get_pixel(&wm->wins[2].gfx, 40, 40) == 196u, "STy 21 display Bar pixel");

    /* Native RGB565 STy 22 via real wcreate + display! */
    feed_cmd(io, k, &wm->wins[0].scf, "wcreate /w3 -s=22 0 0 40 32 15 0 0\r");
    CHECK(wm->wins[3].defined && wm->wins[3].is_gfx &&
          wm->wins[3].sty == OS9_STY_PC_RGB565,
          "real wcreate /w3 -s=22 failed");
    feed_cmd(io, k, &wm->wins[0].scf,
             "display 1b 61 f8 00 1b 40 00 50 00 50 1b 53 00 1e >/w3\r");
    CHECK(os9_gfx_get_pixel(&wm->wins[3].gfx, 80, 80) == 0xF800u, "STy 22 display FCircle pixel");

    /* F3 visits the windows in use in turn, and Shift+F3 the other way, past the
     * ones not in use (/w6, /w7). */
    CHECK(wm->active_win == 0u, "initial active window is /term");
    CHECK(os9_win_cycle(wm) == 1u, "cycle 0 -> 1");
    CHECK(os9_win_cycle(wm) == 2u, "cycle 1 -> 2");
    CHECK(os9_win_cycle(wm) == 3u, "cycle 2 -> 3");
    CHECK(os9_win_cycle(wm) == 4u, "cycle 3 -> 4");
    CHECK(os9_win_cycle(wm) == 5u, "cycle 4 -> 5");
    CHECK(os9_win_cycle(wm) == 0u, "cycle 5 -> 0");
    CHECK(os9_win_cycle_back(wm) == 5u && wm->active_win == 5u, "back 0 -> 5");
    CHECK(os9_win_cycle_back(wm) == 4u, "back 5 -> 4");
    CHECK(os9_win_cycle(wm) == 5u, "cycle 4 -> 5");
    CHECK(os9_win_cycle(wm) == 0u, "cycle 5 -> 0 again");

    /* Verify dynamic /w allocates next free window (/w6, since /w1../w5 are active). */
    CHECK(os9_win_alloc_dynamic(wm) == 6u, "dynamic /w should pick /w6");

    /* Screen type 0 is the screen of the window the process has selected, here
     * its standard input, and not the one displayed. */
    feed_cmd(io, k, &wm->wins[0].scf, "wcreate /w6 -s=2 0 0 80 12 2 0 0\r");
    feed_cmd(io, k, &wm->wins[0].scf, "shell i=/w6&\r");
    pump_until_idle(k, io, &wm->wins[6].scf, 6000u);
    feed_cmd(io, k, &wm->wins[6].scf, "wcreate /w7 -s=0 0 12 80 12 0 2\r");
    CHECK(wm->active_win == 0u && wm->wins[7].defined && wm->wins[7].scr == wm->wins[6].scr &&
          wm->wins[7].sty == OS9_STY_TXT_80, "wcreate /w7 -s=0 is not on /w6's screen");
    feed_cmd(io, k, &wm->wins[6].scf, "echo LOWER_HALF >/w7\r");
    CHECK(memcmp(wm->wins[6].scr->text.ch[12], "LOWER_HALF", 10u) == 0, "/w7 starts on row 12");
    feed_cmd(io, k, &wm->wins[6].scf, "ex\r");

    /* Cleanly exit all 3 shells. */
    feed_cmd(io, k, &wm->wins[4].scf, "ex\r");
    feed_cmd(io, k, &wm->wins[5].scf, "ex\r");
    /* What wcreate made stays, as it attached the window; what a shell had does not. */
    CHECK(wm->wins[1].defined && wm->wins[6].defined && wm->wins[7].defined,
          "a window made by wcreate went when it ended");
    CHECK(!wm->wins[4].defined && !wm->wins[5].defined, "the shells' windows are left behind");
    feed_cmd(io, k, &wm->wins[0].scf, "deiniz w1\r");
    CHECK(!wm->wins[1].defined, "deiniz took away what wcreate attached, but not the window");

    /* A window's font is changed as NitrOS-9 changes a window's type: take it down
     * and make it again, in the PicoCalc's own text types. */
    feed_cmd(io, k, &wm->wins[0].scf, "wcreate /w1 -s=19 0 0 80 32 2 0 0\r");
    CHECK(wm->wins[1].defined && wm->wins[1].sty == OS9_STY_PC_80X32 &&
          wm->wins[1].text.cols == 80u, "wcreate /w1 -s=19 is not 80 columns");
    feed_cmd(io, k, &wm->wins[0].scf, "deiniz w1\r");
    CHECK(!wm->wins[1].defined, "deiniz left the 80-column /w1");
    feed_cmd(io, k, &wm->wins[0].scf, "wcreate /w1 -s=16 0 0 40 32 2 0 0\r");
    CHECK(wm->wins[1].defined && wm->wins[1].sty == OS9_STY_PC_40X32 &&
          wm->wins[1].text.cols == 40u, "wcreate /w1 -s=16 is not 40 columns");
    feed_cmd(io, k, &wm->wins[0].scf, "echo FORTY >/w1\r");
    CHECK(memcmp(wm->wins[1].scr->text.ch[0], "FORTY", 5u) == 0, "/w1 does not take text");
    feed_cmd(io, k, &wm->wins[0].scf, "deiniz w1\r");
    feed_cmd(io, k, &wm->wins[0].scf, "ex\r");

    return shut_down(&b);
}

static int test_ascrn_montr_joy_unit(void) {
    uint8_t *ram = calloc(64u, OS9_BLOCK_SIZE);
    os9_mem_t mem;
    os9_mem_init(&mem, ram, 64u);
    uint16_t init_free = mem.free_blocks;

    os9_win_mgr_t *wm = calloc(1, sizeof(*wm));
    CHECK(ram != NULL && wm != NULL, "alloc ascrn test buffers");
    os9_win_mgr_init(wm, &mem, NULL, OS9_STY_PC_64X32);
    lock_check_start(wm);

    os9_win_t *w0 = os9_win_get(wm, 0u);
    os9_win_t *w1 = os9_win_get(wm, 1u);
    os9_proc_t *p1 = calloc(1, sizeof(*p1));
    os9_proc_t *p2 = calloc(1, sizeof(*p2));
    CHECK(p1 != NULL && p2 != NULL, "alloc procs");
    p1->pid = 2u;
    p2->pid = 3u;
    os9_vm_init(&p1->vm, OS9_VM_CPU_6309_NAT);
    os9_vm_init(&p2->vm, OS9_VM_CPU_6809);

    /* 1. SS.Montr GetStat / SetStat uses X (0=CMP, 1=RGB, 2=Mono; >2 -> E$IllArg). */
    p1->vm.cpu.x = 0x9999u;
    CHECK(os9_win_getstt(w0, p1, OS9_SS_MONTR) == OS9_E_OK, "SS.Montr GetStat default");
    CHECK(p1->vm.cpu.x == 1u, "SS.Montr default is 1 (RGB)");
    p1->vm.cpu.x = 0u;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_MONTR, NULL) == OS9_E_OK, "SS.Montr SetStat CMP");
    p1->vm.cpu.x = 0xFFFFu;
    CHECK(os9_win_getstt(w0, p1, OS9_SS_MONTR) == OS9_E_OK && p1->vm.cpu.x == 0u,
          "SS.Montr reads back 0 (CMP)");
    p1->vm.cpu.x = 3u;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_MONTR, NULL) == OS9_E_ILLARG,
          "SS.Montr rejects >2");
    p1->vm.cpu.x = 1u;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_MONTR, NULL) == OS9_E_OK, "SS.Montr back to RGB");

    /* 2. SS.AScrn capability queries (GetStat and SetStat X=$FFFF -> X=2). */
    p1->vm.cpu.x = 0u;
    CHECK(os9_win_getstt(w0, p1, OS9_SS_ASCRN) == OS9_E_OK && p1->vm.cpu.x == 2u,
          "SS.AScrn GetStat capability == 2");
    p1->vm.cpu.x = 0xFFFFu;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_ASCRN, NULL) == OS9_E_OK && p1->vm.cpu.x == 2u,
          "SS.AScrn SetStat $FFFF capability == 2");
    CHECK(w0->ascrn_owner == 0u, "capability query does not claim ownership");

    /* 3. Allocate Type 2 (160x192, 16 colors, 2 blocks = 16 KB, Rescue on Fractalus mode). */
    p1->vm.cpu.x = OS9_ASCRN_160_16;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_ASCRN, NULL) == OS9_E_OK, "SS.AScrn type 2");
    uint16_t addr1 = p1->vm.cpu.x;
    uint16_t hnd1  = p1->vm.cpu.y;
    CHECK(hnd1 == 1u, "first screen handle is 1");
    CHECK((addr1 & 0x1FFFu) == 0u, "mapped logical address is 8 KB aligned");
    CHECK(mem.free_blocks == (uint16_t)(init_free - 2u), "type 2 consumes 2 blocks");

    /* Other PID gets E$DevBsy while p1 owns screens on w0. */
    p2->vm.cpu.x = OS9_ASCRN_160_16;
    CHECK(os9_win_setstt(w0, p2, OS9_SS_ASCRN, NULL) == OS9_E_DEVBSY,
          "other PID rejected with E$DevBsy");

    /* Invalid screen type rejected with E$IllArg. */
    p1->vm.cpu.x = 5u;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_ASCRN, NULL) == OS9_E_ILLARG,
          "SS.AScrn rejects type > 4");

    /* Set Palette reg 3 = bright red ($24), reg 5 = bright green ($12), poke guest pixels. */
    uint8_t pal_seq[] = { 0x1Bu, 0x31u, 3u, 0x24u, 0x1Bu, 0x31u, 5u, 0x12u };
    win_send(w0, pal_seq, sizeof(pal_seq));
    CHECK(os9_vm_write8(&p1->vm, addr1, 0x35u), "guest write to mapped SS.AScrn[0]");

    /* Display screen 1 via SS.DScrn. */
    p1->vm.cpu.y = hnd1;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_DSCRN, NULL) == OS9_E_OK, "SS.DScrn(1)");

    /* Verify rendered scanline at y_offset = 64 (status bar off): 2x horizontal doubling! */
    uint16_t line[OS9_PANEL_W];
    os9_win_render_panel_scanline(wm, NULL, 63u, line);
    CHECK(line[0] == 0x0000u, "top letterbox above 192-line ascrn is black");
    os9_win_render_panel_scanline(wm, NULL, 64u, line);
    uint16_t c_red   = os9_coco3_to_rgb565(0x24u);
    uint16_t c_green = os9_coco3_to_rgb565(0x12u);
    CHECK(line[0] == c_red && line[1] == c_red, "160x192 pixel 0 doubled to x=0,1");
    CHECK(line[2] == c_green && line[3] == c_green, "160x192 pixel 1 doubled to x=2,3");

    /* Verify os9_win_consume_dirty keeps 192-line viewport bands live for Core 1 DMA. */
    bool is_text = true, full = false, st_dirty = false;
    uint32_t bands = os9_win_consume_dirty(wm, &is_text, &full, &st_dirty);
    CHECK(!is_text && bands == 0x0000FFF0u, "ascrn dirty mask covers bands 4..15 (y=64..255)");

    /* Refuses to free currently displayed screen (co3hires.asm L275). */
    p1->vm.cpu.y = hnd1;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_FSCRN, NULL) == OS9_E_ILLARG,
          "SS.FScrn rejects displayed screen");

    /* SS.ScInf SetStat unmap + remap screen 1. */
    p1->vm.cpu.y = (uint16_t)((hnd1 << 8) | 0xFFu);
    CHECK(os9_win_setstt(w0, p1, OS9_SS_SCINF, NULL) == OS9_E_OK, "SS.ScInf unmap");
    CHECK(!os9_vm_write8(&p1->vm, addr1, 0x00u), "unmapped address faults cleanly");
    p1->vm.cpu.y = (uint16_t)(0xFF00u | hnd1);
    CHECK(os9_win_setstt(w0, p1, OS9_SS_SCINF, NULL) == OS9_E_OK, "SS.ScInf remap");
    CHECK(p1->vm.cpu.x == addr1, "remapped to same slot");

    /* A program may map the screen's blocks again with F$MapBlk, which holds
     * them (held_slots). SS.FScrn takes out both mappings, lets go of the hold,
     * and only then frees the screen. */
    uint16_t sblk  = w0->ascrns[hnd1 - 1u].first_blk;
    unsigned other = ((addr1 >> 13) >= 2u) ? 0u : 4u;
    for (unsigned j = 0; j < 2u; j++) {
        unsigned slot = other + j;
        CHECK(os9_mem_hold(&mem, (uint16_t)(sblk + j)), "hold the screen's block");
        os9_vm_map_slot(&p1->vm, slot, (uint16_t)(sblk + j),
                        os9_mem_ptr(&mem, (uint16_t)(sblk + j)), OS9_DAT_PROT_RW);
        p1->held_slots |= (uint8_t)(1u << slot);
    }

    /* Restore normal window (SS.DScrn Y=0) and free screen 1 (SS.FScrn). */
    p1->vm.cpu.y = 0u;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_DSCRN, NULL) == OS9_E_OK, "SS.DScrn(0)");
    p1->vm.cpu.y = hnd1;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_FSCRN, NULL) == OS9_E_OK, "SS.FScrn(1)");
    CHECK(mem.free_blocks == init_free, "all blocks released after SS.FScrn");
    CHECK(p1->held_slots == 0u, "SS.FScrn let go of the blocks F$MapBlk held");
    CHECK(!os9_vm_write8(&p1->vm, addr1, 0u) &&
          !os9_vm_write8(&p1->vm, (uint16_t)(other << 13), 0u),
          "SS.FScrn left a freed screen mapped");
    CHECK(w0->ascrn_owner == 0u, "ownership cleared after last screen freed");

    /* 4. SS.PScrn polymorph 4-block type 4 -> 2-block type 2, and proc-exit cleanup. */
    p1->vm.cpu.x = OS9_ASCRN_320_16;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_ASCRN, NULL) == OS9_E_OK, "SS.AScrn type 4");
    uint16_t hnd4 = p1->vm.cpu.y;
    CHECK(mem.free_blocks == (uint16_t)(init_free - 4u), "type 4 consumes 4 blocks");
    p1->vm.cpu.x = OS9_ASCRN_160_16;
    p1->vm.cpu.y = hnd4;
    CHECK(os9_win_setstt(w0, p1, OS9_SS_PSCRN, NULL) == OS9_E_OK, "SS.PScrn 4->2");
    CHECK(w0->ascrn_active == hnd4 && w0->ascrns[hnd4 - 1u].type == OS9_ASCRN_160_16,
          "SS.PScrn updated type and selected screen");

    /* M2 check: Composite mode (monitor_type=0) translates via GrfDrv RGB->composite LUT
     * (e.g. RGB white 0x3F -> composite 0x30 -> 0xFFFF; RGB 0x00 -> 0x0000). */
    CHECK(os9_coco3_pal_to_rgb565(0x3Fu, 0u) == 0xFFFFu,
          "M2 composite RGB 0x3F (white) translates to 0x30 (0xFFFF)");
    CHECK(os9_coco3_pal_to_rgb565(0x00u, 0u) == 0x0000u,
          "M2 composite RGB 0x00 (black) stays 0x0000");

    /* L4 check: F$Chain deselects active SS.AScrn while keeping ownership until exit. */
    os9_win_on_proc_chain(wm, p1->pid);
    CHECK(w0->ascrn_active == 0u && w0->ascrn_owner == p1->pid,
          "L4 F$Chain deselects active SS.AScrn without releasing ownership");

    os9_win_on_proc_exit(wm, p1->pid);
    CHECK(w0->ascrn_active == 0u && w0->ascrn_owner == 0u, "proc exit restores window");
    CHECK(mem.free_blocks == init_free, "proc exit releases leaked SS.AScrn blocks");

    /* 5. SS.Joy ($13), the keyboard joystick off (design.md §7 M10): a window not
     * displayed has what vtio.asm GSJoy gives it, 0/0/0, and the one displayed
     * reads two empty ports, at rest, whatever SS.KySns keys are held: Ctrl as a
     * fire button made Thexder throw away its Ctrl+Q. test_os9_joy has the stick. */
    p1->vm.cpu.x = 1u; /* left joystick */
    CHECK(os9_win_getstt(w1, p1, OS9_SS_JOY) == OS9_E_OK, "SS.Joy inactive window");
    CHECK(p1->vm.cpu.a == 0u && p1->vm.cpu.x == 0u && p1->vm.cpu.y == 0u,
          "inactive window SS.Joy returns 0/0/0");
    static const uint8_t k_held[] = {
        0u, OS9_KYSNS_CTRL, OS9_KYSNS_SHIFT,
        OS9_KYSNS_LEFT | OS9_KYSNS_UP | OS9_KYSNS_CTRL | OS9_KYSNS_SHIFT,
        OS9_KYSNS_RIGHT | OS9_KYSNS_DOWN,
    };
    for (unsigned i = 0; i < sizeof(k_held); i++) {
        os9_scf_set_kysns(&w0->scf, k_held[i]);
        p1->vm.cpu.x = (uint16_t)(i & 1u);
        CHECK(os9_win_getstt(w0, p1, OS9_SS_JOY) == OS9_E_OK, "SS.Joy %u", i);
        CHECK(p1->vm.cpu.a == 0u && p1->vm.cpu.x == OS9_JOY_CENTRE &&
              p1->vm.cpu.y == 63u - OS9_JOY_CENTRE,
              "SS.Joy with keys $%02X gave A=%u X=%u Y=%u", k_held[i],
              p1->vm.cpu.a, p1->vm.cpu.x, p1->vm.cpu.y);
    }
    os9_scf_set_kysns(&w0->scf, 0u);

    /* 6. Multi-Vue WindInt: SS.WnSet(WT.FSWin), SS.UMBar, SS.SBar, SS.MnSel. */
    {
        /* Define STy=6 (320x192x4) graphics window on w0. */
        const uint8_t dw6[] = { 0x1Bu, 0x20u, 6u, 0u, 0u, 40u, 24u, 0u, 2u, 2u };
        for (size_t i = 0; i < sizeof(dw6); i++) {
            CHECK(os9_win_put_byte(w0, p1, dw6[i]) == OS9_E_OK, "DWSet STy=6");
        }
        /* Build 1-menu Multi-Vue WN.* (34 B at $0500) + MN.* (23 B at $0540) in p1 RAM. */
        uint16_t wn_blk = os9_mem_alloc(&mem, OS9_BLK_RAM_IN_USE, false);
        CHECK(wn_blk != OS9_DAT_FREE, "alloc p1 RAM for WN");
        os9_vm_map_slot(&p1->vm, 0u, wn_blk, os9_mem_ptr(&mem, wn_blk), OS9_DAT_PROT_RW);
        uint8_t wn[OS9_MV_WN_SIZ];
        memset(wn, 0, sizeof(wn));
        memcpy(wn, "Desktop", 7u);
        wn[20] = 1u; /* WN.NMNS */
        wn[21] = 10u;
        wn[22] = 6u;
        wn[23] = 0xC0u; wn[24] = 0xC0u; /* WN.SYNC */
        wn[32] = 0x05u; wn[33] = 0x40u; /* WN.BAR = $0540 */
        uint8_t mn[OS9_MV_MN_SIZ];
        memset(mn, 0, sizeof(mn));
        memcpy(mn, "Files", 5u);
        mn[15] = 21u; /* MN.ID */
        mn[16] = 12u; /* MN.XSIZ */
        mn[17] = 3u;  /* MN.NITS */
        mn[18] = 1u;  /* MN.ENBL */
        CHECK(os9_vm_copy_to_guest(&p1->vm, 0x0500u, wn, sizeof(wn)), "write WN");
        CHECK(os9_vm_copy_to_guest(&p1->vm, 0x0540u, mn, sizeof(mn)), "write MN");

        p1->vm.cpu.x = 0x0500u;
        p1->vm.cpu.y = OS9_WT_FSWIN;
        CHECK(os9_win_setstt(w0, p1, OS9_SS_WNSET, NULL) == OS9_E_OK, "SS.WnSet FSWin");
        CHECK(w0->mv_wtype == OS9_WT_FSWIN && w0->mv_nmenus == 1u, "mv_wtype/nmenus");
        CHECK(w0->mv_menus[0].id == 21u && w0->mv_menus[0].start_col == 2u, "menu[0] layout");
        CHECK(w0->cw_x == 1u && w0->cw_y == 1u && w0->cw_w == 38u && w0->cw_h == 22u,
              "working area shrunk inside frame");

        /* SS.SBar & SS.UMBar */
        p1->vm.cpu.x = 4u;
        p1->vm.cpu.y = 3u;
        CHECK(os9_win_setstt(w0, p1, OS9_SS_SBAR, NULL) == OS9_E_OK, "SS.SBar");
        CHECK(w0->mv_sbar_h == 4u && w0->mv_sbar_v == 3u, "sbar thumbs saved");
        CHECK(os9_win_setstt(w0, p1, OS9_SS_UMBAR, NULL) == OS9_E_OK, "SS.UMBar");

        /* SS.MnSel: close box (col 0, y=2) -> MId.Cls (2) */
        wm->mouse.x = 4u; /* CoCo 0..639 -> px 2 */
        wm->mouse.y = 2u;
        CHECK(os9_win_getstt(w0, p1, OS9_SS_MNSEL) == OS9_E_OK, "SS.MnSel close");
        CHECK(p1->vm.cpu.a == OS9_MID_CLS && p1->vm.cpu.b == 0u, "close box hit");

        /* SS.MnSel: menu "Files" (col 3 -> px 24 -> mouse.x=48, y=2) -> id=21, item=1 */
        wm->mouse.x = 48u;
        wm->mouse.y = 2u;
        CHECK(os9_win_getstt(w0, p1, OS9_SS_MNSEL) == OS9_E_OK, "SS.MnSel menu");
        CHECK(p1->vm.cpu.a == 21u && p1->vm.cpu.b == 1u, "Files menu hit");

        /* Interactive pull-down menu: add MI.* items at $0580 and attach a kernel. */
        os9_kernel_t *k = calloc(1u, sizeof(*k));
        CHECK(k != NULL, "alloc kernel");
        k->procs[0] = *p1;
        k->procs[0].pid   = 1u;
        k->procs[0].state = OS9_PROC_READY;
        wm->kernel = k;
        w0->mv_owner_pid = 1u; /* p1 is now k->procs[0] */
        mn[17] = 2u; /* 2 items */
        mn[21] = 0x05u; mn[22] = 0x80u; /* MN.ITEMS = $0580 */
        uint8_t mi[2 * OS9_MV_MI_SIZ];
        memset(mi, 0, sizeof(mi));
        memcpy(&mi[0], "Run...", 6u);
        mi[15] = 1u;
        memcpy(&mi[OS9_MV_MI_SIZ], "Copy", 4u);
        mi[OS9_MV_MI_SIZ + 15] = 1u;
        CHECK(os9_vm_copy_to_guest(&k->procs[0].vm, 0x0540u, mn, sizeof(mn)), "write MN+items");
        CHECK(os9_vm_copy_to_guest(&k->procs[0].vm, 0x0580u, mi, sizeof(mi)), "write MI");
        CHECK(os9_win_setstt(w0, &k->procs[0], OS9_SS_UMBAR, k) == OS9_E_OK, "SS.UMBar items");

        /* 1) Open dropdown, press Down + Enter -> A=21, B=2. */
        wm->mouse.x = 48u;
        wm->mouse.y = 2u;
        CHECK(os9_win_getstt(w0, &k->procs[0], OS9_SS_MNSEL) == OS9_E_OK, "SS.MnSel open dd");
        CHECK(wm->mv_dd.active && k->procs[0].state == OS9_PROC_WAIT_IO, "dd blocks proc");
        /* H3: keys on another device are NOT consumed by w0's dropdown. */
        CHECK(!os9_win_mv_dd_key(wm, &wm->wins[1].scf, 0x0Du), "dd ignores other dev");
        CHECK(wm->mv_dd.active, "dd still active after other dev key");
        CHECK(os9_win_mv_dd_key(wm, &w0->scf, 0x0Au), "dd Down");
        CHECK(wm->mv_dd.sel == 1u, "dd sel=1");
        CHECK(os9_win_mv_dd_key(wm, &w0->scf, 0x0Du), "dd Enter");
        CHECK(!wm->mv_dd.active && k->procs[0].state == OS9_PROC_READY, "dd wakes proc");
        CHECK(k->procs[0].vm.cpu.a == 21u && k->procs[0].vm.cpu.b == 2u, "dd chose item 2");

        /* 2) Open dropdown, press Esc -> A=0, B=0. */
        k->procs[0].state = OS9_PROC_READY;
        CHECK(os9_win_getstt(w0, &k->procs[0], OS9_SS_MNSEL) == OS9_E_OK, "SS.MnSel open dd 2");
        CHECK(os9_win_mv_dd_key(wm, &w0->scf, 0x1Bu), "dd Esc");
        CHECK(!wm->mv_dd.active && k->procs[0].state == OS9_PROC_READY, "dd Esc wakes proc");
        CHECK(k->procs[0].vm.cpu.a == 0u && k->procs[0].vm.cpu.b == 0u, "dd Esc cancels");

        /* 2b) H4: Signal cancel during SS.MnSel wakes proc with signal error. */
        k->procs[0].state = OS9_PROC_READY;
        CHECK(os9_win_getstt(w0, &k->procs[0], OS9_SS_MNSEL) == OS9_E_OK, "SS.MnSel open dd sig");
        CHECK(os9_win_mv_dd_cancel_pid(wm, 1u, OS9_S_INTRPT), "dd cancel on sig");
        CHECK(!wm->mv_dd.active && k->procs[0].state == OS9_PROC_READY, "dd sig wakes proc");
        CHECK((k->procs[0].vm.cpu.cc & 0x01u) != 0u && k->procs[0].vm.cpu.b == OS9_S_INTRPT,
              "dd sig returns error code");

        /* 2c) H3: Switching windows cancels open dropdown. */
        k->procs[0].state = OS9_PROC_READY;
        CHECK(os9_win_getstt(w0, &k->procs[0], OS9_SS_MNSEL) == OS9_E_OK, "SS.MnSel open dd sw");
        CHECK(os9_win_select(wm, 1u), "switch to /w1");
        CHECK(!wm->mv_dd.active && k->procs[0].state == OS9_PROC_READY, "switch cancels dd");
        CHECK(os9_win_select(wm, 0u), "switch back to /term");

        /* 3) Open dropdown, hover over item 0 and click Button A -> A=21, B=1. */
        k->procs[0].state = OS9_PROC_READY;
        wm->mouse.x = 48u;
        wm->mouse.y = 2u;
        CHECK(os9_win_getstt(w0, &k->procs[0], OS9_SS_MNSEL) == OS9_E_OK, "SS.MnSel open dd 3");
        os9_win_mouse_move(wm, 0, (int16_t)(wm->mv_dd.box_y + wm->mv_dd.ch + 2 - (int16_t)wm->mouse.y));
        os9_win_mouse_button(wm, 0u, true);
        os9_win_mouse_button(wm, 0u, false);
        CHECK(!wm->mv_dd.active && k->procs[0].state == OS9_PROC_READY, "dd click wakes proc");
        CHECK(k->procs[0].vm.cpu.a == 21u && k->procs[0].vm.cpu.b == 1u, "dd click chose item 1");

        wm->kernel = NULL;
        free(k);

        /* Dialog overlay: OWSet(1, 5, 5, 14, 6, 2, 3) + SS.WnSet(WT.DBox) shrinks CWArea.
         * OWSet is relative to the parent's working area (1,1), so it lands at (6,6). */
        const uint8_t font6x8[] = { 0x1Bu, 0x3Au, 0xC8u, 0x02u };
        for (size_t i = 0; i < sizeof(font6x8); i++) {
            CHECK(os9_win_put_byte(w0, p1, font6x8[i]) == OS9_E_OK, "Font C8:02");
        }
        const uint8_t ow_dlg[] = { 0x1Bu, 0x22u, 1u, 5u, 5u, 14u, 6u, 2u, 3u };
        for (size_t i = 0; i < sizeof(ow_dlg); i++) {
            CHECK(os9_win_put_byte(w0, p1, ow_dlg[i]) == OS9_E_OK, "OWSet dialog");
        }
        p1->vm.cpu.y = OS9_WT_DBOX;
        CHECK(os9_win_setstt(w0, p1, OS9_SS_WNSET, NULL) == OS9_E_OK, "SS.WnSet DBox");
        CHECK(w0->cw_x == 7u && w0->cw_y == 7u && w0->cw_w == 12u && w0->cw_h == 4u,
              "DBox shrinks working area inside border");
        const char *msg = " Are you sure?";
        for (size_t i = 0; msg[i] != '\0'; i++) {
            CHECK(os9_win_put_byte(w0, p1, (uint8_t)msg[i]) == OS9_E_OK, "dialog text");
        }
        CHECK(w0->gfx_cy == 0u && w0->gfx_px == 84u, "Fnt.S6x8 fits 14 chars in 96px without wrap");
        /* SS.Mouse on 320-wide STy=6: Pt.WRX is halved (cowin.asm L1D24) and Pt.Stat=1 on border. */
        wm->mouse.x = (uint16_t)((7u * 8u + 28u) * 2u); /* wrx = 28 */
        wm->mouse.y = (uint16_t)(7u * 8u + 20u);        /* wry = 20 */
        p1->vm.cpu.x = 0x0600u;
        CHECK(os9_win_getstt(w0, p1, OS9_SS_MOUSE) == OS9_E_OK, "SS.Mouse inside DBox");
        uint8_t mpkt[32];
        CHECK(os9_vm_copy_from_guest(&p1->vm, 0x0600u, mpkt, sizeof(mpkt)), "read mpkt");
        CHECK(mpkt[22] == 0u, "Pt.Stat == WR.Cntnt");
        CHECK((((uint16_t)mpkt[28] << 8) | mpkt[29]) == 28u, "Pt.WRX == 28 (320-wide)");
        CHECK((((uint16_t)mpkt[30] << 8) | mpkt[31]) == 20u, "Pt.WRY == 20");
        wm->mouse.x = (uint16_t)((6u * 8u + 2u) * 2u);  /* on dialog border */
        wm->mouse.y = (uint16_t)(6u * 8u + 2u);
        p1->vm.cpu.x = 0x0600u;
        CHECK(os9_win_getstt(w0, p1, OS9_SS_MOUSE) == OS9_E_OK, "SS.Mouse on DBox border");
        CHECK(os9_vm_copy_from_guest(&p1->vm, 0x0600u, mpkt, sizeof(mpkt)), "read mpkt 2");
        CHECK(mpkt[22] == 1u, "Pt.Stat == WR.Cntrl on border");
        const uint8_t ow_end[] = { 0x1Bu, 0x23u };
        for (size_t i = 0; i < sizeof(ow_end); i++) {
            CHECK(os9_win_put_byte(w0, p1, ow_end[i]) == OS9_E_OK, "OWEnd dialog");
        }
        CHECK(w0->mv_wtype == OS9_WT_FSWIN && w0->cw_x == 1u && w0->cw_y == 1u &&
              w0->cw_w == 38u && w0->cw_h == 22u, "OWEnd restores FSWin working area");

        /* M4: Font changed inside OWSet is restored on OWEnd. */
        CHECK(w0->font_grp == 0xC8u && w0->font_buf == 0x02u, "font C8:02 before OWSet");
        for (size_t i = 0; i < sizeof(ow_dlg); i++) {
            CHECK(os9_win_put_byte(w0, p1, ow_dlg[i]) == OS9_E_OK, "OWSet font test");
        }
        const uint8_t font8x8[] = { 0x1Bu, 0x3Au, 0xC8u, 0x01u };
        for (size_t i = 0; i < sizeof(font8x8); i++) {
            CHECK(os9_win_put_byte(w0, p1, font8x8[i]) == OS9_E_OK, "Font C8:01 inside OW");
        }
        CHECK(w0->font_buf == 0x01u, "font changed inside OW");
        for (size_t i = 0; i < sizeof(ow_end); i++) {
            CHECK(os9_win_put_byte(w0, p1, ow_end[i]) == OS9_E_OK, "OWEnd font test");
        }
        CHECK(w0->font_grp == 0xC8u && w0->font_buf == 0x02u, "OWEnd restores font");

        /* H2 + H5: GPLoad with 65535x65535 and Len=1 fails cleanly and does not drain. */
        const uint8_t bad_gp[] = { 0x1Bu, 0x2Bu, 0x55u, 0x01u, 6u,
                                   0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x00u, 0x01u };
        uint8_t gerr = OS9_E_OK;
        for (size_t i = 0; i < sizeof(bad_gp); i++) {
            gerr = os9_win_put_byte(w0, p1, bad_gp[i]);
        }
        CHECK(gerr == OS9_E_BUFSIZ, "H2: oversized GPLoad rejected");
        CHECK(w0->esc_state == 0u && w0->gpload_rem == 0u, "H5: no payload drain armed on error");

        /* M3: PSet with nonexistent buffer returns E$BadBuf. */
        const uint8_t bad_pset[] = { 0x1Bu, 0x2Eu, 0x55u, 0x99u };
        uint8_t perr = OS9_E_OK;
        for (size_t i = 0; i < sizeof(bad_pset); i++) {
            perr = os9_win_put_byte(w0, p1, bad_pset[i]);
        }
        CHECK(perr == OS9_E_BADBUF, "M3: PSet unknown buffer rejected");

        /* M7: Failed SS.WnSet (bad WN.SYNC) preserves window state. */
        wn[23] = 0x00u;
        CHECK(os9_vm_copy_to_guest(&p1->vm, 0x0500u, wn, sizeof(wn)), "corrupt WN.SYNC");
        p1->vm.cpu.x = 0x0500u;
        p1->vm.cpu.y = OS9_WT_FSWIN;
        CHECK(os9_win_setstt(w0, p1, OS9_SS_WNSET, NULL) == OS9_E_ILLARG, "M7: bad WN.SYNC");
        CHECK(w0->mv_wtype == OS9_WT_FSWIN && w0->cw_w == 38u && w0->cw_h == 22u,
              "M7: failed SS.WnSet leaves state intact");

        /* 7. gshell start-up: a 40x25 window is 200 lines and keeps all 25 rows. */
        wn[20] = 1u;
        wn[23] = 0xC0u;
        CHECK(os9_vm_copy_to_guest(&p1->vm, 0x0500u, wn, sizeof(wn)), "restore WN.SYNC");
        const uint8_t dw25[] = { 0x1Bu, 0x24u,
                                 0x1Bu, 0x20u, 6u, 0u, 0u, 40u, 25u, 2u, 0u, 0u };
        win_send(w0, dw25, sizeof(dw25));
        CHECK(w0->gfx.height == 200u && w0->win_h == 25u && w0->cw_h == 25u, "40x25 is 320x200");

        /* Frame it with FColor=2 / BColor=0, then swap the live colors as gshell does. */
        p1->vm.cpu.x = 0x0500u;
        p1->vm.cpu.y = OS9_WT_FSWIN;
        CHECK(os9_win_setstt(w0, p1, OS9_SS_WNSET, NULL) == OS9_E_OK, "SS.WnSet 40x25");
        CHECK(w0->cw_w == 38u && w0->cw_h == 23u, "40x25 frame leaves 38x23");
        CHECK(os9_gfx_get_pixel(&w0->gfx, 100, 0) == 3u, "menu bar top edge is slot 3");
        CHECK(os9_gfx_get_pixel(&w0->gfx, 100, 7) == 1u, "menu bar bottom edge is slot 1");
        CHECK(os9_gfx_get_pixel(&w0->gfx, 300, 3) == 2u, "menu bar fill is slot 2");
        CHECK(os9_gfx_get_pixel(&w0->gfx, 100, 192) == 3u &&
              os9_gfx_get_pixel(&w0->gfx, 100, 195) == 2u &&
              os9_gfx_get_pixel(&w0->gfx, 100, 198) == 1u, "scroll bar on the 25th row");
        uint16_t bar[8u * 60u];
        for (uint16_t i = 0u; i < 8u * 60u; i++) {
            bar[i] = os9_gfx_get_pixel(&w0->gfx, (uint16_t)(i % 60u + 8u), (uint16_t)(i / 60u));
        }
        const uint8_t swap[] = { 0x1Bu, 0x32u, 0u, 0x1Bu, 0x33u, 2u };
        win_send(w0, swap, sizeof(swap));
        CHECK(os9_win_setstt(w0, p1, OS9_SS_UMBAR, NULL) == OS9_E_OK, "SS.UMBar recolored");
        bool same = true;
        bool ink  = false;
        for (uint16_t i = 0u; i < 8u * 60u; i++) {
            uint16_t px = os9_gfx_get_pixel(&w0->gfx, (uint16_t)(i % 60u + 8u), (uint16_t)(i / 60u));
            same = same && (px == bar[i]);
            ink  = ink || (px == 0u);
        }
        CHECK(same && ink, "SS.UMBar keeps the colors saved by SS.WnSet");

        /* CWArea is relative to the window and cannot cover its frame. */
        const uint8_t cwa[] = { 0x1Bu, 0x25u, 2u, 3u, 10u, 5u };
        win_send(w0, cwa, sizeof(cwa));
        CHECK(w0->cw_x == 2u && w0->cw_y == 3u && w0->cw_w == 10u && w0->cw_h == 5u, "CWArea");

        /* A GPLoad-ed 8x8 1-bpp font (SYS/stdfonts) replaces the built-in glyphs. */
        const uint8_t fnt_hdr[] = { 0x1Bu, 0x2Bu, 0xC8u, 0x01u, 5u,
                                    0x00u, 0x08u, 0x00u, 0x08u, 0x04u, 0x00u };
        win_send(w0, fnt_hdr, sizeof(fnt_hdr));
        for (uint16_t i = 0u; i < 0x400u; i++) {
            /* Only 'A' has ink: a single pixel in its last (8th) line. */
            uint8_t b = (i == (uint16_t)('A' * 8 + 7)) ? 0x01u : 0x00u;
            CHECK(os9_win_put_byte(w0, p1, b) == OS9_E_OK, "font data");
        }
        const uint8_t txt[] = { 0x1Bu, 0x3Au, 0xC8u, 0x01u, 0x0Cu, 'A' };
        win_send(w0, txt, sizeof(txt));
        CHECK(os9_gfx_get_pixel(&w0->gfx, 2u * 8u + 7u, 3u * 8u + 7u) == 0u &&
              os9_gfx_get_pixel(&w0->gfx, 2u * 8u + 6u, 3u * 8u + 7u) == 2u &&
              os9_gfx_get_pixel(&w0->gfx, 2u * 8u + 3u, 3u * 8u + 3u) == 2u,
              "loaded GP font drives gfx text");

        os9_vm_unmap_slot(&p1->vm, 0u);
        os9_mem_release(&mem, wn_blk);
    }

    free(p2);
    free(p1);
    CHECK(lock_check_end() == 0u, "the lock was not held as it has to be");
    free(wm);
    free(ram);
    return 0;
}

/* ---- Get/Put buffer capacity (grfdrv.asm L08E1-L0A52) ----------------- */

#define GPC_N 400u /* EOU's startup loads 111, gshell 9, then 2 per icon */

static uint8_t gpc_byte(unsigned n, unsigned i) {
    return (uint8_t)(n * 31u + i * 7u + (n >> 8));
}

/* GPLoad buffer `n` (group 0x12 + n/200) as STy 6, 24 rows, header then payload. */
static uint8_t gpc_load(os9_win_t *w, unsigned n, uint16_t xsz) {
    uint16_t len = (uint16_t)(xsz / 4u * 24u);
    const uint8_t hdr[] = { 0x1Bu, 0x2Bu, (uint8_t)(0x12u + n / 200u),
                            (uint8_t)(n % 200u + 1u), OS9_STY_GFX_320_4,
                            (uint8_t)(xsz >> 8), (uint8_t)xsz, 0x00u, 24u,
                            (uint8_t)(len >> 8), (uint8_t)len };
    uint8_t err = OS9_E_OK;
    for (size_t i = 0; i < sizeof(hdr) && err == OS9_E_OK; i++) {
        err = os9_win_put_byte(w, NULL, hdr[i]);
    }
    for (unsigned i = 0; i < len && err == OS9_E_OK; i++) {
        err = os9_win_put_byte(w, NULL, gpc_byte(n, i));
    }
    return err;
}

static unsigned gpc_bad(os9_win_mgr_t *wm, unsigned n, unsigned len) {
    const os9_gp_buf_t *b = os9_gp_find(&wm->gp, (uint8_t)(0x12u + n / 200u),
                                        (uint8_t)(n % 200u + 1u));
    unsigned bad = 0u;
    if (b == NULL || b->data_bytes < len) return 1u;
    for (unsigned i = 0; i < len; i++) {
        if (b->data[i] != gpc_byte(n, i)) bad++;
    }
    return bad;
}

static int test_gp_capacity(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_TXT_80);
    uint16_t   free_start = k.mem.free_blocks;
    os9_win_t *w = os9_win_get(&wm, 1u);
    const uint8_t dw[] = { 0x1Bu, 0x20u, OS9_STY_GFX_320_4, 0, 0, 40, 24, 0, 1, 1 };
    win_send(w, dw, sizeof(dw));
    uint16_t free0 = k.mem.free_blocks;

    /* Thin (144 B) and wide (288 B) icons, as gshell loads them. They must all
     * fit, share blocks, and never reach the window as text. */
    for (unsigned n = 0; n < GPC_N; n++) {
        uint8_t err = gpc_load(w, n, (n & 1u) ? 48u : 24u);
        CHECK(err == OS9_E_OK, "GPLoad %u: error #%u", n, (unsigned)err);
    }
    CHECK(w->gfx_px == 0u && w->gfx_cy == 0u, "icon payload printed as text");
    unsigned used = (unsigned)(free0 - k.mem.free_blocks);
    CHECK(used <= 12u, "%u icons (88 KB) hold %u blocks", GPC_N, used);
    for (unsigned n = 0; n < GPC_N; n++) {
        unsigned bad = gpc_bad(&wm, n, (n & 1u) ? 288u : 144u);
        CHECK(bad == 0u, "buffer %u: %u bytes overwritten", n, bad);
    }

    /* Killed buffers leave gaps that later ones fill, around live neighbours. */
    for (unsigned n = 1u; n < GPC_N; n += 2u) {
        os9_gp_kill(&wm.gp, &k.mem, (uint8_t)(0x12u + n / 200u),
                    (uint8_t)(n % 200u + 1u));
    }
    for (unsigned n = 1u; n < GPC_N; n += 2u) {
        CHECK(gpc_load(w, n, 48u) == OS9_E_OK, "reload %u", n);
    }
    CHECK((unsigned)(free0 - k.mem.free_blocks) == used, "gaps were not reused");
    for (unsigned n = 0; n < GPC_N; n++) {
        CHECK(gpc_bad(&wm, n, (n & 1u) ? 288u : 144u) == 0u, "buffer %u after reload", n);
    }

    /* Above 8 KB a buffer has its blocks to itself; a new one reads as zero. */
    os9_gp_buf_t *big = NULL;
    uint16_t before = k.mem.free_blocks;
    CHECK(os9_gp_def(&wm.gp, &k.mem, 0x40u, 1u, OS9_BLOCK_SIZE + 1u, &big) == OS9_E_OK &&
          k.mem.free_blocks == before - 2u, "9 KB buffer takes two blocks");
    os9_gp_kill(&wm.gp, &k.mem, 0x12u, 3u);
    os9_gp_buf_t *z = NULL;
    CHECK(os9_gp_def(&wm.gp, &k.mem, 0x40u, 2u, 100u, &z) == OS9_E_OK, "small def");
    unsigned dirty = 0u;
    for (unsigned i = 0; z != NULL && i < 100u; i++) dirty += (z->data[i] != 0u);
    CHECK(dirty == 0u, "new buffer holds %u stale bytes", dirty);
    CHECK(gpc_load(w, 2u, 24u) == OS9_E_OK, "put buffer 2 back");

    /* SS.MpGPB: X is the buffer's own address, not its block's (cowin.asm
     * MapGPBReturn), whether the block is newly mapped or already there. */
    static os9_proc_t p;
    memset(&p, 0, sizeof(p));
    os9_vm_init(&p.vm, OS9_VM_CPU_6309_NAT);
    uint16_t at[2] = { 0u, 0u };
    for (unsigned n = 0; n < 2u; n++) {
        p.vm.cpu.x = (uint16_t)(0x1200u + n + 1u);
        p.vm.cpu.y = 1u;
        CHECK(os9_win_setstt(w, &p, OS9_SS_MPGPB, &k) == OS9_E_OK, "SS.MpGPB map %u", n);
        at[n] = p.vm.cpu.x;
        uint8_t got[16];
        CHECK(os9_vm_copy_from_guest(&p.vm, at[n], got, sizeof(got)), "read map %u", n);
        for (unsigned i = 0; i < sizeof(got); i++) {
            CHECK(got[i] == gpc_byte(n, i), "mapped buffer %u byte %u", n, i);
        }
    }
    CHECK(at[0] != at[1] && at[0] / OS9_BLOCK_SIZE == at[1] / OS9_BLOCK_SIZE,
          "both in one mapped block ($%04X, $%04X)", at[0], at[1]);
    p.vm.cpu.x = 0x1201u;
    p.vm.cpu.y = 0u;
    CHECK(os9_win_setstt(w, &p, OS9_SS_MPGPB, &k) == OS9_E_OK, "SS.MpGPB unmap");

    /* A full table is an error, and killing everything returns every block. */
    uint8_t err = OS9_E_OK;
    for (unsigned n = 0; n <= OS9_MAX_GP_BUFS && err == OS9_E_OK; n++) {
        err = os9_gp_def(&wm.gp, &k.mem, (uint8_t)(0x50u + n / 200u),
                         (uint8_t)(n % 200u + 1u), 32u, NULL);
    }
    CHECK(err == OS9_E_TBLFUL, "full table: error #%u", (unsigned)err);
    os9_gp_kill_all(&wm.gp, &k.mem);
    CHECK(k.mem.free_blocks == free0, "blocks leaked by KillBuf");
    const uint8_t dwend[] = { 0x1Bu, 0x24u };
    win_send(w, dwend, sizeof(dwend));
    CHECK(k.mem.free_blocks == free_start, "blocks leaked by DWEnd");
    return 0;
}

/* What test_gfx_oracle's recordings cannot reach: no memory left, the status
 * bar taking a row, and the native modes. */
static int test_overlays_and_lines(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static const uint8_t ow_open[]  = { 0x1B, 0x22, 1, 10, 20, 30, 12, 3, 4 };
    static const uint8_t ow_close[] = { 0x1B, 0x23 };

    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    uint16_t   free0 = k.mem.free_blocks;
    os9_win_t *w     = os9_win_get(&wm, 0u);
    for (unsigned i = 0; i < 53u * 32u - 1u; i++) {
        win_send(w, (const uint8_t[]){ (uint8_t)('a' + i % 23u) }, 1u);
    }
    static os9_cfb_screen_t before;
    before = w->scr->text;

    /* A text overlay over the last rows comes back whole, underline and all. */
    win_send(w, ow_open, sizeof(ow_open));
    win_send(w, (const uint8_t *)"\x1F\x22over\x1F\x23", 8u);
    CHECK(w->scr->text.ch[20][10] == 'o' && w->scr->text.ch[25][10] == ' ', "the overlay is drawn");
    win_send(w, ow_close, sizeof(ow_close));
    CHECK(memcmp(w->scr->text.ch, before.ch, sizeof(before.ch)) == 0 &&
          memcmp(w->scr->text.attr, before.attr, sizeof(before.attr)) == 0 &&
          memcmp(w->scr->text.ul, before.ul, sizeof(before.ul)) == 0, "OWEnd restores text");
    CHECK(k.mem.free_blocks == free0, "OWEnd frees what it saved");

    /* The status bar takes row 31 from under an open one. */
    win_send(w, ow_open, sizeof(ow_open));
    os9_win_set_status_bar(&wm, true);
    win_send(w, ow_close, sizeof(ow_close));
    CHECK(memcmp(w->scr->text.ch, before.ch, 31u * sizeof(before.ch[0])) == 0,
          "OWEnd restores the rows there are");
    CHECK(w->win_h == 31u && w->cw_w == 53u && w->cw_h == 31u, "and the window is all of them");
    os9_win_set_status_bar(&wm, false);
    CHECK(w->win_h == 32u && w->cw_h == 32u, "then 32 again");

    /* The row the bar gives back is the window's, in its colours, though an overlay
     * with others is open above it. */
    const uint8_t under = w->scr->text.attr[31][0];
    win_send(w, (const uint8_t[]){ 0x1B, 0x22, 1, 10, 20, 30, 5, 3, 4 }, 9u);
    os9_win_set_status_bar(&wm, true);
    os9_win_set_status_bar(&wm, false);
    for (unsigned c = 0; c < 53u; c++) {
        CHECK(w->scr->text.ch[31][c] == ' ' && w->scr->text.attr[31][c] == under,
              "row 31 col %u is blank in the window's colours ($%02X, not $%02X)", c,
              under, w->scr->text.attr[31][c]);
    }
    CHECK(w->text.fg == 3u && w->text.bg == 4u, "and the overlay keeps its own");
    win_send(w, ow_close, sizeof(ow_close));

    /* Overlays that reach the bottom get their part of it back, one on another, and
     * OWEnd still puts back what was under it. */
    static const uint8_t ow_tall[] = { 0x1B, 0x22, 1, 0, 0, 30, 32, 5, 6 };
    static const uint8_t ow_low[]  = { 0x1B, 0x22, 1, 10, 20, 30, 12, 3, 4 };
    static const uint8_t ow_bare[] = { 0x1B, 0x22, 0, 45, 20, 5, 12, 1, 2 };
    const os9_cfb_screen_t clean = w->scr->text;
    win_send(w, ow_tall, sizeof(ow_tall));
    win_send(w, ow_low, sizeof(ow_low));
    win_send(w, ow_bare, sizeof(ow_bare));
    os9_win_set_status_bar(&wm, true);
    CHECK(w->win_h == 11u && w->cw_h == 11u, "the bar cuts the top one");
    os9_win_set_status_bar(&wm, false);
    CHECK(w->win_h == 12u && w->cw_h == 12u && w->text.cw_h == 12u, "and gives its row back");
    for (unsigned c = 0; c < 53u; c++) {
        /* The third is not cleared, having no save switch. */
        const uint8_t want = (c >= 10u && c < 40u) ? 0x43u : (c < 30u) ? 0x65u : under;
        CHECK(w->scr->text.ch[31][c] == ' ' && w->scr->text.attr[31][c] == want,
              "row 31 col %u is $%02X, not $%02X", c, want, w->scr->text.attr[31][c]);
    }
    win_send(w, ow_close, sizeof(ow_close));
    CHECK(w->win_h == 12u && w->cw_h == 12u, "so do those under it");
    win_send(w, ow_close, sizeof(ow_close));
    CHECK(w->win_h == 32u && w->cw_h == 32u && w->cw_w == 30u, "to the first");
    win_send(w, ow_close, sizeof(ow_close));
    CHECK(memcmp(w->scr->text.attr, clean.attr, sizeof(clean.attr)) == 0 &&
          memcmp(w->scr->text.ch, clean.ch, sizeof(clean.ch)) == 0, "OWEnd restores it all");

    /* A working area set under the bar is what the program asked for. */
    win_send(w, ow_tall, sizeof(ow_tall));
    os9_win_set_status_bar(&wm, true);
    win_send(w, (const uint8_t[]){ 0x1B, 0x25, 0, 5, 30, 26 }, 6u);
    os9_win_set_status_bar(&wm, false);
    CHECK(w->win_h == 32u && w->cw_y == 5u && w->cw_h == 26u, "CWArea stays (%u)", w->cw_h);
    win_send(w, ow_close, sizeof(ow_close));

    /* One opened under the bar never had the row, and leaves nothing on it. */
    os9_win_set_status_bar(&wm, true);
    win_send(w, (const uint8_t[]){ 0x1B, 0x22, 1, 0, 0, 30, 31, 5, 6 }, 9u);
    os9_win_set_status_bar(&wm, false);
    CHECK(w->win_h == 31u && w->cw_h == 31u, "it stays as it was opened");
    win_send(w, ow_close, sizeof(ow_close));
    CHECK(w->win_h == 32u && w->cw_h == 32u, "the window has all its rows");
    CHECK(memcmp(w->scr->text.attr, clean.attr, sizeof(clean.attr)) == 0, "with none of its colour");

    /* One cut by the bar gets its row back though another came and went on it. */
    win_send(w, ow_tall, sizeof(ow_tall));
    os9_win_set_status_bar(&wm, true);
    win_send(w, (const uint8_t[]){ 0x1B, 0x22, 1, 2, 2, 10, 5, 3, 4 }, 9u);
    win_send(w, ow_close, sizeof(ow_close));
    os9_win_set_status_bar(&wm, false);
    CHECK(w->win_h == 32u && w->cw_h == 32u, "the one under it has its row (%u)", w->win_h);
    win_send(w, ow_close, sizeof(ow_close));

    /* Two windows side by side on one screen: each blanks its own part of the row. */
    {
        static uint8_t       ram2[64u * OS9_BLOCK_SIZE];
        static os9_kernel_t  k2;
        static os9_win_mgr_t wm2;
        os9_kernel_init(&k2, ram2, 64u, OS9_VM_CPU_6309_NAT);
        os9_win_mgr_init(&wm2, &k2.mem, &k2, OS9_STY_PC_53X32);
        os9_win_t *l = os9_win_get(&wm2, 1u), *r = os9_win_get(&wm2, 2u);
        win_send(l, (const uint8_t[]){ 0x1B, 0x20, OS9_STY_PC_53X32, 0, 0, 26, 32, 1, 2, 0,
                                       0x1B, 0x21 }, 12u);
        win_send(r, (const uint8_t[]){ 0x1B, 0x20, 0xFF, 26, 0, 27, 32, 3, 4, 0 }, 10u);
        CHECK(l->scr == r->scr, "they share it");
        os9_win_set_status_bar(&wm2, true);
        os9_win_set_status_bar(&wm2, false);
        CHECK(l->win_h == 32u && r->win_h == 32u && r->cw_h == 32u, "both have it back");
        CHECK(l->scr->text.attr[31][0] == 0x21u && l->scr->text.attr[31][25] == 0x21u &&
              l->scr->text.attr[31][26] == 0x43u && l->scr->text.attr[31][52] == 0x43u,
              "in their own colours ($%02X $%02X)", l->scr->text.attr[31][0],
              l->scr->text.attr[31][26]);

        /* Defined under the bar, a window has all the rows once it goes. Beside one that
         * is not as wide as the screen the row is in its colours, not its overlay's. */
        os9_win_set_status_bar(&wm2, true);
        os9_win_t *n = os9_win_get(&wm2, 3u), *a = os9_win_get(&wm2, 4u);
        win_send(n, (const uint8_t[]){ 0x1B, 0x20, OS9_STY_PC_53X32, 0, 0, 26, 31, 1, 2, 0 }, 10u);
        win_send(n, (const uint8_t[]){ 0x1B, 0x22, 1, 0, 0, 10, 5, 3, 4 }, 9u);
        win_send(a, (const uint8_t *)"x", 1u);
        CHECK(a->win_h == 31u, "31 under the bar");
        os9_win_set_status_bar(&wm2, false);
        CHECK(a->win_h == 32u && a->cw_h == 32u, "and 32 without (%u)", a->win_h);
        CHECK(n->scr->text.attr[31][40] == 0x21u, "beside it ($%02X)", n->scr->text.attr[31][40]);
    }

    /* Defining the window again drops its overlay, and what that had saved. */
    os9_win_t *w1 = os9_win_get(&wm, 1u);
    win_send(w1, (const uint8_t *)"x", 1u);
    win_send(w1, ow_open, sizeof(ow_open));
    CHECK(k.mem.free_blocks == free0 - 1u, "the overlay holds a block");
    win_send(w1, (const uint8_t[]){ 0x1B, 0x20, 6, 0, 0, 40, 24, 0, 1, 1 }, 10u);
    CHECK(w1->overlay_depth == 0u && k.mem.free_blocks == free0 - 2u,
          "DWSet frees the overlay (%u, was %u)", k.mem.free_blocks, free0);
    /* And its window table, as DWEnd does: more of them over and over than there are. */
    for (unsigned n = 0; n < 2u * OS9_WIN_TABLES + 2u; n++) {
        CHECK(send_err(w1, (const uint8_t[]){ 0x1B, 0x22, 0, 1, 1, 5, 5, 3, 4 }, 9u) == OS9_E_OK,
              "overlay %u, each after a DWSet or DWEnd", n);
        /* After a DWEnd, the OWSet defines the window, and so DWSet may. */
        if (n & 1u) win_send(w1, (const uint8_t[]){ 0x1B, 0x20, 6, 0, 0, 40, 24, 0, 1, 1 }, 10u);
        else        win_send(w1, (const uint8_t[]){ 0x1B, 0x24 }, 2u);
    }

    /* With no memory to save what is underneath, OWSet fails and changes nothing. */
    while (os9_mem_alloc(&k.mem, OS9_BLK_RAM_IN_USE, true) != OS9_DAT_FREE) {
    }
    for (unsigned i = 0; i < 2u; i++) {
        os9_win_t *t   = (i == 0u) ? w : w1;
        uint8_t    err = OS9_E_OK;
        for (size_t b = 0; b < sizeof(ow_open); b++) {
            err = os9_win_put_byte(t, NULL, (i == 1u && b == 4u) ? 2u : ow_open[b]);
        }
        CHECK(err == OS9_E_NORAM, "OWSet with no memory gave %u", err);
        CHECK(t->overlay_depth == 0u && t->win_w == (i == 0u ? 53u : 40u), "and opened one");
    }
    CHECK(memcmp(w->scr->text.ch, before.ch, 31u * sizeof(before.ch[0])) == 0, "and cleared it");

    /* Native modes: 10-line rows, and a circle is round. */
    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    w = os9_win_get(&wm, 2u);
    const uint8_t native[] = {
        0x1B, 0x20, OS9_STY_PC_256C, 0, 0, 40, 32, 200, 0, 0,
        0x1B, 0x40, 0, 0, 0, 50, 0x1B, 0x4A, 0, 9, 0, 59,   /* row 5 */
        0x02, 0x20 + 3, 0x20 + 2, 0x1F, 0x30,               /* insert at row 2 */
    };
    win_send(w, native, sizeof(native));
    CHECK(os9_gfx_get_pixel(&w->gfx, 5, 59) == 0u && os9_gfx_get_pixel(&w->gfx, 5, 60) == 200u &&
          os9_gfx_get_pixel(&w->gfx, 5, 69) == 200u, "insert moves down a 10-line row");
    win_send(w, (const uint8_t[]){ 0x1F, 0x31, 0x1F, 0x31 }, 4u);
    CHECK(os9_gfx_get_pixel(&w->gfx, 5, 40) == 200u && os9_gfx_get_pixel(&w->gfx, 5, 50) == 0u,
          "delete twice moves it up one from where it was");
    win_send(w, (const uint8_t[]){ 0x0C, 0x1B, 0x40, 0, 160, 0, 160, 0x1B, 0x50, 0, 60 }, 11u);
    CHECK(os9_gfx_get_pixel(&w->gfx, 220, 160) == 200u && os9_gfx_get_pixel(&w->gfx, 160, 220) == 200u,
          "a native circle is as high as it is wide");

    /* Coordinates off a native window are refused as NitrOS-9 refuses them, and
     * what reaches its edges is not. */
    CHECK(send_err(w, (const uint8_t[]){ 0x1B, 0x40, 0, 10, 0, 10, 0x1B, 0x44, 1, 64, 0, 10 }, 12u) ==
          OS9_E_ICOORD, "x = 320 is off a 320-wide window");
    CHECK(os9_gfx_get_pixel(&w->gfx, 11, 10) == 0u, "and draws nothing");
    CHECK(send_err(w, (const uint8_t[]){ 0x1B, 0x44, 1, 63, 1, 63 }, 6u) == OS9_E_OK &&
          os9_gfx_get_pixel(&w->gfx, 319, 319) == 200u, "(319, 319) is its last pixel");
    CHECK(send_err(w, (const uint8_t[]){ 0x1B, 0x40, 0, 160, 0, 160, 0x1B, 0x51, 0, 100, 1, 44 }, 12u) ==
          OS9_E_OK, "a radius may be as big as the panel");

    /* A pattern of one bit a pixel is the colour or nothing at 8 bits a pixel. */
    const uint8_t pat[] = {
        0x1B, 0x2B, 9, 1, OS9_STY_GFX_640_2, 0, 32, 0, 8, 0, 32,
        0xF0, 0, 0, 0, 0xF0, 0, 0, 0, 0xF0, 0, 0, 0, 0xF0, 0, 0, 0,
        0xF0, 0, 0, 0, 0xF0, 0, 0, 0, 0xF0, 0, 0, 0, 0xF0, 0, 0, 0,
        0x0C, 0x1B, 0x2E, 9, 1, 0x1B, 0x40, 0, 0, 0, 0, 0x1B, 0x4A, 0, 99, 0, 99,
    };
    CHECK(send_err(w, pat, sizeof(pat)) == OS9_E_OK, "a pattern on a native window");
    CHECK(os9_gfx_get_pixel(&w->gfx, 3, 9) == 200u && os9_gfx_get_pixel(&w->gfx, 4, 9) == 0u &&
          os9_gfx_get_pixel(&w->gfx, 35, 9) == 200u, "tiles in the colour asked for");

    /* A fill whose pattern leaves the seed colour behind it still ends. GrfDrv
     * 3.3.0 goes round for ever on some, which would stop every process here. */
    const uint8_t dw6[] = { 0x1B, 0x24, 0x1B, 0x20, OS9_STY_GFX_320_4, 0, 0, 40, 24, 1, 0, 0,
                            0x1B, 0x35, 0, 0x1B, 0x32, 3, 0x1B, 0x40, 0, 161, 0, 96,
                            0x1B, 0x50, 0, 60, 0x1B, 0x50, 0, 30, 0x1B, 0x44, 0, 90, 0, 9,
                            0x1B, 0x40, 0, 4, 0, 4, 0x1B, 0x32, 1 };
    win_send(w, (const uint8_t[]){ 0x1B, 0x2A, 9, 1 }, 4u); /* too small for these */
    for (unsigned seed = 1u; seed < 40u; seed++) {
        uint8_t  gp[11 + 64] = { 0x1B, 0x2B, 9, 1, OS9_STY_GFX_320_4, 0, 32, 0, 8, 0, 64 };
        uint32_t r = seed * 2654435761u;
        for (unsigned i = 0; i < 64u; i++) {
            r ^= r << 13;
            r ^= r >> 17;
            r ^= r << 5;
            gp[11u + i] = (uint8_t)((seed & 1u) ? r : r & (r >> 8) & (r >> 16));
        }
        win_send(w, dw6, sizeof(dw6));
        win_send(w, gp, sizeof(gp));
        uint8_t err = send_err(w, (const uint8_t[]){ 0x1B, 0x2E, 9, 1, 0x1B, 0x2F, (uint8_t)(seed & 3u),
                                                     0x1B, 0x4F }, 9u);
        CHECK(err == OS9_E_OK || err == OS9_E_STKOVF, "fill %u gave %u", seed, err);
    }
    return 0;
}

/* Windows that share a screen: what test_gfx_oracle's recordings cannot show. */
static int test_shared_screens(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static const uint8_t k_end[] = { 0x1B, 0x24 }, k_select[] = { 0x1B, 0x21 };
    uint16_t line[OS9_PANEL_W];
    bool     is_text, full, status;

    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    uint16_t   free0 = k.mem.free_blocks;
    os9_win_t *t = os9_win_get(&wm, 0u), *a = os9_win_get(&wm, 1u), *b = os9_win_get(&wm, 2u);

    /* A screen's pixels are got once, and freed with its last window. */
    win_send(a, (const uint8_t[]){ 0x1B, 0x20, 6, 0, 0, 40, 12, 2, 1, 3, 0x1B, 0x21 }, 12u);
    uint16_t free1 = k.mem.free_blocks;
    win_send(b, (const uint8_t[]){ 0x1B, 0x20, 0xFF, 0, 12, 40, 12, 0, 2 }, 9u);
    CHECK(free1 < free0 && k.mem.free_blocks == free1 && b->scr == a->scr, "one screen for both");

    /* What either draws is on the panel, and is no news from the background. */
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    win_send(b, (const uint8_t[]){ 0x1B, 0x40, 0, 0, 0, 0, 0x1B, 0x4A, 2, 127, 0, 191 }, 12u);
    uint32_t mask = os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(!is_text && !full && mask == 0xFC00u, "/w2's bands are dirty (0x%05X)", (unsigned)mask);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) == 0u, "and only once");
    CHECK(!b->has_unread, "what is on show is not unread");
    uint16_t y = (uint16_t)(a->gfx.y_offset + 96u);
    os9_win_render_panel_scanline(&wm, NULL, y, line);
    CHECK(line[0] == a->scr->text.palette[0], "/w2's bar is under /w1");

    /* The palette and the border are the screen's, and drawn from either. */
    win_send(b, (const uint8_t[]){ 0x1B, 0x34, 3 }, 3u);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(full, "a border set from /w2 is drawn");
    win_send(b, (const uint8_t[]){ 0x1B, 0x31, 0, 0x24 }, 4u);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(full, "a palette set from /w2 is drawn, border and all");
    os9_win_render_panel_scanline(&wm, NULL, y, line);
    CHECK(line[0] == os9_coco3_pal_to_rgb565(0x24u, 1u) && a->scr->coco_pal[0] == 0x24u,
          "a palette set from /w2 is /w1's");

    /* A window on another screen is in the background, until either is selected. */
    win_send(t, k_select, 2u);
    win_send(a, (const uint8_t *)"x", 1u);
    win_send(b, (const uint8_t *)"x", 1u);
    CHECK(a->has_unread && b->has_unread, "both are unread");
    win_send(b, k_select, 2u);
    CHECK(wm.active_win == 2u && !a->has_unread && !b->has_unread, "and one Select shows both");

    /* The screen stays on show when the window selected on it goes. */
    win_send(b, k_end, 2u);
    CHECK(wm.active_win == 1u && k.mem.free_blocks == free1, "/w1 is left on the screen");
    CHECK(b->scr != a->scr && b->scr->refs == 1u && a->scr->refs == 1u, "and alone there");
    win_send(a, k_end, 2u);
    CHECK(k.mem.free_blocks == free0, "the last window frees it");
    CHECK(send_err(b, (const uint8_t[]){ 0x1B, 0x20, 0xFF, 0, 0, 9, 9, 0, 1 }, 9u) == OS9_E_WUNDEF,
          "no screen is displayed");

    /* Every window on one screen, gone in any order, and again. */
    for (unsigned round = 0; round < 16u; round++) {
        win_send(a, (const uint8_t[]){ 0x1B, 0x20, 8, 0, 0, 40, 3, 2, 1, 3, 0x1B, 0x21 }, 12u);
        for (uint8_t i = 2u; i < OS9_MAX_WINDOWS; i++) {
            win_send(os9_win_get(&wm, i), (const uint8_t[]){
                0x1B, 0x20, 0xFF, 0, (uint8_t)(3u * (i - 1u)), 40, 3, 0, i }, 9u);
        }
        CHECK(a->scr->refs == OS9_MAX_WINDOWS - 1u, "seven windows on a screen");
        for (unsigned i = 0; i < OS9_MAX_WINDOWS - 1u; i++) {
            win_send(os9_win_get(&wm, (uint8_t)(1u + (i * 3u + round) % 7u)), k_end, 2u);
        }
        CHECK(k.mem.free_blocks == free0, "round %u leaks", round);
    }

    /* Text: a new window keeps what is on the screen beside it, however many
     * columns it was before, and hides nothing under the status bar. */
    win_send(a, (const uint8_t[]){ 0x1B, 0x20, OS9_STY_PC_80X32, 0, 0, 80, 16, 15, 0, 0,
                                   0x1B, 0x21 }, 12u);
    for (unsigned i = 0; i < 80u * 15u; i++) win_send(a, (const uint8_t *)"t", 1u);
    win_send(b, (const uint8_t[]){ 0x1B, 0x20, 0xFF, 0, 16, 80, 16, 15, 1 }, 9u);
    CHECK(a->scr->text.ch[14][79] == 't' && a->scr->text.ch[14][60] == 't', "/w1's text is kept");
    for (unsigned i = 0; i < 15u; i++) win_send(b, (const uint8_t *)"line\r\n", 6u);
    win_send(b, (const uint8_t *)"last", 4u);
    os9_win_set_status_bar(&wm, true);
    CHECK(memcmp(b->scr->text.ch[30], "last", 4u) == 0 && b->text.cy == 30u && b->win_h == 15u,
          "the prompt moves up from under the bar");
    CHECK(a->scr->text.ch[0][0] == 't' && a->scr->text.ch[14][0] == 't' &&
          a->win_h == 16u && a->cw_h == 16u, "and the window above does not");
    win_send(b, k_end, 2u);
    win_send(b, (const uint8_t[]){ 0x1B, 0x20, 0xFF, 0, 16, 80, 16, 15, 1 }, 9u);
    CHECK(b->win_h == 15u, "the half below the bar has a row less");
    os9_win_set_status_bar(&wm, false);
    win_send(b, k_end, 2u);
    win_send(b, (const uint8_t[]){ 0x1B, 0x20, 0xFF, 0, 31, 80, 1, 15, 1 }, 9u);
    os9_win_set_status_bar(&wm, true);
    CHECK(b->win_y == 30u && b->win_h == 1u && b->cw_y == 30u, "one on the last row goes up");
    CHECK(send_err(b, (const uint8_t[]){ 0x1B, 0x25, 0, 0, 10, 1 }, 6u) == OS9_E_OK,
          "and is still a window");
    os9_win_set_status_bar(&wm, false);

    /* /term goes back to a screen of its own. */
    win_send(t, (const uint8_t[]){ 0x1B, 0x24, 0x1B, 0x36, 0 }, 5u);
    win_send(b, k_end, 2u);
    win_send(t, (const uint8_t[]){ 0x1B, 0x20, 0xFF, 0, 16, 80, 8, 15, 1 }, 9u);
    CHECK(t->scr == a->scr, "/term shares /w1's");
    win_send(t, k_end, 2u);
    CHECK(t->defined && t->scr != a->scr && t->scr->refs == 1u && t->win_w == 53u &&
          a->scr->text.ch[0][0] == 't', "and then does not");

    /* 24 rows of text leave a border above and below, in a colour of the palette. */
    win_send(a, (const uint8_t[]){ 0x1B, 0x24, 0x1B, 0x20, 2, 0, 0, 80, 24, 0, 1, 1, 0x1B, 0x21 },
             14u);
    for (unsigned i = 0; i < 3u; i++) {
        static const uint8_t k_pal[][6] = { { 0x1B, 0x31, 1, 0x24 }, { 0x1B, 0x30 },
                                            { 0x1B, 0x60, 1, 255, 0, 0 } };
        (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
        win_send(a, k_pal[i], i == 1u ? 2u : i == 0u ? 4u : 6u);
        (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
        CHECK(full, "palette change %u draws the border", i);
    }
    CHECK(lock_check_end() == 0u, "the lock was not held as it has to be");
    return 0;
}

/* The graphics pointer on the panel, and following the mouse: what the screen memory
 * that test_gfx_oracle compares cannot show. */
static int test_pointer(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static const uint8_t k_hide[] = { 0x1B, 0x39, 0, 0 };
    uint16_t          line[OS9_PANEL_W];
    bool              is_text, full, status;
    os9_gfx_pointer_t ptr;

    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    os9_win_t  *w = os9_win_get(&wm, 1u), *o = os9_win_get(&wm, 2u);
    os9_proc_t *p = &k.procs[1];

    /* Two pictures, of 8 x 2 and 4 x 4 pixels of 1 bit: an arrow, and its own. */
    static const uint8_t k_pics[] = {
        0x1B, 0x2B, 0xCA, 1, 5, 0, 8, 0, 2, 0, 2, 0xA0, 0xFF,
        0x1B, 0x2B, 0xCA, 2, 5, 0, 4, 0, 4, 0, 4, 0xF0, 0x90, 0x90, 0xF0,
    };
    win_send(w, (const uint8_t[]){ 0x1B, 0x20, 6, 0, 0, 40, 24, 2, 1, 3, 0x1B, 0x21, 0x05, 0x20 }, 14u);
    win_send(w, k_pics, sizeof(k_pics));
    const uint16_t *pal = w->scr->text.palette;
    const uint16_t  y0  = w->gfx.y_offset;

    /* Only the bands it leaves and goes to are drawn again. */
    win_send(w, (const uint8_t[]){ 0x1B, 0x39, 0xCA, 1 }, 4u);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    win_send(w, (const uint8_t[]){ 0x1B, 0x4E, 0, 100, 0, 79 }, 6u);
    uint32_t mask = os9_win_consume_dirty(&wm, &is_text, &full, &status);
    uint32_t want = (1u << (y0 >> 4)) | (1u << ((y0 + 79u) >> 4)) | (1u << ((y0 + 80u) >> 4));
    CHECK(!full && mask == want, "PutGC redraws bands 0x%05X, not 0x%05X", (unsigned)mask, (unsigned)want);

    /* It turns colour 1 to 0 on the panel, and leaves the window's pixels alone. */
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 79u), line);
    CHECK(line[100] == pal[0] && line[101] == pal[1] && line[102] == pal[0] && line[103] == pal[1] &&
          line[99] == pal[1], "its first line");
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 80u), line);
    CHECK(line[107] == pal[0] && line[108] == pal[1], "its last line");
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 81u), line);
    CHECK(line[100] == pal[1], "and no more");
    CHECK(os9_gfx_get_pixel(&w->gfx, 100, 79) == 1u, "the window is as it was");

    /* Half off the right and the bottom, and off altogether. */
    win_send(w, (const uint8_t[]){ 0x1B, 0x4E, 1, 60, 0, 191 }, 6u);
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 191u), line);
    CHECK(line[316] == pal[0] && line[318] == pal[0] && line[319] == pal[1], "at the corner");
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 192u), line);
    CHECK(line[316] == w->scr->border_rgb565, "not on the border");
    win_send(w, (const uint8_t[]){ 0x1B, 0x4E, 0xFF, 0xFF, 0xFF, 0xFF }, 6u);
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 191u), line);
    CHECK(line[0] == pal[1] && line[319] == pal[1], "off the screen");

    /* A direct screen covers it. */
    win_send(w, (const uint8_t[]){ 0x1B, 0x4E, 0, 100, 0, 20 }, 6u);
    w->ascrns[0].in_use = true;
    w->ascrn_active     = 1u;
    CHECK(!os9_win_pointer(&wm, &ptr), "none on a direct screen");
    w->ascrns[0].in_use = false;
    w->ascrn_active     = 0u;

    /* A change of picture is drawn, and so is none. */
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    win_send(w, (const uint8_t[]){ 0x1B, 0x39, 0xCA, 2 }, 4u);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) != 0u, "GCSet draws");
    win_send(w, k_hide, 4u);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) != 0u, "and hides");

    /* With no picture left there is no pointer, and it is drawn away. */
    win_send(w, (const uint8_t[]){ 0x1B, 0x39, 0xCA, 2 }, 4u);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    win_send(w, (const uint8_t[]){ 0x1B, 0x2A, 0xCA, 2 }, 4u);
    CHECK(!os9_win_pointer(&wm, &ptr), "KillBuf took its picture");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) != 0u, "and draws it away");
    win_send(w, k_pics, sizeof(k_pics));
    CHECK(os9_win_pointer(&wm, &ptr) && ptr.pic.height == 4u, "and a new one shows");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) != 0u, "and is drawn");
    win_send(w, k_pics, sizeof(k_pics) - 4u);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    win_send(w, (const uint8_t[]){ 0xF0, 0xF0, 0xF0, 0xF0 }, 4u);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) != 0u,
          "as is a picture loaded onto it");

    /* Auto-follow: its own picture in the working area, an arrow outside. */
    win_send(w, (const uint8_t[]){ 0x1B, 0x25, 1, 1, 38, 22 }, 6u);
    p->vm.cpu.x = 0xFFFFu;
    p->vm.cpu.y = 1u;
    CHECK(os9_win_setstt(w, p, OS9_SS_MOUSE, &k) == OS9_E_OK, "auto-follow on");
    CHECK(os9_win_pointer(&wm, &ptr) && ptr.x == wm.mouse.x / 2 && ptr.y == wm.mouse.y &&
          ptr.pic.buf_id == 2u, "it goes to the mouse at once");
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    os9_win_mouse_move(&wm, 20, -8);
    CHECK(os9_win_pointer(&wm, &ptr) && ptr.x == 90 && ptr.y == 88, "and with it");
    mask = os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(mask != 0u && !full, "without drawing the whole panel");
    os9_win_mouse_move(&wm, 0, -81);
    CHECK(os9_win_pointer(&wm, &ptr) && ptr.y == 7 && ptr.pic.buf_id == 1u, "an arrow above");
    os9_win_mouse_move(&wm, 0, 1);
    CHECK(os9_win_pointer(&wm, &ptr) && ptr.y == 8 && ptr.pic.buf_id == 2u, "its own again");
    win_send(w, k_hide, 4u);
    os9_win_mouse_move(&wm, 0, 8);
    CHECK(!os9_win_pointer(&wm, &ptr), "a hidden one stays hidden");
    os9_win_mouse_move(&wm, 0, -15);
    os9_win_mouse_move(&wm, 0, 30);
    CHECK(os9_win_pointer(&wm, &ptr) && ptr.pic.buf_id == 1u, "until an arrow, which stays");

    /* It is the program's to show: the keyboard mouse brings none of its own. */
    win_send(w, k_hide, 4u);
    os9_win_mouse_set_enabled(&wm, true);
    win_send(o, (const uint8_t[]){ 0x1B, 0x20, 7, 0, 0, 80, 24, 0, 1, 3, 0x1B, 0x21, 5, 0x20 }, 14u);
    pal = o->scr->text.palette;
    for (unsigned y = 0; y < 192u; y++) {
        os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + y), line);
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            CHECK(line[x] == pal[1], "an arrow at %u, %u", x, y);
        }
    }
    win_send(o, (const uint8_t[]){ 0x1B, 0x39, 0xCA, 1, 0x1B, 0x4E, 0, 100, 0, 20 }, 10u);

    /* Two screen pixels to one of the panel's: either turns it over, 10 10 00 00. */
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 20u), line);
    CHECK(line[49] == pal[1] && line[50] == pal[0] && line[51] == pal[0] && line[52] == pal[1],
          "at full strength on a 640 screen");

    /* Back to a window that follows the mouse: so does its pointer, from there. */
    win_send(w, (const uint8_t[]){ 0x1B, 0x39, 0xCA, 2 }, 4u);
    (void)os9_win_select(&wm, 1u);
    CHECK(os9_win_pointer(&wm, &ptr) && ptr.x == wm.mouse.x / 2 && ptr.y == wm.mouse.y, "selected");

    /* A window defined again starts with none, and no say. */
    win_send(w, (const uint8_t[]){ 0x1B, 0x24, 0x1B, 0x20, 6, 0, 0, 40, 24, 2, 1, 3, 0x1B, 0x21 }, 14u);
    CHECK(!os9_win_pointer(&wm, &ptr), "DWSet leaves no pointer");
    os9_win_mouse_move(&wm, 2, 0);
    CHECK(!os9_win_pointer(&wm, &ptr), "nor the one it had, to follow the mouse with");
    /* On our own direct-colour screen a pointer inverts. */
    win_send(o, (const uint8_t[]){ 0x1B, 0x24, 0x1B, 0x20, 22, 0, 0, 40, 32, 1, 0, 0, 0x1B, 0x21,
                                   0x1B, 0x39, 0xCA, 1, 0x1B, 0x4E, 0, 100, 0, 20 }, 24u);
    os9_win_render_panel_scanline(&wm, NULL, 20u, line);
    CHECK(o->sty == 22u && line[100] == (uint16_t)~line[99] && line[101] == line[99], "RGB565");
    CHECK(lock_check_end() == 0u, "the lock was not held as it has to be");
    return 0;
}

/* OS-9's keyboard mouse (vtio.asm L0160, L017E; cowin.asm L03F9). */
static int test_keyboard_mouse(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static const uint8_t k_gfx[] = { 0x1B, 0x20, 6, 0, 0, 40, 24, 2, 1, 3, 0x1B, 0x21 };
    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    os9_win_t  *w = os9_win_get(&wm, 1u);
    os9_proc_t *p = &k.procs[1];
    bool        is_text, full, status;

    win_send(w, k_gfx, sizeof(k_gfx));
    CHECK(!os9_win_mouse_is_enabled(&wm), "off to begin with");

    /* With the keyboard joystick off (design.md §7 M10) both ports are empty, at
     * rest: neither the keys held nor the pointer are a stick, with the keyboard
     * mouse off or on. */
    wm.mouse.x = 639u;
    wm.mouse.y = 0u;
    wm.mouse.btn_a = wm.mouse.btn_b = 1u;
    #define JOY_NONE() (p->vm.cpu.x = 0u, \
        os9_win_getstt(w, p, OS9_SS_JOY) == OS9_E_OK && \
        p->vm.cpu.a == 0u && p->vm.cpu.x == OS9_JOY_CENTRE && \
        p->vm.cpu.y == 63u - OS9_JOY_CENTRE)
    w->scf.kysns_bits = OS9_KYSNS_LEFT | OS9_KYSNS_UP | OS9_KYSNS_CTRL;
    CHECK(JOY_NONE(), "the arrows and Ctrl are not a stick");
    w->scf.kysns_bits = OS9_KYSNS_RIGHT | OS9_KYSNS_DOWN | OS9_KYSNS_SHIFT;
    CHECK(JOY_NONE(), "nor are the arrows and Shift");
    wm.mouse.btn_a = wm.mouse.btn_b = 0u;

    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MOUSE_TOGGLE, 0u) && os9_win_mouse_is_enabled(&wm), "on");
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(status, "which the status bar shows");
    w->scf.kysns_bits = OS9_KYSNS_LEFT | OS9_KYSNS_DOWN | OS9_KYSNS_CTRL | OS9_KYSNS_SHIFT;
    CHECK(JOY_NONE(), "the pointer is not a stick");
    (void)os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MOUSE_BTN_A_DN, 0u);
    CHECK(JOY_NONE() && wm.mouse.btn_a == 1u, "button A is the mouse's alone");
    (void)os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MOUSE_BTN_B_DN, 0u);
    (void)os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MOUSE_BTN_A_UP, 0u);
    CHECK(JOY_NONE() && wm.mouse.btn_b == 1u, "and button B");
    (void)os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MOUSE_BTN_B_UP, 0u);
    #undef JOY_NONE

    /* 8, 1, or all the way, and no further than the screen. */
    static const struct { os9_hotkey_t hk; uint8_t step; uint16_t x, y; } k_moves[] = {
        { OS9_HOTKEY_MOUSE_LEFT,  OS9_MOUSE_STEP, 92u,  100u },
        { OS9_HOTKEY_MOUSE_UP,    OS9_MOUSE_STEP, 92u,  92u  },
        { OS9_HOTKEY_MOUSE_RIGHT, OS9_MOUSE_FINE, 93u,  92u  },
        { OS9_HOTKEY_MOUSE_DOWN,  OS9_MOUSE_FINE, 93u,  93u  },
        { OS9_HOTKEY_MOUSE_LEFT,  OS9_MOUSE_FINE, 92u,  93u  },
        { OS9_HOTKEY_MOUSE_UP,    OS9_MOUSE_FINE, 92u,  92u  },
        { OS9_HOTKEY_MOUSE_RIGHT, OS9_MOUSE_STEP, 100u, 92u  },
        { OS9_HOTKEY_MOUSE_DOWN,  OS9_MOUSE_STEP, 100u, 100u },
        { OS9_HOTKEY_MOUSE_RIGHT, OS9_MOUSE_EDGE, 639u, 100u },
        { OS9_HOTKEY_MOUSE_DOWN,  OS9_MOUSE_EDGE, 639u, 191u },
        { OS9_HOTKEY_MOUSE_RIGHT, OS9_MOUSE_STEP, 639u, 191u },
        { OS9_HOTKEY_MOUSE_LEFT,  OS9_MOUSE_EDGE, 0u,   191u },
        { OS9_HOTKEY_MOUSE_UP,    OS9_MOUSE_EDGE, 0u,   0u   },
        { OS9_HOTKEY_MOUSE_UP,    OS9_MOUSE_FINE, 0u,   0u   },
    };
    wm.mouse.x = wm.mouse.y = 100u;
    for (unsigned i = 0; i < sizeof(k_moves) / sizeof(k_moves[0]); i++) {
        (void)os9_win_mouse_hotkey(&wm, k_moves[i].hk, k_moves[i].step);
        CHECK(wm.mouse.x == k_moves[i].x && wm.mouse.y == k_moves[i].y,
              "move %u went to %u, %u", i, wm.mouse.x, wm.mouse.y);
    }
    CHECK(!os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MENU, 0u), "another hotkey is not its");

    /* Each window has its own, and a new one starts as the one displayed is. */
    (void)os9_win_select(&wm, 0u);
    CHECK(!os9_win_mouse_is_enabled(&wm), "/term was there before");
    win_send(os9_win_get(&wm, 2u), k_gfx, 10u);
    (void)os9_win_select(&wm, 2u);
    CHECK(!os9_win_mouse_is_enabled(&wm), "/w2 is as /term was");
    (void)os9_win_select(&wm, 1u);
    CHECK(os9_win_mouse_is_enabled(&wm), "/w1 still has it");
    win_send(os9_win_get(&wm, 3u), k_gfx, 10u);
    (void)os9_win_select(&wm, 3u);
    CHECK(os9_win_mouse_is_enabled(&wm), "/w3 is as /w1 is");

    /* Off lets go of the buttons, here and nowhere else. */
    (void)os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MOUSE_BTN_A_DN, 0u);
    (void)os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MOUSE_BTN_B_DN, 0u);
    (void)os9_win_mouse_hotkey(&wm, OS9_HOTKEY_MOUSE_TOGGLE, 0u);
    CHECK(!os9_win_mouse_is_enabled(&wm) && wm.mouse.btn_a == 0u && wm.mouse.btn_b == 0u, "off");
    (void)os9_win_select(&wm, 1u);
    CHECK(os9_win_mouse_is_enabled(&wm), "not in /w1");
    CHECK(lock_check_end() == 0u, "the lock was not held as it has to be");
    return 0;
}

/* Characters of `row` in the window displayed that show anything but background. */
static unsigned shown_cells(os9_win_mgr_t *wm, const os9_win_t *w, unsigned row) {
    uint16_t line[OS9_PANEL_W];
    uint8_t  lit[OS9_TEXT_MAX_COLS] = { 0 };
    unsigned gw = w->text.font->width, gh = w->text.font->height, n = 0u;
    for (unsigned y = 0; y < gh; y++) {
        unsigned top = (OS9_PANEL_H - w->text.rows * gh) / 2u;
        os9_win_render_panel_scanline(wm, NULL, (uint16_t)(top + row * gh + y), line);
        for (unsigned x = 0; x < w->text.cols * gw; x++) {
            if (line[x] != w->scr->text.palette[w->text.bg]) lit[x / gw] = 1u;
        }
    }
    for (unsigned c = 0; c < w->text.cols; c++) n += lit[c];
    return n;
}

/* Blinking text goes and comes back at the GIME's rate, and only its rows are drawn. */
static int test_text_blink(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    bool is_text, full, status;

    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    os9_win_set_status_bar(&wm, false);
    os9_win_t *w = os9_win_get(&wm, 1u), *o = os9_win_get(&wm, 2u);
    win_send(w, (const uint8_t[]){ 0x1B, 0x20, 2, 0, 0, 80, 24, 2, 0, 0, 0x1B, 0x21, 0x05, 0x20 }, 14u);
    /* Row 3: "AB" blinks, underlined, and "C" does not. Row 4: "D". Row 20: "E" blinks. */
    win_send(w, (const uint8_t[]){ 0x02, 0x20, 0x23, 0x1F, 0x24, 0x1F, 0x22, 'A', 'B', 0x1F, 0x23,
                                   0x1F, 0x25, 'C', 0x0D, 0x0A, 'D' }, 17u);
    win_send(w, (const uint8_t[]){ 0x02, 0x20, 0x34, 0x1F, 0x24, 'E' }, 6u);

    os9_win_blink_tick(&wm, 0u);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(shown_cells(&wm, w, 3u) == 3u && shown_cells(&wm, w, 20u) == 1u, "all of it shows at first");
    os9_win_blink_tick(&wm, 146000u);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) == 0u, "nothing changes for 146 ms");

    os9_win_blink_tick(&wm, 147000u);
    uint32_t mask = os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(is_text && !full && mask == ((1u << 3) | (1u << 20)), "rows 3 and 20 change (0x%08X)", (unsigned)mask);
    CHECK(shown_cells(&wm, w, 3u) == 1u, "\"AB\" and its underline are hidden, and \"C\" is not");
    CHECK(shown_cells(&wm, w, 4u) == 1u && shown_cells(&wm, w, 20u) == 0u, "\"D\" stays and \"E\" goes");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) == 0u, "and only once");

    /* The cursor is still seen on a hidden character. */
    win_send(w, (const uint8_t[]){ 0x02, 0x20, 0x34, 0x05, 0x21 }, 5u);
    CHECK(shown_cells(&wm, w, 20u) == 1u, "the cursor does not blink");
    win_send(w, (const uint8_t[]){ 0x05, 0x20 }, 2u);

    /* A window selected later is at the same point as any other. */
    win_send(o, (const uint8_t[]){ 0x1B, 0x20, 2, 0, 0, 80, 24, 2, 0, 0, 0x05, 0x20, 0x1F, 0x24, 'F',
                                   0x1B, 0x21 }, 17u);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(full && shown_cells(&wm, o, 0u) == 0u, "\"F\" is hidden as well");
    os9_win_blink_tick(&wm, 294000u);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) == 1u, "and comes back");
    win_send(w, (const uint8_t[]){ 0x1B, 0x21 }, 2u);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(shown_cells(&wm, w, 3u) == 3u, "as \"AB\" does, though not displayed at the time");
    return 0;
}

/* The text cursor on the panel (where it is and how big, test_gfx_oracle checks
 * against NitrOS-9): what it turns over, and which bands are drawn for it. */
static int test_gfx_cursor(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    uint16_t line[OS9_PANEL_W];
    bool     is_text, full, status;
    os9_gfx_cursor_t cur;

    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    os9_win_t *w = os9_win_get(&wm, 1u), *o = os9_win_get(&wm, 2u);
    win_send(w, (const uint8_t[]){ 0x1B, 0x20, 6, 0, 0, 40, 24, 2, 1, 3, 0x1B, 0x21 }, 12u);
    const uint16_t *pal = w->scr->text.palette;
    const uint16_t  y0  = w->gfx.y_offset;

    win_send(w, (const uint8_t[]){ 0x02, 0x22, 0x23 }, 3u); /* column 2, row 3 */
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    for (unsigned y = 23u; y <= 32u; y++) {
        bool in = y >= 24u && y < 32u;
        os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + y), line);
        CHECK(line[16] == pal[in ? 2 : 1] && line[23] == pal[in ? 2 : 1] && line[15] == pal[1] &&
              line[24] == pal[1], "line %u of a cursor on colour 1", y);
    }
    CHECK(os9_gfx_get_pixel(&w->gfx, 16, 24) == 1u, "the window is as it was");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &status) == 0u, "nothing to draw again");

    /* Moving it, or turning it off, draws where it was as well as where it is. */
    uint32_t was = (1u << ((y0 + 24u) >> 4)) | (1u << ((y0 + 31u) >> 4));
    uint32_t to  = (1u << ((y0 + 160u) >> 4)) | (1u << ((y0 + 167u) >> 4));
    win_send(w, (const uint8_t[]){ 0x02, 0x22, 0x34 }, 3u);
    uint32_t mask = os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(!full && mask == (was | to), "a move drew bands 0x%05X", (unsigned)mask);
    win_send(w, (const uint8_t[]){ 0x05, 0x20 }, 2u);
    mask = os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(mask == to, "and off, 0x%05X", (unsigned)mask);
    CHECK(!os9_win_gfx_cursor(&wm, &cur), "it is off");
    win_send(w, (const uint8_t[]){ 0x05, 0x21 }, 2u);
    mask = os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(mask == to && os9_win_gfx_cursor(&wm, &cur), "and on, 0x%05X", (unsigned)mask);

    /* The pointer turns it back over, whichever of the two is further left. */
    static const uint8_t k_bar[] = { 0x1B, 0x2B, 0xCA, 1, 5, 0, 8, 0, 1, 0, 1, 0xFF,
                                     0x1B, 0x39, 0xCA, 1, 0x1B, 0x4E, 0, 12, 0, 160 };
    win_send(w, k_bar, sizeof(k_bar));
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 160u), line);
    CHECK(line[11] == pal[1] && line[12] == pal[0] && line[15] == pal[0] && line[16] == pal[3] &&
          line[19] == pal[3] && line[20] == pal[2] && line[23] == pal[2] && line[24] == pal[1],
          "the pointer over the cursor");
    win_send(w, (const uint8_t[]){ 0x1B, 0x4E, 0, 20, 0, 160 }, 6u);
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 160u), line);
    CHECK(line[16] == pal[2] && line[20] == pal[3] && line[24] == pal[0] && line[28] == pal[1],
          "and to its right");

    /* Not while a menu is down, nor on a direct screen. */
    wm.mv_dd.active = true;
    wm.mv_dd.win_id = 1u;
    CHECK(!os9_win_gfx_cursor(&wm, &cur), "none with a menu down");
    wm.mv_dd.active = false;
    w->ascrns[0].in_use = true;
    w->ascrn_active     = 1u;
    CHECK(!os9_win_gfx_cursor(&wm, &cur), "none on a direct screen");
    w->ascrn_active     = 0u;
    w->ascrns[0].in_use = false;

    /* 640 wide, it is half as wide on the panel; and DWSet turns it on again. */
    win_send(o, (const uint8_t[]){ 0x1B, 0x20, 7, 0, 0, 80, 24, 0, 1, 3, 0x05, 0x20, 0x1B, 0x24 }, 14u);
    win_send(o, (const uint8_t[]){ 0x1B, 0x20, 7, 0, 0, 80, 24, 0, 1, 3, 0x1B, 0x21, 0x20 }, 13u);
    pal = o->scr->text.palette;
    os9_win_render_panel_scanline(&wm, NULL, o->gfx.y_offset, line);
    CHECK(line[3] == pal[1] && line[4] == pal[2] && line[7] == pal[2] && line[8] == pal[1], "at 640");

    /* Our own types: every bit of the pixel, and a cell 10 lines high. */
    win_send(o, (const uint8_t[]){ 0x1B, 0x24, 0x1B, 0x20, 21, 0, 0, 40, 31, 15, 0, 0, 0x1B, 0x21 }, 14u);
    os9_win_render_panel_scanline(&wm, NULL, o->gfx.y_offset, line);
    CHECK(line[0] == o->scr->pal256[255] && line[7] == o->scr->pal256[255] &&
          line[8] == o->scr->pal256[0], "in 256 colours");
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(o->gfx.y_offset + 9u), line);
    CHECK(line[0] == o->scr->pal256[255], "10 lines high");

    /* In a text window, all of a cell. */
    os9_win_set_status_bar(&wm, false);
    win_send(o, (const uint8_t[]){ 0x1B, 0x24, 0x1B, 0x20, 1, 0, 0, 40, 24, 2, 0, 0, 0x1B, 0x21, 0x20 }, 15u);
    pal = o->scr->text.palette;
    for (unsigned y = 0; y < 11u; y++) {
        os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(40u + y), line);
        CHECK(line[7] == pal[0] && line[8] == pal[(y < 10u) ? 2 : 0] &&
              line[15] == pal[(y < 10u) ? 2 : 0] && line[16] == pal[0], "line %u in text", y);
    }
    CHECK(lock_check_end() == 0u, "the lock was not held as it has to be");
    return 0;
}

/* What is 640 wide by the panel's red, green and blue stripes. */
static int test_subpixel(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static uint8_t       wide[OS9_WIDE_W];
    static uint16_t      line[OS9_PANEL_W], other[OS9_PANEL_W];

    /* The filter as it is defined: 960 stripes over the 640 pixels, each of one colour. */
    uint32_t seed = 12345u;
    unsigned off  = 0u;
    for (unsigned trial = 0; trial < 40u; trial++) {
        static unsigned in[3][960];
        uint16_t        pal[16];
        for (unsigned i = 0; i < 16u; i++) {
            seed   = seed * 1103515245u + 12345u;
            pal[i] = (uint16_t)(seed >> 16);
        }
        for (unsigned i = 0; i < OS9_WIDE_W; i++) {
            seed    = seed * 1103515245u + 12345u;
            wide[i] = (uint8_t)((seed >> 16) & ((trial & 1u) ? 15u : 1u));
        }
        for (unsigned i = 0; i < 960u; i++) {
            uint16_t a = pal[wide[i / 3u * 2u + (i % 3u) / 2u]], b = pal[wide[i / 3u * 2u + (i % 3u + 1u) / 2u]];
            in[0][i] = (a >> 11) + (b >> 11);
            in[1][i] = ((a >> 5) & 63u) + ((b >> 5) & 63u);
            in[2][i] = (a & 31u) + (b & 31u);
        }
        os9_gfx_subpixel_row(wide, pal, line);
        for (unsigned x = 1; x + 1u < OS9_PANEL_W; x++) {
            unsigned v[3];
            for (unsigned c = 0; c < 3u; c++) {
                const unsigned *m = &in[c][3u * x + c];
                v[c] = (m[-2] + 2u * m[-1] + 3u * m[0] + 2u * m[1] + m[2] + 9u) / 18u;
            }
            off += line[x] != (uint16_t)((v[0] << 11) | (v[1] << 5) | v[2]);
        }
    }
    CHECK(off == 0u, "%u pixels are not what the filter makes", off);

    /* Lines at the ends of the panel go on as they are; a colour stays that colour. */
    const uint16_t k_pal[16] = { 0x1234u, 0xFFFFu };
    memset(wide, 0, sizeof(wide));
    os9_gfx_subpixel_row(wide, k_pal, line);
    CHECK(line[0] == 0x1234u && line[160] == 0x1234u && line[319] == 0x1234u, "one colour");
    memset(&wide[638], 1, 2u);
    os9_gfx_subpixel_row(wide, k_pal, line);
    CHECK((line[319] & 0x1Fu) == 0x1Fu && line[317] == 0x1234u, "the right-hand end");
    wide[0] = wide[1] = 1u;
    os9_gfx_subpixel_row(wide, k_pal, line);
    CHECK((line[0] >> 11) == 0x1Fu && line[2] == 0x1234u, "the left-hand end");

    /* A graphics window: the pointer and the cursor are in the line before it is filtered. */
    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    os9_win_t *w = os9_win_get(&wm, 1u), *o = os9_win_get(&wm, 2u);
    win_send(w, (const uint8_t[]){ 0x1B, 0x20, 7, 0, 0, 80, 24, 2, 0, 0, 0x1B, 0x21 }, 12u);
    const uint16_t y0 = w->gfx.y_offset;
    static const uint8_t k_ptr[] = { 0x1B, 0x2B, 0xCA, 1, 5, 0, 8, 0, 1, 0, 1, 0xFF,
                                     0x1B, 0x39, 0xCA, 1, 0x1B, 0x4E, 0, 101, 0, 3 };
    win_send(w, k_ptr, sizeof(k_ptr));
    bool is_text, full, status;
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    os9_win_set_subpixel(&wm, true);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(full, "another view draws it all again");
    os9_win_set_subpixel(&wm, true);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
    CHECK(!full, "the same one does not");
    memset(wide, 0, sizeof(wide));
    memset(wide, 3, 8u);          /* the cursor, at the top left */
    memset(&wide[101], 1, 8u);    /* and the pointer */
    os9_gfx_subpixel_row(wide, w->scr->text.palette, other);
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 3u), line);
    CHECK(memcmp(line, other, sizeof(line)) == 0, "a line of 640x192 in 4 colours");
    win_send(w, (const uint8_t[]){ 0x1B, 0x4E, 2, 124, 0, 3 }, 6u); /* half off the right */
    memset(&wide[101], 0, 8u);
    memset(&wide[636], 1, 4u);
    os9_gfx_subpixel_row(wide, w->scr->text.palette, other);
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 3u), line);
    CHECK(memcmp(line, other, sizeof(line)) == 0, "the pointer half off");
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(y0 + 192u), line);
    CHECK(line[9] == w->scr->border_rgb565, "the border below");

    /* Screens a program maps itself. */
    w->ascrns[0] = (os9_ascrn_t){ .in_use = true, .type = OS9_ASCRN_640_2, .pixels = ram };
    w->ascrn_active = 1u;
    w->scr->ascrn_pal[0] = 0x0000u;
    w->scr->ascrn_pal[1] = 0xFFFFu;
    memset(ram, 0, 4u * 160u);
    ram[80u + 10u] = 0x40u; /* line 1, pixel 81 */
    ram[2u * 160u] = 0x10u; /* line 2 at 4 colours, pixel 1 */
    memset(wide, 0, sizeof(wide));
    wide[81] = 1u;
    os9_gfx_subpixel_row(wide, w->scr->ascrn_pal, other);
    os9_win_render_panel_scanline(&wm, NULL, 65u, line);
    CHECK(memcmp(line, other, sizeof(line)) == 0, "a mapped screen of 2 colours");
    w->ascrns[0].type = OS9_ASCRN_640_4;
    memset(wide, 0, sizeof(wide));
    wide[1] = 1u;
    os9_gfx_subpixel_row(wide, w->scr->ascrn_pal, other);
    os9_win_render_panel_scanline(&wm, NULL, 66u, line);
    CHECK(memcmp(line, other, sizeof(line)) == 0, "and of 4");
    w->ascrns[0].in_use = false;
    w->ascrn_active     = 0u;

    /* 80 columns are in the 8x10 font, with its cursor, underline and blink. */
    win_send(o, (const uint8_t[]){ 0x1B, 0x20, 2, 0, 0, 80, 24, 2, 0, 0, 0x1B, 0x21,
                                   'A', 0x1F, 0x22, 'B', 0x1F, 0x23, 0x1F, 0x24, 'C' }, 21u);
    unsigned top = (OS9_PANEL_H - 240u) / 2u;
    for (unsigned y = 0; y < 10u; y++) {
        for (unsigned hidden = 0; hidden < 2u; hidden++) {
            os9_win_blink_tick(&wm, hidden * OS9_BLINK_US);
            (void)os9_win_consume_dirty(&wm, &is_text, &full, &status);
            memset(wide, 0, sizeof(wide));
            for (unsigned x = 0; x < 32u; x++) {
                uint8_t bits = (x < 24u) ? os9_font_8x10.glyphs[(unsigned)"ABC"[x / 8u] * 10u + y] : 0xFFu;
                bits |= (uint8_t)(bits >> 1); /* bold */
                if (x / 8u == 1u && y == 8u) bits = 0xFFu;
                if (x / 8u == 2u && hidden != 0u) bits = 0u;
                wide[x] = ((bits << (x % 8u)) & 0x80u) ? 2u : 0u;
            }
            os9_gfx_subpixel_row(wide, o->scr->text.palette, other);
            os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(top + y), line);
            CHECK(memcmp(line, other, sizeof(line)) == 0, "line %u of 80 columns", y);
        }
    }

    /* What is 320 wide is as it was. */
    win_send(o, (const uint8_t[]){ 0x1B, 0x24, 0x1B, 0x20, 6, 0, 0, 40, 24, 2, 0, 0, 'A' }, 13u);
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(o->gfx.y_offset + 3u), line);
    os9_win_set_subpixel(&wm, false);
    os9_win_render_panel_scanline(&wm, NULL, (uint16_t)(o->gfx.y_offset + 3u), other);
    CHECK(memcmp(line, other, sizeof(line)) == 0, "320 wide");
    return 0;
}

/* A redraw of a text window is of one moment, whatever is printed meanwhile. */
static bool s_still_moving;
static void done_moving(void *ctx) { /* the other core, done by the second try */
    os9_cfb_screen_t *scr = ctx;
    if (s_still_moving) s_still_moving = false;
    else                scr->moves &= ~1u;
}

static int test_freeze(void) {
    static os9_win_mgr_t wm;
    static os9_mem_t     mem;
    os9_mem_init(&mem, NULL, 0u);
    os9_win_mgr_init(&wm, &mem, NULL, OS9_STY_PC_53X32);
    os9_win_t *w = os9_win_get(&wm, 0u);
    bool text, full, st;
    for (unsigned r = 0; r < w->text.rows; r++) win_send(w, (const uint8_t[]){ 'A', 13, 10 }, 3u);
    (void)os9_win_consume_dirty(&wm, &text, &full, &st);
    CHECK(text && os9_win_freeze(&wm) == 0u && wm.frozen, "nothing changed in between");
    uint32_t was = fnv1a_panel(&wm, NULL);

    win_send(w, (const uint8_t[]){ 'B', 13, 10, 'C', 13, 10, 'D' }, 7u);
    CHECK(fnv1a_panel(&wm, NULL) == was, "the redraw goes on as it was");
    os9_win_thaw(&wm);
    CHECK(fnv1a_panel(&wm, NULL) != was, "and the next is of now");
    uint32_t rows = os9_win_consume_dirty(&wm, &text, &full, &st);
    CHECK(rows == (uint32_t)(((uint64_t)1u << w->text.rows) - 1u), "which draws every row");

    /* Printed after its rows were taken: in the copy, so to be drawn with it, and the
     * next time too. */
    win_send(w, (const uint8_t[]){ 1, 'E' }, 2u);
    CHECK((os9_win_freeze(&wm) & 1u) != 0u, "a row changed in between");
    CHECK((os9_win_consume_dirty(&wm, &text, &full, &st) & 1u) != 0u, "it stays marked");

    /* No copy while rows move: it waits, and counts each kind of move. */
    static os9_cfb_screen_t copy;
    uint32_t moves = w->scr->text.moves;
    win_send(w, (const uint8_t[]){ 0x1F, 0x30, 0x1F, 0x31, 2, 0x20, 0x20 + 30, 10, 10 }, 9u);
    CHECK(w->scr->text.moves >= moves + 6u && (w->scr->text.moves & 1u) == 0u, "moves %u to %u",
          (unsigned)moves, (unsigned)w->scr->text.moves);
    w->scr->text.moves |= 1u;
    CHECK(!os9_cfb_snapshot(&w->scr->text, &copy), "none in the middle of a move");
    s_still_moving = true;
    os9_win_mgr_set_lock(&wm, done_moving, NULL, &w->scr->text);
    (void)os9_win_freeze(&wm);
    CHECK(wm.frozen && !s_still_moving && (wm.frozen_scr.moves & 1u) == 0u, "it tries again");
    os9_win_mgr_set_lock(&wm, NULL, NULL, NULL);
    was = fnv1a_panel(&wm, NULL);

    /* By sub-pixel too. */
    os9_win_set_subpixel(&wm, true);
    win_send(w, (const uint8_t[]){ 0x1B, 0x24, 0x1B, 0x20, 19, 0, 0, 80, 31, 15, 0, 0, 'F' }, 13u);
    (void)os9_win_freeze(&wm);
    was = fnv1a_panel(&wm, NULL);
    win_send(w, (const uint8_t[]){ 'G' }, 1u);
    CHECK(wm.frozen && fnv1a_panel(&wm, NULL) == was, "the copy by sub-pixel");
    win_send(w, (const uint8_t[]){ 0x1B, 0x31, 0, 0x24 }, 4u);
    CHECK(fnv1a_panel(&wm, NULL) == was, "in the copy's colours");

    /* The copy is of one window. */
    win_send(os9_win_get(&wm, 1u), (const uint8_t[]){ 0x1B, 0x20, 2, 0, 0, 80, 24, 2, 0, 0, 'Z' }, 11u);
    (void)os9_win_select(&wm, 1u);
    CHECK(fnv1a_panel(&wm, NULL) != was, "another window is not drawn from it");
    (void)os9_win_select(&wm, 0u);
    w->scr->text.moves |= 1u;
    (void)os9_win_freeze(&wm);
    CHECK(!wm.frozen, "a move that never ends does not hold up the screen");
    return 0;
}

/* ---- Get/Put buffers: which a program may use, and for how long ------- */

static int test_gp_rules(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    os9_win_t *t = os9_win_get(&wm, 0u), *g = os9_win_get(&wm, 1u);
    win_send(g, (const uint8_t[]){ 0x1B, 0x20, 6, 0, 0, 40, 24, 2, 1, 3, 0x1B, 0x21 }, 12u);
    win_send(g, (const uint8_t[]){ 0x1B, 0x29, 20, 1, 0, 64, 0x1B, 0x29, 20, 2, 0, 64 }, 12u);

    /* An overlay's saved text is in group $FF. No command reaches that (test_gfx_oracle's
     * gpbufs has NitrOS-9's errors), so nothing can put a smaller buffer there for OWEnd to read past the end of. */
    win_send(t, (const uint8_t *)"under", 5u);
    win_send(t, (const uint8_t[]){ 0x1B, 0x22, 1, 0, 0, 20, 5, 15, 0, 'o', 'v' }, 11u);
    const os9_win_overlay_t *ov = os9_win_overlay(t, 0u);
    CHECK(os9_gp_find(&wm.gp, ov->save_grp, ov->save_buf) != NULL, "what is under it is saved");
    const uint8_t own = ov->save_buf;
    static const uint8_t k_grps[] = { 0u, 0xFFu };
    for (unsigned i = 0; i < sizeof(k_grps); i++) {
        const uint8_t grp = k_grps[i];
        CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x29, grp, own, 0, 1 }, 6u) == OS9_E_BADBUF,
              "DefGPB in group %u", grp);
        CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x2A, grp, own }, 4u) == OS9_E_BADBUF &&
              send_err(g, (const uint8_t[]){ 0x1B, 0x2A, grp, 0 }, 4u) == OS9_E_BADBUF,
              "KillBuf in group %u", grp);
        CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x2B, grp, own, 5, 0, 255, 0, 1, 0, 32 }, 11u) ==
              OS9_E_BADBUF, "GPLoad in group %u", grp);
        CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x2C, grp, own, 0, 0, 0, 0, 0, 8, 0, 1 }, 12u) ==
              OS9_E_BADBUF, "GetBlk in group %u", grp);
        CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x2D, grp, own, 0, 0, 0, 0 }, 8u) == OS9_E_BADBUF,
              "PutBlk in group %u", grp);
        CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x2E, grp, own }, 4u) ==
              (grp == 0u ? OS9_E_OK : OS9_E_BADBUF), "PSet in group %u", grp);
        os9_proc_t *q = &k.procs[1];
        q->vm.cpu.x = (uint16_t)((unsigned)grp << 8 | own);
        q->vm.cpu.y = 1u;
        CHECK(os9_win_setstt(g, q, OS9_SS_MPGPB, &k) == OS9_E_BADBUF, "SS.MpGPB in group %u", grp);
    }
    win_send(g, (const uint8_t[]){ 0x1B, 0x39, 20, 1, 0x1B, 0x39, 0xFF, own }, 8u);
    CHECK(g->gc_grp == 20u, "GCSet in group $FF");
    win_send(g, (const uint8_t[]){ 0x1B, 0x39, 0, 0 }, 4u);
    win_send(t, (const uint8_t[]){ 0x1B, 0x23 }, 2u);
    CHECK(memcmp(t->scr->text.ch[0], "under", 5u) == 0, "OWEnd puts it back");
    /* $FE and $FD are a program's, as any other. */
    win_send(g, (const uint8_t[]){ 0x1B, 0x29, 0xFE, 1, 0, 1, 0x1B, 0x29, 0xFD, 1, 0, 1,
                                   0x1B, 0x2A, 0xFE, 0, 0x1B, 0x2A, 0xFD, 1 }, 20u);

    /* KillBuf: a buffer, or a group for buffer 0, and an error if there was none. */
    CHECK(os9_gp_find(&wm.gp, 20u, 1u) != NULL && os9_gp_find(&wm.gp, 20u, 2u) != NULL,
          "killing group 0 kills nothing");
    CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x2A, 20, 9 }, 4u) == OS9_E_BADBUF, "no such buffer");
    CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x2A, 20, 0 }, 4u) == OS9_E_OK &&
          os9_gp_find(&wm.gp, 20u, 1u) == NULL && os9_gp_find(&wm.gp, 20u, 2u) == NULL, "a group");
    CHECK(send_err(g, (const uint8_t[]){ 0x1B, 0x2A, 20, 0 }, 4u) == OS9_E_BADBUF, "gone already");

    /* A buffer killed in the middle of its GPLoad: the rest is for no other, though
     * the next has its place, and is not text either. */
    win_send(g, (const uint8_t[]){ 0x1B, 0x2B, 20, 1, 6, 0, 16, 0, 4, 0, 16, 1, 2, 3, 4 }, 15u);
    win_send(t, (const uint8_t[]){ 0x1B, 0x2A, 20, 1, 0x1B, 0x29, 21, 1, 0, 16 }, 10u);
    const os9_gp_buf_t *b = os9_gp_find(&wm.gp, 21u, 1u);
    CHECK(b != NULL && b == g->gpload_buf, "the next one has its place");
    for (unsigned i = 0; i < 12u; i++) win_send(g, (const uint8_t[]){ 0xEE }, 1u);
    unsigned wrong = 0u;
    for (unsigned i = 0; b != NULL && i < 16u; i++) wrong += b->data[i] != 0u;
    CHECK(wrong == 0u, "%u bytes of another buffer overwritten", wrong);
    CHECK(g->gfx_px == 0u && g->esc_state == 0u, "the load ends where it should");
    win_send(t, (const uint8_t[]){ 0x1B, 0x2A, 21, 1 }, 4u);

    /* A buffer killed while a process has it mapped: its block is nobody else's until
     * the process goes, and is free then. Mapping twice, or unmapping, counts right. */
    const uint16_t free0 = k.mem.free_blocks;
    os9_proc_t *p = &k.procs[0];
    memset(p, 0, sizeof(*p));
    os9_vm_init(&p->vm, OS9_VM_CPU_6309_NAT);
    p->pid   = 1u;
    p->state = OS9_PROC_READY;
    for (unsigned round = 0; round < 2u; round++) {
        win_send(t, (const uint8_t[]){ 0x1B, 0x29, 22, 1, 0x40, 0 }, 6u); /* two blocks */
        for (unsigned n = 0; n < 2u; n++) {
            p->vm.cpu.x = 0x1601u;
            p->vm.cpu.y = 1u;
            CHECK(os9_win_setstt(t, p, OS9_SS_MPGPB, &k) == OS9_E_OK, "map it");
        }
        if (round == 0u) {
            p->vm.cpu.x = 0x1601u;
            p->vm.cpu.y = 0u;
            CHECK(os9_win_setstt(t, p, OS9_SS_MPGPB, &k) == OS9_E_OK && p->held_slots == 0u, "unmap it");
        }
        const uint16_t at = p->vm.cpu.x, held = k.mem.free_blocks;
        win_send(t, (const uint8_t[]){ 0x1B, 0x2A, 22, 1 }, 4u);
        if (round == 0u) {
            CHECK(k.mem.free_blocks == free0, "unmapped, then killed: free");
            continue;
        }
        CHECK(k.mem.free_blocks == held, "killed while mapped: not free");
        const uint16_t other = os9_mem_alloc(&k.mem, OS9_BLK_RAM_IN_USE, true);
        CHECK(os9_vm_write8(&p->vm, at, 0xA5u) && *os9_mem_ptr(&k.mem, other) == 0u,
              "the process writes to another's memory");
        os9_mem_release(&k.mem, other);
    }
    CHECK(os9_kernel_send_signal(&k, 1u, OS9_S_KILL) == OS9_E_OK, "kill the process");
    for (unsigned i = 0; i < 4u; i++) (void)os9_kernel_step(&k, 1000u);
    CHECK(k.mem.free_blocks == free0 && p->held_slots == 0u, "%u blocks free, not %u",
          k.mem.free_blocks, free0);
    CHECK(lock_check_end() == 0u, "the lock was not held as it has to be");
    return 0;
}

/* A pointer's picture may be far wider than the screen, and lines are drawn with the lock
 * held: one is to cost no more than the pixels on it. */
static int test_wide_pointer(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static const uint8_t k_hdr[] = { 0x1B, 0x2B, 20, 1, 5, 0xFF, 0xFF, 0, 1, 0x20, 0 };
    static uint8_t       wide[OS9_WIDE_W], plain[OS9_WIDE_W];
    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    os9_win_t *w = os9_win_get(&wm, 1u);
    win_send(w, (const uint8_t[]){ 0x1B, 0x20, 5, 0, 0, 80, 24, 1, 0, 0, 0x1B, 0x21 }, 12u);
    win_send(w, k_hdr, sizeof(k_hdr));
    for (unsigned i = 0; i < 0x2000u; i++) win_send(w, (const uint8_t[]){ 0xFF }, 1u);
    win_send(w, (const uint8_t[]){ 0x1B, 0x39, 20, 1, 0x1B, 0x4E, 0, 100, 0, 3 }, 10u);
    os9_gfx_pointer_t ptr;
    CHECK(os9_win_pointer(&wm, &ptr) && ptr.pic.width == 0xFFFFu, "a picture 65535 wide");

    const uint16_t y0 = w->gfx.y_offset;
    CHECK(os9_gfx_wide_line(&w->gfx, NULL, NULL, (uint16_t)(y0 + 3u), plain) &&
          os9_gfx_wide_line(&w->gfx, NULL, &ptr, (uint16_t)(y0 + 3u), wide), "a line");
    unsigned wrong = 0u;
    for (unsigned x = 0; x < OS9_WIDE_W; x++) wrong += wide[x] != (plain[x] ^ (x >= 100u));
    CHECK(wrong == 0u, "the pointer's own line: %u pixels wrong", wrong);

    /* On any other line it costs nothing. The best of several, as others use the CPU. */
    clock_t took[2] = { 0, 0 };
    for (unsigned n = 0; n < 20u; n++) {
        clock_t from = clock();
        for (unsigned i = 0; i < 2000u; i++) {
            (void)os9_gfx_wide_line(&w->gfx, NULL, (n & 1u) ? &ptr : NULL, (uint16_t)(y0 + 10u), wide);
        }
        clock_t t = clock() - from;
        if (n < 2u || t < took[n & 1u]) took[n & 1u] = t;
    }
    CHECK(took[1] < 2 * took[0], "a line off the pointer takes %ld, not %ld", (long)took[1],
          (long)took[0]);
    return 0;
}

/* ---- Two cores -------------------------------------------------------- */

#define RACE_TIMES 20000u

static os9_win_mgr_t s_race;
static uint32_t      s_race_seen[32]; /* how often the display took each row or band */
static uint32_t      s_race_passes;
static bool          s_race_stop;

/* Core 1: take what is to be drawn, for ever. */
static void *race_display(void *arg) {
    (void)arg;
    while (!__atomic_load_n(&s_race_stop, __ATOMIC_ACQUIRE)) {
        bool text, full, st;
        uint32_t mask = os9_win_consume_dirty(&s_race, &text, &full, &st);
        for (unsigned i = 0; i < 32u; i++) {
            if ((mask >> i) & 1u) (void)__atomic_fetch_add(&s_race_seen[i], 1u, __ATOMIC_RELEASE);
        }
        (void)__atomic_fetch_add(&s_race_passes, 1u, __ATOMIC_RELEASE);
    }
    return NULL;
}

/* Core 0: put something in each place in turn, and wait for it to be taken. If it has not
 * been in three passes, it never will be. Returns how many were lost. */
static unsigned race_draw(os9_win_t *w) {
    unsigned lost = 0u;
    for (unsigned n = 0; n < RACE_TIMES; n++) {
        const uint8_t row = (uint8_t)(n % 24u), y = (uint8_t)(row * 8u);
        unsigned bit = row;
        if (w->is_gfx) bit = (w->gfx.y_offset + y) / 16u;
        else           win_send(w, (const uint8_t[]){ 2, 0x20, (uint8_t)(0x20u + row) }, 3u);
        uint32_t *seen = &s_race_seen[bit];
        uint32_t  pass = __atomic_load_n(&s_race_passes, __ATOMIC_ACQUIRE);
        while (__atomic_load_n(&s_race_passes, __ATOMIC_ACQUIRE) - pass < 2u) sched_yield();
        for (volatile unsigned spin = n % 301u; spin != 0u; spin--) {} /* not in step */

        const uint32_t was = __atomic_load_n(seen, __ATOMIC_ACQUIRE);
        if (w->is_gfx) win_send(w, (const uint8_t[]){ 0x1B, 0x42, 0, 9, 0, y }, 6u); /* Point */
        else           win_send(w, (const uint8_t *)"x", 1u);
        pass = __atomic_load_n(&s_race_passes, __ATOMIC_ACQUIRE);
        bool late = false;
        while (__atomic_load_n(seen, __ATOMIC_ACQUIRE) == was && !late) {
            sched_yield();
            late = __atomic_load_n(&s_race_passes, __ATOMIC_ACQUIRE) - pass >= 3u;
        }
        lost += __atomic_load_n(seen, __ATOMIC_ACQUIRE) == was;
    }
    return lost;
}

static void race_lock(void *ctx)   { (void)pthread_mutex_lock(ctx); }
static void race_unlock(void *ctx) { (void)pthread_mutex_unlock(ctx); }

/* Whatever is put on a window is drawn, whenever the display takes what there is to draw. */
static int test_two_cores(void) {
    static uint8_t         ram[64u * OS9_BLOCK_SIZE];
    static os9_mem_t       mem;
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_t              display;
    os9_mem_init(&mem, ram, 64u);
    os9_win_mgr_init(&s_race, &mem, NULL, OS9_STY_PC_53X32);
    os9_win_mgr_set_lock(&s_race, race_lock, race_unlock, &lock);
    os9_win_t *t = os9_win_get(&s_race, 0u), *g = os9_win_get(&s_race, 1u);
    win_send(t, (const uint8_t[]){ 5, 0x20 }, 2u);
    CHECK(pthread_create(&display, NULL, race_display, NULL) == 0, "start the display");
    unsigned lost_t = race_draw(t);
    win_send(g, (const uint8_t[]){ 0x1B, 0x20, 6, 0, 0, 40, 24, 2, 1, 3, 0x1B, 0x21, 5, 0x20 }, 14u);
    unsigned lost_g = race_draw(g);
    __atomic_store_n(&s_race_stop, true, __ATOMIC_RELEASE);
    (void)pthread_join(display, NULL);
    CHECK(lost_t == 0u, "%u of %u rows of text never drawn", lost_t, RACE_TIMES);
    CHECK(lost_g == 0u, "%u of %u bands of graphics never drawn", lost_g, RACE_TIMES);
    return 0;
}

/* A window goes when nothing uses it: no path, and no I$Attach (iniz, wcreate). */
static int test_unused_windows(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    const uint16_t free0 = k.mem.free_blocks;
    os9_win_t *t = os9_win_get(&wm, 0u), *a = os9_win_get(&wm, 2u), *b = os9_win_get(&wm, 5u);
    os9_win_on_open(a);
    os9_win_on_open(a);
    win_send(a, (const uint8_t[]){ 0x1B, 0x20, 6, 0, 0, 40, 24, 2, 1, 3, 0x1B, 0x21 }, 12u);
    os9_win_on_open(b);
    win_send(b, (const uint8_t[]){ 0x1B, 0x20, 2, 0, 0, 80, 24, 2, 0, 0 }, 10u);
    os9_win_on_close(a);
    CHECK(a->defined && wm.active_win == 2u, "one path is left");
    os9_win_on_attach(a);
    os9_win_on_close(a);
    CHECK(a->defined, "and it is attached");
    os9_win_on_detach(a);
    CHECK(!a->defined && wm.active_win == 5u, "the next window is displayed, not %u", wm.active_win);
    os9_win_on_close(b);
    CHECK(!b->defined && wm.active_win == 0u && k.mem.free_blocks == free0, "and then /term");
    win_send(t, (const uint8_t *)"\x0cK", 2u);
    os9_win_on_open(t);
    os9_win_on_close(t);
    os9_win_on_detach(t);
    CHECK(t->defined && t->text.scr->ch[0][0] == 'K', "/term stays as it was");
    return 0;
}

/* SS.ScInf on a text window: a block with the cells in it as a GIME's, which a
 * program may map (test_gfx_oracle has what NitrOS-9 answers and does with it). */
static uint8_t *text_memory(os9_kernel_t *k, os9_win_t *w, os9_proc_t *p) {
    if (os9_win_getstt(w, p, OS9_SS_SCINF) != OS9_E_OK) return NULL;
    return os9_mem_ptr(&k->mem, p->vm.cpu.b);
}

static int test_text_memory(void) {
    static uint8_t       ram[300u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static os9_proc_t    p;
    bool is_text, full, st;

    os9_kernel_init(&k, ram, 300u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_80X32);
    os9_win_t *w = os9_win_get(&wm, 0u);
    uint16_t   idle = k.mem.free_blocks;

    /* A native window, in colours 15 on 0: the GIME has 3 bits of each. */
    const uint8_t hello[] = "Hi ^_` \x1b\x32\x0a" "A";
    win_send(w, hello, sizeof(hello) - 1u);
    uint8_t *v = text_memory(&k, w, &p);
    CHECK(v != NULL && k.mem.free_blocks == idle - 1u, "no block for a text screen");
    CHECK(p.vm.cpu.a == 1u && p.vm.cpu.x == 0u && p.vm.cpu.y == 80u && p.vm.cpu.u == 32u,
          "SS.ScInf: A=%u X=%u Y=%04X U=%04X", p.vm.cpu.a, p.vm.cpu.x, p.vm.cpu.y, p.vm.cpu.u);
    const uint8_t is[] = { 'H', 0x38, 'i', 0x38, ' ', 0x38, 0x60, 0x38, 0x7F, 0x38, 0x27, 0x38,
                           ' ', 0x38, 'A', 0x10 };
    CHECK(memcmp(v, is, sizeof(is)) == 0, "the cells are not there as a GIME's");
    CHECK(text_memory(&k, w, &p) == v && k.mem.free_blocks == idle - 1u, "asked again, it moved");

    /* Nothing is taken from it, or drawn, while nobody has it mapped. */
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    v[0] = 'h';
    os9_win_mouse_tick(&wm);
    CHECK(w->text.scr->ch[0][0] == 'H', "read with nobody writing to it");
    /* Mapped, what is written shows at the next tick, and only those rows. */
    uint16_t blk = p.vm.cpu.b;
    CHECK(os9_mem_hold(&k.mem, blk), "map it, as F$MapBlk does");
    v[5u * 160u + 4u] = 'x';                /* (2, 5) */
    v[5u * 160u + 5u] = 0xC0u | (3u << 3) | 4u;
    v[0] = 'J';                             /* its attribute left */
    v[6] = 0x5Eu;                           /* the GIME's up arrow, shown as ^ is */
    os9_win_mouse_tick(&wm);
    uint32_t rows = os9_win_consume_dirty(&wm, &is_text, &full, &st);
    CHECK(is_text && rows == ((1u << 5) | 1u), "rows $%08X redrawn", (unsigned)rows);
    const os9_cfb_screen_t *c = w->text.scr;
    CHECK(c->ch[0][0] == 'J' && c->attr[0][0] == 0x0Fu, "(0, 0) is $%02X $%02X",
          c->ch[0][0], c->attr[0][0]);
    CHECK(c->ch[0][3] == '^' && c->ch[0][4] == '_' && c->ch[0][5] == '`' &&
          c->attr[0][7] == 0x0Au, "what was not written to changed");
    CHECK(c->ch[5][2] == 'x' && c->attr[5][2] == 0x43u && c->ul[5][0] == 4u && c->bl[5][0] == 4u,
          "(2, 5) is $%02X $%02X", c->ch[5][2], c->attr[5][2]);
    os9_win_mouse_tick(&wm);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u, "unchanged, it is drawn again");
    v[4] = '!';                             /* some ticks after it was mapped */
    v[1] |= 0x80u;                          /* blinking, and its colours kept */
    os9_win_mouse_tick(&wm);
    CHECK(c->ch[0][2] == '!', "still mapped, it is read no more");
    CHECK(c->attr[0][0] == 0x0Fu && (c->bl[0][0] & 1u) != 0u, "(0, 0) is in $%02X", c->attr[0][0]);
    win_send(w, (const uint8_t *)"\x1b\x33\x0c" "B\x1b\x33\x00", 7u);
    v[8u * 2u + 1u] |= 0x80u;
    os9_win_mouse_tick(&wm);
    CHECK(c->attr[0][8] == 0xCAu, "(8, 0) is in $%02X", c->attr[0][8]);

    /* Written and let go between two ticks, it is still taken, and once. */
    v[2] = 'o';
    os9_mem_release(&k.mem, blk);
    os9_win_mouse_tick(&wm);
    CHECK(c->ch[0][1] == 'o', "what was written just before F$ClrBlk is lost");
    v[2] = 'q';
    os9_win_mouse_tick(&wm);
    CHECK(c->ch[0][1] == 'o', "still read after F$ClrBlk");
    v[2] = 'o';

    /* The driver reads a cell only after taking what was written to it. */
    CHECK(os9_mem_hold(&k.mem, blk), "map it again");
    v[5u * 160u] = 'y';
    win_send(w, (const uint8_t *)"\x02\x20\x25", 3u);
    CHECK(os9_win_getstt(w, &p, OS9_SS_CURSR) == OS9_E_OK && p.vm.cpu.a == 'y',
          "SS.Cursr read $%02X", p.vm.cpu.a);

    /* And so for what goes under an overlay. Within one, its start is as OWSet had
     * it, and is that again when one over it ends. */
    v[5u * 160u] = 'w';
    win_send(w, (const uint8_t *)"\x1b\x22\x01\x00\x04\x14\x05\x02\x03", 9u);
    win_send(w, (const uint8_t *)"\x1b\x22\x01\x01\x02\x05\x02\x02\x03\x1b\x23", 11u);
    CHECK(text_memory(&k, w, &p) == v && p.vm.cpu.x == 4u * 160u && p.vm.cpu.y == 20u &&
          p.vm.cpu.u == 0x0405u, "in an overlay X=%u Y=%04X U=%04X", p.vm.cpu.x, p.vm.cpu.y,
          p.vm.cpu.u);
    win_send(w, (const uint8_t *)"\x1b\x23", 2u);
    CHECK(c->ch[5][0] == 'w' && v[5u * 160u] == 'w', "an overlay lost what was written under it");

    /* The status bar takes the last row, and gives a blank one back. */
    v[31u * 160u] = 'z';
    os9_win_mouse_tick(&wm);
    os9_win_set_status_bar(&wm, true);
    os9_win_set_status_bar(&wm, false);
    CHECK(c->ch[31][0] == ' ' && v[31u * 160u] == ' ', "the new row is not blank in both");

    /* An end to the window leaves the program its block, until it lets go. */
    win_send(w, (const uint8_t *)"\x1b\x24", 2u);
    CHECK(w->scr->text.vram == NULL && k.mem.free_blocks == idle - 1u, "taken from the program");
    os9_mem_release(&k.mem, blk);
    CHECK(k.mem.free_blocks == idle, "the block was not given back");

    /* A window that leaves a shared screen leaves its memory to the others. */
    os9_win_t *w1 = os9_win_get(&wm, 1u), *w2 = os9_win_get(&wm, 2u);
    win_send(w1, (const uint8_t *)"\x1b\x20\x02\x00\x00\x50\x0a\x00\x01\x01\x1b\x21", 12u);
    win_send(w2, (const uint8_t *)"\x1b\x20\xff\x00\x0c\x50\x0a\x02\x00\x00", 10u);
    v = text_memory(&k, w2, &p);
    CHECK(v != NULL && p.vm.cpu.x == 12u * 160u, "its start is %u", p.vm.cpu.x);
    CHECK(text_memory(&k, w1, &p) == v && p.vm.cpu.x == 0u, "two windows, two memories");
    win_send(w2, (const uint8_t *)"two", 3u);
    CHECK(v[12u * 160u] == 't', "the second window's text is not in it");
    win_send(w2, (const uint8_t *)"\x1b\x24", 2u);
    CHECK(w2->scr != w1->scr && w2->scr->text.vram == NULL && w1->scr->text.vram == v,
          "the one that left took it");
    win_send(w1, (const uint8_t *)"one", 3u);
    CHECK(v[0] == 'o' && k.mem.free_blocks == idle - 1u, "the one that stayed has lost it");
    win_send(w1, (const uint8_t *)"\x1b\x24", 2u);
    CHECK(k.mem.free_blocks == idle, "the shared screen's block was not given back");

    /* B holds a block's number up to 255, and memory may run out. */
    static uint16_t took[300];
    unsigned n = 0u;
    while (n < 300u) {
        took[n] = os9_mem_alloc(&k.mem, OS9_BLK_RAM_IN_USE, false);
        if (took[n++] == 255u) break;
    }
    CHECK(took[n - 1u] == 255u, "blocks up to 255 not taken");
    uint16_t left = k.mem.free_blocks;
    CHECK(os9_win_getstt(w, &p, OS9_SS_SCINF) == OS9_E_NORAM && k.mem.free_blocks == left &&
          w->scr->text.vram == NULL, "a block that B cannot say");
    win_send(w1, (const uint8_t *)"\x1b\x20\x08\x00\x00\x28\x18\x00\x01\x01", 10u);
    CHECK(os9_win_getstt(w1, &p, OS9_SS_SCINF) == OS9_E_NORAM, "nor of a graphics screen");
    while (os9_mem_alloc(&k.mem, OS9_BLK_RAM_IN_USE, false) != OS9_DAT_FREE) { }
    CHECK(os9_win_getstt(w, &p, OS9_SS_SCINF) == OS9_E_NORAM, "no memory at all");
    return 0;
}

/* CoVDG's screen in a window's place. What each code does is test_gfx_oracle's; here,
 * which device has one, what of the memory is whose, and the picture. */
static void vdg_picture(os9_win_mgr_t *wm, unsigned x, unsigned y, unsigned n, char *out) {
    uint16_t line[OS9_PANEL_W];
    os9_win_render_panel_scanline(wm, NULL, (uint16_t)y, line);
    for (unsigned i = 0; i < n; i++) {
        uint16_t c = line[x + i];
        out[i] = c == os9_coco3_to_rgb565(0x12u) ? '.' : c == 0u ? '#' : '?';
    }
    out[n] = '\0';
}

static int test_vdg(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static os9_proc_t    p;
    bool is_text, full, st;
    uint8_t v8 = 0u;
    char pic[OS9_PANEL_W + 1u];

    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    for (unsigned d = 0; d < OS9_DAT_SLOTS; d++) os9_vm_unmap_slot(&p.vm, d);
    const uint16_t free0 = k.mem.free_blocks;
    os9_win_t *t = os9_win_get(&wm, 0u), *w = os9_win_get(&wm, 6u);

    /* The descriptor decides, when the device is first used, and only then. */
    os9_win_on_open(w);
    CHECK(!w->is_vdg, "a window by default");
    w->scf.default_opts[OS9_SCF_PAR] = 1u;
    os9_win_on_open(w);
    win_send(w, (const uint8_t *)"a", 1u);
    CHECK(!w->is_vdg && w->defined, "changed under an open window");
    os9_win_on_close(w);
    os9_win_on_close(w);
    t->scf.default_opts[OS9_SCF_PAR] = 1u;
    os9_win_on_open(t);
    CHECK(!t->is_vdg && t->defined, "/term is a window");
    os9_win_on_close(t);
    os9_win_on_attach(w); /* iniz */
    CHECK(w->is_vdg && w->defined && k.mem.free_blocks == free0 - 1u, "no VDG screen");
    CHECK(w->scf.default_opts[OS9_SCF_PAG] == 16u, "a page is %u lines",
          w->scf.default_opts[OS9_SCF_PAG]);
    os9_win_on_open(w);
    CHECK(k.mem.free_blocks == free0 - 1u, "and another");

    /* /w is a window, on whatever device it finds. */
    for (unsigned i = 1; i < OS9_MAX_WINDOWS; i++) {
        os9_win_get(&wm, (uint8_t)i)->scf.default_opts[OS9_SCF_PAR] = 1u;
    }
    os9_win_t *dyn = os9_win_get(&wm, os9_win_alloc_dynamic(&wm));
    CHECK(dyn->win_id == 1u, "/w is /w%u", dyn->win_id);
    os9_win_on_open(dyn);
    CHECK(!dyn->is_vdg, "/w is a VDG screen");
    os9_win_on_close(dyn);
    os9_win_on_open(dyn);
    CHECK(dyn->is_vdg, "but /w1 is one after it");
    os9_win_on_close(dyn);

    /* F3 comes to it. Its characters, black on green in a black border. */
    CHECK(os9_win_cycle(&wm) == 6u, "F3 goes to /w%u", wm.active_win);
    win_send(w, (const uint8_t *)"\x05\x20Ti!\x80\x86\xff\x0d\x0aT", 11u);
    w->vdg.scr[3] = 0x14u; /* t */
    vdg_picture(&wm, 30u, 64u + 1u, 12u, pic);
    CHECK(strcmp(pic, "#########...") == 0, "the top of the T is '%s'", pic);
    vdg_picture(&wm, 0u, 64u, OS9_PANEL_W, pic);
    CHECK(strspn(pic, "#") == 32u && strcmp(pic + 288u, "################################") == 0,
          "the border is not 32 wide each side");
    vdg_picture(&wm, 0u, 63u, OS9_PANEL_W, pic);
    CHECK(strspn(pic, "#") == OS9_PANEL_W, "nor 64 high");
    vdg_picture(&wm, 0u, 64u + 191u, OS9_PANEL_W, pic);
    CHECK(pic[40] == '.', "the last line is not there");
    vdg_picture(&wm, 0u, 64u + 192u, OS9_PANEL_W, pic);
    CHECK(strspn(pic, "#") == OS9_PANEL_W, "nor the border below it");

    /* Blocks: $86 has the top right and bottom left ones, in colour 0 on black. */
    uint16_t line[OS9_PANEL_W];
    w->vdg.scr[4] = 0x86u;
    w->vdg.scr[5] = 0xB9u; /* top left and bottom right, in colour 3 */
    const uint16_t green = os9_coco3_to_rgb565(0x12u), red = os9_coco3_to_rgb565(0x24u);
    os9_win_render_panel_scanline(&wm, NULL, 64u + 5u, line);
    CHECK(line[67] == 0u && line[68] == green && line[72] == red && line[76] == 0u, "a block's top");
    os9_win_render_panel_scanline(&wm, NULL, 64u + 6u, line);
    CHECK(line[67] == green && line[68] == 0u && line[72] == 0u && line[76] == red, "and its bottom");

    /* Inverse, and lower case, which without bit 0 of the option is inverse too. */
    w->vdg.scr[0] = 0x20u; /* inverse space */
    w->vdg.scr[1] = 0x01u; /* a, or inverse A */
    vdg_picture(&wm, 32u, 64u, 16u, pic);
    CHECK(strcmp(pic, "########........") == 0, "an inverse space and an a are '%s'", pic);
    w->vdg.lower = false;
    vdg_picture(&wm, 32u, 64u, 16u, pic);
    CHECK(strcmp(pic, "################") == 0, "an inverse A's top is '%s'", pic);
    w->vdg.lower = true;

    /* Its colours are its own palette, and a change of one shows. */
    win_send(w, (const uint8_t *)"\x1b\x31\x0d\x24", 4u);
    os9_win_render_panel_scanline(&wm, NULL, 64u + 100u, line);
    CHECK(line[100] == red, "palette 13 is not the page");
    win_send(w, (const uint8_t *)"\x1b\x30", 2u);
    os9_win_render_panel_scanline(&wm, NULL, 64u + 100u, line);
    CHECK(line[100] == green, "the default palette");

    /* What changed is drawn, whoever changed it. */
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u && !is_text, "nothing did");
    win_send(w, (const uint8_t *)"\x02\x20\x23x", 4u);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 1u << ((64u + 36u) >> 4),
          "row 3 is not drawn");
    p.held_slots = 0u;
    CHECK(os9_win_getstt(w, &p, OS9_SS_ALFAS) == OS9_E_OK, "SS.AlfaS");
    const uint16_t at = p.vm.cpu.x;
    CHECK(os9_vm_read8(&p.vm, (uint16_t)(at + 96u), &v8) && v8 == 0x18u, "x is $%02X", v8);
    CHECK(os9_vm_write8(&p.vm, (uint16_t)(at + 5u * 32u), 0x41u), "write to it");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) ==
          ((1u << ((64u + 60u) >> 4)) | (1u << ((64u + 71u) >> 4))), "a program's write is not drawn");
    CHECK(os9_win_getstt(w, &p, OS9_SS_ALFAS) == OS9_E_OK && p.vm.cpu.x == at, "mapped again");
    CHECK(k.mem.refcnt[w->vdg_blk] == 2u, "held %u times", k.mem.refcnt[w->vdg_blk] - 1u);

    /* A window cannot be put on it. */
    os9_win_t *o = os9_win_get(&wm, 2u);
    o->scf.default_opts[OS9_SCF_PAR] = OS9_PAR_WINDOW;
    os9_win_on_open(o);
    CHECK(send_err(o, (const uint8_t *)"\x1b\x20\xff\x22\x00\x05\x05\x00\x01", 9u) == OS9_E_IWDEF,
          "a window on a VDG screen");
    os9_win_on_close(o);

    /* It has none of CoWin's window tables: /term's overlays have all but one of them. */
    unsigned nest = 0u;
    while (nest < 40u && send_err(t, (const uint8_t *)"\x1b\x22\x01\x00\x00\x02\x02\x00\x01", 9u) ==
                         OS9_E_OK) nest++;
    CHECK(nest == OS9_WIN_TABLES - 1u, "%u overlays beside a VDG screen", nest);
    for (; nest > 0u; nest--) win_send(t, (const uint8_t *)"\x1b\x23", 2u);

    /* The mouse is where it is, on the CoCo's 640 by 192, in no window's own pixels. */
    os9_win_mouse_move(&wm, (int16_t)(500 - wm.mouse.x), (int16_t)(150 - wm.mouse.y));
    p.vm.cpu.x = (uint16_t)(at + 0x400u);
    CHECK(os9_win_getstt(w, &p, OS9_SS_MOUSE) == OS9_E_OK, "SS.Mouse");
    const uint8_t *pkt = os9_mem_ptr(&k.mem, w->vdg_blk) + 0x400u;
    CHECK(pkt[22] == 0u && memcmp(pkt + 24, pkt + 28, 4u) == 0 &&
          pkt[24] * 256u + pkt[25] == 500u && pkt[27] == 150u, "the mouse is at %u, %u",
          pkt[28] * 256u + pkt[29], pkt[31]);

    /* A screen of a program's own goes over it, and $0E is back to it. */
    p.pid = 3u;
    p.vm.cpu.x = 1u;
    CHECK(os9_win_setstt(w, &p, OS9_SS_ASCRN, &k) == OS9_E_OK && p.vm.cpu.y == 1u, "SS.AScrn");
    CHECK(os9_win_setstt(w, &p, OS9_SS_DSCRN, &k) == OS9_E_OK && w->ascrn_active == 1u, "SS.DScrn");
    win_send(w, (const uint8_t *)"\x0e", 1u);
    CHECK(w->ascrn_active == 0u, "$0E does not show the text");
    p.vm.cpu.y = 1u;
    CHECK(os9_win_setstt(w, &p, OS9_SS_FSCRN, &k) == OS9_E_OK, "SS.FScrn");

    /* It goes with its last user, but not from a program that has it mapped. */
    const uint16_t blk = w->vdg_blk;
    os9_win_on_close(w);
    CHECK(w->is_vdg, "it is attached");
    os9_win_on_detach(w);
    CHECK(!w->is_vdg && !w->defined && wm.active_win == 0u, "it is left behind");
    CHECK(k.mem.refcnt[blk] == 1u && k.mem.free_blocks == free0 - 1u, "taken from a program");
    os9_mem_release(&k.mem, blk);

    /* With no memory, an error, and a screen once there is some. */
    static uint16_t took[65]; /* and the one that says there are no more */
    unsigned n = 0u;
    while ((took[n] = os9_mem_alloc(&k.mem, OS9_BLK_RAM_IN_USE, false)) != OS9_DAT_FREE) n++;
    os9_win_on_open(w);
    CHECK(os9_win_put_byte(w, NULL, 'a') == OS9_E_NORAM &&
          os9_win_getstt(w, &p, OS9_SS_SCSIZ) == OS9_E_NORAM, "made of nothing");
    os9_win_on_close(w);
    CHECK(!w->is_vdg, "what was never made is left behind");
    os9_win_on_open(w);
    os9_mem_release(&k.mem, took[0]);
    CHECK(os9_win_put_byte(w, NULL, 'a') == OS9_E_OK && w->vdg.scr[0] == 0x01u, "not made later");
    os9_win_on_close(w);
    CHECK(lock_check_end() == 0u, "the lock");
    return 0;
}

/* CoVDG's CoCo 2 graphics. What the codes draw is test_gfx_oracle's; here, the picture, what
 * is drawn again, and what of the memory is whose. */
#define VG(s) win_send(w, (const uint8_t *)(s), sizeof(s) - 1u)

static uint16_t panel_px(os9_win_mgr_t *wm, unsigned x, unsigned y) {
    uint16_t line[OS9_PANEL_W];
    os9_win_render_panel_scanline(wm, NULL, (uint16_t)y, line);
    return line[x];
}

static int test_vdg_graphics(void) {
    static uint8_t       ram[64u * OS9_BLOCK_SIZE];
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static os9_proc_t    p;
    bool is_text, full, st;

    os9_kernel_init(&k, ram, 64u, OS9_VM_CPU_6309_NAT);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    for (unsigned d = 0; d < OS9_DAT_SLOTS; d++) os9_vm_unmap_slot(&p.vm, d);
    p.held_slots = 0u;
    os9_win_t *w = os9_win_get(&wm, 6u);
    w->scf.default_opts[OS9_SCF_PAR] = 1u;
    os9_win_on_open(w);
    CHECK(os9_win_cycle(&wm) == 6u, "F3 goes to it");
    const uint16_t free1 = k.mem.free_blocks;
    const uint16_t green = os9_coco3_to_rgb565(0x12u), white = os9_coco3_to_rgb565(0x3Fu),
                   red = os9_coco3_to_rgb565(0x24u), yellow = os9_coco3_to_rgb565(0x36u),
                   blue = os9_coco3_to_rgb565(0x09u), cyan = os9_coco3_to_rgb565(0x1Bu);

    /* 256 across: green on black in a green border, with the first line at the bottom. */
    uint16_t bar_text[OS9_PANEL_W], bar_gfx[OS9_PANEL_W], line[OS9_PANEL_W];
    wm.status_bar = true;
    os9_win_render_panel_scanline(&wm, NULL, OS9_PANEL_H - 5u, bar_text);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    VG("\x0f\x00\x01");
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    CHECK(full && st && !is_text, "$0F is not drawn, or the bar is not");
    os9_win_render_panel_scanline(&wm, NULL, OS9_PANEL_H - 5u, bar_gfx);
    CHECK(memcmp(bar_text, bar_gfx, sizeof(bar_text)) != 0, "the bar still says 32x16");
    wm.status_bar = false;
    CHECK(k.mem.free_blocks == free1 - 1u, "a screen is one block");
    VG("\x18\x03\x00\x18\xff\xbf");
    os9_win_render_panel_scanline(&wm, NULL, 64u + 191u, line);
    CHECK(line[31] == green && line[32] == 0u && line[35] == green && line[36] == 0u &&
          line[287] == 0u && line[288] == green, "the bottom line");
    CHECK(panel_px(&wm, 287u, 64u) == green && panel_px(&wm, 286u, 64u) == 0u, "the top right");
    CHECK(panel_px(&wm, 40u, 63u) == green && panel_px(&wm, 40u, 256u) == green, "the border");
    VG("\x11\x05"); /* the other colours */
    CHECK(panel_px(&wm, 35u, 255u) == white && panel_px(&wm, 34u, 255u) == 0u &&
          panel_px(&wm, 0u, 0u) == white, "white on black");

    /* 128 across, each two wide, in 4 colours of 8; or as 256, which is shown and not drawn. */
    VG("\x0f\x01\x01\x13\x18\x00\x00\x11\x02\x18\x02\x00\x11\x03\x18\x05\x00");
    os9_win_render_panel_scanline(&wm, NULL, 255u, line);
    CHECK(line[32] == yellow && line[33] == yellow && line[34] == blue && line[35] == blue &&
          line[36] == red && line[37] == red && line[38] == green && line[31] == green,
          "the first four colours");
    VG("\x11\x06");
    os9_win_render_panel_scanline(&wm, NULL, 255u, line);
    CHECK(line[32] == cyan && line[38] == white && line[31] == white, "the other four");
    VG("\x11\x0a");
    os9_win_render_panel_scanline(&wm, NULL, 255u, line);
    CHECK(line[32] == 0u && line[33] == green && line[34] == green && line[35] == 0u &&
          line[36] == green && line[37] == green, "it is not shown as 256 across");
    VG("\x18\x08\x00");
    CHECK(w->vdg.gfx.pix[191u * 32u + 1u] == 0x80u, "but it is drawn on as 128");

    /* A television's colours: the 128 across, shown as 256, is 4 colours in white on black.
     * From the left it has 01, 10, 11 and 00. */
    const uint16_t sky = OS9_RGB565(0x00, 0x9F, 0xFF), orange = OS9_RGB565(0xFF, 0x60, 0x00);
    VG("\x11\x0e");
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    CHECK(panel_px(&wm, 32u, 255u) == 0u && panel_px(&wm, 33u, 255u) == white, "no artifacts yet");
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_SIMPLE, OS9_PHASE_BLUE, true);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    CHECK(full, "the artifacts are not drawn");
    os9_win_render_panel_scanline(&wm, NULL, 255u, line);
    CHECK(line[32] == sky && line[33] == sky && line[34] == orange && line[35] == orange &&
          line[36] == white && line[37] == white && line[38] == 0u && line[31] == white,
          "simple and blue: %04X %04X %04X", line[32], line[34], line[36]);
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_SIMPLE, OS9_PHASE_BLUE, true);
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    CHECK(!full, "no change is drawn");
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_SIMPLE, OS9_PHASE_RED, false);
    os9_win_render_panel_scanline(&wm, NULL, 255u, line);
    CHECK(line[32] == orange && line[34] == sky && line[36] == white && line[38] == 0u, "and red");
    /* By chance, it keeps what it was given, until it is asked for again. */
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_SIMPLE, OS9_PHASE_RANDOM, false);
    CHECK(panel_px(&wm, 32u, 255u) == sky, "blue by chance");
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_FULL, OS9_PHASE_RANDOM, true);
    CHECK(!wm.artifact_red, "another chance taken");
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_FULL, OS9_PHASE_BLUE, false);
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_FULL, OS9_PHASE_RANDOM, true);
    CHECK(wm.artifact_red, "red by chance");
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_FULL, OS9_PHASE_BLUE, false);
    /* In full a pixel has its own colour, by the two either side of it, and the border counts:
     * 011011 beside white is light blue, a bluish grey and a pinkish one; the sums are by hand,
     * 2 eighths of orange and 8 of blue for the first. */
    os9_win_render_panel_scanline(&wm, NULL, 255u, line);
    CHECK(line[32] == OS9_RGB565(0x40, 0xB7, 0xFF) && line[33] == OS9_RGB565(0x80, 0xBB, 0xDF) &&
          line[34] == OS9_RGB565(0xDF, 0xA4, 0x80) && line[31] == white,
          "full: %04X %04X %04X %04X", line[31], line[32], line[33], line[34]);
    CHECK(panel_px(&wm, 100u, 255u) == 0u, "black is black");
    /* None on a monochrome monitor, nor in a colour, nor on the text. */
    wm.monitor_type = 2u;
    CHECK(panel_px(&wm, 32u, 255u) == 0u && panel_px(&wm, 33u, 255u) == white, "in monochrome");
    wm.monitor_type = 1u;
    VG("\x11\x0a");
    CHECK(panel_px(&wm, 32u, 255u) == 0u && panel_px(&wm, 33u, 255u) == green, "on green");
    os9_win_set_artifacts(&wm, OS9_ARTIFACTS_OFF, OS9_PHASE_BLUE, false);

    /* What was drawn is drawn again, and no more. Rows 0 to 15 are panel rows 64 to 79. */
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u && !full, "nothing changed");
    VG("\x18\x08\xbf");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 1u << 4, "a point at the top");
    VG("\x18\x08\x00");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 1u << 15, "a point at the bottom");
    VG("\x13");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0xFFF0u, "a clear");
    wm.status_bar = true; /* 5 higher: each 16 rows are in two bands */
    VG("\x18\x08\xbf");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == (3u << 3), "a point, with the bar");
    wm.status_bar = false;
    VG("text"); /* on the screen that is not shown */
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u && !full, "text is drawn");

    /* A program that has it mapped may draw without a word, until it lets it go. */
    CHECK(os9_win_getstt(w, &p, OS9_SS_DSTAT) == OS9_E_OK, "SS.DStat");
    const uint16_t at = p.vm.cpu.x, blk = p.vm.dat.block[at / OS9_BLOCK_SIZE];
    CHECK(k.mem.refcnt[blk] == 2u, "it is not held");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0xFFF0u &&
          os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0xFFF0u, "a mapped screen");
    CHECK(os9_vm_write8(&p.vm, (uint16_t)(at + 191u * 32u), 0xFFu), "write to it");
    CHECK(panel_px(&wm, 32u, 255u) == green, "a program's write");

    /* More of them: drawn on and displayed are two things. */
    CHECK(os9_win_setstt(w, &p, OS9_SS_AAGBF, &k) == OS9_E_OK && p.vm.cpu.y == 1u &&
          p.vm.cpu.x != at && k.mem.free_blocks == free1 - 2u, "SS.AAGBf");
    p.vm.cpu.x = 0u;
    CHECK(os9_win_setstt(w, &p, OS9_SS_SLGBF, &k) == OS9_E_OK, "SS.SLGBf");
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    VG("\x0b"); /* nothing, on the text screen */
    VG("\x18\x00\x02");
    CHECK(!wm.panel_dirty && panel_px(&wm, 32u, 253u) == 0u, "it is displayed before it is asked for");
    p.vm.cpu.x = 1u;
    CHECK(os9_win_setstt(w, &p, OS9_SS_SLGBF, &k) == OS9_E_OK && wm.panel_dirty &&
          panel_px(&wm, 32u, 253u) == green && panel_px(&wm, 32u, 255u) == 0u, "it is not displayed");
    for (unsigned d = 0; d < OS9_DAT_SLOTS; d++) { /* let go of all of them */
        if ((p.held_slots & (1u << d)) != 0u) os9_mem_release(&k.mem, p.vm.dat.block[d]);
        os9_vm_unmap_slot(&p.vm, d);
    }
    p.held_slots = 0u;
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0xFFF0u &&
          os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u, "once more, and no more");
    CHECK(os9_win_getstt(w, &p, OS9_SS_DSTAT) == OS9_E_OK, "SS.DStat");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0xFFF0u &&
          os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0xFFF0u, "the second one mapped");
    os9_mem_release(&k.mem, p.vm.dat.block[p.vm.cpu.x / OS9_BLOCK_SIZE]);
    os9_vm_unmap_slot(&p.vm, p.vm.cpu.x / OS9_BLOCK_SIZE);
    p.held_slots = 0u;
    (void)os9_win_consume_dirty(&wm, &is_text, &full, &st);
    p.vm.cpu.x = p.vm.cpu.y = 0u;
    CHECK(os9_win_setstt(w, &p, OS9_SS_SLGBF, &k) == OS9_E_OK, "back to the first");
    VG("\x18\x08\x00");
    CHECK(os9_win_consume_dirty(&wm, &is_text, &full, &st) == 0u, "one not displayed is drawn");

    /* The text is there still, and a buffer asked for while it is shown is not shown. */
    VG("\x0e");
    CHECK(panel_px(&wm, 0u, 0u) == 0u && w->vdg.scr[0] == 0x14u, "$0E does not show the text");
    p.vm.cpu.x = 1u;
    p.vm.cpu.y = 1u;
    CHECK(os9_win_setstt(w, &p, OS9_SS_SLGBF, &k) == OS9_E_OK && w->vdg_view.pix == NULL,
          "SS.SLGBf shows graphics over text");

    /* A fill from past the right edge, where a wider screen's cursor was, does nothing. */
    VG("\x0f\x00\x01\x13\x15\xc8\x64\x0f\x01\x02\x1d");
    unsigned set = 0u;
    for (unsigned i = 0; i < OS9_BLOCK_SIZE; i++) set += w->vdg.gfx.pix[i] != 0u;
    CHECK(set == 0u, "a fill off the edge set %u bytes", set);
    /* Nor does one in the stripes that a mode there is none of leaves for a colour: what it
     * filled would be to fill again, for ever. */
    VG("\x0f\x00\x01");
    CHECK(send_err(w, (const uint8_t *)"\x0f\x02\x01", 3u) == OS9_E_BMODE, "mode 2");
    VG("\x1d");
    for (unsigned i = 0; i < OS9_BLOCK_SIZE; i++) set += w->vdg.gfx.pix[i] != 0u;
    CHECK(set == 0u, "a fill in stripes set %u bytes", set);
    /* And one step across, whose half is none, is two points. */
    VG("\x0f\x00\x01\x15\x0a\x0a\x16\x0b\x0a");
    for (unsigned i = 0; i < OS9_BLOCK_SIZE; i++) set += w->vdg.gfx.pix[i] != 0u;
    CHECK(set == 1u && w->vdg.gfx.pix[181u * 32u + 1u] == 0x30u, "a line of two points");

    /* $12 gives them all back, but not from a program that has one mapped. */
    CHECK(os9_win_getstt(w, &p, OS9_SS_DSTAT) == OS9_E_OK, "SS.DStat");
    const uint16_t held = p.vm.dat.block[p.vm.cpu.x / OS9_BLOCK_SIZE];
    VG("\x12");
    CHECK(w->vdg.gfx.pix == NULL && w->vdg_view.pix == NULL && panel_px(&wm, 0u, 0u) == 0u &&
          k.mem.refcnt[held] == 1u && k.mem.free_blocks == free1 - 1u, "$12");
    CHECK(send_err(w, (const uint8_t *)"\x13", 1u) == OS9_E_NOTRDY, "and there is none");
    os9_mem_release(&k.mem, held);
    os9_vm_unmap_slot(&p.vm, p.vm.cpu.x / OS9_BLOCK_SIZE);
    p.held_slots = 0u;

    /* So does closing it; and the next to open it has none. */
    VG("\x0f\x00\x01");
    CHECK(os9_win_setstt(w, &p, OS9_SS_AAGBF, &k) == OS9_E_OK && p.vm.cpu.y == 1u, "buffer %u",
          p.vm.cpu.y);
    os9_mem_release(&k.mem, p.vm.dat.block[p.vm.cpu.x / OS9_BLOCK_SIZE]);
    os9_vm_unmap_slot(&p.vm, p.vm.cpu.x / OS9_BLOCK_SIZE);
    p.held_slots = 0u;
    os9_win_on_close(w);
    CHECK(k.mem.free_blocks == free1 + 1u, "%u blocks left behind", free1 + 1u - k.mem.free_blocks);
    os9_win_on_open(w);
    CHECK(send_err(w, (const uint8_t *)"\x13", 1u) == OS9_E_NOTRDY && w->vdg_view.pix == NULL,
          "graphics of the one before");

    /* With no memory, or no place in the program's 64 KB, an error, and nothing lost. */
    static uint16_t took[65];
    unsigned n = 0u;
    while ((took[n] = os9_mem_alloc(&k.mem, OS9_BLK_RAM_IN_USE, false)) != OS9_DAT_FREE) n++;
    CHECK(send_err(w, (const uint8_t *)"\x0f\x00\x01", 3u) == OS9_E_NORAM && w->vdg.gfx.pix == NULL,
          "made of nothing");
    os9_mem_release(&k.mem, took[0]);
    VG("\x0f\x00\x01");
    CHECK(os9_win_setstt(w, &p, OS9_SS_AAGBF, &k) == OS9_E_NORAM, "so is another");
    os9_mem_release(&k.mem, took[1]);
    for (unsigned d = 0; d < OS9_DAT_SLOTS; d++) {
        os9_vm_map_slot(&p.vm, d, took[2], os9_mem_ptr(&k.mem, took[2]), OS9_DAT_PROT_RW);
    }
    CHECK(os9_win_setstt(w, &p, OS9_SS_AAGBF, &k) == OS9_E_MEMFUL && k.mem.free_blocks == 1u &&
          w->vdg_gfx_blk[1] == OS9_DAT_FREE, "one with no place to be mapped");
    os9_win_on_close(w);
    CHECK(lock_check_end() == 0u, "the lock");
    return 0;
}

int main(void) {
    if (test_keyboard_mouse() != 0) return 1;
    if (test_pointer() != 0) return 1;
    if (test_shared_screens() != 0) return 1;
    if (test_graphics_and_windows_unit() != 0) return 1;
    if (test_overlays_and_lines() != 0) return 1;
    if (test_ascrn_montr_joy_unit() != 0) return 1;
    if (test_gp_capacity() != 0) return 1;
    if (test_text_blink() != 0) return 1;
    if (test_gfx_cursor() != 0) return 1;
    if (test_subpixel() != 0) return 1;
    if (test_freeze() != 0) return 1;
    if (test_gp_rules() != 0) return 1;
    if (test_wide_pointer() != 0) return 1;
    if (test_two_cores() != 0) return 1;
    if (test_unused_windows() != 0) return 1;
    if (test_text_memory() != 0) return 1;
    if (test_vdg() != 0) return 1;
    if (test_vdg_graphics() != 0) return 1;

    int rc6809 = test_nitros9_multiwindow("nos96809l2v030300coco3_40d_1.dsk",
                                          OS9_VM_CPU_6809);
    if (rc6809 == 1) return 1;
    int rc6309 = test_nitros9_multiwindow("nos96309l2v030300coco3_40d_1.dsk",
                                          OS9_VM_CPU_6309_NAT);
    if (rc6309 == 1) return 1;
    int rcgfx = test_basic09_gfx();
    if (rcgfx == 1) return 1;
    if (rc6809 == 77 || rc6309 == 77 || rcgfx == 77) {
        fprintf(stderr, "test_os9_win: NitrOS-9 3.3.0 disks missing in %s "
                        "(run tools/fetch-os9.sh)\n", PICO_OS9_ROMS_DIR);
        return 77;
    }

    TEST_DONE();
}
