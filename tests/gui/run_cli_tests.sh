#!/usr/bin/env bash
# run_cli_tests.sh - headless CLI test of every registered dicomview command.
# Each group runs dicomview --headless with a script that dumps state JSON at checkpoints; chk.py asserts them.
# Env: DICOMVIEW=path to binary, DICOMVIEW_TEST_DICOM=DICOM dir, OUT=output dir (screenshots, states),
#      DICOMPROC / TEST_VIEWER_CORE = binaries for the CLI and synthetic project (default: next to dicomview),
#      DICOMVIEW_TEST_CT = CT study (default: ct_temporal_a next to the MR study, stack HU=3; else ct_iac_b).
# Every prerequisite (MR + CT projects, the T2 volume, the synthetic project) is created here.
# Portable: Linux (Xvfb or a DISPLAY) and macOS (logged-in desktop session, hidden GLFW window; BSD userland,
# system python3, no ImageMagick: image checks use tests/gui/imgtool.py). DV_TEST_TIMEOUT = seconds per run.
# Windows: Git Bash in a logged-in desktop session (win_compat.sh: C:/ paths, junctions instead of links).
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
. "$HERE/win_compat.sh"
host_paths HERE ROOT DICOMVIEW DICOMPROC TEST_VIEWER_CORE DICOMVIEW_TEST_DICOM DICOMVIEW_TEST_CT DICOMVIEW_TEST_EXT \
    OUT DICOMVIEW_TEST_TMP DICOMVIEW_TEST_PROJECT DICOMVIEW_TEST_VOLUME
DICOMVIEW="${DICOMVIEW:-$ROOT/build/dicomview}"
DICOM="${DICOMVIEW_TEST_DICOM:-$ROOT/dicom}"
OUT="${OUT:-$ROOT/out/gui_test}"
TMP="${DICOMVIEW_TEST_TMP:-$ROOT/out/tmp_test}"
PROJ="${DICOMVIEW_TEST_PROJECT:-$TMP/cache}"
VOL="${DICOMVIEW_TEST_VOLUME:-$TMP/volumes/t2.nii.gz}"
BIN_DIR="$(cd "$(dirname "${DICOMVIEW:-$ROOT/build/dicomview}")" 2>/dev/null && pwd)"
DICOMPROC="${DICOMPROC:-$BIN_DIR/dicomproc}"
VCORE="${TEST_VIEWER_CORE:-$BIN_DIR/tests/test_viewer_core}"
host_paths BIN_DIR DICOMPROC VCORE
D="$OUT/cli"          # state JSON + screenshots (kept)
W="$TMP/work"         # scripts, logs, exports (removed at the end)
mkdir -p "$D" "$W/exp"
find "$D" -maxdepth 1 \( -name '*.json' -o -name '*.png' \) -delete
find "$W" -type f -delete
export DICOMVIEW_NO_PRIME=1
TOTAL_PASS=0; TOTAL_FAIL=0
OS="$(uname -s)"
# tmo SECONDS CMD...: run with a time limit (coreutils timeout, Homebrew gtimeout, else perl alarm)
tmo() {
    local s="$1"; shift
    if command -v timeout >/dev/null 2>&1; then timeout "$s" "$@"
    elif command -v gtimeout >/dev/null 2>&1; then gtimeout "$s" "$@"
    else perl -e 'alarm shift @ARGV; exec @ARGV or exit 127' "$s" "$@"; fi
}
fsize() { if [ -f "$1" ]; then wc -c < "$1" | tr -d ' '; else echo 0; fi; }
IMG="python3 -I $HERE/imgtool.py"
TMO="${DV_TEST_TIMEOUT:-1800}"
RUN="tmo $TMO $DICOMVIEW --headless --no-prefs --size 1280x800"

run_group() { # name, script-file, assertions-file, [extra args]
    local name="$1" script="$2" asserts="$3"; shift 3
    $RUN "$@" --script "$script" > "$W/$name.log" 2>&1
    local rc=$?
    echo "== group $name (dicomview exit $rc)"
    local out p f
    out=$(python3 -I "$HERE/chk.py" "$D" "$asserts")
    echo "$out" | grep -v '^PASS'
    p=$(echo "$out" | grep -c '^PASS'); f=$(echo "$out" | grep -c '^FAIL')
    echo "   passed: $p failed: $f"
    TOTAL_PASS=$((TOTAL_PASS+p)); TOTAL_FAIL=$((TOTAL_FAIL+f))
    expect_rc "group $name exit code" 0 $rc
}

expect_rc() { # label expected-rc actual-rc
    if [ "$2" = "$3" ]; then echo "PASS $1"; TOTAL_PASS=$((TOTAL_PASS+1)); else echo "FAIL $1 (rc $3, expected $2)"; TOTAL_FAIL=$((TOTAL_FAIL+1)); fi
}
expect_file() { # label path
    if [ -s "$2" ]; then echo "PASS $1"; TOTAL_PASS=$((TOTAL_PASS+1)); else echo "FAIL $1 (missing $2)"; TOTAL_FAIL=$((TOTAL_FAIL+1)); fi
}

[ -x "$DICOMVIEW" ] || { echo "dicomview binary not found: $DICOMVIEW"; exit 2; }
if [ "$OS" = Linux ] && ! command -v xvfb-run >/dev/null 2>&1 && [ -z "${DISPLAY:-}" ]; then echo "no DISPLAY and no xvfb-run"; exit 77; fi
if [ "$OS" = Darwin ] && ! launchctl print "gui/$(id -u)" >/dev/null 2>&1; then echo "SKIP no logged-in macOS desktop session for user $(id -un)"; exit 77; fi

