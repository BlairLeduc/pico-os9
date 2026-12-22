#!/usr/bin/env bash
# run-host.sh — boot NitrOS-9's shell in this terminal, on the host build.
#
#   tools/run-host.sh                   # the 6309 disk, with /r0
#   tools/run-host.sh --6809            # the 6809 disk
#   tools/run-host.sh --fresh           # start again from the released disk
#   tools/run-host.sh --disk my.dsk     # your own image, written to in place
#   tools/run-host.sh -- --sd ~/card    # the rest goes to pico-os9-host
#   tools/run-host.sh -- --ssp roms --wav out/ssp.wav   # /ssp, and what it says
#
# The released disks in roms/ are test fixtures, so this boots a copy, in
# out/host/, which keeps what you do to it. EX at the prompt leaves.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
cpu=6309
fresh=0
disk=
while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
        --6809) cpu=6809 ;;
        --6309) cpu=6309 ;;
        --fresh) fresh=1 ;;
        --disk) disk="${2:?run-host.sh: --disk needs a file}"; shift ;;
        --) shift; break ;;
        *) echo "run-host.sh: unknown argument $1 (see --help)" >&2; exit 2 ;;
    esac
    shift
done

dir="$root/build/host"
mkdir -p "$dir"
{ cmake -S "$root" -B "$dir" -DPICO_OS9_HOST=ON -DCMAKE_BUILD_TYPE=Debug &&
  cmake --build "$dir" -j 8 --target pico-os9-host; } >"$dir/run-host.log" 2>&1 ||
    { cat "$dir/run-host.log" >&2; exit 1; }

if [ -z "$disk" ]; then
    disk="$root/out/host/nitros9-$cpu.dsk"
    if [ "$fresh" = 1 ] || [ ! -f "$disk" ]; then
        "$root/tools/fetch-os9.sh"
        mkdir -p "$root/out/host"
        cp "$root/roms/nos9${cpu}l2v030300coco3_40d_1.dsk" "$disk"
    fi
    echo "run-host.sh: $disk (--fresh starts it again)"
fi
exec "$dir/pico-os9-host" "--$cpu" --r0 --h0 "$disk" "$@"
