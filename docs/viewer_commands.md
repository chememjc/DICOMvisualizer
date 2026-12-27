# dicomview command reference

Every user action of `dicomview` is a named command in one registry (`command_table()` in
`src/viewer/cmds.cpp`, extended by `volren.cpp`, `tools.cpp` and `export.cpp`). Keys, mouse actions, menus,
dialogs, the console (backquote), `--cmd`, `--script`, `--repl` and the stdin REPL all dispatch through it, so
everything shown here can be scripted:

```
dicomview --headless --size 1280x800 PROJECT --cmd "view.display hybrid" --cmd "export.view out.png w=4000 h=2500"
dicomview --headless PROJECT --script steps.txt --dump-state state.json
```

`dicomview --list-commands` prints the same table. A command that fails increments `counters.errors` in the
state JSON and makes the process exit non-zero. Default keys are rebindable (Preferences, `prefs.bind`,
`prefs.rebind`) and stored in `prefs.json` (`key.ACTION`). The column "Default key" lists the bindings of
`key_actions()` in `src/viewer/prefs.cpp`; actions with `@rot` / `@trans` tokens honour Shift (fine, x0.2)
and Ctrl (coarse, x5).

Coordinates are DICOM patient coordinates (LPS, millimetres) unless stated otherwise. Plane-image
coordinates (`NX NY`) are 0..1 across the inset / exported plane image (x to the right, y down). Screen
coordinates (`PX PY`) are pixels of the 3D view, origin top-left.

The parity matrix (`docs/parity_matrix.md`) maps every feature to its GUI access, its command, the CLI
(`dicomproc`) equivalent and the automated tests.

## Plane

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `plane.rotate` | `u\|v\|n DEG` | rotate the slicing plane about its in-plane U or V axis or its normal | KP_8, KP_2, KP_4, KP_6, KP_7, KP_9 |
| `plane.translate` | `u\|v\|n MM` | translate the plane along U, V (in-plane) or the normal | KP_Add, KP_Subtract, Up, Down, Right, Left |
| `plane.base` | `axial\|coronal\|sagittal\|next` | set/cycle the base orientation and reset the plane orientation (keeps center) | KP_0 |
| `plane.reset` |  | reset plane to the base orientation, centered in the volume | KP_5 |
| `plane.set` | `CX CY CZ NX NY NZ` | set plane center (LPS mm) and normal |  |
| `plane.center` | `X Y Z` | set plane center (LPS mm) |  |
| `plane.step` | `rot\|trans VALUE` | set rotation (deg) or translation (mm) step |  |
| `plane.stepscale` | `FACTOR` | multiply both step sizes (Num/ and Num*) | KP_Divide, KP_Multiply |
| `plane.cap` | `auto\|on\|off` | capping cross-section display (auto = when clipping or meshes hidden) |  |
| `plane.arcball` | `X0 Y0 X1 Y1` | trackball-rotate the plane (normalized view coords) |  |

## Clipping

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `clip.mode` | `off\|above\|below\|slab\|ghost\|next` | plane clip mode | KP_Enter |
| `clip.flip` |  | flip the kept side (above <-> below; ghost: which side is ghosted) | KP_Decimal |
| `clip.slab` | `MM` | slab thickness for SLAB mode |  |
| `clip.ghost` | `ALPHA` | opacity of the removed side in GHOST mode |  |

## Slice display

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `slice.mode` | `gray\|label\|blend\|next` | cross-section display mode | G |
| `slice.channel` | `NAME` | gray source: a channel name (raw, e.g. T2 or HU), n<NAME> (normalized, e.g. nT2), or volume |  |
| `slice.wl` | `CENTER WIDTH \| auto` | window/level of the current gray source |  |
| `slice.blend` | `ALPHA` | label overlay alpha in blend mode |  |
| `slice.maskbody` | `[0\|1]` | restrict the gray/blend cap to the body mask (any tissue label != 0) |  |
| `slice.hidden` | `dark\|transparent` | how hidden tissues appear in label slices |  |
| `probe` | `X Y Z` | readout at a world point |  |
| `probe.inset` | `NX NY` | readout at a point of the 2D inset (0..1) |  |

