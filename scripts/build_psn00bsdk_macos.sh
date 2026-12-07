#!/bin/bash
# Builds the PSn00bSDK 0.24 toolchain for this Mac into <out>/sdk:
# GNU Binutils + GCC (mipsel-none-elf, unmodified GNU sources, checksums
# verified), PSn00bSDK's host tools and mkpsxiso, plus the prebuilt MIPS
# libraries from the official release. Licenses: see THIRD_PARTY_NOTICES.md.
#
#   scripts/build_psn00bsdk_macos.sh <out>
#
# Takes a while (GCC). Nothing outside <out> is touched.
set -euo pipefail
out="$(mkdir -p "$1" && cd "$1" && pwd)"
work="$out/work"
sdk="$out/sdk"
jobs="-j$(sysctl -n hw.ncpu)"
export MAKEINFO=true
mkdir -p "$work/dl" "$work/src" "$work/sdkraw" "$work/b-binutils" "$work/b-gcc" "$work/b-tools" "$work/b-iso" "$sdk"

# --- fetch and verify
cd "$work/dl"
get() { [ -s "$(basename "$1")" ] || curl -fsSL --proto '=https' -o "$(basename "$1")" "$1"; }
get https://ftp.gnu.org/gnu/binutils/binutils-2.42.tar.xz
get https://ftp.gnu.org/gnu/gcc/gcc-12.3.0/gcc-12.3.0.tar.xz
get https://github.com/Lameguy64/PSn00bSDK/releases/download/v0.24/PSn00bSDK-0.24-Linux.zip
# Checksums come from a different host than the archives.
curl -fsSL --proto '=https' https://sourceware.org/pub/binutils/releases/sha512.sum -o binutils.sha512
curl -fsSL --proto '=https' https://gcc.gnu.org/pub/gcc/releases/gcc-12.3.0/sha512.sum -o gcc.sha512
grep -E '[ *]binutils-2\.42\.tar\.xz$' binutils.sha512 | shasum -a 512 -c -
grep -E '[ *]gcc-12\.3\.0\.tar\.xz$' gcc.sha512 | shasum -a 512 -c -
shasum -a 256 PSn00bSDK-0.24-Linux.zip

cd "$work/src"
[ -d binutils-2.42 ] || tar xf ../dl/binutils-2.42.tar.xz
[ -d gcc-12.3.0 ] || tar xf ../dl/gcc-12.3.0.tar.xz
# GMP, MPFR, MPC: verified against the SHA-512 list shipped inside GCC.
(cd gcc-12.3.0 && ./contrib/download_prerequisites --no-isl)
[ -d PSn00bSDK ] || git clone -q --depth 1 --branch v0.24 --recurse-submodules --shallow-submodules \
    https://github.com/Lameguy64/PSn00bSDK.git
(cd "$work/sdkraw" && unzip -qo ../dl/PSn00bSDK-0.24-Linux.zip)

# --- binutils
if [ ! -x "$sdk/bin/mipsel-none-elf-ld" ]; then
    cd "$work/b-binutils"
    ../src/binutils-2.42/configure --prefix="$sdk" --target=mipsel-none-elf --disable-nls \
        --disable-werror --disable-gprofng --disable-gdb --without-zstd --with-system-zlib >/dev/null
    make $jobs MAKEINFO=true >/dev/null
    make install MAKEINFO=true >/dev/null
fi
echo "binutils ok"

# --- gcc (C and LTO only, soft float, MIPS I)
export PATH="$sdk/bin:$PATH"
if [ ! -x "$sdk/bin/mipsel-none-elf-gcc" ]; then
    cd "$work/b-gcc"
    # GCC 12 redefines <ctype.h> names; load libc++'s <locale> first.
    cxx="-O2 -w -include locale"
    ../src/gcc-12.3.0/configure --prefix="$sdk" --target=mipsel-none-elf --enable-languages=c,lto \
        --without-headers --with-newlib --disable-nls --disable-shared --disable-threads --disable-libssp \
        --disable-libquadmath --disable-libgomp --disable-libatomic --disable-libstdcxx \
        --disable-multilib --with-float=soft --with-arch=mips1 --without-isl --without-zstd \
        --with-system-zlib --with-gnu-as --with-gnu-ld --disable-bootstrap >/dev/null
    make $jobs configure-gcc MAKEINFO=true >/dev/null
    make $jobs all-gcc MAKEINFO=true CXXFLAGS="$cxx" CXXFLAGS_FOR_BUILD="$cxx" >/dev/null
    make $jobs all-target-libgcc MAKEINFO=true >/dev/null
    make all-lto-plugin >/dev/null
    make install-gcc install-lto-plugin install-target-libgcc MAKEINFO=true >/dev/null
