#!/usr/bin/env bash
# make_app.sh BUILD_DIR OUT_DIR VCPKG_SHARE_DIR - DICOMvisualizer.app (dicomview and dicomproc) in a zip.
# The app is signed ad hoc only: users have to allow it once (see docs/running.md).
set -euo pipefail
top="$(cd "$(dirname "$0")/../.." && pwd)"
build="$(cd "$1" && pwd)"; mkdir -p "$2"; out="$(cd "$2" && pwd)"; share="$3"
version="$("$build/dicomproc" --version | awk '{print $2}')"
arch="$(lipo -archs "$build/dicomview")"
minos="$(otool -l "$build/dicomview" | awk '/LC_BUILD_VERSION/ {f=1} f && /minos/ {print $2; exit}')"
# only system libraries may be referenced
if otool -L "$build/dicomview" "$build/dicomproc" | grep -E '^\s' | grep -vE '^\s+(/usr/lib/|/System/)'; then
    echo "error: the programs need libraries that are not part of macOS"; exit 1
fi
name="DICOMvisualizer-$version-macos-$arch"; stage="$build/$name"; app="$stage/DICOMvisualizer.app"
rm -rf "$stage"; mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$build/dicomview" "$build/dicomproc" "$app/Contents/MacOS/"
strip -x "$app/Contents/MacOS/dicomview" "$app/Contents/MacOS/dicomproc"
sed -e "s/@VERSION@/$version/g" -e "s/@MINOS@/$minos/g" "$top/packaging/macos/Info.plist.in" > "$app/Contents/Info.plist"
set="$build/dicomvisualizer.iconset"; rm -rf "$set"; mkdir -p "$set"
for s in 16 32 128 256; do
    sips -z $s $s "$top/packaging/dicomvisualizer.png" --out "$set/icon_${s}x${s}.png" >/dev/null
    sips -z $((2*s)) $((2*s)) "$top/packaging/dicomvisualizer.png" --out "$set/icon_${s}x${s}@2x.png" >/dev/null
done
iconutil -c icns "$set" -o "$app/Contents/Resources/dicomvisualizer.icns"
cp "$top/LICENSE" "$stage/LICENSE.txt"
python3 "$top/packaging/collect_licenses.py" "$stage/THIRD_PARTY_LICENSES.txt" --vcpkg "$share"
cp "$stage/LICENSE.txt" "$stage/THIRD_PARTY_LICENSES.txt" "$app/Contents/Resources/"
codesign --force --sign - "$app/Contents/MacOS/dicomproc"
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
rm -f "$out/$name.zip"; ( cd "$build" && ditto -c -k --keepParent "$name" "$out/$name.zip" ); ls -l "$out/$name.zip"
echo "minimum macOS $minos"
