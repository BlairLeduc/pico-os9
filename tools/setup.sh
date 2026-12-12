#!/usr/bin/env bash
# setup.sh — get a checkout ready: say which tools are here, and fetch what
# the host tests need (the assembler, NitrOS-9's disks, XRoar).
#
#   tools/setup.sh            # fetch what is missing, then report
#   tools/setup.sh --check    # only report; exit 1 if something the tests need is missing
#
# Everything fetched is pinned and goes into this tree's gitignored out/,
# roms/ and reference/. Nothing is installed on the machine.
set -euo pipefail

check=0
case "${1:-}" in
    -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
    --check) check=1 ;;
    '') ;;
    *) echo "setup.sh: unexpected argument $1 (see --help)" >&2; exit 2 ;;
esac

root="$(cd "$(dirname "$0")/.." && pwd)"
tools="$root/tools"
have() { command -v "$1" >/dev/null 2>&1; }

if [ "$check" = 0 ]; then
    for t in cmake cc git curl python3; do
        have "$t" || { echo "setup.sh: $t is needed; install it first" >&2; exit 1; }
    done
    have lwasm || "$tools/fetch-lwtools.sh"
    "$tools/fetch-os9.sh"
    "$tools/fetch-xroar.sh"
    echo
fi

missing=0
row() { printf '  %-16s %s\n' "$1" "$2"; }
need() { row "$1" "MISSING: $2"; missing=1; }
want() { row "$1" "not found: $2"; }
# Nothing, and no failure, if the directory is not there.
newest() { { find "$1" -mindepth 1 -maxdepth 1 -type d 2>/dev/null || true; } | sort -V | tail -n 1; }

echo "Host tests (tools/test.sh):"
for t in cmake cc; do
    if have "$t"; then row "$t" "$(command -v "$t")"; else need "$t" "install it"; fi
done
if have lwasm; then row lwasm "$(command -v lwasm)"
elif [ -x "$root/out/lwtools/bin/lwasm" ]; then row lwasm "$root/out/lwtools/bin/lwasm"
else need lwasm "tools/fetch-lwtools.sh"; fi
if disks="$("$tools/fetch-os9.sh" --check)"; then
    row "NitrOS-9 disks" "$root/roms"
else
    need "NitrOS-9 disks" "tools/fetch-os9.sh"
    printf '%s\n' "$disks" | sed 's/^/      /'
fi
if [ -f "$root/reference/xroar/src/mc6809/mc6809.c" ]; then row XRoar "$root/reference/xroar"
else need XRoar "tools/fetch-xroar.sh"; fi

echo "Firmware (tools/build.sh):"
sdk="${PICO_SDK_PATH:-}"
if [ -z "$sdk" ] || [ ! -d "$sdk" ]; then sdk="$(newest "$HOME/.pico-sdk/sdk")"; fi
if [ -n "$sdk" ]; then row "Pico SDK" "$sdk"; else want "Pico SDK" "set PICO_SDK_PATH"; fi
gcc="$(command -v arm-none-eabi-gcc || newest "$HOME/.pico-sdk/toolchain")"
if [ -n "$gcc" ]; then row "Arm toolchain" "$gcc"; else want "Arm toolchain" "put arm-none-eabi-gcc on PATH"; fi

echo "Board (tools/board-run.sh):"
ocd="${OPENOCD:-$(command -v openocd || newest "$HOME/.pico-sdk/openocd")}"
if [ -n "$ocd" ]; then row OpenOCD "$ocd"; else want OpenOCD "the Raspberry Pi fork, or set OPENOCD"; fi
ports="$(find /dev -maxdepth 1 \( -name 'cu.usbserial-*' -o -name 'cu.usbmodem*' -o -name 'ttyACM*' -o -name 'ttyUSB*' \) 2>/dev/null | sort | tr '\n' ' ')"
if [ -n "$ports" ]; then row "serial ports" "$ports"; else want "serial ports" "connect the PicoCalc's USB-C or the Debug Probe"; fi

if [ "$missing" = 1 ]; then
    echo
    echo "setup.sh: not every host test can run as it should, and a skip is not a pass; run tools/setup.sh" >&2
    exit 1
fi
