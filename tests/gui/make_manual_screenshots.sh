#!/usr/bin/env bash
# make_manual_screenshots.sh - renders every screenshot of docs/manual.md and README.md into docs/screenshots/.
# The list of files, captions and producing commands is docs/screenshots/README.md.
#
# usage: tests/gui/make_manual_screenshots.sh [SECTION ...]      (default: every section)
#   sections: open regions layout camera plane slice ct display tissue mrbone ctbone isolate export
#             viewexport prefs cli blender
#
# dicomview runs headless (1600x1000 unless noted) on a private Xvfb display that this script starts and
# kills (software OpenGL, so the screenshots do not depend on a GPU). Projects are built with dicomproc
# from the local aliases (local/data/<alias>) and the public studies (testdata/<alias>) when missing.
# Studies are always opened through these alias paths, never through the targets of the links.
#
# Env: DICOMVIEW, DICOMPROC   binaries (default build/dicomview, build/dicomproc)
#      LOCAL_DATA             local study aliases (default local/data)
#      TESTDATA               public studies (default testdata; tools/fetch_testdata.py downloads them)
#      PRJ                    project directory (default out/manual/<alias>)
#      SHOT_DIR               output directory (default docs/screenshots)
#      SHOT_DISPLAY           X display number for the private Xvfb (default :151)
#      JOBS                   parallel dicomview runs (default 3)
#      SHOT_RAW=1             keep the full-colour PNGs (default: stripped and reduced to 256 colours)
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
DICOMVIEW="${DICOMVIEW:-$ROOT/build/dicomview}"
DICOMPROC="${DICOMPROC:-$ROOT/build/dicomproc}"
LOCAL="${LOCAL_DATA:-$ROOT/local/data}"
TD="${TESTDATA:-$ROOT/testdata}"
P="${PRJ:-$ROOT/out/manual}"
O="${SHOT_DIR:-$ROOT/docs/screenshots}"
DISP="${SHOT_DISPLAY:-:151}"
JOBS="${JOBS:-3}"
SECTIONS="${*:-open regions layout camera plane slice ct display tissue mrbone ctbone isolate export viewexport prefs cli blender}"
mkdir -p "$O" "$P"
SCR="$(mktemp -d "${TMPDIR:-/tmp}/dvshots.XXXXXX")"
FAILED=0

# ---------------------------------------------------------------- private X display
XPID=""
cleanup() {
    jobs -rp | xargs -r kill 2>/dev/null
    [ -n "$XPID" ] && kill "$XPID" 2>/dev/null
    find "$SCR" -mindepth 1 -delete 2>/dev/null; rmdir "$SCR" 2>/dev/null
}
trap cleanup EXIT
if ! xdpyinfo -display "$DISP" >/dev/null 2>&1; then
    # started in a subshell so that it is not a job of this shell (wait / throttle count only renders)
    ( Xvfb "$DISP" -screen 0 1920x1440x24 -nolisten tcp > "$SCR/xvfb.log" 2>&1 & echo $! > "$SCR/xvfb.pid" )
    XPID="$(cat "$SCR/xvfb.pid")"
    for _ in $(seq 50); do xdpyinfo -display "$DISP" >/dev/null 2>&1 && break; sleep 0.1; done
fi
export DISPLAY="$DISP" DICOMVIEW_NO_PRIME=1
S="--headless --no-prefs --size 1600x1000"

