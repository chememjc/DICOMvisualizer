#!/usr/bin/env bash
# run_gui_tests.sh - drives a REAL dicomview window on Xvfb with xdotool (keys, mouse, menus, console)
# and asserts the state JSON dumped through the hidden hotkey Ctrl+Shift+D ($DICOMVIEW_STATE_FILE).
# Env: DICOMVIEW, DICOMVIEW_TEST_PROJECT (project dir), GUI_DISPLAY (default :97, Xvfb is started if absent),
#      OUT (default out/gui_test).  Also works against a real display, e.g. GUI_DISPLAY=:1 GUI_NO_XVFB=1.
# GUI_ORIGIN="X Y": position of the window (default 0 0; 500 400 with TEST_DISPLAY_EXISTING, see run_all.sh).
# Windows (Git Bash, logged-in and unlocked desktop): the same suite; xdotool_win.py stands in for xdotool
# and for the ImageMagick screenshots. Do not use the keyboard or mouse while it runs.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
. "$HERE/win_compat.sh"
host_paths HERE ROOT DICOMVIEW DICOMPROC TEST_VIEWER_CORE DICOMVIEW_TEST_DICOM DICOMVIEW_TEST_CT \
    OUT DICOMVIEW_TEST_TMP DICOMVIEW_TEST_PROJECT DICOMVIEW_TEST_VOLUME
DICOMVIEW="${DICOMVIEW:-$ROOT/build/dicomview}"
OUT="${OUT:-$ROOT/out/gui_test}"
TMP="${DICOMVIEW_TEST_TMP:-$ROOT/out/tmp_test}"
PROJ="${DICOMVIEW_TEST_PROJECT:-$TMP/cache}"
VOL="${DICOMVIEW_TEST_VOLUME:-$TMP/volumes/t2.nii.gz}"
SYN="$TMP/synth"      # synthetic project (tests/test_viewer_core make_project), CT project (dicomproc build)
CTP="$TMP/ct"
BIN_DIR="$(cd "$(dirname "$DICOMVIEW")" 2>/dev/null && pwd)"
DICOMPROC="${DICOMPROC:-$BIN_DIR/dicomproc}"
VCORE="${TEST_VIEWER_CORE:-$BIN_DIR/tests/test_viewer_core}"
host_paths BIN_DIR DICOMPROC VCORE
G="$OUT/gui"          # state JSON + screenshots (kept)
W="$TMP/guiwork"      # logs, prefs, screenshots made by F12 (removed at the end)
export DICOMVIEW_NO_PRIME=1
export DISPLAY="${GUI_DISPLAY:-:97}"
if [ "$DV_WIN" = 1 ]; then
    xdotool() { command "$DV_PYTHON" -I "$HERE/xdotool_win.py" "$@"; }   # prints LF, no CR filter needed
    import() { xdotool screenshot "${!#}"; }                        # import -window root FILE
    GUI_NO_XVFB=1
    read -r SW SH < <(xdotool getdisplaygeometry) || { echo "no interactive desktop"; exit 77; }
    # the mouse cannot leave the screen: the whole 1280x800 window has to be on it
    if [ "$SW" -lt 1280 ] || [ "$SH" -lt 800 ]; then echo "FAIL desktop is ${SW}x${SH}, the GUI suite needs 1280x800 or larger"; exit 1; fi
fi
if [ "$DV_WIN" = 0 ] && command -v xdotool >/dev/null; then
    # With xkb-data 2.46 (Ubuntu 26.04) xdotool presses Alt together with function and keypad keys given by
    # name. Their keycodes (evdev, the same on Xvfb and Xorg) leave nothing to guess.
    xdotool() {
        local a args=() k pre
        for a in "$@"; do
            # mouse positions are relative to the viewer window
            if [ "$a" = mousemove ] && [ -n "${WID:-}" ]; then args+=("$a" --window "$WID"); continue; fi
            k="${a##*+}"; pre="${a%"$k"}"
            case "$k" in
                F[1-9]|F10) k=$((66 + ${k#F})) ;;
                F11) k=95 ;; F12) k=96 ;;
                KP_Add) k=86 ;; KP_Subtract) k=82 ;; KP_Multiply) k=63 ;; KP_Divide) k=106 ;;
            esac
            args+=("$pre$k")
        done
        command xdotool "${args[@]}"
    }