# ---------------------------------------------------------------- 0. project from DICOM (scan + build in background job)
if [ ! -f "$PROJ/project.json" ]; then
    echo "== building test project from $DICOM into $PROJ (once, about 1 minute)"
    $RUN "$DICOM" --cache "$PROJ" --dump-state "$D/build.json" > "$W/build.log" 2>&1
    expect_rc "dicom scan + build_project in background job" 0 $?
fi

# the plain volume used by the volume-only tests: the project's T2 channel
if [ ! -s "$VOL" ]; then
    mkdir -p "$(dirname "$VOL")"
    cp -f "$PROJ/ch_T2.nii.gz" "$VOL" 2>/dev/null || cp -f "$(ls "$PROJ"/ch_*.nii.gz | head -1)" "$VOL"
    expect_file "volume prerequisite from the project channel" "$VOL"
fi

# ---------------------------------------------------------------- 1. info / help / exit codes
$DICOMVIEW --list-commands > "$W/cmds.txt"; expect_rc "--list-commands" 0 $?
$DICOMVIEW --help > "$W/help.txt"; expect_rc "--help" 0 $?
missing=$(for n in plane.rotate plane.translate plane.base plane.reset plane.set clip.mode clip.flip clip.slab slice.mode slice.channel slice.wl tissue.show tissue.color tissue.opacity tissue.range tissue.enable_range tissue.apply camera.view camera.rotate camera.zoom camera.reset camera.ortho ui.legend ui.inset ui.bbox ui.help prefs.set prefs.save config.load config.save project.save export.mesh export.slice screenshot state.dump wait quit help; do grep -q "^$n " "$W/cmds.txt" || echo -n "$n "; done)
if [ -z "$missing" ]; then echo "PASS list-commands has all required commands"; TOTAL_PASS=$((TOTAL_PASS+1)); else echo "FAIL list-commands missing: $missing"; TOTAL_FAIL=$((TOTAL_FAIL+1)); fi
$RUN --cmd "bogus.command 1" > "$W/bad.log" 2>&1; expect_rc "unknown command -> non-zero exit" 1 $?
$RUN --cmd "plane.rotate x 5" > "$W/bad2.log" 2>&1; expect_rc "bad argument -> non-zero exit" 1 $?
$RUN --cmd "echo ok" > "$W/ok.log" 2>&1; expect_rc "good command -> zero exit" 0 $?