# ---------------------------------------------------------------- projects
study_path() { # alias -> study directory (local alias or public test study)
    if [ -d "$LOCAL/$1" ]; then echo "$LOCAL/$1"; elif [ -d "$TD/$1" ]; then echo "$TD/$1"; else echo ""; fi
}
project() { # alias [project-name extra build args...] -> builds $P/<name> once
    local alias="$1" name="${2:-$1}"; shift; [ $# -gt 0 ] && shift
    [ -f "$P/$name/project.json" ] && return 0
    local src; src="$(study_path "$alias")"
    [ -n "$src" ] || { echo "missing study $alias (skipping its screenshots)"; return 1; }
    echo "== building $name from $alias"
    "$DICOMPROC" build "$src" --out "$P/$name" "$@" > "$P/$name.log" 2>&1 || { echo "build of $name failed"; return 1; }
}

# ---------------------------------------------------------------- jobs
throttle() { while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done; }
shot() { # job-name project-dir script-text [extra dicomview args...]; runs in the background
    local name="$1" prj="$2" body="$3"; shift 3
    printf '%s\n' "$body" > "$SCR/$name.txt"
    local args=()
    [ -n "$prj" ] && args+=("$prj")
    ( HOME="${SHOT_HOME:-$HOME}" "$DICOMVIEW" $S "${args[@]}" --script "$SCR/$name.txt" "$@" > "$SCR/$name.log" 2>&1 \
        || { echo "FAILED job $name:"; tail -5 "$SCR/$name.log"; } ) &
    throttle
}
has() { [ -f "$1/project.json" ]; }
want() { case " $SECTIONS " in *" $1 "*) return 0 ;; *) return 1 ;; esac; }
crop() { convert "$1" -crop "$2" +repage "$3"; }   # in geometry out

MR="$P/mri_lumbar"; CTT="$P/ct_temporal_a"; CTI="$P/ct_iac_b"; CHEST="$P/ct_chest_01"; ABD="$P/ct_abdpelvis_contrast_01"
HIP="$P/ct_hip_implant_01"; HEAD="$P/ct_head_01"; BRAIN="$P/mr_brain_01"; KNEE="$P/mr_knee_01"
[ "$SECTIONS" = open ] || for a in mri_lumbar ct_temporal_a ct_iac_b ct_chest_01 ct_abdpelvis_contrast_01 ct_hip_implant_01 ct_head_01 mr_brain_01 mr_knee_01; do
    project "$a"
done
want ctbone && project ct_temporal_a ct_temporal_a_global --ct-bone global
want ct && project ct_head_01 ct_head_01_std --stack HU=1   # standard kernel series (brain window)
HEADSTD="$P/ct_head_01_std"

# visible-tissue presets used by several jobs
CT_BONES="tissue.show none
tissue.show cortical_bone 1
tissue.show cancellous_bone 1
tissue.show metal 1"