## Camera

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `camera.view` | `anterior\|posterior\|left\|right\|superior\|inferior` | preset view | 1, 2, 3, 4, 5, 6 |
| `camera.rotate` | `yaw\|pitch\|roll DEG` | rotate the camera about its view axes |  |
| `camera.zoom` | `FACTOR` | dolly (>1 zooms in) |  |
| `camera.reset` |  | reset camera | R |
| `camera.ortho` | `[0\|1]` | orthographic/perspective | O |
| `camera.pan` | `DX DY` | pan by pixels |  |
| `camera.arcball` | `X0 Y0 X1 Y1` | trackball rotation (normalized coords) |  |
| `camera.center` | `X Y Z` | orbit center (LPS mm) |  |
| `camera.pick` | `PX PY` | recenter on the surface under a pixel |  |

## Display modes and volume rendering

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `view.display` | `mesh\|volume\|hybrid\|next` | display mode: surface meshes, volume rendering, or both (depth-correct) | V |
| `volume.mode` | `label\|intensity\|mip` | volume rendering mode: tissue colours, 1-D intensity TF, or maximum intensity projection |  |
| `volume.tf` | `window\|NAME\|FILE.json` | intensity transfer function: ramp over the current window, a preset (ct_bone, ...) or a TF JSON file |  |
| `volume.quality` | `low\|medium\|high\|ultra\|Q [RES]` | ray step 0.5/Q voxels and resolution scale RES (0.1..1) |  |
| `volume.opacity` | `SCALE` | global opacity factor of the volume rendering (0..4) |  |
| `volume.cpu` | `[0\|1]` | force the CPU ray caster (also --cpu-volume; automatic when the GL path is unavailable) |  |
| `volume.jitter` | `[0\|1]` | per-pixel ray start jitter (removes wood-grain artefacts) |  |
| `volume.shading` | `[0\|1]` | gradient (Blinn-Phong head light) shading |  |
| `volume.maskhidden` | `[0\|1]` | hide samples of hidden tissues in intensity / MIP rendering |  |

## CT window presets

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `window.preset` | `NAME\|next\|prev\|auto\|list` | CT window preset (soft_tissue, lung, bone, brain, ...; HU); list prints centers/widths and references | W |

## MRI bone display

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `bone.outline` | `[0\|1]` | outline of the bone classes on slices and caps | Shift+B |
| `bone.outline_color` | `R G B` | bone outline colour (0-255 or 0-1) |  |
| `bone.outline_width` | `PX` | bone outline width in screen pixels |  |
| `bone.outline_classes` | `PATTERNS\|default` | bone class name patterns (comma list, substrings) |  |
| `bone.edge` | `[0\|1]` | edge-enhanced gray display (unsharp mask) | Shift+E |
| `bone.edge_strength` | `S` | edge enhancement strength 0..2 |  |
| `bone.classes` | `[0\|1]` | enable / disable the bone classes (marrow, cortex, ...) in the classification |  |
| `bone.field` | `[0\|1]` | smooth bone field surface (field_<name>.nii.gz in the project, else from the bone classes) |  |

## Region of interest

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `roi.set` | `X0 Y0 Z0 X1 Y1 Z1` | ROI box (LPS mm) applied to display, volume rendering, classification and export |  |
| `roi.axis` | `x\|y\|z MIN MAX` | set one axis of the ROI box (LPS mm) |  |
| `roi.from_clip` |  | ROI = bounding box of the region kept by the current clip / slab |  |
| `roi.clear` |  | remove the ROI box |  |

## Isolation

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `isolate.mode` | `[0\|1]` | pick mode: a click in 3D or on the plane image isolates the structure under it | Shift+I |
| `isolate.pick` | `X Y Z` | isolate the connected structure at an LPS point (temporary class 'isolated') |  |
| `isolate.seed_screen` | `PX PY` | isolate the structure under a pixel of the 3D view |  |
| `isolate.seed_inset` | `NX NY` | isolate the structure at a point of the plane image (0..1) |  |
| `isolate.classes` | `auto\|all\|selected\|NAMES` | classes the component may grow through (auto = class at the seed) |  |
| `isolate.split` | `MM` | erosion split radius that cuts thin bridges (0 = off); re-isolates |  |
| `isolate.connectivity` | `6\|18\|26` | voxel connectivity of the component |  |
| `isolate.solo` |  | show only the isolated structure |  |
| `isolate.clear` |  | remove the isolated structure |  |

