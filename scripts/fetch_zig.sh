#!/bin/bash
# Downloads the Zig toolchain bundled with the editor for C scripts
# (MIT licensed) into third_party/.cache/zig and verifies its checksum.
set -euo pipefail
VERSION="${ZIG_VERSION:-0.17.1}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="${1:-$ROOT/third_party/.cache/zig}"
case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) TARGET=aarch64-macos ;;
    Darwin-x86_64) TARGET=x86_64-macos ;;
    Linux-x86_64) TARGET=x86_64-linux ;;
    Linux-aarch64) TARGET=aarch64-linux ;;
    *) echo "unsupported host $(uname -s)-$(uname -m)" >&2; exit 1 ;;
esac
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
curl -fsSL -o "$WORK/index.json" https://ziglang.org/download/index.json
read -r URL SHA < <(python3 -I -c "import json,sys;e=json.load(open(sys.argv[1]))[sys.argv[2]][sys.argv[3]];print(e['tarball'],e['shasum'])" \
    "$WORK/index.json" "$VERSION" "$TARGET")
curl -fsSL -o "$WORK/zig.tar.xz" "$URL"
echo "$SHA  $WORK/zig.tar.xz" | shasum -a 256 -c -
rm -rf "$DEST"
mkdir -p "$DEST"
tar -xJf "$WORK/zig.tar.xz" -C "$DEST" --strip-components 1
"$DEST/zig" version

# Scripts are only compiled for the machine the editor runs on: drop the C
# libraries and headers of other operating systems (about 160 MB).
case "$TARGET" in
    *-macos) KEEP='darwin|macos' ;;
    *-linux) KEEP='linux|glibc|musl' ;;
esac
rm -rf "$DEST/doc"
for dir in "$DEST"/lib/libc/*/ "$DEST"/lib/libc/include/*/; do
    name="$(basename "$dir")"
    [ "$name" = include ] && continue
    echo "$name" | grep -Eq "$KEEP" || rm -rf "$dir"
done
du -sh "$DEST"
