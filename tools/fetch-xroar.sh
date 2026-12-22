#!/usr/bin/env bash
# fetch-xroar.sh — check XRoar out at the pinned release into reference/,
# for the CPU oracles (test/host/test_mc6809_oracle.c) and the artifact
# colours' (test_artifact_oracle.c). No source of XRoar's is copied into this
# tree: reference/ is gitignored, and CMake compiles XRoar's CPU and its
# renderer from there into those tests alone.
#
#   tools/fetch-xroar.sh
#
# The upstream server speaks only git's dumb HTTP protocol, so the clone is
# whole, not shallow (about 15 s). XROAR_UPSTREAM names another clone where
# that server cannot be reached: the commit is pinned and checked below, so
# a mirror serves as well. From pico-coco3's tools/trace/build-xroar.sh.
set -euo pipefail

case "${1:-}" in
    -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
    '') ;;
    *) echo "fetch-xroar.sh: unexpected argument $1 (see --help)" >&2; exit 2 ;;
esac

upstream="${XROAR_UPSTREAM:-https://www.6809.org.uk/git/xroar.git}"
tag=1.13
pinned=af501b71ed4959fb1968250d6a6fa7778347955a

root="$(cd "$(dirname "$0")/.." && pwd)"
src="$root/reference/xroar"

# A clone cut short leaves no directory of this name behind.
if [ ! -d "$src/.git" ]; then
    mkdir -p "$root/reference"
    rm -rf "$src.part"
    git clone -q "$upstream" "$src.part"
    mv "$src.part" "$src"
fi
if [ "$(git -C "$src" rev-parse HEAD)" != "$pinned" ]; then
    git -C "$src" cat-file -e "$pinned^{commit}" 2>/dev/null || git -C "$src" fetch -q --tags origin
    git -C "$src" checkout -q "$pinned"
fi
echo "fetch-xroar.sh: $src at $tag ($pinned)"
