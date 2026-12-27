#!/usr/bin/env bash
# run_gui_tests_mac.sh - macOS GUI suite: dicomview in REAL visible windows of the logged-in desktop session
# (macOS counterpart of run_gui_tests.sh, which drives Xvfb with xdotool).
#   part 1  scripted window sessions (--window --script): every dialog / panel through its ui.* command, all
#           display modes (GLSL 150 GPU ray marcher + CPU fallback), CT window presets, MRI bone display,
#           isolation / ROI / paint / undo / islands / holes, 3D model export in every format (re-imported with
#           the core readers), view export (current, tiled 6000x4000, plane, figure), screenshots, window
#           resize and Retina (HiDPI) framebuffer scaling, series picker, --cpu-volume, --glsl 330 / 150
#   part 2  real keyboard and mouse input (--window --repl): keys through System Events (osascript), mouse
#           through CoreGraphics events (osascript -l JavaScript); state dumps through the REPL. Needs the
#           Accessibility permission for the process that runs osascript (sshd / Terminal); skipped with a
#           message when macOS refuses.
# Env: DICOMVIEW, DICOMPROC, TEST_VIEWER_CORE, DICOMVIEW_TEST_DICOM (MR study), DICOMVIEW_TEST_CT (CT study),
#      OUT (default out/gui_test; results in $OUT/gui_mac), DICOMVIEW_TEST_TMP (default out/tmp_test, shared with
#      run_cli_tests.sh: projects cache/ ct/ synth/ are reused), DV_TEST_TIMEOUT (seconds per viewer run),
#      MAC_GUI_SOFTWARE=1 = the viewer uses the slow Apple software renderer (virtual machine without a GPU),
#      part 1 with coarse volume rays, part 2 skipped,
#      MAC_GUI_NO_INPUT=1 skips part 2, MAC_GUI_PARTS=1 / 2 runs one part only, MAC_GUI_SCREEN="W H" = screen size (default: asked), MAC_GUI_SERIES_DIR = small DICOM study for the series picker.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
DICOMVIEW="${DICOMVIEW:-$ROOT/build-mac/dicomview}"
DICOM="${DICOMVIEW_TEST_DICOM:-$ROOT/local/data/mri_lumbar}"
OUT="${OUT:-$ROOT/out/gui_test}"
TMP="${DICOMVIEW_TEST_TMP:-$ROOT/out/tmp_test}"
PROJ="${DICOMVIEW_TEST_PROJECT:-$TMP/cache}"
VOL="${DICOMVIEW_TEST_VOLUME:-$TMP/volumes/t2.nii.gz}"
SYN="$TMP/synth"
CTP="$TMP/ct"
BIN_DIR="$(cd "$(dirname "$DICOMVIEW")" 2>/dev/null && pwd)"
DICOMPROC="${DICOMPROC:-$BIN_DIR/dicomproc}"
VCORE="${TEST_VIEWER_CORE:-$BIN_DIR/tests/test_viewer_core}"
G="$OUT/gui_mac"      # state JSON, screenshots, logs (kept)
W="$TMP/macwork"      # scripts, exports, fifo (removed at the end)
TMO="${DV_TEST_TIMEOUT:-1200}"
IMG="python3 -I $HERE/imgtool.py"
export DICOMVIEW_NO_PRIME=1

[ "$(uname -s)" = Darwin ] || { echo "SKIP run_gui_tests_mac.sh runs on macOS only"; exit 77; }
launchctl print "gui/$(id -u)" >/dev/null 2>&1 || { echo "SKIP no logged-in desktop session for $(id -un): windows cannot open"; exit 77; }
[ -x "$DICOMVIEW" ] || { echo "no binary $DICOMVIEW"; exit 2; }