## Label editing (paint / erase) and cleanup

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `paint.mode` | `off\|paint\|erase\|restore` | label brush on the plane image (erase = background, restore = undo edits locally) |  |
| `paint.radius` | `MM` | brush radius |  |
| `paint.shape` | `disc\|sphere` | brush shape (disc = in the current plane) |  |
| `paint.class` | `NAME` | tissue painted by the brush |  |
| `paint.stroke` | `NX NY [NX NY ...] \| world X Y Z ...` | one brush stroke (one undo step) through plane-image or LPS points |  |
| `paint.undo` |  | undo the last label edit (stroke, island removal, hole fill) | Ctrl+Z |
| `paint.redo` |  | redo a label edit | Ctrl+Y |
| `paint.clear` |  | remove all label edits |  |
| `islands.remove` | `MM3 [all\|selected\|NAMES]` | remove components smaller than MM3 (reassigned to the neighbours); undoable |  |
| `holes.fill` | `[all\|selected\|NAMES]` | fill enclosed cavities of the classes; undoable |  |

## Tissues

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `tissue.show` | `NAME\|all\|none [0\|1]` | show/hide a tissue (toggle without value) |  |
| `tissue.solo` | `NAME` | show only this tissue |  |
| `tissue.color` | `NAME R G B` | set tissue color (0-255) |  |
| `tissue.opacity` | `NAME\|all ALPHA` | set tissue opacity 0..1 |  |
| `tissue.range` | `NAME CH LO HI` | set the signed range of channel CH (a configured channel, e.g. T2 or HU; -inf/inf = open) and enable it |  |
| `tissue.enable_range` | `NAME CH 0\|1` | enable/disable a channel range |  |
| `tissue.priority` | `NAME N` | set tissue priority |  |
| `tissue.apply` | `[force]` | re-run classification and re-mesh affected tissues (background job) |  |
| `tissue.auto` | `[0\|1]` | auto-apply range edits after a debounce |  |
| `tissue.reset` | `[NAME]` | reset the tissue config (or one class: ranges, priority, enabled; colour, opacity and visibility are kept) to the defaults of the current preset |  |
| `tissue.select` | `NAME` | select tissue in the editor |  |
| `tissue.stats` |  | print voxel counts and volumes |  |
| `config.load` | `FILE` | load tissue config JSON |  |
| `config.preset` | `NAME\|PATH` | load a tissue preset (same modality as the project) |  |
| `config.save` | `FILE` | save tissue config JSON |  |

## Exports and figures

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `export.mesh` | `FILE [TISSUE...] [full=1]` | export meshes (.glb .ply .obj .stl); full=1 re-extracts full-resolution meshes (slow, large) |  |
| `export.slice` | `FILE.png` | export the 2D plane image |  |
| `screenshot` | `[FILE [W H]]` | save a PNG of the view (W H honoured in headless mode) | F12, S |
| `window.size` | `W H` | resize the window (screen coordinates; HiDPI framebuffer = W H x scale) or the headless target |  |
| `export.model` | `FILE [format=..] [tissues=a,b] [units=mm\|m] [frame=ras\|lps] [orient=scanner\|facing] [full=1] [smooth=N] [decimate=F] [roi=1] [isolated=1] [visible=0\|1] [merge=1]` | export 3D models (GLB, glTF, OBJ+MTL, STL, PLY, 3MF) with a mesh analysis report |  |
| `export.view` | `FILE [w=W h=H] [view=3d\|plane] [legend=CORNER] [scalebar=1] [orient=1] [cube=1] [transparent=1] [title=T] [volumes=1] [font=S] [format=png\|jpg\|tiff] [bits=16]` | export the 3D view or the plane image (offscreen, tiled above the GPU limits) with annotations |  |
| `export.figure` | `FILE layout=JSON \| rows=R cols=C panels=P,.. [titles=..] [size=WxH] [legend=..] [title=..] [save_layout=FILE]` | multi-panel figure (3d, axial, coronal, sagittal, oblique panels) with a shared legend |  |
| `export.max_tile` | `PX` | tile size limit of tiled exports (0 = GPU limit; small values test the tiling) |  |
| `figure.layout` | `key=value ... \| load FILE \| save FILE` | edit / load / save the figure builder layout |  |
| `figure.preview` |  | render a thumbnail of the figure layout (shown in the Export view dialog) |  |