# ---------------------------------------------------------------- 2. plane / clip / slice (project)
# world point of the probe test and the preset to return to after config.preset: both from the project itself
$RUN "$PROJ" --dump-state "$D/scene.json" > "$W/scene.log" 2>&1
expect_rc "project state for the data-dependent commands" 0 $?
CENTER=$(python3 -I -c "import json,sys; print(*json.load(open(sys.argv[1]))['project']['scene_center'])" "$D/scene.json")
PRESET=$(python3 -I -c "import json,sys; print(json.load(open(sys.argv[1]))['project']['preset'])" "$D/scene.json")
cat > "$W/a.txt" <<EOS
state.dump $D/a0.json
plane.rotate u 5
state.dump $D/a_ru.json
plane.reset
plane.rotate v 7
state.dump $D/a_rv.json
plane.reset
plane.rotate n 10
state.dump $D/a_rn.json
plane.reset
plane.translate n -2
state.dump $D/a_tn.json
plane.reset
plane.translate u 3
plane.translate v 4
state.dump $D/a_tuv.json
plane.base coronal
state.dump $D/a_bc.json
plane.base sagittal
state.dump $D/a_bs.json
plane.base next
state.dump $D/a_bnext.json
plane.base axial
plane.rotate u 20
plane.reset
state.dump $D/a_reset.json
plane.set 10 20 30 0 0 1
state.dump $D/a_set.json
plane.set 0 0 0 1 1 0
state.dump $D/a_set2.json
plane.center -5 6 7
state.dump $D/a_center.json
plane.step rot 3
plane.step trans 1.5
state.dump $D/a_step.json
plane.stepscale 2
state.dump $D/a_stepscale.json
plane.cap on
state.dump $D/a_cap.json
plane.base axial
plane.arcball 0 0 0.3 0.1
state.dump $D/a_arc.json
plane.reset
clip.mode above
state.dump $D/c_above.json
clip.flip
state.dump $D/c_flip.json
clip.mode slab
clip.slab 12
state.dump $D/c_slab.json
clip.mode ghost
clip.ghost 0.3
state.dump $D/c_ghost.json
clip.flip
state.dump $D/c_ghostflip.json
clip.mode next
state.dump $D/c_next.json
clip.mode off
state.dump $D/c_off.json
slice.mode label
state.dump $D/s_label.json
slice.mode blend
slice.blend 0.7
state.dump $D/s_blend.json
slice.mode next
state.dump $D/s_next.json
slice.mode gray
slice.channel T1
slice.wl 600 1200
state.dump $D/s_wl.json
slice.channel nT2
slice.wl auto
state.dump $D/s_wlauto.json
slice.hidden dark
state.dump $D/s_dark.json
slice.hidden transparent
state.dump $D/s_trans.json
slice.maskbody 0
state.dump $D/s_mask0.json
slice.maskbody 1
state.dump $D/s_mask1.json
probe $CENTER
state.dump $D/s_probe.json
plane.reset
probe.inset 0.5 0.5
state.dump $D/s_probe2.json
echo hello
wait frames 3
wait jobs
help plane.rotate
EOS
cat > "$W/a.chk" <<'EOS'
initial plane sagittal, clip off, default view	a0	s['plane']['base']=='sagittal' and vnear(s['plane']['normal'],[1,0,0]) and s['clip']['mode']=='off' and s['camera']['view']=='default'
legend lists only visible tissues that have voxels	a0	all(T(n)['voxels']>0 and T(n)['visible'] for n in s['legend']) and len(s['legend'])>0
meshes capped at 400k triangles per tissue	a0	all(t['triangles']<=420000 for t in s['tissues'])
default visibility	a0	all(t['visible']==(t['name'] not in ['low_signal','fat','muscle','viscera','soft_tissue','background']+(['marrow_edema'] if s['project']['preset']=='mr_spine_cervicothoracic' else [])) for t in s['tissues']) and set(['csf','spinal_cord','marrow_fatty','marrow_edema','fluid','fat','muscle','background'])<=set(t['name'] for t in s['tissues'])
initial state has tissues and labels	a0	len(s['tissues'])>5 and s['project']['has_labels']
rotate u 5 -> angle_u 5	a_ru	near(s['plane']['angle_u'],5,0.01) and near(s['plane']['angle_v'],0,0.01)
rotate u moves normal	a_ru	not vnear(s['plane']['normal'],d['a0']['plane']['normal'])
rotate v 7 -> angle_v 7	a_rv	near(s['plane']['angle_v'],7,0.01)
rotate n 10 -> roll 10	a_rn	near(abs(s['plane']['roll']),10,0.01) and vnear(s['plane']['normal'],d['a0']['plane']['normal'])
translate n -2 moves along normal	a_tn	vnear(sub(s['plane']['center'],d['a0']['plane']['center']),mul(d['a0']['plane']['normal'],-2),0.01)
translate u 3 v 4	a_tuv	vnear(sub(s['plane']['center'],d['a0']['plane']['center']),add(mul(d['a0']['plane']['u'],3),mul(d['a0']['plane']['v'],4)),0.01)
base coronal	a_bc	s['plane']['base']=='coronal' and vnear(s['plane']['normal'],[0,-1,0])
base sagittal	a_bs	s['plane']['base']=='sagittal' and vnear(s['plane']['normal'],[1,0,0])
base next cycles to axial	a_bnext	s['plane']['base']=='axial'
plane.reset recenters and clears tilt	a_reset	near(s['plane']['angle_u'],0) and vnear(s['plane']['center'],s['project']['scene_center'],0.01)
plane.set center/normal	a_set	vnear(s['plane']['center'],[10,20,30]) and vnear(s['plane']['normal'],[0,0,1])
plane.set oblique normal	a_set2	vnear(s['plane']['normal'],[0.70711,0.70711,0],1e-3) and near(norm(s['plane']['u']),1) and near(dot(s['plane']['u'],s['plane']['normal']),0)
plane.center	a_center	vnear(s['plane']['center'],[-5,6,7])
plane.step	a_step	near(s['plane']['rot_step'],3) and near(s['plane']['trans_step'],1.5)
plane.stepscale	a_stepscale	near(s['plane']['rot_step'],6) and near(s['plane']['trans_step'],3)
plane.cap on	a_cap	s['plane']['cap']=='on'
plane.arcball rotates plane	a_arc	not vnear(s['plane']['normal'],[0,0,-1],0.01) and near(norm(s['plane']['normal']),1)
clip above	c_above	s['clip']['mode']=='above' and s['clip']['kept_side']=='above'
clip flip -> below	c_flip	s['clip']['mode']=='below' and s['clip']['kept_side']=='below'
clip slab 12	c_slab	s['clip']['mode']=='slab' and near(s['clip']['slab_mm'],12)
clip ghost alpha	c_ghost	s['clip']['mode']=='ghost' and near(s['clip']['ghost_alpha'],0.3)
ghost flip toggles kept side	c_ghostflip	s['clip']['kept_side']!=d['c_ghost']['clip']['kept_side']
clip next from ghost -> off	c_next	s['clip']['mode']=='off'
clip off	c_off	s['clip']['mode']=='off'
slice label	s_label	s['slice']['mode']=='label'
slice blend alpha	s_blend	s['slice']['mode']=='blend' and near(s['slice']['blend_alpha'],0.7)
slice next blend->gray	s_next	s['slice']['mode']=='gray'
slice channel T1 + wl	s_wl	s['slice']['channel']=='T1' and vnear(s['slice']['window'],[600,1200]) and not s['slice']['auto_window']
slice channel nT2 + wl auto	s_wlauto	s['slice']['channel']=='nT2' and s['slice']['auto_window']
slice hidden dark	s_dark	s['slice']['hidden_dark']
slice hidden transparent	s_trans	not s['slice']['hidden_dark']
maskbody off/on	s_mask0	not s['slice']['maskbody']
maskbody on	s_mask1	s['slice']['maskbody']
probe world	s_probe	s['probe']['valid'] and 'LPS' in s['probe']['text'] and s['probe']['label']>=0 and vnear(s['probe']['world'],s['project']['scene_center'],0.01)
probe inset center == plane center	s_probe2	vnear(s['probe']['world'],s['plane']['center'],0.01)
EOS
run_group a "$W/a.txt" "$W/a.chk" "$PROJ"

