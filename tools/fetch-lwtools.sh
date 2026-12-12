#!/usr/bin/env bash
# fetch-lwtools.sh — build lwasm, the 6809/6309 assembler the host tests
# need, into out/lwtools/bin, where CMake looks after PATH. Nothing is
# installed outside this tree.
#
#   tools/fetch-lwtools.sh
#
# The release is pinned by SHA-256: 4.24, whose sum Homebrew's formula
# records too. Not 4.25, whose tarball changed after its release; Homebrew
# deprecated its formula for that on 2026-09-18.
set -euo pipefail

case "${1:-}" in
    -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
    '') ;;
    *) echo "fetch-lwtools.sh: unexpected argument $1 (see --help)" >&2; exit 2 ;;
esac

version=4.24
sha256=b38a2baad15c017bb7cd8144218e7af61abccf21fd25f7b1a35e6529acd7b3dd

root="$(cd "$(dirname "$0")/.." && pwd)"
dest="$root/out/lwtools"
if [ -x "$dest/bin/lwasm" ]; then
    echo "fetch-lwtools.sh: $("$dest/bin/lwasm" --version | head -n 1) in $dest/bin"
    exit 0
fi

work="$(mktemp -d "${TMPDIR:-/tmp}/lwtools.XXXXXX")"
trap 'rm -rf "${work:?}"' EXIT
tarball="$work/lwtools.tar.gz"
curl -fsSL --retry 3 -o "$tarball" \
    "https://www.lwtools.ca/releases/lwtools/lwtools-$version.tar.gz"
got="$( (shasum -a 256 "$tarball" 2>/dev/null || sha256sum "$tarball") | cut -d' ' -f1)"
if [ "$got" != "$sha256" ]; then
    echo "fetch-lwtools.sh: lwtools-$version.tar.gz has SHA-256 $got, want $sha256" >&2
    exit 1
fi
tar -xzf "$tarball" -C "$work"
if ! make -C "$work/lwtools-$version" lwasm >"$work/make.log" 2>&1; then
    tail -n 20 "$work/make.log" >&2
    exit 1
fi
mkdir -p "$dest/bin"
cp "$work/lwtools-$version/lwasm/lwasm" "$dest/bin/lwasm"
echo "fetch-lwtools.sh: built $("$dest/bin/lwasm" --version | head -n 1) in $dest/bin"
