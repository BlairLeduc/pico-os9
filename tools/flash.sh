#!/usr/bin/env bash
# flash.sh — program the firmware over SWD with a CMSIS-DAP Debug Probe
# (hardware-notes.md §2.7), verify it, and reset both cores into it.
#
#   tools/flash.sh                     # build/pico/pico-os9.elf
#   tools/flash.sh release-plus2w      # any variant of tools/build.sh, built
#   tools/flash.sh path/to/image.elf
#
# The PicoCalc must be switched on for the debug port to answer. SWD_KHZ
# overrides the 5 MHz. OpenOCD is the one on PATH, the newest under the Pico
# VS Code extension's ~/.pico-sdk, or OPENOCD; it must be the Raspberry Pi
# fork, which has target/rp2350.cfg.
#
# This writes from the start of flash, over a UF2 Loader if the board has
# one; to keep it, copy the .uf2 on instead.
set -euo pipefail

target=rp2350
image=
while [ $# -gt 0 ]; do
    case "$1" in
        --target) target="$2"; shift 2 ;;
        -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
        -*) echo "flash.sh: unknown option $1" >&2; exit 2 ;;
        *) image="$1"; shift ;;
    esac
done

root="$(cd "$(dirname "$0")/.." && pwd)"
case "${image:=dev}" in
    */*|*.elf) ;;
    *) image="$("$root/tools/build.sh" --dir "$image")/pico-os9.elf" || exit 2 ;;
esac
if [ ! -f "$image" ]; then
    echo "flash.sh: no image at $image — build it first (tools/build.sh)" >&2
    exit 1
fi

openocd="${OPENOCD:-}"
if [ -z "$openocd" ]; then
    if command -v openocd >/dev/null 2>&1; then
        openocd="$(command -v openocd)"
    else
        openocd="$( { find "$HOME/.pico-sdk/openocd" -mindepth 2 -maxdepth 2 -name openocd -type f 2>/dev/null || true; } | sort -V | tail -n 1)"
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
exec "$openocd" ${scripts[@]+"${scripts[@]}"} \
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
