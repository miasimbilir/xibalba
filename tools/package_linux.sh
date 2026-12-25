#!/bin/bash
# Linux release package -> package/output/Xibalba-<version>-linux-x64.zip   (first: sh tools/build-linux.sh)
# Contents: xibalba, libSDL3.so.0 (found through RPATH $ORIGIN), recomplauncher.json, README.txt, LICENSE.txt, licenses/.
# No game files. SDL3_LIB=<file> packages another libSDL3 than the one the program was linked with;
# SDL3_LICENSE=<file> is its license text.
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION="$(tr -d '\r' < src/version.h | sed -n 's/^#define PIT_VERSION  *"\([^"]*\)".*/\1/p')"
[ -n "$VERSION" ] || { echo "cannot read the version"; exit 1; }
B="${BUILD_DIR:-build-linux}"
[ -x "$B/xibalba" ] || { echo "build first: sh tools/build-linux.sh"; exit 1; }
SDL="${SDL3_LIB:-$(ldd "$B/xibalba" | awk '/libSDL3\.so/ {print $3; exit}')}"
[ -f "$SDL" ] || { echo "libSDL3 not found"; exit 1; }
LIC="${SDL3_LICENSE:-third_party/sdl3/licenses/SDL3/LICENSE.txt}"
[ -f "$LIC" ] || { echo "SDL3 license text not found"; exit 1; }
D="$(mktemp -d)"; trap 'rm -rf "$D"' EXIT
mkdir "$D/licenses"
cmake --install "$B" --prefix "$D" >/dev/null; strip "$D/xibalba"
cp -L "$SDL" "$D/libSDL3.so.0"; strip --strip-unneeded "$D/libSDL3.so.0"; chmod 755 "$D/xibalba" "$D/libSDL3.so.0"
cp package/recomplauncher.json "$D/"
cp LICENSE "$D/LICENSE.txt"; cp "$LIC" "$D/licenses/SDL3-zlib.txt"
cp package/licenses/OFL-1.1.txt "$D/licenses/Liberation-font-OFL-1.1.txt"
sed -e "s/@VERSION@/$VERSION/" -e "s/@PROGRAM@/xibalba/" -e "s/@COMMAND@/.\/xibalba/" -e "s/@SAVES@/recompdata\/saves next to the program./" package/README.txt.in > "$D/README.txt"
mkdir -p package/output
ZIP="$PWD/package/output/Xibalba-$VERSION-linux-x64.zip"; rm -f "$ZIP"
(cd "$D" && zip -qr -X -9 "$ZIP" .)
echo "highest glibc needed: $(for f in "$D/xibalba" "$D/libSDL3.so.0"; do objdump -T "$f"; done | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1)"
sha256sum "$ZIP"
