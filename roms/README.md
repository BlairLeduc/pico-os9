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

**Do not boot one of these read/write.** The first command run on it changes
it, and the tests then run on something else. `tools/run-host.sh` boots a
copy in `out/host/`. A disk found altered is kept as `NAME.altered` when
the released one is put back.
