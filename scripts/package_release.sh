#!/bin/bash
# Packages a built editor (build/src) as the zip the Hub installs.
#
#   scripts/package_release.sh <build/src> <out.zip>
#
# Runs on macOS and in Git Bash on Windows. The build directory already holds
# the bundled parts the CMake build copies next to the editor: ps1_runtime/
# (emulator + OpenBIOS), ps1_sdk/ (macOS), toolchain/zig, resources/,
# templates/, skills/ and tools/.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$(cd "$1" && pwd)"
OUT="$2"
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) EXE=.exe ;; *) EXE= ;; esac

STAGE="$(mktemp -d)/editor"
mkdir -p "$STAGE"
trap 'rm -rf "$(dirname "$STAGE")"' EXIT

for bin in MipsyncEngine MipsyncPlayer mipsync; do
    test -f "$BUILD/$bin$EXE" || { echo "missing $BUILD/$bin$EXE" >&2; exit 1; }
    cp "$BUILD/$bin$EXE" "$STAGE/"
done
for dir in resources templates skills tools toolchain ps1_runtime ps1_sdk; do
    if [ -d "$BUILD/$dir" ]; then cp -R "$BUILD/$dir" "$STAGE/"; fi
done
for required in resources/scripting templates/ps1 toolchain/zig ps1_runtime/bios/openbios.bin ps1_runtime/emulator/MIPSYNC_BRIDGE; do
    test -e "$STAGE/$required" || { echo "missing $required in $BUILD" >&2; exit 1; }
done
cp "$ROOT/LICENSE" "$ROOT/LICENSE-MIT" "$ROOT/LICENSING.md" "$ROOT/THIRD_PARTY_NOTICES.md" "$STAGE/"

if [ -n "$EXE" ]; then
    # MinGW runtime DLLs the editor links against, from the compiler used.
    GCC_BIN="$(dirname "$(command -v gcc)")"
    for dll in libgcc_s_seh-1.dll libwinpthread-1.dll "libstdc++-6.dll"; do
        if [ -f "$GCC_BIN/$dll" ]; then cp "$GCC_BIN/$dll" "$STAGE/"; fi
    done
fi

rm -f "$OUT"
mkdir -p "$(dirname "$OUT")"
OUT="$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")"
if [ "$(uname -s)" = Darwin ]; then
    # ditto keeps the executable bits the Hub restores on install.
    (cd "$STAGE" && ditto -c -k --norsrc . "$OUT")
else
    PY="$(command -v python3 || command -v python)"
    "$PY" -I - "$STAGE" "$OUT" <<'PY'
import os, sys, zipfile
stage, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for base, dirs, files in os.walk(stage):
        dirs.sort()
        for name in sorted(files):
            path = os.path.join(base, name)
            z.write(path, os.path.relpath(path, stage).replace(os.sep, "/"))
PY
fi
ls -l "$OUT"
