# cli_tools_tests.inc - sourced by run_cli_tests.sh (uses RUN, D, W, PROJ, TMP, HERE, DICOM, DICOMPROC, VCORE,
# run_group, expect_rc, expect_file, TOTAL_PASS, TOTAL_FAIL).
# Display modes (GPU ray marcher + CPU fallback), CT window presets, MRI bone display, isolation, ROI,
# paint / erase with undo and the labels_edit layer, island / hole cleanup, 3D model export (all formats,
# re-imported), view / figure export (tiled high-res, 16-bit TIFF, legend pixels, transparency) and the
# dicomproc render / figure / isolate / export commands, on the MR project, a CT project and a
# synthetic project with known geometry (tests/test_viewer_core.cpp make_project).

check() { # label, shell condition (eval)
    if eval "$2"; then echo "PASS $1"; TOTAL_PASS=$((TOTAL_PASS+1)); else echo "FAIL $1 :: $2"; TOTAL_FAIL=$((TOTAL_FAIL+1)); fi
}
# image checks with the stdlib-only tests/gui/imgtool.py ($IMG; no ImageMagick needed, same results on macOS)
img_wh() { $IMG wh "$1" 2>/dev/null; }
img_depth() { $IMG depth "$1" 2>/dev/null; }
img_opaque() { $IMG opaque "$1" 2>/dev/null; }
# pixels of one exact colour inside a crop: file, crop geometry (WxH+X+Y), r g b
color_count() { $IMG color_count "$1" "$2" "$3" "$4" "$5" 2>/dev/null || echo 0; }
# number of differing pixels of two equally sized images inside a crop
diff_count() { $IMG diff_count "$1" "$2" "$3" 2>/dev/null; }
# (tr: the Windows programs end their lines with CR LF)
read_model() { "$VCORE" read_model "$1" 2>/dev/null | tr -d '\r'; }
model_items() { read_model "$1" | awk '/^items/ {print $2}'; }
model_has() { read_model "$1" | grep -q "^item $2 "; }
tissue_rgb() { # project tissue -> "r g b"
    python3 -I -c "
import json,sys
d=json.load(open(sys.argv[1]+'/tissues.json'))
for c in d['classes']:
    if c['name']==sys.argv[2]: print(*c['color'][:3])" "$1" "$2"
}

[ -x "$DICOMPROC" ] || { echo "FAIL dicomproc not found: $DICOMPROC"; TOTAL_FAIL=$((TOTAL_FAIL+1)); }
[ -x "$VCORE" ] || { echo "FAIL test_viewer_core not found: $VCORE"; TOTAL_FAIL=$((TOTAL_FAIL+1)); }
X="$W/exp7"; mkdir -p "$X"
RUNS="tmo $TMO $DICOMVIEW --headless --no-prefs --size 800x600"

# ---------------------------------------------------------------- prerequisites: synthetic + CT projects
SYN="$TMP/synth"
rm -rf "$SYN"
"$VCORE" make_project "$SYN" > "$W/synth.log" 2>&1
expect_rc "synthetic project generated" 0 $?
CTP="$TMP/ct"
CTDIR="${DICOMVIEW_TEST_CT:-}"
CTSTACK=""
if [ -z "$CTDIR" ]; then
    base="$(dirname "$DICOM")"
    if [ -d "$base/ct_temporal_a" ]; then CTDIR="$base/ct_temporal_a"; CTSTACK="--stack HU=3";
    elif [ -d "$base/ct_iac_b" ]; then CTDIR="$base/ct_iac_b"; fi
fi
HAVE_CT=0
if [ -n "$CTDIR" ] && [ -d "$CTDIR" ]; then
    if [ ! -f "$CTP/project.json" ]; then
        echo "== building the CT test project (once)"
        "$DICOMPROC" build "$CTDIR" --out "$CTP" $CTSTACK --no-exports > "$W/ct_build.log" 2>&1
        expect_rc "CT project build" 0 $?
    fi
    [ -f "$CTP/project.json" ] && HAVE_CT=1
else
    echo "FAIL no CT study (set DICOMVIEW_TEST_CT)"; TOTAL_FAIL=$((TOTAL_FAIL+1))
fi

