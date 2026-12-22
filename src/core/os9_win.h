/* os9_win.h — Native ARM OS-9 Level 2 Multi-Window Manager & WindInt/GrfDrv
 * escape interpreter (/term, /w, /w1../w7; design.md §6.1, §7 M6, §8 #9).
 *
 * Pure C11, fixed capacities from config.h, zero malloc/free, zero SDK headers.
 */
#ifndef PICO_OS9_WIN_H
#define PICO_OS9_WIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "console_fb.h"
#include "fm_scf.h"
#include "os9_defs.h"
#include "os9_gfx.h"
#include "os9_joy.h"
#include "os9_kernel.h"
#include "os9_keymap.h"
#include "os9_mem.h"
#include "os9_vdg.h"

struct os9_win_mgr;

/* Multi-Vue menu bar entry (MN.* summary). */
typedef struct {
    uint8_t  id;
    uint8_t  start_col;
    uint8_t  end_col;
    uint8_t  xsiz;
    uint8_t  nitems;
    uint8_t  enabled;
    uint16_t items_ptr;
    uint16_t title_ptr;
} os9_mv_menu_t;

/* Overlay stack entry (OWSet $1B $22 / OWEnd $1B $23). */
typedef struct {
    bool          active;
    bool          saved;
    uint8_t       ov_x, ov_y;
    uint8_t       win_x, win_y, win_w, win_h;
    uint8_t       cw_x, cw_y, cw_w, cw_h;
    bool          win_cut, cw_cut;
    uint8_t       arg_x, arg_y;
    uint16_t      cx;                 /* column (text) or pixel (gfx)  */
    uint8_t       cy;
    uint8_t       fg, bg;
    uint8_t       font_grp, font_buf;
    uint8_t       pat_grp, pat_buf;
    uint8_t       gc_grp, gc_buf;
    uint8_t       logic;
    bool          scale_on, tchar_opaque, bold, prop, reverse, underline, blink, cursor_on;
    int32_t       dp_x, dp_y;
    uint8_t       save_grp;
    uint8_t       save_buf;
    uint8_t       mv_wtype;
    uint8_t       mv_owner_pid;
    uint8_t       mv_fg, mv_bg;
    uint8_t       mv_sbar_h, mv_sbar_v;
    uint16_t      mv_desc_addr;
    uint8_t       mv_nmenus;
    os9_mv_menu_t mv_menus[OS9_MV_MAX_MENUS];
} os9_win_overlay_t;

/* Direct-mapped CoCo 3 application screen (SS.AScrn/DScrn/FScrn/PScrn/ScInf). */
typedef struct {
    bool     in_use;
    uint8_t  type;          /* OS9_ASCRN_* (0..4, co3hires.asm DTabl) */
    uint16_t first_blk;     /* first contiguous 8 KB block in os9_mem */
    uint8_t  num_blks;      /* 2 (16 KB) or 4 (32 KB)                 */
    uint8_t *pixels;        /* pointer into os9_mem backing store     */
} os9_ascrn_t;

/* A screen, and what the windows on it share (GrfDrv's St.* table). Every window
 * has one, if only to itself, so there are as many as windows. */
typedef struct {
    uint8_t             refs;         /* windows on it                       */
    uint8_t             rows;
    uint8_t             border_idx;
    uint16_t            border_rgb565;
    bool                border_rgb_custom;
    uint8_t             coco_pal[16]; /* CoCo 3 6-bit RGB palette values     */
    uint16_t            ascrn_pal[16];/* RGB565 cache of coco_pal (SS.AScrn) */
    uint16_t            pal256[256];  /* 256-color RGB565 table (STy 21)     */
    os9_cfb_screen_t    text;
    uint16_t            text_blk;     /* text.vram's block, once SS.ScInf asks */
    uint32_t            text_epoch;   /* mem->vid_epoch as text.vram was last taken */
    os9_gfx_surface_t   gfx;          /* owns the pixels; windows copy it    */
} os9_win_screen_t;

