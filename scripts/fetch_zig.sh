#!/bin/bash
# Downloads the Zig toolchain bundled with the editor for C scripts
# (MIT licensed) into third_party/.cache/zig and verifies its checksum.
set -euo pipefail
VERSION="${ZIG_VERSION:-0.17.1}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="${1:-$ROOT/third_party/.cache/zig}"
case "${ZIG_TARGET:-}$(uname -s)-$(uname -m)" in
    *-windows*) TARGET="${ZIG_TARGET}" ;;
    MINGW*-x86_64|MSYS*-x86_64|CYGWIN*-x86_64) TARGET=x86_64-windows ;;
    Darwin-arm64) TARGET=aarch64-macos ;;
    Darwin-x86_64) TARGET=x86_64-macos ;;
    Linux-x86_64) TARGET=x86_64-linux ;;
    Linux-aarch64) TARGET=aarch64-linux ;;
    *) echo "unsupported host $(uname -s)-$(uname -m)" >&2; exit 1 ;;
esac
PY="$(command -v python3 || command -v python)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
curl -fsSL -o "$WORK/index.json" https://ziglang.org/download/index.json
read -r URL SHA < <("$PY" -I -c "import json,sys;e=json.load(open(sys.argv[1]))[sys.argv[2]][sys.argv[3]];print(e['tarball'],e['shasum'])" \
    "$WORK/index.json" "$VERSION" "$TARGET")
ARCHIVE="$WORK/$(basename "$URL")"
curl -fsSL -o "$ARCHIVE" "$URL"
"$PY" -I -c "import hashlib,sys;h=hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest();sys.exit(h!=sys.argv[2] and print('checksum mismatch') or 0)" "$ARCHIVE" "$SHA"
rm -rf "$DEST"
mkdir -p "$DEST"
case "$ARCHIVE" in
    *.zip)
        "$PY" -I -c "import zipfile,sys;zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" "$ARCHIVE" "$WORK/x"
        mv "$WORK"/x/*/* "$DEST"/ ;;
    *) tar -xJf "$ARCHIVE" -C "$DEST" --strip-components 1 ;;
esac
if [ -x "$DEST/zig" ]; then "$DEST/zig" version; else "$DEST/zig.exe" version; fi

# Scripts are only compiled for the machine the editor runs on: drop the C
# libraries and headers of other operating systems (about 160 MB).
case "$TARGET" in
    *-macos) KEEP='darwin|macos' ;;
    *-linux) KEEP='linux|glibc|musl' ;;
    *-windows) KEEP='mingw|windows' ;;
esac
rm -rf "$DEST/doc"
for dir in "$DEST"/lib/libc/*/ "$DEST"/lib/libc/include/*/; do
    name="$(basename "$dir")"
    [ "$name" = include ] && continue
    echo "$name" | grep -Eq "$KEEP" || rm -rf "$dir"
done
du -sh "$DEST"
