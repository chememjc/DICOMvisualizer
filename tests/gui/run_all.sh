#!/usr/bin/env bash
# run_all.sh - CLI suite then GUI suite; builds the test projects in out/tmp_test and removes them at the end
# (only state JSON and screenshots stay in out/gui_test). Set KEEP_TMP=1 to keep the temp projects.
# Both suites run on one private Xvfb display (TEST_DISPLAY, default :97) that is killed at the end;
# set TEST_DISPLAY_EXISTING=1 to use an already running display instead. On macOS: run_cli_tests.sh +
# run_gui_tests_mac.sh in the logged-in desktop session (no Xvfb). On Windows (Git Bash): run_cli_tests.sh +
# run_gui_tests.sh on the desktop of the logged-in user (no Xvfb).
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
TEST_DISPLAY="${TEST_DISPLAY:-:97}"
XVFB_PID=""
. "$HERE/win_compat.sh"
# the temporary directory of this run (the same default as in the two suites)
TMPD="${DICOMVIEW_TEST_TMP:-$ROOT/out/tmp_test}"
host_paths TMPD
cleanup() {
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null && wait "$XVFB_PID" 2>/dev/null
    # leave no viewer of THIS run behind (other runs on this computer have their own prefs file)
    kill_viewers "--prefs $TMPD/guiwork/prefs.json"
    true
}
trap cleanup EXIT
if [ "$(uname -s)" = Darwin ]; then
    # macOS: no Xvfb; the CLI suite uses hidden windows and the GUI suite real windows of the logged-in session
    "$HERE/run_cli_tests.sh"; rc1=$?
    if [ $rc1 -eq 77 ]; then exit 77; fi
    "$HERE/run_gui_tests_mac.sh"; rc2=$?
    [ "${KEEP_TMP:-0}" = 1 ] || find "$TMPD" -mindepth 1 -delete 2>/dev/null
    [ $rc1 -eq 0 ] && { [ $rc2 -eq 0 ] || [ $rc2 -eq 77 ]; }
    exit $?
fi
if [ "$DV_WIN" = 1 ]; then
    "$HERE/run_cli_tests.sh"; rc1=$?
    if [ $rc1 -eq 77 ]; then exit 77; fi
    "$HERE/run_gui_tests.sh"; rc2=$?
    [ "${KEEP_TMP:-0}" = 1 ] || find "$TMPD" -mindepth 1 -delete 2>/dev/null
    [ $rc1 -eq 0 ] && [ $rc2 -eq 0 ]
    exit $?
fi
if [ -z "${TEST_DISPLAY_EXISTING:-}" ]; then
    command -v Xvfb >/dev/null || { echo "Xvfb not found"; exit 77; }
    n="${TEST_DISPLAY#:}"
    if [ -e "/tmp/.X11-unix/X$n" ] || [ -e "/tmp/.X$n-lock" ]; then
        echo "display $TEST_DISPLAY is in use; set TEST_DISPLAY to a free display"; exit 77
    fi
    Xvfb "$TEST_DISPLAY" -screen 0 1920x1080x24 -nolisten tcp >/dev/null 2>&1 &
    XVFB_PID=$!
    for i in $(seq 50); do [ -e "/tmp/.X11-unix/X$n" ] && break; sleep 0.1; done
fi
export DISPLAY="$TEST_DISPLAY" GUI_DISPLAY="$TEST_DISPLAY" GUI_NO_XVFB=1
"$HERE/run_cli_tests.sh"; rc1=$?
if [ $rc1 -eq 77 ]; then exit 77; fi
"$HERE/run_gui_tests.sh"; rc2=$?
[ "${KEEP_TMP:-0}" = 1 ] || find "$TMPD" -mindepth 1 -delete 2>/dev/null
[ $rc1 -eq 0 ] && [ $rc2 -eq 0 ]