/* Per-window state (/term = 0, /w1../w7 = 1..7). */
typedef struct {
    struct os9_win_mgr *mgr;
    uint8_t             win_id;       /* 0=/term, 1..7=/w1../w7              */
    bool                defined;      /* true once DWSet or auto-init ran    */
    bool                explicit_dw;  /* true if created via explicit DWSet  */
    uint16_t            open_refs;    /* active open paths to this window    */
    uint16_t            attach_refs;  /* I$Attach without I$Detach (wcreate) */

    uint8_t             sty;          /* OS9_STY_*                           */
    bool                is_gfx;       /* true for STy 5..8, 20..22           */
    bool                scale_on;     /* ScaleSw ($1B $35)                   */
    bool                dw_prot;      /* DWProtSw ($1B $36)                  */
    bool                tchar_opaque; /* TCharSw ($1B $3C): 1=opaque bg      */
    bool                bold;         /* BoldSw ($1B $3D)                    */
    bool                prop;         /* PropSw ($1B $3F)                    */
    uint8_t             logic;        /* LSet ($1B $2F): 0..3                */

    /* Color & palette state. */
    uint8_t             fg_idx;       /* 0..15 (or 0..255 in STy 21)         */
    uint8_t             bg_idx;
    uint16_t            fg_rgb565;    /* direct color for STy 22             */
    uint16_t            bg_rgb565;

    /* Draw pointer (working-area relative, unscaled). */
    int32_t             dp_x;
    int32_t             dp_y;

    /* The graphics pointer's picture: the one shown (Wt.GBlk), and the one GCSet
     * asked for (Gt.GBlk), which auto-follow puts back after the arrow. */
    uint8_t             gc_grp;       /* 0 for none                          */
    uint8_t             gc_buf;
    uint8_t             gc_own_grp;
    uint8_t             gc_own_buf;

    uint8_t             pat_grp;
    uint8_t             pat_buf;
    uint8_t             font_grp;
    uint8_t             font_buf;

    /* Text working area & full window geometry (in character cells). */
    uint8_t             full_cols;
    uint8_t             full_rows;
    uint8_t             win_x;        /* DWSet/OWSet outer rect col          */
    uint8_t             win_y;        /* DWSet/OWSet outer rect row          */
    uint8_t             win_w;        /* DWSet/OWSet outer rect cols         */
    uint8_t             win_h;        /* DWSet/OWSet outer rect rows         */
    uint8_t             cw_x;
    uint8_t             cw_y;
    uint8_t             cw_w;
    uint8_t             cw_h;
    bool                win_cut;      /* the status bar has its last row     */
    bool                cw_cut;       /* and the working area's              */
    uint8_t             arg_x;        /* its start as DWSet, OWSet or CWArea */
    uint8_t             arg_y;        /* was given it (Wt.CPX), for SS.ScInf */
    uint16_t            gfx_px;       /* gfx text cursor X (pixels, rel)     */
    uint8_t             gfx_cy;       /* gfx text cursor Y (rows, rel)       */

    /* Embedded SCF device + this window's view of its screen. */
    os9_win_screen_t   *scr;
    os9_scf_dev_t       scf;
    os9_console_fb_t    text;
    os9_gfx_surface_t   gfx;

    /* Overlay stack: places in the manager's ov_pool, the first the lowest. */
    uint8_t             ov_stack[OS9_MAX_OVERLAYS];
    uint8_t             overlay_depth;

    /* CoVDG's text screen in place of a window: what the device is when it is first
     * opened, if its descriptor has bit 7 of PD.PAR clear (`xmode /w6 par=1`). */
    bool                is_vdg;
    bool                by_w;         /* found for /w, which only opens windows */
    os9_vdg_t           vdg;
    uint16_t            vdg_blk;      /* the block vdg.scr starts            */
    uint16_t            vdg_gfx_blk[OS9_VDG_GFX_BUFS]; /* its graphics screens' */
    uint8_t             vdg_gfx_at;   /* which is drawn on                   */
    os9_vdgfx_view_t    vdg_view;     /* the one displayed, if one is        */
    uint16_t            vdg_view_blk;

    /* Direct-mapped CoCo 3 application screens (co3hires.asm, handles 1..3). */
    os9_ascrn_t         ascrns[OS9_MAX_ASCRNS];
    uint8_t             ascrn_active; /* 0 = normal window, 1..3 = displayed */
    uint8_t             ascrn_owner;  /* owning OS-9 PID (0 = unowned)       */

    /* Multi-byte WindInt/GrfDrv escape state machine. */
    uint8_t             esc_state;
    uint8_t             esc_cmd;
    uint8_t             esc_need;
    uint8_t             esc_got;
    uint8_t             esc_args[16];

    /* Active GPLoad binary stream state. */
    os9_gp_buf_t       *gpload_buf;
    uint32_t            gpload_serial; /* gone from gpload_buf if it is killed */
    uint32_t            gpload_rem;
    uint32_t            gpload_pos;

    /* Unread background output indicator & S$Window signal. */
    volatile bool       has_unread;
    uint8_t             win_sig_pid;

    /* Mouse signal & per-window SS.Mouse SetStat state (vtio.asm, M8). */
    uint8_t             ms_sig_pid;
    uint8_t             ms_sig_code;
    uint8_t             ms_sample_rate;
    uint8_t             ms_timeout;
    bool                ms_auto_follow;
    bool                kbd_mouse;      /* V.ULCase KeyMse: arrows move it     */

    /* Multi-Vue WindInt framed window & menu bar state (cowin.asm). */
    uint8_t             mv_wtype;       /* OS9_WT_NBOX..OS9_WT_PBOX        */
    uint8_t             mv_owner_pid;   /* creator PID                     */
    uint16_t            mv_desc_addr;   /* caller's WN.* address           */
    uint8_t             mv_fg;          /* Gt.FClr: FColor at SS.WnSet     */
    uint8_t             mv_bg;          /* Gt.BClr: BColor at SS.WnSet     */
    uint8_t             mv_sbar_h;      /* horizontal scroll thumb pos     */
    uint8_t             mv_sbar_v;      /* vertical scroll thumb pos       */
    uint8_t             mv_nmenus;      /* 0..OS9_MV_MAX_MENUS             */
    os9_mv_menu_t       mv_menus[OS9_MV_MAX_MENUS];

    /* Optional raw byte tee (e.g. host CLI stdout mirror for /term). */
    void              (*raw_tx)(void *ctx, uint8_t ch);
    void               *raw_tx_ctx;
} os9_win_t;

