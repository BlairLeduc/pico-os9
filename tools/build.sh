#!/usr/bin/env bash
# build.sh — build pico-os9 RP2350B firmware and report where the UF2 is.
#
#   tools/build.sh                                          # build/pico/pico-os9.uf2 (Plus 2)
#   tools/build.sh -DPICO_BOARD=pimoroni_pico_plus2_w_rp2350 build/pico-w
#   tools/build.sh -DPICO_OS9_DEBUG_UART1=ON build/pico-uart1
#   tools/build.sh -DPICO_OS9_UART=OFF build/pico-release
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
dir=
defs=()
while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help) sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        -D*) defs+=("$1"); shift ;;
        -*) echo "build.sh: unknown option $1" >&2; exit 2 ;;
        *) dir="$1"; shift ;;
    esac
done
dir="${dir:-$root/build/pico}"

newest() { ls -d "$1"/*/ 2>/dev/null | sort -V | tail -n1 | sed 's:/$::'; }

if [ -z "${PICO_SDK_PATH:-}" ] || [ ! -d "$PICO_SDK_PATH" ]; then
    PICO_SDK_PATH="$(newest "$HOME/.pico-sdk/sdk")"
fi
if [ -z "$PICO_SDK_PATH" ]; then
    echo "build.sh: no Pico SDK; install one or set PICO_SDK_PATH" >&2
    exit 1
fi
export PICO_SDK_PATH

if ! command -v arm-none-eabi-gcc >/dev/null 2>&1; then
    tc="$(newest "$HOME/.pico-sdk/toolchain")"
    if [ -z "$tc" ] || [ ! -x "$tc/bin/arm-none-eabi-gcc" ]; then
        echo "build.sh: arm-none-eabi-gcc not found; put it on PATH" >&2
        exit 1
    fi
    export PATH="$tc/bin:$PATH"
fi
toolchain="$(dirname "$(dirname "$(command -v arm-none-eabi-gcc)")")"

echo "build.sh: $PICO_SDK_PATH, $(basename "$toolchain") -> $dir"

cache="$dir/CMakeCache.txt"
fresh=()
if [ -f "$cache" ]; then
    cached() { sed -n "s/^$1:[A-Z]*=//p" "$cache"; }
    if [ "$(cached PICO_SDK_PATH)" != "$PICO_SDK_PATH" ] ||
       [ "$(cached CMAKE_C_COMPILER)" != "$toolchain/bin/arm-none-eabi-gcc" ]; then
        echo "build.sh: $dir was configured with another SDK or toolchain; reconfiguring"
        fresh=(--fresh)
        while IFS= read -r opt; do
            defs=("-D$opt" ${defs[@]+"${defs[@]}"})
        done < <(sed -n 's/^\(PICO_OS9_[A-Z0-9_]*\):[A-Z]*=/\1=/p' "$cache")
    fi
fi

if [ ! -f "$cache" ] || [ ${#fresh[@]} -gt 0 ] || [ ${#defs[@]} -gt 0 ]; then
    cmake ${fresh[@]+"${fresh[@]}"} -S "$root" -B "$dir" \
        -DPICO_BOARD=pimoroni_pico_plus2_rp2350 -DCMAKE_BUILD_TYPE=Release \
        -DPICO_SDK_PATH="$PICO_SDK_PATH" -DPICO_TOOLCHAIN_PATH="$toolchain" \
        ${defs[@]+"${defs[@]}"}
fi
cmake --build "$dir" -j

arm-none-eabi-size "$dir/pico-os9.elf"
echo "build.sh: $dir/pico-os9.uf2"