# ================================================================ open: file dialog and series pickers
if want open; then
    # The dialogs show full paths: open the studies through links in a neutral directory.
    DEMO=/tmp/demo
    rm -f "$DEMO"/* 2>/dev/null; mkdir -p "$DEMO"
    for a in ct_chest_01 ct_cspine_01 ct_foot_01 mr_brain_01 mr_knee_01 mri_lumbar; do
        src="$(study_path "$a")"
        [ -n "$src" ] && ln -s "$src" "$DEMO/$a"
    done
    ( cd "$DEMO" && "$DICOMVIEW" $S --cmd "ui.open 1" --cmd "wait frames 4" --screenshot "$O/open_file_dialog.png" > "$SCR/open.log" 2>&1 ) &
    throttle
    [ -e "$DEMO/ct_cspine_01" ] && shot open_series_ct "" "wait frames 4
screenshot $O/open_series_picker_ct.png" --pick-series --cache "$DEMO/cache_ct" "$DEMO/ct_cspine_01"
    [ -e "$DEMO/mri_lumbar" ] && shot open_series_mr "" "wait frames 4
screenshot $O/open_series_picker_mr.png" --pick-series --cache "$DEMO/cache_mr" "$DEMO/mri_lumbar"
fi

# ================================================================ regions: one view per body region (montage)
if want regions; then
    has "$HEAD" && shot reg_head "$HEAD" "ui.hud 0
ui.legend 0
view.display volume
volume.mode intensity
volume.tf ct_bone
camera.view anterior
camera.rotate pitch 20
camera.zoom 1.25
wait frames 3
screenshot $O/region_ct_head_bone.png"
    has "$CHEST" && shot reg_chest "$CHEST" "ui.hud 0
ui.legend 0
tissue.show none
tissue.show lung 1
tissue.show cortical_bone 1
tissue.show cancellous_bone 1
tissue.opacity lung 0.55
camera.view anterior
camera.zoom 1.2
wait frames 3
screenshot $O/region_ct_chest_lung.png"
    has "$ABD" && shot reg_abd "$ABD" "ui.hud 0
ui.legend 0
view.display volume
volume.mode mip
volume.tf ct_mip
camera.view anterior
camera.zoom 1.2
wait frames 3
screenshot $O/region_ct_abdomen_mip.png"
    has "$HIP" && shot reg_hip "$HIP" "ui.hud 0
ui.legend 0
$CT_BONES
tissue.opacity cancellous_bone 0.35
tissue.opacity cortical_bone 0.35
camera.view anterior
camera.zoom 1.25
wait frames 3
screenshot $O/region_ct_hip_implant.png"
    has "$BRAIN" && shot reg_brain "$BRAIN" "ui.hud 0
ui.legend 0
ui.meshes 0
plane.cap on
plane.base axial
slice.mode blend
slice.blend 0.45
camera.view inferior
camera.ortho 1
camera.zoom 1.3
wait frames 3
screenshot $O/region_mr_brain_blend.png"
    has "$KNEE" && shot reg_knee "$KNEE" "ui.hud 0
ui.legend 0
ui.meshes 0
plane.cap on
plane.base axial
plane.translate n 47.5
slice.mode blend
slice.blend 0.45
camera.view inferior
camera.ortho 1
camera.zoom 2.2
wait frames 3
screenshot $O/region_mr_knee_blend.png"
fi

# ================================================================ layout, camera, plane, slice (lumbar MRI)
if has "$MR"; then
    want layout && shot layout "$MR" "plane.base sagittal
clip.mode below
slice.mode blend
ui.inset 1
ui.bbox 1
probe.inset 0.45 0.5
wait frames 4
screenshot $O/layout_main_window.png
ui.inset 0
ui.bbox 0
wait frames 2
screenshot $SCR/layout_full.png
ui.help 1
wait frames 4
screenshot $O/layout_help_overlay.png
ui.help 0
prefs.set screenshot.dir $SCR
ui.console 1
echo > camera.view right
camera.view right
echo > clip.mode slab
clip.mode slab
echo > slice.mode blend
slice.mode blend
echo > tissue.opacity csf 0.5
tissue.opacity csf 0.5
echo > window.preset list
window.preset list
wait frames 4
screenshot layout_console.png"

    want camera && shot camera "$MR" "ui.meshes 0
plane.cap on
plane.base sagittal
plane.rotate v 20
slice.mode blend
camera.view left
camera.rotate yaw -35
camera.rotate pitch 10
wait frames 3
screenshot $O/camera_plane_only_mpr.png"

    want plane && shot plane "$MR" "camera.view right
clip.mode above
plane.base sagittal
wait frames 2
screenshot $O/plane_clip_above.png
camera.reset
clip.mode below
wait frames 2
screenshot $O/plane_clip_below.png
clip.mode slab
clip.slab 24
wait frames 2
screenshot $O/plane_clip_slab.png
clip.mode ghost
clip.flip
clip.ghost 0.18
wait frames 2
screenshot $O/plane_clip_ghost.png
camera.reset
plane.base coronal
plane.rotate u -25
plane.rotate n 10
clip.mode below
slice.mode blend
camera.view anterior
camera.rotate yaw 30
camera.rotate pitch -15
camera.zoom 1.3
wait frames 3
screenshot $O/plane_oblique.png"

    want slice && shot slice "$MR" "ui.meshes 0
ui.hud 0
ui.legend 0
plane.cap on
plane.base sagittal
camera.view left
camera.ortho 1
camera.zoom 1.15
slice.mode gray
wait frames 2
screenshot $SCR/slice_gray.png
slice.mode label
wait frames 2
screenshot $SCR/slice_label.png
slice.mode blend
slice.blend 0.5
wait frames 2
screenshot $SCR/slice_blend.png"
fi

# ================================================================ camera presets (CT IAC bones)
if want camera && has "$CTI"; then
    for v in anterior left superior; do
        shot "camera_$v" "$CTI" "ui.hud 0
ui.legend 0
$CT_BONES
camera.view $v
camera.zoom 1.3
wait frames 3
screenshot $SCR/camera_$v.png"
    done
fi

# ================================================================ CT window presets and HU probe
if want ct; then
    if has "$CHEST"; then
        for w in soft_tissue lung bone mediastinum; do
            shot "ctwin_$w" "$CHEST" "ui.meshes 0
ui.legend 0
plane.cap on
plane.base axial
camera.view inferior
camera.ortho 1
camera.zoom 1.7
window.preset $w
wait frames 3
screenshot $SCR/ctwin_$w.png"
        done
    fi
    has "$HEADSTD" && shot ct_probe "$HEADSTD" "ui.meshes 0
plane.cap on
plane.base axial
plane.translate n -58
camera.view inferior
camera.ortho 1
camera.zoom 1.4
window.preset brain
ui.inset 1
probe.inset 0.5 0.7
wait frames 4
screenshot $O/ct_window_brain_hu_probe.png"
fi

# ================================================================ display modes and volume rendering
if want display; then
    has "$MR" && shot disp_mr "$MR" "plane.base sagittal
clip.mode off
view.display volume
volume.mode label
camera.view left
camera.rotate yaw -35
wait frames 3
screenshot $O/display_volume_label_mr.png
view.display hybrid
volume.mode mip
volume.tf mr_mip
clip.mode slab
clip.slab 30
camera.reset
wait frames 3
screenshot $O/display_hybrid_mip_slab.png
view.display volume
volume.mode label
volume.cpu 1
camera.view left
camera.rotate yaw -35
wait frames 6
screenshot $O/display_volume_cpu_fallback.png
volume.cpu 0
ui.display 1
wait frames 4
screenshot $O/display_settings_window.png"
    has "$CTT" && shot disp_ctbone "$CTT" "view.display volume
volume.mode intensity
volume.tf ct_bone
camera.view left
camera.zoom 1.3
wait frames 3
screenshot $O/display_volume_ct_bone.png"
    has "$ABD" && shot disp_abd "$ABD" "view.display volume
volume.mode intensity
volume.tf ct_soft_tissue
camera.view anterior
camera.zoom 1.2
wait frames 3
screenshot $O/display_volume_ct_soft_tissue.png"
fi

# ================================================================ tissue panel and range editor
if want tissue; then
    has "$CHEST" && shot tis_ct "$CHEST" "ui.tissues 1
tissue.select fat
tissue.show none
tissue.show lung 1
tissue.show cortical_bone 1
tissue.show cancellous_bone 1
tissue.opacity lung 0.55
camera.view anterior
camera.pan 260 0
wait frames 300
screenshot $O/tissue_panel_ct_range_editor.png" --size 1600x1340
    has "$MR" && shot tis_mr "$MR" "ui.tissues 1
tissue.select csf
plane.base sagittal
clip.mode below
slice.mode label
wait frames 300
screenshot $O/tissue_panel_mr_range_editor.png" --size 1600x1340
    has "$MR" && shot tis_apply "$MR" "plane.base sagittal
clip.mode below
slice.mode label
ui.tissues 1
tissue.select csf
tissue.range csf T2 5.0 inf
wait frames 300
screenshot $O/tissue_range_before_apply.png
tissue.apply
wait jobs
wait frames 300
screenshot $O/tissue_range_after_apply.png"
    has "$HIP" && shot tis_solo "$HIP" "tissue.solo metal
tissue.show cortical_bone 1
tissue.opacity cortical_bone 0.25
camera.view anterior
camera.zoom 1.5
ui.tissues 1
tissue.select metal
wait frames 120
screenshot $O/tissue_solo_metal_ct.png"
fi

# ================================================================ MRI bone features (lumbar, knee)
if want mrbone; then
    has "$MR" && shot mrbone "$MR" "plane.base sagittal
plane.translate n -3
ui.meshes 0
plane.cap on
camera.view left
camera.ortho 1
camera.zoom 1.5
slice.mode label
tissue.show none
tissue.show marrow_fatty 1
tissue.show cortical_bone 1
tissue.show posterior_elements 1
slice.hidden transparent
wait frames 3
screenshot $O/mrbone_classes_label.png
tissue.show all
slice.mode gray
bone.outline 1
bone.outline_width 2
wait frames 3
screenshot $O/mrbone_outline.png
bone.outline 0
ui.hud 0
ui.legend 0
camera.zoom 1.8
wait frames 2
screenshot $SCR/mrbone_gray.png
bone.edge 1
bone.edge_strength 1.5
wait frames 2
screenshot $SCR/mrbone_edge.png
bone.edge 0
ui.hud 1
ui.legend 1
camera.ortho 0
camera.reset
ui.meshes 1
plane.cap auto
tissue.show none
bone.field 1
wait jobs
camera.view left
camera.rotate yaw -30
camera.zoom 1.4
wait frames 3
screenshot $O/mrbone_field_surface.png"
    has "$KNEE" && shot mrbone_knee "$KNEE" "tissue.show none
bone.field 1
wait jobs
plane.base axial
plane.translate n 47.5
clip.mode above
slice.mode gray
bone.outline 1
bone.outline_width 2
camera.view anterior
camera.rotate pitch 35
camera.zoom 1.6
wait frames 3
screenshot $O/mrbone_knee_field_outline.png"
fi

# ================================================================ CT bone: half-maximum surface
if want ctbone; then
    for v in "$CTT:ctbone_local" "$P/ct_temporal_a_global:ctbone_global"; do
        prj="${v%%:*}"; nm="${v##*:}"
        has "$prj" && shot "$nm" "$prj" "ui.hud 0
ui.legend 0
ui.meshes 0
plane.cap on
plane.base axial
slice.mode gray
window.preset temporal_bone
bone.outline 1
bone.outline_width 2
camera.view inferior
camera.ortho 1
camera.zoom 2.4
wait frames 3
screenshot $SCR/$nm.png"
    done
    has "$CTT" && shot ctbone_main "$CTT" "tissue.show none
tissue.show cortical_bone 1
tissue.show cancellous_bone 1
plane.base axial
clip.mode below
slice.mode gray
window.preset temporal_bone
bone.outline 1
bone.outline_width 2
camera.view superior
camera.rotate pitch 35
camera.zoom 1.3
wait frames 3
screenshot $O/ctbone_halfmax_surface_outline.png
ui.meshes 0
plane.cap on
camera.view inferior
camera.ortho 1
camera.zoom 1.6
slice.mode blend
wait frames 3
screenshot $O/ctbone_slice_blend_outline.png"
fi

# ================================================================ isolation tools (lumbar)
if want isolate && has "$MR"; then
    shot iso_pick "$MR" "plane.base sagittal
clip.mode off
isolate.split 2
isolate.pick -7 25 60
wait jobs
isolate.solo
camera.view left
camera.rotate yaw -30
camera.center -7 25 60
camera.zoom 3.5
wait frames 3
screenshot $O/isolate_vertebra_solo.png
camera.pan 300 0
ui.isolate 1
wait frames 4
screenshot $O/isolate_window.png"
    shot iso_roi "$MR" "isolate.clear
roi.set -45 -20 -40 45 90 80
camera.reset
wait frames 3
screenshot $O/isolate_roi_box.png"
    shot iso_paint "$MR" "plane.base sagittal
clip.mode below
slice.mode label
ui.inset 1
paint.class csf
paint.mode paint
paint.radius 6
paint.stroke 0.30 0.55 0.40 0.57 0.50 0.55
wait jobs
ui.isolate 1
wait frames 4
screenshot $O/isolate_paint_inset.png"
fi

# ================================================================ 3D model export dialog
if want export && has "$CTT"; then
    shot exp_model "$CTT" "tissue.show none
tissue.show cortical_bone 1
camera.view left
camera.pan 280 0
ui.export_model 1
wait frames 4
screenshot $O/export_model_dialog.png"
fi

# ================================================================ view export, figure builder
if want viewexport && has "$MR"; then
    shot vexp "$MR" "plane.base sagittal
clip.mode below
slice.mode blend
ui.export_view 1
wait frames 4
screenshot $O/viewexport_dialog.png
ui.export_view 0
figure.layout rows=2 cols=2 panels=3d,axial,coronal,sagittal titles=3D,Axial,Coronal,Sagittal title=Lumbar_spine
figure.preview
ui.export_view 1
wait frames 4
screenshot $O/viewexport_figure_builder.png
ui.export_view 0
export.figure $O/viewexport_figure_output.png size=480x480 title=Lumbar_spine_MRI
camera.ortho 1
camera.view left
export.view $O/viewexport_annotated_3d.png w=1600 h=1000 legend=tr scalebar=1 cube=1 title=Lumbar_spine
camera.ortho 0"
    has "$CHEST" && shot vexp_ct "$CHEST" "plane.base axial
slice.mode blend
window.preset lung
export.view $O/viewexport_plane_legend_transparent.png view=plane w=1100 h=1100 legend=br scalebar=1 orient=1 transparent=1 title=Chest_CT_axial"
fi

# ================================================================ preferences
if want prefs && has "$MR"; then
    SHOT_HOME=/home/user shot prefs "$MR" "ui.prefs 1
wait frames 4
screenshot $O/prefs_colors_key_bindings.png
ui.prefs_settings 1
wait frames 4
screenshot $O/prefs_settings.png
ui.prefs_settings 0
prefs.rebind plane_rot_u_plus
wait frames 4
screenshot $O/prefs_key_rebinding.png
ui.close"
fi

wait

# ================================================================ dicomproc outputs
if want cli; then
    if has "$CHEST"; then
        "$DICOMPROC" render --vol "$CHEST/ch_HU.nii.gz" --plane axial --at 0,0,-150 --window-preset lung \
            --labels "$CHEST/labels.nii.gz" --config "$CHEST/tissues.json" --alpha 0.35 --legend --scalebar --orient \
            --legend-corner br --size 900x900 --title "Chest CT, lung window" --out "$O/cli_render_plane.png" --no-sidecar \
            > "$SCR/cli1.log" 2>&1 || { echo "FAILED cli render plane"; tail -3 "$SCR/cli1.log"; }
    fi
    if has "$CTT"; then
        "$DICOMPROC" render --vol "$CTT/ch_HU.nii.gz" --volume --tf ct_bone --view left --orient --size 900x700 \
            --title "dicomproc render --volume (ct_bone)" --out "$O/cli_render_volume.png" --no-sidecar \
            > "$SCR/cli2.log" 2>&1 || { echo "FAILED cli render volume"; tail -3 "$SCR/cli2.log"; }
    fi
    if has "$CHEST"; then
        "$DICOMPROC" figure "$CHEST" --panels 3d,axial,coronal,sagittal --rows 1 --cols 4 --size 420x420 \
            --window-preset lung --tf ct_bone --title "dicomproc figure: chest CT" --out "$O/cli_figure.png" > "$SCR/cli3.log" 2>&1 \
            || { echo "FAILED cli figure"; tail -3 "$SCR/cli3.log"; }
        rm -f "$O/cli_figure.png.json"
    fi
    if has "$MR"; then
        "$DICOMPROC" qc "$MR" --out "$SCR/qc" > "$SCR/cli4.log" 2>&1 || { echo "FAILED cli qc"; tail -3 "$SCR/cli4.log"; }
        [ -f "$SCR/qc/qc_midsagittal.png" ] && cp "$SCR/qc/qc_midsagittal.png" "$O/cli_qc_midsagittal.png"
    fi
fi

# ================================================================ Blender import of an exported GLB
if want blender && has "$CTT" && command -v blender >/dev/null 2>&1; then
    "$DICOMPROC" export "$CTT" --out "$SCR/temporal_bone.glb" --tissues cortical_bone --decimate 0.5 > "$SCR/bl_exp.log" 2>&1
    cat > "$SCR/bl.py" <<'PY'
import sys, math, bpy
from mathutils import Vector
glb, out = sys.argv[sys.argv.index("--") + 1:][:2]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=glb)
objs = [o for o in bpy.data.objects if o.type == 'MESH']
lo = Vector((1e9, 1e9, 1e9)); hi = Vector((-1e9, -1e9, -1e9))
for o in objs:
    for c in o.bound_box:
        w = o.matrix_world @ Vector(c)
        lo = Vector(map(min, lo, w)); hi = Vector(map(max, hi, w))
ctr = (lo + hi) / 2; size = max(hi - lo)
scn = bpy.context.scene
cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam")); scn.collection.objects.link(cam)
cam.location = ctr + Vector((size * 2.2, -size * 0.6, size * 0.5))   # patient right side, slightly anterior and above
d = ctr - cam.location; cam.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
cam.data.clip_start = size * 0.01; cam.data.clip_end = size * 100   # the model is ~0.1 m (glTF metres)
scn.camera = cam
sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", 'SUN')); scn.collection.objects.link(sun)
sun.rotation_euler = (math.radians(50), math.radians(10), math.radians(60)); sun.data.energy = 3.0
world = bpy.data.worlds.new("w"); scn.world = world; world.color = (0.08, 0.09, 0.11)
# Workbench engine with the material colours and studio lighting: works headless and does not depend on
# the Cycles kernels or the OpenColorIO data of the installation
scn.render.engine = 'BLENDER_WORKBENCH'
scn.display.shading.light = 'STUDIO'; scn.display.shading.color_type = 'MATERIAL'
scn.display.shading.show_cavity = True; scn.display.shading.show_shadows = True
scn.display.render_aa = '16'
scn.render.resolution_x, scn.render.resolution_y = 1200, 800
scn.render.filepath = out
bpy.ops.render.render(write_still=True)
print("objects:", [(o.name, len(o.data.polygons)) for o in objs])
PY
    blender -b --python "$SCR/bl.py" -- "$SCR/temporal_bone.glb" "$O/export_blender_glb_import.png" > "$SCR/bl.log" 2>&1 \
        || { echo "FAILED blender render"; tail -5 "$SCR/bl.log"; }
fi

# ================================================================ crops and montages
label_tile() { # in label out
    convert "$1" -gravity North -background '#111418' -splice 0x34 -font DejaVu-Sans -pointsize 22 -fill '#e0e0e0' \
        -annotate +0+5 "$2" "$3"
}
[ -f "$SCR/layout_console.png" ] && mv "$SCR/layout_console.png" "$O/layout_console.png"
if want layout && [ -f "$SCR/layout_full.png" ]; then
    crop "$SCR/layout_full.png" 330x150+8+26 "$SCR/hud.png"
    convert "$SCR/layout_full.png" -gravity NorthEast -crop 440x200+0+26 +repage "$SCR/legend.png"
    convert "$SCR/hud.png" "$SCR/legend.png" -background '#111418' -gravity north +append -filter point -resize 200% \
        "$O/layout_hud_legend_closeup.png"
fi
if want slice && [ -f "$SCR/slice_blend.png" ]; then
    for m in gray label blend; do crop "$SCR/slice_$m.png" 560x900+520+60 "$SCR/sc_$m.png"; label_tile "$SCR/sc_$m.png" "$m" "$SCR/sl_$m.png"; done
    convert "$SCR/sl_gray.png" "$SCR/sl_label.png" "$SCR/sl_blend.png" -background '#111418' +append "$O/slice_gray_label_blend.png"
fi
if want camera && [ -f "$SCR/camera_superior.png" ]; then
    for v in anterior left superior; do crop "$SCR/camera_$v.png" 1000x800+300+120 "$SCR/cc_$v.png"; label_tile "$SCR/cc_$v.png" "camera.view $v" "$SCR/cl_$v.png"; done
    convert "$SCR/cl_anterior.png" "$SCR/cl_left.png" "$SCR/cl_superior.png" -background '#111418' +append -resize 66% "$O/camera_preset_views.png"
fi
if want ct && [ -f "$SCR/ctwin_lung.png" ]; then
    for w in soft_tissue lung bone mediastinum; do
        crop "$SCR/ctwin_$w.png" 820x880+395+70 "$SCR/cw.png"; label_tile "$SCR/cw.png" "window.preset $w" "$SCR/cwl_$w.png"
    done
    convert \( "$SCR/cwl_soft_tissue.png" "$SCR/cwl_lung.png" +append \) \( "$SCR/cwl_bone.png" "$SCR/cwl_mediastinum.png" +append \) \
        -background '#111418' -append -resize 55% "$O/ct_window_presets.png"
fi
if want mrbone && [ -f "$SCR/mrbone_edge.png" ]; then
    crop "$SCR/mrbone_gray.png" 600x900+500+60 "$SCR/mg.png"; label_tile "$SCR/mg.png" "gray" "$SCR/mgl.png"
    crop "$SCR/mrbone_edge.png" 600x900+500+60 "$SCR/me.png"; label_tile "$SCR/me.png" "bone.edge 1 (strength 1.5)" "$SCR/mel.png"
    convert "$SCR/mgl.png" "$SCR/mel.png" -background '#111418' +append "$O/mrbone_edge_enhanced.png"
fi
if want ctbone && [ -f "$SCR/ctbone_global.png" ] && [ -f "$SCR/ctbone_local.png" ]; then
    crop "$SCR/ctbone_local.png" 900x900+350+60 "$SCR/bl1.png"; label_tile "$SCR/bl1.png" "--ct-bone local_halfmax (default)" "$SCR/bl1l.png"
    crop "$SCR/ctbone_global.png" 900x900+350+60 "$SCR/bl2.png"; label_tile "$SCR/bl2.png" "--ct-bone global (226 HU)" "$SCR/bl2l.png"
    convert "$SCR/bl1l.png" "$SCR/bl2l.png" -background '#111418' +append -resize 75% "$O/ctbone_local_vs_global.png"
fi
if want regions && [ -f "$O/region_ct_head_bone.png" ]; then
    r=()
    for f in region_ct_head_bone:"CT skull base (volume, ct_bone)" region_ct_chest_lung:"CT chest (lung, bone)" region_ct_abdomen_mip:"CT abdomen (MIP)" \
             region_ct_hip_implant:"CT pelvis (metal implants)" region_mr_brain_blend:"MR brain (blend)" region_mr_knee_blend:"MR knee (blend)"; do
        n="${f%%:*}"; t="${f#*:}"
        [ -f "$O/$n.png" ] || continue
        convert "$O/$n.png" -crop 1000x940+300+40 +repage -resize 60% "$SCR/rt.png"; label_tile "$SCR/rt.png" "$t" "$SCR/rl_$n.png"; r+=("$SCR/rl_$n.png")
        rm -f "$O/$n.png"
    done
    if [ ${#r[@]} -eq 6 ]; then
        convert \( "${r[0]}" "${r[1]}" "${r[2]}" +append \) \( "${r[3]}" "${r[4]}" "${r[5]}" +append \) -background '#111418' -append \
            "$O/regions_overview.png"
    fi
fi

# ================================================================ size reduction (no metadata, 256 colours)
if [ "${SHOT_RAW:-0}" != 1 ]; then
    for f in "$O"/*.png; do
        [ -f "$f" ] || continue
        case "$f" in *transparent*) convert "$f" -strip "$f.tmp.png" && mv "$f.tmp.png" "$f"; continue ;; esac
        convert "$f" -strip -dither FloydSteinberg -colors 256 "PNG8:$f.tmp" && mv "$f.tmp" "$f"
    done
fi
ls -la "$O" | tail -n +2
du -sh "$O"
