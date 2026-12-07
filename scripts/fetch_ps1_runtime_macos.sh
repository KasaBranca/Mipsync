#!/bin/bash
# Stage the official Apple Silicon app bundle, its OpenBIOS and source notices.
set -euo pipefail

if [[ $# -ne 1 || $(uname -s) != Darwin ]]; then
    echo "Usage on macOS: $0 <runtime-directory>" >&2
    exit 2
fi

runtime_dir=$1
commit=749b070317991e9b386c6223156a73ae35542220
nugget_commit=7210b4da5121e82feb2c3c3fee8ae190ff8cf8ee
build=531
archive_url=https://distrib.app/storage/assets/8f4/705/52e/22f974a9456b62514421cb305bd5f5ddd6c5668420a8d78db5ec0a7/PCSX-Redux-749b0703-Arm.dmg
archive_sha256=91da90370e098171bde06cc1a2afdd954d10cb40f38a783ca363f0cb9188100b

mkdir -p "$(dirname "$runtime_dir")"
work=$(mktemp -d "$(dirname "$runtime_dir")/.pcsx-redux.XXXXXX")
mounted=0
cleanup() {
    if [[ $mounted == 1 ]]; then
        hdiutil detach "$work/mount" -quiet || return
    fi
    rm -rf "$work"
}
trap cleanup EXIT

download() {
    curl --fail --silent --show-error --location --retry 2 --proto '=https' "$1" -o "$2"
}

download "$archive_url" "$work/redux.dmg"
printf '%s  %s\n' "$archive_sha256" "$work/redux.dmg" | shasum -a 256 --check --status

mkdir "$work/mount"
hdiutil attach -readonly -nobrowse -quiet -mountpoint "$work/mount" "$work/redux.dmg"
mounted=1
app="$work/mount/PCSX-Redux.app"
executable="$app/Contents/MacOS/PCSX-Redux"
test -x "$executable"
test "$(lipo -archs "$executable")" = arm64
codesign --verify --strict "$app"

stage="$work/runtime"
mkdir -p "$stage/emulator" "$stage/bios"
ditto "$app" "$stage/emulator/PCSX-Redux.app"
cp "$app/Contents/Resources/share/pcsx-redux/resources/openbios.bin" "$stage/bios/"
download "https://raw.githubusercontent.com/pcsx-redux/pcsx-redux/$commit/LICENSE" "$stage/LICENSE-PCSX-Redux.txt"
download "https://raw.githubusercontent.com/pcsx-redux/nugget/$nugget_commit/LICENSE" "$stage/LICENSE-OpenBIOS.txt"
cat > "$stage/BUILD.txt" <<META
PCSX-Redux macOS arm64 build $build
Download: $archive_url
Source: https://github.com/pcsx-redux/pcsx-redux/tree/$commit
OpenBIOS source: https://github.com/pcsx-redux/nugget/tree/$nugget_commit/openbios
META

ditto "$stage" "$runtime_dir"