# ---------------------------------------------------------------- 7a. MR: display modes + bone display
cat > "$W/mr7.txt" <<EOS
view.display volume
volume.mode label
wait frames 2
state.dump $D/m7_label.json
screenshot $X/mr_vr_label.png
volume.mode intensity
volume.tf mr_generic
volume.quality high
volume.opacity 0.7
volume.jitter 0
volume.shading 0
volume.maskhidden 0
wait frames 2
state.dump $D/m7_opts.json
screenshot $X/mr_vr_int.png
volume.mode mip
view.display hybrid
clip.mode slab
wait frames 2
screenshot $X/mr_vr_hybrid.png
state.dump $D/m7_hybrid.json
volume.cpu 1
wait frames 2
screenshot $X/mr_vr_cpu.png
state.dump $D/m7_cpu.json
volume.cpu 0
view.display next
clip.mode off
state.dump $D/m7_mesh.json
slice.mode blend
bone.outline 1
bone.outline_color 255 0 0
bone.outline_width 3
bone.outline_classes marrow
bone.edge 1
bone.edge_strength 1.5
wait frames 2
export.view $X/mr_bone_slice.png view=plane w=600 h=600
state.dump $D/m7_bone.json
bone.outline 0
bone.edge 0
export.view $X/mr_plain_slice.png view=plane w=600 h=600
bone.outline_classes default
bone.field 1
wait jobs
state.dump $D/m7_field.json
bone.field 0
bone.classes 0
state.dump $D/m7_bcls.json
bone.classes 1
prefs.save $X/prefs7.json
export.view $X/mr_plane.png view=plane w=600 h=600 legend=tr orient=1 scalebar=1
state.dump $D/m7_end.json
EOS
cat > "$W/mr7.chk" <<'EOS'
volume display, label mode, GPU path	m7_label	s['volume']['display']=='volume' and s['volume']['mode']=='label' and s['volume']['visible'] and s['volume']['path']=='gpu' and s['volume']['renders']>0
volume options in state	m7_opts	s['volume']['mode']=='intensity' and s['volume']['tf']=='mr_generic' and near(s['volume']['quality'],2,0.6) and near(s['volume']['opacity'],0.7) and not s['volume']['jitter'] and not s['volume']['shading'] and not s['volume']['mask_hidden']
hybrid + MIP + clip	m7_hybrid	s['volume']['display']=='hybrid' and s['volume']['mode']=='mip' and s['clip']['mode']=='slab' and s['ui']['meshes']
CPU fallback renders	m7_cpu	s['volume']['path']=='cpu' and s['volume']['cpu_forced'] and s['volume']['cpu_last_ms']>0
view.display next cycles to mesh	m7_mesh	s['volume']['display']=='mesh' and not s['volume']['visible']
bone outline state	m7_bone	s['bone']['outline'] and s['bone']['outline_color']==[1,0,0] and near(s['bone']['outline_width'],3) and s['bone']['outline_patterns']=='marrow' and all('marrow' in n for n in s['bone']['bone_classes']) and len(s['bone']['bone_classes'])>=1
edge-enhanced gray state	m7_bone	s['bone']['edge'] and near(s['bone']['edge_strength'],1.5)
bone field from labels or project file	m7_field	s['bone']['field_active'] and s['bone']['field_source'] in ('labels','file:BONE') and s['bone']['field_triangles']>1000
bone classes toggle disables bone classes	m7_bcls	not s['bone']['classes_enabled'] and not T('marrow_fatty')['enabled'] and not s['bone']['field_active']
bone classes back on, no errors	m7_end	s['bone']['classes_enabled'] and T('marrow_fatty')['enabled'] and s['counters']['errors']==0
plane export with annotations	m7_end	s['export']['kind']=='view' and s['export']['ok'] and s['export']['width']==600 and s['export']['legend_entries']>=3
EOS
run_group mr7 "$W/mr7.txt" "$W/mr7.chk" "$PROJ"
for f in mr_vr_label mr_vr_int mr_vr_hybrid mr_vr_cpu mr_bone_slice mr_plane; do expect_file "MR image $f" "$X/$f.png"; cp -f "$X/$f.png" "$OUT/" 2>/dev/null; done
python3 -I - "$X/prefs7.json" <<'PY'
import json, sys
p = json.load(open(sys.argv[1]))
ok = p.get("bone.outline") is False and p.get("bone.edge") is False and abs(p.get("bone.edge_strength", 0) - 1.5) < 1e-6 \
    and abs(p.get("bone.outline_width", 0) - 3) < 1e-6 and "volume.quality" in p and "bone.outline_color" in p
