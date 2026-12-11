#!/usr/bin/env bash
# flash.sh — program pico-os9 over SWD with a CMSIS-DAP Debug Probe
# (HW §2.7), verify, and reset both RP2350 cores cleanly together.
#
#   tools/flash.sh                     # build/pico/pico-os9.elf
#   tools/flash.sh path/to/image.elf
set -euo pipefail

target=rp2350
image=
while [ $# -gt 0 ]; do
    case "$1" in
        --target) target="$2"; shift 2 ;;
        -h|--help) sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        -*) echo "flash.sh: unknown option $1" >&2; exit 2 ;;
        *) image="$1"; shift ;;
    esac
done

root="$(cd "$(dirname "$0")/.." && pwd)"
image="${image:-$root/build/pico/pico-os9.elf}"
if [ ! -f "$image" ]; then
    echo "flash.sh: no image at $image — run tools/build.sh first" >&2
    exit 1
fi

openocd="${OPENOCD:-}"
if [ -z "$openocd" ]; then
    if command -v openocd >/dev/null 2>&1; then
        openocd="$(command -v openocd)"
    else
        openocd="$(ls -d "$HOME"/.pico-sdk/openocd/*/openocd 2>/dev/null | sort -V | tail -n1 || true)"
    fi
fi
if [ -z "$openocd" ] || [ ! -x "$openocd" ]; then
    echo "flash.sh: OpenOCD not found; install the Raspberry Pi fork or set OPENOCD" >&2
    exit 1
fi

scripts=()
if [ -d "$(dirname "$openocd")/scripts" ]; then
    scripts=(-s "$(dirname "$openocd")/scripts")
fi

echo "flash.sh: $(basename "$image") -> $target via $openocd"
# HW §2.7: reset both cores first (bringing Core 1 out of any active I2C
# transaction before timers pause) and assert DMA (bit 2) + PWM (bit 16) reset
# via RESETS_SET (preserved across SYSRESETREQ) so OpenOCD work-area writes
# never play garbled audio on the speaker.
exec "$openocd" "${scripts[@]}" \
    -f interface/cmsis-dap.cfg \
    -f "target/$target.cfg" \
    -c "adapter speed ${SWD_KHZ:-5000}" \
    -c "init" \
    -c "reset halt" \
    -c "mww 0x40022000 0x00010004" \
    -c "program \"$image\" verify" \
    -c "reset halt" \
    -c "resume" \
    -c "exit"
