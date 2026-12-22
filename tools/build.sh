#!/usr/bin/env bash
# build.sh — build the firmware, and say where the .uf2 is.
#
#   tools/build.sh                  # dev: Plus 2, boot log on the USB-C port
#   tools/build.sh dev-w            # the same for the Plus 2 W
#   tools/build.sh release          # what ships: both boards, no boot log
#   tools/build.sh all              # every variant below (CI)
#   tools/build.sh dev -DPICO_OS9_BENCH_BOOT=ON
#   tools/build.sh dev-w -DPICO_OS9_CLK_MHZ=300 build/w-300
#
# Variant         Board      Boot log              Built in
# dev             Plus 2     UART0, USB-C port     build/pico
# dev-w           Plus 2 W   UART0, USB-C port     build/pico-w
# uart1           Plus 2     UART1, Debug Probe    build/pico-uart1
# uart1-w         Plus 2 W   UART1, Debug Probe    build/pico-w-uart1
# release-plus2   Plus 2     none                  build/release-plus2
# release-plus2w  Plus 2 W   none                  build/release-plus2w
#
# The uart1 builds leave out the DS3231, which shares GP4/GP5 (design.md
# §3.2). -D options go to CMake, and a name with a / in it is the directory
# to build in: give each set of options its own (hardware-notes.md §9.8).
#
# The Pico SDK and Arm toolchain are PICO_SDK_PATH and the one on PATH, or
# the newest under the Pico VS Code extension's ~/.pico-sdk. VERBOSE=1
# shows the build's own output. `--dir VARIANT` only prints its directory.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
die() { echo "build.sh: $*" >&2; exit 1; }
usage() { awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; }

# Sets vdir and vdefs.
variant() {
    local board=pimoroni_pico_plus2_rp2350 uart=ON uart1=OFF wifi=ON
    case "$1" in
        dev)            vdir=build/pico ;;
        dev-w)          vdir=build/pico-w ;;
        uart1)          vdir=build/pico-uart1; uart1=ON ;;
        uart1-w)        vdir=build/pico-w-uart1; uart1=ON ;;
        release-plus2)  vdir=build/release-plus2; uart=OFF ;;
        release-plus2w) vdir=build/release-plus2w; uart=OFF; wifi=OFF ;;
        *) return 1 ;;
    esac
    case "$1" in *-w|*plus2w) board=pimoroni_pico_plus2_w_rp2350 ;; esac
    vdir="$root/$vdir"
    vdefs=("-DPICO_BOARD=$board" "-DPICO_OS9_UART=$uart" "-DPICO_OS9_DEBUG_UART1=$uart1"
           "-DPICO_OS9_WIFI=$wifi")
}

names=()
defs=()
dir=
while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help) usage; exit 0 ;;
        --dir) variant "${2:-}" || die "no variant '${2:-}' (see --help)"; echo "$vdir"; exit 0 ;;
        -D?*) defs+=("$1") ;;
        -*) die "unknown option $1 (see --help)" ;;
        release) names+=(release-plus2 release-plus2w) ;;
        all) names+=(dev dev-w uart1 uart1-w release-plus2 release-plus2w) ;;
        */*) [ -z "$dir" ] || die "two directories: $dir and $1"; dir="$1" ;;
        *) variant "$1" || die "no variant $1 (see --help; a directory has a / in it)"; names+=("$1") ;;
    esac
    shift
done
if [ -n "$dir" ] && [ ${#names[@]} -gt 1 ]; then die "one directory for ${#names[@]} variants"; fi

# Nothing, and no failure, if the directory is not there.
newest() { { find "$1" -mindepth 1 -maxdepth 1 -type d 2>/dev/null || true; } | sort -V | tail -n 1; }

if [ -z "${PICO_SDK_PATH:-}" ] || [ ! -d "$PICO_SDK_PATH" ]; then
    PICO_SDK_PATH="$(newest "$HOME/.pico-sdk/sdk")"
fi
[ -n "$PICO_SDK_PATH" ] || die "no Pico SDK; install one or set PICO_SDK_PATH"
export PICO_SDK_PATH
if ! command -v arm-none-eabi-gcc >/dev/null 2>&1; then
    tc="$(newest "$HOME/.pico-sdk/toolchain")"
    [ -x "$tc/bin/arm-none-eabi-gcc" ] || die "arm-none-eabi-gcc not found; put it on PATH"
    export PATH="$tc/bin:$PATH"
fi
toolchain="$(dirname "$(dirname "$(command -v arm-none-eabi-gcc)")")"
echo "build.sh: SDK $PICO_SDK_PATH, toolchain $toolchain"

# Run a step, its output to the directory's log, shown if it fails.
step() {
    if [ -n "${VERBOSE:-}" ]; then "$@"; return; fi
    "$@" >>"$log" 2>&1 && return
    grep -E -A 8 '(error|warning|Error)[: ]' "$log" >&2 || tail -n 40 "$log" >&2
    die "failed; all of it is in $log"
}

# build DIR DEFS...
build() {
    local out="$1" cache="$1/CMakeCache.txt" opt; shift
    local opts=("$@") fresh=()
    mkdir -p "$out"
    log="$out/build.log"
    : >"$log"
    if [ -f "$cache" ]; then
        cached() { sed -n "s/^$1:[A-Z]*=//p" "$cache"; }
        if [ "$(cached PICO_SDK_PATH)" != "$PICO_SDK_PATH" ] ||
           [ "$(cached CMAKE_C_COMPILER)" != "$toolchain/bin/arm-none-eabi-gcc" ]; then
            # CMake keeps a cache's SDK and compiler: start it afresh, with
            # the board and options it had, then this run's.
            echo "build.sh: $out was configured with another SDK or toolchain; reconfiguring"
            fresh=(--fresh)
            opts=()
            while IFS= read -r opt; do opts+=("-D$opt"); done < <(
                sed -n -E 's/^(PICO_BOARD|PICO_OS9_[A-Z0-9_]*):(STRING|BOOL)=/\1=/p' "$cache")
            opts+=("$@")
        fi
    fi
    step cmake ${fresh[@]+"${fresh[@]}"} -S "$root" -B "$out" -DCMAKE_BUILD_TYPE=Release \
        -DPICO_SDK_PATH="$PICO_SDK_PATH" -DPICO_TOOLCHAIN_PATH="$toolchain" \
        ${opts[@]+"${opts[@]}"}
    step cmake --build "$out" -j 8
    arm-none-eabi-size "$out/pico-os9.elf" | awk 'NR == 2 { printf "  flash %d B, RAM %d B\n", $1 + $2, $2 + $3 }'
    echo "  $out/pico-os9.uf2"
}

if [ ${#names[@]} -eq 0 ]; then
    if [ -n "$dir" ]; then
        # A directory alone: the board and options it was configured with, or
        # dev's if it is new.
        case "$dir" in /*) ;; *) dir="$PWD/$dir" ;; esac
        vdefs=()
        [ -f "$dir/CMakeCache.txt" ] || variant dev
        echo "build.sh: $dir"
        build "$dir" ${vdefs[@]+"${vdefs[@]}"} ${defs[@]+"${defs[@]}"}
        exit 0
    fi
    names=(dev)
fi
for name in "${names[@]}"; do
    variant "$name"
    if [ -n "$dir" ]; then case "$dir" in /*) vdir="$dir" ;; *) vdir="$PWD/$dir" ;; esac; fi
    echo "build.sh: $name"
    build "$vdir" "${vdefs[@]}" ${defs[@]+"${defs[@]}"}
done
