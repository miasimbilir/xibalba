#!/bin/bash
# macOS release package -> package/output/Xibalba-<version>-macos-<arch>.zip   (first: sh tools/build-macos.sh)
# The zip holds Xibalba.app and, next to it, recomplauncher.json. No game files.
# Icon: gen/icon_1024.png (made by tools/make_icon.py from the player's own copy; never in the repository).
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION="$(tr -d '\r' < src/version.h | sed -n 's/^#define PIT_VERSION  *"\([^"]*\)".*/\1/p')"
[ -n "$VERSION" ] || { echo "cannot read the version"; exit 1; }
B="${BUILD_DIR:-build-macos}"
[ -x "$B/xibalba" ] || { echo "build first: sh tools/build-macos.sh"; exit 1; }
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
APP="$WORK/zip/Xibalba.app"; C="$APP/Contents"
mkdir -p "$C/MacOS" "$C/Frameworks" "$C/Resources/licenses"
cp "$B/xibalba" "$C/MacOS/xibalba"

# SDL3 into the bundle
REF="$(otool -L "$C/MacOS/xibalba" | awk '/libSDL3/ {print $1; exit}')"
[ -n "$REF" ] || { echo "xibalba is not linked with libSDL3"; exit 1; }
NAME="$(basename "$REF")"
if [ -f "build-macos-sdl/install/lib/$NAME" ]; then SDL="build-macos-sdl/install/lib/$NAME"   # built by build-macos.sh
else case "$REF" in @rpath/*) SDL="$(brew --prefix sdl3)/lib/$NAME" ;; *) SDL="$REF" ;; esac; fi
echo "SDL3: $SDL"
cp -L "$SDL" "$C/Frameworks/$NAME"; chmod u+w "$C/Frameworks/$NAME"
install_name_tool -id "@rpath/$NAME" "$C/Frameworks/$NAME"
install_name_tool -change "$REF" "@rpath/$NAME" "$C/MacOS/xibalba"
# only the bundle's own library may be loaded: drop every other rpath
otool -l "$C/MacOS/xibalba" | sed -n '/LC_RPATH/,/path/s/^ *path \(.*\) (offset [0-9]*)$/\1/p' | sort -u | while IFS= read -r r; do
  [ "$r" = "@executable_path/../Frameworks" ] || install_name_tool -delete_rpath "$r" "$C/MacOS/xibalba"
done
install_name_tool -add_rpath "@executable_path/../Frameworks" "$C/MacOS/xibalba" 2>/dev/null || true

# the oldest macOS both files run on
minos() { otool -l "$1" | awk '/LC_BUILD_VERSION/ {f=1} f && $1=="minos" {print $2; exit}'; }
MINOS="$(printf '%s\n' "$(minos "$C/MacOS/xibalba")" "$(minos "$C/Frameworks/$NAME")" | sort -t. -k1,1n -k2,2n | tail -1)"

WANT="$(python3 -c "import json; print(json.load(open('package/recomplauncher.json'))['system']['macos']['version'])")"
if [ "$(printf '%s\n' "$WANT" "$MINOS" | sort -t. -k1,1n -k2,2n | tail -1)" != "$WANT" ] && [ "$MINOS" != "$WANT.0" ]; then
  echo "needs macOS $MINOS, but package/recomplauncher.json promises $WANT: build with SDL3_SRC (see tools/build-macos.sh)"; exit 1
fi

# icon, texts
[ -f gen/icon_1024.png ] || { echo "gen/icon_1024.png missing (tools/make_icon.py)"; exit 1; }
IS="$WORK/Xibalba.iconset"; mkdir "$IS"
for b in 16 32 128 256 512; do
  sips -z $b $b gen/icon_1024.png --out "$IS/icon_${b}x${b}.png" >/dev/null
  sips -z $((b*2)) $((b*2)) gen/icon_1024.png --out "$IS/icon_${b}x${b}@2x.png" >/dev/null
done
iconutil -c icns "$IS" -o "$C/Resources/Xibalba.icns"
LIC="${SDL3_LICENSE:-third_party/sdl3/licenses/SDL3/LICENSE.txt}"
cp "$LIC" "$C/Resources/licenses/SDL3-zlib.txt"
cp package/licenses/OFL-1.1.txt "$C/Resources/licenses/Liberation-font-OFL-1.1.txt"
cp LICENSE "$C/Resources/LICENSE.txt"
sed -e "s/@VERSION@/$VERSION/" -e "s/@PROGRAM@/Xibalba.app/" -e "s/@COMMAND@/Xibalba.app\/Contents\/MacOS\/xibalba/" \
    -e "s/@SAVES@/~\/Library\/Application Support\/Xibalba\/saves (or the launcher's data folder)./" package/README.txt.in > "$WORK/zip/README.txt"
cp package/recomplauncher.json "$WORK/zip/"

cat > "$C/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>Xibalba</string>
  <key>CFBundleDisplayName</key><string>Xibalba</string>
  <key>CFBundleIdentifier</key><string>com.miasimbilir.xibalba</string>
  <key>CFBundleExecutable</key><string>xibalba</string>
  <key>CFBundleIconFile</key><string>Xibalba</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleLocalizations</key><array><string>en</string><string>fr</string><string>it</string><string>es</string><string>de</string><string>tr</string></array>
  <key>LSMinimumSystemVersion</key><string>$MINOS</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.arcade-games</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSHumanReadableCopyright</key><string>Recomp: MiAsimBilir. Pitfall: The Mayan Adventure (c) 1995 Activision. No game files included.</string>
</dict>
</plist>
PLIST

codesign --force --sign - "$C/Frameworks/$NAME"
codesign --force --sign - "$APP"
codesign --verify --strict "$APP"
ARCH="$(lipo -archs "$C/MacOS/xibalba" | tr ' ' '-')"
case "$ARCH" in *-*) ARCH=universal ;; esac
mkdir -p package/output
ZIP="$PWD/package/output/Xibalba-$VERSION-macos-$ARCH.zip"; rm -f "$ZIP"
ditto -c -k --norsrc --noextattr "$WORK/zip" "$ZIP"
echo "needs macOS $MINOS or later"
shasum -a 256 "$ZIP"