## Files, project, series

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `file.open` | `PATH` | open DICOM dir, project dir, volume or mesh |  |
| `series.pick` | `CH ID` | choose stack id for channel CH (e.g. T2, STIR, HU; -1 = auto) before project.build |  |
| `project.build` |  | build a project from the scanned DICOM study |  |
| `project.save` |  | save labels/config/meshes into the project dir | Ctrl+S |

## User interface

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `ui.legend` | `[0\|1]` | tissue legend | L |
| `ui.inset` | `[0\|1]` | 2D plane inset | I |
| `ui.bbox` | `[0\|1]` | bounding box | B |
| `ui.help` | `[0\|1]` | help overlay | H, F1 |
| `ui.hud` | `[0\|1]` | plane HUD |  |
| `ui.axes` | `[0\|1]` | orientation axes widget |  |
| `ui.meshes` | `[0\|1]` | show meshes (off = plane alone / pure MPR) | M |
| `ui.tissues` | `[0\|1]` | tissue panel | T |
| `ui.prefs` | `[0\|1]` | preferences dialog | P |
| `ui.prefs_settings` | `[0\|1]` | keep the Settings section of the preferences dialog expanded |  |
| `ui.console` | `[0\|1]` | command console | GRAVE |
| `ui.open` | `[0\|1]` | open-file dialog | Ctrl+O |
| `ui.close` |  | close dialogs | Escape |
| `ui.export_model` | `[0\|1]` | File > Export 3D model dialog | Ctrl+E |
| `ui.export_view` | `[0\|1]` | File > Export view dialog | Ctrl+Shift+E |
| `ui.isolate` | `[0\|1]` | Tools > Isolate window (pick, ROI, paint, cleanup) |  |
| `ui.display` | `[0\|1]` | View > Display settings window (volume rendering, bone display) |  |

## Preferences

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `prefs.set` | `KEY VALUE...` | set a preference (see prefs.json keys; key.ACTION for bindings) |  |
| `prefs.get` | `KEY` | print a preference |  |
| `prefs.save` | `[FILE]` | save preferences |  |
| `prefs.load` | `[FILE]` | load preferences |  |
| `prefs.defaults` |  | reset preferences to defaults |  |
| `prefs.palette` |  | assign maximally distinct colors to tissues |  |
| `prefs.bind` | `ACTION KEYSPEC` | rebind a key action |  |
| `prefs.rebind` | `ACTION` | start interactive rebinding: the next key press becomes the binding |  |

## Scripting

| Command | Arguments | Description | Default key |
|---|---|---|---|
| `state.dump` | `[FILE]` | write full state JSON (default $DICOMVIEW_STATE_FILE) | Ctrl+Shift+D |
| `wait` | `frames N \| jobs` | pause script execution |  |
| `echo` | `TEXT...` | print text |  |
| `help` | `[COMMAND]` | list commands |  |
| `quit` |  | exit | Ctrl+Q |


## State JSON sections of the newer features

`state.dump FILE` (and Ctrl+Shift+D) writes the whole viewer state. Sections added with the display modes and
tools (all values are plain numbers / strings / booleans):

