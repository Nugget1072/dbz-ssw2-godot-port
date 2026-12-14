#!/bin/bash
# Builds melonds_headless.dll: the unmodified melonDS 1.1 core (tag 1.1 of https://github.com/melonDS-emu/melonDS)
# + the C API in melonds_headless.cpp, for the frame-exact reference captures (mh.py). Run from Git Bash on Windows
# with the toolchain in tools/ (llvm-mingw, CMake, Ninja; the same as native/build.sh). The source goes to
# local/melonds-src (git-ignored); give another checkout as $1.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
export PATH="$REPO/tools/llvm-mingw-20260922-ucrt-x86_64/bin:$REPO/tools/cmake-4.5.1-windows-x86_64/bin:$REPO/tools/ninja:$PATH"
SRC=${1:-$REPO/local/melonds-src}
GIT=${GIT:-git}
# source paths compiled into the DLL (assert messages) relative, never the builder's own folder (names the Windows user)
PFX="-ffile-prefix-map=$(cygpath -m "$REPO")=."
[ -d "$SRC" ] || "$GIT" clone --depth 1 -b 1.1 https://github.com/melonDS-emu/melonDS.git "$SRC"
cmake -S "$SRC" -B "$SRC/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_QT_SDL=OFF \
      -DENABLE_OGLRENDERER=OFF -DENABLE_GDBSTUB=OFF -DENABLE_JIT=ON \
      -DCMAKE_C_COMPILER=x86_64-w64-mingw32-clang -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-clang++ \
      -DCMAKE_C_FLAGS="$PFX" -DCMAKE_CXX_FLAGS="$PFX" > /dev/null
cmake --build "$SRC/build" --target core
x86_64-w64-mingw32-clang++ -O2 -std=gnu++17 -shared "$PFX" -DARCHITECTURE_x86_64=1 -DJIT_ENABLED \
    -I "$SRC/src" -I "$SRC/build/src" -I "$SRC/src/teakra/include" \
    -o "$HERE/melonds_headless.dll" "$HERE/melonds_headless.cpp" \
    -Wl,--whole-archive "$SRC/build/src/libcore.a" -Wl,--no-whole-archive \
    "$SRC/build/src/teakra/src/libteakra.a" -static -lws2_32
echo built "$HERE/melonds_headless.dll"
