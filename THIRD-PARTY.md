# Third-party material

Everything in this repository is this project's own work under the GPL-3.0 in
[`LICENSE`](LICENSE), with the additional permission in
[`WIFI-EXCEPTION.md`](WIFI-EXCEPTION.md), except for what is listed below. Much of it is copied from
pico-coco3 and, through it, pico-coco, pico-atom and pico-oric, by the same
author under the same licence; a copied file that carries third-party
material brings its entry here with it. The fonts in `src/core/font_*.c` are
from or drawn after the same author's picocalc-text-starter, and
`src/port/picocalc_shell.h` is the same author's, offered under the MIT
licence as well.

Some of these licences ask for their notices to go with a binary: pass on this file,
`LICENSE` and `WIFI-EXCEPTION.md` with a `.uf2`.

## NitrOS-9

Not in the tree, and not in the firmware. `tools/fetch-os9.sh` fetches the
official 3.3.0 disks for the host tests (`roms/README.md`), and the board
runs from the owner's own images on the SD card. The numbers in
`src/core/os9_defs.h` are the published ABI, checked against NitrOS-9's
`defs/` (`docs/design.md` §8).

`test/host/gfx/*.gfx` are this project's own test writes and the screen
memory NitrOS-9 left after them, recorded by `tools/record-gfx.py`. They hold
no NitrOS-9 file; the fonts and patterns are read from the fetched disk.

## Pico SDK import script — Raspberry Pi

`cmake/pico_sdk_import.cmake` is the Raspberry Pi Pico SDK's own
`external/pico_sdk_import.cmake`, copied as the SDK's instructions direct,
under the SDK's BSD-3-Clause licence. Copied from pico-coco3.

## The PSRAM's timing arithmetic — Raspberry Pi

`psram_timing_set` in `src/port/board.c` computes the PSRAM's QMI divider,
RX delay, longest select and shortest deselect from `clk_sys` by the same
arithmetic as `psram_configure_params` in the Pico SDK's
`src/rp2_common/hardware_psram/psram.c` (SDK 2.3.1), Copyright (c) 2026
Raspberry Pi (Trading) Ltd., under the BSD-3-Clause licence below. The
function writes only those fields, and is this project's.

## Carrier PSRAM PIO programs — Ian Scott, rp2040-psram

`src/port/carrier_psram.pio`, which drives the PicoCalc's SPI PSRAM, is
adapted from `psram_spi.pio` in <https://github.com/polpo/rp2040-psram>: the
same framing, side-set and loops, with the deselect time and the standard
program's sampling changed. The C beside it is this project's. Its licence:

```
Copyright © 2023 Ian Scott

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the “Software”), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## PicoCalc LCD initialisation values — ClockworkPi

`src/port/lcd.c`, copied from pico-coco3, which had it from its older
siblings, sends the panel's gamma, power, VCOM,
frame-rate, inversion, display-function and manufacturer commands with the
parameter bytes used by ClockworkPi's own driver,
`Code/picocalc_helloworld/lcdspi/lcdspi.c` in
<https://github.com/clockworkpi/PicoCalc> at commit
`f91519806d4b2e0a62c4638a9f695cd5162c5479`. Only the register values were
taken — the driver around them is the family's own — and hardware-notes.md
§4.4 directs using them because generic controller defaults may not suit
this glass. The pixel format (`0x55`) and entry mode (`0x06`) differ from that
driver's 18-bit setup and come from hardware-notes.md §4.4 instead.

GitHub detects no licence file in that repository at that revision. The
southbridge reply layout in `src/port/southbridge.c` was likewise checked
against the same repository's keyboard firmware, but no code was taken from it.

## FatFs — ChaN

The firmware links FatFs R0.15 (with patch 1) for the SD card, as its
siblings do. It is
**not in the tree**: CMake copies `ff.c`, `ff.h`, `ffunicode.c` and
`diskio.h` out of the Pico SDK's `lib/tinyusb/lib/fatfs/source/` into the
build directory at configure time. The one FatFs file in the repository is
`src/port/fatfs/ffconf.h`, which started as the SDK's copy and records in its
header which values were changed.

> FatFs — Generic FAT Filesystem Module
> Copyright (C) 2022, ChaN, all right reserved.
> <http://elm-chan.org/fsw/ff/>

FatFs's licence, from the header of `ff.c`, is reproduced in full:

```
Copyright (C) 2022, ChaN, all right reserved.

FatFs module is an open source software. Redistribution and use of FatFs in
source and binary forms, with or without modification, are permitted provided
that the following condition is met:

1. Redistributions of source code must retain the above copyright notice,
   this condition and the following disclaimer.

