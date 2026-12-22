# roms/

NitrOS-9's released disks, for the host tests. **Everything in here except
this file is gitignored**: they are not this project's to distribute.

`tools/setup.sh` fetches them, or `tools/fetch-os9.sh` alone, from
NitrOS-9 3.3.0's SourceForge release, and checks each by SHA-1. Without them
the tests that boot real NitrOS-9 skip, and a skip is not a pass.

| Disk | Size | SHA-1 |
|---|---:|---|
| `nos96809l2v030300coco3_40d_1.dsk` (6809 boot disk) | 368640 | `fb8e26c8d35be95d16c9ccdbe85424f460f2fdfa` |
| `nos96309l2v030300coco3_40d_1.dsk` (6309 boot disk) | 368640 | `be62f9049024c91f0a61f3ed187895c8541bb922` |
| `nos96809l2v030300coco3_80d.dsk` (6809, 80 tracks) | 737280 | `cb6f355eddf8e1736d4b4af8250da381bab3c630` |
| `nos96809l2v030300coco3_dw.dsk` (6809, DriveWire's: `telnet`) | 636160 | `278b821137b09c0df72f890f555fd3fe26e21921` |

**Do not boot one of these read/write.** The first command run on it changes
it, and the tests then run on something else. `tools/run-host.sh` boots a
copy in `out/host/`. A disk found altered is kept as `NAME.altered` when
the released one is put back.

## The Speech/Sound Cartridge's ROMs

For `/ssp` (`docs/design.md` §6.4), dumped by their owner from Tandy's 26-3144.
Nothing fetches them. `test_ssp_rom` is built only where both are here when
CMake configures, and is not run in CI.

| ROM | Size | CRC-32 | SHA-1 |
|---|---:|---|---|
| `pic-7040-510.bin` (its TMS7040's firmware) | 4096 | `a8e2eb98` | `7c17dcbc21757535ce0b3a9e1ce5ca61319d3606` |
| `sp0256-al2.bin` (its SP0256-AL2's speech) | 2048 | `b504ac15` | `e60fcb5fa16ff3f3b69d36c7a6e955744d3feafc` |

To hear them on a computer: `tools/run-host.sh -- --ssp roms --wav out/ssp.wav`.
