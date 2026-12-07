#!/bin/bash
# Stages the Windows PS1 runtime built from the Mipsync PCSX-Redux fork
# (https://github.com/KasaBranca/pcsx-redux, branch mipsync) into
# third_party/ps1_runtime, where the CMake build bundles it.
#
#   scripts/fetch_ps1_runtime_windows.sh <fork release tag>
#
# The fork's "Mipsync Windows emulator" workflow publishes the emulator zip;
# openbios.bin and its license are added to the same release from the macOS
# build of the fork (OpenBIOS does not depend on the host).
set -euo pipefail
TAG="$1"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BASE="https://github.com/KasaBranca/pcsx-redux/releases/download/$TAG"
OUT="$ROOT/third_party/ps1_runtime"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
get() { curl --fail --silent --show-error --location --retry 3 --proto '=https' "$BASE/$1" -o "$WORK/$1"; }
get mipsync-emulator-windows.zip
get openbios.bin
get LICENSE-OpenBIOS.txt
rm -rf "$OUT"
mkdir -p "$OUT/bios"
PY="$(command -v python3 || command -v python)"
"$PY" -I -c "import zipfile,sys;zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" "$WORK/mipsync-emulator-windows.zip" "$OUT"
cp "$WORK/openbios.bin" "$OUT/bios/"
cp "$WORK/LICENSE-OpenBIOS.txt" "$OUT/"
echo "Release: $TAG" >> "$OUT/BUILD.txt"
test -f "$OUT/emulator/pcsx-redux.exe"
test -f "$OUT/emulator/MIPSYNC_BRIDGE"
echo "PS1 runtime staged: $OUT"
