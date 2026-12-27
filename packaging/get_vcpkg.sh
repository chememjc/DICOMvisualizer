#!/usr/bin/env bash
# get_vcpkg.sh TRIPLET - build the static libraries of the macOS and Windows packages into ./vcpkg/installed.
# Env: VCPKG_TAG (release of vcpkg = library versions), VCPKG_PORTS.
set -euo pipefail
top="$(cd "$(dirname "$0")/.." && pwd)"
triplet="$1"; tag="${VCPKG_TAG:-2026.10.16}"; ports="${VCPKG_PORTS:-glfw3 glew zlib libpng gdcm}"
if [ ! -d vcpkg/.git ]; then
    rm -rf vcpkg-src; git clone -q --depth 1 --branch "$tag" https://github.com/microsoft/vcpkg vcpkg-src
    mkdir -p vcpkg; cp -R vcpkg-src/. vcpkg/; rm -rf vcpkg-src
fi
case "$(uname -s)" in
    MINGW*|MSYS*) ( cd vcpkg && cmd //c "bootstrap-vcpkg.bat -disableMetrics" ); exe=vcpkg/vcpkg.exe; top="$(cygpath -m "$top")" ;;
    *) vcpkg/bootstrap-vcpkg.sh -disableMetrics; exe=vcpkg/vcpkg ;;
esac
opts=(--triplet "$triplet" --host-triplet "$triplet" --overlay-triplets="$top/packaging/vcpkg-triplets" --overlay-ports="$top/packaging/vcpkg-ports")
# "install" keeps an installed port of another version: "upgrade" rebuilds those that changed in packaging/vcpkg-ports.
[ ! -d "vcpkg/installed/$triplet" ] || "$exe" upgrade --no-dry-run "${opts[@]}"
# shellcheck disable=SC2086
"$exe" install "${opts[@]}" --clean-after-build $ports