tmo() { # SECONDS CMD...
    local s="$1"; shift
    if command -v timeout >/dev/null 2>&1; then timeout "$s" "$@"
    elif command -v gtimeout >/dev/null 2>&1; then gtimeout "$s" "$@"
    else perl -e 'alarm shift @ARGV; exec @ARGV or exit 127' "$s" "$@"; fi
}
PASS=0; FAIL=0; SKIP=0
ok() { echo "PASS $1"; PASS=$((PASS+1)); }
bad() { echo "FAIL $1"; FAIL=$((FAIL+1)); }
skip() { echo "SKIP $1"; SKIP=$((SKIP+1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1 :: $2"; fi; }
expect_rc() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1 (rc $3, expected $2)"; fi; }
expect_file() { if [ -s "$2" ]; then ok "$1"; else bad "$1 (missing $2)"; fi; }
chk() { # assertions file (chk.py format, checkpoints in $G)
    local out
    out=$(python3 -I "$HERE/chk.py" "$G" "$1")
    echo "$out" | grep -v '^PASS' | grep -v '^RESULT'
    PASS=$((PASS+$(echo "$out" | grep -c '^PASS'))); FAIL=$((FAIL+$(echo "$out" | grep -c '^FAIL')))
}
wh() { $IMG wh "$1" 2>/dev/null; }
jq1() { python3 -I -c "import json,sys; s=json.load(open(sys.argv[1])); print(eval(sys.argv[2]))" "$1" "$2" 2>/dev/null; }
model_items() { "$VCORE" read_model "$1" 2>/dev/null | awk '/^items/ {print $2}'; }
kill_viewers() { pkill -f -- "--prefs $W/prefs.json" 2>/dev/null; true; }

mkdir -p "$G" "$W/shots" "$W/x"
find "$G" -maxdepth 1 -type f \( -name '*.json' -o -name '*.png' -o -name '*.log' -o -name '*.txt' \) -delete
find "$W" -type f -delete
kill_viewers
trap 'kill_viewers; exec 3>&- 2>/dev/null' EXIT

# ---------------------------------------------------------------- prerequisites (shared with run_cli_tests.sh)
if [ ! -f "$PROJ/project.json" ]; then
    echo "== building the MR test project from $DICOM (once)"
    tmo 3600 "$DICOMVIEW" --headless --no-prefs "$DICOM" --cache "$PROJ" --dump-state "$W/build.json" > "$G/mr_build.log" 2>&1
    expect_rc "MR project build" 0 $?
fi
[ -f "$PROJ/project.json" ] || { echo "no MR project at $PROJ"; exit 1; }
if [ ! -s "$VOL" ]; then mkdir -p "$(dirname "$VOL")"; cp -f "$PROJ/ch_T2.nii.gz" "$VOL" 2>/dev/null || cp -f "$(ls "$PROJ"/ch_*.nii.gz | head -1)" "$VOL"; fi
[ -f "$SYN/project.json" ] || "$VCORE" make_project "$SYN" > "$G/synth.log" 2>&1 || { echo "cannot create the synthetic project"; exit 1; }
if [ ! -f "$CTP/project.json" ]; then
    CTDIR="${DICOMVIEW_TEST_CT:-}"; CTSTACK=""
    base="$(dirname "$DICOM")"
    if [ -z "$CTDIR" ]; then
        if [ -d "$base/ct_temporal_a" ]; then CTDIR="$base/ct_temporal_a"; CTSTACK="--stack HU=3";
        elif [ -d "$ROOT/testdata/ct_foot_01" ]; then CTDIR="$ROOT/testdata/ct_foot_01"; fi
    fi
    if [ -n "$CTDIR" ]; then
        echo "== building the CT test project from $(basename "$CTDIR") (once)"
        tmo 3600 "$DICOMPROC" build "$CTDIR" --out "$CTP" $CTSTACK --no-exports > "$G/ct_build.log" 2>&1
        expect_rc "CT project build" 0 $?
    fi
fi
HAVE_CT=0; [ -f "$CTP/project.json" ] && HAVE_CT=1
SERIES_DIR="${MAC_GUI_SERIES_DIR:-$ROOT/testdata/mr_knee_01}"

# MAC_GUI_SOFTWARE=1: the same checks with coarse volume rays and fewer triangles on the screen
TRIS=1500000; [ -z "${MAC_GUI_SOFTWARE:-}" ] || TRIS=150000
cat > "$W/prefs.json" <<EOF
{"screenshot.dir": "$W/shots", "view.max_display_tris": $TRIS}
EOF

PARTS="${MAC_GUI_PARTS:-12}"
# window sizes of part 1 that fit the screen (macOS makes a window smaller than asked otherwise)
WW=1280; WH=800; RW=1500; RH=900
SCREEN="${MAC_GUI_SCREEN:-$(osascript -l JavaScript -e "ObjC.import('CoreGraphics'); var b=\$.CGDisplayBounds(\$.CGMainDisplayID()); b.size.width+' '+b.size.height" 2>/dev/null)}"
if [ "${SCREEN%% *}" -lt $RW ] 2>/dev/null || [ "${SCREEN##* }" -lt $((RH+100)) ] 2>/dev/null; then WW=960; WH=600; RW=1000; RH=640; fi
echo "   screen $SCREEN points, windows ${WW}x$WH and ${RW}x$RH"
if [ "${PARTS#*1}" != "$PARTS" ]; then
# ================================================================ part 1: scripted window sessions
win_session() { # NAME PATH SCRIPT [extra dicomview args]: one visible window, the script ends with quit
    local name="$1" path="$2" script="$3"; shift 3
    echo "quit" >> "$script"
    if [ -n "${MAC_GUI_SOFTWARE:-}" ]; then { echo "volume.quality 0.25 0.2"; cat "$script"; } > "$script.soft"; script="$script.soft"; fi
    tmo "$TMO" "$DICOMVIEW" --window --prefs "$W/prefs.json" --size ${WW}x$WH -v "$@" --script "$script" "$path" > "$G/$name.log" 2>&1
    local rc=$?
    kill_viewers
    expect_rc "window session $name (exit code)" 0 $rc
    grep -E 'ERROR|GL error|shader|failed' "$G/$name.log" | head -5
}

# ---------------------------------------------------------------- A. MR project: dialogs, display modes, bone, exports, HiDPI
X="$W/x"
cat > "$W/a.txt" <<EOS
wait frames 5
state.dump $G/a0.json
screenshot $G/a_start.png
ui.tissues 1
wait frames 3
state.dump $G/a_dlg_tissues.json
screenshot $G/a_dlg_tissues.png
ui.tissues 0
ui.prefs 1
ui.prefs_settings 1
wait frames 3
state.dump $G/a_dlg_prefs.json
screenshot $G/a_dlg_prefs.png
prefs.rebind plane_rot_v_plus
wait frames 3
state.dump $G/a_dlg_rebind.json
screenshot $G/a_dlg_rebind.png
ui.close
ui.close
state.dump $G/a_rebind_cancel.json
ui.export_model 1
wait frames 3
state.dump $G/a_dlg_export_model.json
screenshot $G/a_dlg_export_model.png
ui.export_model 0
ui.export_view 1
wait frames 3
state.dump $G/a_dlg_export_view.json
screenshot $G/a_dlg_export_view.png
figure.layout rows=2 cols=2 panels=3d,axial,coronal,sagittal
figure.preview
wait frames 3
state.dump $G/a_dlg_figure.json
screenshot $G/a_dlg_figure.png
ui.export_view 0
ui.isolate 1
wait frames 3
state.dump $G/a_dlg_isolate.json
screenshot $G/a_dlg_isolate.png
ui.isolate 0
ui.display 1
wait frames 3
state.dump $G/a_dlg_display.json
screenshot $G/a_dlg_display.png
ui.display 0
ui.open 1
wait frames 3
state.dump $G/a_dlg_open.json
screenshot $G/a_dlg_open.png
ui.open 0
ui.console 1
help camera.view
wait frames 3
state.dump $G/a_dlg_console.json
screenshot $G/a_dlg_console.png
ui.console 0
ui.help 1
wait frames 3
state.dump $G/a_dlg_help.json
screenshot $G/a_dlg_help.png
ui.help 0
ui.inset 1
plane.cap on
slice.mode blend
wait frames 3
state.dump $G/a_inset.json
screenshot $G/a_inset.png
ui.inset 0
plane.cap auto
slice.mode gray
view.display volume
volume.mode label
wait frames 3
state.dump $G/a_vr_label.json
screenshot $G/a_vr_label.png
volume.mode intensity
volume.tf mr_generic
wait frames 3
state.dump $G/a_vr_int.json
screenshot $G/a_vr_int.png
volume.mode mip
volume.tf window
wait frames 3
state.dump $G/a_vr_mip.json
screenshot $G/a_vr_mip.png
view.display hybrid
volume.mode label
clip.mode slab
clip.slab 30
wait frames 3
state.dump $G/a_vr_hybrid.json
screenshot $G/a_vr_hybrid.png
volume.cpu 1
wait frames 4
state.dump $G/a_vr_cpu.json
screenshot $G/a_vr_cpu.png
volume.cpu 0
clip.mode off
view.display mesh
plane.base axial
clip.mode above
slice.mode gray
bone.outline 1
bone.outline_color 255 0 0
bone.outline_width 3
bone.edge 1
bone.edge_strength 1.5
wait frames 3
state.dump $G/a_bone.json
screenshot $G/a_bone.png
bone.outline 0
bone.edge 0
bone.field 1
wait jobs
wait frames 3
state.dump $G/a_field.json
screenshot $G/a_field.png
bone.field 0
clip.mode off
plane.base sagittal
export.model $X/m.glb tissues=marrow_fatty,csf
wait jobs
export.model $X/m.gltf tissues=marrow_fatty,csf
wait jobs
export.model $X/m.obj tissues=marrow_fatty,csf
wait jobs
export.model $X/m.stl tissues=marrow_fatty,csf
wait jobs
export.model $X/m.ply tissues=marrow_fatty,csf
wait jobs
export.model $X/m.3mf tissues=marrow_fatty,csf
wait jobs
state.dump $G/a_model.json
export.view $X/v_cur.png legend=tr
state.dump $G/a_view_cur.json
export.max_tile 2048
camera.ortho 1
export.view $X/v_6k.png w=6000 h=4000 legend=tr scalebar=1 cube=1 title=MR
state.dump $G/a_view_6k.json
export.max_tile 0
camera.ortho 0
export.view $X/v_small.png w=800 h=600 legend=tr
export.view $X/v_small_nolegend.png w=800 h=600
export.view $X/v_plane.png view=plane w=800 h=800 legend=tr scalebar=1 orient=1
state.dump $G/a_view_plane.json
export.figure $X/fig.png rows=2 cols=2 panels=3d,axial,coronal,sagittal titles=3D,Axial,Coronal,Sagittal size=400x400 title=MR legend=right
state.dump $G/a_fig.json
screenshot $G/a_shot.png
screenshot
wait frames 4
window.size 900 600
wait frames 6
state.dump $G/a_resized.json
screenshot $G/a_resized.png
window.size $RW $RH
wait frames 6
state.dump $G/a_resized2.json
screenshot $G/a_resized2.png
EOS
win_session A "$PROJ" "$W/a.txt"
cat > "$W/a.chk" <<EOS
real window, GL 4.1 core with GLSL 150, project loaded	a0	not s['render']['headless'] and s['render']['glsl']=='#version 150' and s['project']['has_labels'] and s['render']['gl_version'][:1] in '34'
HiDPI: framebuffer = window size x scale	a0	s['render']['size'][0]==round(s['render']['window_size'][0]*s['render']['framebuffer_scale']) and s['render']['size'][1]==round(s['render']['window_size'][1]*s['render']['framebuffer_scale'])
HiDPI: window size is the requested ${WW}x$WH	a0	s['render']['window_size'][:2]==[$WW,$WH]
HiDPI: font atlas rasterized at the framebuffer scale (crisp text)	a0	near(s['render']['font_density'],max(1.0,s['render']['framebuffer_scale']),0.01)
tissue panel	a_dlg_tissues	s['ui']['tissue_panel']
preferences dialog	a_dlg_prefs	s['ui']['prefs_dialog']
key rebinding waits for a key	a_dlg_rebind	s['ui']['rebinding']=='plane_rot_v_plus' and s['ui']['prefs_dialog']
ui.close cancels the rebinding, then closes the dialogs	a_rebind_cancel	s['ui']['rebinding']=='' and not s['ui']['prefs_dialog']
export 3D model dialog	a_dlg_export_model	s['ui']['export_model_dialog']
export view dialog	a_dlg_export_view	s['ui']['export_view_dialog']
figure builder tab with preview	a_dlg_figure	s['ui']['export_view_dialog'] and s['figure']['panels']==4 and s['figure']['preview'][0]>0
isolation / ROI / paint window	a_dlg_isolate	s['ui']['isolate_window']
display settings window	a_dlg_display	s['ui']['display_window']
file open dialog	a_dlg_open	s['ui']['open_dialog']
console	a_dlg_console	s['ui']['console'] and s['ui']['console_history']>=0
help overlay	a_dlg_help	s['ui']['help']
2D inset	a_inset	s['ui']['inset'] and s['ui']['inset_rect'][2]>20
GPU volume rendering, label mode	a_vr_label	s['volume']['display']=='volume' and s['volume']['mode']=='label' and s['volume']['path']=='gpu' and s['volume']['gpu_error']=='' and s['volume']['renders']>0
GPU volume rendering, intensity TF mr_generic	a_vr_int	s['volume']['mode']=='intensity' and s['volume']['tf']=='mr_generic' and s['volume']['path']=='gpu' and s['volume']['tf_error']==''
GPU MIP with the window TF	a_vr_mip	s['volume']['mode']=='mip' and s['volume']['tf']=='window' and s['volume']['path']=='gpu'
hybrid + slab clip	a_vr_hybrid	s['volume']['display']=='hybrid' and s['clip']['mode']=='slab' and s['volume']['path']=='gpu'
CPU ray caster fallback	a_vr_cpu	s['volume']['path']=='cpu' and s['volume']['cpu_forced'] and s['volume']['cpu_last_ms']>0
bone outline + edge	a_bone	s['bone']['outline'] and s['bone']['edge'] and s['bone']['outline_color']==[1,0,0] and near(s['bone']['edge_strength'],1.5)
bone field surface	a_field	s['bone']['field_active'] and s['bone']['field_triangles']>1000
model export (last: 3MF)	a_model	s['export']['kind']=='model' and s['export']['ok'] and s['counters']['errors']==0
current view export = framebuffer size	a_view_cur	s['export']['ok'] and s['export']['width']==s['render']['size'][0] and s['export']['height']==s['render']['size'][1] and s['export']['legend_entries']>=2
tiled 6000x4000 export with legend + scale bar + cube	a_view_6k	s['export']['ok'] and s['export']['width']==6000 and s['export']['height']==4000 and s['export']['tiles']>=6 and s['export']['legend_entries']>=2
plane export with legend, scale bar, orientation	a_view_plane	s['export']['ok'] and s['export']['width']==800
multi-panel figure	a_fig	s['export']['kind']=='figure' and s['export']['ok'] and s['export']['panels']==4
window.size 900x600: window and HiDPI framebuffer follow	a_resized	s['render']['window_size'][:2]==[900,600] and s['render']['size'][0]==round(900*s['render']['framebuffer_scale']) and s['render']['size'][1]==round(600*s['render']['framebuffer_scale'])
window.size ${RW}x$RH	a_resized2	s['render']['window_size'][:2]==[$RW,$RH] and s['render']['size'][0]==round($RW*s['render']['framebuffer_scale'])
no command errors in session A	a_resized2	s['counters']['errors']==0
EOS
chk "$W/a.chk"
FB=$(jq1 "$G/a0.json" "'%dx%d' % tuple(s['render']['size'][:2])")
SC=$(jq1 "$G/a0.json" "s['render']['framebuffer_scale']")
echo "   window ${WW}x$WH, framebuffer $FB, scale $SC, GL $(jq1 "$G/a0.json" "s['render']['gl_renderer']+' / '+s['render']['gl_version']")"
check "window screenshot = framebuffer size ($FB)" "[ \"\$(wh $G/a_shot.png)\" = \"$FB\" ]"
n=$(ls "$W/shots"/*.png 2>/dev/null | wc -l | tr -d ' ')
f=$(ls "$W/shots"/*.png 2>/dev/null | head -1)
check "screenshot without a file (F12 / S action) saved into screenshot.dir at framebuffer size" "[ \"$n\" -ge 1 ] && [ \"\$(wh \"$f\")\" = \"$FB\" ]"
cp -f "$f" "$G/a_f12.png" 2>/dev/null
FB2=$(jq1 "$G/a_resized.json" "'%dx%d' % tuple(s['render']['size'][:2])")
check "resized window screenshot = new framebuffer size ($FB2)" "[ \"\$(wh $G/a_resized.png)\" = \"$FB2\" ]"
CROP="40%x60%+30%+20%"
for f in a_start a_vr_label a_vr_int a_vr_mip a_vr_hybrid a_vr_cpu; do
    n=$($IMG nonbg "$G/$f.png" "$CROP"); tot=$(python3 -I -c "import sys; print(int(0.24*float(sys.argv[1].split('x')[0])*float(sys.argv[1].split('x')[1])))" "$FB")
    check "$f: rendering covers the view centre ($n of $tot px)" "[ \"${n:-0}\" -gt $((tot/20)) ]"
done
n=$($IMG diff_count "$G/a_vr_label.png" "$G/a_vr_int.png" "$CROP"); check "label and intensity renderings differ ($n px)" "[ \"${n:-0}\" -gt 10000 ]"
n=$($IMG diff_count "$G/a_vr_mip.png" "$G/a_vr_int.png" "$CROP"); check "MIP and intensity renderings differ ($n px)" "[ \"${n:-0}\" -gt 10000 ]"
# thin lines: the number of pixels depends on the window size, but without the outline nothing is pure red
n0=$($IMG color_count "$G/a_field.png" "100%x100%+0+0" 255 0 0)
n=$($IMG color_count "$G/a_bone.png" "100%x100%+0+0" 255 0 0)
check "bone outline drawn in red in the window ($n px, without outline $n0 px)" "[ \"${n:-0}\" -ge 10 ] && [ \"${n0:-1}\" -eq 0 ]"
for fmt in glb gltf obj ply 3mf; do check "export.model .$fmt re-imports with 2 items" "[ \"\$(model_items $X/m.$fmt)\" = 2 ]"; done
check "export.model .stl: one file per tissue" "[ \"\$(model_items $X/m_marrow_fatty.stl)\" = 1 ] && [ \"\$(model_items $X/m_csf.stl)\" = 1 ]"
check "current view PNG = framebuffer size" "[ \"\$(wh $X/v_cur.png)\" = \"$FB\" ]"
check "tiled export PNG 6000x4000" "[ \"\$(wh $X/v_6k.png)\" = 6000x4000 ]"
check "plane export 800x800" "[ \"\$(wh $X/v_plane.png)\" = 800x800 ]"
n=$($IMG diff_count "$X/v_small.png" "$X/v_small_nolegend.png" "320x240+480+0"); check "legend drawn top-right in the export ($n px)" "[ \"${n:-0}\" -gt 800 ]"
check "figure PNG written" "[ -n \"\$(wh $X/fig.png)\" ]"
cp -f "$X/v_plane.png" "$G/a_export_plane.png"; cp -f "$X/fig.png" "$G/a_export_figure.png"; cp -f "$X/v_small.png" "$G/a_export_small.png"
sips -Z 1500 "$X/v_6k.png" --out "$G/a_export_6k_preview.png" >/dev/null 2>&1

# ---------------------------------------------------------------- B. CT project: window presets, HU, volume rendering
if [ "$HAVE_CT" = 1 ]; then
    cat > "$W/b.txt" <<EOS
wait frames 5
state.dump $G/b0.json
window.preset bone
ui.display 1
wait frames 3
state.dump $G/b_bone.json
screenshot $G/b_bone.png
window.preset next
state.dump $G/b_next.json
window.preset lung
wait frames 2
screenshot $G/b_lung.png
window.preset brain
probe.inset 0.5 0.5
state.dump $G/b_probe.json
ui.display 0
view.display volume
volume.mode intensity
volume.tf ct_bone
wait frames 3
state.dump $G/b_vr.json
screenshot $G/b_vr_bone.png
volume.mode mip
volume.tf window
wait frames 3
state.dump $G/b_mip.json
screenshot $G/b_vr_mip.png
view.display hybrid
volume.mode label
wait frames 3
screenshot $G/b_hybrid.png
volume.cpu 1
wait frames 4
state.dump $G/b_cpu.json
screenshot $G/b_vr_cpu.png
volume.cpu 0
view.display mesh
camera.ortho 1
export.view $X/ct_view.png w=1200 h=900 legend=tr scalebar=1 cube=1 title=CT
state.dump $G/b_export.json
camera.ortho 0
slice.mode gray
window.preset bone
export.view $X/ct_plane16.tiff view=plane w=512 h=512 bits=16
state.dump $G/b_tiff.json
export.figure $X/ct_fig.png rows=1 cols=3 panels=3d,axial,coronal titles=3D,Axial,Coronal size=300x300 title=CT
state.dump $G/b_fig.json
export.model $X/ct_bone.stl tissues=cortical_bone
wait jobs
state.dump $G/b_end.json
EOS
    win_session B "$CTP" "$W/b.txt"
    cat > "$W/b.chk" <<'EOS'
CT: window preset bone (HU)	b_bone	s['window']['preset']=='bone' and s['window']['units']=='HU' and vnear(s['slice']['window'],[400,1800])
CT: window.preset next	b_next	s['window']['preset']!='bone' and s['window']['preset'] in s['window']['presets']
CT: probe reports HU	b_probe	s['probe']['valid'] and s['probe']['units']=='HU' and s['window']['preset']=='brain'
CT: GPU volume rendering ct_bone	b_vr	s['volume']['path']=='gpu' and s['volume']['tf']=='ct_bone' and s['volume']['renders']>0 and s['volume']['gpu_error']==''
CT: GPU MIP window TF	b_mip	s['volume']['mode']=='mip' and s['volume']['path']=='gpu'
CT: CPU fallback (label hybrid)	b_cpu	s['volume']['path']=='cpu' and s['volume']['display']=='hybrid'
CT: annotated ortho export	b_export	s['export']['ok'] and s['export']['width']==1200 and s['export']['legend_entries']>=1
CT: 16-bit TIFF plane	b_tiff	s['export']['ok'] and s['export']['bits']==16
CT: figure	b_fig	s['export']['kind']=='figure' and s['export']['panels']==3
CT: STL export report, no errors	b_end	s['export']['kind']=='model' and s['export']['ok'] and s['counters']['errors']==0
EOS
    chk "$W/b.chk"
    for f in b_vr_bone b_vr_mip b_vr_cpu; do
        n=$($IMG nonbg "$G/$f.png" "$CROP"); check "$f: CT volume rendering visible ($n px)" "[ \"${n:-0}\" -gt 5000 ]"
    done
    n=$($IMG diff_count "$G/b_bone.png" "$G/b_lung.png" "100%x100%+0+0"); check "bone and lung windows look different in the window ($n px)" "[ \"${n:-0}\" -gt 1000 ]"
    check "CT 16-bit TIFF" "[ \"\$($IMG depth $X/ct_plane16.tiff)\" = 16 ]"
    check "CT STL re-imports" "[ \"\$(model_items $X/ct_bone_cortical_bone.stl)\" = 1 ]"
    cp -f "$X/ct_view.png" "$G/b_export_view.png"; cp -f "$X/ct_fig.png" "$G/b_export_figure.png"
else
    bad "no CT project (set DICOMVIEW_TEST_CT or provide local/data/ct_temporal_a or testdata/ct_foot_01)"
fi

# ---------------------------------------------------------------- C. synthetic project: isolation, ROI, paint, undo / redo, cleanup
rm -f "$SYN/labels_edit.nii.gz" "$SYN/labels_edit.nii.gz.json"
cat > "$W/c.txt" <<EOS
wait frames 3
state.dump $G/c0.json
ui.isolate 1
isolate.pick 0 -2 -16
wait jobs
wait frames 3
state.dump $G/c_iso.json
screenshot $G/c_isolate.png
isolate.solo
isolate.classes marrow_fatty,disc_annulus,disc_nucleus
wait jobs
isolate.split 4
wait jobs
isolate.pick 0 -2 -16
wait jobs
state.dump $G/c_split.json
export.model $X/iso.glb isolated=1
wait jobs
isolate.clear
wait jobs
isolate.split 0
wait jobs
isolate.classes auto
wait jobs
tissue.show all
roi.set -20 -20 -40 20 20 -9
wait frames 3
state.dump $G/c_roi.json
screenshot $G/c_roi.png
roi.clear
plane.base axial
ui.inset 1
paint.class csf
paint.mode paint
paint.shape sphere
paint.radius 3
paint.stroke world 20 -20 0
wait jobs
paint.stroke 0.3 0.8 0.4 0.8 0.5 0.8
wait jobs
wait frames 3
state.dump $G/c_paint.json
screenshot $G/c_paint.png
paint.undo
wait jobs
state.dump $G/c_undo.json
paint.redo
wait jobs
state.dump $G/c_redo.json
paint.mode off
islands.remove 30 all
wait jobs
state.dump $G/c_islands.json
holes.fill marrow_fatty
wait jobs
state.dump $G/c_holes.json
paint.clear
state.dump $G/c_end.json
EOS
win_session C "$SYN" "$W/c.txt"
cat > "$W/c.chk" <<'EOS'
isolate.pick: vertebral body component	c_iso	s['isolate']['active'] and s['isolate']['voxels']==25*21*17-27 and T('isolated')['triangles']>0
isolate.classes + split	c_split	s['isolate']['active'] and near(s['isolate']['split_mm'],4) and set(s['isolate']['class_ids'])<=set([4,5,6])
ROI box	c_roi	s['roi']['active'] and vnear(s['roi']['min'],[-20,-20,-40]) and vnear(s['roi']['max'],[20,20,-9])
two paint strokes (world + plane image)	c_paint	s['paint']['edited_voxels']>50 and s['paint']['undo_depth']==2 and s['paint']['class']=='csf'
undo	c_undo	s['paint']['undo_depth']==1 and s['paint']['redo_depth']==1 and s['paint']['edited_voxels']<d['c_paint']['paint']['edited_voxels']
redo	c_redo	s['paint']['edited_voxels']==d['c_paint']['paint']['edited_voxels']
islands.remove: the 27-voxel marrow island	c_islands	T('marrow_fatty')['voxels']==d['c_redo']['tissues'][6]['voxels']-27
holes.fill: the 27-voxel cavity	c_holes	T('marrow_fatty')['voxels']==d['c_islands']['tissues'][6]['voxels']+27
paint.clear, no errors	c_end	s['paint']['edited_voxels']==0 and s['counters']['errors']==0
EOS
chk "$W/c.chk"
check "isolated GLB re-imports with one item" "[ \"\$(model_items $X/iso.glb)\" = 1 ]"

# ---------------------------------------------------------------- D. series picker on a DICOM study (no build)
if [ -d "$SERIES_DIR" ]; then
    cat > "$W/d.txt" <<EOS
wait jobs
wait frames 5
state.dump $G/d_series.json
screenshot $G/d_series.png
EOS
    win_session D "$SERIES_DIR" "$W/d.txt" --pick-series --cache "$W/series_cache"
    cat > "$W/d.chk" <<'EOS'
series picker dialog after the scan	d_series	s['ui']['series_dialog'] and not s['project']['has_project'] and len(s['project']['channels'])>=1
EOS
    chk "$W/d.chk"
else
    skip "series picker: no small DICOM study at $SERIES_DIR (set MAC_GUI_SERIES_DIR)"
fi

# ---------------------------------------------------------------- E. --cpu-volume and --glsl 330 / 150 in a window
cat > "$W/e1.txt" <<EOS
view.display volume
wait frames 4
state.dump $G/e_cpu.json
screenshot $G/e_cpu.png
EOS
win_session E1 "$PROJ" "$W/e1.txt" --cpu-volume
cat > "$W/e2.txt" <<EOS
view.display hybrid
wait frames 4
state.dump $G/e_glsl330.json
EOS
win_session E2 "$SYN" "$W/e2.txt" --glsl 330
cat > "$W/e3.txt" <<EOS
view.display volume
wait frames 4
state.dump $G/e_glsl150.json
EOS
win_session E3 "$SYN" "$W/e3.txt" --glsl 150
cat > "$W/e.chk" <<'EOS'
--cpu-volume forces the CPU ray caster in a window	e_cpu	s['volume']['path']=='cpu' and s['volume']['cpu_forced'] and s['volume']['cpu_last_ms']>0
--glsl 330: shaders compile as GLSL 330 core on the macOS 4.1 core context	e_glsl330	s['render']['glsl']=='#version 330 core' and s['volume']['path']=='gpu' and s['volume']['gpu_error']==''
--glsl 150	e_glsl150	s['render']['glsl']=='#version 150' and s['volume']['path']=='gpu' and s['volume']['gpu_error']==''
EOS
chk "$W/e.chk"
n=$($IMG nonbg "$G/e_cpu.png" "$CROP"); check "CPU volume rendering visible in the window ($n px)" "[ \"${n:-0}\" -gt 5000 ]"

fi   # part 1

# ================================================================ part 2: real keyboard + mouse input
FIFO="$W/repl.fifo"
APP_PID=""; WIN_PID=""; OX=0; OY=0; SHOTS0=0
cat > "$W/input.js" <<'JS'
// input.js - synthetic input for the dicomview window: keys through System Events, mouse through CoreGraphics.
// osascript -l JavaScript input.js OX OY CMD ARGS   (coordinates relative to the window content, in points)
ObjC.import('CoreGraphics');
function flagsOf(m) {
    var f = 0;
    (m || '').split(',').forEach(function (k) {
        if (k === 'shift') f |= 0x20000; if (k === 'ctrl') f |= 0x40000; if (k === 'alt') f |= 0x80000; if (k === 'cmd') f |= 0x100000;
    });
    return f;
}
function usingOf(m) {
    var u = [];
    (m || '').split(',').forEach(function (k) {
        if (k === 'shift') u.push('shift down'); if (k === 'ctrl') u.push('control down'); if (k === 'alt') u.push('option down'); if (k === 'cmd') u.push('command down');
    });
    return u;
}
function post(type, x, y, btn, flags, clicks) {
    var e = $.CGEventCreateMouseEvent(null, type, $.CGPointMake(x, y), btn);
    if (flags) $.CGEventSetFlags(e, flags);
    if (clicks) $.CGEventSetIntegerValueField(e, 1, clicks);
    $.CGEventPost(0, e);
    delay(0.025);
}
var DOWN = [1, 3, 25], UP = [2, 4, 26], DRAG = [6, 7, 27];
// modifier keys held down around mouse gestures (ImGui reads the key state, not the event flags)
var MODKEYS = [[0x20000, 56], [0x40000, 59], [0x80000, 58], [0x100000, 55]];
function mods(f, down) {
    MODKEYS.forEach(function (mk) {
        if (!(f & mk[0])) return;
        var e = $.CGEventCreateKeyboardEvent(null, mk[1], down);
        $.CGEventSetFlags(e, down ? f : 0);
        $.CGEventPost(0, e);
        delay(0.05);
    });
}
function run(argv) {
    var ox = parseFloat(argv[0]), oy = parseFloat(argv[1]), cmd = argv[2], a = argv.slice(3);
    var se = Application('System Events');
    if (cmd === 'key') { se.keystroke(a[0], {using: usingOf(a[1])}); return 'ok'; }
    if (cmd === 'code') { se.keyCode(parseInt(a[0]), {using: usingOf(a[1])}); return 'ok'; }
    var x = ox + parseFloat(a[0]), y = oy + parseFloat(a[1]);
    if (cmd === 'move') { post(5, x, y, 0, 0, 0); return 'ok'; }
    if (cmd === 'click' || cmd === 'dbl') {
        var b = parseInt(a[2] || '0'), f = flagsOf(a[3]);
        post(5, x, y, 0, f, 0); delay(0.1);
        post(DOWN[b], x, y, b, f, 1); delay(0.05); post(UP[b], x, y, b, f, 1);
        if (cmd === 'dbl') { delay(0.08); post(DOWN[b], x, y, b, f, 2); delay(0.05); post(UP[b], x, y, b, f, 2); }
        return 'ok';
    }
    if (cmd === 'drag') {   // drag X0 Y0 X1 Y1 [button] [mods]
        var x1 = ox + parseFloat(a[2]), y1 = oy + parseFloat(a[3]), b2 = parseInt(a[4] || '0'), f2 = flagsOf(a[5]);
        post(5, x, y, 0, f2, 0); mods(f2, true); delay(0.15);
        post(DOWN[b2], x, y, b2, f2, 1); delay(0.1);
        for (var i = 1; i <= 12; i++) { post(DRAG[b2], x + (x1 - x) * i / 12, y + (y1 - y) * i / 12, b2, f2, 1); delay(0.03); }
        delay(0.1); post(UP[b2], x1, y1, b2, f2, 1); delay(0.05); mods(f2, false);
        return 'ok';
    }
    if (cmd === 'scroll') {  // scroll X Y LINES [mods] (positive = wheel up)
        post(5, x, y, 0, 0, 0); delay(0.1);
        var n = parseInt(a[2]), f3 = flagsOf(a[3]);
        mods(f3, true); delay(0.1);
        for (var k = 0; k < Math.abs(n); k++) {
            var s = $.CGEventCreateScrollWheelEvent(null, 1, 1, n > 0 ? 1 : -1);
            if (f3) $.CGEventSetFlags(s, f3);
            $.CGEventPost(0, s);
            delay(0.06);
        }
        delay(0.1); mods(f3, false);
        return 'ok';
    }
    return 'unknown command ' + cmd;
}
JS
inp() { tmo 30 osascript -l JavaScript "$W/input.js" "$OX" "$OY" "$@" >/dev/null 2>>"$G/input_errors.log"; sleep 0.25; }
key() { inp key "$@"; }
code() { inp code "$@"; }
send() { echo "$*" >&3; }
wait_file() { local i; for i in $(seq $((${2:-30}*10))); do [ -s "$1" ] && return 0; sleep 0.1; done; return 1; }
# frames can be very short (vsync is not applied to every window state), so input gets a fixed delay in inp()
# and dumps wait a few frames plus a short sleep
dump() { rm -f "$G/$1.json"; sleep 0.1; send "wait frames 3"; send "state.dump $G/$1.json"; wait_file "$G/$1.json" 60; }
snap() { rm -f "$G/$1.png"; send "screenshot $G/$1.png"; wait_file "$G/$1.png" 30; }
until_state() { # EXPR [TIMEOUT_S]
    local end=$((SECONDS + ${2:-60}))
    while [ $SECONDS -lt $end ]; do dump _sync; [ "$(jq1 "$G/_sync.json" "bool($1)")" = True ] && return 0; sleep 0.2; done
    return 1
}
start_app() { # PATH
    kill_viewers; rm -f "$FIFO"; mkfifo "$FIFO"
    tmo "$TMO" "$DICOMVIEW" --window --prefs "$W/prefs.json" --size 1280x800 -v --repl "$1" < "$FIFO" > "$G/input_$(basename "$1").log" 2>&1 &
    APP_PID=$!
    exec 3> "$FIFO"
    [ -z "${MAC_GUI_SOFTWARE:-}" ] || send "volume.quality 0.25 0.2"
    until_state "not s['job']['busy'] and (s['project']['has_project'] or s['project']['kind'] in ('volume','mesh'))" 300 || { bad "window did not load $1"; return 1; }
    # $! is the timeout wrapper; System Events needs the pid of the viewer itself
    local vp; vp=$(pgrep -n -x dicomview); [ -n "$vp" ] && WIN_PID=$vp || WIN_PID=$APP_PID
    # bring the window to the front at a known place; content origin = window position + title bar
    tmo 30 osascript -e "tell application \"System Events\" to set frontmost of (first process whose unix id is $WIN_PID) to true" >/dev/null 2>&1
    tmo 30 osascript -e "tell application \"System Events\" to set position of window 1 of (first process whose unix id is $WIN_PID) to {40, 60}" >/dev/null 2>&1
    sleep 0.5
    local pos sz
    pos=$(tmo 30 osascript -e "tell application \"System Events\" to get position of window 1 of (first process whose unix id is $WIN_PID)" 2>/dev/null)
    sz=$(tmo 30 osascript -e "tell application \"System Events\" to get size of window 1 of (first process whose unix id is $WIN_PID)" 2>/dev/null)
    OX=$(echo "$pos" | cut -d, -f1 | tr -d ' '); OY=$(echo "$pos" | cut -d, -f2 | tr -d ' ')
    local h; h=$(echo "$sz" | cut -d, -f2 | tr -d ' ')
    case "$OX$OY$h" in *[!0-9-]*|'') bad "window position unknown (pos '$pos' size '$sz')"; OX=0; OY=0; h=800;; esac
    OY=$((OY + h - 800))
    echo "window pid $WIN_PID content origin $OX,$OY (points)"
    inp move 640 400
    return 0
}
stop_app() { send "quit"; exec 3>&-; wait "$APP_PID" 2>/dev/null; APP_PID=""; kill_viewers; sleep 0.3; }

INPUT_OK=0
screen_locked() { ioreg -n Root -d1 2>/dev/null | grep -q '"CGSSessionScreenIsLocked"=Yes'; }
if [ -n "${MAC_GUI_SOFTWARE:-}" ]; then
    skip "real keyboard / mouse input: the software renderer is too slow to answer synthetic events in time"
elif [ -n "${MAC_GUI_NO_INPUT:-}" ] || [ "${PARTS#*2}" = "$PARTS" ]; then
    skip "real keyboard / mouse input (MAC_GUI_NO_INPUT set or MAC_GUI_PARTS without 2)"
elif screen_locked; then
    skip "real keyboard / mouse input: the desktop session is locked (windows still render, but macOS does not"
    skip "  activate them or deliver synthetic events); unlock the Mac and rerun (tools/mac_gui_test.sh --gui-only)"
else
    start_app "$PROJ" && {
        dump i0
        # probe: can we send key events? (System Events needs the Accessibility permission of the calling process)
        perm=$(tmo 30 osascript -e 'tell application "System Events" to keystroke "t"' 2>&1); prc=$?
        sleep 1
        dump i_probe
        if [ $prc -eq 0 ] && [ "$(jq1 "$G/i_probe.json" "s['ui']['tissue_panel']")" = True ]; then INPUT_OK=1; key t; else
            echo "   osascript: $perm"
            skip "real keyboard / mouse input: macOS refused synthetic events. Grant Accessibility to the program that runs the suite"
            skip "  (System Settings > Privacy & Security > Accessibility: add Terminal, or /usr/libexec/sshd-keygen-wrapper for SSH runs)"
            stop_app
        fi
    }
fi

if [ "$INPUT_OK" = 1 ]; then
    # ------------------------------------------------ session 1: MR project, keys + mouse + menus + console
    dump g0; snap i_start
    code 91; dump k_u_p          # KP_8
    code 84; dump k_u_m          # KP_2
    code 86; dump k_v_p          # KP_4
    code 88; dump k_v_m          # KP_6
    code 89; dump k_n_p          # KP_7
    code 92; dump k_n_m          # KP_9
    code 91 shift; dump k_fine
    code 84 ctrl; dump k_coarse
    code 87; dump k_reset        # KP_5
    code 69; dump k_tn_p         # KP_Add
    code 78; code 78; dump k_tn_m
    code 87
    code 126; dump k_up
    code 125; code 125; dump k_down
    code 87
    code 124; dump k_right
    code 123; code 123; dump k_left
    code 87
    code 82; dump k_base1        # KP_0
    code 82; dump k_base2
    code 82; dump k_base3
    code 76; dump k_clip1        # KP_Enter
    code 65; dump k_flip         # KP_Decimal
    code 76; dump k_clip2
    code 76; dump k_clip3
    code 76; dump k_clip4
    code 76; dump k_clip5
    code 75; dump k_stepdec      # KP_Divide
    code 67; code 67; dump k_stepinc
    key g; dump k_g1
    key g; dump k_g2
    key g; dump k_g3
    key l; dump k_l
    key l
    key h; dump k_h
    code 53; dump k_esc          # Escape
    code 122; dump k_f1          # F1
    code 53
    key t; dump k_t
    snap i_tissues
    key t
    key p; dump k_p
    snap i_prefs
    code 53
    key b; dump k_b
    key i; dump k_i
    snap i_inset
    key i
    key m; dump k_m
    key m
    key o; dump k_o
    key o
    # digits as key codes of the main row (keystroke "2" may be delivered as the keypad key)
    n=0; for kc in 18 19 20 21 23 22; do n=$((n+1)); code $kc; dump k_view$n; done
    code 18
    key r; dump k_r
    key '`'; until_state "s['ui']['console']" 30; dump k_con_open
    key "plane.rotate n 15"; until_state "s['ui']['console_input']=='plane.rotate n 15'" 30; code 36; sleep 0.3
    key "prefs.bind plane_rot_u_plus F5"; until_state "s['ui']['console_input']=='prefs.bind plane_rot_u_plus F5'" 30; code 36; sleep 0.3
    snap i_console
    code 53; until_state "not s['ui']['console']" 30
    dump k_con_cmd
    code 87
    code 96; dump k_rebound      # F5
    code 91; dump k_oldbind      # KP_8
    key '`'; until_state "s['ui']['console']" 30
    key "prefs.rebind plane_rot_v_plus"; until_state "s['ui']['console_input']=='prefs.rebind plane_rot_v_plus'" 30; code 36
    until_state "s['ui']['rebinding']=='plane_rot_v_plus'" 30
    code 97; dump k_rebind2      # F6 becomes the binding
    code 53
    code 87
    key o ctrl; dump k_ctrl_o
    snap i_open_dialog
    code 53
    inp click 18 9; snap i_menu_file
    inp click 40 32; until_state "s['ui']['open_dialog']" 30; dump m_open
    code 53
    inp move 640 400
    SHOTS0=$(ls "$W/shots"/*.png 2>/dev/null | wc -l | tr -d ' ')
    code 111; sleep 1            # F12
    key s; sleep 1
    key r; dump mo0
    inp drag 500 400 640 450 0; dump mo_left
    key r
    inp drag 500 400 640 450 1; dump mo_right
    key r
    inp drag 500 400 640 450 2; dump mo_middle
    key r
    code 87; dump mo_plane0
    inp drag 500 400 640 450 0 ctrl; dump mo_ctrl_left
    key r
    inp scroll 640 400 3; dump mo_wheel_in
    inp scroll 640 400 -6; dump mo_wheel_out
    key r
    code 87
    inp scroll 640 400 2 ctrl; dump mo_ctrl_wheel
    key r
    # the window centre: the reset camera looks at the scene centre, so every study has a surface under it
    inp dbl 640 400; dump mo_dblclick
    snap i_final
    code 12 cmd; sleep 2         # Cmd+Q (macOS application menu Quit)
    if kill -0 "$APP_PID" 2>/dev/null; then bad "Cmd+Q did not quit"; stop_app; else ok "Cmd+Q quits through the macOS application menu"; exec 3>&-; wait "$APP_PID" 2>/dev/null; APP_PID=""; fi

    # ------------------------------------------------ session 2: volume only (Ctrl+S refusal, Ctrl+Q)
    start_app "$VOL" && {
        key g; dump v_g
        key s ctrl; dump v_save
        key q ctrl; sleep 2
        if kill -0 "$APP_PID" 2>/dev/null; then bad "Ctrl+Q did not quit"; stop_app; else ok "Ctrl+Q quits"; exec 3>&-; wait "$APP_PID" 2>/dev/null; APP_PID=""; fi
    }

    # ------------------------------------------------ session 3: synthetic project: display, bone, dialogs, pick, inset paint
    start_app "$SYN" && {
        dump s3_0
        key v; dump s3_v1
        key v; dump s3_v2
        snap s3_hybrid
        key v; dump s3_v3
        inp click 70 9; inp move 75 100; sleep 0.5; inp move 90 195; sleep 0.5
        snap s3_menu_display
        inp click 240 212; until_state "s['volume']['display']=='volume'" 20; dump s3_m_volume
        key v; key v; key v; dump s3_v4
        key b shift; dump s3_outline
        key e shift; dump s3_edge
        key e ctrl; dump s3_dlg_model
        snap s3_dialog_model
        code 53; dump s3_dlg_closed
        code 14 ctrl,shift; dump s3_dlg_view   # E
        snap s3_dialog_view
        code 53
        inp click 25 9; inp click 60 105; until_state "s['dialogs']['export_model']" 20; dump s3_m_model
        code 53
        inp click 233 9; inp click 280 71; until_state "s['dialogs']['isolate']" 20; dump s3_m_isolate
        snap s3_isolate_window
        code 53
        code 18
        key i shift; dump s3_pickmode
        inp click 640 420; until_state "s['isolate']['active'] and s['isolate']['voxels']>0" 60; dump s3_picked
        inp move 640 400
        key i
        send "paint.class csf"; send "paint.radius 3"; send "paint.mode paint"
        dump s3_inset
        read IX IY IW IH < <(python3 -I -c "import json,sys; r=json.load(open(sys.argv[1]))['ui']['inset_rect']; print(*[int(v) for v in r])" "$G/s3_inset.json" 2>/dev/null || echo "0 0 0 0")
        if [ "${IW:-0}" -gt 20 ]; then
            inp drag $((IX+IW*3/10)) $((IY+IH*8/10)) $((IX+IW*6/10)) $((IY+IH*8/10)) 0
            until_state "s['paint']['undo_depth']>=1" 30
        fi
        dump s3_painted
        snap s3_paint
        inp move 640 300
        key z ctrl; dump s3_undo
        key y ctrl; dump s3_redo
        stop_app
    }

    # ------------------------------------------------ session 4: CT project: W presets, menu, V volume, F12
    if [ "$HAVE_CT" = 1 ]; then
        start_app "$CTP" && {
            dump c4_0
            key w; dump c4_w1
            key w; dump c4_w2
            inp click 70 9; inp move 75 100; sleep 0.5; inp move 90 212; sleep 0.5
            snap c4_menu_window
            code 53
            key v; until_state "s['volume']['visible']" 30; dump c4_vol
            snap c4_volume
            stop_app
        }
    fi
    cat > "$W/g.chk" <<'EOS'
start: real window, project loaded	g0	s['project']['has_labels'] and s['render']['headless']==False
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
Down x2 translates -V	k_down	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['v']),-2,0.01)
Right translates +U	k_right	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['u']),2,0.01)
Left x2 translates -U	k_left	near(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['u']),-2,0.01)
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
typed console command moved plane	k_con_cmd	near(abs(s['plane']['roll']),15,0.01)
console bound F5, Escape closed console	k_con_cmd	s['prefs']['keys']['plane_rot_u_plus']=='F5' and not s['ui']['console']
rebound key F5 works	k_rebound	near(s['plane']['angle_u'],s['plane']['rot_step'],0.01)
old key KP_8 no longer rotates about U	k_oldbind	near(s['plane']['angle_u'],d['k_rebound']['plane']['angle_u'],0.01)
interactive rebind captured F6	k_rebind2	s['prefs']['keys']['plane_rot_v_plus']=='F6' and s['ui']['rebinding']==''
Ctrl+O opens file dialog	k_ctrl_o	s['ui']['open_dialog']
menu File > Open... clicked	m_open	s['ui']['open_dialog']
left drag rotates camera	mo_left	not vnear(s['camera']['back'],d['mo0']['camera']['back'],0.01) and near(norm(s['camera']['back']),1)
right drag pans	mo_right	not vnear(s['camera']['target'],d['mo0']['camera']['target'],0.01) and vnear(s['camera']['back'],d['mo0']['camera']['back'],1e-6)
middle drag pans	mo_middle	not vnear(s['camera']['target'],d['mo0']['camera']['target'],0.01)
ctrl+left drag rotates plane not camera	mo_ctrl_left	not vnear(s['plane']['normal'],d['mo_plane0']['plane']['normal'],0.01) and vnear(s['camera']['back'],d['mo_plane0']['camera']['back'],1e-6)
wheel zooms in	mo_wheel_in	s['camera']['distance']<d['mo0']['camera']['distance']
wheel zooms out	mo_wheel_out	s['camera']['distance']>d['mo_wheel_in']['camera']['distance']
ctrl+wheel moves plane along normal	mo_ctrl_wheel	abs(dot(sub(s['plane']['center'],d['k_reset']['plane']['center']),s['plane']['normal']))>0.5
double-click recenters on the picked point (Retina mouse mapping)	mo_dblclick	not vnear(s['camera']['target'],d['mo0']['camera']['target'],0.01) and s['probe']['valid']
volume-only: G keeps gray	v_g	s['slice']['mode']=='gray' and not s['project']['has_labels']
volume-only: Ctrl+S reaches project.save (refused)	v_save	s['counters']['errors']>=1
V: mesh -> volume	s3_v1	s['volume']['display']=='volume' and s['volume']['visible']
V: volume -> hybrid	s3_v2	s['volume']['display']=='hybrid'
V: hybrid -> mesh	s3_v3	s['volume']['display']=='mesh'
menu View > Display > Volume	s3_m_volume	s['volume']['display']=='volume'
V x3 cycles back to volume	s3_v4	s['volume']['display']=='volume'
Shift+B bone outline	s3_outline	s['bone']['outline'] and not d['s3_0']['bone']['outline']
Shift+E edge-enhanced gray	s3_edge	s['bone']['edge']
Ctrl+E opens the export 3D model dialog	s3_dlg_model	s['dialogs']['export_model']
Escape closes it	s3_dlg_closed	not s['dialogs']['export_model'] and not s['dialogs']['export_view']
menu File > Export 3D model...	s3_m_model	s['dialogs']['export_model']
menu Tools > Isolate / edit labels...	s3_m_isolate	s['dialogs']['isolate']
Shift+I isolation pick mode	s3_pickmode	s['isolate']['pick_mode']
click in 3D isolates the structure under the cursor (Retina mouse mapping)	s3_picked	s['isolate']['active'] and s['isolate']['voxels']>0 and not s['isolate']['pick_mode']
paint mode + inset visible	s3_inset	s['paint']['mode']=='paint' and s['ui']['inset'] and s['ui']['inset_rect'][2]>20
mouse drag on the inset paints	s3_painted	s['paint']['edited_voxels']>0 and s['paint']['undo_depth']>=1
Ctrl+Z undoes the stroke	s3_undo	s['paint']['edited_voxels']<d['s3_painted']['paint']['edited_voxels'] and s['paint']['redo_depth']>=1
Ctrl+Y redoes it	s3_redo	s['paint']['edited_voxels']==d['s3_painted']['paint']['edited_voxels']
EOS
    if [ "$HAVE_CT" = 1 ]; then cat >> "$W/g.chk" <<'EOS'
CT: W selects a window preset	c4_w1	s['window']['preset']!='' and s['window']['preset'] in s['window']['presets'] and s['window']['units']=='HU'
CT: W again moves to the next preset	c4_w2	s['window']['preset']!=d['c4_w1']['window']['preset']
CT: V volume rendering	c4_vol	s['volume']['display']=='volume' and s['volume']['visible'] and s['volume']['path']=='gpu'
EOS
    fi
    chk "$W/g.chk"
    # Ctrl+Shift+letter: on the reference iMac (macOS 26) the key-down never reaches a GLFW window (a
    # minimal GLFW program sees only the modifier keys), with System Events and with CoreGraphics events
    if [ -f "$G/s3_dlg_view.json" ]; then
        if [ "$(jq1 "$G/s3_dlg_view.json" "s['dialogs']['export_view']")" = True ]; then ok "Ctrl+Shift+E opens the export view dialog"
        else skip "Ctrl+Shift+E: Ctrl+Shift+letter key-downs are not delivered to GLFW windows by this macOS (File > Export view... or a rebind works)"; fi
    fi
    n=$(ls "$W/shots"/*.png 2>/dev/null | wc -l | tr -d ' ')
    check "F12 and S keys saved screenshots ($SHOTS0 -> $n files)" "[ \"$n\" -ge \"$((${SHOTS0:-0} + 2))\" ]"
    for s in i_start i_tissues i_prefs i_inset i_console i_open_dialog i_menu_file i_final s3_hybrid s3_menu_display \
             s3_dialog_model s3_dialog_view s3_isolate_window s3_paint; do
        expect_file "input screenshot $s" "$G/$s.png"
    done
    [ "$HAVE_CT" = 1 ] && { expect_file "input screenshot c4_menu_window" "$G/c4_menu_window.png"; expect_file "input screenshot c4_volume" "$G/c4_volume.png"; }
fi
[ -s "$G/input_errors.log" ] && { echo "osascript errors:"; sort -u "$G/input_errors.log" | head -5; }

kill_viewers
rm -f "$G/_sync.json" "$G/_wait.json"
[ "${KEEP_TMP:-0}" = 1 ] || { find "$W" -type f -delete; find "$W" -depth -type d -empty -delete 2>/dev/null; }
left=$(pgrep -f -- "--prefs $W/prefs.json" | wc -l | tr -d ' ')
check "no dicomview process left behind" "[ \"$left\" = 0 ]"
echo
echo "MAC GUI TESTS: pass=$PASS fail=$FAIL skip=$SKIP"
[ "$FAIL" -eq 0 ]