# ---------------------------------------------------------------- 3. camera / ui / prefs
CFGOUT="$W/cfg_saved.json.out"
cat > "$W/b.txt" <<EOS
state.dump $D/b0.json
camera.view posterior
state.dump $D/b_post.json
camera.view left
state.dump $D/b_left.json
camera.view right
state.dump $D/b_right.json
camera.view superior
state.dump $D/b_sup.json
camera.view inferior
state.dump $D/b_inf.json
camera.view anterior
camera.rotate yaw 30
state.dump $D/b_yaw.json
camera.view anterior
camera.rotate pitch 20
state.dump $D/b_pitch.json
camera.view anterior
camera.rotate roll 15
state.dump $D/b_roll.json
camera.reset
camera.zoom 2
state.dump $D/b_zoom.json
camera.reset
camera.ortho 1
state.dump $D/b_ortho.json
camera.ortho 0
camera.pan 50 20
state.dump $D/b_pan.json
camera.reset
camera.arcball 0 0 0.4 0.2
state.dump $D/b_arc.json
camera.center 1 2 3
state.dump $D/b_center.json
camera.reset
camera.pick 640 400
wait frames 3
state.dump $D/b_pick.json
ui.legend 0
ui.inset 1
ui.bbox 1
ui.help 1
ui.hud 0
ui.axes 0
ui.meshes 0
ui.tissues 1
ui.prefs 1
ui.console 1
ui.open 1
state.dump $D/u_on.json
ui.close
state.dump $D/u_close.json
ui.legend 1
ui.inset 0
ui.bbox 0
ui.hud 1
ui.axes 1
ui.meshes 1
ui.tissues 0
ui.console 0
state.dump $D/u_off.json
ui.legend
state.dump $D/u_toggle.json
prefs.set background 0.5 0.1 0.1
prefs.set light.key 1.2
prefs.set plane.rot_step 4
prefs.set mouse.invert_rotate 1
prefs.set slice.default_mode blend
prefs.set screenshot.dir $W/shots
prefs.set mesh.smooth_iters 3
prefs.set mesh.decimate 0.8
prefs.set clip.slab_mm 20
prefs.bind plane_rot_u_plus KP_9
prefs.get light.key
prefs.save $W/prefs_a.json.out
state.dump $D/p_set.json
prefs.defaults
state.dump $D/p_def.json
prefs.load $W/prefs_a.json.out
state.dump $D/p_load.json
prefs.palette
state.dump $D/p_palette.json
config.save $CFGOUT
config.load $CFGOUT
state.dump $D/cfg.json
EOS
cat > "$W/b.chk" <<'EOS'
posterior	b_post	vnear(s['camera']['back'],[0,1,0]) and s['camera']['view']=='posterior'
left	b_left	vnear(s['camera']['back'],[1,0,0])
right	b_right	vnear(s['camera']['back'],[-1,0,0])
superior	b_sup	vnear(s['camera']['back'],[0,0,1])
inferior	b_inf	vnear(s['camera']['back'],[0,0,-1])
yaw 30 changes right axis	b_yaw	near(dot(s['camera']['right'],[1,0,0]),math.cos(math.radians(30)),0.01) and s['camera']['view']=='custom'
pitch 20	b_pitch	near(dot(s['camera']['up'],[0,0,1]),math.cos(math.radians(20)),0.01)
roll 15	b_roll	near(abs(dot(s['camera']['up'],[1,0,0])),math.sin(math.radians(15)),0.01)
zoom 2 halves distance	b_zoom	near(s['camera']['distance']*2, d['b0']['camera']['distance'],0.5)
ortho	b_ortho	s['camera']['ortho']
pan moves target	b_pan	not vnear(s['camera']['target'],d['b0']['camera']['target'],0.01)
arcball rotates camera	b_arc	not vnear(s['camera']['back'],[0,-1,0],0.01) and near(norm(s['camera']['back']),1)
camera.center	b_center	vnear(s['camera']['target'],[1,2,3])
camera.pick sets target on surface	b_pick	not vnear(s['camera']['target'],d['b0']['camera']['target'],0.01) and s['probe']['valid']
ui flags on	u_on	s['ui']['inset'] and s['ui']['bbox'] and s['ui']['help'] and not s['ui']['legend'] and not s['ui']['hud'] and not s['ui']['axes'] and not s['ui']['meshes'] and s['ui']['tissue_panel'] and s['ui']['prefs_dialog'] and s['ui']['console'] and s['ui']['open_dialog']
ui.close closes dialogs	u_close	not s['ui']['help'] and not s['ui']['prefs_dialog'] and not s['ui']['console'] and not s['ui']['open_dialog']
ui flags off/on	u_off	s['ui']['legend'] and not s['ui']['inset'] and not s['ui']['bbox'] and s['ui']['hud'] and s['ui']['axes'] and s['ui']['meshes'] and not s['ui']['tissue_panel']
ui.legend toggles	u_toggle	not s['ui']['legend']
prefs.set values	p_set	vnear(s['prefs']['background'],[0.5,0.1,0.1]) and near(s['prefs']['light.key'],1.2) and near(s['prefs']['plane.rot_step'],4) and s['prefs']['mouse.invert_rotate'] and s['prefs']['slice.default_mode']=='blend' and s['prefs']['mesh.smooth_iters']==3 and near(s['prefs']['mesh.decimate'],0.8) and near(s['plane']['rot_step'],4) and near(s['clip']['slab_mm'],20)
prefs key rebind	p_set	s['prefs']['keys']['plane_rot_u_plus']=='KP_9'
prefs.defaults	p_def	near(s['prefs']['light.key'],0.85) and s['prefs']['keys']['plane_rot_u_plus']=='KP_8'
prefs.load restores	p_load	near(s['prefs']['light.key'],1.2) and s['prefs']['keys']['plane_rot_u_plus']=='KP_9'
prefs.palette colors differ	p_palette	len(set(tuple(t['color']) for t in s['tissues'] if t['id']>0))==len([t for t in s['tissues'] if t['id']>0])
config.load keeps classes	cfg	len(s['tissues'])==len(d['b0']['tissues'])
EOS
run_group b "$W/b.txt" "$W/b.chk" "$PROJ"
expect_file "prefs.save wrote file" "$W/prefs_a.json.out"
expect_file "config.save wrote file" "$CFGOUT"

