#!/bin/sh
# check_core.sh — the core's two rules (AGENTS.md): src/core/ includes no
# Pico SDK header, and never allocates. Run by CTest as check_core.
#
#   check_core.sh SRC_CORE NM LIBRARY
set -eu

src="$1"; nm="$2"; lib="$3"
bad=0

if grep -nE '^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"](pico|hardware|boot|tusb|cyw43)[/_.]' "$src"/*.[ch]; then
    echo "check_core: an SDK header in src/core/ (above)" >&2
    bad=1
fi

# Every object's undefined symbols; Mach-O puts a _ before each.
syms="$("$nm" -u "$lib")"
case "$syms" in
    *memcpy*|*memset*) ;;
    *) echo "check_core: $nm listed no symbols for $lib" >&2; exit 1 ;;
esac
if printf '%s\n' "$syms" | grep -E '(^|[[:space:]])_?(malloc|calloc|realloc|free|strdup)$'; then
    echo "check_core: src/core/ allocates (above)" >&2
    bad=1
fi
[ "$bad" = 0 ] && echo ok
exit "$bad"