/* Emulated keyboard mouse state (cocovtio.d Pt.* 32-byte packet, M8). */
typedef struct {
    uint8_t  actv;           /* Pt.Actv: 0=off, 1=right, 2=left (default 1)  */
    uint8_t  res;            /* Pt.Res:  0=lo-res, 1=hi-res (default 1)      */
    uint8_t  to_tm;          /* Pt.ToTm: button timeout init (default 120)   */
    uint8_t  tt_to;          /* Pt.TTTo: time till timeout                   */
    uint16_t ts_st;          /* Pt.TSSt: 60 Hz tick counter                  */
    uint8_t  btn_a;          /* Pt.CBSA: button A state (0/1)                */
    uint8_t  btn_b;          /* Pt.CBSB: button B state (0/1)                */
    uint8_t  ccta;           /* Pt.CCtA: click count A                       */
    uint8_t  cctb;           /* Pt.CCtB: click count B                       */
    uint8_t  ttsa;           /* Pt.TTSA: time this state A                   */
    uint8_t  ttsb;           /* Pt.TTSB: time this state B                   */
    uint8_t  tlsa;           /* Pt.TLSA: time last state A                   */
    uint8_t  tlsb;           /* Pt.TLSB: time last state B                   */
    uint16_t bdx;            /* Pt.BDX:  button down X                       */
    uint16_t bdy;            /* Pt.BDY:  button down Y                       */
    uint16_t x;              /* Pt.AcX:  0..639 (CoCo) or 0..319 (native)    */
    uint16_t y;              /* Pt.AcY:  0..191 (CoCo) or 0..319 (native)    */
    bool     sig_pending;    /* G.MsSig: button pressed since last SS.MsSig  */
} os9_mouse_state_t;