fi
# On a real desktop the window stays away from the panel and the hot corners of the screen.
ORIGIN="${GUI_ORIGIN:-0 0}"
[ -z "${TEST_DISPLAY_EXISTING:-}" ] || [ "$DV_WIN" = 1 ] || ORIGIN="${GUI_ORIGIN:-500 400}"
for t in xdotool import python3; do command -v $t >/dev/null || { echo "missing tool $t"; exit 77; }; done
[ -x "$DICOMVIEW" ] || { echo "no binary $DICOMVIEW"; exit 2; }
[ -f "$PROJ/project.json" ] || { echo "no test project at $PROJ (run run_cli_tests.sh first)"; exit 77; }
# prerequisites made by run_cli_tests.sh; recreated here when the GUI suite runs alone
if [ ! -s "$VOL" ]; then mkdir -p "$(dirname "$VOL")"; cp -f "$PROJ/ch_T2.nii.gz" "$VOL" 2>/dev/null || cp -f "$(ls "$PROJ"/ch_*.nii.gz | head -1)" "$VOL"; fi
[ -f "$SYN/project.json" ] || "$VCORE" make_project "$SYN" >/dev/null 2>&1 || { echo "cannot create the synthetic project"; exit 1; }
if [ ! -f "$CTP/project.json" ]; then
    base="$(dirname "${DICOMVIEW_TEST_DICOM:-$ROOT/dicom}")"; CTDIR="${DICOMVIEW_TEST_CT:-}"; CTSTACK=""
    if [ -z "$CTDIR" ]; then
        if [ -d "$base/ct_temporal_a" ]; then CTDIR="$base/ct_temporal_a"; CTSTACK="--stack HU=3"; elif [ -d "$base/ct_iac_b" ]; then CTDIR="$base/ct_iac_b"; fi
    fi
    [ -n "$CTDIR" ] && "$DICOMPROC" build "$CTDIR" --out "$CTP" $CTSTACK --no-exports >/dev/null 2>&1
fi
mkdir -p "$G" "$W/shots"
find "$G" -maxdepth 1 -type f \( -name '*.json' -o -name '*.png' -o -name '*.log' \) -delete
find "$W" -type f -delete

XVFB_PID=""
if [ -z "${GUI_NO_XVFB:-}" ] && ! xdotool getdisplaygeometry >/dev/null 2>&1; then
    command -v Xvfb >/dev/null || { echo "Xvfb not found"; exit 77; }
    Xvfb "$DISPLAY" -screen 0 1920x1080x24 >/dev/null 2>&1 &
    XVFB_PID=$!
    sleep 2
fi
export DICOMVIEW_STATE_FILE="$W/state_live.json"
APP_PID=""
cleanup() {
    [ -n "$APP_PID" ] && kill "$APP_PID" 2>/dev/null
    [ -n "$XVFB_PID" ] && kill "$XVFB_PID" 2>/dev/null
    [ "$DV_WIN" = 1 ] && xdotool keyup ctrl shift alt 2>/dev/null   # nothing stays pressed on a real desktop
    return 0
}
trap cleanup EXIT

PASS=0; FAIL=0
echo '{"screenshot.dir": "'"$W"'/shots", "view.max_display_tris": 150000}' > "$W/prefs.json"

start_app() { # args to dicomview
    kill_viewers "--prefs $W/prefs.json"; sleep 0.3   # stale instances from an aborted run would steal xdotool input
    APP_LOG="$W/app_$(basename "$1").log"
    "$DICOMVIEW" --prefs "$W/prefs.json" "$@" > "$APP_LOG" 2>&1 &
    APP_PID=$!
    for i in $(seq 100); do
        WID=""; WID=$(xdotool search --name '^dicomview$' 2>/dev/null | head -1)
        [ -n "$WID" ] && break
        app_check start
        sleep 0.2
    done
    [ -z "${WID:-}" ] && { echo "FAIL: window did not appear"; cat "$W"/app_*.log; exit 1; }
    # shellcheck disable=SC2086
    xdotool windowmove "$WID" $ORIGIN
    xdotool windowfocus "$WID" 2>/dev/null
    xdotool mousemove 640 400
    # wait for the project to finish loading
    for i in $(seq 150); do
        dump _wait
        grep -q '"busy": false' "$G/_wait.json" 2>/dev/null && grep -q '"has_project"\|"kind": "volume"\|"kind": "mesh"' "$G/_wait.json" && break
        sleep 0.5
    done
    xdotool mousemove 640 400
}