print(("PASS" if ok else "FAIL"), "bone display + volume settings saved in prefs")
sys.exit(0 if ok else 1)
PY
rc=$?; TOTAL_PASS=$((TOTAL_PASS+1-rc)); TOTAL_FAIL=$((TOTAL_FAIL+rc))
n=$(diff_count "$X/mr_bone_slice.png" "$X/mr_plain_slice.png" "100%x100%+0+0")
check "bone outline + edge change the plane image ($n px)" "[ \"${n:-0}\" -gt 500 ]"
n=$(color_count "$X/mr_bone_slice.png" "100%x100%+0+0" 255 0 0)
check "bone outline drawn in the configured colour ($n px)" "[ \"${n:-0}\" -gt 50 ]"
n=$(diff_count "$X/mr_vr_label.png" "$X/mr_vr_int.png" "100%x100%+0+0")
check "label and intensity volume renderings differ ($n px)" "[ \"${n:-0}\" -gt 1000 ]"
$RUN "$PROJ" --cmd "window.preset bone" > "$W/mr_wp.log" 2>&1
expect_rc "window.preset refused on MR (no CT presets)" 1 $?

# ---------------------------------------------------------------- 7b. synthetic project: isolation, ROI, paint, cleanup, save/reload
cat > "$W/sy.txt" <<EOS
state.dump $D/sy0.json
isolate.pick 0 -2 -16
wait jobs
state.dump $D/sy_iso.json
isolate.solo
state.dump $D/sy_solo.json
export.model $X/iso.glb isolated=1
wait jobs
state.dump $D/sy_isoexp.json
isolate.classes marrow_fatty,disc_annulus,disc_nucleus
isolate.pick 0 -2 -16
wait jobs
state.dump $D/sy_iso3.json
isolate.split 4
isolate.classes auto
isolate.connectivity 6
isolate.pick 0 -2 -16
wait jobs
state.dump $D/sy_split.json
isolate.clear
tissue.show all
isolate.split 0
isolate.connectivity 26
state.dump $D/sy_clr.json
roi.set -20 -20 -40 20 20 -9
state.dump $D/sy_roi.json
export.model $X/roi.stl roi=1 tissues=marrow_fatty
wait jobs
roi.axis z -40 0
state.dump $D/sy_roiaxis.json
plane.base axial
clip.mode slab
roi.from_clip
state.dump $D/sy_roiclip.json
roi.clear
clip.mode off
paint.class csf
paint.mode paint
paint.shape sphere
paint.radius 3
paint.stroke world 20 -20 0
wait jobs
state.dump $D/sy_paint.json
paint.undo
wait jobs
state.dump $D/sy_undo.json
paint.redo
wait jobs
state.dump $D/sy_redo.json
paint.mode erase
paint.stroke world 20 -20 0
wait jobs
paint.undo
wait jobs
paint.mode off
islands.remove 30 all
wait jobs
state.dump $D/sy_islands.json
holes.fill marrow_fatty
wait jobs
state.dump $D/sy_holes.json
bone.field 1
wait jobs
state.dump $D/sy_field.json
bone.field 0
project.save
state.dump $D/sy_saved.json
EOS
cat > "$W/sy.chk" <<'EOS'
synthetic project loaded	sy0	s['project']['has_labels'] and T('marrow_fatty')['voxels']==2*25*21*17-27+27 and s['paint']['edited_voxels']==0
isolate.pick: seed component = vertebral body 1	sy_iso	s['isolate']['active'] and s['isolate']['voxels']==25*21*17-27 and s['isolate']['class_ids']==[6] and s['isolate']['triangles']>0
isolated structure is a temporary class with a mesh	sy_iso	T('isolated')['triangles']>0 and T('isolated')['id']==s['isolate']['class_id']
isolate.solo shows only the isolated structure	sy_solo	T('isolated')['visible'] and not T('marrow_fatty')['visible'] and not T('csf')['visible']
export.model isolated=1	sy_isoexp	s['export']['kind']=='model' and s['export']['ok'] and len(s['export']['items'])==1
isolate.classes: bodies + disc	sy_iso3	s['isolate']['voxels']==2*(25*21*17)-27+25*21*11 and set(s['isolate']['class_ids'])==set([4,5,6])
split / connectivity in state	sy_split	near(s['isolate']['split_mm'],4) and s['isolate']['connectivity']==6 and s['isolate']['active']
isolate.clear removes the temporary class	sy_clr	not s['isolate']['active'] and all(t['name']!='isolated' for t in s['tissues'])
roi.set	sy_roi	s['roi']['active'] and vnear(s['roi']['min'],[-20,-20,-40]) and vnear(s['roi']['max'],[20,20,-9])
roi.axis	sy_roiaxis	vnear(s['roi']['min'],[-20,-20,-40]) and vnear(s['roi']['max'],[20,20,0])
roi.from_clip (axial slab)	sy_roiclip	s['roi']['active'] and s['roi']['max'][2]-s['roi']['min'][2] < 30 and s['roi']['max'][0]-s['roi']['min'][0] > 60
paint stroke (sphere r=3, csf)	sy_paint	s['paint']['edited_voxels']>50 and s['paint']['undo_depth']==1 and s['paint']['class']=='csf' and s['paint']['shape']=='sphere'
paint changed the tissue volumes	sy_paint	T('csf')['voxels']==d['sy0']['tissues'][1]['voxels']+s['paint']['edited_voxels']
undo	sy_undo	s['paint']['edited_voxels']==0 and s['paint']['redo_depth']==1 and T('csf')['voxels']==d['sy0']['tissues'][1]['voxels']
redo	sy_redo	s['paint']['edited_voxels']==d['sy_paint']['paint']['edited_voxels']
islands.remove 30 mm3: the 27-voxel marrow island	sy_islands	T('marrow_fatty')['voxels']==d['sy_redo']['tissues'][6]['voxels']-27 and '27' in s['paint']['last_cleanup']
holes.fill marrow_fatty: the 27-voxel cavity	sy_holes	T('marrow_fatty')['voxels']==d['sy_islands']['tissues'][6]['voxels']+27
bone field from field_BONE.nii.gz	sy_field	s['bone']['field_active'] and s['bone']['field_source']=='file:BONE' and s['bone']['field_triangles']>500
saved with the edit layer, no errors	sy_saved	s['counters']['errors']==0 and s['paint']['file'].endswith('labels_edit.nii.gz')
EOS
run_group sy "$W/sy.txt" "$W/sy.chk" "$SYN"
expect_file "labels_edit.nii.gz written" "$SYN/labels_edit.nii.gz"
expect_file "labels_edit sidecar written" "$SYN/labels_edit.nii.gz.json"
check "isolated GLB re-imports with one item" "[ \"\$(model_items $X/iso.glb)\" = 1 ] && model_has $X/iso.glb isolated"
check "ROI STL export (per tissue file) re-imports" "[ \"\$(model_items $X/roi_marrow_fatty.stl)\" = 1 ]"
zmax=$(read_model "$X/roi_marrow_fatty.stl" | awk '/^bounds/ {print $7}')
check "ROI export stays inside the box (z max $zmax <= -8)" "python3 -I -c 'import sys; sys.exit(0 if float(\"${zmax:-99}\") <= -8.0 else 1)'"
# reload: the edit layer is re-applied
$RUNS "$SYN" --dump-state "$D/sy_reload.json" > "$W/sy_reload.log" 2>&1
expect_rc "reload of the edited project" 0 $?
cat > "$W/sy2.chk" <<'EOS'
labels_edit re-applied on load	sy_reload	s['paint']['loaded_from_project'] and s['paint']['edited_voxels']==d['sy_saved']['paint']['edited_voxels'] and s['paint']['edited_voxels']>0
edited volumes restored after reload	sy_reload	T('marrow_fatty')['voxels']==d['sy_saved']['tissues'][6]['voxels'] and T('csf')['voxels']==d['sy_saved']['tissues'][1]['voxels']
EOS
out=$(python3 -I "$HERE/chk.py" "$D" "$W/sy2.chk"); echo "$out" | grep -v '^PASS'
TOTAL_PASS=$((TOTAL_PASS+$(echo "$out" | grep -c '^PASS'))); TOTAL_FAIL=$((TOTAL_FAIL+$(echo "$out" | grep -c '^FAIL')))
# viewer pick on the screen (isolate.seed_screen) + on the inset (isolate.seed_inset)
cat > "$W/sy3.txt" <<EOS
camera.view anterior
plane.base axial
ui.inset 1
wait frames 2
isolate.seed_screen 640 400
wait frames 3
wait jobs
state.dump $D/sy_screen.json
isolate.clear
isolate.seed_inset 0.5 0.5
wait jobs
state.dump $D/sy_inset.json
paint.clear
state.dump $D/sy_pclear.json
EOS
cat > "$W/sy3.chk" <<'EOS'
isolate.seed_screen picks a structure in 3D	sy_screen	s['isolate']['active'] and s['isolate']['voxels']>0
isolate.seed_inset picks a structure on the plane image	sy_inset	s['isolate']['active'] and s['isolate']['voxels']>0
paint.clear drops all edits	sy_pclear	s['paint']['edited_voxels']==0
EOS
run_group sy3 "$W/sy3.txt" "$W/sy3.chk" "$SYN"