/* Live status bar telemetry supplied by platform (PicoCalc / host). */
typedef struct {
    uint8_t  battery_pct;    /* 0..100 (0xFF = unknown/host) */
    bool     charging;
    uint8_t  hour;
    uint8_t  minute;
    uint16_t free_kb;
} os9_win_status_info_t;

/* Active Multi-Vue pull-down menu dropdown (blocking SS.MnSel $87). */
typedef struct {
    bool     active;
    bool     saved_bg;
    uint8_t  win_id;
    uint8_t  wait_pid;
    uint8_t  menu_id;
    uint8_t  nitems;
    uint8_t  sel;
    uint16_t box_x;
    uint16_t box_y;
    uint16_t box_w;
    uint16_t box_h;
    uint8_t  cw;
    uint8_t  ch;
    uint8_t  title_col;  /* MnuXStrt: leading space before the title       */
    uint8_t  title_len;
    uint8_t  title[16];
    char     items[20][16];
    uint8_t  enabled[20];
} os9_mv_dropdown_t;

typedef struct os9_win_mgr {
    os9_mem_t          *mem;
    os9_kernel_t       *kernel;
    uint8_t             default_sty;     /* default STy (e.g. OS9_STY_PC_53X32) */
    volatile uint8_t    active_win;      /* 0..OS9_MAX_WINDOWS-1 foreground     */
    volatile bool       status_bar;      /* 10 px bottom status bar visible     */
    volatile bool       panel_dirty;     /* full panel redraw requested         */
    volatile bool       status_dirty;    /* status bar 10px band needs redraw   */

    volatile bool       subpixel;        /* lines 640 wide by the panel's stripes */
    os9_artifacts_t      artifacts;      /* a VDG graphics screen's (design.md §6.1) */
    os9_artifact_phase_t artifact_phase; /* as it was asked for                 */
    bool                artifact_red;    /* and as it is, random or not         */
    uint8_t             wide[OS9_WIDE_W]; /* one, kept off Core 1's small stack  */
    bool                blink_off;       /* blinking text is in its hidden half */

    uint8_t             monitor_type;    /* SS.Montr: 0=CMP, 1=RGB, 2=Mono      */
    uint8_t             default_pal[16]; /* SS.DfPal 16-byte CoCo 3 defaults    */

    os9_mouse_state_t   mouse;           /* M8 keyboard-driven mouse state      */
    os9_joy_t           joy;             /* the keyboard joystick (§7 M10)      */

    /* Where the graphics pointer is, in pixels of whichever screen is displayed:
     * selecting another window does not move it (grfdrv.asm <$3D, <$3F). */
    uint16_t            gc_x;
    uint16_t            gc_y;
    os9_gfx_cursor_t    cursor_shown;    /* the text cursor as last displayed   */
    uint32_t            vid_epoch_seen;  /* mem->vid_epoch as last drawn (Core 1) */

    uint8_t             vdg_shown[OS9_VDG_BYTES]; /* a VDG screen as last drawn (Core 1) */

    /* A text window as it was when its redraw began (os9_win_freeze). */
    bool                frozen;
    uint8_t             frozen_win;
    os9_console_fb_t    frozen_text;
    os9_cfb_screen_t    frozen_scr;

    os9_mv_dropdown_t   mv_dd;           /* active Multi-Vue pull-down menu     */

    os9_win_t           wins[OS9_MAX_WINDOWS];
    os9_win_screen_t    screens[OS9_MAX_WINDOWS];
    os9_win_overlay_t   ov_pool[OS9_MAX_OVERLAYS]; /* every window's overlays */
    os9_gp_mgr_t        gp;

    /* The window a process has selected (P$SelP), for DWSet's screen type 0.
     * Without this hook it is the one displayed. */
    os9_win_t        *(*selected_win)(void *ctx, const os9_proc_t *p);
    void               *selected_ctx;

    /* Optional bell & SS.Tone ($98) audio callbacks. */
    void              (*on_bell)(void *ctx);
    void               *bell_ctx;
    void              (*on_tone)(void *ctx, uint8_t vol, uint8_t dur_ticks,
                                 uint16_t pitch);
    void               *tone_ctx;

    /* Optional structural lock for dual-core (Core 0 writer vs Core 1 LCD). */
    void              (*lock)(void *ctx);
    void              (*unlock)(void *ctx);
    void               *lock_ctx;
} os9_win_mgr_t;

