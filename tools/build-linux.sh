#!/bin/sh
# Builds Xibalba on Linux -> build-linux/xibalba
# Needs: a C compiler, CMake, python3, SDL3 development files (libsdl3-dev), and gen/ (tools/recompile.py).
set -e
cd "$(dirname "$0")/.."
python3 tools/make_lang.py
cmake -S . -B "${BUILD_DIR:-build-linux}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR:-build-linux}" -j "$(nproc 2>/dev/null || echo 4)"