# ---------------------------------------------------------------- 7c. CT: window presets, HU, volume rendering, exports
if [ "$HAVE_CT" = 1 ]; then
    $RUNS "$CTP" --dump-state "$D/ct0.json" > "$W/ct0.log" 2>&1
    C=$(python3 -I -c "import json,sys; s=json.load(open(sys.argv[1])); print(*s['project']['scene_center'])" "$D/ct0.json")
    cat > "$W/ct.txt" <<EOS
window.preset bone
state.dump $D/ct_bone.json
window.preset next
state.dump $D/ct_next.json
window.preset list
slice.wl 40 400
state.dump $D/ct_wl.json
window.preset brain
probe $C
state.dump $D/ct_probe.json
view.display volume
volume.mode intensity
volume.tf ct_bone
wait frames 2
screenshot $X/ct_vr_bone.png
state.dump $D/ct_vr.json
volume.tf window
volume.mode mip
wait frames 2
state.dump $D/ct_mip.json
view.display hybrid
volume.mode label
volume.cpu 1
wait frames 2
screenshot $X/ct_vr_cpu.png
state.dump $D/ct_cpu.json
volume.cpu 0
view.display mesh
export.max_tile 512
export.view $X/ct_big.png w=2600 h=700 legend=tr cube=1 title=CT
state.dump $D/ct_big.json
export.max_tile 0
export.view $X/ct_nolegend.png w=800 h=600
export.view $X/ct_legend.png w=800 h=600 legend=tr
camera.ortho 1
export.view $X/ct_ortho.png w=800 h=600 scalebar=1 orient=1 legend=bl transparent=1
state.dump $D/ct_ortho.json
camera.ortho 0
slice.mode gray
window.preset bone
export.view $X/ct_plane16.tiff view=plane w=512 h=512 bits=16
state.dump $D/ct_tiff.json
export.view $X/ct_plane.jpg view=plane w=512 h=512 legend=tr scalebar=1 orient=1
export.figure $X/ct_fig.png rows=1 cols=3 panels=3d,axial,coronal titles=3D,Axial,Coronal size=256x256 title=CT save_layout=$X/ct_layout.json
state.dump $D/ct_fig.json
figure.layout load $X/ct_layout.json
figure.preview
state.dump $D/ct_prev.json
export.model $X/ct_bone.stl tissues=cortical_bone units=mm frame=lps
wait jobs
state.dump $D/ct_end.json
EOS
    cat > "$W/ct.chk" <<'EOS'
