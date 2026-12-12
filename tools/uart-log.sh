#!/usr/bin/env bash
# uart-log.sh — capture the board's serial output to a file (hardware-
# notes.md §2.7).
#
#   tools/uart-log.sh 60 out/run.log            # 60 s, then stop
#   tools/uart-log.sh 0  out/run.log            # until Ctrl-C
#   tools/uart-log.sh --probe 60 out/run.log    # the Debug Probe's port
#   UART_DEV=/dev/cu.usbmodem1234 tools/uart-log.sh 60 out/run.log
#
# 115200 8-N-1. The port is found, not hard-coded: the PicoCalc's USB-C
# (--usbc, the dev builds' log), or the Debug Probe (--probe, the uart1
# builds'). With neither named, the USB-C port if it is there.
set -euo pipefail

port=any
while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
        --usbc) port=usbc; shift ;;
        --probe) port=probe; shift ;;
        -*) echo "uart-log.sh: unknown option $1 (see --help)" >&2; exit 2 ;;
        *) break ;;
    esac
done
if [ $# -ne 2 ] || ! [[ "$1" =~ ^[0-9]+$ ]]; then
    echo "usage: uart-log.sh [--usbc|--probe] SECONDS OUTFILE (see --help)" >&2
    exit 2
fi
secs="$1"
out="$2"

dev="${UART_DEV:-}"
if [ -z "$dev" ]; then
    shopt -s nullglob
    usbc=(/dev/cu.usbserial-* /dev/ttyUSB*)       # the PicoCalc's CH340C
    probe=(/dev/cu.usbmodem* /dev/ttyACM*)
    if [ "$port" = any ]; then
        if [ ${#usbc[@]} -gt 0 ]; then port=usbc; else port=probe; fi
    fi
    if [ "$port" = usbc ]; then cands=(${usbc[@]+"${usbc[@]}"}); else cands=(${probe[@]+"${probe[@]}"}); fi
    if [ ${#cands[@]} -ne 1 ]; then
        echo "uart-log.sh: ${#cands[@]} $port ports (${cands[*]:-none}); connect one, or set UART_DEV" >&2
        exit 1
    fi
    dev="${cands[0]}"
fi

# Two readers split the byte stream between them, and both logs come out
# scrambled, so refuse rather than race a leftover capture.
if command -v lsof >/dev/null 2>&1 && lsof "$dev" >/dev/null 2>&1; then
    echo "uart-log.sh: $dev is already open:" >&2
    lsof "$dev" >&2
    exit 1
fi

# The port is held open while the rate is set and while reading, so the
# adapter cannot go back to its defaults in between.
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
trap 'kill "$reader" 2>/dev/null || true; wait "$reader" 2>/dev/null || true; exec 3<&-' EXIT
trap 'exit 130' INT TERM

echo "uart-log.sh: $dev -> $out (${secs}s; 0 = until interrupted)" >&2
if [ "$secs" -gt 0 ]; then
    sleep "$secs"
else
    wait "$reader"
fi
