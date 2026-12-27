# Screenshots

All images in this folder are produced by `tests/gui/make_manual_screenshots.sh`:

```
tests/gui/make_manual_screenshots.sh                 # every section
tests/gui/make_manual_screenshots.sh tissue mrbone   # some sections
```

How it works:

- The script starts its own Xvfb display (`:151`, or `SHOT_DISPLAY`) and kills it at the end.
- `dicomview` runs headless at 1600x1000 (the MR tissue panel at 1600x1340) with `--no-prefs`, so the
  images do not depend on the user's preferences.
- A `--script` file drives each view. The section and job names below are the script's.
- Projects are built in `out/manual/<alias>` from the local aliases (`local/data/<alias>`) and the
  public studies (`testdata/<alias>`). Studies are opened only through these alias paths.
- Montages are assembled with ImageMagick. The finished PNGs are stripped of metadata and reduced to
  256 colours; images with a transparent background are only stripped.
- `SHOT_RAW=1` keeps the full-colour images.
- The Blender image needs Blender (3.x, headless); without Blender that section is skipped.

No image shows patient identifiers. The HUD and dialogs show modality, preset, series descriptions,
alias paths and coordinates only.

Studies used: `mri_lumbar`, `ct_temporal_a`, `ct_iac_b` (local studies, shown without identifiers),
and the public studies `ct_chest_01`, `ct_abdpelvis_contrast_01`, `ct_hip_implant_01`, `ct_head_01`,
`mr_brain_01` and `mr_knee_01` (sources and licences in [testdata/MANIFEST.md](../../testdata/MANIFEST.md)).