window.preset bone	ct_bone	s['window']['preset']=='bone' and vnear(s['slice']['window'],[400,1800]) and s['window']['units']=='HU'
window preset list from the reference table	ct_bone	all(p in s['window']['presets'] for p in ['soft_tissue','lung','bone','brain','temporal_bone'])
window.preset next	ct_next	s['window']['preset']!='bone' and s['window']['preset'] in s['window']['presets']
slice.wl clears the preset	ct_wl	s['window']['preset']=='' and vnear(s['slice']['window'],[40,400])
probe reports HU	ct_probe	s['probe']['valid'] and s['probe']['units']=='HU' and 'HU' in s['probe']['text'] and s['window']['preset']=='brain'
CT volume rendering ct_bone	ct_vr	s['volume']['display']=='volume' and s['volume']['tf']=='ct_bone' and s['volume']['path']=='gpu' and s['volume']['renders']>0
MIP with the window TF	ct_mip	s['volume']['mode']=='mip' and s['volume']['tf']=='window'
CPU label hybrid	ct_cpu	s['volume']['path']=='cpu' and s['volume']['display']=='hybrid' and s['volume']['mode']=='label'
tiled high-res export	ct_big	s['export']['ok'] and s['export']['width']==2600 and s['export']['height']==700 and s['export']['tiles']>=6 and s['export']['legend_entries']>=2
ortho export with scale bar	ct_ortho	s['export']['ok'] and s['camera']['ortho']
16-bit TIFF of the gray plane	ct_tiff	s['export']['ok'] and s['export']['bits']==16
figure export	ct_fig	s['export']['kind']=='figure' and s['export']['panels']==3 and s['export']['ok'] and s['figure']['panels']==3
figure layout load + preview	ct_prev	s['figure']['panels']==3 and s['figure']['preview'][0]>0
STL export report (watertight analysis)	ct_end	s['export']['kind']=='model' and s['export']['ok'] and 'boundary' in s['export']['report'] and 'components' in s['export']['report'] and s['counters']['errors']==0
EOS
    run_group ct "$W/ct.txt" "$W/ct.chk" "$CTP"
    check "tiled export size 2600x700" "[ \"\$(img_wh $X/ct_big.png)\" = 2600x700 ]"
    check "16-bit gray TIFF" "[ \"\$(img_depth $X/ct_plane16.tiff)\" = 16 ]"
    check "transparent background has alpha" "[ \"\$(img_opaque $X/ct_ortho.png)\" = False ] || [ \"\$(img_opaque $X/ct_ortho.png)\" = false ]"
    check "JPEG plane export" "[ \"\$(img_wh $X/ct_plane.jpg)\" = 512x512 ]"
    expect_file "figure layout JSON saved" "$X/ct_layout.json"
    n=$(diff_count "$X/ct_legend.png" "$X/ct_nolegend.png" "320x240+480+0")
    check "legend drawn in the top-right corner ($n px differ)" "[ \"${n:-0}\" -gt 800 ]"
    n=$(diff_count "$X/ct_legend.png" "$X/ct_nolegend.png" "320x240+0+360")
    check "nothing drawn in the opposite corner ($n px differ)" "[ \"${n:-0}\" -lt 50 ]"
    rgb=$(tissue_rgb "$CTP" cortical_bone)
    n=$(color_count "$X/ct_legend.png" "320x240+480+0" $rgb)
    check "legend swatch has the cortical bone colour ($n px)" "[ \"${n:-0}\" -gt 30 ]"
    check "CT STL re-imports (cortical bone)" "[ \"\$(model_items $X/ct_bone_cortical_bone.stl)\" = 1 ]"
    for f in ct_vr_bone ct_vr_cpu; do expect_file "CT image $f" "$X/$f.png"; cp -f "$X/$f.png" "$OUT/" 2>/dev/null; done
    cp -f "$X/ct_fig.png" "$OUT/" 2>/dev/null
    $RUNS "$CTP" --cmd "camera.ortho 0" --cmd "export.view $X/bad.png scalebar=1" > "$W/ct_bad.log" 2>&1
    expect_rc "scale bar refused in perspective" 1 $?
    $RUNS "$CTP" --cmd "export.view $X/ct_first.png view=plane w=400 h=400" > "$W/ct_first.log" 2>&1
    expect_rc "plane export as the first command (before any frame)" 0 $?
    check "first-command plane export size" "[ \"\$(img_wh $X/ct_first.png)\" = 400x400 ]"
    $RUNS "$CTP" --cmd "window.preset nosuch" > "$W/ct_bad2.log" 2>&1
    expect_rc "unknown window preset refused" 1 $?
    $RUNS "$CTP" --cpu-volume --cmd "view.display volume" --cmd "wait frames 2" --dump-state "$D/ct_cpuflag.json" > "$W/ct_cpuflag.log" 2>&1
    expect_rc "--cpu-volume run" 0 $?
    $RUNS "$CTP" --glsl 150 --cmd "view.display hybrid" --cmd "wait frames 2" --dump-state "$D/ct_glsl150.json" > "$W/ct_glsl150.log" 2>&1
    expect_rc "--glsl 150 run" 0 $?
    cat > "$W/ct2.chk" <<'EOS'
