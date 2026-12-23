<img src="assets/icon.svg" width="64" height="64" alt="">

# pico-os9

[![ci](https://github.com/BlairLeduc/pico-os9/actions/workflows/ci.yml/badge.svg)](https://github.com/BlairLeduc/pico-os9/actions/workflows/ci.yml)

A native **NitrOS-9 Level 2–compatible operating system** for the **ClockworkPi PicoCalc** (Pimoroni Pico Plus 2 / Plus 2 W, RP2350B), written in C11 against the Raspberry Pi Pico SDK.

Instead of emulating a TRS-80 Color Computer 3's GIME/PIA hardware, `pico-os9` implements the OS-9 Level 2 kernel, preemptive scheduler, memory manager, file managers (`RBF`, `PCF`, `SCF`, `PipeMan`), multi-window graphics engine, and PicoCalc peripheral drivers **natively in ARM**. Each user process executes unmodified **MC6809 or HD6309 NitrOS-9 Level 2 binaries** inside a lightweight per-process VM whose `SWI2` system calls trap directly into ARM.

> **Compatibility scope:** `pico-os9` implements the OS-9 Level 2 ABI (`SWI2` syscalls, `WindInt`/`GrfDrv`, `SS.Mouse`, `SS.Tone`, `F$Alarm`/`F$VIRQ`, `RBF`/`PCF`/`SCF`/`PipeMan`). Real NitrOS-9 3.3.0 software (`Shell+ v2.2a`, `BASIC09`, `RunB`, `GFX2`, `asm`, `edit`, `disasm`, `wcreate`, `display`, `date`/`setime`, etc.) runs unmodified. Software that pokes CoCo 3 hardware registers directly belongs in a hardware emulator.

## Features

- **Native ARM OS-9 Level 2 kernel:** Preemptive multitasking, 8 KB DAT-mapped memory blocks, module directory with CRC-24 validation, inter-process signals, pipes (`/pipe`), `F$Alarm`/`F$TimAlm`/`F$VIRQ`, and real-time clock (`F$Time`/`F$STime`).
- **Per-process MC6809 & HD6309 VM:** Runs unmodified 6809 and 6309 NitrOS-9 Level 2 user modules at **4.65–5.70 MHz** (150 MHz default) or **9.35–11.46 MHz** (300 MHz optional via `/os9/os9.ini`).
- **16 MB total PSRAM utilized:**
  - **8 MB QSPI PSRAM** (Pico Plus 2) -> **8,160 KB free OS-9 Level 2 RAM** (`1,024` × 8 KB blocks).
  - **8 MB carrier SPI PSRAM** (PicoCalc `APS6404L`) -> **`/r0` RAM disk** (`32,768` × 256 B sectors), preserved across soft reboots or preloaded from an SD image at up to **5.20 MB/s write / 4.66 MB/s read** (`5.89 MB/s` live read).
- **Flexible storage:**
  - **`/h0` (`/dd`)** and hot-swappable **`/d0`–`/d3`**: standard OS-9 RBF disk images (`.vhd` / `.dsk`) on the microSD card.
  - **`/sd`**: native FAT32 access (`DT.PCF`) directly from OS-9 commands (`dir /sd`, `copy /sd/file /r0/file`, etc.).
- **Multi-window display & 2D graphics:**
  - 8 concurrent windows (`/term` + `/w1`–`/w7`) with a toggleable 10 px status bar.
  - 4 native PicoCalc 320×320 text modes: **64×32** (default, 5×10), **53×32** (6×10), **40×32** (8×10), **80×32** (4×10).
  - CoCo 3 `WindInt`/`GrfDrv` graphics (`STy 1–8`) and PicoCalc native 320×320 graphics (`STy 16–22`) with `GFX2` support, Get/Put buffers, and the graphics pointer (`GCSet`, `PutGC`), and OS-9's own keyboard mouse (`SS.Mouse` / `SS.MsSig`).
- **Peripherals & built-in tools:**
  - Stereo PWM5 DMA audio (`36.6 kHz`, 11/12-bit) for `$07` BEL and `SS.Tone`.
  - **`/ssp`**, the voice of Tandy's Speech/Sound Cartridge (`echo I can talk. >/ssp`), given its two ROMs.
  - PicoCalc USB-C CH340C serial port as OS-9 **`/t1`** (`115200 8N1` default, `SS.ComSt` baud/framing, optional auto-shell).
  - Automatic local time from **`picocalc-shell`** (RP2350 AON timer + POWMAN timezone offset) when launched via the shell, falling back to an optional DS3231 I2C RTC on `GP4`/`GP5`, synced to OS-9 `date`/`setime` and FatFs timestamps.
  - Resident 6809 **`mount`** and **`pcalc`** utilities + **`F5` System Menu overlay** + SD-stored **`/os9/os9.ini`** (zero internal flash writes during normal operation).

## Hardware Requirements

- **ClockworkPi PicoCalc** (320×320 ST7365P LCD, STM32 keyboard/backlight/battery southbridge, 8 MB carrier SPI PSRAM, microSD slot, USB-C CH340C UART, stereo speaker/headphone jack).
- **Pimoroni Pico Plus 2** (`pimoroni_pico_plus2_rp2350`) or **Pimoroni Pico Plus 2 W** (`pimoroni_pico_plus2_w_rp2350`) — RP2350B with 16 MB flash and 8 MB QSPI PSRAM.
- **microSD card** formatted FAT32 (or exFAT) containing a NitrOS-9 Level 2 RBF disk image (`.dsk` or `.vhd`).
- *Optional:* DS3231 RTC module on `i2c0` (`SDA=GP4`, `SCL=GP5`).

See [docs/hardware-notes.md](docs/hardware-notes.md) and [docs/design.md](docs/design.md) for full wiring, pin maps, and memory budgets.

## Quick Start

### 1. Flash the Firmware

Download or build the release UF2 for your board (`pimoroni_pico_plus2_rp2350` or `pimoroni_pico_plus2_w_rp2350`), hold **BOOTSEL** while connecting USB, and copy `pico-os9.uf2` to the `RP2350` mass-storage drive (or flash via SWD with `tools/flash.sh`).

### 2. Prepare the microSD Card

Third-party NitrOS-9 disk images are not distributed in this repository. To obtain official **NitrOS-9 3.3.0 Level 2** CoCo 3 disks (6809 or 6309), download them from the [NitrOS-9 SourceForge releases](https://sourceforge.net/projects/nitros9/files/releases/v3.3.0/) or run `./tools/fetch-os9.sh` on a host machine (which fetches and SHA-1-verifies the official disks listed in [roms/README.md](roms/README.md) into `roms/`).

Copy your disk images onto the microSD card:

```text
/os9/
  boot.dsk        # or boot.vhd (mounted as /h0 and default /dd)
  d0.dsk          # optional /d0 (or d0.vhd)
  d1.dsk          # optional /d1 (or d1.vhd)
  d2.dsk          # optional /d2 (or d2.vhd)
  d3.dsk          # optional /d3 (or d3.vhd)
  os9.ini         # optional configuration (see os9.ini.example)
  wifi.ini        # optional, Plus 2 W: the network to join (see wifi.ini.example)
  pic-7040-510.bin # optional, for /ssp: the Speech/Sound Cartridge's firmware
  sp0256-al2.bin  # optional, for /ssp: its speech chip's ROM
```

**Auto-discovery order:**
- **`/h0`:** Uses `boot_disk` from `/os9/os9.ini` if set; otherwise checks `/os9/boot.vhd`, `/os9/boot.dsk`, `/os9/dd.vhd`, `/os9/dd.dsk`, `/os9/h0.vhd`, `/os9/h0.dsk`, then the first `.vhd`/`.dsk` in `/os9/`, then `/`.
- **`/d0`–`/d3`:** Uses `d0`–`d3` from `/os9/os9.ini` if explicitly set (`none` leaves a slot empty); otherwise auto-mounts `/os9/dN.vhd` or `/os9/dN.dsk` if present.
- **`/ssp`:** Speaks what is written to it, a line at a time, when both of the cartridge's ROMs are there and are the dumps in [roms/README.md](roms/README.md). They are not distributed here. The cartridge's sound and music are not supported, only its speech.
- **Wi-Fi (Plus 2 W):** With `/os9/wifi.ini` ([wifi.ini.example](wifi.ini.example)) the PicoCalc joins that network as it boots, which takes about 0.7 s longer, and `pcalc` shows its address a few seconds later. NitrOS-9's own `telnet` works over it: it is on NitrOS-9 3.3.0's DriveWire disk, `nos96809l2v030300coco3_dw.dsk` in `nos96809l2v030300coco3.zip`. Put that on the card, `mount /d1` it, and `/d1/cmds/telnet <host> [port]`; Ctrl+Y then `q` leaves. A refused call is error 121, an unknown host 122, and no network 120. A BBS that sends ANSI codes ends `telnet` with error 208: windows do not know them yet. **Calls to the PicoCalc** are off until `net_listen = on` is in `os9.ini`. Then `inetd&`, from the same disk, answers as its `SYS/inetd.conf` says: port 6809 for `telnet`, with `login`, and port 8809 for `httpd`, which needs a `WWWROOT` directory at the root of the disk. Its line there must not have the word `telnet` (`8809,httpd,` is right), or a browser refuses the page: telnet's own bytes come first. `protect`, `auth` and `banner` do nothing here. **Change `SYS/password` first:** with NitrOS-9's own, a caller who only presses Return is let in as the superuser. Nothing is encrypted, and `httpd` shows any file to anyone on your network. Programs cannot see the file through `/sd`.
- **`/dd` (default boot drive):** Defaults to `/h0` (configurable via `dd = h0|d0..d3|r0|sd` in `/os9/os9.ini`). Just like OS-9 `SysGo`, `pico-os9` loads `/dd/cmds/shell`, executes `/dd/startup` if present (disable with `startup = off`), and starts the interactive `Shell+` with `pwd` = `/dd` and `pxd` = `/dd/cmds`.

### 3. Boot

Insert the microSD card and power on the PicoCalc. `pico-os9` boots from `/dd`, runs `/dd/startup` (if present), and drops to the NitrOS-9 `Shell+` prompt (`{term|..}/dd:`) in under 1 second.

## Keyboard Shortcuts

| Shortcut | Action |
|---|---|
| `F3` / `Shift+F3` | The next window in use (`/term`, `/w1`–`/w7`), or the one before |
| `F4` | Toggle 10 px status bar |
| `F5` | Toggle the **PicoCalc System Menu** overlay (drive swap, VM speed, bar, view, artifact colours, joystick, backlight, save INI, reboot) |
| `Ctrl+Tab` | Turn OS-9's keyboard mouse on or off in this window (`Ctrl+Clear` on a CoCo 3); the status bar shows `M` |
| `Ctrl+Alt+Del` | Clean soft reboot (flushes caches; preserves `/r0` when `ramdisk = preserve`) |

Every other Alt chord is the program's, as on a CoCo 3: the key with bit 7 set,
letters lower case (`Alt+S` is `$F3`, `Alt+M` `$ED`, `Alt+Up` `$8C`). The PicoCalc's
keyboard keeps `Alt+,`, `Alt+.`, `Alt+Space` and `Alt+B` for its backlights and
battery. The menu's View shows 640-wide graphics and 80-column text by sub-pixel, or
averaged; its LCD and key rows set the backlights. Artifacts and Phase are the colours a
television makes of a CoCo 2 graphics screen in white on black: Off, Simple (by pairs of
pixels) or Full (by each pixel's neighbours), and Blue, Red or Random for which is which.

While the keyboard mouse is on, these keys are the mouse and not characters:

| Key | Action |
|---|---|
| Arrows | Move the pointer by 8 |
| `Ctrl` + arrow | Move it to the edge of the screen |
| `Shift` + arrow | Move it by 1 |
| `F1` / `F2` | Button A / button B |

The PicoCalc's own keyboard firmware sends nothing for `Shift+Left` and
`Shift+Right`: with it, use `Shift+Tab` and `Shift+Del`. With
[picocalc-pkb2](https://github.com/BlairLeduc/picocalc-pkb2) either works.

The program draws the pointer, as on a CoCo 3, so a shell window shows none.

## Joystick

The arrows can be a CoCo 3 joystick, as in pico-coco3. Choose it in the `F5`
menu, or with `joystick` in `/os9/os9.ini`:

| Mode | The stick |
|---|---|
| L Analog | The left port. A run moves one place, then faster, up to 48 places a second, and stays where it is let go |
| L Digital | The left port. The stick is at the edge while an arrow is held, and in the middle when none is |
| Off | Both ports empty (the default). The arrows and the brackets are keys |
| R Digital | The right port, as L Digital |
| R Analog | The right port, as L Analog |

While it is on, these keys are the stick and not characters, and the status bar
shows `JLA`, `JLD`, `JRD` or `JRA`:

| Key | Action |
|---|---|
| Arrows | The stick |
| `]` | Button 1 |
| `[` | Button 2 |

`Ctrl`, `Shift` and the rest are still keys, so a program's own keys (Thexder's
`Ctrl+Q`) still reach it. In a window with the keyboard mouse on, the arrows are the
mouse's and `]` and `[` type, and the stick stays where it is. Only the window
displayed reads the stick.

## Resident OS-9 Utilities

Two small 6809 program modules (`mount` and `pcalc`, 149 B each) are preloaded as resident modules in memory and work from any OS-9 shell without modifying your NitrOS-9 disk image.

### `mount`

| Command | Description |
|---|---|
| `mount` | List `/h0`, `/d0`–`/d3`, `/r0`, and `/sd` with paths, sizes, and `[RO]` / `[RAW]` / `[/dd]` status |
| `mount /d0..3 <path>` | Live-mount or atomically hot-swap an SD `.dsk`/`.vhd` image, including unformatted `[RAW]` images ready for `format` (paths without a leading `/` resolve under `/os9/`; `/sd/...` prefix is accepted) |
| `mount -u /d0..3` | Safely unmount `/d0`–`/d3` (refuses with `E$DevBsy` if files or a CWD are open) |

### `pcalc`

| Command | Description |
|---|---|
| `pcalc` | Show active window, font mode, bar state, free RAM, backlights, battery, CPU clock & default VM mode |
| `pcalc bar on\|off` | Toggle 10 px status bar |
| `pcalc bkl <16..240>` | Set LCD backlight level |
| `pcalc kbkl <0..240>` | Set keyboard backlight level |
| `pcalc cpu 6809\|6309\|6309_emu` | Set default VM CPU mode for newly forked processes |
| `pcalc speed max\|3.58\|1.79\|0.89\|<kHz>` | Set VM execution speed limiter (`max` = unthrottled, `1.79` / `coco` = stock CoCo 3, or `100`–`20000` kHz) |
| `pcalc clock 150\|300` | Configure RP2350B system clock (`150` or `300` MHz) for next boot |
| `pcalc mkdisk <path> [KB\|M]` | Create a new blank `.dsk`/`.vhd` image on SD (default `720KB`, range `16KB`–`32MB`; never overwrites) |
| `pcalc save` | Atomically write current settings to `/os9/os9.ini` (via `.new` + rename) |
| `pcalc bench` | Run the built-in 6809/6309 SRAM vs PSRAM VM + LCD contention + `/r0` benchmark |
| `pcalc fault` | Show the most recent VM fault snapshot (module, PC, registers, DAT) |

## Configuration (`/os9/os9.ini`)

Copy [os9.ini.example](os9.ini.example) to `/os9/os9.ini` on your microSD card, or generate/update it live with `pcalc save` or the `F5` menu. The parser accepts Unix LF, Windows CRLF, and native OS-9 bare-CR (`$0D`) line endings, so it can be edited directly inside OS-9.

| Key | Aliases | Values | Default |
|---|---|---|---|
| `dd` | `default_drive` | `h0`, `d0`–`d3`, `r0`, `sd` (with optional leading `/`) | `h0` |
| `boot_disk` | `h0` | SD path to `.vhd`/`.dsk`, or `auto` | `auto` |
| `d0`–`d3` | — | SD path, `none` (leave empty), or `auto` | `auto` |
| `startup` | — | `on` / `off` (execute `/dd/startup` on boot) | `on` |
| `cpu` | `cpu_mode` | `6809`, `6309`, `6309_emu` | `6309` |
| `console_sty` | `font`, `console` | `40` (`16`), `53` (`17`), `64` (`18`), `80` (`19`) | `64` |
| `status_bar` | `bar` | `on` / `off` (`true`/`false`/`1`/`0`) | `on` |
| `view` | — | `subpixel` to use the panel's red, green and blue stripes for what is 640 wide, or `averaged` | `subpixel` |
| `artifacts` | — | `off`, `simple` or `full`: the colours a television makes of a VDG graphics screen in white on black | `simple` |
| `artifact_phase` | — | `blue`, `red`, or `random` (one of the two, at each boot) | `blue` |
| `ramdisk` | `r0` | `preserve`, `format`, or SD path to preload into `/r0` | `preserve` |
| `clock_mhz` | `clock` | `150`, `300`, or `default` | `150` |
| `vm_speed` | `speed` | `max` (`0`), `3.58`, `1.79` (`coco`), `0.89`, or `100`–`20000` (kHz) | `max` |
| `lcd_bkl` | `backlight` | `16`–`240`, or `default` | `default` |
| `kbd_bkl` | `key_backlight` | `0`–`240`, or `default` | `default` |
| `t1_shell` | `serial_shell` | `on` / `off` (auto-spawn a shell on USB-C `/t1`) | `off` |
| `net_listen` | | `on` / `off` (programs may take calls from the network on `/N`, Plus 2 W) | `off` |
| `tz_offset` | `tz`, `timezone` | `±H`, `±HH:MM`, `UTC±HH:MM`, `±NNNm` (fallback offset for UTC DS3231 RTC when not launched by `picocalc-shell`) | `0` (UTC) |

> Paths containing `#`, `;`, quotes, or leading/trailing spaces should be enclosed in quotes (e.g., `d0 = "/os9/my #1 disk.dsk"`). `pcalc save` quotes them automatically.

## Measured Performance

Measured on real ClockworkPi PicoCalc hardware (**Pimoroni Pico Plus 2 W**, RP2350B rev 2, Arm GCC 15.2 `-O3`, `RAM_TIER=2`, `IDX_OUTLINE=ON`) via `pcalc bench` (deterministic 6809/6309 oracle verified against the host build):

| Metric | 150 MHz (`1.10 V`, default) | 300 MHz (`1.20 V`, via `os9.ini`) |
|---|---|---|
| Cold boot to `Shell+` prompt | **976–979 ms** | **901–950 ms** |
| 6809 tight loop (256 B) — SRAM / PSRAM | **4.65 / 4.65 MHz** | **9.35 / 9.35 MHz** (5.2× CoCo 3) |
| 6809 sweep (28 KB > 16 KB XIP) — SRAM / PSRAM | **5.70 / 5.53 MHz** (−3.0%) | **11.46 / 10.94 MHz** (−4.5%) |
| 6309 native tight loop — SRAM / PSRAM | **3.98 / 3.98 MHz** | **8.00 / 8.00 MHz** (4.5× CoCo 3) |
| 6309 native sweep (28 KB) — SRAM / PSRAM | **4.90 / 4.76 MHz** (−2.9%) | **9.84 / 9.42 MHz** (−4.3%) |
| Core 1 34.8 FPS LCD blit VM contention | **≤ 0.8%** | **≤ 1.0%** |
| Carrier PSRAM `/r0` (`75 MHz fudge`, `bad=0`) | **4.24 W / 3.48 R** (`5.19` live) MB/s | **5.20 W / 4.66 R** (`5.89` live) MB/s |
| PWM5 DMA audio (`36,621 Hz`) | 11-bit (`TOP=2047`), `aud_late=0` | 12-bit (`TOP=4095`), `aud_late=0` |
| 30-minute continuous soak (`BASIC09`/`asm`/`/r0`/`/sd`) | — | Zero errors, `temp=22 °C` |

## Building from Source

Every script in `tools/` explains itself with `--help`.

```bash
tools/setup.sh        # once: fetch what the tests need, and say what is missing
tools/test.sh         # build the portable core for this machine and test it
tools/run-host.sh     # boot NitrOS-9's shell in this terminal
tools/build.sh        # build the firmware: build/pico/pico-os9.uf2
tools/board-run.sh    # build, flash over the Debug Probe, and check the boot log
```

### Prerequisites

- **Host tests and CLI:** a C11 compiler, `cmake`, `git`, `curl` and `python3`. `tools/setup.sh` fetches the rest into this tree: `lwasm`, NitrOS-9 3.3.0's disks, and XRoar for the CPU oracles.
- **Firmware:** the Raspberry Pi Pico SDK (2.3.1) and `arm-none-eabi-gcc` (15.2), from the Pico VS Code extension's `~/.pico-sdk/`, or `PICO_SDK_PATH` and `PATH`.
- **Flashing over SWD:** a Raspberry Pi Debug Probe and Raspberry Pi's fork of OpenOCD, which the same extension installs.

### Firmware

| Command | Board | Boot log | Output |
|---|---|---|---|
| `tools/build.sh` | Plus 2 | USB-C serial port | `build/pico/` |
| `tools/build.sh dev-w` | Plus 2 W | USB-C serial port | `build/pico-w/` |
| `tools/build.sh uart1` / `uart1-w` | Plus 2 / Plus 2 W | Debug Probe on GP4/GP5; no DS3231 | `build/pico-uart1/`, `build/pico-w-uart1/` |
| `tools/build.sh release` | both | none | `build/release-plus2/`, `build/release-plus2w/` |

`-D` options are passed to CMake; give each set of them its own directory, as in `tools/build.sh dev -DPICO_OS9_CLK_MHZ=300 build/300`. `tools/flash.sh VARIANT` flashes one already built, and `tools/uart-log.sh 60 out/run.log` captures the serial port by itself.

### Host tests and CLI

The kernel (`src/core/`) builds on macOS and Linux with no Pico SDK header and no `malloc`. Its tests boot real NitrOS-9 3.3.0 on both CPUs, and hold the two CPUs to [XRoar](https://www.6809.org.uk/xroar/)'s instruction by instruction. What windows draw is held to recordings of real NitrOS-9, made with `tools/record-gfx.py`.

```bash
tools/test.sh fm_rbf        # only the tests whose name matches
tools/test.sh --sanitize    # under AddressSanitizer and UBSan
tools/run-host.sh --6809 -- --sd .    # what follows -- goes to pico-os9-host
```

CI runs the same scripts on every pull request, and fails if a test skips. `tools/run-host.sh` boots a copy of the released disk, kept in `out/host/`; to run `pico-os9-host` itself, do not give it a disk in `roms/`, which it would write to:

```text
build/host/pico-os9-host --h0 <disk.dsk> [--d0..--d3 <disk.dsk>] [--r0] [--sd <dir>]
              [--dd <h0|d0..d3|r0|sd>] [--no-startup] [--6809|--6309] [--ro]
              [--shell </dd/cmds/shell>] [--ram-blocks N]
```

## Documentation

| Document | Contents |
|---|---|
| [docs/design.md](docs/design.md) | Full architecture: ARM kernel, 6809/6309 VM, OS-9 Level 2 ABI, storage, windowing/graphics, pin map, memory budget, milestones (§7), and settled ABI/hardware table (§8) |
| [docs/hardware-notes.md](docs/hardware-notes.md) | PicoCalc hardware wiring, protocols, timing, measured costs, and quirks (`HW §N`) |
| [docs/emulator-lessons.md](docs/emulator-lessons.md) | Engineering lessons carried over from the `pico-atom` / `pico-coco` / `pico-coco3` family (`EL §N`) |
| [docs/milestones.md](docs/milestones.md) | Dated hardware and host verification record for milestones M0–M11 |
| [os9.ini.example](os9.ini.example) | Commented sample `/os9/os9.ini` configuration file |

## Licence

GPL-3.0: see [LICENSE](LICENSE), with an additional permission to combine it with the radio's driver, [WIFI-EXCEPTION.md](WIFI-EXCEPTION.md). A firmware file with Wi-Fi may be passed on only for use with Raspberry Pi's chips, as the PicoCalc's is. Pass on LICENSE, WIFI-EXCEPTION.md and THIRD-PARTY.md with it. What is not this project's own, and its terms, is in [THIRD-PARTY.md](THIRD-PARTY.md). NitrOS-9 is not distributed here.