app_check() { # STEP: a viewer that died on its own ends the run at once (instead of every later dump timing out)
    [ -z "$APP_PID" ] && return 0
    kill -0 "$APP_PID" 2>/dev/null && return 0
    local rc=0
    wait "$APP_PID" 2>/dev/null || rc=$?
    echo "FAIL the viewer exited unexpectedly (status $rc) at step $1; last lines of its log:"
    tail -n 20 "$APP_LOG"
    APP_PID=""
    echo "GUI TESTS: aborted"
    exit 1
}
dump() { # name
    app_check "$1"
    rm -f "$DICOMVIEW_STATE_FILE"
    xdotool key ctrl+shift+d
    # one frame of software volume rendering can take several seconds on a slow machine
    for i in $(seq 600); do
        [ -s "$DICOMVIEW_STATE_FILE" ] && break
        [ $((i % 150)) -ne 0 ] || xdotool key ctrl+shift+d
        app_check "$1"; sleep 0.1
    done
    sleep 0.05
    cp -f "$DICOMVIEW_STATE_FILE" "$G/$1.json" 2>/dev/null
}
snap() { # on a real desktop only the viewer window, not the other windows of the user
    local w=root; [ "$ORIGIN" = "0 0" ] || w="$WID"
    import -window "$w" "$G/$1.png" 2>/dev/null; cp -f "$G/$1.png" "$OUT/gui_$1.png" 2>/dev/null
}
key() { xdotool key "$@"; sleep 0.3; }

# --- synchronisation with the render loop. ImGui consumes queued input about one event per frame, and a
# loaded machine can drop llvmpipe to a few frames per second, so waits are counted in frames (state
# counters.frames) or poll the state, never fixed sleeps alone.
jget() { python3 -I -c "import json,sys; s=json.load(open(sys.argv[1])); print(eval(sys.argv[2]))" "$G/_sync.json" "$@" 2>/dev/null; }
SPF=0.05   # measured seconds per frame (updated by wf)
wf() { # N: wait until the app has rendered N more frames
    local n="${1:-3}" f0 f t0 t1
    dump _sync; f0=$(jget "int(s['counters']['frames'])"); t0=$(date +%s.%N)
    [ -z "$f0" ] && { sleep 1; return; }
    f=$f0
    for i in $(seq 600); do
        sleep 0.05; dump _sync; f=$(jget "int(s['counters']['frames'])")
        [ -n "$f" ] && [ "$f" -ge $((f0+n)) ] && break
    done
    t1=$(date +%s.%N)
    SPF=$(python3 -I -c "import sys; a=[float(x) for x in sys.argv[1:]]; print('%.3f' % min(1.0, max(0.03, (a[1]-a[0])/max(1, a[3]-a[2]))))" "$t0" "$t1" "$f0" "${f:-$f0}")
}
idle() { # N: sleep for about N frames without touching the keyboard (used where a dump key would interfere)
    sleep "$(python3 -I -c "import sys; print('%.2f' % (0.05 + 1.5 * float(sys.argv[1]) * float(sys.argv[2])))" "$1" "$SPF")"
}
until_state() { # EXPR [TIMEOUT_S [ARG]]: poll the state until the python expression on s is true (ARG is sys.argv[3])
    local end=$((SECONDS + ${2:-60}))
    while [ $SECONDS -lt $end ]; do dump _sync; [ "$(jget "bool($1)" "${3:-}")" = "True" ] && return 0; sleep 0.2; done
    return 1
}
con_type() { # TEXT: type into the console and wait until the whole text is in the input field
    xdotool type --delay 30 "$1"
    until_state "s['ui']['console_input']==sys.argv[3]" 90 "$1"
}
con() { # COMMAND: run a console command and wait until it has executed
    local h0
    dump _sync; h0=$(jget "int(s['ui']['console_history'])")
    con_type "$1"; xdotool key Return   # an input method can deliver typed text after a quick Return
    until_state "s['ui']['console_history']>${h0:-0}" 90
    wf 2
}
# ImGui opens a child menu only after the mouse rested on it for 0.3 s of frame time: wait in time and frames
mmove() { xdotool mousemove "$1" "$2"; wf 2; sleep 0.4; wf 3; }
mclick() { xdotool mousemove "$1" "$2"; sleep 0.1; wf 2; xdotool click 1; wf 3; }
drag() { # BUTTON: drag 500,400 -> 640,450 in steps of a few frames (held modifiers stay down: no dumps)
    xdotool mousemove 500 400 mousedown "$1"; idle 3
    for p in "540 410" "600 440" "640 450"; do xdotool mousemove $p; idle 3; done
    xdotool mouseup "$1"; idle 3
}