--cpu-volume forces the CPU path	ct_cpuflag	s['volume']['path']=='cpu' and s['volume']['cpu_forced']
shaders compile as GLSL 150	ct_glsl150	s['render']['glsl'].startswith('#version 150') and s['volume']['path']=='gpu' and s['volume']['gpu_error']==''
EOS
    out=$(python3 -I "$HERE/chk.py" "$D" "$W/ct2.chk"); echo "$out" | grep -v '^PASS'
    TOTAL_PASS=$((TOTAL_PASS+$(echo "$out" | grep -c '^PASS'))); TOTAL_FAIL=$((TOTAL_FAIL+$(echo "$out" | grep -c '^FAIL')))
fi

# ---------------------------------------------------------------- 7d. dicomproc render / figure / isolate / export
P="$DICOMPROC"
SV=$(ls "$SYN"/norm_T2.nii.gz 2>/dev/null)
"$P" render --vol "$SV" --plane axial --at 0,0,-16 --labels "$SYN/labels.nii.gz" --config "$SYN/tissues.json" \
    --size 400x400 --legend --scalebar --orient --title Synthetic --out "$X/p_ax.png" > "$W/p1.log" 2>&1
expect_rc "render --legend --scalebar --orient --size" 0 $?
check "render --size honoured" "[ \"\$(img_wh $X/p_ax.png)\" = 400x400 ]"
rgb=$(tissue_rgb "$SYN" marrow_fatty)
n=$(color_count "$X/p_ax.png" "100%x100%+0+0" $rgb)
check "render legend swatch / overlay in the marrow colour ($n px)" "[ \"${n:-0}\" -gt 30 ]"
"$P" render --vol "$SV" --plane axial --at 0,0,-16 --out "$X/p_ax16.tiff" > "$W/p2.log" 2>&1
expect_rc "render to TIFF" 0 $?
check "render gray TIFF is 16-bit" "[ \"\$(img_depth $X/p_ax16.tiff)\" = 16 ]"
"$P" render --vol "$SV" --plane coronal --transparent --format png --fov 200x200 --out "$X/p_tr.png" > "$W/p3.log" 2>&1
expect_rc "render --transparent" 0 $?
check "render --transparent has alpha" "[ \"\$(img_opaque $X/p_tr.png)\" = False ] || [ \"\$(img_opaque $X/p_tr.png)\" = false ]"
"$P" render --vol "$SV" --labels "$SYN/labels.nii.gz" --config "$SYN/tissues.json" --volume --view left --size 320x240 \
    --legend --orient --out "$X/p_vol.jpg" > "$W/p4.log" 2>&1
