# Milestone log

What each milestone verified, on which board, on what date, and what was
not checked, newest first. `design.md` §7 holds the order of work; this
file keeps the record (`EL §14.3`).

## M11, step 3: `tcp listen`, `join` and `kill`

2026-12-22, on the host and on the PicoCalc (Plus 2 W, `dev-w`). M11's gate is met.

NitrOS-9 3.3.0's own `inetd` answers calls, with `login` and a shell, or `httpd`, for each
(`design.md` §7 M11, §8 #37). It is off unless `net_listen = on` is in `os9.ini`.

- **`test_os9_net`** runs them from the DriveWire disk on both CPUs with its own
  `inetd.conf`: two callers with a shell each, a third at `login`, and a fourth turned away;
  Ctrl+C from one; callers who go at `login`, at the prompt and in a program, each leaving no
  process behind; one who leaves with Esc; a page, and one that is not there. By hand, the
  commands, the callers' lines, and telnet's own bytes. All 61 planted bugs fail.
- **A fault it found:** a second `tcp listen` on a port already listened on was refused, and
  took the first one's `telnet` with it.
- **On the PicoCalc,** with the owner's own disk: `login` and a shell by `telnet` from two
  computers at once, and Ctrl+C from one ends `tee` and gives the prompt back. Beside
  them a third caller had the login prompt, and later ones were hung up on. Callers who
  left, at `login` and from a shell, gave their channels back.
- **Pages:** a browser shows one from `httpd`. Of 20 requests in a row 19 came whole, in 0.14 s
  at worst; the first was hung up on, probably because the only free channel was still
  closing.
- **A page the browser refused** was that disk's `inetd.conf`: `telnet` on `httpd`'s line puts
  telnet's own bytes before the page. Without it the page loads.
- **After 32 minutes:** `aud_late=0`, no key lost, Core 1's stack at most 996 of 4,096 B and
  Core 0's 3,012.
- **Not checked:** a full waiting list on the PicoCalc, a listen kept through a lost access
  point, 150 MHz, and the battery.
- **Memory:** 968 B of SRAM more than step 2, with 49,256 B free in `dev-w`.

## M11, step 2: `/N` and `tcp connect`

2026-12-22, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

NitrOS-9 3.3.0's own `telnet` opens `/N`, connects, and holds a session (`design.md` §7 M11,
§8 #37).

- **`test_os9_net`** runs it from the DriveWire disk on both CPUs, over a network of the
  test's own: a session with option bytes, 60,000 bytes at once with 200 keys typed into
  them, three bytes at a time, Ctrl+Y and `q`; a host that closes with 700 bytes unread, and
  one that closes at once; refused, unknown, unanswered and no network. All 26 planted bugs
  fail.
- **Two faults it found.** `telnet` waits for a key and for the network with `SS.SSig`, and a
  signal for one that came while the other's was pending was lost, and `telnet` stopped: 50
  of the 200 keys arrived. Such a request now stays armed until the pending signal is
  taken, on every device. And `telnet`'s second carriage return after the command
  reached the host.
- **On the PicoCalc,** at 300 MHz, the owner ran the `telnet` of their own disk (not the 3.3.0 one above) against a server on a
  Mac: typing, 20 KB floods, the host's close with text before it and at once, refused
  (error 121), unknown (122), and leaving with Ctrl+Y and `q`, all as expected.
- **A session of 40 minutes** with a line a second: `aud_late=0`, no key lost, Core 1's stack
  at most 1,084 of 4,096 B.
- **The access point switched off** ended `telnet` with "Connection closed by foreign host.";
  switched on again, the PicoCalc rejoined and `telnet` connected.
- **A Mac that left the network** ended it too, after 2 minutes, which the owner took for a
  hang. It is now 1 minute, and that was not timed again.
- **A ping** with a session open took 15 ms on average and 61 at worst, against 81 and 430
  with the radio's power saving, which is now off while a channel is in use.
- **Not checked:** a BBS or any host outside the home network, more than one session at a
  time on the PicoCalc, 150 MHz, and the battery.
- **Memory:** 10,320 B of SRAM more than step 1, with 50,224 B free in `dev-w`.

## M11, step 1: the radio alone

2026-12-22, on the PicoCalc (Plus 2 W) and the host.

The PicoCalc joins the network in `/os9/wifi.ini`, holds an address, and answers a ping
(`design.md` §7 M11, §8 #38). No OS-9 program can use the network yet.

`pcalc bench` beside TCP traffic with a Mac on the same network (`uart1-w`,
`PICO_OS9_NET_TEST`, read through the Debug Probe), at -65 dBm:

| | 300 MHz: none | in | out | both | 150 MHz: none | in | out | both |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Traffic during the bench, KB/s | 0 | 377 | 371 | 348 + 54 | 0 | 362 | 192 | 342 + 86 |
| LCD, frames/s | 34.6 | 31.9 | 31.9 | 30.2 | 34.2 | 31.9 | 31.9 | 31.1 |
| 6309 sweep in PSRAM, MHz | 9.15 | 8.76 | 8.76 | 8.78 | 4.60 | 4.49 | 4.49 | 4.45 |
| Late audio refills | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

- **Disk:** a sector took 693 us at 300 MHz with no traffic and 905 us with some, and at 150 MHz
  702 and at most 1,154 us; the worst stayed near 5 ms.
- **Joining** took 14 s until lwIP's search for another with the same address was turned
  off, and 3 s since. Made to leave the network, it was back in about 8 s.
- **A wrong `ssid`** in the first `wifi.ini` was reported as "network not found".
- **Tests:** `test_os9_wifi` has the file's rules, and that no program can list, open, make or
  delete it. All 11 planted bugs fail.
- **Not checked:** a wrong password, WPA3, an open network, a long soak, and the battery. The
  bench stops OS-9's programs while it runs, and none was running beside the traffic.

## Artifact colours of our own

2026-12-22, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

The colours were XRoar's, whose GPL `WIFI-EXCEPTION.md` cannot speak for. Now they are
made from the owner's orange (`design.md` §6.1), and nothing of XRoar's is in the firmware.
Thin lines in *full* are dimmer than before, and its pink, green and purple edges are gone.

- **`test_artifact_oracle`** still has XRoar say which pixels are coloured, and which are its
  plain blue or orange; the colours are held to the same rule worked out another way.
  All 7 planted bugs fail.
- **On the PicoCalc** the owner looked at the colours and found them good.
- **Not checked:** `release-plus2w` on the board; `dev-w` is the same code with a boot log.

## Artifact colours, on a VDG graphics screen

2026-12-22, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

A VDG graphics screen 256 wide in white on black has the colours an NTSC television makes of
it, as in pico-coco: `artifacts = off | simple | full` and `artifact_phase = blue | red |
random` in `os9.ini`, and two more rows in the `F5` menu (`design.md` §6.1, §8 #36). Simple
and blue are the defaults, so such a screen is in colour unless they are turned off.

- **Checked against XRoar.** `test_artifact_oracle` links XRoar 1.13's own renderer, with
  pico-coco's driver for it: 16,000 random lines, simple and full, in both phases, are the
  same in every pixel.
- **Tests.** `test_os9_win` has the picture in each way and phase, the 128 wide screen shown
  as 256, none in monochrome or on green, and what is redrawn; `test_os9_ini` the keys, and
  `test_os9_m8` the menu, which is two rows taller. All 20 planted bugs fail.
- **On the PicoCalc.** The owner drew two lines and a circle with `display` on `/w6` in white
  on black, and all was as expected: one line orange and the other blue in *simple* and
  *blue*, swapped by *red* in the `F5` menu, softer edges in *full*, and plain white on black
  when off. With `/ssp` (the entry below) in the same build, the picture and the speech both
  worked as expected. The boot log was not captured, and the settings in `os9.ini` and
  `random` were not tried there.
- **Not measured:** what *full* costs Core 1, which goes over each line again.

## `/ssp`, the Speech/Sound Cartridge

2026-12-22, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

`echo I can talk. >/ssp` speaks with the voice of Tandy's Speech/Sound Cartridge, as
NitrOS-9's `SSPak` driver has it (`design.md` §6.4, §8 #35). It needs the cartridge's two
ROMs in `/os9/` on the SD card, and without them there is no `/ssp`.

- **The cartridge** is `pico-coco3`'s, less its AY-3-8913, which text never sounds. Given the
  same text, the two gave the same 59,999 samples, and spoke the same 56 allophones. Its 7040
  and SP0256 were checked against MAME there, not here.
- **Resetting it spoke.** A reset drops the 7040's ports, and the SP0256 took what was left on
  one as an allophone. `test_os9_ssp` found it.
- **A signal could lose its error.** A program waiting to write to a serial device or `/ssp`,
  and woken by a signal, could return without the signal's number. It was there before.
- **Tests.** `test_os9_ssp` has the driver, the voice, and both NitrOS-9 shells speaking, with
  a firmware of the test's own, as the ROMs cannot be in CI. `test_ssp_rom` has the real
  ones, and is built only where they are in `roms/`. `test_tms7000` and `test_sp0256` came with
  the chips. All 24 planted bugs fail; three were missed at first.
- **On the PicoCalc, 300 MHz.** The owner typed two `echo`s to `/ssp`, and it spoke. The longest
  pump was 836 us for the first and 898 us for the second, each at most 5 ms of speech, so at
  worst about 18% of Core 0 while it speaks. The ring never ran dry (`late=0`), and no audio
  refill was late (`aud_late=0`). The log was read from RAM through the Debug Probe.
- **At 150 MHz it ran dry 12 times** beside `dir -e /dd/cmds`. Its longest pump was 1389 us for
  5 ms of speech, so there was time for it; but a turn of the main loop could be longer than
  the 5 ms it made, and it made none while Core 0 waited for the SD card. Now a pump makes up
  to 20 ms if the ring is not half full, and one runs in those waits. Both were flashed and the
  same lines typed again, one alone and one beside `dir -e`: `late=0` and `aud_late=0`, the
  longest pumps 4499 and 4342 us, and the owner heard no gaps. `test_os9_ssp` has a caller that
  slow, and fails without the first change; the second has no host test.
- **Not checked:** the corrected build at 300 MHz.

## The CoCo 2's graphics, on a VDG screen

2026-12-22, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

`$0F` gives a VDG device (the entry below) a graphics screen, 256 by 192 in 2 colours or
128 by 192 in 4, and `$10` to `$1D` draw on it: points, lines, circles and fills, as BASIC09's
`GFX` has them. `SS.AAGBf` adds two more to draw on out of sight. That is all of CoVDG
(`design.md` §6.1, §8 #34).

- **Checked against NitrOS-9.** Eight cases recorded from the release's CoVDG in XRoar, each
  comparing all 6144 bytes of the screen after every few codes: lines of every slope,
  circles from radius 0 to 255, fills that run out of stack, every mode and colour, and the
  buffers. All eight are the same. The colours are from XRoar's source.
- **A fill could have hung the system.** A bad mode leaves stripes for a colour, and a fill
  in those never ends, by CoVDG's steps. Here it does nothing.
- **Recording** runs up to four XRoars at a time, as CoVDG has room for one graphics screen
  to a boot: the eight take 16 s.
- **Tests.** `test_os9_win` has the picture in each mode, what is redrawn, the memory's life,
  and NitrOS-9's BASIC09 drawing with `GFX`. All 40 planted bugs fail; two were missed at first.
- **On the PicoCalc.** The owner drew with `display` on `/w6`: a filled green circle on black
  at 256 by 192, and a yellow one on red at 128 by 192, which `$11` made cyan on orange in a
  white border. The status bar said which mode it was, `$0E` was back to the text with what
  had been typed there, `F4` centred the picture again and left nothing behind, and `F3`
  came back to it unchanged. `$12` and `ex` closed it. Its boot log was not captured, and
  `GFX` and the added buffers were not tried there.
- **Not there** then: the colours that a television makes of a 256 wide screen, which are
  the entry above.

## A VDG screen in a window's place

2026-12-22, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

NitrOS-9 has two drivers for its screens, CoWin for windows and CoVDG for the CoCo 2's
32 by 16 text, and a device's descriptor says which. There was only the first here. Now
`xmode /w6 par=1 pag=10` and then `shell i=/w6&` is a shell on a VDG screen, which `F3`
comes to as to any window (`design.md` §6.1, §8 #33). EOU's `xmode` has other names for
the options: there it is `xmode /w6 type=1 pag=10`.

- **Checked against NitrOS-9.** Seven cases recorded from the release's own CoVDG in
  XRoar: every character and control code, the cursors, the palette and other escapes,
  and what GetStat and SetStat answer, each compared with all 512 bytes of the screen and
  where the cursor is. All seven are the same. XRoar's memory says nothing of the
  picture: the colours are from its source, and the font is ours.
- **`par=0`** has inverse capitals for lower case. That is fixed when the device is first
  opened: `SS.ComSt` is meant to change it, but in this release it does not.
- **Recording** stops when the last case is written, not after XRoar's time limit: seven
  cases take 7 s, where any run took 100 s.
- **Tests.** `test_os9_win` has which devices are one, the memory's life with a program
  that maps it, the picture, what is redrawn, and NitrOS-9's `xmode` and `shell` on both
  CPUs. Of 22 planted bugs five were missed at first; with tests added all 22 fail.
- **On the PicoCalc.** The owner ran a shell on `/w6` with `type=1 pag=10 pause`: black on
  green with a blue cursor, `32x16` in the status bar, and `dir -e` wrapped, scrolled and
  paused at a full screen. `F4` centred it again and left nothing behind, `$1B $31` made
  the green red and `$1B $30` put it back, and `ex` closed it. `type=0` had inverse
  capitals, and `type=80` was a window again. Its boot log was not captured. The colours
  and the font have not been compared with a real CoCo 3's.
- **Not there** then: the CoCo 2's graphics screens, which are the entry above.

## The row the status bar gives back, under an overlay

2026-12-21, on the host and on the PicoCalc (Plus 2 W, `dev-w`), where the owner found it.

With an overlay open in a text window, turning the status bar off (`F4`) left the
bottom row in the overlay's background colour, across the whole screen. The row is
the window's: it is blank now in the window's colours, and the overlay keeps its own.

An overlay that reaches the bottom row has its part of it in its own colours, and its
window and working area are as many rows as before the bar.

- **What gets the row.** What the bar cut, and a device window that has all the rows. An
  overlay opened under the bar stays as it was opened, as what `OWEnd` puts back has no
  such row, and so does a working area set under it with `CWArea`. A one-row overlay on
  the bottom row still moves up for the bar, and stays there.
- **Shared screens.** Each window blanks its own part of the row. The last used to blank it all.
- **Tests.** `test_os9_win` turns the bar on and off with overlays that stop short of the
  bottom, reach it, lie on one another, have no save switch, or were opened under the
  bar, and with two windows on a screen. Eleven planted bugs each failed it.
- **On the PicoCalc.** The owner turned the bar on and off with `F4`. A 30 by 32 overlay had
  its part of the bottom row back in its colour, took text there and scrolled from it, and
  `OWEnd` left none of its colour. One of 31 rows opened under the bar stayed 31, and left
  none either. One that stops short of the bottom gave the row back blank.

## Overlays as deep as CoWin's window tables go

2026-12-21, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

Overlays nested 4 deep in each window here, and a fifth was error 193. The note
below said GrfDrv took 7. It takes neither: CoWin has 32 window tables (`MaxWind`).
Each window takes one when it is opened and keeps it until it goes, and each overlay
takes one more, from any window (`cowin.asm` `L07B0`). With `/term` and one window
open, NitrOS-9 nests 30.

- **What it changes.** Overlays come from one pool of 32 tables, less one for each
  window in use: defined, open or attached. When none are left `OWSet` is error 193, before
  its coordinates are looked at, as CoWin looks for a table before GrfDrv sees them.
  A window is never refused a table. CoWin's Init ignores the error, and here
  each window has its own.
- **Tests.** `ovnest` and `govnest` nest 12 on text and graphics screens and end
  them again. `ovfull` fills the pool, sends one more and an `OWEnd` with none left
  (195), then fills it again beside a second window with 10 overlays and a third that
  is only open. They join `test_gfx_oracle`, 100 now, which opens and closes windows as
  the recorder does. `test_os9_win` makes 66 overlays, each lost to a `DWSet` or `DWEnd`,
  to check that the tables come back.
- **On the PicoCalc.** The owner filled `/term` with `display` and `Ctrl+A`, the
  only window in use: 31 overlays, then error 193, and 31 `OWEnd`s, then 195. With
  a shell on `/w1` and 5 overlays there, `/term` took 25, and 31 again once that shell
  had ended. Three overlays of their own put back what was under each, through `F5`.
  A program with menus behaved as before. `F4` with an overlay open left the bottom row in the
  overlay's colour, which was there before this (see "The row the status bar gives
  back, under an overlay").
- Six planted bugs each failed a test: 4 a window, windows in use not counted,
  an open window that is not yet defined not counted, other windows' overlays not counted, a
  table `DWSet` does not give back, and coordinates checked before the table.

## Escape codes there are none of are an error

2026-12-18, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

`$1B` followed by a code that does nothing gave no error here, and the rest of the write
was printed. NitrOS-9 gives error 208 (`cowin.asm` `L0A96`), which ends the write.

- **Which.** Every code below `$20` or above `$55`, and the ten between with no
  function: `$26`-`$28`, `$37`, `$38`, `$3B`, `$3E`, `$4C`, `$4D` and `$55`. `$60`-`$63`
  are pico-os9's own colour codes and still work. An unknown code after `$1F`, and the
  control codes with no function, are ignored with no error, as they were.
- **What it changes.** A program or file that sends another terminal's codes (`ESC [`) to a
  window now stops there with error 208, as on a CoCo 3.
- **Tests.** `badesc80` and `badesc6` join `test_gfx_oracle`, 97 now: 22 such codes, one
  split between two writes, what is printed after each, and the codes that are ignored.
- **On the PicoCalc.** The owner tried `display` with two such codes, with none, and with
  a colour code, and each did as expected. `ded` and `vim` ran as before.

## `SS.ScInf`, and text screens a program can map

2026-12-17 on the host, 2026-12-18 on the PicoCalc (Plus 2 W, `dev-w`).

`SS.ScInf` (GetStat `$8F`) tells a program where its screen is, so that it can map it
with `F$MapBlk` and write to it. For a text window it gave block 0, whatever that held.

- **What NitrOS-9 gives.** From `cowin.asm` (`SS.SInf`), and recorded: `A` the number of
  blocks, `B` the first, `X` where the working area starts in them, and `Y` and `U` its
  start and size, across and down. `X` was 0 here for graphics windows too, wrong for any
  whose working area was not at the top left. The start in `Y` and `U` is as `DWSet`,
  `OWSet` or `CWArea` was given it, not a place on the screen; `X` is the one to use.
- **A text screen's memory.** Its cells are not in memory that programs can map, so the
  first `SS.ScInf` on a screen gives it a block with them as a GIME has them: a
  character and an attribute each. The driver keeps that up to date, and takes what a
  program writes there back at each tick while it is mapped, once more after it is let go,
  and before it scrolls, saves what is under an overlay or reads a cell. Windows that
  never ask have no block.
- **What differs.** Each text screen has a block of its own, where NitrOS-9 puts four in
  one, so `X` is from the block's start. The text cursor is not in the memory, as with
  graphics. The GIME has 8 foreground colours and 8 backgrounds, so in a native window
  colours 8 to 15 read as 0 to 7, and stay as they were unless the program changes them. A
  screen past block 255, which `B` cannot hold, is error 237.
- **Tests.** Nine recordings from NitrOS-9 join `test_gfx_oracle`, 95 now: `scinf*` for
  the six screen types and a shared screen, and `tpoke40` and `tpoke80`, which write to the
  screen and then scroll, insert and delete lines and open overlays over it. The recorder
  gained `SS.ScInf` and writes through `F$MapBlk`. `test_os9_win` and `test_console_fb`
  have the rest. 30 planted bugs were each caught; nine that were not at first had tests
  added, and a tenth showed code that did nothing, which was taken out.
- **On the PicoCalc.** A 6809 program, `tmap`, built into a `dev-w` image for the check
  only, maps its text window and writes to it: eight colour bars, underlined and blinking
  text, and a star moved each tick. It then checks that printed text is in the memory, that
  text written there scrolls, and that it is back after an overlay. It passed, as it
  had on the host in all six text window types.
- **With it, what the UF2 says of itself**, for `picocalc-shell`'s `uf2info` and
  `picotool info`: the version, and the board it is for. The build date was the day the
  build directory was made, and is now the day of the build (`program_info.c`). Checked
  on the host, with the shell's own reader (`bininfo.c`).

## Alt is the program's: F3, F4 and F5 are ours

2026-12-17, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

Every Alt chord now reaches the program as a CoCo 3's keyboard driver sends it, and
`pico-os9`'s own keys moved to the function keys a CoCo 3 has not (`design.md` §6.2,
§8 row 31).

- **Alt.** `keydrv_cc3.asm` sets bit 7 on every character under Alt, after making `@`
  to `Z` lower case, the arrows, Enter, Break, digits and Ctrl's letters too. `Alt+M`,
  `Alt+V`, `Alt+1`–`Alt+8`, `Alt+Tab` and `Alt+Up`/`Alt+Down` were ours and are now
  `$ED`, `$F6`, `$B1`–`$B8`, `$89` and `$8C`/`$8A`; `Alt+F5` is `F5`, the menu. `$9B` stays out of
  the buffer, as VTIO keeps it for its debugger. `Alt+I`, which the southbridge sends
  as Insert, is `$E9`. `Ctrl+Alt+Del` still reboots.
- **The keys.** `F3` the next window in use, `Shift+F3` (`F8`) the one before, `F4` the
  status bar, `F5` the menu, opened and closed. The menu gained a View row (sub-pixel or
  averaged) for `Alt+V`; its LCD row already set the backlight that `Alt+Up`/`Alt+Down`
  stepped. The boot banner names the new keys.
- **Tests.** `test_os9_keymap` checks the code of 31 Alt chords, `$9B`, and the four
  hotkeys with and without Alt; `test_os9_m8` the View row and `F5` closing the menu
  from the picker; `test_os9_win` `Shift+F3`'s order. 20 planted bugs were each caught.
- **On the PicoCalc.** In EOU's Thexder, `Alt+S` turns the sound off. `F3` and
  `Shift+F3` went to the next window and the one before, `F4` turned the status bar
  on and off, and `F5` opened and closed the menu. The board booted to the shell in
  1117 ms with nothing wrong in its log.
- **Review.** Gemini 4 Neon found `Ctrl+Alt+I` sent as `$E9`, not `$89`, and a key left
  held in `SS.KySns`: an arrow or Space held as the menu opened, or a modifier let go
  in it, stayed held for the program. The window displayed now gets the keys as they
  are after a hotkey and from the menu, and a window left has none held. That is in
  `main.c`, which no host test covers. It was checked on the PicoCalc, in a second
  build: an arrow let go in the menu, one let go in another window, and a modifier let
  go in the menu were none of them still held. That build's boot log was not captured.

## M10 — the keyboard joystick

2026-12-17, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

The arrows are a CoCo 3 joystick, as in pico-coco3: L Analog, L Digital, Off, R Digital
or R Analog, chosen in the `Alt+M` menu's new Joystick row and kept as `joystick` in
`/os9/os9.ini`. Off is the default. A full-size stick was not wanted: the PicoCalc is
meant to be carried (`design.md` §7 M10).

- **The keys.** While it is on the arrows are the stick, `]` button 1 and `[` button 2,
  and none of them is a character or an `SS.KySns` bit, so no key is both a program's
  and a button. `Ctrl` is no button, and Thexder's `Ctrl+Q` reaches it. In a window
  with the keyboard mouse on, the arrows are the mouse's and the brackets type. The status bar shows
  `JLA`, `JLD`, `JRD` or `JRA`, dim where the mouse has the arrows.
- **The stick.** Digital, an axis is at its edge while its arrow is held. Analog, a
  run goes as pico-coco3's does, on the 60 Hz tick, and stays where it is let go. A
  key down and up between two ticks counts until the tick after the next, so a tap
  is not lost by a program the tick wakes.
- **`SS.Joy`** is `vtio.asm`'s `GSJoy` over `JoyDrv`, settled in `design.md` §8 row
  30. Two things came out of reading them: `X` chooses the buttons and the position
  differently (3 and `$FF` read the left stick's buttons and the right's position),
  and JoyDrv's search reads a stick at rest, or none, as `X=32`, `Y=31`, not 31 and
  32. A window not displayed still reads 0, 0, 0.
- **Real NitrOS-9.** A new case, `joy`, recorded from NitrOS-9 3.3.0 in XRoar, gives
  the empty ports' answer for six selectors and a window not displayed;
  `test_gfx_oracle` compares `SS.Joy`'s `A`, `X` and `Y` with it, and counts a case of
  GetStat answers alone as something to compare. 86 cases match.
- **A program.** `mod_joy`, a 6809 module, reads `SS.Joy` through the VM's `SWI2` trap
  while `test_os9_joy` holds the keys as `pump_keyboard` gives them, in each mode and
  with the keyboard mouse on.

Not copied: `JoyDrv`'s `J$MsBtn`, by which a stick's buttons are the mouse's too; the
keyboard mouse is the mouse here (§8 row 30). EOU's disk is not the tests' to fetch,
so Thexder's `Ctrl+J` is for the PicoCalc.

Gemini 4 Neon reviewed the branch, and five of its findings were put right, each with
a test that fails without it:

- **The status bar could show the wrong mode.** Core 1 read the mode twice, and Core 0
  set it without the lock: it now reads it once, and the lock is taken to set it
  (`lock_check` now watches the mode).
- **A key held when the keyboard mouse came on stayed the stick's**, by `Ctrl+Tab` or
  another window. The stick now has no key where the mouse has the arrows
  (`os9_win_joy_keys`, after each key and hotkey, and on each tick).
- **A tap could be lost by a program that sleeps to the tick**: the tick woke it and
  forgot the tap before it ran. A tap now counts through the tick after.
- **Tests that let bugs through:** `R$X`'s high byte, which does not choose the
  stick; the four modes' letters and their dimming; and the oracle, which set `A` to
  0 before `SS.Joy` could fail to.
- Wording in this record, `design.md` and the code's comments.

Twenty planted bugs each failed a test; two did not at first, a tap between two ticks
of an analog stick and the status bar drawn with the stick off, and each now has one.
Eight more were planted for the review's fixes, and each failed a test.
`tools/test.sh --strict` and `--sanitize` pass, 26 of 26, and `tools/build.sh all`
builds.

On the PicoCalc it booted in 1,107 ms with nothing wrong in the log, and the owner
played Thexder with its joystick (`Ctrl+J`) in R Digital: it worked perfectly. EOU's
Koronis Rift, played in L Analog, worked as expected. So both ports and both kinds of
stick have been played. That build was the one before the
review's fixes, which change only the edge cases above. The mode saved with `Save
/os9/os9.ini` came back after a reboot. In a window with the keyboard mouse on, the
mouse had the arrows; in the next window the stick had them, and back again, the
mouse. Not played: L Digital and R Analog, which are those two with the port
swapped. The owner marked M10 complete on that.

## Thexder

2026-12-15, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

EOU's Thexder (`/CMDS/thexder`, with its loader `/CMDS/thexs`, whose source is on the
EOU disk) is an OS-9 program that draws by writing to its window's screen itself. It
opens two 320×192 windows, finds their screens by the system block map, takes three of
its data blocks out with `F$ClrBlk`, maps a screen there with `F$MapBlk`, and flips
between the two. Four things stopped it, and each now has a test that failed before:

- **It could not find its screen.** pico-os9 marks a screen's blocks as video RAM
  (`$04`). NitrOS-9's `GrfDrv` allocates them with `F$AlHRAM`, which marks them `$01`,
  and Thexder looks for blocks that went from `0` to `$01`, so it would close the
  window and try again for ever. `F$GBlkMp` now shows video RAM as RAM in use
  (`design.md` §8 row 5).
- **What it drew was not shown.** Core 1 redraws only what a write call marked. A
  screen whose blocks a program holds with `F$MapBlk` is drawn whole each time, as an
  `SS.AScrn` screen is.
- **It read past its memory.** `ThexS` pulls 8 bytes with 7 left below `$8000`. On a
  CoCo 3 an empty slot is a block of RAM; here it was a fault. A read from an empty
  slot now gives `$FF`; a fetch from one is still a fault (§8 row 29).
- **It changes its own code.** It patches a branch in itself; NitrOS-9 protects
  nothing. A write to a module's R/O slot now lands, off the fast path; a write to
  `$FF00`-`$FFFF` is still dropped, and one to an empty slot is still a fault.

On the host, with a copy of EOU 1.0.1's disk and a harness that types and takes
pictures of the panel, Thexder shows its title screen, and the game plays: the robot
walks and jumps on the arrows through `SS.KySns`, the enemies move, the energy bar and
score draw, and a game over starts again. Killed, it left no block behind.

On the PicoCalc it plays well. Three things around it were put right on their own
branches: the font hotkeys, which changed its window under it and crashed it, are gone;
`SS.Joy` no longer makes `Ctrl` a fire button, which had thrown away the `Ctrl+Q` that
quits it; and `Alt+S`, its sound off, is no longer the status bar's. With those, `Ctrl+Q`
quits it, by the way out where it maps its own blocks back, and both its windows go and
its blocks come back (238 free to 252 on the host); `Ctrl+P` pauses, `Alt+P` goes on,
and `Alt+S` turns its sound off. Its second window, which it draws into but never
shows, looks like scraps of its pictures when chosen with `Alt+1`–`Alt+8`.

GPT-6.2 Sol reviewed the branch, and four of its findings were put right, each with a test
that fails without it:

- **A faulting instruction went on to the end.** An operand fetched from an empty slot
  came as `$FF`, and the store it ended in landed, in a module other processes share once
  writes to modules were let through. A fault now drops the rest of the instruction's
  writes and its `SWI2` (`test_vm_6809`).
- **A 6309 TFM's reads were taken for fetches.** With its PC back at the TFM, a TFM just
  after an empty slot that copied from it faulted. A fetch is now a read of the very byte
  before the PC.
- **What was drawn last on a mapped screen could stay off the panel**, if it was mapped,
  drawn and let go between two frames. `os9_mem` now counts each hold on video RAM taken or
  let go, and Core 1 draws the screen whole once when that count changes.
- **Core 1 read the reference counts while Core 0 changed them with plain stores.** They
  are now atomic stores.

`F$GBlkMp` is now also tested from a program, into a buffer across a slot boundary, where
before only the helper it calls was; with 64 blocks the map is one piece, so the pieces
it is copied in are not. §8 row 29 was in the pin table, and is now after row 28.

These came after #22 was merged, and reached `main` on their own. With them, on the
PicoCalc (Plus 2 W, `dev-w`, the same day), Thexder still plays well.

Five planted bugs each failed a test. `tools/test.sh --strict` and `--sanitize` pass,
25 of 25, and `tools/build.sh all` builds.

## `F$MapBlk` and `F$ClrBlk`

2026-12-15, on the host. On the PicoCalc through EOU's Thexder, which maps its screen
with both and its own blocks back when it ends (see "Thexder" above); confirmed by the
owner on 2026-12-17.

The two calls a program uses to map blocks of memory it names, such as a screen's, were
missing and gave `E$UnkSvc`. They are there now, as NitrOS-9 3.3.0's kernel has them
(`design.md` §8 row 28): `F$MapBlk` maps into the highest free slots, `F$ClrBlk` empties
slots, and both give the same errors.

Unlike NitrOS-9, a block that is mapped is held until its slot is emptied, as
`SS.MpGPB`'s are, so a block mapped while free is not given to anyone else meanwhile. A
slot is emptied by `F$ClrBlk`, `SS.FScrn`, `SS.ScInf`, `F$UnLink` or `F$Exit`, and each
lets go of what it held.

A review (Grok 4.7) found two faults in the first version, each now with a test that
failed before it was put right:

- **A slot in the data area released whatever was in it**, even after `F$ClrBlk` had
  emptied it and a screen had been mapped there, so emptying the screen's slots freed
  it while it was in use. Each slot now says whether the process holds its block
  (`held_slots`, which now covers data blocks too), and only those are released.
- **`SS.FScrn` unmapped only the first mapping of a screen,** and then freed it. A
  screen also mapped by `F$MapBlk` stayed mapped, freed. Every mapping is taken out now.

It also found that a block past the pool was `E$IBA` even with no room, where NitrOS-9
gives `E$MemFul`; that is the order now.

Reading EOU's Thexder (`/CMDS/thexs`, whose source is on the EOU disk) showed that the
first version also released a data block that `F$ClrBlk` took out, where NitrOS-9 frees
nothing. Thexder empties three of its data slots, maps its window's screen there, and
maps its own blocks back by number when it ends. Such a block is now kept until `F$Exit`
or `F$Chain`.

`test_os9_kernel` runs a 6809 program through both calls: their errors, its own data
block mapped twice, a free block held and let go, a data block emptied and mapped back
with what was in it, and blocks still mapped when it exits; and a screen's blocks mapped
into a hole in the data area, then emptied. `test_os9_win` checks that `SS.FScrn` takes
out a screen mapped twice. Thirteen planted bugs each failed a test. Not tested: letting go of a held block when
`F$UnLink` empties its slot, which needs a module mapped by `F$MapBlk` first.

`tools/test.sh --strict` and `--sanitize` pass, 25 of 25, and `tools/build.sh all`
builds.

## Alt+S is the program's

2026-12-15, on the host and on the PicoCalc (Plus 2 W, `dev-w`, with Thexder's branch).

`Alt+S` toggled the status bar, so a program never saw it. On a CoCo 3 it is `'s'|$80` with
Alt in `SS.KySns`, and Thexder turns its sound off with it (`Ctrl+S` turns it on, and it
starts on). It is now the program's; `Alt+F5` still toggles the bar.

- `test_os9_keymap`: `Alt+S` gives `$F3`, with Alt in `SS.KySns`.
- On the PicoCalc, `Alt+S` turns Thexder's sound off.

## No joystick made from the keys

2026-12-15, on the host and on the PicoCalc (Plus 2 W, `dev-w`, with Thexder's branch).

Ctrl+Q did not quit Thexder. `SS.Joy`, with no joystick to read, made one from the keys:
the arrows were the stick, `Ctrl` and `Shift` its buttons, and with the keyboard mouse on,
the pointer. Each frame Thexder reads its keys (`thexder+$2B52`: `Ctrl+Q` is `$0221`), then
the stick, and with fire button 1 down it clears them (`thexder+$2ADC`). Holding `Ctrl`
was that button. With `Ctrl` not a button, Thexder on the host (the `feat/thexder`
branch) ended on `Ctrl+Q` during play, and the free blocks went from 238 to 252.

That joystick is taken out, and the override no code but a test used with it. `SS.Joy`
gives every window `A=0`, `X=0`, `Y=0`, as `vtio.asm` does a window not displayed. A
joystick done properly is `design.md` §7 M10.

- `test_os9_win`: `SS.Joy` with `Ctrl`, `Shift` and the arrows held, and with the keyboard
  mouse's pointer and buttons, gives nothing. It fails with `Ctrl` planted back as button 1.
- On the PicoCalc, in Thexder: `Ctrl+Q` quits, `Ctrl+P` pauses and `Alt+P` goes on.

## No hotkey for a window's font

2026-12-15, on the host. Not yet on the PicoCalc.

`Alt+F1`–`Alt+F4`, the System Menu's `Font Mode` and `pcalc mode` changed the font of the
window displayed, under the program using it. On the PicoCalc, Thexder crashed when its
window was changed so. A window's type is its program's, and is changed as NitrOS-9
changes it: `DWEnd` and `DWSet` (`display`, `wcreate -s=16`…`19`), or `deiniz` and
`iniz`. All three are gone, and `os9_win_set_native_text_mode` with them. `Alt+F1`–`Alt+F4`
do nothing; the menu is a row shorter. The console's font at boot is still `font` in
`/os9/os9.ini`, and the menu's `Save` still writes `/term`'s.

- `test_os9_keymap`: `Alt+F1`–`Alt+F4` give nothing.
- `test_os9_m8`: `pcalc mode 80` is an unknown subcommand, and the menu has no `Font` row.
- `test_os9_win`: real `wcreate /w1 -s=19`, `deiniz w1`, `wcreate /w1 -s=16` give an 80-
  and then a 40-column `/w1`, which takes text.

Each was seen to fail with the old behaviour planted back.

## What the window driver draws, and NitrOS-9 does

2026-12-14, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

The rest of the review of the window driver, which `Get/Put buffers, and what the two cores
share` began. Each was seen to fail before it was put right, except the last two, which
were found by reading:

- **`Ü` was drawn as `U`** in the 64- and 53-column fonts, and `Ö` was hard to tell from
  `O`. They are drawn wider than `ü` and `ö`, with a row between the dots and the letter.
  The test now also holds each of the 32 apart from every character from `$20` to `$7F`.
- **Some changes were not drawn:** the pointer, when its picture was killed or loaded
  again; the border, when set from another window on the same screen; and the border
  above and below 24 rows of text, when the palette changed.
- **A `DefGPB` buffer as a pattern drew solid colour.** GrfDrv takes the bytes of any
  buffer. The case `gpdef` records it, filling the buffer through `SS.MpGPB`, which
  `gfx_replay` can now do. It also records `DefGPB` of a buffer that is there already
  (`E$BadBuf`, where pico-os9 gave none) and a `GPLoad` too big for one (`E$BufSiz`, where
  pico-os9 made it bigger).
- **A 25-row window on a 24-row graphics screen** was cut to 24. NitrOS-9 refuses it with
  `E$ICoord`, recorded as `tall25`.
- **A text window drawn from its copy, by sub-pixel,** took the colours of now, not of the
  copy.
- **A one-row window on the last row** was left under the status bar when it came on, and
  could not be used. It goes up one row, as overlays already did.
- **The oracle did not compare `A` and `B` from `SS.FBRgs`,** the colours it gives. It does
  now.
- **The copy of a text window took its cursor after its rows,** so a scroll in between
  could put the cursor a row out for one redraw. It is taken first.
- **The card's share of a redraw** was counted afresh for each run of rows. Rows of text
  apart from each other gave it no turn, and bands of graphics apart from each other up to
  15 ms each. It is counted over the whole redraw. A disk image whose map the card could
  not read is no longer mounted, as every read of it would have failed.

Left as it is: a `GPLoad` into a bigger buffer keeps the bigger size, as in GrfDrv, and so
a 128-character font loaded over a 224-character one is still taken for one of 224. An
overlay may run off the edge of a graphics screen, as in CoWin.

`tools/test.sh --strict` and `--sanitize` pass, 25 of 25, and 85 recorded cases match.
Fourteen planted bugs each failed a test.

On the PicoCalc at `45e0f20` it booted in 1,105 ms with a clean log. In both fonts, `Ö`
(`$DA`) and `Ü` (`$AA`) were plain to tell from `O` and `U`. gshell's pointer, menus and
overlays worked, and programs' windows went away when they ended. Disk images and `/sd`
mounted and read.

## Windows that nothing uses any more

2026-12-14, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

Programs that gshell ran in windows of their own left those windows on the screen when
they ended, and the one displayed then took the keyboard, with nothing to read it. The
owner took them for programs that had stopped.

In NitrOS-9 a window goes when nothing uses it: CoWin's `Term` does a `DWEnd` when the
last path to it closes and nothing has attached it (`wcreate` and `iniz` do, with
`I$Attach`, and `deiniz` lets go, with `I$Detach`). pico-os9 now does the same.
`I$Attach` and `I$Detach` are counted for windows, where before they did nothing. `/term`
always stays.

NitrOS-9 turns the screen black when the window displayed goes, until another is chosen.
Here, as the owner chose, the next window is displayed, as `Alt+Tab` would show it.

`test_os9_win` runs NitrOS-9's `shell`, `wcreate` and `deiniz` to check this, and six
planted bugs each failed it.

On the PicoCalc at `57ba046` it booted in 1,172 ms with a clean log. The owner ran
programs from gshell, and each one's windows went away when it ended. A game that seemed
stuck in one of them was not: the window had the keyboard mouse on, taken from gshell's
window when it was made, as in NitrOS-9 (`design.md` §8 row 24), so the arrows moved the
pointer.

## Get/Put buffers, and what the two cores share

2026-12-14, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

A review of the window driver found these. Each was seen to fail, or found by reading,
before it was put right:

- **What is under an overlay was in a buffer that programs could replace** (group `$FE`).
  `OWEnd` then read past the end of the smaller one. It is in group `$FF`, NitrOS-9's own
  for this, which the commands refuse, as NitrOS-9 does.
- **`KillBuf` of group 0 killed every buffer,** every program's. It kills none, and is now
  an error, as is a buffer that does not exist. `PSet` of group 0 is no pattern, whatever
  the buffer.
- **A buffer killed in the middle of its `GPLoad`** left the rest of the load going into
  the next buffer in its place.
- **A buffer killed while mapped (`SS.MpGPB`)** gave its memory to the next that asked, while
  the process could still write to it. It is kept until the process unmaps it or ends.
- **What was drawn as the display took the list of what to draw** could be missed, and stay
  undrawn until something else was drawn there. It is now taken in one step.
- **Core 1 could look up a buffer, or the window displayed, as Core 0 changed it.** Those
  changes are now made with the lock held. Copying pixels is not, as it can take tens of
  milliseconds.
- **A pointer's picture 65,535 wide made a redraw take 22 ms longer** on the Mac. Only what
  is on the screen is looked at.

The case `gpbufs` has the errors of 40 such commands, recorded from NitrOS-9. The tests'
lock now checks that what Core 1 looks up changes only while it is held, in 83 recorded
cases and seven of `test_os9_win`'s tests, and one test has a thread for each core.

On the PicoCalc (`dev-w` at `bd9518c`, booted in 1,106 ms, the log clean) the owner found
gshell, its menus, overlays and the pointer as they should be. Programs run in windows of
their own left those windows up when they ended; that was so before, and is not this.

## The sub-pixel view

2026-12-14, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

- `Alt+V` changes how what is 640 wide is brought to the panel's 320 pixels: by the
  panel's red, green and blue stripes, with pico-coco3's filter (`design.md` §6.1), or
  averaged, as before. By sub-pixel is the default, as the owner chose. `view` in `os9.ini` keeps the choice, and
  `pcalc save` writes it.
- It covers graphics types 5 and 7, the 640-wide screens a program maps, and 80-column
  text. The text is in the 8x10 font by sub-pixel, twice the detail of the 4x10 one. In
  a picture made from the stripes its uprights were faint at one pixel of 640, so they
  are drawn two wide.
- The graphics pointer, the cursor, underline and blink are in the line before it is
  filtered. What is 320 wide is drawn as before.

Sixteen planted bugs each failed a test. The heartbeat in the boot log now gives the
longest redraw of the panel since the last one (`lcd=`), to measure what this costs.

On the PicoCalc the owner found Rogue completely playable, and scrolling 80-column text
good once the faults in the entry below were put right. The PicoCalc starts in this view, and it
looks good (`dev-w` at `27818ab`, booted in 1,105 ms). The longest redraw in 10 s while
`dir -x -e` ran in 80 columns was 24 ms averaged and 39 to 51 ms by sub-pixel, the card's
share included. One run of it keeps Core 0 busy for about 3.4 s. No audio refill was late.

## Even scrolling, and a large disk image read quickly

2026-12-14, on the PicoCalc (Plus 2 W, `dev-w` with the benchmark at boot), with a 134 MB
`/h0` that is in 79 pieces on its card.

The owner found that `dir -x -e` scrolls unevenly. Three things made it so:

- **A read of an earlier part of the image took 28 ms.** FatFs followed the file's cluster
  chain from its start each time. It now has a map of each image's pieces (its fast seek),
  with room for 255. The boot log gives the number of pieces, and says if there are more.
- **A read waited for the redraw to end,** as Core 1 does both and looked for a request only
  in between. It now looks every 16 lines, for up to 15 ms of a redraw.
- **Text moved while it was drawn.** A text window is now drawn from a copy, so that the top
  and the bottom of a picture are of the same moment. Graphics windows are drawn as before.

Also, redraws are timed from start to start, so there is no 16 ms pause after a long one.

| One 256-byte sector, 64 reads alternately near the start and the end of `/h0` | Panel idle | Panel redrawn all the time |
|---|---|---|
| before: mean, worst | 28.0 ms, 51.2 ms | 54.4 ms, 79.8 ms |
| after: mean, worst | 0.64 ms, 5.2 ms | 1.3 ms, 5.0 ms |

`pcalc bench` gives this line. With those reads going on, a redraw takes 38.6 ms, and 29 ms
without them. The VM's speeds are as they were and no audio refill was late. Mapping adds
about 20 ms to the boot.

A first try looked for a request after every line and changed nothing else. The owner found
it much worse: a redraw took up to 369 ms, and text moved on in the middle of it. The
benchmark had only read sectors near the start of the image, and did not time the redraw.

Eight planted bugs each failed a test. The host tests cover the copy; what is between the two
cores and on the card is the benchmark's. The owner then ran `dir -x -e` again, on a build
that also had the sub-pixel view: much better.

## Characters `$80` to `$FF`

2026-12-14, on the host and on the PicoCalc (Plus 2 W, `dev-w` at `4e03ea1`).

- Every byte from `$20` to `$FF` now shows what NitrOS-9 shows (`design.md` §8 #27): the
  international characters for `$C1`-`$DA`, `$E1`-`$FA`, `$AA`-`$AF` and `$BA`-`$BF`, and a
  full stop for most others. Text windows used to show nothing for them, and graphics
  windows had `$80`-`$BF` the wrong way round.
- The four built-in fonts have the GIME's 32 international characters, drawn after their
  own letters, where they had control pictures and line pieces that nothing used.
- What a font has no character for is a dot on the seventh line, not the fourth.
- Two faults of ours with `PropSw`: a character is followed by a blank column even if it
  is 8 wide, and one with a blank column in the middle ends there. `BoldSw` is applied
  before a character is moved left, not after.
- Four new recordings; all 82 cases match.

Fifteen planted bugs each failed a test. On the PicoCalc it booted in 1,085 ms with
nothing wrong in the log, and the owner found that the characters look great for a
320-pixel display.

**Differs on purpose:** a grave accent stays one in text windows. NitrOS-9 shows an
apostrophe, as the GIME has no grave accent. A wide proportional character at the right
edge is cut off there, where GrfDrv runs it on to the next line of pixels. And a font
whose size is not a multiple of 32 ends where it ends: GrfDrv goes on into the rest of
the buffer, which holds whatever was there.

## The text cursor, as NitrOS-9 shows it

2026-12-14, on the host and on the PicoCalc (Plus 2 W, `dev-w` at `91f68a4`).

- Graphics windows now show a text cursor: the font's cell at the cursor's position with
  every pixel turned over (`design.md` §8 #26). Only the window displayed has one.
  `$05 $20` and `$05 $21` turn it off and on, `DWSet` turns it on, and an overlay starts
  with its window's setting and leaves that as it was.
- Text windows show a whole cell with its colours changed over, no longer two lines at
  its foot.
- Like the graphics pointer, a graphics window's is put on as the panel is drawn and is never in the
  window's pixels, so nothing drawn or got includes it. Moving it draws again only the
  bands it leaves and goes to.
- The recordings found a fault of ours: `$08` in the first column stayed there. It goes
  to the end of the line above, as on NitrOS-9, in text windows too.
- Eleven new recordings; all 78 cases match. The recorder waits for NitrOS-9 to put its
  cursors back before it reads the screen.

Eighteen planted bugs each failed a test.

On the PicoCalc it booted in 1,085 ms with nothing wrong in the log, and the owner
reported that the cursor works as expected in a text window and in a graphics window.
Deleting back through a wrapped line, `gshell` and Koronis Rift were on the list to look
at and were not reported on.

**Differs on purpose:** a cursor that reaches past the right edge of the screen, as
proportional text can make one, is cut off there; GrfDrv's goes on at the left edge, a
line down.

## Blinking text

2026-12-14, on the host and on the PicoCalc (Plus 2 W, `dev-w`).

- `$1F $24` and `$1F $25` now do something in text windows. Blink is kept for each
  character, as underline is: scrolling and inserting and deleting lines move it, what
  is erased loses it, and an overlay starts with it and gives back what it covered.
- The display hides such characters, underline and all, for 146.5 ms in every 293. That
  is NitrOS-9's rate (`design.md` §8 #25). All windows blink together, the cursor stays
  in sight on a hidden character, and only the rows that hold blinking text are drawn
  again.
- Two new recordings, `tblink40` and `tblink80`, cover the above. All 67 cases now
  match and the table in `test_gfx_oracle.c` has no known gap left. What the recordings
  do not try is not in it.

Twelve planted bugs each failed a test. Graphics windows ignore blink, as GrfDrv does.

On the PicoCalc it booted in 1,088 ms with nothing wrong in the log. The owner was given
a list to look at (the rate, the cursor, scrolling, and going to another window and back)
and reported that it works as expected; the items were not reported one by one.

## The mouse, against real CoWin

2026-12-13, on the host. Tests and documents only: pico-os9 already did as NitrOS-9 does.

- `tools/record-gfx.py` now boots the release's CoWin, which `gshell` uses. The
  released disk boots CoGrf, a smaller one that does not follow the mouse. Recorded
  again with CoWin, the 61 cases there were came out the same.
- It can also set VTIO's mouse packet and call `I$SetStt`. Four new cases show the
  pointer following the mouse, the arrow outside the working area, and clicks. 64
  cases now match, and 1 gap is left: text windows do not keep the blink attribute.
- A click on another window of a shared screen does not select it. CoWin has code
  for that (`L1B8D`), and "The graphics pointer" below used to say that it worked. It
  cannot: for each window it finds, it tests the one it is leaving again. Given the
  missing `tfr x,y`, a scratch copy of CoWin does act on the same clicks. The owner
  chose to stay as NitrOS-9 is.

Eight planted bugs, one of which made a click select, each failed a test.

**Differs on purpose:** when the mouse comes back into the working area, CoWin goes
on showing the arrow until it moves again. Here the window's own pointer is back at
once.

## Key events in batches

2026-12-13, on the host and on the PicoCalc (Plus 2 W, `dev-w`, with the PKB2
keyboard firmware).

- With the PKB2 keyboard firmware, a poll reads its count of events and then only
  those, in one transaction, where it was one for each event and one more to find the
  end. By the bus time one event should take 5.4 ms and not 9, and eight 18 ms and
  not 40; a poll with nothing to read is the same 4.5 ms (`HW §6.3`).
- The stock firmware is read as before. Which one it is, is asked once at boot, and
  the log says `keys=batch` or `keys=single`. The check also stops one harmless read
  short and sees that the next is right; if it is not, events are read singly.
- The heartbeat has `kbd=EVENTS/LONGESTus`: the events read, and the longest poll
  after the first.

PKB2's own code (`4ea7df5`) gave every count from 0 to 31 events in order on the host,
both ways.

On the PicoCalc it booted in 1,086 ms and said `keys=batch`. The longest empty poll
was 4,997 µs. The owner was given a list to try (fast typing, several keys at once, a
held key, Shift with the arrows, and Koronis Rift or `gshell`) and reported that all
was well; the items were not reported one by one. In that time, 331 s from boot,
1,028 events were read and the longest poll was 53.7 ms, with `sb_err=0 kbd_ovf=0
aud_late=0 log_drop=0`. Not tried on the board with the stock keyboard firmware, and
the old way was not timed under the same typing.

## OS-9's keyboard mouse

2026-12-13, on the host and on the PicoCalc (Plus 2 W, `dev-w`, with the PKB2
keyboard firmware). Replaces the mouse mode of our own with the one in NitrOS-9's VTIO (`design.md` §8 #24).

- `Ctrl+Tab` turns it on and off, where a CoCo 3 has `Ctrl+Clear`. Each window
  has its own setting, and a new window starts with that of the one displayed.
- While it is on, the arrows move the pointer by 8, or with Shift by 1, or with
  Ctrl to the edge, and `F1` and `F2` are the buttons.
- Gone: `Alt` with the arrows, Enter and Backspace; `pcalc mouse`; the `Alt+M`
  menu's row; and our arrow. A text window has no pointer, as on a CoCo 3.
- `SS.Joy` is the pointer while it is on, and the arrows, `Ctrl` and `Shift` while
  it is off. Koronis Rift should need no mouse at all: `Ctrl` is the fire button.
- `Shift+Left` and `Shift+Right` work, as text and for the mouse, with the PKB2
  keyboard firmware (`BlairLeduc/picocalc-pkb2`); with the stock one they are
  still `Shift+Tab` and `Shift+Del`. Its own code
  (`4ea7df5`) was also run on the host into our keymap.
- `SS.KySns` and `SS.Joy` now see Up and Down while Shift is held, and an arrow
  let go under Shift no longer stays down.

`gshell` on EOU 1.0.1 was worked with these keys on the host: the pointer went to
the corner and by both steps, and `F1` opened a menu. 29 planted bugs each failed
a test.

On the PicoCalc it booted in 1,069 ms. The owner was given a list to try (Shift and
the arrows at the shell, the mouse in `gshell`, each window's own setting, Koronis
Rift, and the keyboard firmware's own keys) and reported that it works; the items
were not reported one by one. After 27 minutes the counters showed no keyboard
error, lost key, late audio refill or lost log line. Not tried on the board with the
stock keyboard firmware.

## The graphics pointer

2026-12-13, on the host; not yet checked on the PicoCalc. Closes another of the
gaps in "The window driver compared with real NitrOS-9" below.
60 cases now match NitrOS-9 3.3.0 byte for byte, and 1 gap is left: text
windows do not keep the blink attribute.

- `GCSet` gives a window a pointer, from any Get/Put buffer, and `PutGC` moves
  it. They used to be accepted and do nothing. It shows on all the CoCo 3
  graphics types, and on our own.
- It belongs to the window displayed and goes anywhere on that window's screen.
  Selecting another window changes the picture, not the place. An overlay
  starts with the pointer of the window under it.
- With auto-follow (`SS.Mouse`) it goes where the mouse does, and is an arrow
  outside the working area. `gshell` uses this, so its pointer is now
  NitrOS-9's, in the colours NitrOS-9 gives it.
- Moving the pointer draws again only the lines it leaves and goes to, where
  mouse mode's arrow took the whole panel.

`gshell` on EOU 1.0.1 was driven over its desktop, menu bar and a pull-down.
25 planted bugs each failed a test.

**Differs on purpose:** the pointer is put on as a line goes to the panel, not
in the window's memory. On a 640-pixel screen, where two pixels share one of the
panel's, it is drawn at full strength and so looks a little heavier.

A click outside the window does nothing, as on a CoCo 3 (see "The mouse, against real
CoWin" above).

## Windows that share a screen

2026-12-12 on the host, and 2026-12-13 on the PicoCalc (Plus 2 W, `dev-w`).
Closes another of the gaps in "The window driver compared with real NitrOS-9"
below.
55 cases now match NitrOS-9 3.3.0 byte for byte, and 1 gap is left: text
windows do not keep the blink attribute.

- `DWSet` types 0 and `$FF` put a window on a screen that is already there:
  the selected window's, or the one displayed. They used to open another
  screen of the same type, so a split screen showed one window.
- A window that would overlap another is error 195, and one off the screen is
  error 189. Programs that relied on either being allowed will see the error,
  as on a CoCo 3.
- The windows of a screen share its palette and border. Either may be selected,
  and what any of them draws shows at once.
- Ending a window blanks its area. If it was the one selected, another on the
  screen is selected, so that the rest stays in view (a CoCo 3 keeps showing
  it with no window selected).
- `Alt+F1`-`F4` leave the font of a shared native screen alone.

On EOU 1.0.1 a text screen was split in three by `wcreate`, with a shell in
two of the parts. `gshell`'s desktop and menu are the same as before, pixel
for pixel. 26 planted bugs each failed a test.

On the PicoCalc it booted in 1,065 ms, and in 1,044 ms after a reboot from the
keyboard. The owner worked through a split text screen with shells in its
parts, then `gshell`, Koronis Rift and Rogue, and reported that all of it
passes. The first hour's log, much of it idle, has no fault and no lost key,
log line or audio refill. The oracle's cases themselves were checked on the host only.

**Not a fault of ours:** Koronis Rift looked stuck at "stay here". It was
paused: the space bar pauses it without saying so, and its menus take the fire
button (`Alt+Enter`).

## Lines, patterns, fills and coordinates off the window

2026-12-12, on the host, and on the PicoCalc (Plus 2 W, `dev-w`), where it
booted in 1,062 ms and the owner found that `gshell` and Koronis Rift draw
correctly. The oracle's cases themselves, error 186 and error 189 were checked
on the host only. Closes three of the gaps in "The window driver compared with
real NitrOS-9" below.
47 cases now match NitrOS-9 3.3.0 byte for byte, and 2 gaps are left: windows
cannot share a screen, and text windows do not keep the blink attribute.

- Sloping lines take `GrfDrv`'s path: one axis a step, with no diagonal gaps.
- `PSet` patterns are read right on every screen type, start at the working
  area's corner, and are used by points, lines, boxes, circles, arcs, fills and
  `PutBlk` as well as bars.
- Coordinates off the window are error 189 and draw nothing. `GetBlk` and
  `PutBlk` check theirs too, and scale a block's size as `GrfDrv` does.
- Found on the way: `FFill` ignored `LSet`, and left part of an intricate area
  unfilled without saying so; it is now error 186, at the same size as on
  NitrOS-9. A box drawn under XOR kept its corners. Drawing in a text window
  returned no error.

NitrOS-9 3.3.0 never finishes some patterned fills that go round a hole (its
own 4-colour pattern 7, for one). Here they stop. `gshell` draws the same four
screens as before, pixel for pixel. 17 planted bugs each failed a test, three
of them only after a case was added with a pattern that does not repeat.

## The original Rogue stuck at "(Press spacebar)"

2026-12-12, on the host and on the PicoCalc, where the game now works.

Found on the board, through the debug probe: 30 spaces were waiting in the
console's queue, and between two reads of the running board's memory Rogue's
cycle count rose while its instruction count did not. It was in `SYNC`, which
it runs after each poll of the keyboard. The VM asserts no interrupt, so the
first one never ended. `SYNC` and `CWAI` now last until the next tick or
signal, and use no CPU (`design.md` §8 #20); `test_os9_kernel` fails without it.

On the host the game now goes on to the dungeon. EOU's Rogue calls `F$Sleep`
instead, and never had the fault.

**Not a fault of ours:** Rogue keeps 23 lines of map and does not check for a
window of more than 25 rows, so the native 32-row consoles garble it after the
inventory. Its disk has scripts that set a 24-row window first: `make40`,
`make80`, and `makegw` for the graphics font. All three work on the host.

## Koronis Rift stopped with error 228 on leaving the ship

2026-12-12, on the host and on the PicoCalc, where the game now goes on to the
rift.

Koronis Rift sets a bit of the PIA at `$FF20` before it draws each rift. Its
own write-protected module is mapped there, so the VM stopped it with
`E$PrcAbt`. On a CoCo 3 the write goes to the hardware. The VM now drops a
refused write to `$FF00`–`$FFFF` and lets the program go on (`design.md` §8
#19); `test_vm_6809` fails without it.

On the host, with EOU 1.0.1's disk, the game was played from the ship to
rifts 1 and 2 and back with no fault. Rescue on Fractalus, which starts only
from its own folder, flies and reaches its score screen.

## The window driver compared with real NitrOS-9

2026-12-12, on the host only; **not yet checked on the PicoCalc**. The same
writes were run on NitrOS-9 3.3.0 in XRoar and on pico-os9, and the error
codes and screen memory compared byte for byte. Each fix was also compared
with EOU's drivers (`VTIO`, `CoWin`, `GrfDrv`).

`tools/record-gfx.py` records cases from XRoar into `test/host/gfx/`, and
`test_gfx_oracle` replays them, so CI needs neither XRoar's ROMs nor a CoCo.
27 cases match. 5 are known gaps, which the test requires to go on failing
until their entry is taken out.

**Fixed:**

- `OWEnd` in a text window put nothing back, so menus and pop-ups stayed on
  the screen. An `OWSet` that cannot save now fails, as `GrfDrv`'s does.
- `TCharSw` was reversed: transparent text drew a box, and solid text did not.
- Insert and delete line did nothing in graphics windows.
- Arcs drew the half that should be left out.
- Circles were twice as high as they should be with scaling off, and wrong in
  a small working area. Circles, ellipses and scaled coordinates now follow
  `GrfDrv`'s arithmetic to the pixel.
- Erase line moved the cursor to column 0, as insert and delete line did in
  text windows. `CurXY` off a text window went to its edge, and is now ignored.
- Found on the way: the status bar toggled under a text overlay left the
  window the wrong size when the overlay closed.

14 planted bugs each failed a test. A fifteenth, in a bound that no window
command can reach, did not.

**Still open:** nothing. CoVDG's screens were the last ("A VDG screen in a window's place"
and "The CoCo 2's graphics, on a VDG screen").

**Open when this was written, and closed since**, the first five having been the test's
known gaps. Each is under the heading named, above:

- Windows could not share a screen: each had one to itself, so a split screen
  showed one window, and `DWSet` over another window was not error 195
  ("Windows that share a screen").
- `PSet` patterns were misread on 4- and 16-colour screens, and only bars used
  them ("Lines, patterns, fills and coordinates off the window").
- Coordinates off the window were not error 189 (the same).
- Diagonal lines took a different path, and were thinner (the same).
- Text windows did not keep the blink attribute ("Blinking text").
- The graphics pointer a program selects (`GCSet`, `PutGC`) was not drawn ("The
  graphics pointer"), nor was a text cursor in graphics windows ("The text cursor, as
  NitrOS-9 shows it").
- `F$MapBlk` and `F$ClrBlk` were missing ("`F$MapBlk` and `F$ClrBlk`").
- `SS.ScInf` was wrong for text windows ("`SS.ScInf`, and text screens a program can map").
- Overlays nested 4 deep. This said GrfDrv took 7, which was wrong: it is 30 with
  `/term` and one window open ("Overlays as deep as CoWin's window tables go").
- Characters `$80`-`$FF` differed ("Characters `$80` to `$FF`").
- Unknown escapes returned no error ("Escape codes there are none of are an error").

## Get/Put buffers share blocks (`gshell` text fault)

2026-12-12. Opening `/dd`, `GAMES`, `LEVEL2`, `ARCADE` in EOU's `gshell`
1.27 printed icon data on the window. Reproduced and fixed on the host build
from a copy of the owner's 128 MB VHD, then checked on the PicoCalc by the
owner (Plus 2, the `dev` build at `aec4670`, 150 MHz): the same four folders
draw every icon. The log's 61 s hold no fault (`sb_err=0`, `aud_late=0`,
`log_drop=0`, stacks 2,508 and 964 of 4,096 bytes). `SS.MpGPB` was checked on
the host only.

- **Cause:** the buffer table held 128 entries, and each took a whole 8 KB
  block. EOU's startup loads 111 buffers (fonts, patterns, pointers),
  `gshell` 9 as it starts and two more per icon, so the fifth icon's
  `GPLoad` returned `E$TblFul` and the data that followed it was printed.
  The 128 buffers held about 60 KB of data, in 1 MB.
- **Now** buffers of up to 8 KB share blocks in 32-byte units, as `GrfDrv`'s
  do, and the table holds 512. `GrfDrv` has no such limit, only memory; a
  group holds at most 255, so 512 is startup's 111 and one `gshell` at its
  fullest. `SS.MpGPB` returns the buffer's address within its block.
- A failed `GPLoad` still lets its data through, as `CoWin` does.
- `test_os9_win` loads 400 icons and checks every byte; six planted bugs each
  failed it. The same four folders then drew all seven icons.
- Cost: 11 KB of SRAM in the `dev` build (RAM 265,396 to 276,664 bytes).

## The family's standards: CI, oracles and scripts

2026-12-12. Checked on the host, in CI, and on the PicoCalc by the owner
with `tools/board-run.sh` (the `dev` build at `72b67b2`, 150 MHz, NitrOS-9
from a 128 MB VHD): both PSRAMs passed, `/dd/startup` ran, the shell came up
in 1,063 ms, and 60 s of log held no fault (`aud_late=0`, `sb_err=0`,
`log_drop=0`, stacks 2,508 and 964 of 4,096 bytes). Not run on the board: the
other five variants, the UART1 build among them, and the 6309 trap whose
reason is corrected below.

**Open, found in the same sitting:** in `gshell`, opening `/dd`, then
`GAMES`, `LEVEL2` and `ARCADE`, streams text onto the window. Fixed
since; see the entry above.

- **CI** on every pull request: `shellcheck`; the host tests under gcc, and
  under clang with ASan and UBSan, a skip failing both; and all six firmware
  variants.
- **The CPU oracles** from pico-coco3 (`design.md` §4.2): 1,617,486
  comparisons on the 6809, and 918,059 on the 6309 with 718,906 traps. They
  found one fault: the VM read a trap's reason
  back from `MD`, whose `D0` stays set, so an illegal opcode after a division
  by zero was reported as another division by zero. The reason is now given.
- **The UART1 build did not compile**: `rtc.c`'s time zone function has no
  caller without the DS3231. Fixed, and CI builds it.
- **The 6309 test disk had been written to.** The documented command booted
  `roms/` read/write, and the tests had since run on that. 20 bytes
  differed, in three sectors; restored, and every test passes
  on the released disk. `tools/run-host.sh` boots a copy, and
  `tools/test.sh` checks the disks first.
- **`mount`, `pcalc` and the benchmark's loops** are now tested to be what
  `src/core/mods` assembles to, and `src/core/` to allocate nothing and
  include no SDK header. Each new test was shown to fail on a planted bug.

## M9: Measurement, Optimization, `/os9/os9.ini` & Soak

2026-12-11. Verified on real ClockworkPi PicoCalc hardware (Pimoroni Pico
Plus 2 W, RP2350B rev 2, **150 MHz / 1.10 V** and **300 MHz / 1.20 V**, 8 MB
QSPI PSRAM, 8 MB carrier SPI PSRAM `APS6404L`, ST7365P LCD, STM32 southbridge,
SDHC card, DS3231 RTC, GP26/GP27 PWM5 audio, USB-C UART0 `/t1`) + host CTest
(**19/19**, 0 skipped). All 14 rows of `docs/design.md` §8 are now settled.

- **`/os9/os9.ini` boot configuration (`src/core/os9_ini.{h,c}`, `src/port/`):**
  - Portable C11 zero-`malloc` parser & formatter supporting `boot_disk`,
    `d0`–`d3` (including explicit `none` vs `auto`), `cpu` (`6809`/`6309`/
    `6309_emu`), `console_sty` (`40`/`53`/`64`/`80`), `status_bar`, `ramdisk`
    (`preserve`/`format`/`<path>` preload), `clock_mhz` (`150`/`300`),
    `lcd_bkl`, `kbd_bkl`, and `t1_shell`. Accepts Unix LF, Windows CRLF, and
    native OS-9 bare-CR (`$0D`) line endings.
  - Early single-core SD read (`sd_blk_early_boot_ini`) applies `clock_mhz`
    once before stdio, QSPI PSRAM check, carrier PSRAM, audio, and Core 1
    init (`HW §3`), re-applying SD SPI baud (`sd_reapply_baud`).
  - Atomic SD save via `/os9/os9.ini.new` + `f_sync` + `f_close` + unlink +
    rename on Core 1 (with boot-time `.new` recovery; zero internal flash
    writes), exposed via `pcalc save`, `pcalc clock 150|300`, `pcalc cpu`,
    and the `Alt+M` System Menu (`Save /os9/os9.ini`).
- **VM, Carrier PSRAM & Stack Optimizations:**
  - Eliminated all four hot SRAM-to-flash veneers (`__os9_vm_read_veneer` /
    `__os9_vm_write_veneer` found via `arm-none-eabi-nm`, `HW §9.8`) by
    placing `os9_vm_read`/`os9_vm_write` in `OS9_HOT1` SRAM and adding
    `dat.wptr[]` for single-check writes (+0.9–1.4% 28 KB sweep speed).
  - Fixed 300 MHz carrier PSRAM `/r0` PIO timing (`src/port/carrier_psram.pio`,
    `carrier_psram.c`): enabled RP2350's 2-stage PIO input synchronizer at
    `clk_sys >= 250 MHz` + enforced hardware `>= 20 ns` `tCPH` deselect delay
    (plus 50 MHz fudge step before 25 MHz std), lifting 300 MHz `/r0` from
    25 MHz std (`2.16/2.10 MB/s`) to **75 MHz fudge (`bad=0`, `5.18 W / 4.66 R`
    MB/s, `5.89 MB/s` live sequential read)**.
  - Audited RP2350B ELF stack frames and removed the three >800 B Core 0
    frames (`sys_gblkmp` 1,032 B -> direct `k->mem.flags` copy, `publish_snapshot`
    924 B -> `os9_overlay_t` staging fields, `save_current_ini` 812 B -> static
    `snap`, plus static `s_bench_vm`/`s_bench_sec`), bringing max frame to
    700 B (`stack=[2172/4096,932/4096]`).
  - Hardened `tools/flash.sh` with `init; reset halt; mww 0x40022000 0x00010004`
    before `program` (`HW §2.7`) to silence audio DMA and avoid Core 1 I2C wedge.
- **Measured Performance (`src/core/os9_bench.{h,c}`, `pcalc bench`, settled §8 #12):**
  - Deterministic host-matched oracle (`tight` `0x9357`, `sweep` `0x4468`, `csum=OK`, `aud_late=0`):
    - **150 MHz (`1.10 V`):** boot **977–979 ms**; 6809 tight `4.65/4.65 MHz`,
      sweep `5.70/5.53 MHz` (SRAM/PSRAM, −3.0%); 6309-nat tight `3.98/3.98 MHz`,
      sweep `4.90/4.76 MHz` (−2.9%); Core 1 34.8 FPS LCD blit cost −0.3%/−0.8%;
      `/r0` `4.24 W / 3.48 R (5.19 live) MB/s`; 11-bit PWM5 audio (`TOP=2047`).
    - **300 MHz (`1.20 V`):** boot **901–950 ms**; 6809 tight `9.35/9.35 MHz`
      (5.2× CoCo 3), sweep `11.46/10.94 MHz` (−4.5%); 6309-nat tight
      `8.00/8.00 MHz`, sweep `9.84/9.42 MHz` (−4.3%); Core 1 34.8 FPS LCD blit
      cost −0.3%/−1.0%; `/r0` `5.18 W / 4.66 R (5.89 live) MB/s`; 12-bit PWM5
      audio (`TOP=4095`).
- **Live `/os9/os9.ini` & Soak Verification (2026-12-11):**
  - Verified default 150 MHz UF2 reading `/os9/os9.ini` (`clock_mhz=300`,
    `console_sty=64`, `t1_shell=on`) and booting directly at 300 MHz in 901 ms
    with 64×31 console and `/t1` shell active.
  - Ran 30-minute continuous uptime (`up=1,776 s`) including interactive 6309
    `BASIC09`, native `asm` (`soakbin` CRC `$1EFD3A (Good)`), 12 concurrent
    rounds of `/w1` output + pipes + `/r0` <-> `/sd` FAT32 file copies + `cmp`
    (`00000000` differences) + `pcalc bench` + `mfree`: steady free RAM,
    `temp=22 C`, `sb_err=0`, `kbd_ovf=0`, `aud_late=0`, `t1_ovf=0`, `log_drop=0`.
- **Host tests (`test/host/test_os9_ini.c`, `test/host/test_os9_m8.c`):**
  - **19/19 CTest passed (0 skipped)** covering INI defaults, full parse,
    aliases, round-trip formatting, quoted `;`/`#`/space paths, OS-9 bare-CR
    endings, strict `parse_u32` sign/overflow rejection, long-path quote
    stripping, >2048 B truncation, 6809/`6309_emu`/`6309_nat` exact VM
    benchmark checksums (`0x9357`/`0x4468`), portable `os9_rbf_ramdisk_boot()`
    size & `dd_tot` bounds checks, `pcalc` M9 subcommands (`cpu`/`clock`/
    `save`/`bench` + 512 B clamp), and `os9_overlay` `Save /os9/os9.ini` +
    `Soft Reboot`.
- **Claude Opus 5.5 M9 code review & hardening (2026-12-11, 0 High / 4 Medium / 11 Low all fixed):**
  - Quoted FAT paths containing `#`/`;`/edge spaces in `os9_ini_format()` and
    required whitespace before inline comments in `os9_ini_parse()`; stripped
    outer quotes before length clamping; rejected signed/overflowing numbers.
  - Extracted portable `os9_rbf_ramdisk_boot()` in `src/core/fm_rbf.{h,c}`
    enforcing `preload <= bdev->total_sectors` and `dd_tot <= total_sectors`
    on both preserve and preload; batched `/r0` preload reads to 4 KB chunks
    (`16` sectors/RPC) with FatFs `FRESULT` logging.
  - Re-synced OS-9 wall clock from RTC after `pcalc bench` / long stalls,
    drained `/t1` RX between passes, paused Core 1 LCD flushes during idle
    baseline passes, shared `OS9_BENCH_TIGHT_CSUM`/`OS9_BENCH_SWEEP_CSUM`,
    preserved auto-discovery of unmounted `/dN` on `pcalc save`, saved pending
    Core 0 backlight requests (omitting unread MCU defaults), restricted `.new`
    recovery to `FR_NO_FILE`, removed redundant `[2]` PIO delay (re-verified
    300 MHz `75 MHz fudge` `W=5200 R=4655 KB/s bad=0`, 150 MHz shipping boot
    `976 ms`, `stack=[1972/4096,940/4096]`).

## M8: Real-World NitrOS-9 Software Suite & PicoCalc Utilities

2026-12-11. Verified on real ClockworkPi PicoCalc hardware (Pimoroni Pico
Plus 2 W, RP2350B rev 2, `150 MHz`, `1100 mV`, 8 MB QSPI PSRAM, 8 MB carrier
SPI PSRAM `APS6404L`, ST7365P LCD, STM32 southbridge, SDHC card with 30 MB
NitrOS-9 6309 `/os9/boot.dsk`, DS3231 RTC, GP26/GP27 PWM5 audio, USB-C UART0
`/t1`) + host CTest (18/18, 0 skipped) + Claude Opus 5.5 code review.

- **Real-world NitrOS-9 compatibility fixes & settled facts (`docs/design.md` §8 #11, #14):**
  - Fixed `read_guest_pathlist()` in `src/core/os9_io.c` to advance returned
    `R$X` past trailing spaces and commas on non-high-bit-terminated pathlists
    (matching upstream `rbf.asm` + `fprsnam.asm:97-103`), unblocking NitrOS-9
    `rename` and `edit`.
  - Settled `§8 #11` by disassembling and executing official NitrOS-9 3.3.0
    `basic09` (6809 & 6309 v01.01.00), `runb`, and `gfx2` (`F$Mem` workspace
    sizing `#4K`/`#8K`, file I/O `SS.Size`/`SS.EOF`, `SHELL`, `PACK` I-code
    module generation, `GFX2` WindInt/GrfDrv drawing + `$07` Bell, and
    standalone `RunB` execution).
  - Verified native `asm`, `rename`, `edit`, `disasm`, `minted`, `basic09`,
    `runb`, `gfx2`, and `Shell+ v2.2a`.
- **Keyboard-driven `SS.Mouse` / `SS.MsSig` / `SS.GIP` / `SS.Relea` (`src/core/`):**
  - Full 32-byte `Pt.*` pointer packet (`cocovtio.d:246-276`), `SS.Mouse`
    GetStat/SetStat, `SS.MsSig` immediate-pending & armed signal delivery,
    `SS.Relea` (`$1B`) & process-exit cleanup, `SS.GIP`/`SS.GIP2`, 40-col vs
    80-col CoCo `Pt.WRX`/`Pt.Stat` scaling, exact renderer-matched 8×10 arrow
    pointer sprite overlay, and `os9_keymap_feed_ex()` (`Alt+Arrows` move,
    `Alt+Enter` Button A, `Alt+BS` Button B — avoiding MCU-consumed `Alt+Space`
    per `HW §6.3`, with latched-button release on Alt release or overlay open).
- **Resident PicoCalc OS-9 utilities (`mount`, `pcalc`) & `Alt+M` System Overlay:**
  - `src/core/os9_pcalc.{h,c}` + `src/core/mods/{mount,pcalc}.asm`: genuine
    `lwasm --format=os9` 6809 re-entrant modules (149 B each, concatenated into
    one shared `resident=true` 8 KB block, line-by-line `I$WritLn` output)
    backed by `OS9_SS_PCALC` (`$C0`) GetStat.
  - `src/port/sd_blk.{h,c}` + `src/port/fatfs/ffconf.h`: atomic Core 0 -> Core 1
    live mount/unmount/list RPCs using a 6-slot static `FIL` pool (preserving
    the existing drive on open failure, clearing `vol->mounted` on `E$BTyp`),
    `FF_FS_LOCK 16` preventing duplicate/aliased opens across `sd_blk` and
    `/sd` (`sd_pcf`), unified `drive_num` (`0` for `/h0`, `0..3` for `/d0`–`/d3`),
    and `os9_io_dev_is_busy()` (`E$DevBsy` guard on open paths, CWD, and CXD).
  - `src/core/os9_overlay.{h,c}`: portable `Alt+M` modal System Menu (live
    `/d0`–`/d3` disk picker, font mode, status bar, mouse mode, LCD/keyboard
    backlight with southbridge `SB_REG_BKL`/`BK2` re-sync, soft reboot); Core 0
    pre-formats the 16×42 snapshot and publishes under `s_win_lock` with
    monotonic `dirty_seq` so Core 1 composites zero-`snprintf` from `snap_*`.
- **PicoCalc hardware verification (2026-12-11):**
  - Booted in **959 ms** (`free=8160 KB`, `text=304,148 B`, `bss=204,716 B`,
    `sb_err=0`, `aud_late=0`, `t1_ovf=0`, `stack=[2004/4096,916/4096]`).
  - Interactive `Alt+M` overlay verified by owner across `/term` and `/w1`
    (font switching, status bar toggle, brightness, `Esc`/`Alt+M`/`Close Menu`).
  - Over `/t1`: native `asm hi.a o=/r0/hi` -> `ident` CRC `$7B3754 (Good)` ->
    `PICOCALC ASM OK!`; `rename a.txt,b.txt` + `edit b.txt` -> `line TWO`;
    real 6309 `BASIC09 v01.01.00` + `GFX2` drew `STy=8` `BAR`/`CIRCLE`/`LINE`
    graphics onto `/w2` LCD + rang speaker `BELL` -> `pack gdemo` (`CRC $0138F1
    (Good)`) -> `runb gdemo` (`PICOCALC_B09_GFX2_OK`); live `mount /d0
    /os9/m8swap.dsk` (16 KB RBF image created on `/sd/os9/`) -> read/write
    `/d0/swapok.txt` (`LIVE_SWAP_OK!`), duplicate mount rejected on `/d1` for
    both `m8swap.dsk` and `boot.dsk`, `E$DevBsy` (`Error #250`) while CWD was
    `/d0`, clean `mount -u /d0`, and `pcalc` status/mouse control verified.
- **Host tests (`test/host/test_os9_m8.c`, `test/host/asm/mod_mouse.asm`):**
  - **18/18 CTest passed (0 skipped, 0.40 s)**, including `/term` framebuffer
    multi-line row verification, atomic mount failure & `E$BTyp` checks,
    open-path/CWD/CXD `E$DevBsy`, `unlink mount` survival, `mod_mouse.os9`
    (`SS.Mouse`/`SS.MsSig`/`SS.GIP`/`SS.Relea` + pointer sprite + Alt-release
    unlatch), `BASIC09 #4K` + `GFX2` pixel check + `PACK` + `RunB`, `asm`,
    `rename`/`edit`, `disasm`, and `os9_overlay_t`.

## M7: Audio, Serial `/t1`, RTC & Timers/Alarms

2026-12-11. Verified on real ClockworkPi PicoCalc hardware (Pimoroni Pico
Plus 2 W, RP2350B rev 2, `150 MHz`, `1100 mV`, 8 MB QSPI PSRAM, 8 MB carrier
SPI PSRAM `APS6404L`, ST7365P LCD, STM32 southbridge, SDHC card, DS3231 RTC,
GP26/GP27 PWM5 speaker, USB-C CH340C UART0) + host CTest (17/17).

- **Verified upstream NitrOS-9 specs from primary sources:**
  - `level2/coco3/modules/snddrv_cc3.asm`: `SS.Tone` (`$98`) register ABI
    (`Y` pitch `1..4095` else `E$IllArg`, `X` MSB 6-bit volume `& $3F`, `X`
    LSB duration in 1/60 s ticks, `X` preserved on return, `1789773 /
    (16*(4096 - pitch) + 50)` Hz formula, `NormBell` `pitch=4000` ~1,128 Hz).
  - `level2/modules/clock.asm`: exact `F$Alarm` (`$1E`: `D=0` clear, `D=1`
    bell alarm, `D=2` get alarm, `A!=0` process `(PID, sig)` on 5-byte
    `[Y,M,D,H,Min]`, `$FFFF` fired) and `F$VIRQ` (`$27`: `X=0` delete `Y`,
    `X!=0` install 5-byte `Vi.Cnt`/`Vi.Rst`/`Vi.Stat` packet with `Vi.Cnt=D`,
    `Vi.IFlag` bit 0, `Vi.Reset` bit 7, `E$Poll` when full).
  - `defs/scf.d` + `level1/modules/sc6551.asm` + `level1/modules/scf.asm`:
    `SS.ComSt` (`$28`) GetStat/SetStat, `PD.BAU`/`PD.PAR` baud/format codes,
    and automatic `SS.ComSt` notification on `SS.Opt` updates.
- **Portable core additions (`src/core/`, zero Pico SDK headers, zero `malloc`):**
  - `src/core/os9_audio.{h,c}`: integer phase-accumulator tone & bell PCM
    synthesizer with exact CoCo 3 `SS.Tone` frequency math, soft attack/decay
    anti-click envelope, lock-free SPSC command ring (`OS9_TONE_QUEUE_LEN=16`),
    and SRAM-placed (`OS9_HOT1`) 2×-oversampled PWM renderer.
  - `src/core/os9_kernel.{h,c}`: `F$Alarm` (`$1E`), `F$TimAlm` (`$26`,
    per-process one-shot/cyclic tick alarms, `OS9_MAX_TIMALMS=16`), `F$VIRQ`
    (`$27`, `OS9_MAX_VIRQS=16`), process-exit cleanup, `sleep_preserve_x`
    support for `SS.Tone`, and dedicated `os9_kernel_set_stime_cb()` /
    `os9_kernel_set_bell_cb()`.
  - `src/core/os9_win.{h,c}`, `src/core/fm_scf.{h,c}`, `src/core/os9_io.c`,
    `src/core/os9_defs.h`, `src/core/config.h`: `SS.Tone` (`$98`) SetStat
    with non-busy-wait timed sleep & `X` preservation, `SS.ComSt` callback &
    `os9_scf_baud_hz()`/`os9_scf_decode_format()` helpers.
- **PicoCalc hardware drivers (`src/port/`):**
  - `src/port/audio.{h,c}`: chained PWM5 DMA ring on GP26/GP27 (explicit DMA
    channels 1–2, 2,048-byte aligned ring wrap, `DMA_IRQ_0` priority `0x40`,
    `__not_in_flash_func` ISR, 36,621 Hz 2× oversampled, 11-bit `TOP=2047` @
    150 MHz / 12-bit `TOP=4095` @ 300 MHz, smooth boot ramp & clean shutdown).
  - `src/port/serial_t1.{h,c}` & `src/port/log.{h,c}`: USB-C CH340C UART0
    (GP0/GP1) exposed as OS-9 `/t1` (80×24, 115200 8-N-1 default), SRAM
    `UART0_IRQ` 512-byte RX ring (priority `0x80`), Core 1 1,024-byte TX ring
    drain + `SS.ComSt` reconfiguration, and automatic UART0 debug-log pause
    while `/t1` has open paths or pending TX.
  - `src/port/rtc.{h,c}`: Core 0 -> Core 1 `F$STime` write-back RPC writing
    BCD time to DS3231 (`i2c0` GP4/GP5, clearing OSF) and backing FatFs
    `get_fattime()`.
- **PicoCalc hardware verification (2026-12-11):**
  - Boot log: `audio: PWM5 GP26/27 rate=36621 Hz top=2047 (DMA ch 1-2, prio 0x40)`,
    `rtc: DS3231 (2026-12-11 12:47:14 UTC)`, `Shell` booted in **952 ms**
    (`free=8168 KB, 1024 blocks, 8 windows, /t1, audio`).
  - Verified audibly on PicoCalc speaker: `$07` console bell (`display 07`)
    and 4-note rising `C5-E5-G5-C6` `SS.Tone` (`$98`) arpeggio via live
    6809 `/r0/m7hw` binary — clean playback with **`aud_late=0`**.
  - Verified live concurrent OS-9 `Shell+ v2.2a` over USB-C serial `/t1`
    (`shell i=/t1&`, `{t1|05}/h0:` & `{t1|18}/h0:`) running `procs`, `echo`,
    `date -t`, `setime 2026/12/11 13:07:14` (`rtc_w=1` DS3231 write-back),
    `/sd` FatFs file creation/listing (`dir /sd e`), `display`+`merge` binary
    upload + `ident` CRC verify, and `/r0/m7hw` (`M7HW: TONE+TIMALM+VIRQ PASS`)
    with **`t1_ovf=0 sb_err=0 kbd_ovf=0 log_drop=0`** and automatic UART0
    heartbeat resumption on `ex` (`stack=[2656/4096,900/4096]`).
- **Host CTest (`-DPICO_OS9_HOST=ON`):** **17/17 passed (0 skipped, 0.39 s)**
  including new `test_os9_m7` (`os9_audio` synth/PWM tests, `lwasm`-assembled
  `mod_m7.os9` exercising `F$Alarm`/`F$TimAlm`/`F$VIRQ`/`SS.Tone`/BEL/`SS.ComSt`,
  and real NitrOS-9 3.3.0 `setime`/`date -t` + concurrent `shell i=/t1&`).
- **RP2350B cross-build (`arm-none-eabi-gcc` 15.2.1):** zero warnings under
  `-std=c11 -Wall -Wextra -Werror` (`pico-os9.uf2`, `text=281048, bss=198688`,
  ~326 KB SRAM still free).
- **Not yet checked (planned for M8–M9):** flagship NitrOS-9 software suite
  (`BASIC09`/`RunB` + `GFX2`, Microware C/`rma`, `VED`, `Multi-Vue` +
  keyboard `SS.Mouse`), PicoCalc `mount`/`pcalc`/`Alt+M` overlay, and
  `300 MHz` benchmarks / `/os9/os9.ini` / soak.

## M6: Multi-Window Console, Native Graphics & CoCo 3 `WindInt`/`GrfDrv`

2026-12-10. Verified on real ClockworkPi PicoCalc hardware (Pimoroni Pico
Plus 2 W, RP2350B rev 2, `150 MHz`, `1100 mV`, 8 MB QSPI PSRAM, 8 MB carrier
SPI PSRAM `APS6404L`, ST7365P LCD, STM32 southbridge, SDHC card, DS3231 RTC)
+ host CTest (16/16).

- **Settled `design.md` §8 #9** directly from upstream `nitros9project/nitros9`
  `level2/coco3/modules/cowin.asm`, `level2/cmds/grfdrv.asm`,
  `level2/cmds/wcreate.asm`, `defs/os9.d`, `defs/cocovtio.d`, and `covdg.asm`
  (exact `$1B $20..$54` and `$1F $20..$31` byte counts & big-endian layouts,
  variable 7/8-byte `DWSet`, CoCo 3 6-bit RGB palette encoding and default
  table, `LSet` logic modes, `ScaleSw` 640×192 virtual scaling, `Arc` clip-line
  half-plane math, 32-byte `Pt.*` `SS.Mouse` packet, and `SS.MpGPB`..`SS.Tone`
  codes).
- **Portable core additions (`src/core/`, zero Pico SDK headers, zero `malloc`):**
  - `src/core/os9_gfx.{h,c}`: `os9_mem` `OS9_BLK_VID_RAM`-backed graphics
    surfaces for CoCo 3 `STy 5..8` (`640×192` 2c/4c, `320×192` 4c/16c) and
    PicoCalc native `STy 20..22` (`320×320` 16c/4bpp, 256c/8bpp, RGB565/16bpp),
    2D primitives (`Point`, `Line`, `Box`, `Bar`, `Circle`/`FCircle`,
    `Ellipse`/`FEllipse`, `Arc`, iterative scanline `FFill`, `LSet`
    replace/AND/OR/XOR), text-on-graphics glyph rendering, `os9_mem`-backed
    Get/Put buffer manager (`DefGPB`, `KillBuf`, `GetBlk`, `PutBlk`, `GPLoad`),
    20-bit dirty-band tracking, and 320-pixel RGB565 scanline renderer.
  - `src/core/os9_win.{h,c}`: 8-window manager (`/term` + `/w1`–`/w7` + `/w`
    dynamic allocator), full `$1B`/`$1F` streaming escape parser (including
    PicoCalc native `$1B $60..$63` `Pal256`/`FColor16`/`BColor16`/`Border16`),
    nested `OWSet`/`OWEnd` overlay stack, `CWArea` clipping, `SS.ScTyp`/
    `SS.ScSiz`/`SS.Palet`/`SS.DfPal`/`SS.FBRgs`/`SS.Cursr`/`SS.DStat`/
    `SS.AlfaS`/`SS.ScInf`/`SS.MpGPB`/`SS.Mouse`/`SS.MsSig` GetStat/SetStat
    handlers, `S$Window` signal delivery, unread background-output indicators,
    and 10 px PicoCalc status bar scanline compositor (preserving cursor
    coordinates on toggle).
  - `src/core/console_fb.{h,c}`: extended with `CWArea` working-area bounds,
    `$1F $20..$31` (`Rev`/`Undln`/`Blink`/`InsLin`/`DelLin`), and arbitrary
    geometry support (`40×24`, `80×24`, `40/53/64/80 × 31/32`).
  - `src/core/fm_scf.{h,c}`, `src/core/os9_io.{h,c}`, `src/core/os9_defs.h`,
    `src/core/os9_keymap.{h,c}`, `src/core/config.h`: wired window driver hooks,
    `/term`/`/w`/`/w1`–`/w7` device registration, dynamic `/w` path rebinding,
    and M6 hotkeys (`Alt+1`–`Alt+8` / `Alt+Tab` window switch, `Alt+F1`–`Alt+F4`
    font modes, `Alt+S` / `Alt+F5` status bar toggle avoiding MCU-consumed
    `Alt+B`).
- **PicoCalc hardware integration (`src/port/main.c`):**
  - Core 0 owns `os9_win_mgr_t` + `os9_mem` (`OS9_BLK_VID_RAM` in 8 MB QSPI
    PSRAM); Core 1 presents the active foreground window + 10 px status bar via
    coalesced dirty-row / dirty-16px-band RGB565 DMA strips, protected against
    structural `DWSet`/`DWEnd` changes by an IRQ-safe RP2350 spinlock held only
    per scanline (~3 µs, never across SPI DMA).
- **PicoCalc hardware verification (2026-12-10):**
  - Boot log: `Shell` booted in **941 ms** (`free=8168 KB, 1024 blocks, 8 windows`),
    `/r0` formatted in `3.61 ms`, `/sd` mounted (`FAT32 DT.PCF`), heartbeat
    clean (`sb_err=0 kbd_ovf=0 log_drop=0 stack=[1824/4096,900/4096]`).
  - Interactively verified on PicoCalc: concurrent shells via `shell i=/w1&`
    and `shell i=/w2&` (`&003`/`&004`, `1*`/`2*` status-bar indicators,
    `Alt+1..3`/`Alt+Tab` window switching, cursor stability across `Alt+S` and
    window switches), real NitrOS-9 `wcreate /w3 -s=8 0 0 40 24 4 2 1` +
    `display` CoCo 3 `STy 8` 320×192 16-color graphics (blue border, red Box,
    green FFill, yellow Circle, magenta FCircle), and PicoCalc native 320×320
    256-color (`STy 21` on `/w4`) and RGB565 (`STy 22` on `/w5`) graphics with
    toggleable 10 px status bar.
- **Host CTest (`-DPICO_OS9_HOST=ON`):** **16/16 passed (0 skipped, 0.40 s)**
  including new `test_os9_win` (unit tests for all primitives/buffers/modes +
  real NitrOS-9 3.3.0 6809 and 6309 `wcreate`, `display`, and concurrent
  multi-window shells).
- **RP2350B cross-build (`arm-none-eabi-gcc` 15.2.1):** zero warnings under
  `-std=c11 -Wall -Wextra -Werror` (`pico-os9.uf2`, `text=271456, bss=193700`,
  331 KB SRAM still free).
- **Not yet checked (planned for M7–M9):** PWM5 audio (`$07` bell + `SS.Tone`),
  `/t1` USB-C serial shell, `F$Alarm`/`F$TimAlm`/`F$VIRQ`, flagship software
  suite (`BASIC09`, C/`rma`, `VED`, `Multi-Vue` + keyboard `SS.Mouse`), and
  `300 MHz` benchmarks / `/os9/os9.ini` / soak.

## M5: Carrier PSRAM RAM Disk (`/r0`) & Native SD FAT32 (`/sd`)

2026-12-10. Verified on real ClockworkPi PicoCalc hardware (Pimoroni Pico
Plus 2 W, RP2350B rev 2, `150 MHz`, `1100 mV`, 8 MB QSPI PSRAM, 8 MB carrier
SPI PSRAM `APS6404L`, ST7365P LCD, STM32 southbridge, SDHC card, DS3231 RTC)
+ host CTest (15/15).

- **Portable core additions (`src/core/`, zero Pico SDK headers, zero `malloc`):**
  - `src/core/fm_pcf.{h,c}`: native `DT.PCF` (`7`) file manager over an
    abstract `os9_hostfs_ops_t` backend, synthesizing 32-byte OS-9 directory
    records (`..`, `.`, high-bit terminated names up to 29 chars, deterministic
    24-bit entry IDs), 256-byte synthetic FD sectors for `SS.FD` and `SS.FDInf`
    (with a 64-entry metadata ring), interned CWD/CXD directory table (up to
    24 directories), verbatim byte-for-byte binary I/O, CR-delimited
    `I$ReadLn`/`I$WritLn`, `I$Seek`, `I$MakDir`, `I$ChgDir`, `I$Delete` (files
    and empty directories, rejecting non-empty dirs with `E$DNE`), and
    `SS.Opt`/`SS.Size`/`SS.Pos`/`SS.EOF`/`SS.Ready`/`SS.Attr`.
  - `src/core/os9_io.{h,c}`: registered `OS9_DT_PCF` (`/sd`) across all `I$*`
    calls, `F$PErr`, and `F$Load`/`F$Fork` (OS-9 modules can execute directly
    from `/sd`).
  - `src/core/fm_rbf.c`: fixed exact geometry reporting in `init_rbf_opts()`
    (`DD.SPT=64`, `SID=1`, `CYL=512` for 8 MB = exact `32,768` sectors) and
    added `OS9_SS_WTRK` SetStat handling so unmodified NitrOS-9 `format /r0`
    passes both logical-only and physical+logical formatting.
  - `src/core/config.h`: added fixed PCF capacities (`OS9_PCF_PATH_MAX=128`,
    `OS9_PCF_MAX_DIRS=24`, `OS9_PCF_MAX_FILES=6`, `OS9_PCF_MAX_OPEN_DIRS=4`,
    `OS9_PCF_FDINF_CACHE=64`).
- **Host POSIX backend & CLI (`tools/`):**
  - `tools/host_pcf.{h,c}`: POSIX `os9_hostfs_ops_t` backend with
    case-insensitive path resolution so host tests behave identically on macOS
    and Linux.
  - `tools/host_main.c`: added `--r0` (8 MB auto-formatted RBF RAM disk) and
    `--sd <dir>` (mount host directory as `/sd`).
- **PicoCalc hardware drivers (`src/port/`):**
  - `src/port/carrier_psram.{h,c}`: added `carrier_psram_init_ex()` running at
    75 MHz fudge (`0x0B`) with automatic fallback to 25 MHz standard Read
    (`0x03`), non-destructive boundary verification on soft reboot
    (`watchdog_caused_reboot()`), and `carrier_psram_make_bdev()` exposing the
    full 8 MB APS6404L (`32,768` sectors) directly on Core 0.
  - `src/port/sd_pcf.{h,c}` & `src/port/sd_blk.{h,c}`: Core 1 FatFs RPC
    service for `/sd` (all `FIL`/`DIR`/`FILINFO` static in SRAM per `HW §2.3`,
    LFN with automatic 8.3 `altname` fallback when `strlen > 29`, clean
    shutdown before `storage_unmount()`).
  - `src/port/main.c`: auto-formats `/r0` in **3.60 ms** on cold boot or
    preserves valid `/r0` contents across `Ctrl+Alt+Del` soft reboot; mounts
    `/sd` (`FAT32 DT.PCF`) automatically when SD card is mounted.
- **PicoCalc hardware verification (2026-12-10):**
  - Carrier PSRAM: `PASS id=0D:5D:53 bytes=8388608 sck=75MHz(fudge) W=4242KB/s R=3480KB/s bad=0`.
  - Boot log: `/r0` formatted (`32768 sectors, 3595 us`), `/sd` mounted
    (`FAT32 DT.PCF`), `Shell` booted in **941 ms** (`free=8168 KB`), heartbeat
    clean (`eff=3.61MHz sb_err=0 kbd_ovf=0 log_drop=0 stack=[1824/4096,540/4096]`).
  - Interactively verified on PicoCalc: `free /r0` (`32,768` sectors),
    `copy /h0/cmds/dir /r0/dir` + `/r0/dir /r0`, `format /r0` + `dcheck /r0`,
    `dir /sd` + `dir -e /sd` + `dir /sd/os9`, `echo ... >/sd/test.txt`,
    `copy /sd/test.txt /r0/test.txt` + `list /r0/test.txt`, `del /sd/test.txt`,
    and `Ctrl+Alt+Del` soft-reboot preservation of `/r0` contents.
- **Host CTest (`-DPICO_OS9_HOST=ON`):** **15/15 passed (0 skipped, 0.44 s)**
  including new `test_fm_pcf` (direct unit tests + full unmodified NitrOS-9
  3.3.0 6809 and 6309 M5 gate for `/r0` and `/sd`).
- **RP2350B cross-build (`arm-none-eabi-gcc` 15.2.1):** zero warnings under
  `-std=c11 -Wall -Wextra -Werror` (`pico-os9.uf2`, `text=227432, bss=144436`).
- **Not yet checked (planned for M6–M9):** multi-window `/w1`–`/w7` &
  CoCo 3 `WindInt`/`GrfDrv` graphics, PWM5 audio, `/t1` serial shell, flagship
  software suite (`BASIC09`, C/`rma`, `VED`, `Multi-Vue`), and `300 MHz`
  benchmarks / `/os9/os9.ini` / soak.

## M4: PicoCalc interactive OS-9 Shell bring-up

2026-12-10. Verified on real ClockworkPi PicoCalc hardware (Pimoroni Pico
Plus 2 W, RP2350B rev 2, `150 MHz`, `1100 mV`, 8 MB QSPI PSRAM, 8 MB carrier
SPI PSRAM, ST7365P LCD, STM32 southbridge, SDHC card, DS3231 RTC) + host
CTest (14/14).

- **Settled `design.md` §8 #8** directly from upstream `nitros9project/nitros9`
  (`main`: `level2/coco3/modules/vtio.asm`, `covdg.asm`, `level1/modules/scf.asm`,
  `level1/cmds/shellplus.asm`):
  - Exact CoCo 3 `VTIO` arrow/edit/Break/Clear/F1/F2/Alt codes and `SS.KySns`
    bitmask (`$01` Shift, `$02` Ctrl, `$04` Alt, `$08` Up, `$10` Down, `$20` Left,
    `$40` Right, `$80` Space).
  - Exact `CoVDG`/`VTIO` control codes (`$00..$0D`, `$02 x y`, `$05`, `$1B`
    color/reverse/underline).
  - Real-hardware debugging against `Shell+ v2.2a` command history settled two
    subtle SCF/VTIO invariants: `SS.Fill` loads `PD.BUF` (`last_line`) rather
    than raw RX (`scf.asm:575–617`), and `VTIO` queues `PD.INT`/`PD.QUT` into
    `ReadBuf` before sending `S$Intrpt`/`S$Abort` (`vtio.asm:847`) while
    cancelled cooked `I$ReadLn` emits `CR+LF` (`scf.asm:1426–1431`).
- **Portable core additions (`src/core/`, zero Pico SDK headers, zero `malloc`):**
  - `src/core/font_6x10.c` (53×32 default, `STy 17`) and `src/core/font_4x10.c`
    (80×32, `STy 19`) alongside existing `5x10` (64×32) and `8x10` (40×32).
  - `src/core/console_fb.{h,c}`: mode switching (`53×32`, `40×32`, `64×32`,
    `80×32`) and full OS-9 `VTIO`/`CoVDG` byte stream (`os9_cfb_put_os9`).
  - `src/core/os9_keymap.{h,c}`: PicoCalc southbridge `[state, code]` → OS-9
    `VTIO` character + `SS.KySns` tracker (guarding `HW §6.3` Shift+Left/Right
    release swallow) + system hotkeys (`Alt+1..4` display modes, `Alt+Up/Down`
    backlight, `Ctrl+Alt+Del` clean reboot).
  - `src/core/fm_scf.{h,c}` & `src/core/os9_io.c`: wired `SS.KySns` GetStat/SetStat,
    dynamic `os9_scf_set_size()`, exact `SS.Fill` `PD.BUF` semantics, `VTIO`
    `ReadBuf` queuing, and `ClearCurrentLine` `CR+LF` on cancelled `I$ReadLn`.
  - `src/core/os9_kernel.{h,c}`: `total_cycles` counter for live VM throughput
    measurement (`§8 #12`).
- **Dual-core PicoCalc runtime (`src/port/`):**
  - `src/port/sd_blk.{h,c}`: Core 1 FatFs SD image block service (all FatFs
    objects static in SRAM per `HW §2.3`) with lock-free Core 0 `os9_block_dev_t`
    RPC, auto-discovering `/os9/boot.vhd`, `/os9/boot.dsk`, `/os9/h0.*`, or any
    `.vhd`/`.dsk` in `/os9/`, plus optional `/os9/d0..d3`.
  - `src/port/main.c`: Core 0 runs the native ARM OS-9 kernel in 8 MB QSPI
    PSRAM (`1,024 × 8 KB` blocks, top block marked `NotRAM`), 60 Hz hardware
    tick, DS3231-seeded wall clock, keyboard translation, and 10 s UART
    telemetry; Core 1 owns ST7365P LCD (coalesced dirty-row DMA blits),
    southbridge keyboard poll, SD RPCs, RTC, and UART log drain (zero `sleep_*`
    on Core 1, zero `printf` on Core 0 after Core 1 launch).
  - Bumped `PICO_STACK_SIZE=0x1000` (4 KB `SCRATCH_Y`) alongside
    `PICO_CORE1_STACK_SIZE=0x1000` (4 KB `SCRATCH_X`).
- **PicoCalc hardware verification (2026-12-10, `/os9/boot.dsk` = NitrOS-9 3.3.0
  6309 `nos96309l2v030300coco3_40d_1.dsk`):**
  - Booted unmodified `Shell+ v2.2a` to `{term|02}/h0:` in **976 ms** with
    **8,168 KB free** (`1024` blocks), DS3231 UTC time, and zero errors
    (`sb_err=0 kbd_ovf=0 log_drop=0`).
  - Measured initial VM throughput (`§8 #12`): **3.56 MHz** effective 6309 VM
    speed at `150 MHz` `clk_sys` with process RAM in QSPI PSRAM and Core 1
    presenting (`stack=[1824/2048 -> bumped to 4096, 532/4096]`).
  - Interactively verified on PicoCalc keyboard & LCD: `dir`, `dir -e`, `procs`,
    `mdir`, `mfree`, `free`, `cputype`, `date`, `tmode`, `copy`, `list`, `del`,
    pipelines (`dir ! tee`, `dir cmds ! dump`), Backspace, `Ctrl+C`, Up/Down
    command history, `Alt+1..4` (`53×32`, `40×32`, `64×32`, `80×32`) mode
    switching, and `Alt+Up/Down` LCD backlight control.
- **Host CTest (`-DPICO_OS9_HOST=ON`):** **14/14 passed (0 skipped, 1.64 s)**
  including expanded `test_console_fb` and new `test_os9_keymap`.
- **RP2350B cross-build (`arm-none-eabi-gcc` 15.2.1):** zero warnings under
  `-std=c11 -Wall -Wextra -Werror` (`pico-os9.uf2`, `text=216976, bss=106060`).
- **Not yet checked (planned for M5–M9):** `/r0` carrier-PSRAM RAM disk, `/sd`
  native FAT32 `PCF`, multi-window `/w1`–`/w7` + graphics, PWM5 audio, `/t1`
  serial shell, and `300 MHz` overclock / multi-hour soak.

## M3: RBF, SCF, PipeMan & real NitrOS-9 3.3.0 Shell on Host

2026-12-10. Host-verified milestone (`design.md` §7 M3) + RP2350B ARM
cross-compilation verified.

- **Settled `design.md` §8 #10** directly from upstream `nitros9project/nitros9`
  (`main` branch: `defs/os9.d`, `defs/scf.d`, `defs/rbf.d`, `defs/pipe.d`,
  `level1/modules/ioman.asm`, `rbf.asm`, `scf.asm`, `level2/modules/pipeman_named.asm`,
  `level1/cmds/shellplus.asm`, `dir.asm`, `xmode.asm`):
  - Exact 32-byte `SS.Opt` (`PD.OPT`) layout for SCF (`OPTCNT = 26` B,
    `PD.DTP..PD.XOFF`), RBF (`PD.DTP..PD.DVT`, `SS.Opt` SetStat copies
    `PD.STP..PD.SAS`), and PipeMan (`DT.Pipe = 2`).
  - Exact `SS.DevNm`, `SS.ScSiz` (`X = cols, Y = rows`), `SS.Size`, `SS.Pos`,
    `SS.EOF`, `SS.Ready`, `SS.FD`, `SS.FDInf`, `SS.Attr`, `SS.DSize`,
    `SS.SSig`/`SS.Relea`, and `SS.Fill` register conventions.
  - Verified `F$Fork` inherits `P$DIO` (CWD/CXD) + paths `0..2`, and `Shell+ v2.2a`
    uses `SS.SSig` + `F$Sleep(0)` at the prompt and supports both `!` and `|`
    for `/pipe`.
- **Implemented portable M3 I/O subsystem in `src/core/`** (zero Pico SDK
  headers, zero `malloc`/`free`, `sizeof(os9_io_t)` = **47,000 B**,
  `sizeof(os9_path_t)` = **80 B**):
  - `src/core/fm_rbf.{h,c}`: full OS-9 Level 2 RBF File Manager with
    write-through 64-sector SRAM cache (`OS9_RBF_CACHE_SECTORS`), LSN 0
    `DD.*` parsing, `os9_rbf_format()`, bitmap cluster allocation (`DD.BIT`),
    48-segment `FD.*` contiguous growth & truncation, 32-byte `DIR.*`
    lookup/create/makdir/delete, raw `@` device access, and full GetStat/SetStat.
  - `src/core/fm_scf.{h,c}`: SCF File Manager (`/term`, `/nil`) with full
    `PD.OPT` line editing (`BSP`, `DEL`, `RPR`, `DUP`, `EKO`, `ALF`, `UPC`),
    raw vs cooked I/O, `Ctrl-C`/`Ctrl-E` signal generation (`S$Intrpt`/`S$Abort`),
    `SS.ScSiz`, `SS.Opt`, `SS.Ready`, `SS.SSig`/`SS.Relea`, and `SS.Fill`.
  - `src/core/fm_pipe.{h,c}`: PipeMan (`/pipe` unnamed & `/pipe/<name>` named,
    `OS9_MAX_PIPES = 16`, `OS9_PIPE_BUF_SIZE = 1024`) with blocking read/write,
    cross-process wakeups, EOF on writer close, and named-pipe persistence.
  - `src/core/os9_io.{h,c}`: Unified I/O Manager (`IOMan`) hooking Tier B
    `I$*` syscalls (`$80..$90`), `/dd` alias, per-process CWD/CXD & local path
    tables, blocking `OS9_PROC_WAIT_IO` wakeup pumps + signal cancellation,
    `F$Load`/`F$Fork` storage loader (using temporary `k->mem` blocks, zero
    `malloc`), and `F$PErr` output on path 2.
- **Host tooling & official NitrOS-9 3.3.0 disk fetcher:**
  - `tools/fetch-os9.sh`: fetches official NitrOS-9 3.3.0 Level 2 6809 and
    6309 `.dsk` images into `roms/` verified by SHA-1 (not committed).
  - `tools/host_main.c` (`pico-os9-host`): interactive & scripted host CLI
    runner mounting `.dsk`/`.vhd` images on `/h0` + `/d0`–`/d3` in `--6809`
    or `--6309` mode.
- **Host CTest (`-DPICO_OS9_HOST=ON`):** **13/13 passed (0 skipped, 1.15 s)**
  including `test_fm_rbf`, `test_fm_scf`, `test_fm_pipe`, and
  `test_nitros9_shell` booting **real unmodified NitrOS-9 3.3.0 `Shell+ v2.2a`**
  on **both 6809 (`CPU: 6809`) and 6309 (`CPU: 6309`)** images and passing all
  28 scripted commands (`echo`, `cputype`, `dir`, `dir -e`, `procs`, `mdir`,
  `mfree`, `free`, `tmode`, `ident`, `makdir`, `chd`, `pwd`, `copy`, `merge`,
  `list`, `del`, `chx`, `pxd`, and multi-sector pipelines `dir ! tee` /
  `dir cmds ! dump`) with zero OS-9 errors and zero faults.
- **RP2350B cross-build (`arm-none-eabi-gcc` 15.2.1):** zero warnings
  under `-std=c11 -Wall -Wextra -Werror` (`pico-os9.uf2`, `text=61012, bss=15444`).

## M2: native ARM OS-9 kernel core (memory, modules, processes, signals)

2026-12-10. Host-verified milestone (`design.md` §7 M2) + RP2350B ARM
cross-compilation verified.

- **Settled `design.md` §8 #2, #3, #5, #6, #7** directly from upstream
  `nitros9project/nitros9` (`main` branch: `defs/os9.d`, `ffork.asm`,
  `fchain.asm`, `fsleep.asm`, `fmem.asm`, `flink.asm`, `funlink.asm`,
  `funload.asm`, `fvmodul.asm`, `fcrc.asm`, `fprsnam.asm`, `fcmpnam.asm`,
  `fallbit.asm`, `fgblkmp.asm`, `fgmoddr.asm`, `fgprdsc.asm`, `fcpymem.asm`,
  `mfree.asm`, `mdir.asm`, `procs.asm`):
  - `F$Sleep`: `X=0` sleeps indefinitely until signal, `X=1` yields time
    slice (`X=0`), `X>1` sleeps `X-1` ticks and returns remaining ticks in
    `X` on early signal wakeup.
  - `F$Fork`/`F$Chain`: page-rounded `Y = P$PagCnt<<8`, `X = Y - param_len`,
    `D = param_len`, `S = X`, `U = $0000`, `DP = $00`, `CC = $80`; verbatim
    parameter copy (shell adds `$0D`).
  - `F$GBlkMp`: 1,024 × 8 KB blocks (8 MB) fit natively in unmodified
    `mfree` (1,274 B `mapbuf`, 16-bit counts) and `procs` without capping.
  - `F$GModDr` / `F$GPrDsc` / `F$CpyMem`: `F$CpyMem` takes `D` = caller
    pointer to an 8-word big-endian DAT image; `F$GModDr` emits a genuine
    2 KB `D.ModDir` image with tail block lists for `mdir`, and `F$GPrDsc`
    emits the exact 512-byte Level 2 `P$*` layout for `procs`.
- **Implemented portable ARM kernel core** (zero Pico SDK headers, zero
  `malloc`/`free`, total `sizeof(os9_kernel_t)` = **41,088 B** for 64
  processes, 256 modules, 1,024 blocks):
  - `src/core/os9_defs.h`: verified OS-9 Level 2 `F$*`, `I$*`, `E$*`,
    `M$*`, `MD$*`, `P$*`, `S$*` constants.
  - `src/core/os9_mem.{h,c}`: 8 KB physical block allocator with refcounts,
    contiguous & list allocation, `NotRAM` marking, and `F$GBlkMp` export.
  - `src/core/os9_mod.{h,c}`: exact OS-9 CRC-24 (`$800063` / `$800FE3`),
    header parity, `F$VModul`, multi-module loading, revision rules,
    re-entrancy enforcement, and 2 KB `F$GModDr` synthesis.
  - `src/core/os9_kernel.{h,c}`: process table, parent/child/sibling tree,
    priority+aging scheduler, 60 Hz clock/calendar tick, signal delivery,
    full Tier A `SWI2` syscall dispatcher, and M3 `os9_io_hooks_t` seam.
- **Host CTest (`-DPICO_OS9_HOST=ON`):** 9/9 passed (`test_os9_mem`,
  `test_os9_mod`, `test_os9_kernel` + M0/M1 tests) executing real
  `lwasm --format=os9` 6809 and 6309 OS-9 modules (`mod_data`,
  `mod_worker6809`, `mod_worker6309`, `mod_parent`) with zero block leaks.
- **RP2350B cross-build (`arm-none-eabi-gcc` 15.2.1):** zero warnings
  under `-std=c11 -Wall -Wextra -Werror` (`pico-os9.uf2` built cleanly).

## M1: per-process 6809/6309 VM & `SWI2` trap seam

2026-12-10. Host-verified milestone (`design.md` §7 M1) + RP2350B ARM
cross-compilation verified.

- **Settled `design.md` §8 #4** from upstream `nitros9` sources
  (`level2/modules/kernel/ccbfnproc.asm`, `level1/modules/kernel/fsend.asm`,
  `ficpt.asm`, `fsswi.asm`): exact `E=1` signal frame size/layout (12 B
  on 6809/6309-emu, 14 B with `W` on 6309-native), `S$Wake` semantics,
  and termination of any unintercepted signal `>= 2`.
- **Adapted `pico-coco3` MC6809E/HD6309E core** into
  `src/core/mc6809.{h,c}`, `src/core/hd6309.c`, and `src/core/os9_vm.{h,c}`:
  - Flat 8×8 KB DAT pointer lookup (`dat.ptr[addr >> 13]`) with R/O code
    slot write protection and unmapped read/write fault trapping.
  - Direct `SWI2` (`$10 $3F <func>`) ARM syscall seam without touching
    guest `S` (plus optional `F$SSWI A=2` guest override).
  - Per-process `SWI`/`SWI3` user vectors (`F$SSWI`) with real `E=1`
    stacking + `RTI`, HD6309 `DIV0`/`ILL` and MC6809 `HCF` trapping, and
    `os9_vm_deliver_signal()` injecting genuine 12 B / 14 B `E=1` frames.
- **Host CTest (`-DPICO_OS9_HOST=ON`):** 6/6 passed (`0.01 s`) with
  `lwasm`-assembled 6809 and 6309 test binaries (`test_vm_6809`,
  `test_vm_6309`, `test_vm_trap` across `6809`, `6309-emu`, `6309-nat`).
- **RP2350B cross-build (`arm-none-eabi-gcc` 15.2.1):** zero warnings
  under `-std=c11 -Wall -Wextra -Werror`; hot interpreter functions and
  cycle tables placed in `.time_critical.os9_*` / `.data.os9_*` SRAM
  sections (`PICO_OS9_RAM_TIER=2`, `PICO_OS9_IDX_OUTLINE=ON`).

## M0: project scaffold, host build & PicoCalc hardware bring-up

2026-12-10. Verified on Pimoroni Pico Plus 2 W (RP2350B rev 2, flash ID
`7458DC82A89AAC12`, `pimoroni_pico_plus2_rp2350` target, 150 MHz, 1100 mV
explicit core rail) in a ClockworkPi PicoCalc carrier board with DS3231
RTC on `i2c0` (GP4/GP5).

- **Host build & CTest (`-DPICO_OS9_HOST=ON`):** compiled `src/core/`
  cleanly under AppleClang `-std=c11 -Wall -Wextra -Werror`; 3/3 tests
  passed (`test_skeleton`, `test_calendar`, `test_console_fb`).
- **RP2350B UF2 builds (Pico SDK 2.3.1, `arm-none-eabi-gcc` 15.2.1):**
  default Plus 2 (`text=61004, bss=15444`), Plus 2 W (`text=61020`),
  Debug UART1 (`text=60356`), and UART-off release (`text=58760`) all
  built cleanly with zero warnings.
- **Plus 2 QSPI PSRAM (8 MB, QMI CS1 / GP47):** `PASS`, 8,388,608 B,
  `bad=0`, 48.8 ms (`timing=0x60242202`, full XIP cache clean+invalidate).
- **Carrier SPI PSRAM (`APS6404L`, `CS=GP20, SCK=GP21, MOSI=GP2, MISO=GP3`):**
  settled `design.md` §8 #1. Chip ID `0D 5D 53 12 58 C9 D6 A7` (8 MB,
  density bits `010b`). Standard Mode 0 (`25 MHz`, `0x03`): `PASS`,
  `bad=0`, **1,922 KB/s write / 1,824 KB/s read**. High-speed fudge mode
  (`75 MHz`, `0x0B`): `PASS`, `bad=0`, **4,243 KB/s write / 3,481 KB/s read**.
- **Peripherals verified on board:** ST7365P 320×320 RGB565 LCD (`spi1`
  75 MHz DMA, crisp banner), STM32 southbridge (`i2c1` 10 kHz, 0 errors,
  battery 88% charging, keyboard echo verified), SDHC card + FatFs
  (`spi0` 25 MHz, 49 root entries), DS3231 RTC (`2026-12-10 21:13:59 UTC`),
  USB-C CH340C UART0 log (`/dev/cu.usbserial-110`), die temp ~22 °C,
  10 s heartbeat (`sb_err=0, kbd_ovf=0, log_drop=0, stack=[764/2048, 868/4096]`).
- **Not checked in M0:** modifier-chord decoding (`Ctrl+L` clear — southbridge
  reports `Ctrl` as a separate modifier event; deferred to M4 keyboard decoder).

## Pre-M0: design draft

2026-12-10.

- Carried over `docs/hardware-notes.md` and `docs/emulator-lessons.md`
  from `BlairLeduc/pico-coco3`.
- Authored `docs/design.md` and `AGENTS.md` establishing the hybrid ARM
  OS-9 Level 2 kernel + per-process 6809/6309 VM architecture, three-tier
  memory hierarchy (SRAM, Plus 2 8 MB QSPI PSRAM, PicoCalc carrier 8 MB
  SPI PSRAM `/r0`), dual SD storage (RBF `.dsk`/`.vhd` images + native
  FAT32 `/sd`), PicoCalc native + CoCo 3 `WindInt`/`GrfDrv` video modes,
  GPIO allocation, and milestones M0–M9.
- Pending owner review before starting M0.