stop_app() { app_check stop; kill "$APP_PID" 2>/dev/null; wait "$APP_PID" 2>/dev/null; APP_PID=""; sleep 0.5; }

# ============================================================== session 1: project, keys + mouse
start_app "$PROJ" -v
dump g0
snap start
key KP_8;  dump k_u_p
key KP_2;  dump k_u_m
key KP_4;  dump k_v_p
key KP_6;  dump k_v_m
key KP_7;  dump k_n_p
key KP_9;  dump k_n_m
key shift+KP_8; dump k_fine
xdotool keydown ctrl; sleep 0.2; xdotool key KP_2; sleep 0.2; xdotool keyup ctrl; sleep 0.3; dump k_coarse
key KP_5; dump k_reset
key KP_Add; dump k_tn_p
key KP_Subtract; key KP_Subtract; dump k_tn_m
key KP_5
key Up; dump k_up
key Down; key Down; dump k_down
key KP_5
key Right; dump k_right
key Left; key Left; dump k_left
key KP_5
key KP_Home; dump k_home       # numpad 7 with NumLock off
key KP_Prior; key KP_Prior; dump k_prior   # numpad 9 with NumLock off
key KP_5
key KP_Up; dump k_kpup         # numpad 8 with NumLock off (keysym KP_Up)
key KP_5
key KP_0; dump k_base1
key KP_0; dump k_base2
key KP_0; dump k_base3
key KP_Enter; dump k_clip1
key KP_Decimal; dump k_flip
key KP_Enter; dump k_clip2
key KP_Enter; dump k_clip3
key KP_Enter; dump k_clip4
key KP_Enter; dump k_clip5
key KP_Divide; dump k_stepdec
key KP_Multiply; key KP_Multiply; dump k_stepinc
key g; dump k_g1
key g; dump k_g2
key g; dump k_g3
key l; dump k_l
key l
key h; dump k_h
key Escape; dump k_esc
key F1; dump k_f1
key Escape
key t; dump k_t
snap tissues
key t
key p; dump k_p
snap prefs
key Escape
key b; dump k_b
key i; dump k_i
snap inset
key i
key m; dump k_m
snap mpr
key m
key o; dump k_o
key o
for n in 1 2 3 4 5 6; do key $n; dump k_view$n; done
key 1
key r; dump k_r
# console
key grave; until_state "s['ui']['console']" 60; wf 3; dump k_con_open
con "plane.rotate n 15"
con "prefs.bind plane_rot_u_plus F5"
snap console
key Escape; until_state "not s['ui']['console']" 60
dump k_con_cmd
key KP_5
key F5; dump k_rebound           # new binding works
key KP_8; dump k_oldbind         # old key still bound? (KP_8 no longer rotates about U)
key grave; until_state "s['ui']['console']" 60; wf 3
con_type "prefs.rebind plane_rot_v_plus"; xdotool key Return
idle 10                          # no dump keys now: rebinding captures the next key press
key F6; wf 2                     # interactive rebinding: this key press becomes the binding
dump k_rebind2
key Escape
key KP_5
# file dialog via keyboard and menu
key ctrl+o; dump k_ctrl_o
snap open_dialog
key Escape
mclick 18 9
snap menu_file
mclick 40 32; until_state "s['ui']['open_dialog']" 60
dump m_open
key Escape
xdotool mousemove 640 400
# screenshot keys
key F12; sleep 1
key s; sleep 1
# mouse
key r; wf 3
dump mo0
drag 1; wf 2
dump mo_left
key r
drag 3; wf 2
dump mo_right
key r
drag 2; wf 2
dump mo_middle
key r
key KP_5; wf 2
xdotool keydown ctrl; drag 1; xdotool keyup ctrl; wf 2
dump mo_ctrl_left
key r
xdotool mousemove 640 400; idle 2; xdotool click 4; xdotool click 4; xdotool click 4; wf 3
dump mo_wheel_in
xdotool click 5; xdotool click 5; xdotool click 5; xdotool click 5; xdotool click 5; xdotool click 5; wf 3
dump mo_wheel_out
key r
key KP_5; wf 2
xdotool keydown ctrl; xdotool click 4; idle 2; xdotool click 4; idle 2; xdotool keyup ctrl; wf 3
dump mo_ctrl_wheel
key r
# the window centre: the reset camera looks at the scene centre, so every study has a surface under it
xdotool mousemove 640 400; wf 3; xdotool click --repeat 2 --delay 80 1; wf 3
dump mo_dblclick
# the same Ctrl gestures while another program takes the Ctrl key (GNOME with "locate pointer"). The dump
# hotkey needs Ctrl too, so the grab lasts only for the gesture.
grab_on() {
    python3 -I "$HERE/x11_grab_ctrl.py" > "$W/grab.log" 2>&1 & GRAB_PID=$!
    local i
    for i in $(seq 50); do grep -q ready "$W/grab.log" && return 0; kill -0 "$GRAB_PID" 2>/dev/null || break; sleep 0.1; done
    echo "   Ctrl is already taken by the desktop: tested with its own grab"
}
grab_off() { kill "$GRAB_PID" 2>/dev/null; wait "$GRAB_PID" 2>/dev/null; }
if [ "$DV_WIN" = 0 ]; then
    key r; key KP_5; wf 2; dump gr0
    grab_on; xdotool keydown ctrl; sleep 0.2; drag 1; xdotool keyup ctrl; grab_off; wf 2; dump gr_drag
    key KP_5; wf 2
    grab_on; xdotool keydown ctrl; sleep 0.2; xdotool click 4; idle 2; xdotool click 4; idle 2; xdotool keyup ctrl; grab_off; wf 3; dump gr_wheel