# ---------------------------------------------------------------- 4. tissues, apply, exports, screenshots
cat > "$W/t.txt" <<EOS
state.dump $D/t0.json
tissue.show csf 0
state.dump $D/t_hide.json
tissue.show csf 1
tissue.show csf
state.dump $D/t_toggle.json
tissue.show none
state.dump $D/t_none.json
tissue.show all
state.dump $D/t_all.json
tissue.solo muscle
state.dump $D/t_solo.json
tissue.show all
tissue.color csf 255 0 0
tissue.opacity csf 0.5
tissue.priority csf 7
tissue.select muscle
state.dump $D/t_attr.json
tissue.range csf T2 3.5 inf
tissue.enable_range csf T1 0
tissue.enable_range csf STIR 1
state.dump $D/t_range.json
tissue.stats
tissue.range csf T2 500 inf
tissue.apply
wait jobs
state.dump $D/t_applied.json
tissue.reset csf
state.dump $D/t_reset1.json
tissue.reset
state.dump $D/t_reset.json
tissue.auto 1
state.dump $D/t_auto.json
config.preset mr_generic
state.dump $D/t_preset.json
config.preset $PRESET
state.dump $D/t_preset2.json
tissue.auto 0
tissue.show all
tissue.opacity all 1
ui.legend 1
screenshot $D/shot_default.png
camera.view left
screenshot $D/shot_left.png 800 600
clip.mode above
plane.base sagittal
slice.mode gray
screenshot $D/shot_gray.png
slice.mode label
screenshot $D/shot_label.png
slice.mode blend
screenshot $D/shot_blend.png
clip.mode slab
screenshot $D/shot_slab.png
clip.mode ghost
screenshot $D/shot_ghost.png
clip.mode off
ui.meshes 0
plane.cap on
ui.inset 1
screenshot $D/shot_mpr.png
ui.meshes 1
ui.inset 0
ui.tissues 1
ui.prefs 1
ui.help 1
screenshot $D/shot_panels.png 1600 1000
ui.tissues 0
ui.prefs 0
ui.help 0
export.mesh $W/exp/m.glb
export.mesh $W/exp/m.ply
export.mesh $W/exp/m.obj
export.mesh $W/exp/m.stl muscle
export.mesh $W/exp/all.stl
export.slice $W/exp/slice.png
state.dump $D/t_end.json
EOS
cat > "$W/t.chk" <<'EOS'
tissue hidden	t_hide	not T('csf')['visible']
toggle hides	t_toggle	not T('csf')['visible']
show none	t_none	all(not t['visible'] for t in s['tissues'] if t['id']>0)
show all	t_all	all(t['visible'] for t in s['tissues'] if t['id']>0)
solo	t_solo	T('muscle')['visible'] and not T('csf')['visible'] and not T('fat')['visible']
color/opacity/priority	t_attr	T('csf')['color']==[255,0,0] and near(T('csf')['opacity'],0.5) and T('csf')['priority']==7
select	t_attr	s['ui']['selected_tissue']>=0
range set	t_range	T('csf')['ranges']['T2']['enabled'] and near(T('csf')['ranges']['T2']['lo'],3.5) and T('csf')['ranges']['T2']['hi'] is None and not T('csf')['ranges']['T1']['enabled'] and T('csf')['ranges']['STIR']['enabled']
range marks dirty	t_range	s['seg_dirty']
apply re-classifies csf	t_applied	T('csf')['voxels']==0 and d['t0']['tissues'][1]['voxels']>0 and not s['seg_dirty'] and not s['job']['busy']
apply re-meshes csf	t_applied	T('csf')['triangles']==0 and d['t0']['tissues'][1]['triangles']>0
reset restores ranges	t_reset	T('csf')['ranges']['T2']['lo']!=500
edited class is not default, refs and support listed	t_applied	not T('csf')['is_default'] and 'BOTTOMLEY1984' in T('csf')['refs'] and 'local_calibration' in T('csf')['support'] and T('muscle')['is_default']
per-class reset restores ranges and priority, keeps display	t_reset1	T('csf')['is_default'] and T('csf')['priority']==90 and near(T('csf')['ranges']['T2']['lo'],d['t0']['tissues'][1]['ranges']['T2']['lo']) and T('csf')['color']==[255,0,0] and near(T('csf')['opacity'],0.5) and s['seg_dirty']
full reset: every class default	t_reset	all(t['is_default'] for t in s['tissues'])
config.preset switches the preset	t_preset	s['project']['preset']=='mr_generic' and s['counters']['errors']==0
config.preset back to the project preset	t_preset2	s['project']['preset']==d['t0']['project']['preset'] and all(t['is_default'] for t in s['tissues'])
auto apply flag	t_auto	s['ui']['auto_apply']
no errors in group	t_end	s['counters']['errors']==0
EOS
run_group t "$W/t.txt" "$W/t.chk" "$PROJ"
for f in shot_default shot_left shot_gray shot_label shot_blend shot_slab shot_ghost shot_mpr shot_panels; do
    expect_file "screenshot $f" "$D/$f.png"
    cp -f "$D/$f.png" "$OUT/" 2>/dev/null
