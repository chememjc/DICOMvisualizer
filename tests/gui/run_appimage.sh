#!/usr/bin/env bash
# run_appimage.sh APPIMAGE TEST_VIEWER_CORE - the CLI and GUI suites on a packaged AppImage (CI and local use).
# Needs only the packages of "packaging/linux/install_deps.sh test". The programs under test run from the
# AppImage itself. The test helper is not part of the package: it was built on the build machine and borrows
# the GDCM libraries of the AppImage, which a system without the development packages does not have.
# Environment: see run_all.sh. WORK = directory for links and extracted libraries (default out/appimage_test).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
image="$(realpath "$1")"; helper="$(realpath "$2")"
work="${WORK:-$ROOT/out/appimage_test}"; mkdir -p "$work"; work="$(cd "$work" && pwd)"
[ -x "$image" ] && [ -x "$helper" ] || { echo "not executable: $image or $helper"; exit 2; }
ln -sfn "$image" "$work/dicomview"; ln -sfn "$image" "$work/dicomproc"
( cd "$work" && "$image" --appimage-extract 'usr/lib/*' >/dev/null )
printf '#!/bin/sh\nLD_LIBRARY_PATH="%s" exec "%s" "$@"\n' "$work/squashfs-root/usr/lib" "$helper" > "$work/test_viewer_core"
chmod +x "$work/test_viewer_core"
missing="$(LD_LIBRARY_PATH="$work/squashfs-root/usr/lib" ldd "$helper" | grep 'not found' || true)"
[ -z "$missing" ] || { echo "test helper: missing libraries"; echo "$missing"; exit 1; }
"$work/dicomview" --version; "$work/dicomproc" --version
export DICOMVIEW="$work/dicomview" DICOMPROC="$work/dicomproc" TEST_VIEWER_CORE="$work/test_viewer_core"
exec "$HERE/run_all.sh"