fi
snap final
stop_app

# ============================================================== session 2: volume only (Ctrl+S refusal, Ctrl+Q exit)
start_app "$VOL" -v
dump v0
key g; dump v_g      # label mode must stay refused on a volume
key ctrl+s; dump v_save
snap volume_only
key ctrl+q; sleep 1.5
if kill -0 "$APP_PID" 2>/dev/null; then echo "FAIL Ctrl+Q did not quit"; FAIL=$((FAIL+1)); else echo "PASS Ctrl+Q quits"; PASS=$((PASS+1)); fi
APP_PID=""

# ============================================================== session 3: synthetic project - display modes, bone display,
#                                                                  dialogs, isolation pick, inset paint, undo/redo (keys + menus)
start_app "$SYN" -v
dump s3_0
key v; dump s3_v1                      # V: mesh -> volume
key v; dump s3_v2                      # V: -> hybrid
snap s3_hybrid
key v; dump s3_v3                      # V: -> mesh
mclick 70 9; mmove 75 100; mmove 90 195
snap s3_menu_display
mclick 240 212; until_state "s['volume']['display']=='volume'" 60; dump s3_m_volume     # View > Display > Volume
mclick 70 9; mmove 75 100; mmove 90 195
mclick 240 229; until_state "s['volume']['display']=='hybrid'" 60; dump s3_m_hybrid     # View > Display > Hybrid
xdotool mousemove 640 400; wf 2
key v; dump s3_v4                      # V: hybrid -> mesh
key shift+b; dump s3_outline           # Shift+B bone outline
key shift+e; dump s3_edge              # Shift+E edge-enhanced gray
mclick 70 9; mmove 75 100; mmove 90 229
snap s3_menu_bone
mclick 250 280; until_state "s['bone']['field_active']" 90; dump s3_m_field        # View > Bone display > Bone field surface
xdotool mousemove 640 400; wf 2
key ctrl+e; wf 2; dump s3_dlg_model    # Ctrl+E export 3D model dialog
snap s3_dialog_model
key Escape; wf 2; dump s3_dlg_closed
key ctrl+shift+e; wf 2; dump s3_dlg_view   # Ctrl+Shift+E export view dialog
snap s3_dialog_view
key Escape; wf 2
mclick 25 9; mclick 60 105; until_state "s['dialogs']['export_model']" 60; dump s3_m_model   # File > Export 3D model...
key Escape; wf 2
mclick 233 9; mclick 280 71; until_state "s['dialogs']['isolate']" 60; dump s3_m_isolate   # Tools > Isolate / edit labels...
snap s3_isolate_window
key Escape; wf 2
key 1; wf 3                            # anterior view
key shift+i; dump s3_pickmode          # Shift+I pick mode
xdotool mousemove 640 420; wf 2; xdotool click 1; until_state "s['isolate']['active'] and s['isolate']['voxels']>0" 90; wf 2; dump s3_picked
xdotool mousemove 640 400
key i; wf 2                            # inset
key grave; until_state "s['ui']['console']" 60; wf 3
for c in "paint.class csf" "paint.radius 3" "paint.mode paint"; do con "$c"; done
key Escape; until_state "not s['ui']['console']" 60; wf 3
dump s3_inset
read IX IY IW IH < <(python3 -I -c "import json,sys; r=json.load(open(sys.argv[1]))['ui']['inset_rect']; print(*[int(v) for v in r])" "$G/s3_inset.json" 2>/dev/null || echo "0 0 0 0")
if [ "${IW:-0}" -gt 20 ]; then
    x0=$((IX+IW*3/10)); x1=$((IX+IW*6/10)); y=$((IY+IH*8/10))
    xdotool mousemove $x0 $y; wf 2; xdotool mousedown 1; idle 3
    for t in 1 2 3 4 5 6; do xdotool mousemove $((x0+(x1-x0)*t/6)) $y; idle 2; done
    xdotool mouseup 1; until_state "s['paint']['undo_depth']>=1" 60; wf 3
