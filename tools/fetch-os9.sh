#!/usr/bin/env bash
# fetch-os9.sh — fetch the official NitrOS-9 3.3.0 Level 2 disks the host
# tests boot into roms/, each checked by SHA-1. Never committed.
#
#   tools/fetch-os9.sh            # fetch what is missing or altered
#   tools/fetch-os9.sh --check    # only say; exit 1 if any is missing or altered
#
# A disk here must stay as released: one booted read/write is changed by
# the first command run on it, and the tests then run on something else.
# tools/run-host.sh boots a copy. An altered disk is kept beside the new one
# as NAME.altered. Downloads are kept in out/os9-dl/. From pico-coco3.
set -euo pipefail

check=0
case "${1:-}" in
    -h|--help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "$0"; exit 0 ;;
    --check) check=1 ;;
    '') ;;
    *) echo "fetch-os9.sh: unexpected argument $1 (see --help)" >&2; exit 2 ;;
esac

root="$(cd "$(dirname "$0")/.." && pwd)"
dir="$root/roms"
dl="$root/out/os9-dl"

# SHA-1, the zip the disk is in, the disk. roms/README.md has the same table.
disks="\
fb8e26c8d35be95d16c9ccdbe85424f460f2fdfa nos96809l2v030300coco3.zip nos96809l2v030300coco3_40d_1.dsk
be62f9049024c91f0a61f3ed187895c8541bb922 nos96309l2v030300coco3.zip nos96309l2v030300coco3_40d_1.dsk
cb6f355eddf8e1736d4b4af8250da381bab3c630 nos96809l2v030300coco3.zip nos96809l2v030300coco3_80d.dsk
278b821137b09c0df72f890f555fd3fe26e21921 nos96809l2v030300coco3.zip nos96809l2v030300coco3_dw.dsk"

sha1() { (shasum "$1" 2>/dev/null || sha1sum "$1") | cut -d' ' -f1; }

bad=0
while read -r want zip disk; do
    file="$dir/$disk"
    state=missing
    if [ -f "$file" ]; then
        state=altered
        [ "$(sha1 "$file")" != "$want" ] || state=ok
    fi
    if [ "$state" = ok ] || [ "$check" = 1 ]; then
        echo "$disk: $state"
        [ "$state" = ok ] || bad=1
        continue
    fi

    mkdir -p "$dl" "$dir"
    if [ ! -s "$dl/$zip" ]; then
        echo "fetching $zip"
        curl -fsSL --retry 3 -o "$dl/$zip.part" \
            "https://downloads.sourceforge.net/project/nitros9/releases/v3.3.0/$zip"
        mv "$dl/$zip.part" "$dl/$zip"
    fi
    # Only the named member is read, and only to this name.
    python3 -I - "$dl/$zip" "$disk" "$file.part" <<'PY'
import os, sys, zipfile
archive, member, out = sys.argv[1:]
with zipfile.ZipFile(archive) as z:
    names = [n for n in z.namelist() if os.path.basename(n) == member]
    if not names:
        sys.exit(f"{archive}: no {member}")
    with open(out, "wb") as f:
        f.write(z.read(names[0]))
PY
    got="$(sha1 "$file.part")"
    if [ "$got" != "$want" ]; then
        echo "fetch-os9.sh: $disk in $dl/$zip has SHA-1 $got, want $want" >&2
        echo "fetch-os9.sh: delete that zip to download it again" >&2
        bad=1
        continue
    fi
    if [ "$state" = altered ]; then
        mv "$file" "$file.altered"
        echo "$disk: was altered; that copy is now $disk.altered"
    fi
    mv "$file.part" "$file"
    echo "$disk: fetched"
done <<<"$disks"
exit "$bad"
