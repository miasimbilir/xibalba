#!/bin/sh
# Builds the SDL3 used by the Windows package (third_party/sdl3) from the official source release.
# Usage: sh tools/build_sdl_windows.sh <SDL source folder> <install folder>. The C runtime is linked in.
set -e
CM="/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
B="$2-build"
# no local folder names in the DLL (__FILE__ in assertions)
CL="/d1trimfile:\"$(cygpath -w "$(cd "$1" && pwd)")\\\\\""; export CL
"$CM" -S "$1" -B "$B" -G "Visual Studio 17 2022" -A x64 "-DCMAKE_INSTALL_PREFIX=$(cygpath -m "$(mkdir -p "$2" && cd "$2" && pwd)")" \
  "-DCMAKE_SHARED_LINKER_FLAGS=/PDBALTPATH:%_PDB%" -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
"$CM" --build "$B" --config Release --target INSTALL -- -m -v:m
