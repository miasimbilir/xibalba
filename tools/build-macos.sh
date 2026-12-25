#!/bin/sh
# Builds Xibalba on macOS -> build-macos/xibalba
# SDL3_SRC=<SDL source folder> builds SDL3 from source first, so that the program runs on macOS 11 and later
# (a Homebrew SDL3 needs the macOS version it was built on). ARCHS="arm64;x86_64" makes a universal program.
# Needs: Xcode command line tools, CMake, python3, SDL3 (brew install cmake sdl3), and gen/ (tools/recompile.py).
set -e
cd "$(dirname "$0")/.."
python3 tools/make_lang.py
ARCHS="${ARCHS:-$(uname -m)}"
if [ -n "$SDL3_SRC" ]; then
  PREFIX="$PWD/build-macos-sdl/install"
  cmake -S "$SDL3_SRC" -B build-macos-sdl -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 \
    "-DCMAKE_OSX_ARCHITECTURES=$ARCHS" "-DCMAKE_INSTALL_PREFIX=$PREFIX" -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
  cmake --build build-macos-sdl --target install -j "$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
  SDL3_DIR_ARG="-DSDL3_DIR=$PREFIX/lib/cmake/SDL3"   # also replaces a Homebrew SDL3 remembered from an earlier build
fi
cmake -S . -B "${BUILD_DIR:-build-macos}" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 "-DCMAKE_OSX_ARCHITECTURES=$ARCHS" ${SDL3_DIR_ARG:+"$SDL3_DIR_ARG"}
cmake --build "${BUILD_DIR:-build-macos}" -j "$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