| File | Caption | Section / job (study) |
|---|---|---|
| `regions_overview.png` | Six studies: CT skull base (volume, ct_bone), chest CT (lung and bone), abdominal CT (MIP), pelvic CT with metal implants, brain MRI and knee MRI (blend) | regions / reg_* (ct_head_01, ct_chest_01, ct_abdpelvis_contrast_01, ct_hip_implant_01, mr_brain_01, mr_knee_01), montage |
| `open_file_dialog.png` | Open dialog in a folder of studies | open (run in `/tmp/demo`, `ui.open 1`) |
| `open_series_picker_ct.png` | Series picker of a CT study with roles and channel columns | open / open_series_ct (ct_cspine_01, `--pick-series`) |
| `open_series_picker_mr.png` | Series picker of the lumbar MRI, preset from BodyPartExamined | open / open_series_mr (mri_lumbar, `--pick-series`) |
| `layout_main_window.png` | Main window: menu, HUD, legend, clipped meshes, plane image inset with probe, axes | layout (mri_lumbar) |
| `layout_hud_legend_closeup.png` | HUD and legend enlarged | layout (mri_lumbar), crop |
| `layout_help_overlay.png` | Help overlay with the key bindings | layout (mri_lumbar) |
| `layout_console.png` | Command console after a few commands | layout (mri_lumbar) |
| `camera_preset_views.png` | Preset views anterior, left, superior | camera / camera_* (ct_iac_b), montage |
| `camera_plane_only_mpr.png` | Meshes hidden: the tilted plane alone (MPR) | camera (mri_lumbar) |
| `plane_clip_above.png` | Clip mode above (seen from the right) | plane (mri_lumbar) |
| `plane_clip_below.png` | Clip mode below, cut capped with the cross-section | plane (mri_lumbar) |
| `plane_clip_slab.png` | Clip mode slab (24 mm) | plane (mri_lumbar) |
| `plane_clip_ghost.png` | Clip mode ghost | plane (mri_lumbar) |
| `plane_oblique.png` | Oblique plane through the lumbar spine | plane (mri_lumbar) |
| `slice_gray_label_blend.png` | Slice display modes gray, label, blend | slice (mri_lumbar), montage |
| `ct_window_presets.png` | Chest CT slice in four window presets | ct / ctwin_* (ct_chest_01), montage |
| `ct_window_brain_hu_probe.png` | Head CT in the brain window with the HU probe readout | ct / ct_probe (ct_head_01 standard kernel series, `--stack HU=1`) |
| `display_volume_label_mr.png` | Volume rendering, label mode | display / disp_mr (mri_lumbar) |
| `display_hybrid_mip_slab.png` | Hybrid mode: surfaces with a MIP slab | display / disp_mr (mri_lumbar) |
| `display_volume_cpu_fallback.png` | Label volume rendering with the CPU ray caster | display / disp_mr (mri_lumbar) |
| `display_settings_window.png` | Display settings window | display / disp_mr (mri_lumbar) |
| `display_volume_ct_bone.png` | Temporal bone CT, `ct_bone` transfer function | display / disp_ctbone (ct_temporal_a) |
| `display_volume_ct_soft_tissue.png` | Abdominal CT, `ct_soft_tissue` transfer function | display / disp_abd (ct_abdpelvis_contrast_01) |
| `tissue_panel_ct_range_editor.png` | Tissue panel and range editor (fat, HU) | tissue / tis_ct (ct_chest_01) |
| `tissue_panel_mr_range_editor.png` | Tissue panel and range editor (CSF, muscle ratios) | tissue / tis_mr (mri_lumbar, 1600x1340) |
| `tissue_range_before_apply.png` | Edited CSF range before Apply | tissue / tis_apply (mri_lumbar) |
| `tissue_range_after_apply.png` | After Apply | tissue / tis_apply (mri_lumbar) |
| `tissue_solo_metal_ct.png` | Solo on the metal class with cortical bone added | tissue / tis_solo (ct_hip_implant_01) |
| `mrbone_classes_label.png` | MRI bone classes in label display | mrbone (mri_lumbar) |
| `mrbone_outline.png` | Bone outline on the gray slice | mrbone (mri_lumbar) |
| `mrbone_edge_enhanced.png` | Gray slice without and with edge enhancement | mrbone (mri_lumbar), montage |
| `mrbone_field_surface.png` | Smoothed bone field surface | mrbone (mri_lumbar) |
| `mrbone_knee_field_outline.png` | Knee: bone field surface and outline | mrbone / mrbone_knee (mr_knee_01) |
| `ctbone_halfmax_surface_outline.png` | Half-maximum bone surface clipped by a plane, with outline | ctbone / ctbone_main (ct_temporal_a) |
| `ctbone_slice_blend_outline.png` | Blended slice with the bone outline | ctbone / ctbone_main (ct_temporal_a) |
| `ctbone_local_vs_global.png` | Bone outline on the same slice: local half-maximum field versus global 226 HU threshold | ctbone / ctbone_local, ctbone_global (ct_temporal_a built twice), montage |
| `isolate_vertebra_solo.png` | Vertebral body isolated with a 2 mm erosion split | isolate / iso_pick (mri_lumbar) |
| `isolate_window.png` | Isolate / edit labels window | isolate / iso_pick (mri_lumbar) |
| `isolate_roi_box.png` | ROI box | isolate / iso_roi (mri_lumbar) |
| `isolate_paint_inset.png` | Paint stroke on the plane image | isolate / iso_paint (mri_lumbar) |
| `export_model_dialog.png` | Export 3D model dialog | export / exp_model (ct_temporal_a) |
| `export_blender_glb_import.png` | Exported GLB imported and rendered in headless Blender (Workbench engine) | blender (`dicomproc export` of ct_temporal_a, `blender -b --python`) |
| `viewexport_dialog.png` | Export view dialog with the figure builder | viewexport / vexp (mri_lumbar) |
| `viewexport_figure_builder.png` | Figure builder with a 2 x 2 layout and preview | viewexport / vexp (mri_lumbar) |
| `viewexport_figure_output.png` | Exported multi-panel figure | viewexport / vexp (`export.figure`, mri_lumbar) |
| `viewexport_annotated_3d.png` | Annotated 3-D view export (legend, scale bar, cube, title) | viewexport / vexp (`export.view`, mri_lumbar) |
| `viewexport_plane_legend_transparent.png` | Plane image export with legend, scale bar, orientation, transparent background | viewexport / vexp_ct (`export.view view=plane`, ct_chest_01) |
| `prefs_colors_key_bindings.png` | Preferences: tissue colours and key bindings | prefs (mri_lumbar) |
| `prefs_settings.png` | Preferences: settings section | prefs (mri_lumbar) |
| `prefs_key_rebinding.png` | Interactive key rebinding | prefs (mri_lumbar) |
| `cli_render_plane.png` | `dicomproc render` plane with labels, legend, scale bar, orientation | cli (ct_chest_01) |
| `cli_render_volume.png` | `dicomproc render --volume --tf ct_bone` | cli (ct_temporal_a) |
| `cli_figure.png` | `dicomproc figure` of the chest CT (3-D panel and three planes) | cli (ct_chest_01) |
| `cli_qc_midsagittal.png` | `dicomproc qc` mid-sagittal panel | cli (mri_lumbar) |
