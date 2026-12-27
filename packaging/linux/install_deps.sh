#!/usr/bin/env bash
# install_deps.sh [build|test] - Ubuntu packages for building the AppImage or for running the test suites.
set -euo pipefail
sudo=""; [ "$(id -u)" -eq 0 ] || sudo=sudo
export DEBIAN_FRONTEND=noninteractive
$sudo apt-get update -qq
test_pkgs="xvfb xauth xdotool x11-utils x11-xserver-utils imagemagick python3 file unzip procps libgl1 libegl1 libgl1-mesa-dri
           libx11-6 libfontconfig1 libharfbuzz0b libfribidi0"
build_pkgs="build-essential cmake ninja-build git curl ca-certificates xz-utils zlib1g-dev libpng-dev libglfw3-dev
            libglew-dev libgdcm-dev libgl1-mesa-dev desktop-file-utils file"
case "${1:-build}" in
    build) $sudo apt-get install -y -qq --no-install-recommends $build_pkgs $test_pkgs >/dev/null ;;
    test) $sudo apt-get install -y -qq --no-install-recommends $test_pkgs >/dev/null ;;
    *) echo "usage: install_deps.sh [build|test]"; exit 2 ;;
esac