This software is provided by the copyright holder and contributors "AS IS"
and any warranties related to this software are DISCLAIMED.
The copyright owner or contributors be NOT LIABLE for any damages caused
by use of this software.
```

Its one condition applies to source, and `ffconf.h` carries the notice for
that reason. Binary redistribution has no condition in this version of the
licence; the notice is reproduced here anyway.

## The radio's driver and lwIP

In the Plus 2 W firmware (`dev-w`, `uart1-w`, `release-plus2w`), from the Pico SDK's
submodules, and not in the tree.

**lwIP**, under the BSD-3-Clause licence below. The files in the firmware are:

- Copyright (c) 2001-2004 Swedish Institute of Computer Science
- Copyright (c) 2001-2004 Leon Woestenberg
- Copyright (c) 2001-2004 Axon Digital Design B.V., The Netherlands
- uIP version Copyright (c) 2002-2003, Adam Dunkels (`dns.c`)

**The Pico SDK's glue** between the two, Copyright (c) 2020-2022 Raspberry Pi (Trading)
Ltd., under the same licence.

**cyw43-driver**, with the radio chip's firmware. Its `LICENSE.RP`, below, allows it only
with Raspberry Pi's chips. The PicoCalc's RP2350B is one, but the GPL lets nobody add such
a limit to what they pass on, so [`WIFI-EXCEPTION.md`](WIFI-EXCEPTION.md) gives permission
to pass on pico-os9 combined with it. That covers this project's own work; the one part of
the firmware that is under someone else's GPL is the artifact colours, next.

```
Copyright (C) 2019-2022 George Robotics Pty Ltd

Raspberry Pi Ltd (Licensor) hereby grants to you a non-exclusive license to
use this software solely with the Licensor's microcontroller chip (RP2040) or
any other semiconductor device produced by the Licensor. No other use is
permitted under the terms of this licence.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. The software can only be used and redistributed in conjunction with RP2040
   or any other semiconductor device produced by the Licensor.
2. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
3. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE LICENSOR AND COPYRIGHT OWNER "AS IS" AND ANY
EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE LICENSOR OR COPYRIGHT OWNER BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

This software is also available from the copyright owner under different
terms (see ./LICENSE)
```

## The artifact colours — XRoar

The tables `k_art2` and `k_art5` in `src/core/os9_vdg_gfx.c` (`docs/design.md` §6.1) are the
colours of XRoar's 2-bit and 5-bit cross-colour tables in `src/vo_render.c`, written as
RGB565; `k_art5` was copied from pico-coco. Only the colours were taken; the code that uses
them is this project's, held to XRoar's renderer by `test_artifact_oracle`. XRoar is Ciaran
Anscomb's, under the GPL-3.0-or-later, as this project is.

`WIFI-EXCEPTION.md` cannot speak for XRoar. If these 72 colours are a part of it that
copyright covers, passing on a Plus 2 W firmware with both them and the radio's driver
needs Ciaran Anscomb's permission too. **Not settled:** nobody has asked.

## XRoar, the oracles' reference

Not in the tree, and in no image. `tools/fetch-xroar.sh` clones it at the
pinned release (1.13) into the gitignored `reference/`. CMake compiles its
`src/mc6809/mc6809.c`, `src/mc6809/hd6309.c` and `portalib/delegate.c` from
that checkout into `test_mc6809_oracle` and `test_hd6309_oracle` alone,
through `test/host/xroar_cpu.c`, pico-coco3's driver. The cycle counts in
`src/core/mc6809.c` were checked against it. Its renderer, `src/vo_render.c` with
`ntsc.c`, `filter.c`, `colourspace.c`, `messenger.c`, `ui.c`, `vdg_palette.c` and portalib's
`delegate.c`, `xmalloc.c`, `intfuncs.c` and `slist.c`, is compiled the same way into
`test_artifact_oracle` alone, through `test/host/xroar_render.c`, pico-coco's driver.
XRoar is Ciaran Anscomb's, under the GPL-3.0-or-later.

## The Speech/Sound Cartridge

Its two ROMs are not in the tree and not in the firmware: the owner puts their
own dumps on the SD card (`roms/README.md`). `src/core/tms7000.[ch]`,
`src/core/sp0256.[ch]` and `src/core/ssc.[ch]`, which run them, are copied from
pico-coco3 and are this project's own code. What they were written from:

- the TMS7040 from Texas Instruments' TMS7000 Family Data Manual (SPND001C);
- the SP0256's microcode format and filter from Joe Zbiciak's reverse
  engineering for jzIntv, as MAME 0.289's `sp0256.cpp` carries it, read as a
  description;
- the board from MAME's `coco_ssc.cpp`, read the same way.

`src/core/os9_ssp.c` follows what NitrOS-9's `sspak.asm` and `ssp.asm` do (Bruce
Isted, 1987, public domain); no code is copied from them.

## The BSD-3-Clause licence

The text that the notices above refer to, each holder in place of *the
copyright holder*:

```
Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED
TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
