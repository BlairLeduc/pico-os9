# AGENTS.md

This file provides guidance for agents working in this repository.

## What this repository is

**pico-os9** is a native **NitrOS-9 Level 2–compatible operating system**
for the **ClockworkPi PicoCalc** (Pimoroni Pico Plus 2 / Plus 2 W,
RP2350B), written in C against the Raspberry Pi Pico SDK. The OS-9
kernel, scheduler, memory manager, file managers (`RBF`, `PCF`, `SCF`,
`PipeMan`), window/graphics engine and PicoCalc peripheral drivers run
**natively in ARM**, while each user process executes unmodified
**MC6809 or HD6309 NitrOS-9 Level 2 binaries** inside a lightweight
per-process VM whose `SWI2` system calls trap directly into ARM.

**Status: M0–M10 complete (M10 2026-12-17)** (`docs/design.md` §7,
`docs/milestones.md`; rows 1–37 of `docs/design.md` §8 settled; M11, Wi-Fi, is begun: the radio, `/N` for `telnet`, and on the host `inetd`). Host CTest
(32/32, including the CPU, window-driver and artifact-colour oracles against XRoar, real NitrOS-9 3.3.0
6809 & 6309 `Shell+ v2.2a`, `BASIC09` + `GFX2` + `RunB`, `asm`, `rename`, `edit`, `disasm`, `/r0`, `/sd`, `wcreate`,
`display`, `setime`, `date`, concurrent multi-window + `/t1` shells,
`F$Alarm`/`F$TimAlm`/`F$VIRQ`, `SS.Tone`, keyboard `SS.Mouse`/`SS.MsSig`, the keyboard joystick (`SS.Joy`, M10),
`/ssp` speech, resident `mount`/`pcalc`, `F5` overlay, `/os9/os9.ini`, and VM benchmark
oracle) and PicoCalc M9 hardware verification (150 MHz: boot 977–979 ms,
6809 4.65–5.70 MHz / 6309 3.98–4.90 MHz, `/r0` 4.24/3.48 MB/s; 300 MHz via
`/os9/os9.ini`: boot 901–950 ms, 6809 9.35–11.46 MHz / 6309 8.00–9.84 MHz,
`/r0` 5.18/4.66 MB/s `bad=0`, 12-bit PWM5 audio `aud_late=0`, 30-min soak
with zero errors) verified.

## The documents

| File | Authority on |
|---|---|
| `docs/design.md` | **pico-os9** architecture: ARM kernel, per-process 6809/6309 VM, OS-9 Level 2 ABI, storage (`/h0`, `/d0`–`/d3`, `/r0`, `/sd`), video/windowing, pin map, memory budget, milestones (§7), and unverified facts (§8) |
| `docs/hardware-notes.md` | the **host**: PicoCalc wiring, protocols, timing, measured costs, quirks (cited as `HW §N`) |
| `docs/emulator-lessons.md` | lessons carried over from the `pico-atom` / `pico-coco` / `pico-coco3` family (cited as `EL §N`) |
| `docs/milestones.md` | dated verification record of completed milestones (newest first) |

**Cross-references are load-bearing.** `design.md` writes `HW §N` for
`hardware-notes.md`, `EL §N` for `emulator-lessons.md`, `CoCo3 §N` for
`pico-coco3`, `CoCo §N` for `pico-coco`, and plain `§N` for itself.
Keep section numbers accurate when editing; add new sections at the end
rather than renumbering. `hardware-notes.md` and `emulator-lessons.md`
are portable and travel across projects.

## Architecture rules

Carried over from `pico-coco` and `pico-coco3`:

- **`src/core/` never includes a Pico SDK header and never calls
  `malloc`/`free`.** Every fixed capacity lives in `src/core/config.h`.
  `src/port/` is the only place SDK headers belong.
- **One source tree, two targets:** the RP2350B PicoCalc UF2 and a
  host test/CLI build (`-DPICO_OS9_HOST=ON`) compiled under
  `-std=c11 -Wall -Wextra -Werror` with CTest.
- **No third-party ROMs or NitrOS-9 disk images are committed.** Host
  integration tests fetch official NitrOS-9 3.3.0 Level 2 disks into
  `roms/` by SHA-1 (`tools/fetch-os9.sh`) and exit `77` (skip) if absent;
  a skip is not a pass.