| Section | Fields |
|---|---|
| `volume` | `display` (mesh / volume / hybrid), `mode` (label / intensity / mip), `tf`, `tf_error`, `quality`, `step_voxels`, `res_scale`, `opacity`, `jitter`, `shading`, `mask_hidden`, `cpu_forced`, `gpu_available`, `gpu_error`, `visible`, `path` (gpu / cpu), `renders`, `cpu_last_ms`, `cpu_size`, `tf_range` |
| `window` | `preset` ("" after a manual `slice.wl`), `units` (HU for CT), `center`, `width`, `presets` (names offered for the modality) |
| `bone` | `outline`, `outline_color` (0..1), `outline_width` (px), `outline_patterns`, `bone_classes` (names), `edge`, `edge_strength`, `classes_enabled`, `field`, `field_active`, `field_source` (`file:NAME` or `labels`), `field_triangles`, `field_file` |
| `roi` | `active`, `min`, `max` (LPS mm) |
| `isolate` | `pick_mode`, `active`, `class_id`, `name`, `classes`, `class_ids`, `connectivity`, `split_mm`, `voxels`, `volume_mm3`, `split_applied`, `seed`, `triangles` |
| `paint` | `mode`, `radius_mm`, `shape`, `class`, `edited_voxels`, `undo_depth`, `redo_depth`, `strokes`, `file` (labels_edit path), `loaded_from_project`, `last_cleanup`, `remesh_pending` |
| `export` | `kind` (model / view / figure), `path`, `ok`, `files`, `width`, `height`, `tiles`, `bits`, `panels`, `legend_entries`, `report` (mesh analysis), `items`, `max_tile` |
| `figure` | `layout` (layout JSON), `panels`, `preview` (thumbnail size) |
| `dialogs` | `export_model`, `export_view`, `isolate`, `display` |
| `render` | adds `glsl` (shader header in use), `max_renderbuffer`, `window_size` (screen coordinates), `framebuffer_scale` (2 on Retina displays; `size` is in framebuffer pixels) and `font_density` (ImGui font atlas density, follows the scale) |
| `tissues[]` | `voxels` / `volume_mm3` follow label edits, cleanup and isolation; `refs` (reference keys of the class, resolved in `docs/references.md`), `support` (support label per channel, JSON text), `is_default` (ranges, priority and enabled equal the preset defaults) |
| `project` | `cache_dir` (project cache of a DICOM study: `<parent>/dicomview_cache/<study name>` unless `--cache`) |
| `ui`, `counters` | `ui.open_path` (folder shown by the Open dialog; the working directory as typed, symlinks not resolved), `ui.console_history` (commands entered in the console), `ui.console_input` (text being typed), `counters.frames` (frames rendered); the GUI tests synchronise on these |

## Preferences of the newer features

| Key | Meaning |
|---|---|
| `bone.outline`, `bone.outline_color`, `bone.outline_width`, `bone.outline_classes` | MRI bone outline overlay on the slice (classes = comma separated name patterns; empty = marrow, cortex, cortical, cancellous, bone, posterior_elements) |
| `bone.edge`, `bone.edge_strength` | edge-enhanced gray display (unsharp mask, strength 0..2) |
| `bone.classes` | bone classes enabled in the classification (the `enabled` flag of the tissue config; re-apply to take effect) |
| `bone.field` | smooth bone surface from `field_<name>.nii.gz` in the project (else from the bone classes) |
| `volume.quality`, `volume.opacity` | ray step (0.5 / Q voxels) and opacity scale of the volume rendering |

## Files written by the tools

- `labels_edit.nii.gz` + `labels_edit.nii.gz.json` in the project directory (`project.save`): the paint /
  erase / cleanup edit layer (uint16, value = label + 1 for edited voxels). It is applied on top of
  `labels.nii.gz` whenever the project is opened (viewer and `dicomproc export / isolate / figure`) and is
  removed when no edits are left. The classifier output `labels.nii.gz` itself is never overwritten by edits.
- Model exports write `<base>.provenance.json` next to the model (no patient data); see `docs/export_formats.md`.
- Figure layouts (`figure.layout save`, `export.figure ... save_layout=`) are the JSON format described in
  `src/core/figure.h`; `dicomproc figure --layout` reads the same files.

## dicomproc equivalents

| Viewer | dicomproc |
|---|---|
| `export.model FILE ...` | `dicomproc export PRJ --out FILE [--format] [--units] [--frame] [--orient] [--tissues] [--visible] [--full] [--smooth] [--decimate] [--roi] [--merge] [--seed ...]` |
| `isolate.*`, `roi.*`, `islands.remove`, `holes.fill` | `dicomproc isolate PRJ --seed X,Y,Z [--classes] [--split] [--connectivity] [--roi] [--islands MM3] [--fill-holes] --out-labels FILE \| --export FILE` |
| `export.view` (plane / 3D) | `dicomproc render ... [--volume] [--window-preset] [--legend] [--scalebar] [--orient] [--size] [--format] [--transparent] [--title]` |
| `export.figure`, `figure.layout save` | `dicomproc figure PRJ --layout LAYOUT.json --out FILE` |
| `window.preset list` | `dicomproc render --list-window-presets` |
