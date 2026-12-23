# pico-os9: design

A native **NitrOS-9 Level 2–compatible operating system** for the
**ClockworkPi PicoCalc** (with a Pimoroni Pico Plus 2 or Pico Plus 2 W),
written in C against the Raspberry Pi Pico SDK. The OS-9 kernel,
scheduler, memory manager, file managers, window/graphics engine and
device drivers run **natively in ARM** on the RP2350B, while each user
process executes unmodified **MC6809 or HD6309 NitrOS-9 Level 2
binaries** inside a lightweight per-process virtual machine whose
`SWI2` system calls trap directly into the ARM kernel.

**Status: M0–M10 complete**, M9 on 2026-12-11 and M10 on 2026-12-17. Core scoping
decisions (§1, §5) are approved; M0–M10 passed both host CTest and real
PicoCalc hardware verification (`docs/milestones.md`).
Guest ABI facts taken from memory rather than verified directly against
NitrOS-9 sources or executed binaries are tracked in §8 and must be
settled before becoming constants.

Companion documents in this directory:

- `hardware-notes.md`: the authority on the PicoCalc. Cited as **HW §N**.
  Copied from `pico-coco3` on 2026-12-10.
- `emulator-lessons.md`: what `pico-atom`, `pico-jupiter-ace`,
  `pico-oric` and `pico-coco` taught about writing C firmware for the
  PicoCalc. Cited as **EL §N**. Copied from `pico-coco3` on 2026-12-10.
- `milestones.md`: dated verification record of each completed milestone
  (EL §14.3).

Sibling projects are cited as **CoCo3** (`BlairLeduc/pico-coco3`),
**CoCo** (`BlairLeduc/pico-coco`), and **Starter**
(`BlairLeduc/picocalc-text-starter`). Upstream NitrOS-9 sources at
`nitros9project/nitros9` are cited as **NitrOS-9** (`defs/os9.d`, etc.).

---

## 1. Vision and architecture summary

`pico-coco3` already boots NitrOS-9 3.3.0 Level 2 by emulating a full
Tandy Color Computer 3 (MC6809E/HD6309, GIME, PIAs, WD1793). That gives
exact CoCo 3 hardware compatibility, but binds NitrOS-9 to CoCo 3
constraints: a 1.79 MHz CPU ceiling, GIME video modes scaled to the
panel, matrix-emulated keyboard input, and emulated floppy controllers.

`pico-os9` takes the complementary approach — a **paravirtualized /
hybrid-kernel OS-9** built specifically for the PicoCalc:

1. **ARM-native kernel and I/O subsystem.** The kernel, memory manager,
   module directory, preemptive process scheduler, RBF/SCF/PipeMan/PCF
   file managers, window/graphics renderer, and PicoCalc peripheral
   drivers are native ARM C. Every `SWI2` system call, filesystem read,
   and graphics primitive runs at full RP2350B speed (150–300 MHz).
2. **Per-process 6809/6309 VM.** Each OS-9 process owns a lightweight
   MC6809 / HD6309 CPU context (reusing CoCo3's XRoar-verified
   `mc6809.c` / `hd6309.c` core) and an 8-slot × 8 KB logical address
   map (64 KB). Executing `SWI2` traps directly into ARM without
   emulating GIME MMU registers, hardware IRQs, or CoCo I/O chips.
3. **Pure OS-9 Level 2 ABI.** The target is the vast library of well-behaved
   NitrOS-9 Level 2 6809 and 6309 userland software (`shell`, file and
   system utilities, `BASIC09`/`RunB`, Microware C, `RMA`/`RLink`,
   editors, `WindInt`/`GrfDrv` graphics and windowing apps). Programs
   that bypass OS-9 to bang CoCo 3 hardware registers directly are out
   of scope (they belong on `pico-coco3`).
4. **First-class PicoCalc hardware.**
   - **8 MB Pimoroni Pico Plus 2 QSPI PSRAM** → OS-9 Level 2 physical
     RAM (1,024 × 8 KB blocks for processes, shared reentrant modules,
     and window framebuffers).
   - **8 MB PicoCalc carrier board SPI PSRAM (`APS6404L`)** → dedicated
     high-speed OS-9 RBF RAM disk (`/r0`, 32,768 × 256-byte sectors).
   - **SD card** → both standard OS-9 RBF disk images (`.dsk`/`.vhd` in
     `/os9/`, mounted as `/h0`, `/d0`–`/d3`) and a native FAT32 file
     manager (`DT.PCF`) mounted at `/sd` for effortless host file
     exchange.
   - **320×320 RGB565 IPS panel** → CoCo 3 `WindInt`/`GrfDrv` screen
     types plus native PicoCalc text (40×32, 53×32, 64×32, 80×32) and
     full-panel 320×320 graphics (16-color, 256-color, RGB565).
   - **Native I²C keyboard, stereo PWM audio, USB-C UART0 (`/t1`), and
     optional DS3231 RTC (`i2c0`).**

```
+-----------------------------------------------------------------------+
|  User Processes (unmodified NitrOS-9 Level 2 6809 & 6309 binaries)    |
|  [shell (PID 2)]  [basic09 (PID 3)]  [dir (PID 4)]  [more (PID 5)]    |
|   6809/6309 VM     6809/6309 VM       6809/6309 VM   6809/6309 VM     |
|   8x8KB DAT map    8x8KB DAT map      8x8KB DAT map  8x8KB DAT map    |
+---------|----------------|------------------|--------------|----------+
          +----------------+------ SWI2 ------+--------------+
                                    |
+-----------------------------------v-----------------------------------+
|  src/core/ — Portable ARM OS-9 Kernel (zero Pico SDK headers)         |
|  +---------------+ +--------------+ +--------------+ +--------------+ |
|  | Process &     | | 8 KB Block   | | Module Dir   | | Signals,     | |
|  | Scheduler     | | Allocator    | | & CRC-24     | | VIRQ, Clock  | |
|  +---------------+ +--------------+ +--------------+ +--------------+ |
|  +---------------+ +--------------+ +--------------+ +--------------+ |
|  | RBF (DT.RBF)  | | PCF (DT.PCF) | | SCF (DT.SCF) | | PipeMan      | |
|  | .dsk/.vhd,/r0 | | FAT32 (/sd)  | | WindInt/Grf  | | (/pipe)      | |
|  +---------------+ +--------------+ +--------------+ +--------------+ |
+-----------------------------------|-----------------------------------+
                                    | HAL (block, fat, display, kbd,
                                    |      uart, audio, rtc, time)
+-----------------------------------v-----------------------------------+
|  src/port/ — RP2350B / PicoCalc Platform Layer                        |
|  Core 0: Kernel + VM scheduler    | Core 1: LCD DMA (spi1), I2C kbd,  |
|  QSPI PSRAM (8 MB, 0x11000000)    |   SD/FatFs (spi0), PWM audio,     |
|  Carrier PSRAM (8 MB, PIO SPI)    |   UART0 (/t1 & log), DS3231 RTC   |
+-----------------------------------------------------------------------+
```

---

## 2. What carries over vs what is new

### 2.1 Carried over from `pico-coco3`, `pico-coco`, and `picocalc-text-starter`

- **MC6809E / HD6309E interpreter** (`CoCo3 src/core/mc6809.c`,
  `hd6309.c`, `mc6809.h`): single-source dual build verified instruction
  for instruction against XRoar. Adapted so memory access goes through a
  flat 8-entry DAT pointer array instead of CoCo 3's GIME/bus timing
  hooks, and `$10 $3F` (`SWI2`) invokes the ARM syscall trap directly.
- **Portable core / port split** (`EL §2.1`): `src/core/` never includes
  an SDK header and never calls `malloc`/`free`. Everything in
  `src/core/` builds on macOS/Linux under `-std=c11 -Wall -Wextra -Werror`
  and runs under CTest via `test_util.h`.
- **PicoCalc board & peripheral drivers** (`CoCo3 src/port/`):
  `board.c` (RP2350B clocking, voltage rail, QSPI PSRAM round-trip
  verification), `lcd.c` (ST7365P SPI1 DMA presenter obeying the 40 ns
  CS-high rule), `southbridge.c` / `kbd.c` (I²C1 10 kHz), `sd.c` /
  `diskio.c` / FatFs (`spi0`), `audio.c` (chained PWM5 DMA ring),
  `rtc.c` (DS3231 on `i2c0`), `log.c` (Core 0 → Core 1 lock-free ring).
- **Bitmap fonts** (`Starter drivers/font-5x10.c`, `font-8x10.c`, plus a
  crisp 4×10 font for native 80-column text and 6×10 for 53-column text).
- **NitrOS-9 disk acquisition for tests** (`CoCo3 tools/fetch-os9.sh`):
  fetches official NitrOS-9 3.3.0 Level 2 6809 and 6309 disks by SHA-1
  into `roms/` (never committed) as real-world integration fixtures.

### 2.2 New in `pico-os9`

- **Native ARM OS-9 Level 2 Kernel** (`src/core/os9_*.c`): physical block
  allocator, module directory, process table, preemptive scheduler,
  signal delivery into guest stacks, syscall dispatcher, synthetic Level 2
  kernel views (`F$GPrDsc`, `F$GModDr`, `F$GBlkMp`, `F$CpyMem`).
- **Native ARM File Managers**:
  - `fm_rbf.c` (`DT.RBF`): full OS-9 Random Block File Manager over
    256-byte sectors (LSN 0 ID sector, allocation bitmap, FD sectors,
    48-entry segment lists, 32-byte directory entries, raw `@` access).
  - `fm_pcf.c` (`DT.PCF`): OS-9-to-FAT32 bridge mounting `/sd` with
    synthesized OS-9 directory entries so standard OS-9 tools operate on
    SD files seamlessly.
  - `fm_scf.c` (`DT.SCF`): full OS-9 SCF line editing, pause, echo,
    signal characters, and `GetStat`/`SetStat`.
  - `fm_pipe.c` (`DT.Pipe`): named and unnamed pipes (`/pipe`).
- **Native Window & Graphics Engine** (`src/core/win.c`, `grf.c`):
  multiple concurrent windows (`/term`, `/w`, `/w1`–`/w7`), CoCo 3
  `WindInt`/`GrfDrv` `$1B`/`$1F` escape sequences, 2D primitives,
  Get/Put buffers, and PicoCalc-native 320×320 text and graphics modes.
- **Carrier Board SPI PSRAM Driver** (`src/port/carrier_psram.c` +
  `carrier_psram.pio`): PIO SPI driver for the ClockworkPi PicoCalc
  mainboard's 8 MB APS6404L PSRAM on GP20/GP21/GP2/GP3, exposed as a
  256-byte sector block device for `/r0`.

---

## 3. Hardware architecture, pin map, and memory budget

### 3.1 Target hardware

Primary target: **Pimoroni Pico Plus 2** or **Pico Plus 2 W** (RP2350B,
dual Cortex-M33, 520 KB internal SRAM, 16 MB flash, 8 MB QSPI PSRAM on
QMI CS1 / GP47) installed in a **ClockworkPi PicoCalc** carrier board
(320×320 ST7365P LCD, STM32 southbridge keyboard/power, stereo PWM
audio, SD slot, 8 MB APS6404L SPI PSRAM).

Operating clock target: **150 MHz default** (with an optional 250–300 MHz
profile once measured; `main()` always sets the core rail explicitly per
HW §3, and QMI PSRAM timing is always verified with a full round-trip
clean/invalidate before use per HW §2.4).

### 3.2 GPIO allocation

Settled with the owner on 2026-12-10 to accommodate the carrier board's
SPI PSRAM without conflicting with the debug/serial strategy:

| GP | Peripheral | Role in `pico-os9` | Notes |
|---:|---|---|---|
| 0, 1 | `uart0` | USB-C CH340C serial — OS-9 `/t1` (and optional boot/debug log) | Default PicoCalc USB-C port (HW §1.1) |
| 2 | PIO SPI | Carrier PSRAM MOSI (`APS6404L` SI) | Dedicated to `/r0` RAM disk |
| 3 | PIO SPI | Carrier PSRAM MISO (`APS6404L` SO) | Dedicated to `/r0` RAM disk |
| 4, 5 | `i2c0` (or `uart1`) | Optional DS3231 RTC (`i2c0`) by default; compile-time `UART1` debug log (`-DPICO_OS9_DEBUG_UART1=ON`) | Never both simultaneously |
| 6, 7 | `i2c1` | Southbridge (keyboard, battery, backlights, power), 10 kHz, addr `0x1F` | Owned by Core 1 (HW §6) |
| 8, 9 | — | Free | — |
| 10–15 | `spi1` + GPIO | ST7365P 320×320 LCD (SCK/TX/RX/CS/DCX/RST), 25–75 MHz DMA | Owned by Core 1 (HW §4) |
| 16–19, 22 | `spi0` + GPIO | SD card (MISO/CS/SCK/MOSI + active-low CD pull-up) | Single-owner access (HW §7.1) |
| 20 | PIO SPI | Carrier PSRAM CS (`APS6404L` CE#) | Dedicated to `/r0` RAM disk |
| 21 | PIO SPI | Carrier PSRAM SCK (`APS6404L` SCLK) | Dedicated to `/r0` RAM disk |
| 23–25, 29 | *board* | SMPS / CYW43 / LED / VSYS | Managed by board definition |
| 26, 27 | `PWM5 A/B` | Stereo PWM audio (bell, `SS.Tone`, future `/snd`) | Chained DMA IRQ, prio `0x40` (HW §5) |
| 28 | — | Free (ADC2) | — |
| 47 | QMI CS1 | Pimoroni Plus 2 / Plus 2 W 8 MB QSPI PSRAM | Mapped `0x11000000` cached / `0x15000000` uncached (HW §2.4) |

> **Carrier PSRAM verification note (§8):** Pin mapping (`CS=20, SCK=21,
> MOSI=2, MISO=3`) is taken from ClockworkPi's `picocalc_helloworld`
> `CMakeLists.txt`. Verify against the board's schematic and a real
> round-trip test in M0 before trusting `/r0` data.

### 3.3 Memory architecture (three-tier hierarchy)

| Tier | Medium | Capacity | Role |
|---|---|---:|---|
| Tier 0 (Hot) | RP2350B internal SRAM | 520 KB | ARM kernel tables, hot CPU interpreter (`__not_in_flash_func`), RBF/FAT sector cache, LCD scanline/dirty buffers, audio DMA ring, stacks, inter-core rings |
| Tier 1 (Main RAM) | Plus 2 QSPI PSRAM | 8 MB | OS-9 Level 2 physical 8 KB block pool (processes, shared reentrant modules, Get/Put buffers) + per-screen backing framebuffers |
| Tier 2 (RAM Disk) | Carrier SPI PSRAM | 8 MB | OS-9 RBF RAM disk `/r0` (32,768 × 256-byte sectors, block-accessed over PIO SPI; zero XIP cache contention) |
| Tier 3 (Storage) | MicroSD card | GBs | FAT32 host filesystem (`/sd`) containing `/os9/` RBF images (`/h0`, `/d0`–`/d3`) and `/os9/os9.ini` |

#### SRAM budget (520 KB internal SRAM — initial estimate)

| Consumer | Estimate | Notes |
|---|---:|---|
| Hot CPU interpreter (`mc6809` + `hd6309`, `IDX_OUTLINE=ON`) | ~36 KB | Measured ~34 KB in CoCo3 (CoCo §7.5) |
| Kernel tables (64 procs, 128 paths, 256 mod dir entries, 32 devices, 16 pipes) | ~64 KB | Fixed capacities in `src/core/config.h` |
| RBF sector cache (64 × 256 B) + FatFs work buffers | ~24 KB | Reduces SD card round trips |
| LCD presenter DMA line buffers (2 × 320 × 2 B × 16 rows) + text scratch | ~24 KB | Ping-pong DMA in SRAM (HW §4, §2.4) |
| Audio DMA ring (power-of-two aligned) + PCM state | ~8 KB | HW §5 |
| Inter-core queues (kbd, display, SD I/O, log ring) | ~12 KB | Lock-free SPSC rings |
| Core 0 & Core 1 stacks + SDK/FatFs BSS | ~40 KB | Both cores have dedicated stacks |
| **Total estimated SRAM** | **~208 KB** | **~312 KB headroom** for SRAM caching / future Wi-Fi or accelerators |
| **Measured (M9, 2026-12-11)** | **~241 KB `.bss` + ~104 KB `.time_critical`/`.data` (`~345 KB` total)** | `text=323,660 B`, `bss=246,960 B` (includes 32 KB `pcalc bench` SRAM buffer); stacks `2,172/4,096 B` Core 0, `932/4,096 B` Core 1; ~175 KB SRAM headroom |
| **Measured (2026-12-22)** | **~411 KB, or ~453 KB with Wi-Fi** | `.bss` and everything before it end at `0x20066CC8` (`__end__`), below the stacks' scratch banks at `0x20080000`: 103,224 B (~101 KB) free. `dev-w`, with Wi-Fi, ends at `0x20071380`: 60,544 B (~59 KB) free |

#### QSPI PSRAM layout (8 MB = 1,024 × 8 KB blocks)

| Region | Size | Blocks | Purpose |
|---|---:|---:|---|
| OS-9 Physical RAM Pool | 6 MB | 768 × 8 KB | Process data/stack blocks, loaded OS-9 modules (shared across processes), Get/Put graphic buffers |
| Window Framebuffer Pool | 2 MB | 256 × 8 KB | Up to 8–16 simultaneous windows (a 320×320 256-color window is 100 KB; a 320×320 RGB565 window is 200 KB; text windows take ~6 KB) |

Both pools can even share a single unified 1,024-block 8 KB allocator
so graphics-heavy workloads and process-heavy workloads naturally share
the full 8 MB without artificial wall waste! (We still enforce a soft
reserve so windows cannot starve the kernel or shell.)

### 3.4 Dual-core division of labor

Following the hardware invariants in HW §9.7 and §10:

- **Core 0 — OS-9 Kernel & 6809/6309 VM Scheduler:**
  - Runs the OS-9 scheduler loop and executes guest process time slices.
  - Handles all `SWI2` system calls in ARM C.
  - Owns the 60 Hz OS-9 tick counter (`F$TPS = 60`, driven by a hardware
    alarm or monotonic `time_us_64()` check between slices).
  - Never calls `printf`, never touches `spi1` (LCD) or `i2c1`
    (southbridge), and never masks interrupts for long spans.
  - Submits SD card / FatFs block requests to Core 1 (or acquires a
    well-defined I/O handoff) and reads carrier PSRAM `/r0` directly via
    its dedicated PIO state machine (no shared bus with Core 1).
- **Core 1 — PicoCalc Presenter & Peripheral Controller:**
  - Owns `spi1` (LCD): tracks dirty tiles/rows of the active window and
    streams RGB565 updates via DMA without stalling Core 0.
  - Owns `i2c1` (southbridge): polls keyboard FIFO, decodes keys and
    hotkeys (`F3`–`F5`, §6.2), tracks
    battery state, and pushes key/signal events to Core 0.
  - Owns `spi0` (SD card / FatFs): services Core 0's sector and FAT32
    file requests while keeping every SD wait bounded well below the
    southbridge's 2.5 s watchdog (HW §7.1).
    Core 0 stands still meanwhile, so a redraw (about 30 ms for the whole
    panel) looks for a request every 16 lines, for up to 15 ms in all. Disk
    images use FatFs's fast seek, with room to map 255 pieces of each.
  - Owns `uart0` / debug log drain and `i2c0` (DS3231 RTC).
  - Never calls `sleep_us`/`sleep_ms` (uses `busy_wait_us_32` per HW §9.7).

---

## 4. Per-process 6809/6309 VM & OS-9 Level 2 ABI

### 4.1 Process address space & DAT mapping

Every OS-9 process sees a standard 64 KB logical address space divided
into **8 logical slots of 8 KB** (`$0000`, `$2000`, `$4000`, `$6000`,
`$8000`, `$A000`, `$C000`, `$E000`), mirroring OS-9 Level 2's DAT:

```c
typedef struct {
    uint16_t block[8];      /* physical 8 KB block ID, or OS9_DAT_FREE (0xFFFF) */
    uint8_t *ptr[8];        /* direct pointer into PSRAM/RAM, or NULL           */
    uint8_t  prot[8];       /* R/W vs R/O (shared reentrant code modules)       */
} os9_dat_t;
```

- **Memory access speed:** A guest read at logical address `addr` is:
  ```c
  uint8_t *p = proc->dat.ptr[addr >> 13];
  return p ? p[addr & 0x1FFF] : os9_vm_fault_read(proc, addr);
  ```
  No GIME register decoding, no I/O address range checks (`$FF00–$FFFF`
  is normal unmapped/protected space unless explicitly mapped), and no
  PIA/timer catch-up on every read/write! The exceptions cost the fast
  path nothing, as only a read or write the DAT refuses goes the slow way:
  a write to `$FF00–$FFFF` is dropped (§8 #19); a write to a module's R/O
  slot lands, and a read from an empty slot gives `$FF`, as NitrOS-9 protects
  nothing; only a fetch from an empty slot, or a write to one, is a fault
  (§8 #29).
- **Level 2 slot growth convention:**
  - **Data / stack** starts at logical `$0000` (slot 0) and grows upward
    as `F$Mem` allocates additional 8 KB blocks (`F$FreeLB` convention).
  - **Code modules** (`F$Fork`, `F$Chain`, `F$Link`, `F$Load`) are mapped
    from the highest available slots downward (`$E000`, `$C000`, ... —
    `F$FreeHB` convention) so `F$Mem` can expand process data contiguously
    from `$0000` up to 48–56 KB without colliding with mapped code!
  - **Shared reentrant modules:** Multiple processes linking the same
    module (e.g. `shell`, `runb`, `grfdrv`, data modules) share the
    **same physical 8 KB block(s)** in PSRAM, with per-process DAT link
    counts (`P$Links`) tracked just like real OS-9 Level 2.

### 4.2 MC6809 and HD6309 support

We build both `mc6809_run` and `hd6309_run` from the single verified
source (CoCo3's pattern):

- **Per-process CPU mode selection:**
  - A module whose `M$Type` language nibble is `Obj6309` (`7`) or whose
    `M$Revs` has `ModNat` (`$20`) runs on the **HD6309** interpreter with
    `MD.NM = 1` (native mode).
  - A standard `Objct` (`1`) module runs on the configured system CPU
    (default **HD6309** in native or emulation mode, or strict **MC6809**
    when configured for strict 6809 compatibility). Note: standard
    NitrOS-9 6309 distributions run `Objct` (`1`) commands on a 6309 in
    native mode unless a binary specifically relies on 6809-only stack
    frame size (`CC.E=1` stacks 12 bytes on 6809 / 6309-emu vs 14 bytes
    with `W` on 6309-native!). Making the CPU mode (`6309-native`,
    `6309-emu`, `6809`) configurable in `os9.ini` AND selectable per
    module handles both 6809 and 6309 NitrOS-9 disk distributions cleanly.
- **No cycle-rate throttle by default:** Because there is no hardware
  video scanline or 1.79 MHz bus tied to the CPU, guest processes run at
  full RP2350B speed (initial estimate: ~10–25 MHz 6809 equivalent;
  **measured in M9, 2026-12-11** on Pimoroni Pico Plus 2 W, RP2350B rev 2,
  Arm GCC 15.2 `-O3`, `PICO_OS9_RAM_TIER=2`, `IDX_OUTLINE=ON`, zero hot
  SRAM-to-flash veneers, deterministic oracle checksums `0x9357`/`0x4468`
  matching host):

  | Metric (M9 measured, 2026-12-11) | 150 MHz (`1.10 V`) | 300 MHz (`1.20 V`) | Notes |
  |---|---:|---:|---|
  | Boot to `Shell+` prompt | 977–979 ms | **901–950 ms** | QSPI PSRAM check 48.8 ms (`75 MHz`) → 34.6 ms (`100 MHz`) |
  | 6809 tight (256 B) SRAM / PSRAM | 4.65 / 4.65 MHz | **9.35 / 9.35 MHz** | 2.6× / 5.2× real CoCo 3 |
  | 6309-nat tight (256 B) SRAM / PSRAM | 3.98 / 3.98 MHz | **8.00 / 8.00 MHz** | Fewer guest cycles for same work (4.5× CoCo 3 6309) |
  | 6809 sweep (28 KB > 16 KB XIP) SRAM / PSRAM | 5.70 / 5.53 MHz | **11.46 / 10.94 MHz** | PSRAM cost: 3.0% @ 150, 4.5% @ 300 |
  | 6309-nat sweep (28 KB > 16 KB XIP) SRAM / PSRAM | 4.90 / 4.76 MHz | **9.84 / 9.42 MHz** | PSRAM cost: 2.9% @ 150, 4.3% @ 300 |
  | Core 1 continuous 34.8 FPS LCD blit (6309 PSRAM) | −0.3% / −0.8% | −0.3% / −1.0% | Negligible XIP contention |
  | Carrier PSRAM `/r0` (`75 MHz fudge`, `bad=0`) | 4.24 W / 3.48 R (5.19 live) MB/s | **5.18 W / 4.66 R (5.89 live) MB/s** | 2-stage PIO sync @ `>=250 MHz` + `>=20 ns` `tCPH` |
  | PWM5 audio (`36,621 Hz`, `aud_late`) | 0 (`TOP=2047`, 11-bit) | 0 (`TOP=4095`, 12-bit) | Die temp 22–30 °C |

  An optional per-process or global speed cap can be added later if any
  game runs too fast.

- **Held to XRoar.** `test_mc6809_oracle` and `test_hd6309_oracle` run every
  opcode, documented or not, on random registers against XRoar 1.13's own
  CPUs: registers, cycles, writes, and no read the chip does not make. The
  traps of §4.3 must come exactly where the chip's do, for the same reason.
  They are pico-coco3's oracles less its interrupt tests, since the VM
  asserts no interrupt line. Ported 2026-12-12; until then the core was
  verified in pico-coco3 and not here.

### 4.3 `SWI2` system call trap, `SWI`/`SWI3`, and signals

1. **`SWI2` (`$10 $3F <func>`):**
   - Intercepted directly inside the VM loop before pushing a 6809
     hardware interrupt frame.
   - Reads the 1-byte OS-9 function code at `PC`, increments `PC`, and
     calls `os9_syscall(sys, proc, func)`.
   - On completion, updates guest registers in `proc->cpu` and sets
     `CC.C = 0` (success) or `CC.C = 1, B = err` (error).
   - If the syscall blocks (`F$Wait`, `F$Sleep`, blocking `I$Read`/
     `I$ReadLn`/`I$Write`), the kernel transitions `proc->state` to
     `PROC_WAIT_*`, saves any partial I/O cursor in the ARM process
     descriptor, and returns `VM_YIELD` to the scheduler so another
     process runs immediately.
   - **No guest kernel stack needed:** System calls execute on Core 0's
     native ARM stack; guest `S` is completely untouched during `SWI2`.
2. **`SWI` (`$3F`) and `SWI3` (`$11 $3F`):**
   - Processes can install custom `SWI` / `SWI3` handlers with `F$SSWI`
     (used heavily by `BASIC09`, debuggers, and language runtimes).
   - When invoked, the VM pushes a real MC6809 (12-byte) or HD6309-native
     (14-byte) `E=1` interrupt frame onto the guest `S` stack and jumps
     to `proc->swi_vec` / `proc->swi3_vec`. `RTI` naturally restores all
     registers and resumes.
3. **Signals (`F$Send`, `F$Icpt`):**
   - `S$Kill` (`0`): terminates the target process immediately (cannot be
     intercepted).
   - `S$Wake` (`1`): wakes a sleeping process (cannot be intercepted;
     discarded if already awake).
   - `S$Abort` (`2`), `S$Intrpt` (`3`), `S$Window` (`4`), and user
     signals (`$05`–`$FF`):
     - If the process installed a signal intercept (`F$Icpt`, `SigVec != 0`),
       the kernel pushes an `E=1` frame onto the guest `S` stack, sets
       `B = signal`, `U = SigDat`, `PC = SigVec`, and marks the process
       in-signal (or queues additional signals). When the handler executes
       `RTI`, the interrupted execution resumes transparently!
     - If no intercept is installed (and signal is `S$Abort` or
       `S$Intrpt`, or any unintercepted fatal signal — verify exact OS-9
       rules in §8), the process terminates with exit status = signal.
4. **Initial register state on `F$Fork` / `F$Chain` (§8 #2, settled):**
   - Process data memory starts at `$0000` (`U = $0000`, `DP = $00`),
     sized to `max(M$Mem, requested_pages * 256)` rounded up to a
     256-byte page boundary (`P$PagCnt * 256`), with `Y = P$PagCnt << 8`
     (page-rounded logical top).
   - `R$Y` bytes of parameter data are copied verbatim from caller `U`
     to `X = Y - param_len` (`D = param_len`; `$0D` termination is added
     by the shell, not `F$Fork`).
   - `S = X` (stack grows down from just below the parameter area).
   - `PC = mod_logical_addr + M$Exec`.
   - `CC = $80` (`Entire` bit set, `I` and `F` clear in user mode).

### 4.4 OS-9 Level 2 system call coverage

All user-mode `F$` and `I$` calls defined in NitrOS-9 `defs/os9.d` are
categorized into implementation tiers:

#### Tier A — Core Process, Memory, Module & Utility Calls (M2–M3)

| Code | Call | Behavior in ARM kernel |
|---:|---|---|
| `$00` | `F$Link` | Find module in Module Directory by name/type, map into caller DAT, increment link count |
| `$01` | `F$Load` | Open module file (via exec dir or path), validate `$87CD` + parity + CRC-24, load all concatenated modules into PSRAM, link primary |
| `$02` | `F$UnLink` | Decrement module link count, unmap from caller DAT, free PSRAM blocks when count hits 0 |
| `$03` | `F$Fork` | Allocate child PID, copy inherited paths (0–2 + CWD/CXD) & params, link/load primary module, enqueue child |
| `$04` | `F$Wait` | Block until a child exits (or return immediately if zombie child exists), return child PID & exit status |
| `$05` | `F$Chain` | Replace current process's module, data area, and params in place (same PID & open paths) |
| `$06` | `F$Exit` | Close all paths, unlink all modules, free data blocks, notify parent (`F$Wait`), reparent orphans to PID 1 |
| `$07` | `F$Mem` | Query (`D=0`) or resize process data area (allocating/freeing 8 KB DAT blocks as needed) |
| `$08` | `F$Send` | Deliver signal `B` to process `A` (wake, queue intercept, or terminate) |
| `$09` | `F$Icpt` | Register signal intercept routine `X` and data pointer `U` |
| `$0A` | `F$Sleep` | Suspend process for `X` ticks (`0` = infinite until signal, `1` = yield time slice, `>1` = `X-1` ticks; returns remaining ticks in `X`, §8 #3) |
| `$0C` | `F$ID` | Return PID in `A` and User ID in `Y` |
| `$0D` | `F$SPrior` | Set priority `B` of process `A` |
| `$0E` | `F$SSWI` | Set per-process `SWI`/`SWI2`/`SWI3` vector (`A=1` SWI, `A=2` SWI2, `A=3` SWI3) |
| `$0F` | `F$PErr` | Write formatted `ERROR #nnn` message to path 2 (stderr) |
| `$10` | `F$PrsNam` | Parse OS-9 pathlist component (`/` separator, high-bit or control-char delimited) |
| `$11` | `F$CmpNam` | Case-insensitive comparison of two OS-9 names (high-bit terminated) |
| `$12`–`$14` | `F$SchBit`, `F$AllBit`, `F$DelBit` | Bitmap search/allocate/deallocate utilities (used by `format`, `dcheck`, `free`) |
| `$15`–`$16` | `F$Time`, `F$STime` | Get/set 6-byte system date/time (`YY MM DD HH MM SS`), synced with DS3231 RTC if present |
| `$17` | `F$CRC` | Accumulate OS-9 24-bit CRC (polynomial `$800063`) |
| `$18` | `F$GPrDsc` | Synthesize exact 512-byte Level 2 Process Descriptor into caller buffer (supports `procs`) |
| `$19` | `F$GBlkMp` | Synthesize System Block Map into caller buffer (supports `mfree`) |
| `$1A` | `F$GModDr` | Synthesize Level 2 Module Directory table into caller buffer (supports `mdir`) |
| `$1B` | `F$CpyMem` | Copy bytes from another physical/synthetic DAT block into caller buffer (supports `mdir`, `procs`, `ident`) |
| `$1C` | `F$SUser` | Set process User ID |
| `$1D` | `F$UnLoad` | Unlink/unload module by name and type |
| `$1E`, `$26` | `F$Alarm`, `F$TimAlm` | Real-time clock alarms (M7) |
| `$21`, `$22` | `F$NMLink`, `F$NMLoad` | Non-mapping link/load (returns header info without consuming caller DAT slots) |
| `$25` | `F$TPS` | Return system ticks per second (`60`) in `D` |
| `$27` | `F$VIRQ` | Virtual IRQ timer support for software timers (M7) |
| `$2E` | `F$VModul` | Validate module header/CRC in memory and enter into Module Directory |
| `$4F`, `$50` | `F$MapBlk`, `F$ClrBlk` | Map `B` blocks from block `X` into the highest free slots (`U` = address), holding them while mapped; empty `B` slots from `U` (§8 #28) |

#### Tier B — I/O System Calls (M3–M7)

| Code | Call | Behavior in ARM kernel |
|---:|---|---|
| `$80`, `$81` | `I$Attach`, `I$Detach` | Device table attach/detach |
| `$82` | `I$Dup` | Duplicate open path number (increments kernel Path Descriptor refcount) |
| `$83` | `I$Create` | Create new file on RBF or PCF (`/sd`) |
| `$84` | `I$Open` | Open existing file, directory, pipe, window, or device |
| `$85` | `I$MakDir` | Create directory on RBF or PCF (`/sd`) |
| `$86` | `I$ChgDir` | Change process current working directory (`READ.`/`WRITE.`) and/or execution directory (`EXEC.`) |
| `$87`, `$90` | `I$Delete`, `I$DeletX` | Delete file from CWD or CXD |
| `$88` | `I$Seek` | Set 32-bit file position (`X` high 16 bits, `U` low 16 bits) |
| `$89`, `$8B` | `I$Read`, `I$ReadLn` | Binary read / CR-terminated line read (with SCF line editing on SCF devices) |
| `$8A`, `$8C` | `I$Write`, `I$WritLn` | Binary write / CR-terminated line write |
| `$8D`, `$8E` | `I$GetStt`, `I$SetStt` | Path status queries and control (`SS.Opt`, `SS.Ready`, `SS.Size`, `SS.Pos`, `SS.EOF`, `SS.DevNm`, `SS.FD`, `SS.SSig`, `SS.Relea`, `SS.Cursr`, `SS.ScSiz`, `SS.KySns`, `SS.ComSt`, `SS.Palet`, `SS.ScTyp`, `SS.FBRgs`, `SS.DfPal`, `SS.Tone`, `SS.Mouse`, `SS.MsSig`, `SS.DSize`, `SS.Lock`, etc.) |
| `$8F` | `I$Close` | Decrement Path Descriptor refcount; flush/close device when 0 |
| `$91` | `I$ModDsc` | Modify device descriptor parameters in memory (NitrOS-9 EOU extension) |

### 4.5 Synthesizing kernel internals for `procs`, `mdir`, `mfree`

Real OS-9 system utilities inspect kernel state using `F$GPrDsc`,
`F$GModDr`, `F$GBlkMp`, and `F$CpyMem` (for example, `mdir` calls
`F$GModDr` to fetch the 8-byte Module Directory entries, then calls
`F$CpyMem` with each entry's `MD$MPDAT` block number and `MD$MPtr`
offset to read the module's name and header bytes).

Because our kernel stores modules cleanly inside the 8 KB PSRAM block
pool (each module starts at a known `(block_id, offset)`), `F$GModDr`
and `F$CpyMem` work **naturally without hacks**:
- `F$GModDr` emits genuine 8-byte Level 2 entries (`MD$MPDAT` = virtual
  DAT-image handle, `MD$MBSiz`, `MD$MPtr`, `MD$Link`) and a synthetic
  DAT table slice so `mdir` reads the real module header directly out of
  PSRAM via `F$CpyMem`.
- `F$GPrDsc` serializes our ARM `os9_proc_t` into the exact 512-byte
  `P$*` layout from `defs/os9.d` (`P$ID` through `P$TimBeg`).
- `F$GBlkMp` reports the real physical 8 KB block allocation status
  (capped/scaled cleanly if a legacy utility expects ≤256 blocks — to be
  verified against NitrOS-9 3.3.0 `mfree` in §8).

---

## 5. Storage & filesystem architecture

Settled with the owner on 2026-12-10: `pico-os9` provides a unified
OS-9 device namespace combining **RBF disk images**, a **carrier-PSRAM
RBF RAM disk**, and a **native FAT32 file manager**.

### 5.1 Device namespace

| OS-9 Device | File Manager | Backing Hardware / Media |
|---|---|---|
| `/h0` (default `/dd`) | `RBF` (`DT.RBF`) | Primary OS-9 hard-disk image (`/os9/boot.vhd` or `/os9/h0.dsk` on SD card) |
| `/d0` – `/d3` | `RBF` (`DT.RBF`) | Mountable floppy/hard-disk images (`/os9/*.dsk`, `/os9/*.vhd` on SD card; hot-swappable) |
| `/r0` | `RBF` (`DT.RBF`) | **8 MB PicoCalc carrier board SPI PSRAM** (`APS6404L`) — 32,768 × 256-byte sectors |
| `/sd` | `PCF` (`DT.PCF`) | **Native SD card FAT32 root** — direct read/write access to host SD files |
| `/term` | `SCF` (`DT.SCF`) | Primary PicoCalc console window (Window 0) |
| `/w`, `/w1`–`/w7` | `SCF` (`DT.SCF`) | Additional PicoCalc graphics/text windows (`/w` dynamically allocates next free window) |
| `/t1` | `SCF` (`DT.SCF`) | PicoCalc USB-C UART0 (GP0/GP1) serial port |
| `/N1`-`/N4`, `/N` | `SCF` (`DT.SCF`) | Network channels over Wi-Fi, and the next one free (Plus 2 W with a `wifi.ini`, §7 M11) |
| `/ssp` | `SCF` (`DT.SCF`) | The Tandy Speech/Sound Cartridge's text to speech, write only; there when its two ROMs are on the SD card (§6.4) |
| `/pipe` | `PipeMan` (`DT.Pipe`) | Unnamed (`/pipe`) and named (`/pipe/<name>`) IPC pipes |
| `/nil` | `SCF` (`DT.SCF`) | Null sink/source device |

### 5.2 RBF File Manager (`fm_rbf.c`)

Implements full OS-9 Level 2 RBF semantics over 256-byte logical sectors
(LSNs):
- Reads LSN 0 Identification Sector (`DD.TOT`, `DD.MAP`, `DD.BIT`,
  `DD.DIR`, `DD.ATT`, `DD.FMT`, `DD.SPT`, `DD.NAM`) dynamically per
  mounted volume (supporting 35-track 160 KB floppies, 40/80-track
  360–720 KB floppies, 8 MB `/r0` RAM disk, and multi-megabyte `.vhd`
  hard-disk images up to the 24-bit LSN limit).
- Full bitmap allocation/deallocation respecting `DD.BIT` (sectors per
  cluster) and `SAS` (segment allocation size).
- 48-entry File Descriptor segment lists (`FD.SEG`), 32-byte directory
  entries (case-insensitive OS-9 name matching, high-bit terminated).
- Raw device access via `@` suffix (`/r0@`, `/d0@`, `/h0@`) so standard
  OS-9 `format`, `dcheck`, `free`, and `backup` work directly on both
  `/r0` and SD-backed `.dsk`/`.vhd` images!
- Write-through sector cache in SRAM (64 × 256 B = 16 KB) with explicit
  flush on `I$Close`, unmount and clean reboot. Directories, the
  allocation bitmap and raw `@` writes always go straight to the device.
  Each open file may hold back its one partly written data sector and its
  FD until the sector fills, the path moves to another sector, or a path
  on the volume closes; cutting the power with a file open can therefore
  lose up to its last partial sector (< 256 bytes). Without this, Multi-Vue
  `Control` saving its 3,392-byte `env.file` one byte at a time cost 6,798
  device writes (host count, 2026-12-12).

### 5.3 Carrier PSRAM RAM Disk (`/r0`)

- Backed by the PicoCalc mainboard's 8 MB APS6404L SPI PSRAM on
  `CS=GP20, SCK=GP21, MOSI=GP2, MISO=GP3` using a dedicated PIO SPI
  state machine (with DMA for 256-byte sector bursts).
- At boot:
  1. Verifies the APS6404L chip ID and performs a fast non-destructive
     or boot-time round-trip integrity check.
  2. Formats `/r0` in memory as an empty 8 MB RBF volume (`32,768`
     sectors, cluster size 1 or 4, root directory with `CMDS/` optional)
     in <50 ms (**measured: 3.60 ms** at 75 MHz fudge `0x0B` on PicoCalc,
     4,242 KB/s W / 3,480 KB/s R) — OR preserves contents across soft
     reboot if a valid RBF header/checksum is already present.
  3. Optionally pre-populates `/r0` from an `/os9/ramdisk.dsk` image or
     `startup` script (`copy /h0/cmds/... /r0/cmds/...`), giving instant
     zero-SD-latency command execution!

### 5.4 Native FAT32 File Manager (`/sd`, `DT.PCF`)

- Translates OS-9 `I$` calls directly to FatFs (`src/port/storage.c` on
  PicoCalc; POSIX `stdio`/`dirent` on host tests!).
- **Directory reading:** When an OS-9 program opens a `/sd/...`
  directory (`DIR.` mode) and reads 32-byte records (the way OS-9 `dir`
  and `shell` wildcard expansion work!), `fm_pcf.c` synthesizes valid
  32-byte OS-9 directory entries (truncating/mapping filenames up to 29
  chars, high-bit terminated, with synthetic 3-byte inode IDs so `SS.FD`
  and `dir e` show real FAT file sizes, attributes, and modification
  dates!).
- **Binary fidelity:** Reads and writes bytes verbatim (no automatic
  CR/LF mangling by default) so OS-9 modules, `.dsk` images, and binary
  data copy cleanly between `/sd`, `/r0`, and `/h0`.

---

## 6. Video, windowing, keyboard, and audio

### 6.1 Display modes on the 320×320 ST7365P panel

Every window (`/term`, `/w1`–`/w7`) maintains its own virtual surface and
text/graphics state. Core 1 renders whichever window is currently in the
foreground onto the 320×320 RGB565 LCD.

#### Standard CoCo 3 `WindInt`/`GrfDrv` screen types (backward compatible)

| `STy` | Mode | Dimensions | Colors | PicoCalc 320×320 Rendering |
|---:|---|---|---:|---|
| 1 | Text | 40×24 | 8 fg / 8 bg | 8×10 font (320×240 centered or top-aligned + status bar) |
| 2 | Text | 80×24 | 8 fg / 8 bg | Crisp 4×10 font (320×240, 1:1 no blur!), or 8×10 by sub-pixel (the `F5` menu's View) |
| 5 | Graphics | 640×192 | 2 | 2:1 horizontal average, or by sub-pixel (the `F5` menu's View) |
| 6 | Graphics | 320×192 | 4 | 1:1 exact pixel mapping (centered vertically) |
| 7 | Graphics | 640×192 | 4 | 2:1 horizontal average, or by sub-pixel (the `F5` menu's View) |
| 8 | Graphics | 320×192 | 16 | 1:1 exact pixel mapping (centered vertically) |

#### A VDG screen in a window's place

A device whose descriptor has bit 7 of its `PAR` option clear is not a window but
CoVDG's 32×16 text screen, as in NitrOS-9 (§8 #33). `xmode /w6 par=1 pag=10` makes
`/w6` one from the next time it is opened with nothing using it; `par=80` makes it a
window again. Bit 0 says if it has lower case (`par=1`) or inverse capitals (`par=0`).
That is NitrOS-9 3.3.0's `xmode`; EOU's calls the option `type`, not `par`.
It is drawn 256×192 in the middle of the panel, `src/core/os9_vdg.c`, in the GIME's
palette slots 12 and 13, and 0–8 for its blocks. Its 512 bytes have a block of their
own, which `SS.AlfaS` maps, so what changed is found by comparing them with what was
drawn last. `/term`, and whatever `/w` finds, are always windows.

`$0F` gives it a CoCo 2 graphics screen too, 256×192 in 2 colours or 128×192 in 4, which
`$10`–`$1D` draw on and `$0E` goes back from (`src/core/os9_vdg_gfx.c`, §8 #34). It is a
block of its own, and `SS.AAGBf` adds up to two more; which is drawn on and which is
displayed are two things. A line, circle or fill takes CoVDG's steps, as which pixels it
has depends on them. The driver marks what it draws, by 16 rows, and a screen that a
program has mapped (`SS.DStat`) is drawn whole each time.

**Artifact colours**, in pico-coco's three ways (CoCo §9.5; §8 #36). An NTSC television makes
colours of single black and white pixels, and CoCo software draws with them: on a screen
shown 256 wide with the other set of colours (`$0F 00 05`, or `$0F 01 0C`, drawn on as 128
in 4). `artifacts` in `os9.ini` and the `F5` menu has three ways, over each line once it is
drawn (`os9_vdgfx_artifacts`):

- *Simple*, the default: each pair of pixels is black, blue, orange or white.
- *Full*: each pixel by the two either side of it, the border's too, so that a run of white
  is white with coloured edges.
- *Off*.

The colours are this project's own: the owner's orange from pico-coco, `#FF6000`, and
`#009FFF`, which makes white with it. *Full* blurs the line as a television does: the five
pixels count 1, 4, 6, 4 and 1 sixteenths, and white ones are orange and blue by turns. They were
XRoar's until 2026-12-22.

`artifact_phase` is which colour a black pixel and then a white one make, `blue` (the
default) or `red`. `random` has one or the other by chance at each boot, and when it is
chosen in the menu, as a CoCo 2 did at each reset. Only what is drawn in black or white has
these colours, by its palette, and a monochrome monitor (`SS.Montr` 2) shows none. An RGB
one shows them, which a real one would not: the monitor is the PicoCalc's, and the setting
is there to turn them off.

#### PicoCalc-native extended screen types (`STy >= 16`)

| `STy` | Mode | Dimensions | Colors | Font / Pixel Layout |
|---:|---|---|---:|---|
| 16 (`$10`) | Native Text | 40×32 | 16 fg / 16 bg | 8×10 font, full 320×320 (40×31 when 10 px status bar enabled) |
| 17 (`$11`) | Native Text | 53×32 | 16 fg / 16 bg | 6×10 font, 318×320 |
| 18 (`$12`) | Native Text | 64×32 | 16 fg / 16 bg | 5×10 font (from Starter), full 320×320 — default console |
| 19 (`$13`) | Native Text | 80×32 | 16 fg / 16 bg | 4×10 font, full 320×320, or 8×10 by sub-pixel (the `F5` menu's View) |
| 20 (`$14`) | Native Graphics | 320×320 | 16 (palette) | 4 bpp, 51,200 bytes in PSRAM |
| 21 (`$15`) | Native Graphics | 320×320 | 256 (palette) | 8 bpp, 102,400 bytes in PSRAM |
| 22 (`$16`) | Native Graphics | 320×320 | 65,536 (RGB565) | 16 bpp, 204,800 bytes in PSRAM |

- **Palette:** 16-entry RGB565 palette per window (initialized to the
  standard CoCo 3 RGB palette for `STy` 1–8 and a clean high-contrast
  palette for native modes, modifiable via `$1B $31` `Palette` and
  `SS.Palet`/`SS.DfPal`). For 256-color mode (`STy = 21`), defaults to a
  standard 256-color RGB cube + grayscale ramp, updatable via extended
  palette escape.
- **Dirty tracking:** Text windows mark dirty character rows (32-bit
  row mask); graphics windows mark dirty 16-pixel bands (20-bit band
  mask). Core 1 snapshots and clears the dirty mask atomically, renders
  into a 16-row SRAM RGB565 strip, and DMAs to the LCD (`HW §4`, §10).
  A text window is drawn from a copy made as the redraw begins, so a
  picture is of one moment however much is printed meanwhile.
- **The sub-pixel view** (on by default; the `F5` menu's View, or `view = averaged` in `os9.ini`, for the other):
  as in pico-coco3 (CoCo3 M5), what is 640 wide is drawn by the panel's red, green and
  blue stripes, which run in that order from the left (CoCo3 §7). Each takes the third
  of its panel pixel that it covers, filtered over five stripes (1, 2, 3, 2, 1). That is
  types 5 and 7, the mapped 640-wide screens, and 80-column text, which then uses the
  8×10 font made bold: an upright one pixel wide is half a panel pixel, and faint.
- **Optional 10 px PicoCalc status bar:** Toggleable via **`F4`**, or the
  `F5` menu, displaying active window (`/term`, `/w1`–`/w7`), screen mode,
  window indicators `0..7` with unread background-output markers (`*`), free
  RAM, battery %, and clock.

### 6.2 Native keyboard and OS-9 input mapping

Core 1 polls the PicoCalc southbridge (`i2c1`, 10 kHz) and translates
key events directly into OS-9 SCF characters, `SS.KySns` bitmask, and
system hotkeys — with zero CoCo keyboard matrix distortion:

- Standard printable ASCII, Shift, Caps Lock, Ctrl+A–Z (`$01`–`$1A`),
  Enter (`$0D`), Backspace (`$08`), Tab (`$09`), Escape (`$1B`).
- Arrow keys mapped to standard OS-9 Level 2 VDG/WindInt navigation
  codes (`Left = $08`, `Right = $09`, `Up = $0C`, `Down = $0A` — verify
  exact CoCo3 `VTIO` arrow codes and Shift+Arrow codes in §8!).
- Signal keys driven by SCF device options (`IT.INT`, `IT.QUT`, `IT.PSC`,
  `IT.EOF`): default `Ctrl+C` → `S$Intrpt`, `Ctrl+E` → `S$Abort`,
  `Ctrl+W` → output pause, `Ctrl+D` → EOF.
- **Alt is the program's** (§8 #31), as on a CoCo 3: every key that gives a
  character gives it with bit 7 set under Alt, `@` to `Z` made lower case first
  (`Alt+S` is `$F3`, Thexder's sound off; `Alt+1` `$B1`; `Alt+Up` `$8C`), Ctrl's
  characters too (`Ctrl+Alt+C` is `$83`). `$9B` (`Alt+Esc`, `Ctrl+Alt+Break`) is
  VTIO's, for a debugger there is not, and reaches no program. The southbridge
  sends `Alt+I` as Insert, taken back as `$E9`, and keeps `Alt+,`, `Alt+.`,
  `Alt+Space` and `Alt+B` for its backlights and battery (`HW §6.3`).
- **System hotkeys (intercepted by Core 1 / Window Manager):** `F3`, `F4` and
  `F5`, which a CoCo 3 has not, with or without Alt; Shift's `F8`–`F10` come as
  keys of their own.
  - `F3`: the next window in use (`/term`, `/w1`–`/w7`); `Shift+F3` the one before.
  - There is no hotkey for a window's font. A window's type is its program's,
    and is changed as NitrOS-9 changes it: `DWEnd` and `DWSet` (`display`,
    `wcreate -s=16`…`19`), or `deiniz` and `iniz`. The console's font at boot is
    `font` in `/os9/os9.ini`.
  - `F4`: toggle PicoCalc 10 px status bar.
  - `F5`: open/close PicoCalc system overlay menu (mount/swap `.dsk`/`.vhd`
    on `/d0`–`/d3`, VM speed, status bar, view, artifact colours,
    joystick, LCD/keyboard backlight,
    save, reboot). `Ctrl+Alt+Del` reboots, the one Alt chord kept, and stays
    active while the overlay is open.
  - `Ctrl+Tab`: OS-9's keyboard mouse on or off in the window displayed, for
    VTIO's `Ctrl+Clear`. While it is on, the arrows move the `SS.Mouse` pointer
    and `F1`/`F2` are its buttons (§8 #24). There is no mouse mode of our own,
    and no pointer but the program's (§8 #23).
- **The keyboard joystick** (§7 M10, §8 #30), chosen in the `F5` menu: while it
  is on, the arrows are the stick of the left or right port, analog or digital, and
  `]` and `[` its buttons 1 and 2; none of them types. In a window where the
  keyboard mouse is on, the arrows are the mouse's and the brackets type.

### 6.3 Audio

- Chained PWM5 DMA ring on GP26/GP27 (carried over from CoCo3 `audio.c`,
  IRQ priority `0x40`, all IRQ-path functions `__not_in_flash_func` per
  HW §5, §10).
- Drives:
  - Console bell (`$07` BEL) — clean short chime.
  - OS-9 `SS.Tone` (`$98`) SetStat — exact CoCo 3 pitch/duration/volume
    tone generator used by `BASIC09` `RUN GFX2("BELL")` and OS-9 games.
  - `/ssp`'s speech (§6.4), added to whichever of those is sounding.
  - Future optional `/snd` device for native PCM/chiptune output.

### 6.4 Speech: `/ssp`, the Speech/Sound Cartridge

`echo I can talk. >/ssp` speaks, as it does on a CoCo 3 with Tandy's
Speech/Sound Cartridge (26-3144) and NitrOS-9's `SSPak` driver and `SSP`
descriptor (§8 row 35).

- **A device, not the cartridge.** A program sees `/ssp` through SCF. There is
  nothing at `$FF7D`/`$FF7E`, so software that pokes the cartridge itself
  belongs on `pico-coco3`.
- **The voice is the cartridge's own.** `ssc.c` runs its firmware, on a TMS7040
  (`tms7000.c`), and its SP0256-AL2 (`sp0256.c`), copied from `pico-coco3`
  (CoCo3 §12.9). The AY-3-8913 is left out: `SSPak` passes only text, which
  never sounds it.
- **The ROMs are the owner's:** `/os9/pic-7040-510.bin` (4096 B, CRC-32
  `a8e2eb98`) and `/os9/sp0256-al2.bin` (2048 B, `b504ac15`), read once at boot.
  Without both, or with another dump, there is no `/ssp`, and the boot log says
  which file is at fault.
- **`os9_ssp.c` is the driver.** Bit 7 is dropped, control characters are
  spaces, and a carriage return speaks the line. A line of 200 characters is
  spoken at its next space. The write returns when the speech has been heard;
  another writer waits for it. The first open and the last close reset the
  cartridge, which stops it. A read or an open for one is `E$BMode`, and only
  `SS.Opt` is answered.
- **One difference:** the firmware wedges on a 255th character, which a word
  that long would reach under `SSPak`. Here a line is spoken at 250 regardless.
- **Core 0 pumps it** (`os9_ssp_pump`), 5 ms of speech at a time, or up to 20 if
  it is behind, into a 1024-sample ring that the audio interrupt resamples from
  10 kHz. It is pumped in the main loop, and while Core 0 waits for the SD card
  (`sd_blk_set_wait_work`). The heartbeat log has the longest pump and the times
  the ring ran dry (`hb: ssp`). Measured on 2026-12-22: 5 ms of speech takes
  1.4 ms at most at 150 MHz and 0.9 ms at 300, about 28% and 18% of Core 0 while
  it speaks.

---

## 7. Order of work (milestones)

Each milestone has a concrete, testable gate. "Built" and "done" are
different words: any milestone with a hardware step is done only after
verification on the PicoCalc (`EL §14.3`).

### M0 — Project scaffold, host build & PicoCalc hardware bring-up
- Dual-target `CMakeLists.txt` (`-DPICO_OS9_HOST=ON` + RP2350B UF2 for
  `pimoroni_pico_plus2_rp2350` and `pimoroni_pico_plus2_w_rp2350`),
  `-std=c11 -Wall -Wextra -Werror`.
- `src/core/config.h` holding every fixed capacity; `test/host/test_util.h`.
- PicoCalc bring-up firmware (`src/port/`): boot banner on LCD + UART0,
  QSPI PSRAM round-trip verification (`HW §2.4`), carrier SPI PSRAM
  (`APS6404L` on GP20/21/2/3) detection + round-trip verification, SD
  card mount test, southbridge keyboard echo test, DS3231 RTC probe.
- **Gate:** Host CTest passes; board log confirms both 8 MB PSRAM chips
  pass verification, LCD renders banner, keyboard echoes, SD mounts.

### M1 — Per-process 6809/6309 VM & `SWI2` trap seam
- Copy `mc6809.c`, `hd6309.c`, `mc6809.h` from `pico-coco3`; refactor
  bus macros to index `proc->dat.ptr[addr >> 13]` with fault trapping.
- Intercept `SWI2` (`$10 $3F <func>`) directly into an ARM syscall
  callback without stacking a guest frame.
- Implement `SWI`/`SWI3` user vectors (`F$SSWI`) and signal stack-frame
  injection (`E=1`, 12-byte 6809 / 14-byte 6309-native + `RTI` return).
- **Gate:** Host unit tests (`test_vm_6809`, `test_vm_6309`,
  `test_vm_trap`) verify instruction execution, DAT isolation, `SWI2`
  register handoff, `SWI`/`SWI3` + `RTI`, and signal intercept + `RTI`
  on real `lwasm`-assembled test programs.

### M2 — Native ARM OS-9 Kernel core (memory, modules, processes, signals)
- 8 KB physical block allocator (backed by PSRAM on board, static buffer
  on host).
- OS-9 module validator (`$87CD`, header parity, 24-bit CRC-24) and
  Module Directory (`F$Link`, `F$UnLink`, `F$UnLoad`, `F$VModul`,
  `F$NMLink`, `F$NMLoad`, `F$GModDr`, `F$CpyMem`, `F$GBlkMp`).
- Preemptive process scheduler (`F$Fork`, `F$Chain`, `F$Wait`, `F$Exit`,
  `F$Mem`, `F$ID`, `F$SPrior`, `F$SUser`, `F$Sleep`, `F$Send`, `F$Icpt`,
  `F$GPrDsc`, `F$TPS`, `F$Time`, `F$STime`, `F$PrsNam`, `F$CmpNam`,
  `F$SchBit`/`AllBit`/`DelBit`, `F$PErr`, `F$CRC`).
- **Gate:** Host tests run concurrent multi-process 6809 and 6309 test
  modules (fork/wait, chain, `F$Mem` expansion, signals + intercept,
  reentrant module sharing, `F$GPrDsc`/`F$GModDr` inspection).

### M3 — RBF, SCF, PipeMan & real NitrOS-9 Shell on Host
- Implement `fm_rbf.c` (full read/write/create/delete/makdir/raw `@`
  over `.dsk`/`.vhd` images), `fm_scf.c` (line editing, options,
  signals), and `fm_pipe.c` (`/pipe`).
- Add `tools/fetch-os9.sh` (from CoCo3) to fetch official NitrOS-9 3.3.0
  Level 2 6809 and 6309 disks into `roms/` by SHA-1.
- Build a host interactive CLI runner (`pico-os9-host`) plus automated
  scripted CTest (`test_nitros9_shell`).
- **Gate:** Boot real NitrOS-9 3.3.0 `shell` (both 6809 and 6309
  images!) on the host and pass scripted runs of `dir`, `list`, `copy`,
  `merge`, `del`, `makdir`, `chd`, `chx`, `procs`, `mdir`, `mfree`,
  `free`, `ident`, `tmode`, `echo`, and pipelines (`dir | list`).

### M4 — PicoCalc interactive OS-9 Shell bring-up
- Wire Core 0 (OS-9 kernel + VM + 60 Hz tick) and Core 1 (ST7365P LCD
  text console + I²C keyboard + SD/FatFs block service).
- Boot real NitrOS-9 `shell` on the PicoCalc from `/os9/boot.vhd` (or
  `.dsk`) on the SD card, with native 64×32 (default) / 53×32 / 40×32 /
  80×32 console modes and full keyboard input + Ctrl+C/Ctrl+E signals.
- **Gate:** Verified interactively on the PicoCalc: boot to `OS9:`
  prompt, run `dir`, `procs`, `mdir`, `mfree`, `list`, `copy`, pipelines.

### M5 — Carrier PSRAM RAM Disk (`/r0`) & Native SD FAT32 (`/sd`)
- Production PIO SPI + DMA driver for the 8 MB carrier board PSRAM
  mounted as `/r0` (auto-formatted at boot, `format /r0` and `dcheck /r0`
  verified).
- Native `DT.PCF` file manager (`fm_pcf.c`) mounting the SD card's
  FAT32 filesystem as `/sd` (both on host POSIX and on PicoCalc FatFs).
- **Gate:** `copy /h0/cmds/dir /r0/dir`, `format /r0`, `dir /sd`,
  `copy /sd/test.txt /r0/test.txt`, `list /r0/test.txt` pass on host
  and on the PicoCalc.

### M6 — Multi-Window Console, Native Graphics & CoCo 3 `WindInt`/`GrfDrv`
- Implement `/w`, `/w1`–`/w7`, `DWSet`/`DWSelect`/`DWEnd`/`CWArea`/
  `DefColr`/`Palette`/`Font`, CoCo 3 screen types 1–8 + PicoCalc native
  types 16–22, 2D graphics primitives (`Line`, `Box`, `Bar`, `Circle`,
  `Ellipse`, `Arc`, `FFill`), Get/Put buffers (`GetBlk`/`PutBlk`/
  `GPLoad`), a window switcher (now `F3`, §6.2), and toggleable
  PicoCalc status bar.
- **Gate:** Multiple shells running concurrently in `/term`, `/w1`,
  `/w2`; CoCo 3 `wcreate` and `GrfDrv` drawing demos render accurately
  on host golden PNGs and on the PicoCalc panel; native 320×320
  256-color and RGB565 modes verified.

### M7 — Audio, Serial `/t1`, RTC & Timers/Alarms
- Wire PWM5 audio (`$07` bell + `SS.Tone`), USB-C UART0 as OS-9 `/t1`
  (supporting `shell i=/t1&`), DS3231 RTC (`i2c0`) backing `F$Time`/
  `F$STime` and FatFs timestamps, plus `F$Alarm`, `F$TimAlm`, `F$VIRQ`.
- **Gate:** Verified on PicoCalc: `SS.Tone` heard on speaker, `date`
  matches DS3231, second shell works over USB-C serial `/t1`.

### M8 — Real-World NitrOS-9 Software Suite & PicoCalc Utilities
- Test and harden compatibility with flagship NitrOS-9 software:
  **BASIC09 / RunB** (including `GFX2` graphics), **Microware C / RMA /
  RLink**, **VED / UMacs / Edit**, **Shell+**, and **Multi-Vue**
  (adding keyboard-driven `SS.Mouse` / `SS.MsSig` pointer support).
- Add small PicoCalc-aware OS-9 utilities (or built-in modules):
  `mount` (attach/swap `.dsk`/`.vhd` on `/d0`–`/d3`), `pcalc` (display
  mode, backlight, battery, status bar), and the quick overlay (now `F5`, §6.2).
- **Gate:** BASIC09 program runs and draws graphics, C or `rma`
  assembles and runs a binary natively on the PicoCalc, `mount` swaps a
  disk image cleanly.

### M9 — Measurement, Optimization & Soak
- Benchmark guest VM throughput (effective MHz) on SRAM vs QSPI PSRAM,
  Core 1 LCD contention cost, carrier PSRAM `/r0` read/write MB/s, and
  boot time; record all measured figures in this document beside
  estimates.
- Add `/os9/os9.ini` boot configuration (boot disk, `/d0`–`/d3` images,
  default CPU mode, default console `STy`, RAM disk auto-format/preload,
  status bar, clock speed).
- Multi-hour soak test running concurrent processes, window updates,
  pipes, and `/r0` + SD I/O.

### M10 — Joystick (complete, 2026-12-17)
- The arrows are a CoCo 3 joystick, as in pico-coco3, and a full-size stick is not
  wanted: the PicoCalc is meant to be carried. Five modes, chosen in the `F5`
  menu and saved as `joystick` in `/os9/os9.ini`: L Analog, L Digital, Off, R Digital
  and R Analog. Off, the default, is both ports empty.
- While it is on the arrows (and `PgUp`/`PgDn`, Shift's up and down) are the stick,
  `]` button 1 and `[` button 2, with Shift too, and none of them is a character or
  an `SS.KySns` bit: no key is both a program's and a button, so Thexder's `Ctrl+Q`
  reaches it. Under Alt they are the program's keys (§8 #31), and `Shift+Tab`/`Shift+Del`
  keys. In a window with the keyboard mouse on, the arrows are the mouse's, the
  brackets type, and the stick has no key held, even one held from before.
- Digital, an axis is at its edge while its arrow is held, and at rest with neither
  or both. Analog, a run moves one place as it starts, then at 8 places a second
  rising to 48 over 600 ms (pico-coco3's `keymatrix_run_places`), and stops where it
  is let go; on the 60 Hz tick (`os9_win_mouse_tick`). A key that goes down and up
  between two ticks counts until the tick after the next: that tick may wake the
  program that reads it, which runs after it.
- `SS.Joy` is vtio.asm's `GSJoy` over `JoyDrv` (§8 row 30); the window displayed
  reads the ports, and the status bar shows `JLA`, `JLD`, `JRD` or `JRA`.
- **Gate:** `test_os9_joy` (the stick, the keys, `os9.ini`, the window manager, and a
  6809 program reading `SS.Joy` through the trap), `test_gfx_oracle`'s `joy` case
  recorded from NitrOS-9 3.3.0 in XRoar, and the PicoCalc with each mode, Thexder's
  `Ctrl+J` among them.

### M11 — Wi-Fi: `/N` and NitrOS-9's network commands (done 2026-12-22)
- On the Plus 2 W only, `telnet`, then `inetd` and `httpd`, run unmodified from
  NitrOS-9 3.3.0's DriveWire disk. On a CoCo a DriveWire server on a PC makes their
  connections; here the board does, with the SDK's `cyw43-driver` and lwIP. There is
  no DriveWire: `dw`, its disks and its printer are not part of this, nor is TLS.
  The Plus 2 build has no `/N`.
- **The devices are SCF:** `/N1`-`/N4`, and `/N`, which opens the next one free, as `/w`
  does. A new channel takes a command line, `tcp connect <host> <port>`,
  `tcp listen <port> [options]`, `tcp join <n>` or `tcp kill <n>`, and answers a
  line; after `connect` or `join` it carries the connection's bytes (§8 row 37).
- **`src/core/os9_net.c` has the channels and the commands,** over a table of functions
  (connect, status, room, send, receive, close, listen, caller, join, kill; none of them
  waits) that `src/port/net.c`
  fills from lwIP and the host tests fill with a fake. It includes neither.
- **A connection's end:** what came before it is read first; 250 ms after the last byte is,
  each process with a path to the channel gets `S$HUP`, and after that a read or a write
  is `E$HangUp`. Sooner, and `telnet` would leave with its last text unshown. Losing the
  network ends every connection so, and a host that answers nothing for a minute is taken for gone.
- **The radio does not sleep while a channel is in use:** a ping then takes 15 ms on
  average and 61 at worst, against 81 and 430 (§8 row 38).
- **The host's bytes are data, never keys:** a telnet server's `WILL 3` has a `$03` in it.
- **A caller's bytes on a `telnet` listen are keys,** so Ctrl+C and Ctrl+E signal as `/term`'s
  do. Telnet's own commands are taken out and answered (`WILL ECHO` and `WILL SGA`, and no to
  the rest), and so is the LF or NUL after a carriage return, unless the program has turned
  both of those keys off. The last matters: Shell+'s prompt takes LF as a history key. On
  any other listen, such as `httpd`'s, every byte is data as it came.
- **Callers are told of one at a time:** a line only when the last is read, and not within
  250 ms of a command or in the middle of one. `inetd` sends several `tcp listen`s down one
  channel and takes the next line it reads for the answer, and later reads one line for
  each signal. A line not read when a command arrives is taken back and told again.
- **Four listens and four waiting callers,** on all channels together. A caller nobody joins
  in 30 seconds is hung up on, and closing the channel ends its listens and its waiting
  callers. With `inetd` on one of the four channels, three callers can be served at once.
- **A close sends its end first and then waits up to 2 seconds for the other's.** lwIP resets a
  connection closed with bytes unread, and the other end may lose what it was sent; `httpd`
  leaves all but the first line of a request unread.
- **Core 1 owns the radio and lwIP,** polled from its loop (`pico_cyw43_arch_lwip_poll`),
  with a ring each way for each channel, as `/t1` has. Core 0 never calls lwIP. A
  full ring blocks the writer (`OS9_PROC_WAIT_IO`) or closes the TCP window, which is the
  receive ring's size, so what lwIP lets in always fits; no byte is
  dropped. The SDK's poll context waits in `sleep_until`, which Core 1 must not call
  (`HW §9.7`), so `net.c` puts its own waits in it. The radio's bus
  divider follows `clock_mhz` (`HW §3`).
- **Memory:** the driver and lwIP cost 42,680 B of SRAM and 289,672 B of flash in `dev-w`
  (2026-12-22, against the same build without; two small programs had said 40,696 B).
  The channels took 10,320 B more, their rings (2 KB in, 1 KB out) less what a smaller
  `TCP_MSS` gave back. Listening took 968 B more, and 49,256 B (~48 KB) of SRAM is free in
  `dev-w`.
- **Settings:** the network's name and password are in `/os9/wifi.ini`, and without it the
  radio is never powered. It is not in `os9.ini` because programs can read `/sd`,
  and `httpd` serves absolute paths: `GET //sd/os9/os9.ini` would hand the password
  to anyone on the network. `/sd` neither lists nor opens `wifi.ini`, by any name FatFs
  takes for it (`os9_wifi_is_secret`, `test_os9_wifi`).
- **In `release-plus2w` too:** the radio's driver may be used only with Raspberry Pi's chips,
  a limit the GPL does not allow for, so `WIFI-EXCEPTION.md` permits the combination. It
  speaks for this project's own work alone, so nothing under another's GPL can be in the
  firmware.
- **Listening is off by default** (`net_listen = off` in `os9.ini`): `telnet` and `httpd` are
  unencrypted, and `httpd` serves every file the system can read. NitrOS-9's own
  `SYS/password` has a first line with no name and no password, for user 0, so it lets
  anyone in as the superuser until it is changed.
- In three steps, each its own pull request:
  1. **The radio alone** (done, 2026-12-22; §8 row 38): join the network, and measure the join time, SRAM, Core 1's
     stack, and what it does to the LCD, `/sd` and audio at 150 and 300 MHz. If audio
     runs late or the panel stutters, stop here and think again.
  2. **`/N` and `tcp connect`** (done, 2026-12-22): `telnet`.
  3. **`tcp listen`, `join` and `kill`** (done, 2026-12-22): `inetd`, with `login` and `httpd` under it.
- **Gate:** `test_os9_net` runs the real `telnet` and `inetd` on the host against the fake,
  with refused, unknown, dropped and slow connections; on the PicoCalc, a `telnet`
  session of 30 minutes with `aud_late=0`, a lost access point that ends the session
  with an error and not a hang, and a page from `httpd` read on another computer.

### Later: ANSI terminal codes in a window (not begun)
- `telnet` to a BBS that sends ANSI codes ends with error 208 (`E$UnkSvc`): a window refuses
  `ESC [`, as `cowin.asm` does, and `telnet` leaves on a write that fails. Seen on
  2026-12-22 with a Synchronet BBS, whose first is `ESC [ s`, and repeated on the host
  with the bytes it sent.
- To do: act on the common ones (moving the cursor, clearing, colours, and the answer to
  `ESC [ 6 n`) in text windows. This goes beyond NitrOS-9, so what a program sees
  from real windows' own codes must not change.

---

## 8. Unverified facts to settle from primary sources

Do not hard-code any **low** or **medium** row as a constant until it is
settled against upstream NitrOS-9 source (`nitros9project/nitros9`), a
real NitrOS-9 3.3.0 binary executed on the host harness, or hardware
measurement on the PicoCalc.

| # | Area | Claim to verify | Confidence | How to settle |
|---:|---|---|---|---|
| 1 | Carrier PSRAM | PicoCalc mainboard APS6404L pins are `CS=GP20, SCK=GP21, MOSI=GP2, MISO=GP3` and max reliable PIO SPI clock | **Settled (2026-12-10)** | Verified on real PicoCalc (M0): Read ID `0D 5D 53 12 58 C9 D6 A7` (8 MB, density `010b`); 25 MHz std (`0x03`) PASS `bad=0` (1,922 W / 1,824 R KB/s); 75 MHz fudge (`0x0B`) PASS `bad=0` (4,243 W / 3,481 R KB/s) |
| 2 | `F$Fork` / `F$Chain` | Exact initial `Y` (page-rounded vs byte-exact), `X`, `D`, `S`, `DP`, `CC` and trailing `$0D` guarantee | **Settled (2026-12-10)** | Verified from `nitros9` `level1/modules/kernel/ffork.asm` + `fchain.asm` + `fmem.asm`: `F$Mem` rounds `max(M$Mem, B*256)` up to 256-byte pages (`P$PagCnt`); `Y = P$PagCnt<<8`, `X = Y - param_len`, `D = param_len`, `S = X`, `U = $0000`, `DP = $00`, `CC = $80` (`Entire`, `I=F=0`), `PC = mod_addr + M$Exec`. `F$Fork` copies `R$Y` bytes verbatim (shell appends `$0D`). Accepts `Prgrm`/`Systm` + `Objct`/`Obj6309` (`E$NEMod` otherwise). `F$Exit` clears `P$PID` of live children and frees dead children immediately. |
| 3 | `F$Sleep` | Exact tick semantics (`X=0` yield, `X=1` infinite, `X>1` sleeps `X-1` ticks? And remaining ticks returned in `X` on signal wakeup?) | **Settled (2026-12-10)** | Verified from `nitros9` `level1/modules/kernel/fsleep.asm`: `X=0` sleeps indefinitely until signal (returns `X=0`); `X=1` yields remainder of current time slice (returns `X=0`); `X>1` sleeps `X-1` ticks and returns remaining unelapsed ticks in `X` (`0` on normal expiry, `>0` on early signal wakeup). If a signal is already pending on entry, `S$Wake` is cleared and the call yields immediately without sleeping. |
| 4 | Signals & `F$Icpt` | Exact `E=1` stack frame layout on 6809 vs 6309-native (`W` pushed? `B` in frame vs register?), behavior of unintercepted signals `> S$Intrpt`, and signal re-entrancy | **Settled (2026-12-10)** | Verified from `nitros9` `level2/modules/kernel/ccbfnproc.asm` + `level1/modules/kernel/fsend.asm` + `ficpt.asm`: `S$Kill` (`0`) sets `Condem` + `P$Signal=E$PrcAbt`; `S$Wake` (`1`) clears signal without calling intercept; any signal `>= 2` with `P$SigVec==0` exits via `F$Exit` with `B=signal`; with `P$SigVec!=0` pushes a full `E=1` frame (`R$Size`: 12 B on 6809/6309-emu, 14 B with `W` on 6309-native), clears `P$Signal`, and enters `P$SigVec` with `B=signal`, `U=P$SigDat` (`RTI` restores interrupted frame). `F$Send` returns `E$USigP` if a non-wake signal is already pending. |
| 5 | `F$GBlkMp` & `mfree` | Whether NitrOS-9 3.3.0 `mfree` handles >256 blocks (16-bit block counts) or assumes max 256 blocks (2 MB) | **Settled (2026-12-10)** | Verified from `nitros9` `level2/modules/kernel/fgblkmp.asm` + `level2/cmds/mfree.asm` + `procs.asm`: `F$GBlkMp` returns `D=$2000` (bytes/block), `Y=block_count`, and copies `Y` status bytes (`0`=free, `RAMinUse=$01`, `ModBlock=$02`, `VidRAM=$04`, `NotRAM=$80`) to `[X]`. Corrected 2026-12-15: pico-os9 marks the blocks of a window's screen, a Get/Put buffer or an `SS.AScrn` screen `VidRAM` for itself, but `F$GBlkMp` shows them as `RAMinUse` (`os9_mem_blkmap_flag`), as NitrOS-9's `GrfDrv` allocates a screen with `F$AlHRAM`, which marks it `$01` (`fallram.asm` `L098D`); EOU's Thexder finds its window's screen by blocks that went from `0` to exactly `$01` (`thexs.asm` `L03A6`). Both `mfree` (`mapbuf rmb 1274`) and `procs` (1,274 B at `u007A`) hold 1,024 blocks (8 MB) natively; `mfree` uses 16-bit block counts and prints 4-hex block IDs, 24-bit addresses, and up to 65,535 KB. No capping needed. |
| 6 | `F$GModDr` & `mdir` | Exact layout `mdir` expects from `F$GModDr` + `F$CpyMem` (`MD$MPDAT` as system-task pointer vs block ID) | **Settled (2026-12-10)** | Verified from `nitros9` `level2/modules/kernel/fgmoddr.asm` + `fcpymem.asm` + `level2/cmds/mdir.asm`: `F$CpyMem` takes `D` = caller-space pointer to an 8-word big-endian DAT image (16 B), `X` = logical offset within that DAT image, `Y` = byte count, `U` = caller dest buffer. `F$GModDr` copies the 2 KB module directory block (`D.ModDir`) to `[X]`, returning `Y = X + active_entries*8` and `U = D.ModDir` base; each 8 B entry (`MD$MPDAT, MD$MBSiz, MD$MPtr, MD$Link`) points `MD$MPDAT` into the tail of that same 2 KB buffer where big-endian 16-bit physical block IDs are stored; `mdir` translates `local = X + (MD$MPDAT - U)` and passes `D = local`, `X = MD$MPtr` to `F$CpyMem`. |
| 7 | `F$GPrDsc` & `procs` | Exact fields `procs` reads from the 512-byte descriptor and how it resolves the primary module name via `F$CpyMem` | **Settled (2026-12-10)** | Verified from `nitros9` `level2/modules/kernel/fgprdsc.asm` + `level2/cmds/procs.asm` + `defs/os9.d`: 512 B `P$*` layout (`P$ID=$00, P$PID=$01, P$SID=$02, P$CID=$03, P$SP=$04, P$Task=$06, P$PagCnt=$07, P$User=$08, P$Prior=$0A, P$Age=$0B, P$State=$0C, P$PModul=$11, P$SWI=$13, P$SWI2=$15, P$SWI3=$17, P$Signal=$19, P$SigVec=$1A, P$SigDat=$1C, P$DIO=$20, P$Path=$30, P$DATImg=$40 (8x2B BE), P$Links=$80`). `procs` scans PIDs `2..255` and passes `D = &buf[$40]` (`P$DATImg`), `X = P$PModul` to `F$CpyMem` to read the module header and name. |
| 8 | `VTIO` arrow & edit keys | Exact byte codes CoCo 3 NitrOS-9 `VTIO` emits for arrows, Shift+arrows, Clear, Break, F1, F2, and `SS.KySns` bit layout | **Settled (2026-12-10)** | Verified from `nitros9` `level2/coco3/modules/vtio.asm` (`KL01DC`, `KL00FC..KL013F`, `L0411..L0447`) + `covdg.asm` (`DCodeTbl`) + `scf.asm` (`putkey`/`SS.Fill`, `ClearCurrentLine`, `HandlePauseCharacter`): Arrows Normal/Shift/Ctrl = Up `$0C/$1C/$13`, Down `$0A/$1A/$12`, Left `$08/$18/$10`, Right `$09/$19/$11`; Break = `$05/$03/$1B`; Clear = `$82/$83/$84`; F1 = `$B1/$B3/$B5`, F2 = `$B2/$B4/$B6`; Alt+key lowercases `A..Z` and sets bit 7 (`| $80`). `SS.KySns` (`$27`) GetStat returns `R$A` bits: `$01` Shift, `$02` Ctrl, `$04` Alt, `$08` Up, `$10` Down, `$20` Left, `$40` Right, `$80` Space; SetStat `X!=0` suppresses arrows/Space from SCF RX. `VTIO` queues `PD.INT`/`PD.QUT` into `ReadBuf` before signaling (relied on by `Shell+ v2.2a` `SS.SSig` history loop); `SS.Fill` populates `PD.BUF` (`last_line`), not raw RX. |
| 9 | `WindInt` / `GrfDrv` `$1B` codes | Exact parameter counts and byte ordering for all Level 2 `$1B` / `$1F` escape sequences and `SS.Mouse` packet layout | **Settled (2026-12-10)** | Verified from `nitros9` `level2/coco3/modules/cowin.asm` (`L0027`, `L07F9`, `GetStt`/`SetStt`), `level2/cmds/grfdrv.asm` (`T.1133`, `L1483`, `L05E7`, `L1E2C`, `L06BC`, `L1ADF`), `level2/cmds/wcreate.asm`, `defs/os9.d` (`SS.*`), and `defs/cocovtio.d` (`Pt.*`): all multi-byte coords/sizes are 16-bit BE; `$1B $20` `DWSet` takes 7 bytes if `STy` is `$00`/`$FF` and 8 bytes (`+Border`) otherwise; `$1B $21` `Select`(0), `$22` `OWSet`(7), `$23` `OWEnd`(0), `$24` `DWEnd`(0), `$25` `CWArea`(4), `$29` `DefGPB`(4), `$2A` `KillBuf`(2), `$2B` `GPLoad`(9+`Len`), `$2C` `GetBlk`(10), `$2D` `PutBlk`(6), `$2E` `PSet`(2), `$2F` `LSet`(1: `0=None,1=AND,2=OR,3=XOR`), `$30` `DefPal`(0: `$3F,$09,$00,$12,$24,$36,$2D,$1B`×2, 6-bit `R1G1B1R0G0B0`), `$31` `Palette`(2), `$32..$36` `FColor`/`BColor`/`Border`/`ScaleSw`/`DWProtSw`(1), `$39` `GCSet`(2), `$3A` `Font`(2), `$3C/$3D/$3F` `TCharSw`/`BoldSw`/`PropSw`(1), `$40..$4B` `SetDPtr`/`Point`/`Line`/`LineM`/`Box`/`Bar`+rel(4), `$4E` `PutGC`(4), `$4F` `FFill`(0), `$50/$53` `Circle`/`FCircle`(2), `$51/$54` `Ellipse`/`FEllipse`(4), `$52` `Arc`(12: `Rx,Ry,Xo1,Yo1,Xo2,Yo2`); `$1F $20..$25` Rev/Undln/Blnk, `$1F $30/$31` InsLin/DelLin; `SS.*` = `SS.MpGPB=$84`, `SS.WnSet=$86`, `SS.Mouse=$89` (32 B `Pt.*`), `SS.MsSig=$8A`, `SS.ScInf=$8F`, `SS.Palet=$91`, `SS.Montr=$92`, `SS.ScTyp=$93`, `SS.FBRgs=$96`, `SS.DfPal=$97`, `SS.Tone=$98`. |
| 10 | `SS.Opt` buffer | Exact 32-byte option section copied by `SS.Opt` for SCF (`PD.OPT` = 32 bytes from `IT.DTP`) and RBF (`PD.OPT`) | **Settled (2026-12-10)** | Verified from `nitros9` `defs/os9.d` + `defs/scf.d` + `defs/rbf.d` + `defs/pipe.d` + `level1/modules/ioman.asm`: `IOMan` `SS.Opt` GetStat always copies 32 bytes (`PD.OPT`, `0x20` B) starting at `PD.DTP` (`DT.SCF=0, DT.RBF=1, DT.Pipe=2, DT.PCF=7`). SCF `OPTCNT` is 26 bytes (`PD.DTP..PD.XOFF`, `$00..$19`; `SetStt SS.Opt` copies 26 B and updates `V.LINE` if `PD.PAU`/`PD.PAG` changed). RBF `PD.OPT` is 32 bytes (`PD.DTP..PD.DVT`, `$00..$1F`, with `PD.ATT` at `$13`, `PD.FD` at `$14..$16`, `PD.DFD` at `$17..$19`, `PD.DCP` at `$1A..$1D`; `SetStt SS.Opt` copies `PD.STP..PD.SAS` = 13 B skipping `PD.DTP`/`PD.DRV`). `SS.DevNm` copies up to 32 B of the high-bit-terminated device name. `SS.ScSiz` returns cols in `X` (and rows in `Y`). |
| 11 | `BASIC09` / `RunB` | Whether `BASIC09` relies on `F$SSWI` (`SWI3`), `F$Mem` shrinking, or specific `SS.Ready`/`SS.Opt` quirks | **Settled (2026-12-11)** | Verified by disassembling and executing official NitrOS-9 3.3.0 `basic09` (6809 v01.01.00), `runb`, and `gfx2` on the host harness (`test_os9_m8`): neither `basic09` nor `runb` calls `F$SSWI` (`SWI3`); `basic09 #<n>K` resizes workspace via `F$Mem` (including shrinking), file I/O uses `I$Create`/`I$Open`/`I$Read`/`I$Write`/`I$Seek`/`I$SetStt SS.Size ($02)`/`I$GetStt SS.EOF ($06)` (checking `E$EOF=$D3`), `SHELL` uses `F$Fork`/`F$Wait`, `PACK` writes `Subr mod, BASIC09 I-code` (`$22 $81`) into `cxd`, and `GFX2` emits standard Level 2 `$1B` WindInt/GrfDrv escapes (`DWSet`, `Color`, `Line`, `Circle`, `Bar`, `$07` Bell) via `I$Write`. |
| 12 | Effective VM speed | Guest MHz equivalent on RP2350B at 150 MHz and 300 MHz with process RAM in QSPI PSRAM and Core 1 presenting | **Settled (2026-12-11)** | Measured on Pimoroni Pico Plus 2 W (RP2350B rev 2, Arm GCC 15.2 `-O3`, `RAM_TIER=2`, `IDX_OUTLINE=ON`, zero hot SRAM-to-flash veneers, oracle checksums verified against host): **150 MHz** (`1.10 V`, QSPI PSRAM `75 MHz`, boot `977 ms`, `/r0` `4.24 W / 3.48 R / 5.19 live MB/s`) → 6809 tight `4.65/4.65 MHz`, sweep `5.70/5.53 MHz` (SRAM/PSRAM), 6309-nat tight `3.98/3.98 MHz`, sweep `4.90/4.76 MHz`; **300 MHz** (`1.20 V`, QSPI PSRAM `100 MHz`, flash `50 MHz` `div=6 rx=4`, boot `901–950 ms`, `/r0` `5.18 W / 4.66 R / 5.89 live MB/s`) → 6809 tight `9.35/9.35 MHz` (5.2× CoCo 3), sweep `11.46/10.94 MHz`, 6309-nat tight `8.00/8.00 MHz`, sweep `9.84/9.42 MHz`. PSRAM vs SRAM penalty on 28 KB sweep (>16 KB XIP cache) is 2.9–3.0% @ 150 MHz and 4.3–4.5% @ 300 MHz; Core 1 continuous 34.8 FPS full-panel LCD blitting costs <=1.0%; `aud_late=0` at both clocks. |
| 13 | Audio, Alarms, VIRQ & Serial `SS.ComSt` | Exact ABI for `SS.Tone` (`$98`), `F$Alarm` (`$1E`), `F$VIRQ` (`$27`), `F$TimAlm` (`$26`), and `SS.ComSt` (`$28`) / `PD.PAR` / `PD.BAU` | **Settled (2026-12-11)** | Verified from `nitros9` `level2/coco3/modules/snddrv_cc3.asm`, `level2/modules/clock.asm`, `defs/cocovtio.d`, `defs/os9.d`, `defs/scf.d`, `level1/modules/sc6551.asm`, and `level1/modules/scf.asm`: `SS.Tone` (`$98`) requires `Y` pitch in `1..4095` (else `E$IllArg`), `X` MSB vol (`& $3F`, 0 returns OK immediately), `X` LSB duration in 1/60 s ticks, preserves `X`, period `= 16*(4096-pitch)+50` @ 1.789773 MHz, `NormBell` `pitch=4000` (~1,128 Hz). `F$Alarm` (`$1E`): `D=0` clear, `D=1` bell alarm (5 B `[Y,M,D,H,Min]`), `D=2` get (`D=AlPID:AlSig`, copies 6 B `G.AlPckt` to `[X]`), `A!=0` process alarm `(PID, sig)`, `$FFFF` written on trigger. `F$VIRQ` (`$27`): `X=0` delete `Y`, `X!=0` install 5 B packet (`Vi.Cnt=D, Vi.Rst, Vi.Stat` bit 7 reset / bit 0 `Vi.IFlag`, deletes non-reset entry on trigger, `E$Poll` if full) — user-space DAT access is a **pico-os9 extension** (upstream is system-state). `F$TimAlm` (`$26`) is reserved in `defs/os9.d` without a standard `clock.asm` implementation; the `A=0..3` per-process tick-alarm interface in `os9_kernel.c` is a **pico-os9 extension**. `SS.ComSt` (`$28`): `Y = (PD.PAR<<8)|PD.BAU`, GetStat returns DCD/DSR status in `B` (`0` = present), and `SS.Opt` SetStat also invokes `SS.ComSt` (`scf.asm:664-689`). |
| 14 | Mouse (`SS.Mouse`/`SS.MsSig`/`SS.GIP`/`SS.Relea`), pathlist skip & `SS.PCalc` | Exact ABI for mouse SetStat/GetStat, `I$Open` trailing space/comma skipping, `drive_num`, and `OS9_SS_PCALC` | **Settled (2026-12-11)** | Verified from `nitros9` `level2/coco3/modules/vtio.asm:1330-1565`, `defs/cocovtio.d:246-276`, `level1/modules/kernel/fprsnam.asm:97-103`, and executed NitrOS-9 3.3.0 `rename`/`edit`: `SS.Mouse` (`$89`) GetStat writes 32 B `Pt.*` (zeroed with `Pt.Valid=0` when window is inactive; `Pt.AcX` spans `0..639` on CoCo modes so 40-col modes scale 16 units/col, 80-col 8 units/col); `SS.Mouse` SetStat takes `X=(sample<<8)|timeout` (`$FF` unchanged), `Y` LSB auto-follow; `SS.MsSig` (`$8A`) fires immediately if button pending on active window else arms `(PID, R$X&$FF)`; `SS.Relea` (`$1B`) cancels both `SS.SSig` and `SS.MsSig`; `SS.GIP`/`SS.GIP2` (`$94`/`$99`) take `X=(Pt.Res<<8)|Pt.Actv` (`$FF` unchanged, `E$IllArg` if out of range). `I$Open`/`I$Create`/etc. advance returned `R$X` past trailing spaces and commas on non-high-bit pathlists (required by `rename` and `edit`). RBF `drive_num` (`PD.DRV`) is `0` for `/h0` and `0..3` for `/d0`–`/d3` across both boot and live mount. `OS9_SS_PCALC` (`$C0`) is a **pico-os9 extension** GetStat backing the resident `mount` and `pcalc` 6809 modules. |
| 15 | Direct screens (`SS.AScrn`/`DScrn`/`FScrn`/`PScrn`/`ScInf`), `SS.Montr` & `SS.Joy` | Exact register ABI, composite RGB-to-NTSC LUT, and joystick axis polarity | **Settled (2026-12-11)** | Verified from `nitros9` `level2/coco3/modules/co3hires.asm`, `cowin.asm`, `vtio.asm` (`L1255-1258`, `L1649-1661`), `joydrv_joy.asm`, and NitrOS-9 3.3.0 `GrfDrv` binary (`roms/nos96309l2v030300coco3_40d_1.dsk` `GrfDrv+$7CD`): `SS.Montr` (`$92`) uses `X` (`0`=Composite, `1`=RGB, `2`=Monochrome, `E$IllArg` if `>2`) and Composite mode translates raw RGB palette values through `GrfDrv`'s 64-byte RGB-to-composite table (`$00,$0C,$02,$0E,...`) before indexing the NTSC color LUT; `SS.AScrn` (`$8B`) accepts screen types `0..4` (`GetStat` / `X=$FFFF` returns capability `2` in `X`), returns handle `1..3` in `Y` and mapped address in `X`; `SS.DScrn` (`$8C`) / `SS.FScrn` (`$8D`) / `SS.PScrn` (`$8E`) / `SS.ScInf` (`$8F`) manage display, free, polymorph, and DAT map/unmap with per-window PID ownership (`E$DevBsy`); `SS.Joy` (`$13`) returns `X=0..63` (left→right), `Y=63` (up) to `0` (down), `A` bit0=Button1 / bit1=Button2. `SS.ScInf` as a GetStat is another call, for a window's own screen (`cowin.asm` `SS.SInf`; recorded 2026-12-17): `A`=blocks, `B`=first block, `X`=the working area's offset in them, `Y`=start column : columns, `U`=start row : rows, each start as `DWSet`/`OWSet`/`CWArea` was given it. |
| 16 | Multi-Vue frames (`SS.WnSet`/`SS.UMBar`/`SS.SBar`/`SS.MnSel`) & 25-row gfx windows | Frame colors and draw tables, menu/pull-down cell layout, which fonts and `Grp $CE` gadgets are used, and `CWArea`/`OWSet` origin | **Settled (2026-12-12, host only)** | Verified from `nitros9` `level2/coco3/modules/cowin.asm` (`DrawBar`, `TopBar`, `FSWinTbl`, `ScBar`, `SBox1`/`SBox2`, `DBox`, `L1728`–`L17E9`) and `level2/cmds/grfdrv.asm` (`txt.fixa`, `L064A`), and by running EOU `gshell` 1.27 on the host build: chrome always uses palette slots 0–3, menu text uses the colors current at `SS.WnSet` (not the live ones), text comes from the loaded 8-line `$C8` fonts, 25-row windows are 200 lines, `CWArea` is window-relative and `OWSet` is relative to the parent's working area. Not yet checked on a PicoCalc. |
| 17 | Get/Put buffer storage & `SS.MpGPB` | How `GrfDrv` allocates buffers, whether their number is limited, and what `SS.MpGPB` returns for one that shares a block | **Settled (2026-12-12; `SS.MpGPB` host only)** | Verified from `nitros9` `level2/cmds/grfdrv.asm` (`L08E1`, `L0975`, `L09A8`, `L0A3A`) and `level2/coco3/modules/cowin.asm` (`GPLoad`, `L0BD1`, `MapGPBReturn`), and by running EOU `gshell` 1.27 on the host build: buffers are rounded up to 32 bytes and packed into 8 KB blocks on a linked list, limited only by memory; one over 8 KB has its own blocks; `SS.MpGPB` returns `X` = mapped block + offset of the data; a `GPLoad` that fails does not consume its data. Recorded from NitrOS-9 (2026-12-14, `gpbufs`): `DefGPB`, `GetBlk`, `GPLoad` and `PutBlk` refuse group 0, group `$FF` and buffer 0 with `E$BadBuf`, `PSet` the last two, and `KillBuf` gives it when there was nothing to kill. `$FF` is for what is under overlays, here as there. Recorded too (2026-12-14, `gpdef`): `DefGPB` of a buffer that is there already gives `E$BadBuf`; a `GPLoad` or `GetBlk` too big for one gives `E$BufSiz`, and one that fits leaves it its size (`L0B3F`, `L0BC9`); and `PSet` takes a buffer's bytes as they are, one `DefGPB` made and a program filled through `SS.MpGPB` too (`L061D`). Not copied: a block that is killed while mapped is not used again until the process unmaps it or ends. |
| 18 | Window text, shapes & overlays, pixel for pixel | What `GrfDrv` leaves on the screen for `TCharSw`, `$1F $30`/`$31`, `$03`, `CurXY`, circles, arcs, scaling and `OWEnd` | **Settled (2026-12-12, host only)** | Verified by running the same writes on NitrOS-9 3.3.0 6309 in XRoar and comparing screen memory (`tools/record-gfx.py`, `test_gfx_oracle`), and from `level2/cmds/grfdrv.asm`: `TCharSw` 1 is transparent (`ChkTChr`); erase, insert and delete line leave the cursor where it is (`L1352`, `L1291`, `L12C5`); `CurXY` off the window is ignored (`L1186`); a circle is half as high as its radius, then scaled (`L1856`); scaling is by 8-bit factors that round up from .8 (`L05E7`, `L1E3A`); an arc keeps the side of its clip line where `(dy-yo2)(xo1-xo2) >= (dx-xo2)(yo1-yo2)` (`L1ADF`); `OWSet` fails if it cannot save (`L046A`). EOU's drivers agree. Two `GrfDrv` faults are not copied: an arc whose clip products pass 32,767 comes out in pieces, and a `PutBlk` under `LSet` at the block's original pixel-in-byte draws left of it (`L0DD5`). Screens that are no window are row 33. |
| 19 | Program writes to `$FF00–$FFFF` | Whether a user program may write to the I/O page, when its own module is in slot 7 | **Settled (2026-12-12)** | The CoCo 3 decodes `$FF00–$FFFF` as I/O in every map, and OS-9 does not stop a program using it: Koronis Rift (EOU 1.0.1 `/dd/CMDS/koronis`, `koronis_beta5.asm` `L5A1F`/`L5A2C`) sets and clears bit 1 of the PIA at `$FF20` around drawing each rift, with its 3-block module in slots 5–7. `os9_vm_fault_write` drops such a write. Below `$FF00`, see row 29 |
| 20 | `SYNC` and `CWAI` in a program | What ends the wait, when the VM asserts no interrupt line | **Settled (2026-12-12)** | On a CoCo 3 the 60 Hz clock interrupt does, and the program goes on where it was. The original Rogue (`rogue.dsk`; `rogue_orig.a` `L61DD` on EOU 1.0.1) polls `SS.Ready`, then runs `SYNC`. The kernel puts a process that stops in either to sleep for one tick, `X` untouched; a signal ends the wait too. `CWAI`'s stacked state is dropped, since nothing has changed (`os9_vm_end_wait`) |
| 21 | Lines, patterns, flood fill & coordinates off the window | Which pixels a slope takes, how a `PSet` buffer is read and what uses it, how `FFill` goes round an area, and which coordinates are refused | **Settled (2026-12-12)** | Verified as row 18 was, and from `level2/cmds/grfdrv.asm` at the `v3.3.0` tag (the later source differs): a line runs from its left end, one axis a step, its error from 0 (`L1724`); a pattern is 32 × 8 pixels of the screen's own type whatever its buffer says, fixed to the working area (`L1F60`–`L1F95`), masks colour bit by bit under any `LSet` (`L1FA3`–`L1FB2`), and is used by every shape, `FFill` and `PutBlk`, which takes one byte of it for the whole block (`L0DD7`); `FFill` obeys `LSet` too, and returns error 186 when it owes more than 141 spans (`L1DEE`); a coordinate off the window is error 189 and draws nothing (`L1DF6`), a radius or arc clip only past 639 or 199 (`L1E07`), and `LineM` moves the draw pointer even so; drawing in a text window is error 192, or 189 if the end is off its cells. Not copied: a pattern runs upside down along a slope on the 6309 (`L1760`), a patterned `FFill` can go round a hole for ever (here it stops, with error 186 after 20,000 spans), and a negative radius draws noise. On `STy` 20–22, which NitrOS-9 does not have, the same rules hold, except that `STy` 21 and 22 tile a pattern at its own size and widen its pixels, and the radius limit is 319 high. On the PicoCalc, `gshell` and Koronis Rift draw correctly; the pixel comparison and the errors were host only. |
| 22 | Windows that share a screen | What `DWSet` types 0 and `$FF` mean, what it refuses, what is shared, and what `DWEnd` leaves | **Settled (2026-12-12)** | Verified as row 18 was, and from `cowin.asm` and `grfdrv.asm`: 0 is the screen of the window the process has selected (`P$SelP`) and `$FF` the one displayed (`L075C`); outside the screen is error 189, whose rows the first window sets at 24 or 25 (`L01C8`); overlapping a window there is error 195, unless that one has `DWProtSw` off, and overlays do not count (`L01FB`). The palette and border are the screen's. `DWEnd` clears the window's area to colour 0, not its background, while others are on the screen, and frees it with the last (`L03CB`, `L03F4`). On the PicoCalc (2026-12-13), a split text screen works; the pixel comparison was host only. |
| 23 | Graphics pointer (`GCSet`, `PutGC`, auto-follow) | What the pointer is, where its coordinates are, whose it is, and how it follows the mouse | **Settled (2026-12-13, host only)** | Verified as row 18 was, and from `cowin.asm` and `grfdrv.asm`: the pointer is a Get/Put buffer XORed on to the screen (`L15FE`), with its top left at the `PutGC` position in pixels of the screen, so there is no hot spot and neither the working area, scaling, `LSet` nor `PSet` matters. `GrfDrv` takes it off before it draws (`L15E2`) and the clock puts it back, so nothing drawn or got includes it. Only the window displayed shows its pointer or moves it (`L151B`), anywhere on the screen; the position is kept when another is selected (`<$3D`). `GCSet` group 0 hides it; a buffer that is not there changes nothing and is no error, as CoWin loses it (`L060C`). A new window has none, and an overlay has its parent's (`L04CC`). With auto-follow the pointer is at the mouse, with X halved on a 320 screen, and is buffer 1 of group `$CA` outside the working area (`L1B4D`–`L1C11`); this was then recorded too, from CoWin, as the released disk's CoGrf does not have it. A button down in another window of the screen does nothing: CoWin looks for that window, but tests the one it is leaving each time (`L1B8D` leaves what it found in X, and `L1C19` takes Y). Read from the source only: on coming back a window with none of its own keeps the arrow. Not copied: on coming back into the working area the arrow stays until the mouse moves again; `DWSet` `$FF` while the pointer shows leaves its picture on the screen (`L15FE` takes `$FF` for a text type); a `PutGC` off the right or bottom writes to memory past the line or screen, and here is clipped; and a killed buffer's picture stays until its memory is used again, where here the pointer goes. |
| 24 | Keyboard mouse | How VTIO turns it on, for which windows, and what its keys do | **Settled (2026-12-13, from the source)** | `level2/coco3/modules/vtio.asm` (`L0160`, `L017E`–`L0225`, `L0369`) and `cowin.asm` (`L03F9`): `Ctrl+Clear` toggles the `KeyMse` bit of `V.ULCase`, once however long it is held, so each window has its own; a window being set up takes that of the one displayed. While it is on, an arrow moves the pointer by 8, with Shift by 1, and with Ctrl to the edge; `F1` and `F2` are buttons A and B; none of them is a character. The PicoCalc has no `Clear`, so `Ctrl+Tab` is the toggle. Its stock keyboard firmware sends nothing for `Shift+Left` and `Shift+Right` (`HW §6.3`), so `Shift+Tab` and `Shift+Del` are those, as they are for text; the PKB2 firmware sends the arrow with Shift held, which is taken too. Shift wins over Ctrl (`L01A2`, `KL00B5`). `SS.Joy` is neither the pointer nor the keys (M10). In use on the PicoCalc with PKB2 the same day. |
| 25 | Blinking text | What keeps and drops the blink attribute, and how fast it goes | **Settled (2026-12-14)** | The attribute as row 18 was, and from `grfdrv.asm`: it is bit 7 of each character's attribute, which what erases leaves out (`MakeChar`) and an overlay takes from its window (`L04CC`). The rate by tracing NitrOS-9 3.3.0 6309 as it boots in XRoar: the kernel writes `$0900` to the GIME's timer (`$FF94`) and leaves `TINS` (`$FF91` bit 5) off, so it counts lines of 63.56 µs, and nothing in the 40 s traced set either again. XRoar's GIME turns blinking text over each time that runs out, after 2,305 or 2,306 lines: 146.5 ms. It is drawn in its background colour while off. In use on the PicoCalc the same day. Not compared with a real CoCo 3. |
| 26 | Text cursor | What it looks like, how big it is, and which window shows one | **Settled (2026-12-14, host only)** | Verified as row 18 was, and from `grfdrv.asm`: on a text screen the colours of the cell's attribute change places, blink and underline kept (`L158B`); on a graphics screen every pixel of one cell of the window's font is turned over, whatever is under it (`L10FA`), without `PropSw`, bold or underline (`L15A5` clears them), so with proportional text it is still as wide as the font. Like the pointer it is off while `GrfDrv` draws and the clock puts it back (`L150C`, `L1500`). Only the window displayed has one, and only with `NoCurs` clear (`L157B`); an overlay copies that bit from its window (`L04CC`). CoWin turns it off in its menus (`L181D`). `$08` in the first column goes to the last of the line above, and stays on the first line (`L11F9`). |
| 27 | Characters `$80`-`$FF` | Which character each byte shows, on text and graphics screens | **Settled (2026-12-14, host only)** | Verified as row 18 was, for every byte from `$20`, and from `grfdrv.asm`: a font of `$700` bytes has 224 characters and `$E0`-`$FF` are its first 32 (`txt.fixa`). Any other has 128, and (`NormRMap`) `$C0`-`$FF` less `$C1`, bit 5 ignored, are characters 0-25, or a full stop; `$80`-`$BF` less `$90`, bit 4 ignored, are full stops up to 25 and themselves from there, so `$AA`-`$AF` and `$BA`-`$BF` are 26-31 and `$80`-`$9F` become `$F0`-`$FF`. A graphics font has none of those and shows a dot (`L0FFA`); the GIME looks at 7 bits and shows `p` to `~` and an underscore. On a text screen `^`, `_` and the grave accent are sent as `$60`, `$7F` and `$27` (`L0F7C`), where the GIME has the first two and an apostrophe. |
| 28 | `F$MapBlk` & `F$ClrBlk` | Registers, errors, which slots are used, the stack check, and who owns a mapped block | **Settled (2026-12-15, host only)** | From `nitros9` `level2/modules/kernel/fmapblk.asm`, `fclrblk.asm`, `ffreehb.asm` and `krnp2.asm` at the `v3.3.0` tag: both are user calls (`$4F`, `$50`). `F$MapBlk` maps `B` blocks from `X` on into the highest run of `B` free slots, slot 0 included, and returns its address in `U`; 0 or more than 8 blocks is `E$IBA` (219), no run `E$MemFul` (207). `F$ClrBlk` empties `B` slots from `U`; `B` = 0 does nothing, `U` not at a slot's start is `E$IBA`, and so is emptying the slot of `P$SP` when `U` is at or below it (the VM traps `SWI2` before the frame, so `P$SP` is `S` less 12, or 14 in 6309 native mode). NitrOS-9 frees no block in either, and on `F$Exit` only the data slots'. Not copied: a block that is not RAM in the pool is `E$IBA` (when there is room; no room is still `E$MemFul`), where NitrOS-9 maps it; a mapped block is held, as an `SS.MpGPB` one is (row 17), and a free one claimed, until the slot is emptied, so no one else is given it. A process releases a block only from a slot it holds it in (`held_slots`: its data, `SS.MpGPB`, `F$MapBlk`), so a screen or module mapped into a hole `F$ClrBlk` left in the data area is only unmapped, and `SS.FScrn` unmaps every mapping of the screen before it frees it; and slots past the eighth are `E$IBA`, where NitrOS-9 writes past the DAT image. As in NitrOS-9, `F$ClrBlk` frees no block of the process's own data: EOU's Thexder empties three data slots, maps its window's screen there, and maps its own blocks back by number when it ends. They are kept (`parked`, `OS9_MAX_PARKED`) until `F$Exit` or `F$Chain`, which release them, where NitrOS-9 loses them until it reboots. Tested by `Worker6809` `B` in `test_os9_kernel`, and run by EOU's Thexder on the host and on a PicoCalc (2026-12-15). |
| 29 | Memory a program may touch outside its own | What happens on a read from an empty slot, and a write to a module | **Settled (2026-12-15, host and PicoCalc)** | From `nitros9` `defs/coco.d` at the `v3.3.0` tag: an empty slot holds `DAT.Free` (`$333E`), which the GIME's MMU takes as a block of RAM, and NitrOS-9 write-protects nothing. EOU's Thexder relies on both: `ThexS` pulls 8 bytes with 7 left below `$8000` (`thexs.asm` line 178), and the game patches a branch in its own code (`Thexder+$247C`, `sta $0028,pcr`). So a read from an empty slot goes on, and a write to a module's R/O slot lands; both in `os9_vm_fault_read` and `os9_vm_fault_write`, off the fast path. A fetch from an empty slot and a write to one are still faults, so a program that runs away still stops. A fetch is a read of the byte just before the PC, as the CPU fetches with `RD(pc++)`; a TFM's reads (its PC back at the TFM), and stack, indexed and vector reads, are data. A fault ends the process, and the rest of the instruction it was in does nothing: its writes are dropped, the RAM's too, and its `SWI2` is not made, so an operand fetched as `$FF` cannot change a module other processes share (`test_vm_6809`). Ours: what a read from an empty slot gives, `$FF`. `DAT.Free` says which block is mapped, not what is in it. Not copied: a write to an empty slot, which NitrOS-9 lets go into that block. |
| 30 | `SS.Joy` and an empty port | What `SS.Joy` returns, how `X` chooses a stick, the buttons' bits, and what a port with nothing in it reads | **Settled (2026-12-17, host; recorded in XRoar)** | From `nitros9` `level2/modules/vtio.asm` `GSJoy` and `level2/modules/joydrv_joy.asm` at the `v3.3.0` tag: a window that is not `G.CurDev` gets `A=0`, `X=0`, `Y=0`. The one displayed reads `J$JyBtn` (PIA0 `PA0`–`PA3` turned over: the right stick's button 1, the left's, the right's button 2, the left's), shifted right once if `R$X`'s low byte is not 0, then `A` bit 0 is button 1 and bit 1 button 2. Its position comes from `J$JyXY` low resolution, given that byte plus 1 and taking bit 1 for the left: so 1 and 2 are the left stick, 0, 3 and `$FF` the right, while the buttons are the left's for any but 0. `X` is the place JoyDrv's six-step search finds, 0 (left) to 63, and `Y` is 63 less it (63 up). The search reads a place's lower edge exactly, and XRoar's empty port (32767) as 32, so nothing in a port gives `X=32`, `Y=31`. Recorded from NitrOS-9 3.3.0 in XRoar 1.13 for `X` = 0, 1, 2, 3, `$FF` and `$100`, and from a window not displayed (`test_gfx_oracle` `joy`). Not from a real CoCo 3: an unplugged port's reading is XRoar's. Not copied: `J$MsBtn`, by which a stick's buttons are also the mouse's (`L0229`), a button sequence a `Clear` and a button a carriage return in a paused screen (`L0381`); the keyboard mouse (#24) is the mouse here. |
| 31 | Alt on a CoCo 3 | What a program reads for a key with Alt held, and which Alt chords the system keeps | **Settled (2026-12-17, host)** | From `nitros9` `level2/modules/keydrv_cc3.asm` at the `v3.3.0` tag, `L00E0`: with Alt down, a character from `$40` to `$5A` gets `$20`, then every character gets `$80` (`ora #$80`), including the special keys' table (`L01DC`): the arrows `$8C`/`$8A`/`$88`/`$89` (Shift `$9C`…, Ctrl `$93`…), Enter `$8D`, Break `$85`, digits `$B0`–`$B9`, and Ctrl's letters `$81`–`$9A`. F1 and F2 already have bit 7 (`$B1`–`$B6`). Clear's `$82`–`$84` go to VTIO for the windows and keyboard mouse and are not characters. `vtio.asm` `L03C8` takes `$9B` (Ctrl+Alt+Break) for `F$Debug` and never buffers it. Nothing else under Alt is the system's: `pico-os9` keeps only `Ctrl+Alt+Del`, and its own keys are `F3`–`F5`, which a CoCo 3 has not. `test_os9_keymap` checks each code. |
| 32 | How deep overlays nest | How many `OWSet` overlays a window may have, what else counts, and the error past it | **Settled (2026-12-21, host and PicoCalc; recorded in XRoar)** | From `nitros9` `level2/modules/cowin.asm` and `defs/cocovtio.d` at the `v3.3.0` tag: there are 32 window tables (`MaxWind`). A window device takes one at Init (`L01F4`) and an overlay one at `OWSet`, before GrfDrv checks its coordinates (`L07B0`), from any window; with none left it is `E$TblFul` (193). GrfDrv has no limit of its own. Recorded from NitrOS-9 3.3.0 6309 in XRoar (`test_gfx_oracle` `ovnest`, `govnest`, `ovfull`): with `/term` and one window open 30 nest, and a 31st is 193 even with no size; a second window with 10 overlays and a third only opened leave 18; `OWEnd` with no overlay is 195. On the PicoCalc the same day, `/term` alone took 31, and 25 beside `/w1` with 5. Not copied: `L07CF` searches a 33rd entry, past the table, which was not free in XRoar; and CoWin's Init ignores a full table (`L01F4`), where here each window has its own. |
| 33 | CoVDG's text screen | What makes a device one, what each code and character does, what `SS.AlfaS`, `SS.Cursr` and the rest answer, and its colours | **Settled (2026-12-22, host and PicoCalc; recorded in XRoar)** | From `nitros9` `level2/modules/covdg.asm` and `vtio.asm` at the `v3.3.0` tag: VTIO's Init takes CoVDG where `IT.PAR` has bit 7 clear, and bit 0 of it is `VD.CFlag`, lower case or inverse capitals. The screen is 512 bytes of VDG codes with the cursor one of them (`$AF`), taken off and put back by every move. Recorded from the larger CoVDG on the release's second disk, on NitrOS-9 3.3.0 6309 in XRoar (`test_gfx_oracle` `vtext`, `vctrl`, `vcursor`, `vescape`, `vcase`, `vcase-caps`, `vstat`): a `CurXY` past the end is ignored and leaves the cursor off; `$1B` does `$21`, `$30` and `$31` and ignores the rest without taking their parameters; a palette register over 16 or a colour over 63 is `E$IllArg` (187), and 16 is taken; `$1F` takes one byte; `$10`-`$1D` with no graphics screen, `SS.AAGBf`, `SS.SLGBf` and `SS.DStat` are `E$NotRdy` (246). A set `SS.ComSt` never reaches CoVDG in this release, and is 208. The palette is CoVDG's `L011A`; slots 12 and 13 for text and 8 for a block's dark part are from XRoar's `tcc1014.c`, not from a real CoCo 3. Not copied: palette register 16 writes past the table; a set `SS.ComSt` is SCF's here, and returns no error; `CurXY` before the screen's start is ignored, where NitrOS-9 compares only with its end; and `/term` cannot be one. |
| 34 | CoVDG's CoCo 2 graphics | What `$0F`-`$1D` draw, pixel for pixel, what `SS.DStat`, `SS.AAGBf` and `SS.SLGBf` answer, and the colours | **Settled (2026-12-22, host and PicoCalc; recorded in XRoar)** | From `nitros9` `level2/modules/covdg.asm` at the `v3.3.0` tag, and recorded on NitrOS-9 3.3.0 6309 in XRoar (`test_gfx_oracle` `vg256`, `vg128`, their `-circles` and `-fill`, `vgmode`, `vgbuf`). The 6809's CoVDG gives the same but for the two `-fill` cases, where it fills nothing and says nothing, as it does with no memory for the stack. Y goes up from the bottom and is 191 at most; X is halved in the 128 wide mode, but for a circle. `$17`, `$19` and `$1C` erase one shape. `$0F` with a mode over 1 is `E$BMode` (203), with the colour changed; its colour has bit 2 for the other set, and in the 128 wide mode bit 3 to be shown as 256 wide. A fill that needs over 128 spans kept goes on with those it has, and is error 245. `SS.DStat` gives the pixel at the cursor in A, the screen in X and the cursor in Y. `SS.AAGBf` gives 1, then 2, then is 203. `SS.SLGBf` past 2, or of one not there, is 187; it displays the screen only if X is not 0. The palette slots, 0-7 for 4 colours and 8-11 for 2, and the border, 9 or 11, are from XRoar's `tcc1014.c`, not from a real CoCo 3. Not copied: a line of one step across starts with what was on the stack; `$12` leaves its buffers' numbers behind, to be freed again; a fill from past the right edge, or in the stripes a bad mode leaves for a colour (it would never end); and a window come back to displays the screen that was displayed, not the one drawn on. The colours a television makes of a 256 wide screen are #36. |
| 35 | Speech/Sound Cartridge under NitrOS-9 | What `SSPak` does with each character, when a write returns, what else it answers, and how much text the cartridge holds | **Settled (2026-12-22, host, from the source and the cartridge's firmware)** | From `nitros9` `level1/coco1/modules/sspak.asm` and `ssp.asm`, `level1/modules/scf.asm` and `ioman.asm`. Bit 7 is cleared; a control character is sent as a space, and a carriage return as itself; a space with 200 characters or more sent is a carriage return. The write returns when the cartridge stops speaking. SInit and STerm write 1 then 0 to `$FF7D`. Read is `E$BMode`, GetStat and SetStat `E$UnkSvc`. The descriptor's mode is `$52` (SHARE, PWRIT, WRITE), and IOMan refuses an open outside it with `E$BMode`. How much text the firmware holds, 254 characters, and that it wedges on the next, are from running it (the owner's dump) on `pico-coco3`'s model, not from a real cartridge. |
| 36 | Artifact colours | What colours black and white pixels on a VDG screen make, and which pixel has which | **Settled (2026-12-22, host; against XRoar's renderer)** | XRoar 1.13's `vo_render.c`: which pixels its simple renderer colours for *simple*, and its 5-bit one, XRoar's default, for *full*, with the phases its inputs KBRW (*blue*) and KRBW (*red*). `test_artifact_oracle` links that renderer and compares 16,000 lines drawn from random bytes, half of them with random palettes, in both modes, sets of colours and phases: the same pixels are coloured, and where XRoar has its plain blue or orange, so have we. The colours themselves are our own (§6.1), not measured on a real CoCo 3; nor is it known which phase a CoCo 3 starts in, so the setting's names say only which pair is blue. |
| 37 | DriveWire's `tcp` commands on `/N` | What a program writes to a network channel, what comes back, and what ends it | **Settled (2026-12-22, from the source and by running 3.3.0's `telnet`, `inetd`, `login` and `httpd`)** | From `nitros9` `lib/net.as`, `level1/cmds/telnet.as` and `inetd.as`, and `DriveWire/DriveWireServer` `DWAPITCP.java`, `DWVPortHandler.java` and `DWDefs.java`. A program opens `/N`, turns off echo and auto line feed, and writes the command ended by `$0D`. The answer is a line, `OK <text>` or `FAIL <nnn> <text>`, and `net.as` returns `nnn` as the error: 10 syntax, 120 network, 121 I/O, 122 unknown host, 123 no such connection. A listening channel gets `<n> <local port> <host>` and `$0D` for each caller, and `inetd` opens another `/N` to `tcp join <n>`, or `tcp kill <n>`s it. When the other end closes, the server waits until its buffer is empty and `dwio` puts `S$HUP` in every process with a path to the channel, over any signal it had pending (`DWVPortTCPConnectionThread.java`, `dwio.asm` `RootThrough`). 3.3.0's `telnet`, run in `test_os9_net` on both CPUs, says "Connection closed by foreign host." on it, and exits with `nnn` as its error for a `FAIL`. Given a port, it ends the command with two carriage returns, which DriveWire takes for a command and an empty one. The server says `OK` to a `tcp connect` before it has connected and nothing if it then fails; pico-os9 answers when it knows. For a caller on a `telnet` listen the server sends `WILL ECHO` and `WILL SGA` and throws away the first 9 bytes that come back, and drops LF or NUL after a carriage return unless `PD.INT` and `PD.QUT` are both 0; `banner` sends a file of the server's, and `protect` and `auth` do nothing. pico-os9 reads telnet's commands wherever they come and has no banner. 3.3.0's `inetd`, `login` and `httpd` run in `test_os9_net` on both CPUs with the disk's own `inetd.conf`. `httpd` leaves without a word if there is no `WWWROOT` |
| 38 | The radio beside everything else | SRAM, Core 1 stack, join time, and its effect on the LCD, `/sd` and audio, at 150 and 300 MHz | **Settled (2026-12-22, PicoCalc)** | On the Plus 2 W, joined to a WPA2 network at -65 dBm, with `PICO_OS9_NET_TEST` and `pcalc bench` run beside TCP traffic from a Mac; the figures are in `docs/milestones.md`. Audio is never late (`aud_late=0`) at either clock. With traffic both ways the LCD goes from 34 to 30-31 frames a second, a disk sector from 0.70 to at most 1.15 ms, and the VM loses up to 5%. The longest poll is 4.8 ms, and a join holds Core 1 for 6 ms, or 43 ms when the network is not there. Core 1's stack is at most 988 of 4,096 B. The radio takes 720 ms to start and 3 s to get an address, or 14 s while lwIP looked for another with the same one (`LWIP_DHCP_DOES_ACD_CHECK`, now off). A ping takes 9 to 430 ms, 81 on average, as the radio sleeps between beacons |
