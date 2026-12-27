#!/usr/bin/env bash
# mac_gui_test.sh - run the viewer test suites on a macOS host from Linux and copy the results back.
#   1. tools/mac_sync_build.sh --no-test   (rsync the tracked tree, Ninja build in build-mac)
#   2. on the Mac: tests/gui/run_cli_tests.sh (hidden windows) and tests/gui/run_gui_tests_mac.sh (real windows,
#      real keyboard / mouse input) in the logged-in desktop session of the SSH user
#   3. copy the logs, state JSON and screenshots back to OUT_DIR (default out/mac_gui) and print the summary
# Host and directory come from local/mac.env (untracked):  MAC_HOST=...  MAC_DIR=...
# The Mac needs local/data/mri_lumbar (MR) and local/data/ct_temporal_a or testdata/ct_foot_01 (CT); use
# --data ALIAS to copy a local/data study first. Test projects stay in $MAC_DIR/out/tmp_test between runs
# (built once, about 2 GB); --clean removes them afterwards.
# Usage: tools/mac_gui_test.sh [--out DIR] [--no-build] [--cli-only] [--gui-only] [--no-input] [--clean] [--data ALIAS...]
set -euo pipefail
top="$(git rev-parse --show-toplevel)"
cd "$top"
[ -f local/mac.env ] || { echo "local/mac.env missing (MAC_HOST, MAC_DIR)"; exit 2; }
# shellcheck disable=SC1091
. local/mac.env
out="${MAC_GUI_OUT:-$top/out/mac_gui}"; build=1; cli=1; gui=1; noinput=0; clean=0; data=()
while [ $# -gt 0 ]; do
  case "$1" in
    --out) shift; out="$1" ;;
    --no-build) build=0 ;;
    --cli-only) gui=0 ;;
    --gui-only) cli=0 ;;
    --no-input) noinput=1 ;;
    --clean) clean=1 ;;
    --data) shift; data+=("$1") ;;
    -h|--help) sed -n 2,13p "$0"; exit 0 ;;
    *) echo "unknown option $1"; exit 2 ;;
  esac; shift
done
ssh_mac() { ssh -o BatchMode=yes "$MAC_HOST" "$@"; }
cleanup_remote() { ssh_mac "pkill -x dicomview 2>/dev/null; pkill -f 'osascript -l JavaScript' 2>/dev/null; true" || true; }
trap cleanup_remote EXIT

if [ $build -eq 1 ]; then
  args=(--no-test)
  for d in "${data[@]+"${data[@]}"}"; do args+=(--data "$d"); done
  tools/mac_sync_build.sh "${args[@]}"
else
  git ls-files -z --cached --others --exclude-standard -- tests/gui | rsync -a --from0 --files-from=- ./ "$MAC_HOST:$MAC_DIR/"
fi

remote="export PATH=/usr/local/bin:/opt/homebrew/bin:\$PATH; cd '$MAC_DIR' || exit 2;"
remote+=" export DICOMVIEW=\$PWD/build-mac/dicomview DICOMPROC=\$PWD/build-mac/dicomproc"
remote+=" TEST_VIEWER_CORE=\$PWD/build-mac/tests/test_viewer_core DICOMVIEW_TEST_DICOM=\$PWD/local/data/mri_lumbar KEEP_TMP=1;"
remote+=" [ -d local/data/ct_temporal_a ] || export DICOMVIEW_TEST_CT=\$PWD/testdata/ct_foot_01;"
[ $noinput -eq 1 ] && remote+=" export MAC_GUI_NO_INPUT=1;"
remote+=" rm -rf out/mac_gui_report; mkdir -p out/mac_gui_report; pkill -x dicomview 2>/dev/null;"
remote+=" rc=0;"
[ $cli -eq 1 ] && remote+=" echo '== CLI suite on the Mac'; bash tests/gui/run_cli_tests.sh > out/mac_gui_report/cli.log 2>&1 || rc=1; grep -E '^(FAIL|SKIP)' out/mac_gui_report/cli.log | head -40; tail -1 out/mac_gui_report/cli.log;"
[ $gui -eq 1 ] && remote+=" echo '== macOS GUI suite'; bash tests/gui/run_gui_tests_mac.sh > out/mac_gui_report/gui.log 2>&1 || rc=1; grep -E '^(FAIL|SKIP)' out/mac_gui_report/gui.log | head -40; tail -1 out/mac_gui_report/gui.log;"
remote+=" pkill -x dicomview 2>/dev/null; sw_vers -productVersion > out/mac_gui_report/system.txt;"
remote+=" system_profiler SPDisplaysDataType 2>/dev/null | grep -E 'Chipset|Resolution|Display Type' >> out/mac_gui_report/system.txt;"
remote+=" exit \$rc"
set +e
ssh_mac "$remote"
rc=$?
set -e

mkdir -p "$out"
rsync -a "$MAC_HOST:$MAC_DIR/out/mac_gui_report/" "$out/" || true
rsync -a --include='*/' --include='*.png' --include='*.json' --include='*.log' --exclude='*' \
  "$MAC_HOST:$MAC_DIR/out/gui_test/" "$out/gui_test/" || true
if [ $clean -eq 1 ]; then ssh_mac "rm -rf '$MAC_DIR/out/tmp_test' '$MAC_DIR/out/gui_test' '$MAC_DIR/out/mac_gui_report'"; fi
echo "results: $out (cli.log, gui.log, gui_test/gui_mac/*.png)"
grep -h -E '^(CLI TESTS|MAC GUI TESTS)' "$out"/cli.log "$out"/gui.log 2>/dev/null || true
exit $rc
