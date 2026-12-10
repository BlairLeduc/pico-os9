#!/usr/bin/env bash
# uart-log.sh — capture Debug Probe UART to a file (HW §2.7).
#
#   tools/uart-log.sh 15 out/m0.log
#   tools/uart-log.sh 0  out/m0.log       # until Ctrl-C
#   UART_DEV=/dev/cu.usbmodem102 tools/uart-log.sh 15 out/m0.log
set -euo pipefail

secs="${1:?usage: uart-log.sh SECONDS OUTFILE}"
out="${2:?usage: uart-log.sh SECONDS OUTFILE}"

dev="${UART_DEV:-}"
if [ -z "$dev" ]; then
    shopt -s nullglob
    cands=(/dev/cu.usbserial-* /dev/cu.usbmodem* /dev/ttyACM*)
    if [ ${#cands[@]} -gt 1 ]; then
        # Prefer PicoCalc USB-C CH340C (/dev/cu.usbserial-*) when both USB-C
        # and Debug Probe (/dev/cu.usbmodem*) are connected.
        usbc=(/dev/cu.usbserial-*)
        if [ ${#usbc[@]} -eq 1 ]; then
            cands=("${usbc[0]}")
        fi
    fi
    if [ ${#cands[@]} -ne 1 ]; then
        echo "uart-log.sh: found ${#cands[@]} candidate ports (${cands[*]:-none}); set UART_DEV" >&2
        exit 1
    fi
    dev="${cands[0]}"
fi

if command -v lsof >/dev/null 2>&1 && lsof "$dev" >/dev/null 2>&1; then
    echo "uart-log.sh: $dev is already open:" >&2
    lsof "$dev" >&2
    exit 1
fi

mkdir -p "$(dirname "$out")"
exec 3<"$dev"
if [ "$(uname)" = Darwin ]; then
    stty -f "$dev" 115200 raw -echo cs8 -cstopb -parenb clocal
else
    stty -F "$dev" 115200 raw -echo cs8 -cstopb -parenb clocal
fi

: >"$out"
cat <&3 >>"$out" &
reader=$!
trap 'kill "$reader" 2>/dev/null || true; wait "$reader" 2>/dev/null || true; exec 3<&-' EXIT INT TERM

echo "uart-log.sh: $dev -> $out (${secs}s; 0 = until interrupted)" >&2
if [ "$secs" -gt 0 ]; then
    sleep "$secs"
else
    wait "$reader"
fi