- **Tests use no framework:** `test_util.h` with `CHECK` and
  `TEST_DONE`, one binary per area, exit `77` for skip. Assert behavior
  by executing real 6809/6309 modules (`lwasm` + official NitrOS-9
  binaries).
- **The VM is pure OS-9 Level 2 ABI (`SWI2` trap):** do not add CoCo 3
  GIME/PIA hardware emulation inside `pico-os9`. Software requiring
  direct CoCo 3 hardware access belongs on `pico-coco3`.
- **What a window draws is checked against real NitrOS-9**, not against a
  picture of our own: add a case to `tools/record-gfx.py`, record it, and
  list it in `test_gfx_oracle.c`. A gap closed comes out of its table.
- **A bug fix brings the test that fails without it.** Plant a bug to show
  that a new test bites, one at a time, and wait a second before restoring
  the file, or `make` will not see it (`EL §3.3`).
- **A file copied from a sibling brings its tests and its `THIRD-PARTY.md`
  entry with it.**

## Build and test

```sh
tools/setup.sh                # once: lwasm, NitrOS-9's disks, XRoar; --check only reports
tools/test.sh                 # host build and CTest, in build/host
tools/test.sh fm_rbf          # only matching tests
tools/test.sh --strict        # a skip is a failure, as in CI
tools/test.sh --sanitize      # ASan and UBSan, in build/host-san
tools/run-host.sh             # NitrOS-9's shell in this terminal, on a copy of the disk
tools/record-gfx.py arcs      # record what real NitrOS-9 draws, in XRoar, for test_gfx_oracle

tools/build.sh                # firmware for the Plus 2, boot log on USB-C
tools/build.sh all            # every variant: dev, dev-w, uart1, uart1-w, release-*
tools/board-run.sh dev-w 60   # build, flash, log for 60 s and check the log
tools/flash.sh dev-w          # flash what is built
tools/uart-log.sh 60 out/x.log
```

- Every script has `--help`, and runs under macOS's bash 3.2. CI lints them
  with `shellcheck`.
- **Before a pull request:** `tools/test.sh --strict` and
  `tools/build.sh all`. CI (`.github/workflows/ci.yml`) runs those, under
  gcc and under clang with the sanitizers, on every pull request.
- One branch and one pull request for each change; `main` is never pushed to.
- **Flashing overwrites the board**: `board-run.sh` and `flash.sh` write from
  the start of flash, over a UF2 Loader if there is one. Ask first.
- Never boot a disk in `roms/` read/write: they are the tests' fixtures.

## Hardware invariants

From `docs/hardware-notes.md` §10 and `docs/design.md` §3:

- `spi_set_format()` and the `D/CX` write go **before** CS low (40 ns
  CS-high rule).
- Never touch the LCD from an interrupt handler, and never mask
  interrupts around a blit. Audio has a ~3.5 ms refill deadline.
- **Core 1 never calls `sleep_us`/`sleep_ms`** (their alarm IRQ fires
  on Core 0). Use `busy_wait_us_32` (`HW §9.7`).
- **Core 0 never calls `printf` once the kernel runs.** Log into the
  inter-core ring drained by Core 1.
- No internal flash writes during normal operation: settings live in
  `/os9/os9.ini` on the SD card, written via `.new` + rename.
- `main()` sets the core voltage rail explicitly because it survives a
  reset (`HW §3`).
- **Both PSRAMs are verified before they are trusted:** Plus 2 QSPI
  PSRAM (8 MB, QMI CS1 / GP47) with clean+invalidate round trip
  (`HW §2.4`), and PicoCalc carrier SPI PSRAM (8 MB, `APS6404L` on
  `CS=GP20, SCK=GP21, MOSI=GP2, MISO=GP3`).
- Keep a Mac's display awake (`caffeinate -d`) while using the Debug
  Probe (`HW §2.7`).

## Unverified facts & measurement discipline

- `docs/design.md` §8 tracks every OS-9 ABI and hardware claim written
  from memory. **Never hard-code a low or medium row as a `#define`
  before settling it** from `nitros9project/nitros9` source, an
  executed NitrOS-9 binary, or a real PicoCalc measurement. Record how
  and when it was settled in §8.
- Every performance figure in `design.md` is an estimate until measured
  on hardware; keep the estimate beside the measurement.
- "Built" and "done" are different words: a milestone with a device
  step is complete only after checking on the PicoCalc.