expect_rc "render --volume (labels, JPEG)" 0 $?
check "render --volume size" "[ \"\$(img_wh $X/p_vol.jpg)\" = 320x240 ]"
"$P" render --list-window-presets > "$W/p5.log" 2>&1
check "render --list-window-presets" "grep -q '^bone ' $W/p5.log && grep -q '^lung ' $W/p5.log"
if [ "$HAVE_CT" = 1 ]; then
    "$P" render --vol "$CTP/norm_HU.nii.gz" --plane axial --window-preset lung --out "$X/p_lung.png" > "$W/p6.log" 2>&1
    expect_rc "render --window-preset lung" 0 $?
    "$P" render --vol "$CTP/norm_HU.nii.gz" --plane axial --window-preset bone --out "$X/p_bone.png" > "$W/p7.log" 2>&1
    n=$(diff_count "$X/p_lung.png" "$X/p_bone.png" "100%x100%+0+0")
    check "lung and bone windows differ ($n px)" "[ \"${n:-0}\" -gt 10000 ]"
    "$P" render --vol "$CTP/norm_HU.nii.gz" --volume --window-preset bone --scalebar --transparent --size 300x300 --out "$X/p_ctvol.png" > "$W/p8.log" 2>&1
    expect_rc "render --volume --window-preset (ct_bone TF)" 0 $?
    "$P" figure "$CTP" --layout "$X/ct_layout.json" --window-preset bone --out "$X/p_ctfig.png" > "$W/p9.log" 2>&1
    expect_rc "figure from the viewer-saved layout" 0 $?
    check "figure reports 3 panels" "grep -q '3 panel' $W/p9.log"
fi
"$P" render --vol "$SV" --plane axial --window-preset nosuch --out "$X/bad.png" > "$W/pbad.log" 2>&1
expect_rc "render: unknown window preset refused" 1 $?
"$P" figure "$SYN" --panels 3d,axial,coronal,sagittal --rows 2 --cols 2 --size 200x200 --title Synthetic --legend bottom \
    --save-layout "$X/syn_layout.json" --out "$X/p_fig.png" > "$W/p10.log" 2>&1
expect_rc "figure --panels" 0 $?
expect_file "figure sidecar" "$X/p_fig.png.json"
expect_file "figure --save-layout" "$X/syn_layout.json"
check "figure legend lists the 5 tissues + edits" "grep -q 'legend entries' $W/p10.log"
"$P" isolate "$SYN" --seed 0,-2,-16 --no-edits --out-labels "$X/iso_lab.nii.gz" --export "$X/iso_cli.glb" > "$W/p11.log" 2>&1
expect_rc "isolate --seed --out-labels --export" 0 $?
check "isolate: body voxel count" "grep -q 'isolated 8898 voxel' $W/p11.log"
check "isolate: GLB re-imports" "[ \"\$(model_items $X/iso_cli.glb)\" = 1 ]"
"$P" isolate "$SYN" --seed 0,-2,-16 --no-edits --fill-holes --classes marrow_fatty --out-labels "$X/iso_fill.nii.gz" > "$W/p12.log" 2>&1
check "isolate --fill-holes fills the cavity" "grep -q 'holes: 27 voxel' $W/p12.log"
"$P" isolate "$SYN" --seed -27,-27,25 --no-edits --out-labels "$X/iso_isl.nii.gz" > "$W/p13.log" 2>&1
check "isolate: the 27-voxel marrow island" "grep -q 'isolated 27 voxel' $W/p13.log"
"$P" isolate "$SYN" --seed -27,-27,25 --no-edits --islands 30 --out-labels "$X/iso_isl.nii.gz" > "$W/p13b.log" 2>&1
expect_rc "isolate --islands 30 removes the 27 mm3 seed component (refused)" 1 $?
check "isolate --islands: island cleanup reported" "grep -q 'island' $W/p13b.log"
"$P" isolate "$SYN" --seed 0,-2,-16 --no-edits --roi -20,-20,-40,20,20,-16 --out-labels "$X/iso_roi.nii.gz" > "$W/p14.log" 2>&1
check "isolate --roi restricts the component" "grep -q 'ROI:' $W/p14.log && ! grep -q 'isolated 8898 voxel' $W/p14.log"
"$P" isolate "$SYN" --seed 0,-2,-16 --split 3 --classes marrow_fatty,disc_annulus,disc_nucleus --no-edits --out-labels "$X/iso_sp.nii.gz" > "$W/p15.log" 2>&1
expect_rc "isolate --split" 0 $?
"$P" isolate "$SYN" --seed 500,0,0 --out-labels "$X/bad.nii.gz" > "$W/p16.log" 2>&1
expect_rc "isolate: seed outside refused" 1 $?
for fmt in glb gltf obj ply 3mf; do
    "$P" export "$SYN" --out "$X/m_all.$fmt" --tissues marrow_fatty,csf,posterior_elements > "$W/pe_$fmt.log" 2>&1
    expect_rc "export --out m_all.$fmt" 0 $?
    check "export $fmt re-imports with 3 items" "[ \"\$(model_items $X/m_all.$fmt)\" = 3 ]"