/* Initialize window manager (pre-defines Window 0 /term in `default_sty`). */
void os9_win_mgr_init(os9_win_mgr_t *mgr, os9_mem_t *mem, os9_kernel_t *k,
                      uint8_t default_sty);

/* Set optional structural lock callbacks (e.g. RP2350 spinlock). */
void os9_win_mgr_set_lock(os9_win_mgr_t *mgr,
                          void (*lock)(void *ctx), void (*unlock)(void *ctx),
                          void *ctx);

/* Set optional bell callback for all windows. */
void os9_win_mgr_set_bell(os9_win_mgr_t *mgr, void (*on_bell)(void *ctx), void *ctx);

/* Set optional SS.Tone ($98) callback for all windows. */
void os9_win_mgr_set_tone(os9_win_mgr_t *mgr,
                          void (*on_tone)(void *ctx, uint8_t vol,
                                          uint8_t dur_ticks, uint16_t pitch),
                          void *ctx);

/* Access window by ID (0=/term, 1..7=/w1../w7). */
os9_win_t *os9_win_get(os9_win_mgr_t *mgr, uint8_t win_id);

/* A window's overlay, 0 the lowest, or NULL past its top. */
const os9_win_overlay_t *os9_win_overlay(const os9_win_t *w, unsigned depth);
os9_win_t *os9_win_active(os9_win_mgr_t *mgr);

/* Switch foreground window (returns true if changed). */
bool os9_win_select(os9_win_mgr_t *mgr, uint8_t win_id);

/* Cycle to the next defined/open window (F3), or the one before (Shift+F3). */
uint8_t os9_win_cycle(os9_win_mgr_t *mgr);
uint8_t os9_win_cycle_back(os9_win_mgr_t *mgr);

/* Toggle or set the 10 px PicoCalc status bar. */
void os9_win_set_status_bar(os9_win_mgr_t *mgr, bool enabled);

/* How what is 640 wide is brought to the panel's 320 pixels: by its red, green and blue
 * stripes, or two pixels averaged. 80-column text is in the 8x10 font, made bold, by
 * stripes and the 4x10 one otherwise. */
void os9_win_set_subpixel(os9_win_mgr_t *mgr, bool enabled);

/* The artifact colours of a VDG graphics screen. A change to the random phase takes `coin`
 * for it, and it stays so until the phase is changed again. */
void os9_win_set_artifacts(os9_win_mgr_t *mgr, os9_artifacts_t how, os9_artifact_phase_t phase,
                           bool coin);

/* Allocate the first unused window 1..7 for dynamic `/w` open.
 * Returns win_id (1..7) or 0 on exhaustion. */
uint8_t os9_win_alloc_dynamic(os9_win_mgr_t *mgr);

/* Track path open/close refcounts on a window. When neither a path nor an I$Attach
 * is left the window goes, as CoWin's Term does a DWEnd, and if it was displayed
 * the next window is. /term stays.
 * The first of them makes it a window or a VDG screen, by its descriptor. */
void os9_win_on_open(os9_win_t *w);
void os9_win_on_close(os9_win_t *w);
void os9_win_on_attach(os9_win_t *w);
void os9_win_on_detach(os9_win_t *w);

/* Clear per-window signal registrations held by an exiting process. */
void os9_win_on_proc_exit(os9_win_mgr_t *mgr, uint8_t pid);
void os9_win_on_proc_chain(os9_win_mgr_t *mgr, uint8_t pid);

/* Feed a key to an active Multi-Vue pull-down menu; returns true if consumed. */
bool os9_win_mv_dd_key(os9_win_mgr_t *mgr, const os9_scf_dev_t *dev, uint8_t ch);

/* Cancel an active Multi-Vue dropdown wait for `pid` (e.g. on signal).
 * Returns true if `pid` was waiting on the dropdown. */