done
python3 -I - "$D" <<'PY'
import os, sys, struct, hashlib
d = sys.argv[1]
def size(p):
    with open(p, 'rb') as f:
        h = f.read(24)
    return struct.unpack('>II', h[16:24])
bad = 0
for f, wh in (("shot_left.png", (800, 600)), ("shot_panels.png", (1600, 1000)), ("shot_default.png", (1280, 800))):
    try:
        r = size(os.path.join(d, f)) == wh
    except Exception:
        r = False
    print(("PASS" if r else "FAIL"), "screenshot size", f, wh)
    bad += 0 if r else 1
h = {}
for f in ("shot_gray", "shot_label", "shot_blend", "shot_slab", "shot_ghost", "shot_mpr", "shot_default"):
    try:
        h[f] = hashlib.md5(open(os.path.join(d, f + ".png"), "rb").read()).hexdigest()
    except Exception:
        pass
dup = [(a, b) for a in h for b in h if a < b and h[a] == h[b]]
print(("FAIL identical screenshots: %s" % dup) if dup else "PASS screenshots of different modes differ")
bad += 1 if dup else 0
sys.exit(bad)
PY
rc=$?; TOTAL_PASS=$((TOTAL_PASS+4-rc)); TOTAL_FAIL=$((TOTAL_FAIL+rc))
# capped against full-resolution export: re-mesh with a small triangle cap first (nothing is saved), so the
# comparison does not depend on whether the meshes of this study reach the default cap
$RUN "$PROJ" --cmd "prefs.set mesh.max_triangles 20000" --cmd "tissue.apply force" --cmd "wait jobs" \
    --cmd "export.mesh $W/exp/fl_cap.stl posterior_elements" --cmd "export.mesh $W/exp/fl_full.stl posterior_elements full=1" \
    > "$W/fl.log" 2>&1
expect_rc "capped and full-resolution export run" 0 $?
for f in m.glb m.ply m.obj m.stl all_muscle.stl slice.png fl_cap.stl fl_full.stl; do expect_file "export $f" "$W/exp/$f"; done
a=$(fsize "$W/exp/fl_cap.stl"); b=$(fsize "$W/exp/fl_full.stl")
if [ "$b" -gt $((a*2)) ]; then echo "PASS export full=1 is larger than the capped export ($b > 2*$a bytes)"; TOTAL_PASS=$((TOTAL_PASS+1)); else echo "FAIL export full=1 size $b vs capped $a"; TOTAL_FAIL=$((TOTAL_FAIL+1)); fi
ls "$W/exp" | grep -q . || true

# project.save in its own group: restore defaults and re-apply first so the shared cache stays valid
cat > "$W/sv.txt" <<EOS
tissue.reset
tissue.apply force
wait jobs
project.save
state.dump $D/sv.json
EOS
cat > "$W/sv.chk" <<'EOS'
project.save after re-apply (no errors)	sv	s['counters']['errors']==0 and not s['seg_dirty'] and T('csf')['voxels']>0
EOS
run_group sv "$W/sv.txt" "$W/sv.chk" "$PROJ"
expect_file "project.save wrote project.json" "$PROJ/project.json"

# ---------------------------------------------------------------- 5. other inputs
# the Open dialog starts in the working directory as typed (a symlink alias, never its target)
mkdir -p "$W/alias_target_dir"; link_dir "$W/alias_target_dir" "$W/alias_link"
(cd "$W/alias_link" && $RUN --cmd "ui.open 1" --dump-state "$D/open_alias.json") > "$W/open_alias.log" 2>&1
expect_rc "open dialog from a symlinked directory" 0 $?
if python3 -I -c "import json,sys; s=json.load(open(sys.argv[1])); p=s['ui']['open_path']; sys.exit(0 if p.endswith('/alias_link') and 'alias_target_dir' not in p else 1)" "$D/open_alias.json"; then
    echo "PASS open dialog shows the alias path, not the link target"; TOTAL_PASS=$((TOTAL_PASS+1))
