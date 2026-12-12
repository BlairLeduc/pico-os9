#!/usr/bin/env bash
# test.sh — build src/core/ for this machine and run its tests, as CI does.
#
#   tools/test.sh                 # everything; a skip is reported, not failed
#   tools/test.sh fm_rbf          # only the tests whose name matches
#   tools/test.sh --strict        # a skip is a failure (CI)
#   tools/test.sh --sanitize      # under ASan and UBSan, in build/host-san
#
# Run tools/setup.sh once first, or tests skip for want of their inputs.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
dir="$root/build/host"
strict=0
filter=
extra=()
while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
        --strict) strict=1 ;;
        --sanitize)
            dir="$root/build/host-san"
            extra=("-DCMAKE_C_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer") ;;
        -*) echo "test.sh: unknown option $1 (see --help)" >&2; exit 2 ;;
        *) [ -z "$filter" ] || { echo "test.sh: one name at a time" >&2; exit 2; }
           filter="$1" ;;
    esac
    shift
done

# The tests boot these disks as released; one written to since is another.
if disks="$("$root/tools/fetch-os9.sh" --check)"; then :; elif grep altered <<<"$disks" >&2; then
    echo "test.sh: a disk in roms/ is not as released; tools/setup.sh puts it back" >&2
    [ "$strict" = 0 ] || exit 1
fi

# Configured every time: it takes a second, and it is what finds an
# assembler or an XRoar fetched since.
mkdir -p "$dir"
cmake -S "$root" -B "$dir" -DPICO_OS9_HOST=ON -DCMAKE_BUILD_TYPE=Debug \
    ${extra[@]+"${extra[@]}"} >"$dir/configure.log" || { cat "$dir/configure.log" >&2; exit 1; }
cmake --build "$dir" -j 8 >"$dir/build.log" 2>&1 || {
    grep -E -A 8 'error|warning' "$dir/build.log" >&2 || cat "$dir/build.log" >&2
    exit 1
}

log="$dir/ctest.log"
ctest --test-dir "$dir" --output-on-failure --no-tests=error -j 8 \
    ${filter:+-R "$filter"} | tee "$log"

if grep -q '\*\*\*Skipped' "$log"; then
    echo
    echo "test.sh: the tests above marked Skipped did not run, and a skip is not a pass" >&2
    echo "test.sh: tools/setup.sh fetches what they need" >&2
    [ "$strict" = 0 ] || exit 1
fi
