/* config.h — every fixed capacity and compile-time geometry for pico-os9.
 *
 * src/core/ never includes a Pico SDK header and never calls malloc/free
 * (AGENTS.md, EL §2.1). Every static table size lives here.
 */
#ifndef PICO_OS9_CONFIG_H
#define PICO_OS9_CONFIG_H

/* ---- OS-9 Level 2 kernel capacities (design.md §3.3, §4) -------------- */

#define OS9_BLOCK_SIZE        8192u   /* 8 KB Level 2 physical RAM block      */
#define OS9_DAT_SLOTS         8u      /* 8 x 8 KB = 64 KB logical space       */
#define OS9_MAX_BLOCKS        1024u   /* 8 MB QSPI PSRAM = 1024 x 8 KB blocks */
#define OS9_SECTOR_SIZE       256u    /* OS-9 RBF logical sector size         */

#define OS9_MAX_PROCS         64u     /* concurrent OS-9 processes            */
#define OS9_MAX_PATHS         128u    /* system-wide open path descriptors    */
#define OS9_PROC_PATHS        16u     /* per-process open path table (NumPaths) */
#define OS9_MAX_PARKED        8u      /* data blocks F$ClrBlk took out, kept
                                       * until F$Exit/F$Chain (design.md §8 #28) */
#define OS9_MAX_MODS          256u    /* Module Directory entries             */
#define OS9_MAX_DEVS          32u     /* Device Table entries                 */
#define OS9_MAX_PIPES         16u     /* active PipeMan pipes                 */
#define OS9_PIPE_BUF_SIZE     1024u   /* bytes per pipe ring buffer           */
#define OS9_RBF_CACHE_SECTORS 64u     /* 16 KB SRAM sector cache              */
#define OS9_NET_CHANS         4u      /* /N1../N4                             */
#define OS9_NET_LISTENS       4u      /* `tcp listen`s at once                */
#define OS9_NET_CALLERS       4u      /* callers waiting for a `tcp join`     */
#define OS9_NET_HOST_MAX      63u     /* `tcp connect`'s host name            */
#define OS9_NET_CMD_MAX       127u    /* a command to /N                      */
#define OS9_WIFI_SSID_MAX     32u     /* 802.11's                             */
#define OS9_WIFI_PASS_MAX     63u     /* a WPA passphrase's                   */
#define OS9_PCF_PATH_MAX      128u    /* max normalized /sd relative path     */
#define OS9_PCF_MAX_DIRS      24u     /* interned /sd CWD/CXD directory slots */
#define OS9_PCF_MAX_FILES     6u      /* concurrent open /sd file handles     */
#define OS9_PCF_MAX_OPEN_DIRS 4u      /* concurrent open /sd dir cursors      */
#define OS9_PCF_FDINF_CACHE   64u     /* recent /sd dir entries for SS.FDInf  */
#define OS9_TPS               60u     /* OS-9 ticks per second (F$TPS)        */
#define OS9_MAX_VIRQS         16u     /* F$VIRQ polling table entries         */
#define OS9_MAX_TIMALMS       16u     /* F$TimAlm per-process tick alarms     */
#define OS9_TONE_QUEUE_LEN    16u     /* audio tone/bell FIFO (power of two)  */
#define OS9_SPEECH_RING       1024u   /* /ssp's samples ahead of the speaker,
                                       * 102 ms at 10 kHz (power of two)      */
#define OS9_SPEECH_START      256u    /* of them, before speech starts        */
#define OS9_SSP_FIFO          32u     /* characters the driver holds (ditto)  */

/* ---- Carrier board SPI PSRAM RAM disk (/r0, design.md §5.3) ----------- */

#define OS9_CARRIER_PSRAM_BYTES   (8u * 1024u * 1024u)
#define OS9_CARRIER_PSRAM_SECTORS (OS9_CARRIER_PSRAM_BYTES / OS9_SECTOR_SIZE)

/* ---- Display & windowing (design.md §6.1) ----------------------------- */

#define OS9_PANEL_W           320u
#define OS9_PANEL_H           320u
#define OS9_WIDE_W           640u    /* a 640-wide line, before it is 320 */
#define OS9_STATUS_BAR_H      10u     /* 10 px toggleable PicoCalc status bar */
#define OS9_MAX_WINDOWS       8u      /* /term (0) + /w1../w7 (1..7)          */
#define OS9_COCO3_MAX_ROWS    25u     /* grfdrv.asm MaxLines (200-line gfx)     */
#define OS9_WIN_TABLES        32u     /* CoWin's window tables (MaxWind): each */
                                      /* window in use takes one, each overlay */
                                      /* another (cowin.asm L07B0)             */
#define OS9_MAX_OVERLAYS      (OS9_WIN_TABLES - 1u) /* all windows' together */
#define OS9_MAX_ASCRNS        3u      /* SS.AScrn direct screens per window   */
#define OS9_VDG_GFX_BUFS      3u      /* $0F's screen and SS.AAGBf's two       */
#define OS9_MAX_GP_BUFS       512u    /* system Get/Put buffers (os9_mem)     */
#define OS9_GP_GRAIN          32u     /* small buffers share blocks in these  */
#define OS9_FFILL_STACK       141u    /* spans a fill may owe (GrfDrv's stack) */
#define OS9_FFILL_SPANS       20000u  /* spans a patterned fill may paint      */
#define OS9_TEXT_MAX_COLS     80u
#define OS9_TEXT_MAX_ROWS     32u
#define OS9_BLINK_US          146500u /* half a blink: GIME timer $0900, in lines */

/* ---- The keyboard joystick (design.md §6.2, §7 M10, §8 row 30) -------- */

/* What SS.Joy reads of an axis, 0 to 63, through JoyDrv's low-resolution search.
 * A stick at rest, or none in the port, reads 32 (XRoar's 32767). An analog run
 * is pico-coco3's: one place as it starts, then V0 places a second rising to V1
 * over RAMP_MS, and then V1. */
#define OS9_JOY_PLACES        64u
#define OS9_JOY_CENTRE        32u
#define OS9_JOY_V0            8u
#define OS9_JOY_V1            48u
#define OS9_JOY_RAMP_MS       600u
#define OS9_JOY_TICK_HZ       60u     /* os9_win_mouse_tick, the kernel's clock */

/* ---- Inter-core rings (power of two; design.md §3.3, §3.4) ------------ */

#define OS9_KEY_RING          64u     /* southbridge key events (FIFO is 31)  */
#define OS9_LOG_RING          2048u   /* Core 0 -> Core 1 UART log ring       */
#define OS9_LOG_LINE          240u    /* max formatted log line length        */

/* ---- Boot configuration (/os9/os9.ini) & M9 benchmark (design.md §7 M9) - */

#define OS9_INI_DRIVES        4u      /* /d0 .. /d3                           */
#define OS9_INI_PATH_MAX      96u     /* max SD path length in os9.ini        */
#define OS9_INI_MAX_BYTES     2048u   /* max /os9/os9.ini file size           */
#define OS9_BENCH_SLOTS       4u      /* 4 x 8 KB = 32 KB benchmark arena     */

#endif /* PICO_OS9_CONFIG_H */
