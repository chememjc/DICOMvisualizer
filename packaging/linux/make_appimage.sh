#!/usr/bin/env bash
# make_appimage.sh BUILD_DIR OUT_DIR - AppImage with dicomview, dicomproc and their libraries.
# Build on the oldest supported system (Ubuntu 22.04): the file then also runs on newer ones.
# The AppImage uses the static type 2 runtime, so libfuse2 is not needed.
set -euo pipefail
top="$(cd "$(dirname "$0")/../.." && pwd)"
build="$(cd "$1" && pwd)"; mkdir -p "$2"; out="$(cd "$2" && pwd)"
tools="${APPIMAGE_TOOLS:-$build/appimage-tools}"; mkdir -p "$tools"
version="$("$build/dicomproc" --version | awk '{print $2}')"
get() { # name url sha256
    [ -f "$tools/$1" ] || curl -fsSL --retry 5 -o "$tools/$1" "$2"
    echo "$3  $tools/$1" | sha256sum -c - >/dev/null || { echo "checksum mismatch: $1"; rm -f "$tools/$1"; exit 1; }
    chmod +x "$tools/$1"
}
get linuxdeploy https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d
get appimagetool https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
get runtime https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64 2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
app="$build/AppDir"; rm -rf "$app"
export APPIMAGE_EXTRACT_AND_RUN=1
"$tools/linuxdeploy" --appdir "$app" -e "$build/dicomview" -e "$build/dicomproc" \
    -d "$top/packaging/linux/dicomvisualizer.desktop" -i "$top/packaging/dicomvisualizer.png" \
    --custom-apprun "$top/packaging/linux/AppRun"
doc="$app/usr/share/doc/dicomvisualizer"; mkdir -p "$doc"
cp "$top/LICENSE" "$doc/"
python3 "$top/packaging/collect_licenses.py" "$doc/THIRD_PARTY_LICENSES.txt" --debian "$app/usr/lib" $(grep -q "DV_CUDART_STATIC:FILEPATH=/" "$build/CMakeCache.txt" && echo --cuda)
file="$out/DICOMvisualizer-$version-linux-x86_64.AppImage"
ARCH=x86_64 "$tools/appimagetool" --no-appstream --runtime-file "$tools/runtime" "$app" "$file"
chmod +x "$file"; ls -l "$file"
