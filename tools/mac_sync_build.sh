#!/usr/bin/env bash
# mac_sync_build.sh - copy the tracked tree to a macOS host over SSH, build and test it there.
# Host and directory come from local/mac.env (untracked):  MAC_HOST=...  MAC_DIR=...
# Usage: tools/mac_sync_build.sh [--no-test] [--clean] [--data ALIAS...]
#   --data ALIAS   also rsync local/data/ALIAS (a DICOM study) to $MAC_DIR/local/data/ALIAS
set -euo pipefail
top="$(git rev-parse --show-toplevel)"
cd "$top"
[ -f local/mac.env ] || { echo "local/mac.env missing (MAC_HOST, MAC_DIR)"; exit 2; }
# shellcheck disable=SC1091
. local/mac.env
test_it=1; clean=0; data=()
while [ $# -gt 0 ]; do
  case "$1" in
    --no-test) test_it=0 ;;
    --clean) clean=1 ;;
    --data) shift; data+=("$1") ;;
    *) echo "unknown option $1"; exit 2 ;;
  esac; shift
done
ssh -o BatchMode=yes "$MAC_HOST" "mkdir -p '$MAC_DIR'"
# tracked + untracked-but-not-ignored files only (never raw data unless --data)
git ls-files -z --cached --others --exclude-standard | \
  rsync -a --from0 --files-from=- ./ "$MAC_HOST:$MAC_DIR/"
for d in "${data[@]}"; do
  ssh -o BatchMode=yes "$MAC_HOST" "mkdir -p '$MAC_DIR/local/data'"
  rsync -aL --exclude 'IHE_PDI' --exclude '*.app' --exclude 'VIEWER' --exclude 'PLUGINS' --exclude 'JRE' \
    "local/data/$d/" "$MAC_HOST:$MAC_DIR/local/data/$d/"
done
remote="set -e; export PATH=/usr/local/bin:/opt/homebrew/bin:\$PATH; cd '$MAC_DIR';"
[ $clean -eq 1 ] && remote+=" rm -rf build-mac;"
remote+=" omp=''; if [ -d /usr/local/opt/libomp ]; then omp='-DOpenMP_ROOT=/usr/local/opt/libomp'; fi;"
remote+=" cmake -S . -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release \$omp > build-mac.log 2>&1 || { tail -40 build-mac.log; exit 1; };"
remote+=" cmake --build build-mac >> build-mac.log 2>&1 || { grep -E 'error|warning' build-mac.log | head -60; exit 1; };"
remote+=" grep -cE 'warning:' build-mac.log | sed 's/^/compiler warnings: /';"
remote+=" grep -E 'DICOMvisualizer' build-mac.log | sort -u;"
if [ $test_it -eq 1 ]; then
  remote+=" ctest --test-dir build-mac -E 'viewer_cli_gui' --output-on-failure -j8 2>&1 | tail -40;"
fi
ssh -o BatchMode=yes "$MAC_HOST" "$remote"
