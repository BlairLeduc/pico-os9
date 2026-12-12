#!/usr/bin/env bash
# check-log.sh — read a board's log: print the lines that matter, and fail
# unless it booted to the shell with nothing reported wrong.
#
#   tools/check-log.sh out/board/dev-20261212-101500.log
set -euo pipefail

log="${1:-}"
case "$log" in
    -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
esac
[ -f "$log" ] || { echo "check-log.sh: no log $log" >&2; exit 2; }

# The line starts noisy and has CRs; read it as text whatever is in it.
text="$(LC_ALL=C tr -d '\000\r' <"$log")"
find_lines() { printf '%s\n' "$text" | LC_ALL=C grep -aE "$1" || true; }

find_lines '^pico-os9 \(|build target|clocks  |psram|os9: booted|^bench:'
find_lines '^hb: ' | tail -n 1

bad="$(find_lines 'WARNING|FAIL|BOOT HALT|FAULT|failed|csum=BAD')"
echo
if [ -z "$(find_lines '^pico-os9 \(')" ]; then
    echo "check-log.sh: no banner in $log: is it the right port, and a build that logs?" >&2
    exit 1
fi
if [ -n "$bad" ]; then
    printf '%s\n' "$bad" >&2
    echo "check-log.sh: the board reported the above ($log)" >&2
    exit 1
fi
if [ -z "$(find_lines 'os9: booted')" ]; then
    echo "check-log.sh: started, but never reached the shell ($log)" >&2
    exit 1
fi
echo "check-log.sh: booted to the shell, nothing reported wrong ($log)"
