#!/bin/bash
# Builds the native helper library for Linux (host g++) and Windows (llvm-mingw cross compiler).
#   GODOT_CPP=<godot-cpp checkout>  API=<extension_api.json from `godot --dump-extension-api`>  MINGW=<llvm-mingw dir>
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-$HERE/../bin}
# part 48 (audit N-02): the sources' stamp (LAN build check), independent of the OS's line ends
STAMP=$(cd "$HERE/src" && find . -type f \( -name '*.cpp' -o -name '*.h' \) | LC_ALL=C sort | xargs cat | tr -d '\r' | md5sum | cut -c1-16)
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*)
    # part 46: on Windows (Git Bash) with the toolchain in tools/ (docs/TOOLING.md "Native library on Windows"):
    # the same llvm-mingw release as the Linux cross build, CMake, Ninja, godot-cpp, the API dumped from Godot 4.7.2
    REPO=$(cd "$HERE/../../.." && pwd)
    GODOT_CPP=${GODOT_CPP:-$REPO/tools/godot-cpp}
    API=${API:-$REPO/local/native_api/extension_api.json}
    export PATH="$REPO/tools/llvm-mingw-20260922-ucrt-x86_64/bin:$REPO/tools/cmake-4.5.1-windows-x86_64/bin:$REPO/tools/ninja:$PATH"
    if [ ! -f "$API" ]; then
      mkdir -p "$(dirname "$API")"
      (cd "$(dirname "$API")" && "$REPO/tools/Godot_v4.7.2-stable_win64.exe/Godot_v4.7.2-stable_win64_console.exe" --headless --dump-extension-api > /dev/null 2>&1 || true)
    fi
    COMMON="-DDSN_STAMP=$STAMP -DGODOT_CPP_DIR=$GODOT_CPP -DGODOTCPP_CUSTOM_API_FILE=$API -DGODOTCPP_BUILD_PROFILE=$HERE/build_profile.json -DCMAKE_BUILD_TYPE=Release -G Ninja"
    # PROF=1: the same build with debug info (-g), in its own build folder (DSSampler reports: symbols)
    BW="$HERE/build-windows${PROF:+-prof}"
    # part 49: source paths compiled into the DLL (assert / error messages) relative to the repository, never the
    # builder's own folder (which names the Windows user)
    PFX="-ffile-prefix-map=$(cygpath -m "$REPO")=."
    cmake -S "$HERE" -B "$BW" $COMMON -DDS_PLATFORM=windows.x86_64 ${PROF:+-DCMAKE_BUILD_TYPE=RelWithDebInfo} \
      -DCMAKE_C_COMPILER=x86_64-w64-mingw32-clang -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-clang++ \
      -DCMAKE_C_FLAGS="$PFX" -DCMAKE_CXX_FLAGS="$PFX" -DCMAKE_SHARED_LINKER_FLAGS="-static" > /dev/null
    cmake --build "$BW" -j8
    mkdir -p "$OUT"
    cp "$BW/libdsnative.windows.x86_64.dll" "$OUT/"
    ls -la "$OUT"
    exit 0 ;;
esac
GODOT_CPP=${GODOT_CPP:-/home/claude/toolchain/godot-cpp}
API=${API:-$GODOT_CPP/extension_api.json}
MINGW=${MINGW:-/home/claude/toolchain/llvm-mingw-20260922-ucrt-ubuntu-22.04-x86_64}
COMMON="-DDSN_STAMP=$STAMP -DGODOT_CPP_DIR=$GODOT_CPP -DGODOTCPP_CUSTOM_API_FILE=$API -DGODOTCPP_BUILD_PROFILE=$HERE/build_profile.json -DCMAKE_BUILD_TYPE=Release -G Ninja"
mkdir -p "$HERE/../bin"
if [ "${1:-all}" != windows ]; then
  cmake -S "$HERE" -B "$HERE/build-linux" $COMMON -DDS_PLATFORM=linux.x86_64 > /dev/null
  cmake --build "$HERE/build-linux" -j2
  cp "$HERE/build-linux/libdsnative.linux.x86_64.so" "$HERE/../bin/"
fi
if [ "${1:-all}" != linux ]; then
  cat > "$HERE/build-windows.toolchain.cmake" <<TC
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $MINGW/bin/x86_64-w64-mingw32-clang)
set(CMAKE_CXX_COMPILER $MINGW/bin/x86_64-w64-mingw32-clang++)
set(CMAKE_RC_COMPILER $MINGW/bin/x86_64-w64-mingw32-windres)
TC
  cmake -S "$HERE" -B "$HERE/build-windows" $COMMON -DDS_PLATFORM=windows.x86_64 \
    -DCMAKE_TOOLCHAIN_FILE="$HERE/build-windows.toolchain.cmake" -DCMAKE_SHARED_LINKER_FLAGS="-static" > /dev/null
  cmake --build "$HERE/build-windows" -j2
  cp "$HERE/build-windows/libdsnative.windows.x86_64.dll" "$HERE/../bin/"
fi
ls -la "$HERE/../bin"