bool os9_win_mv_dd_cancel_pid(os9_win_mgr_t *mgr, uint8_t pid, uint8_t err_code);

/* Keyboard-driven OS-9 mouse helpers (M8 Multi-Vue / SS.Mouse / SS.MsSig). */
/* The keyboard mouse is on in some windows and not others (V.ULCase); these are
 * about the one displayed. A new window is as that one was. */
void os9_win_mouse_set_enabled(os9_win_mgr_t *mgr, bool enabled);
bool os9_win_mouse_is_enabled(const os9_win_mgr_t *mgr);
/* Do an OS9_HOTKEY_MOUSE_*, its step in `step`; false for any other hotkey. */
bool os9_win_mouse_hotkey(os9_win_mgr_t *mgr, os9_hotkey_t hk, uint8_t step);
void os9_win_mouse_move(os9_win_mgr_t *mgr, int16_t dx, int16_t dy);
void os9_win_mouse_button(os9_win_mgr_t *mgr, uint8_t btn_idx, bool down);
void os9_win_mouse_tick(os9_win_mgr_t *mgr);

/* Plug the keyboard joystick in, or take it out (§7 M10); the status bar shows it. */
void os9_win_set_joystick(os9_win_mgr_t *mgr, os9_joy_mode_t mode);

/* The keys held for the stick (os9_keymap_t's `joy`), after each key and hotkey: the
 * stick has none in a window where the keyboard mouse has the arrows. */
void os9_win_joy_keys(os9_win_mgr_t *mgr, uint8_t keys);

/* The graphics pointer (GCSet, PutGC) as the display has it, or false if there is
 * none. It belongs to the window displayed, and goes anywhere on its screen. */
bool os9_win_pointer(const os9_win_mgr_t *mgr, os9_gfx_pointer_t *out);

/* The text cursor of the window displayed, if that is a graphics window with one
 * on. No other window on the screen shows its own (grfdrv.asm L157B). */
bool os9_win_gfx_cursor(const os9_win_mgr_t *mgr, os9_gfx_cursor_t *out);

/* Feed one OS-9 byte into window `w` (returns OS9_E_OK or OS-9 error code). */
uint8_t os9_win_put_byte(os9_win_t *w, os9_proc_t *proc, uint8_t ch);

/* Window-specific GetStat / SetStat handlers (wired into os9_scf_dev_t). */
uint8_t os9_win_getstt(os9_win_t *w, os9_proc_t *proc, uint8_t code);
uint8_t os9_win_setstt(os9_win_t *w, os9_proc_t *proc, uint8_t code,
                       os9_kernel_t *k);

/* Render one panel scanline `panel_y` (0..OS9_PANEL_H-1) of the foreground
 * window (plus optional 10 px status bar) into `out[OS9_PANEL_W]`.
 * Acquires mgr->lock briefly if configured. */
/* A redraw takes as long as a program takes to print several lines, so draw a text
 * window from a copy, or its top and bottom are from different moments. Call freeze
 * after os9_win_consume_dirty(): it returns the rows that changed in between, which
 * are to be drawn too. */
uint32_t os9_win_freeze(os9_win_mgr_t *mgr);
void     os9_win_thaw(os9_win_mgr_t *mgr);

void os9_win_render_panel_scanline(os9_win_mgr_t *mgr,
                                   const os9_win_status_info_t *status,
                                   uint16_t panel_y,
                                   uint16_t out[OS9_PANEL_W]);

/* Tell the display the time, for blinking text: it changes on the next
 * os9_win_consume_dirty(), from which the caller draws the rows that did. */
void os9_win_blink_tick(os9_win_mgr_t *mgr, uint64_t now_us);

/* Atomically snapshot and clear dirty state for the foreground window.
 * Sets `*out_full` if the entire panel needs redraw, `*out_status` if the
 * status bar needs redraw, and returns a 20-bit dirty 16px-band mask for
 * the content area (or 32-bit dirty text row mask if `*out_is_text`). */
uint32_t os9_win_consume_dirty(os9_win_mgr_t *mgr, bool *out_is_text,
                               bool *out_full, bool *out_status);

#endif /* PICO_OS9_WIN_H */