done
"$P" export "$SYN" --out "$X/m_all.stl" --tissues marrow_fatty,csf,posterior_elements > "$W/pe_stl.log" 2>&1
expect_rc "export --out m_all.stl" 0 $?
check "export stl: one file per tissue" "[ \"\$(model_items $X/m_all_marrow_fatty.stl)\" = 1 ] && [ \"\$(model_items $X/m_all_csf.stl)\" = 1 ] && [ \"\$(model_items $X/m_all_posterior_elements.stl)\" = 1 ]"
"$P" export "$SYN" --out "$X/m_merged.stl" --tissues marrow_fatty,csf,posterior_elements --merge > "$W/pe_stlm.log" 2>&1
check "export stl --merge: one file" "[ \"\$(model_items $X/m_merged.stl)\" = 1 ]"
check "export glb keeps tissue names" "model_has $X/m_all.glb marrow_fatty && model_has $X/m_all.glb csf"
"$P" export "$SYN" --out "$X/m_face.glb" --orient facing --tissues csf > "$W/pe_f.log" 2>&1
"$P" export "$SYN" --out "$X/m_scan.glb" --orient scanner --tissues csf > "$W/pe_s.log" 2>&1
b1=$(read_model "$X/m_face.glb" | awk '/^bounds/ {print $3}'); b2=$(read_model "$X/m_scan.glb" | awk '/^bounds/ {print $6}')
check "glTF facing +Z mirrors y (y0 facing $b1 = -y1 scanner $b2)" "python3 -I -c 'import sys; sys.exit(0 if abs(float(\"${b1:-0}\")+float(\"${b2:-1}\"))<0.05 else 1)'"
"$P" export "$SYN" --out "$X/m_m.obj" --units m --frame lps --tissues csf --full --smooth 5 --decimate 0.5 > "$W/pe_o.log" 2>&1
expect_rc "export --units m --frame lps --full --smooth --decimate" 0 $?
check "OBJ in metres, LPS frame (header)" "grep -q '^# units m frame LPS' $X/m_m.obj"
"$P" export "$SYN" --out "$X/m_roi.ply" --roi -20,-20,-40,20,20,-9 --tissues marrow_fatty > "$W/pe_r.log" 2>&1
zr=$(read_model "$X/m_roi.ply" | awk '/^bounds/ {print $7}')
check "export --roi crops (z max $zr)" "python3 -I -c 'import sys; sys.exit(0 if float(\"${zr:-99}\") <= -8.0 else 1)'"
"$P" export "$SYN" --out "$X/m_iso.3mf" --seed 0,-2,-16 > "$W/pe_i.log" 2>&1
check "export --seed (isolated only) re-imports" "[ \"\$(model_items $X/m_iso.3mf)\" = 1 ] && model_has $X/m_iso.3mf isolated"
"$P" export "$SYN" --format stl --out "$X/legacy_stl" > "$W/pe_l.log" 2>&1
check "legacy export --format stl (directory of STL files)" "ls $X/legacy_stl/*.stl >/dev/null 2>&1"
"$P" export "$SYN" --out "$X/lab.nii.gz" --format nii > "$W/pe_n.log" 2>&1
expect_rc "legacy export --format nii" 0 $?
"$P" export "$SYN" --out "$X/bad.xyz" > "$W/pe_bad.log" 2>&1
expect_rc "export: unknown extension refused" 2 $?
cp -f "$X/p_fig.png" "$X/p_ax.png" "$OUT/" 2>/dev/null
