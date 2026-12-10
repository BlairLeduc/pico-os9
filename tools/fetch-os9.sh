#!/bin/sh
# Fetch official NitrOS-9 3.3.0 Level 2 disks (6809 and 6309) into roms/
# verified by SHA-1 (design.md §7 M3, AGENTS.md; adapted from pico-coco3).
#
#   tools/fetch-os9.sh [dir]        # default: roms/
#
# Downloads are cached in out/os9-dl/ and never committed to git.
set -eu

root="$(cd "$(dirname "$0")/.." && pwd)"
dir="${1:-$root/roms}"
dl="$root/out/os9-dl"
mkdir -p "$dir" "$dl"

get() {
    [ -s "$dl/$1" ] && return 0
    echo "Fetching $1 ..."
    curl -sSLf -o "$dl/$1.part" \
        "https://downloads.sourceforge.net/project/nitros9/releases/v3.3.0/$1" &&
        mv "$dl/$1.part" "$dl/$1"
    sleep 1
}

get nos96809l2v030300coco3.zip
get nos96309l2v030300coco3.zip

py="$(mktemp "${TMPDIR:-/tmp}/fetch-os9.XXXXXX")"
trap 'rm -f "$py"' EXIT
cat >"$py" <<'EOF'
import hashlib, os, sys, zipfile

dl, out = sys.argv[1], sys.argv[2]
want = {
    ("nos96809l2v030300coco3.zip", "nos96809l2v030300coco3_40d_1.dsk"):
        "fb8e26c8d35be95d16c9ccdbe85424f460f2fdfa",
    ("nos96309l2v030300coco3.zip", "nos96309l2v030300coco3_40d_1.dsk"):
        "be62f9049024c91f0a61f3ed187895c8541bb922",
    ("nos96809l2v030300coco3.zip", "nos96809l2v030300coco3_80d.dsk"):
        "cb6f355eddf8e1736d4b4af8250da381bab3c630",
}

bad = 0
for (zname, member), sha in want.items():
    z = zipfile.ZipFile(os.path.join(dl, zname))
    names = [n for n in z.namelist() if os.path.basename(n) == member]
    if not names:
        print(f"{zname}: missing {member}", file=sys.stderr)
        bad += 1
        continue
    data = z.read(names[0])
    got = hashlib.sha1(data).hexdigest()
    if got != sha:
        print(f"{member}: sha1 {got}, want {sha}", file=sys.stderr)
        bad += 1
        continue
    with open(os.path.join(out, member), "wb") as f:
        f.write(data)
    print(f"{member}: ok ({len(data)} bytes)")

sys.exit(1 if bad else 0)
EOF
python3 -I "$py" "$dl" "$dir"