fi
dump s3_painted
snap s3_paint
xdotool mousemove 640 300
key ctrl+z; wf 3; dump s3_undo        # Ctrl+Z
key ctrl+y; wf 3; dump s3_redo        # Ctrl+Y
stop_app

# ============================================================== session 4: CT project - window presets (W key, menu), HU in the HUD
if [ -f "$CTP/project.json" ]; then
    start_app "$CTP" -v
    dump c4_0
    key w; dump c4_w1                  # W: next window preset
    key w; dump c4_w2
    mclick 70 9; mmove 75 100; mmove 90 212
    snap c4_menu_window
    xdotool key Escape; wf 2
    key v; until_state "s['volume']['visible']" 60; wf 3; dump c4_vol   # volume rendering on the CT
    snap c4_volume
    key F12; sleep 1
    stop_app
else
    echo "FAIL no CT project for the GUI session"; FAIL=$((FAIL+1))
fi

# ============================================================== assertions
cat > "$W/g.chk" <<'EOS'
start: sagittal default plane, project loaded	g0	s['project']['has_labels'] and s['plane']['base']=='sagittal' and s['render']['headless']==False
KP_8 rotates about U (+5)	k_u_p	near(s['plane']['angle_u'],5,0.01)
KP_2 rotates back	k_u_m	near(s['plane']['angle_u'],0,0.01)
KP_4 rotates about V (+5)	k_v_p	near(s['plane']['angle_v'],5,0.01)
KP_6 rotates back	k_v_m	near(s['plane']['angle_v'],0,0.01)
KP_7 roll +	k_n_p	near(abs(s['plane']['roll']),5,0.01)
KP_9 roll back	k_n_m	near(s['plane']['roll'],0,0.01)
Shift+KP_8 fine step (x0.2)	k_fine	near(s['plane']['angle_u'],1,0.01)
Ctrl+KP_2 coarse step (x5)	k_coarse	near(s['plane']['angle_u'],1-25,0.01)
KP_5 resets plane	k_reset	near(s['plane']['angle_u'],0,0.01) and vnear(s['plane']['center'],s['project']['scene_center'],0.01)
KP_Add translates +n	k_tn_p	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['normal']),2,0.01)
KP_Subtract x2 translates -n (net -2)	k_tn_m	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['normal']),-2,0.01)
Up translates +V	k_up	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['v']),2,0.01)
Down x2 translates -V (net -2)	k_down	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['v']),-2,0.01)
Right translates +U	k_right	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['u']),2,0.01)
Left x2 translates -U (net -2)	k_left	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['u']),-2,0.01)
KP_Home (numpad 7, NumLock off) rolls	k_home	near(abs(s['plane']['roll']),5,0.01)
KP_Prior x2 (numpad 9, NumLock off)	k_prior	near(s['plane']['roll'],-d['k_home']['plane']['roll'],0.01)
KP_Up (numpad 8, NumLock off)	k_kpup	near(s['plane']['angle_u'],5,0.01)
KP_0 -> axial	k_base1	s['plane']['base']=='axial'
KP_0 -> coronal	k_base2	s['plane']['base']=='coronal'
KP_0 -> sagittal	k_base3	s['plane']['base']=='sagittal'
KP_Enter -> above	k_clip1	s['clip']['mode']=='above'
KP_Decimal flips -> below	k_flip	s['clip']['mode']=='below'
KP_Enter -> slab	k_clip2	s['clip']['mode']=='slab'
KP_Enter -> ghost	k_clip3	s['clip']['mode']=='ghost'
KP_Enter -> off	k_clip4	s['clip']['mode']=='off'
KP_Enter -> above (cycle)	k_clip5	s['clip']['mode']=='above'
KP_Divide decreases steps	k_stepdec	near(s['plane']['rot_step'],4,0.01) and near(s['plane']['trans_step'],1.6,0.01)
KP_Multiply x2 increases steps	k_stepinc	near(s['plane']['rot_step'],6.25,0.01) and near(s['plane']['trans_step'],2.5,0.01)
G -> label	k_g1	s['slice']['mode']=='label'
G -> blend	k_g2	s['slice']['mode']=='blend'
G -> gray	k_g3	s['slice']['mode']=='gray'
L hides legend	k_l	not s['ui']['legend']
H opens help	k_h	s['ui']['help']
Esc closes help	k_esc	not s['ui']['help']
F1 opens help	k_f1	s['ui']['help']
T opens tissue panel	k_t	s['ui']['tissue_panel']
P opens preferences	k_p	s['ui']['prefs_dialog']
B bbox	k_b	s['ui']['bbox']
I inset	k_i	s['ui']['inset']
M meshes off	k_m	not s['ui']['meshes']
O ortho	k_o	s['camera']['ortho']
key 1 anterior	k_view1	vnear(s['camera']['back'],[0,-1,0])
key 2 posterior	k_view2	vnear(s['camera']['back'],[0,1,0])
key 3 left	k_view3	vnear(s['camera']['back'],[1,0,0])
key 4 right	k_view4	vnear(s['camera']['back'],[-1,0,0])
key 5 superior	k_view5	vnear(s['camera']['back'],[0,0,1])
key 6 inferior	k_view6	vnear(s['camera']['back'],[0,0,-1])
R resets camera	k_r	s['camera']['view']=='default' and not s['camera']['ortho']
backquote opens console	k_con_open	s['ui']['console']
console command moved plane	k_con_cmd	near(abs(s['plane']['roll']),15,0.01)
console bound F5 and Escape closed console	k_con_cmd	s['prefs']['keys']['plane_rot_u_plus']=='F5' and not s['ui']['console']
rebound key F5 works	k_rebound	near(s['plane']['angle_u'],s['plane']['rot_step'],0.01)
old key KP_8 no longer rotates about U	k_oldbind	near(s['plane']['angle_u'],d['k_rebound']['plane']['angle_u'],0.01)
interactive rebind captured next key	k_rebind2	s['prefs']['keys']['plane_rot_v_plus']=='F6' and s['ui']['rebinding']==''
Ctrl+O opens file dialog	k_ctrl_o	s['ui']['open_dialog']
menu File > Open... clicked	m_open	s['ui']['open_dialog']
left drag rotates camera	mo_left	not vnear(s['camera']['back'],d['mo0']['camera']['back'],0.01) and near(norm(s['camera']['back']),1)
right drag pans	mo_right	not vnear(s['camera']['target'],d['mo0']['camera']['target'],0.01) and vnear(s['camera']['back'],d['mo0']['camera']['back'],1e-6)
middle drag pans	mo_middle	not vnear(s['camera']['target'],d['mo0']['camera']['target'],0.01)
ctrl+left drag rotates plane not camera	mo_ctrl_left	not vnear(s['plane']['normal'],d['k_reset']['plane']['normal'],0.01) and vnear(s['camera']['back'],d['mo0']['camera']['back'],1e-6)
wheel zooms in	mo_wheel_in	s['camera']['distance']<d['mo0']['camera']['distance']
wheel zooms out	mo_wheel_out	s['camera']['distance']>d['mo_wheel_in']['camera']['distance']
ctrl+wheel moves plane along normal	mo_ctrl_wheel	abs(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['normal']))>0.5
double-click recenters on picked point	mo_dblclick	not vnear(s['camera']['target'],d['mo0']['camera']['target'],0.01) and s['probe']['valid'] and 'outside volume' not in s['probe']['text']
volume-only: G keeps gray (no labels)	v_g	s['slice']['mode']=='gray' and not s['project']['has_labels']
volume-only: Ctrl+S reaches project.save (refused)	v_save	s['counters']['errors']>=1
V: mesh -> volume	s3_v1	s['volume']['display']=='volume' and s['volume']['visible']
V: volume -> hybrid	s3_v2	s['volume']['display']=='hybrid'
V: hybrid -> mesh	s3_v3	s['volume']['display']=='mesh'
V after the menu: hybrid -> mesh	s3_v4	s['volume']['display']=='mesh'
menu View > Display > Volume	s3_m_volume	s['volume']['display']=='volume'
menu View > Display > Hybrid	s3_m_hybrid	s['volume']['display']=='hybrid'
Shift+B bone outline	s3_outline	s['bone']['outline'] and not d['s3_0']['bone']['outline']
Shift+E edge-enhanced gray	s3_edge	s['bone']['edge']
menu View > Bone display > Bone field surface (field_BONE file)	s3_m_field	s['bone']['field'] and s['bone']['field_active'] and s['bone']['field_source']=='file:BONE'
Ctrl+E opens the export 3D model dialog	s3_dlg_model	s['dialogs']['export_model']
Escape closes the new dialogs	s3_dlg_closed	not s['dialogs']['export_model'] and not s['dialogs']['export_view']
Ctrl+Shift+E opens the export view dialog	s3_dlg_view	s['dialogs']['export_view']
menu File > Export 3D model...	s3_m_model	s['dialogs']['export_model']
menu Tools > Isolate / edit labels...	s3_m_isolate	s['dialogs']['isolate']
Shift+I isolation pick mode	s3_pickmode	s['isolate']['pick_mode']
click in 3D isolates the structure under the cursor	s3_picked	s['isolate']['active'] and s['isolate']['voxels']>0 and not s['isolate']['pick_mode']
paint mode + inset visible	s3_inset	s['paint']['mode']=='paint' and s['ui']['inset'] and s['ui']['inset_rect'][2]>20
mouse drag on the inset paints	s3_painted	s['paint']['edited_voxels']>0 and s['paint']['undo_depth']>=1
Ctrl+Z undoes the stroke	s3_undo	s['paint']['edited_voxels']<d['s3_painted']['paint']['edited_voxels'] and s['paint']['redo_depth']>=1
Ctrl+Y redoes it	s3_redo	s['paint']['edited_voxels']==d['s3_painted']['paint']['edited_voxels']
CT: W selects a window preset	c4_w1	s['window']['preset']!='' and s['window']['preset'] in s['window']['presets'] and s['window']['units']=='HU'
CT: W again moves to the next preset	c4_w2	s['window']['preset']!=d['c4_w1']['window']['preset']
CT: V volume rendering	c4_vol	s['volume']['display']=='volume' and s['volume']['visible']
EOS
[ "$DV_WIN" = 1 ] || cat >> "$W/g.chk" <<'EOS'
Ctrl taken by the desktop: ctrl+left drag still rotates the plane	gr_drag	not vnear(s['plane']['normal'],d['gr0']['plane']['normal'],0.01) and vnear(s['camera']['back'],d['gr0']['camera']['back'],1e-6)
Ctrl taken by the desktop: ctrl+wheel still moves the plane	gr_wheel	abs(dot(sub(s['plane']['center'],d['gr0']['plane']['center']),s['plane']['normal']))>0.5 and near(s['camera']['distance'],d['gr0']['camera']['distance'],1e-6)
EOS
out=$(python3 -I "$HERE/chk.py" "$G" "$W/g.chk")
echo "$out" | grep -v '^PASS'
P=$(echo "$out" | grep -c '^PASS'); F=$(echo "$out" | grep -c '^FAIL')
PASS=$((PASS+P)); FAIL=$((FAIL+F))
n=$(ls "$W/shots"/*.png 2>/dev/null | wc -l)
if [ "$n" -ge 2 ]; then echo "PASS F12 and S saved $n screenshots into the configured dir"; PASS=$((PASS+1)); else echo "FAIL screenshots saved: $n"; FAIL=$((FAIL+1)); fi
for s in start tissues prefs inset mpr console open_dialog menu_file final volume_only s3_hybrid s3_menu_display s3_menu_bone \
         s3_dialog_model s3_dialog_view s3_isolate_window s3_paint c4_menu_window c4_volume; do
    if [ -s "$G/$s.png" ]; then PASS=$((PASS+1)); else echo "FAIL xdotool screenshot $s"; FAIL=$((FAIL+1)); fi
done
echo
[ "${KEEP_TMP:-0}" = 1 ] || find "$TMP" -mindepth 1 -delete 2>/dev/null
echo "GUI TESTS: pass=$PASS fail=$FAIL"
[ "$FAIL" -eq 0 ]