else echo "FAIL open dialog path: $(grep -o '"open_path"[^,]*' "$D/open_alias.json")"; TOTAL_FAIL=$((TOTAL_FAIL+1)); fi
unlink_dir "$W/alias_link"; rmdir "$W/alias_target_dir" 2>/dev/null
# project cache per study: <parent>/dicomview_cache/<study name>; a cache built from another study is not shown
SD="$W/studies"; mkdir -p "$SD/dicomview_cache"; link_dir "$DICOM" "$SD/mr"
$RUN --pick-series "$SD/mr" --cmd "wait frames 2" --dump-state "$D/cache_new.json" > "$W/cache_new.log" 2>&1
expect_rc "default cache dir: scan without a cache" 0 $?
link_dir "$PROJ" "$SD/dicomview_cache/mr"
$RUN --pick-series "$SD/mr" --cmd "wait jobs" --dump-state "$D/cache_same.json" > "$W/cache_same.log" 2>&1
expect_rc "default cache dir: cached project of the same study" 0 $?
OTHER=""
for c in "$(dirname "$DICOM")/ct_temporal_a" "$(dirname "$DICOM")/ct_iac_b"; do [ -d "$c" ] && OTHER="$c" && break; done
if [ -n "$OTHER" ]; then
    link_dir "$OTHER" "$SD/other"; link_dir "$PROJ" "$SD/dicomview_cache/other"
    $RUN --pick-series "$SD/other" --cmd "wait frames 2" --dump-state "$D/cache_other.json" > "$W/cache_other.log" 2>&1
    expect_rc "default cache dir: cache of another study" 0 $?
fi
cat > "$W/cache.chk" <<EOS
cache dir is per study	cache_new	s['project']['cache_dir']=='$SD/dicomview_cache/mr' and s['ui']['series_dialog'] and not s['project']['has_project']
cached project of the same study is reused	cache_same	s['project']['has_project'] and s['project']['modality']=='MR'
EOS
[ -n "$OTHER" ] && printf 'cache built from another study is not loaded\tcache_other\tnot s["project"]["has_project"] and s["ui"]["series_dialog"]\n' >> "$W/cache.chk"
out=$(python3 -I "$HERE/chk.py" "$D" "$W/cache.chk"); echo "$out"
TOTAL_PASS=$((TOTAL_PASS+$(echo "$out" | grep -c '^PASS'))); TOTAL_FAIL=$((TOTAL_FAIL+$(echo "$out" | grep -c '^FAIL')))
for l in mr other dicomview_cache/mr dicomview_cache/other; do unlink_dir "$SD/$l"; done; rmdir "$SD/dicomview_cache" "$SD" 2>/dev/null
$RUN "$W/exp/m.glb" --cmd "clip.mode slab" --cmd "plane.rotate u 10" --cmd "slice.mode label" --dump-state "$D/mesh_only.json" > "$W/mesh_only.log" 2>&1
expect_rc "mesh-only: label mode refused (exit 1)" 1 $?
$RUN "$W/exp/m.glb" --cmd "clip.mode slab" --cmd "plane.rotate u 10" --cmd "slice.mode gray" --cmd "wait frames 2" --screenshot "$OUT/shot_meshonly.png" --dump-state "$D/mesh_only2.json" > "$W/mesh_only2.log" 2>&1
expect_rc "mesh-only: clip + plane ok" 0 $?
$RUN "$VOL" --cmd "slice.mode label" --dump-state "$D/vol_only.json" > "$W/vol_only.log" 2>&1
expect_rc "volume-only: label mode refused (exit 1)" 1 $?
DICOMVIEW_MAX_TEX=128 $RUN "$VOL" --cmd "plane.cap on" --cmd "wait frames 3" --dump-state "$D/vol_small.json" > "$W/vol_small.log" 2>&1
expect_rc "volume-only with 3D texture limit 128" 0 $?
$RUN "$VOL" --cmd "wait frames 2" --cmd "slice.channel volume" --cmd "slice.wl 100 400" --cmd "export.slice $W/exp/vol_slice2.png" --dump-state "$D/vol_ok.json" > "$W/vol_ok.log" 2>&1
expect_rc "volume-only: export.slice + channel + wl" 0 $?
expect_file "volume slice png" "$W/exp/vol_slice2.png"
$RUN "$PROJ" --cmd "prefs.set view.max_display_tris 400000" --cmd "file.open $PROJ" --cmd "wait frames 2" --dump-state "$D/decim.json" > "$W/decim.log" 2>&1
expect_rc "display decimation run" 0 $?
$RUN "$DICOM" --stack 3 --cache "$OUT/cache_unused" --cmd "wait frames 2" --dump-state "$D/stack.json" > "$W/stack.log" 2>&1
expect_rc "single DICOM stack as volume" 0 $?
$RUN "$DICOM" --cache "$PROJ" --cmd "wait frames 2" --dump-state "$D/cached.json" > "$W/cached.log" 2>&1
expect_rc "DICOM dir with cache reuse" 0 $?
$RUN --cmd "file.open $VOL" --cmd "wait jobs" --cmd "wait frames 2" --cmd "series.pick T2 2" --cmd "state.dump $D/openvol.json" > "$W/openvol.log" 2>&1
expect_rc "file.open command + series.pick" 0 $?
cat > "$W/o.chk" <<'EOS'
mesh-only state	mesh_only2	s['project']['kind']=='mesh' and not s['project']['has_volume'] and s['clip']['mode']=='slab' and s['project']['num_meshes']>=1
mesh-only slice mode stays gray	mesh_only2	s['slice']['mode']=='gray'
volume-only state	vol_only	s['project']['kind']=='volume' and s['project']['has_volume'] and not s['project']['has_labels'] and s['slice']['mode']=='gray'
volume channel name + wl	vol_ok	s['slice']['channel']=='volume' and vnear(s['slice']['window'],[100,400])
3D texture downsample	vol_small	max(s['slice']['gray_texture_dims'])<=128 and s['slice']['max_texture_3d']==128
display decimation	decim	s['project']['display_triangles']<s['project']['full_triangles'] and s['project']['display_triangles']<1000000
single stack volume	stack	s['project']['kind']=='stack' and s['project']['has_volume'] and not s['project']['has_labels']
cache reuse	cached	s['project']['has_labels'] and s['project']['num_meshes']>3
file.open volume	openvol	s['project']['kind']=='volume'
EOS
out=$(python3 -I "$HERE/chk.py" "$D" "$W/o.chk"); echo "$out" | grep -v '^PASS'
TOTAL_PASS=$((TOTAL_PASS+$(echo "$out" | grep -c '^PASS'))); TOTAL_FAIL=$((TOTAL_FAIL+$(echo "$out" | grep -c '^FAIL')))