fi
echo "gcc ok"

# --- PSn00bSDK host tools (elf2x, ...) and mkpsxiso
# lzp/compress.c uses malloc without <stdlib.h>, an error in current Clang.
cmake -S "$work/src/PSn00bSDK/tools" -B "$work/b-tools" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_FLAGS="-include stdlib.h" \
    -DCMAKE_INSTALL_PREFIX="$sdk" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 >/dev/null
cmake --build "$work/b-tools" >/dev/null
cmake --install "$work/b-tools" >/dev/null
# mkpsxiso uses the Linux *64 file APIs; map them to macOS's 64-bit ones.
cmake -S "$work/src/PSn00bSDK/tools/mkpsxiso" -B "$work/b-iso" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_CXX_FLAGS=-Dstat64=stat -D_stat64=stat -Dfopen64=fopen -Dfseeko64=fseeko -Dftello64=ftello -Doff64_t=off_t -Dst_mtim=st_mtimespec -Dst_atim=st_atimespec" \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 >/dev/null
cmake --build "$work/b-iso" >/dev/null
for t in mkpsxiso dumpsxiso; do
    [ -x "$work/b-iso/bin_nix/$t" ] && cp "$work/b-iso/bin_nix/$t" "$sdk/bin/" || true
    [ -x "$work/b-iso/$t" ] && cp "$work/b-iso/$t" "$sdk/bin/" || true
done
echo "tools ok"

# --- MIPS libraries, headers and CMake scripts from the official release
raw="$work/sdkraw/PSn00bSDK-0.24-Linux"
mkdir -p "$sdk/lib" "$sdk/include" "$sdk/share"
rm -rf "$sdk/lib/libpsn00b" "$sdk/include/libpsn00b" "$sdk/share/psn00bsdk"
cp -R "$raw/lib/libpsn00b" "$sdk/lib/"
cp -R "$raw/include/libpsn00b" "$sdk/include/"
cp -R "$raw/share/psn00bsdk" "$sdk/share/"

# --- license texts
mkdir -p "$sdk/licenses"
cp "$work/src/PSn00bSDK/LICENSE.md" "$sdk/licenses/PSn00bSDK-LICENSE.md"
cp "$work/src/gcc-12.3.0/COPYING3" "$sdk/licenses/GCC-COPYING3"
cp "$work/src/gcc-12.3.0/COPYING.RUNTIME" "$sdk/licenses/GCC-COPYING.RUNTIME"
cp "$work/src/binutils-2.42/COPYING3" "$sdk/licenses/Binutils-COPYING3"
cp "$work/src/PSn00bSDK/tools/mkpsxiso/LICENSE.md" "$sdk/licenses/mkpsxiso-LICENSE.md"
cat > "$sdk/SOURCES.txt" <<SRC
PSn00bSDK 0.24 for macOS $(uname -m), built by Mipsync scripts/build_psn00bsdk_macos.sh
GNU Binutils 2.42: https://ftp.gnu.org/gnu/binutils/binutils-2.42.tar.xz (unmodified)
GCC 12.3.0: https://ftp.gnu.org/gnu/gcc/gcc-12.3.0/gcc-12.3.0.tar.xz (unmodified)
PSn00bSDK: https://github.com/Lameguy64/PSn00bSDK/tree/v0.24 (unmodified)
SRC
test -f "$sdk/lib/libpsn00b/cmake/sdk.cmake"
echo "PSn00bSDK ready: $sdk"
