#!/usr/bin/env bash
# board-run.sh — build, flash and log in one step: the device half of
# checking a change (AGENTS.md: "built" and "done" are different words).
#
#   tools/board-run.sh                # dev, the Plus 2, 60 s of log
#   tools/board-run.sh dev-w 120      # the Plus 2 W, 120 s
#   tools/board-run.sh uart1 0        # log through the Debug Probe, until Ctrl-C
#   tools/board-run.sh dev 60 -DPICO_OS9_BENCH_BOOT=ON
#
# Needs the Debug Probe on SWD, and the PicoCalc switched on; a dev build
# logs through the PicoCalc's USB-C port. The capture starts before the
# flash, so the banner is in it. The log goes to out/board/. It passes if
# the board booted this build to the shell and reported no failure.
#
# This writes from the start of flash, over a UF2 Loader if the board has
# one; to keep it, copy the .uf2 on instead.
set -euo pipefail

case "${1:-}" in
    -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
esac
name="${1:-dev}"
secs="${2:-60}"
[ $# -lt 2 ] || shift
[ $# -lt 1 ] || shift
case "$name" in
    dev|dev-w) port=--usbc ;;
    uart1|uart1-w) port=--probe ;;
    *) echo "board-run.sh: $name has no log to read: dev, dev-w, uart1 or uart1-w" >&2; exit 2 ;;
esac
[[ "$secs" =~ ^[0-9]+$ ]] || { echo "board-run.sh: $secs is not a number of seconds" >&2; exit 2; }

root="$(cd "$(dirname "$0")/.." && pwd)"
dir="$("$root/tools/build.sh" --dir "$name")"
log="$root/out/board/$name-$(date +%Y%m%d-%H%M%S).log"

# A sleeping display wedges the Debug Probe (hardware-notes.md §2.7).
if command -v caffeinate >/dev/null 2>&1; then caffeinate -d -w $$ & fi

"$root/tools/build.sh" "$name" "$@"

# A little longer than asked, for the flash itself.
"$root/tools/uart-log.sh" "$port" "$((secs > 0 ? secs + 10 : 0))" "$log" &
logger=$!
trap 'kill "$logger" 2>/dev/null || true' EXIT
trap 'exit 130' INT TERM
sleep 1
kill -0 "$logger" 2>/dev/null || { echo "board-run.sh: no capture, so nothing was flashed" >&2; exit 1; }
"$root/tools/flash.sh" "$dir/pico-os9.elf"
echo "board-run.sh: logging"
wait "$logger" || true

exec "$root/tools/check-log.sh" "$log"