# ---------------------------------------------------------------- 5b. other datasets (regression: gray cap must be visible)
EXT="${DICOMVIEW_TEST_EXT:-$ROOT/out/ext}"
if [ -d "$EXT/dicom_structural" ]; then
    cap_check() { # label png : the exported plane image must have non-zero variance
        local sd
        sd=$($IMG std "$2" 2>/dev/null || echo 0)
        if python3 -I -c "import sys; sys.exit(0 if float('$sd' or 0) > 0.01 else 1)"; then echo "PASS $1 (cap std=$sd)"; TOTAL_PASS=$((TOTAL_PASS+1)); else echo "FAIL $1 (cap empty, std=$sd)"; TOTAL_FAIL=$((TOTAL_FAIL+1)); fi
    }
    $RUN "$EXT/vol/s401_anat_T1w.nii.gz" --cmd "slice.mode gray" --cmd "wait frames 3" --cmd "export.slice $W/ext_vol.png" --cmd "ui.inset 1" --cmd "screenshot $OUT/ext_brain_volume.png" --dump-state "$D/ext_vol.json" > "$W/ext_vol.log" 2>&1
    expect_rc "brain NIfTI volume opens" 0 $?
    cap_check "brain volume: export.slice non-empty" "$W/ext_vol.png"
    $RUN "$EXT/dicom_structural" --stack 0 --cmd "slice.mode gray" --cmd "plane.base axial" --cmd "wait frames 3" --cmd "export.slice $W/ext_stack.png" --dump-state "$D/ext_stack.json" > "$W/ext_stack.log" 2>&1
    expect_rc "brain DICOM --stack 0 opens" 0 $?
    cap_check "brain --stack: export.slice non-empty" "$W/ext_stack.png"
    $RUN "$EXT/dicom_structural" --cache "$W/ext_cache" --cmd "slice.mode gray" --cmd "clip.mode above" --cmd "wait frames 3" --cmd "export.slice $W/ext_proj.png" --dump-state "$D/ext_proj.json" > "$W/ext_proj.log" 2>&1
    expect_rc "brain DICOM dir without --t1 builds (or falls back)" 0 $?
    cap_check "brain DICOM build: export.slice non-empty" "$W/ext_proj.png"
    if [ -d "$EXT/project" ]; then
        $RUN "$EXT/project" --cmd "slice.mode gray" --cmd "wait frames 3" --cmd "export.slice $W/ext_prj2.png" --dump-state "$D/ext_prj2.json" > "$W/ext_prj2.log" 2>&1
        expect_rc "brain T1-only project opens" 0 $?
        cap_check "brain project: export.slice non-empty" "$W/ext_prj2.png"
    fi
    cat > "$D/ext.chk" <<'EOS'
brain volume: gray cap enabled without labels	ext_vol	s['slice']['channel']=='volume' and not s['slice']['maskbody_active'] and s['slice']['mode']=='gray'
brain --stack: plain volume	ext_stack	s['project']['kind']=='stack' and not s['project']['has_labels']
brain project falls back to the first available channel	ext_proj	s['slice']['channel'] in s['slice']['channels'] and len(s['slice']['channels'])>=1 and s['slice']['channel']!=''
EOS
    mv "$D/ext.chk" "$W/ext.chk"
    out=$(python3 -I "$HERE/chk.py" "$D" "$W/ext.chk"); echo "$out" | grep -v '^PASS'
    TOTAL_PASS=$((TOTAL_PASS+$(echo "$out" | grep -c '^PASS'))); TOTAL_FAIL=$((TOTAL_FAIL+$(echo "$out" | grep -c '^FAIL')))
else
    echo "SKIP other-dataset tests: $EXT/dicom_structural not present"
fi

# ---------------------------------------------------------------- 5c. display modes, window presets, bone display,
#                                                                  isolation, label editing, exports (MR, CT, synthetic)
. "$HERE/cli_tools_tests.inc"

# ---------------------------------------------------------------- 6. REPL
printf 'plane.rotate u 9\nstate.dump %s/repl.json\nquit\n' "$D" | $RUN "$VOL" --repl > "$W/repl.log" 2>&1
expect_rc "stdin REPL" 0 $?
python3 -I -c "
import json,sys
s=json.load(open('$D/repl.json'))
sys.exit(0 if abs(s['plane']['angle_u']-9)<0.01 else 1)"
expect_rc "REPL command effect" 0 $?

echo
find "$W" -type f -delete; find "$W" -type d -empty -delete 2>/dev/null
[ "${CLEAN_CACHE:-0}" = 1 ] && find "$TMP" -mindepth 1 -delete 2>/dev/null
echo "CLI TESTS: pass=$TOTAL_PASS fail=$TOTAL_FAIL"
[ "$TOTAL_FAIL" -eq 0 ]
