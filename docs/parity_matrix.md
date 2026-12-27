# dicomview parity matrix (GUI access vs. command vs. test status)

Every user action is a named command in one registry (`src/viewer/cmds.cpp`, extended by `volren.cpp`,
`tools.cpp` and `export.cpp`). Keys, mouse actions, menus, dialogs, the console (backquote), `--cmd`,
`--script`, `--repl` and the stdin REPL all dispatch through it. `dicomview --list-commands` prints the
table; `docs/viewer_commands.md` is the complete reference. Key bindings are data (`key_actions()` in
`src/viewer/prefs.cpp`), rebindable and saved in `~/.config/dicomview/prefs.json`.

The matrix started from the feature list of the original lumbar MRI viewer and was extended with the display
modes, CT window presets, MRI bone display, isolation / label editing and export tools. The user manual
([manual.md](manual.md)) describes each feature with screenshots.

Test status columns: **CLI** = `tests/gui/run_cli_tests.sh` (headless `dicomview` with state JSON assertions
plus the `dicomproc` checks of `tests/gui/cli_tools_tests.inc`; MR study, CT study and a synthetic project),
**GUI** = `tests/gui/run_gui_tests.sh` (real window on Xvfb driven by xdotool, state dumped with
Ctrl+Shift+D). "yes" = asserted by that script; "shot" = screenshot produced; "-" = not covered by that
script. Both run from ctest as `viewer_cli_gui` (`tests/gui/run_all.sh`, private Xvfb display :97).

Test counts at last run (Linux, Xvfb with llvmpipe for both suites): CLI suite 293/293 checks, GUI suite
112/112 checks (run under a host load average of about 10 to 20); unit tests `vcore_*` 9/9
(`tests/test_viewer_core.cpp`). The GUI suite waits on rendered frames (`counters.frames`), console
history and state conditions rather than fixed delays, so it also passes when software rendering drops
to one or two frames per second.

| Feature | GUI access | CLI command | CLI | GUI |
|---|---|---|---|---|
| Rotate plane about U | Num8 / Num2 (+/-) | `plane.rotate u DEG` | yes | yes |
| Rotate plane about V | Num4 / Num6 (+/-) | `plane.rotate v DEG` | yes | yes |
| Roll plane about normal | Num7 / Num9 (+/-) | `plane.rotate n DEG` | yes | yes |
| Translate along normal | Num+ / Num-, Ctrl+wheel | `plane.translate n MM` | yes | yes |
| Translate in plane | Arrow keys (Up/Down = V, Left/Right = U) | `plane.translate u|v MM` | yes | yes |
| Reset plane orientation, centered | Num5, Plane menu | `plane.reset` | yes | yes |
| Cycle base orientation | Num0, Plane > Base orientation | `plane.base axial|coronal|sagittal|next` | yes | yes |
| Explicit plane | - | `plane.set cx cy cz nx ny nz`, `plane.center x y z` | yes | - |
| Step sizes (Num/ Num*) | Num/ , Num* | `plane.step`, `plane.stepscale` | yes | yes |
| Fine / coarse modifiers | Shift = x0.2, Ctrl = x5 (prefs) | `@rot` / `@trans` tokens in bound commands | - | yes |
| Plane trackball | Ctrl+left-drag | `plane.arcball x0 y0 x1 y1` | yes | yes |
| Clip mode cycle | NumEnter, Plane > Clip mode | `clip.mode off|above|below|slab|ghost|next` | yes | yes |
| Flip kept side | Num. | `clip.flip` | yes | yes |
| Slab thickness | Plane menu slider | `clip.slab MM` | yes | - |
| Ghost opacity | Preferences | `clip.ghost A`, `prefs.set clip.ghost_alpha` | yes | - |
| Capping on/off | automatic with clipping or meshes hidden | `plane.cap auto|on|off` | yes | shot |
| Slice display mode | G, Plane > Slice display | `slice.mode gray|label|blend|next` | yes | yes |
| Gray source channel | Plane > Gray source | `slice.channel T2|T1|STIR|nT2|nT1|nSTIR|volume` | yes | - |
| Window / level | Plane > Auto window | `slice.wl C W` / `slice.wl auto` | yes | - |
| Label overlay / hidden tissues | Preferences | `slice.blend A`, `slice.hidden dark|transparent` | yes | - |
| 2D inset with readout | I, View menu, hover | `ui.inset`, `probe x y z`, `probe.inset nx ny` | yes | yes |
| Plane alone (pure MPR) | M | `ui.meshes 0` | yes | shot |
| Camera presets | keys 1-6, View > Preset view | `camera.view NAME` | yes | yes |
| Reset camera | R | `camera.reset` | yes | yes |
| Orthographic | O | `camera.ortho [0|1]` | yes | yes |
| Trackball rotation | left-drag | `camera.arcball x0 y0 x1 y1`, `camera.rotate yaw|pitch|roll DEG` | yes | yes |
| Pan | right-drag / middle-drag | `camera.pan DX DY` | yes | yes |
| Zoom | wheel | `camera.zoom F` | yes | yes |
| Recenter on picked point | double-click | `camera.pick PX PY`, `camera.center x y z` | yes | yes |
| Legend / bbox / HUD / axes | L, B, View menu | `ui.legend`, `ui.bbox`, `ui.hud`, `ui.axes` | yes | yes (L, B) |
| Help overlay | H or F1 | `ui.help` | yes | yes |
| Tissue panel | T, Tissues menu | `ui.tissues` | yes | yes |
| Preferences dialog | P, Tools menu | `ui.prefs` | yes | yes |
| Console | backquote, Tools menu | `ui.console`, `help [CMD]` | yes | yes |
| Open dialog (file browser; starts in the working directory as typed, symlinks unresolved) | Ctrl+O, File > Open | `ui.open`, `file.open PATH` (`ui.open_path` in the state) | yes | yes |
| Tissue show/hide/solo | panel checkboxes / solo | `tissue.show NAME|all|none [0|1]`, `tissue.solo NAME` | yes | - |
| Tissue color / opacity | panel swatch / slider, Preferences | `tissue.color NAME R G B`, `tissue.opacity NAME A` | yes | - |
| Range editor, priority | panel (histograms) | `tissue.range NAME CH LO HI`, `tissue.enable_range`, `tissue.priority` | yes | - |
| Apply / auto-apply | Apply button, Auto-apply checkbox | `tissue.apply [force]`, `tissue.auto [0|1]`, `wait jobs` | yes | - |
| Tissue config load/save/reset | Tissues menu, panel Reset button | `config.load F`, `config.save F`, `tissue.reset` | yes | - |
| Per-class reset to the preset default (ranges, priority, enabled; keeps colour / opacity / visibility) | range editor "Reset to default" | `tissue.reset NAME` | yes | - |
| Per-class defaults, support labels, notes and references in the range editor | range editor | `state.dump` (`tissues[].refs`, `support`, `is_default`) | yes | shot |
| Preset switcher (same modality) | tissue panel "preset" combo | `config.preset NAME\|PATH` | yes | shot |
| Preferences | Preferences dialog | `prefs.set K V`, `prefs.get`, `prefs.save`, `prefs.load`, `prefs.defaults` | yes | - |
| Contrasting palette | Preferences button | `prefs.palette` | yes | - |
| Key rebinding | click a binding in Preferences | `prefs.bind ACTION KEYS`, `prefs.rebind ACTION` | yes | yes |
| Save project | Ctrl+S, File menu | `project.save` | yes | yes (refusal path) |
| Export meshes | File > Export mesh | `export.mesh FILE [tissues]` | yes | - |
| Export slice image | File > Export slice | `export.slice FILE.png` | yes | - |
| Screenshot | F12 or S, File menu | `screenshot [FILE [W H]]` | yes | yes |
| State dump | Ctrl+Shift+D | `state.dump [FILE]` | yes | yes |
| Series picker / DICOM build | open a DICOM dir | `series.pick CH ID`, `project.build`, `--stack NAME=ID` (`--t2/--t1/--stir`), `--cache`, `--rebuild` | yes (auto) | - |
| Project cache per study (`<parent>/dicomview_cache/<study name>`; a cache of another study is rebuilt) | open a DICOM dir | `--cache DIR`, `project.cache_dir` in the state | yes | - |
| Single stack as volume | - | `--stack ID` | yes | - |
| Quit | Ctrl+Q, File menu | `quit` | yes | yes |
| Script / REPL | - | `--script`, `--repl`, `--cmd` | yes | - |
| Body-mask restriction of the gray/blend cap | Preferences (`slice.maskbody`) | `slice.maskbody [0|1]` | yes | - |
| Full-resolution mesh export | Preferences (`export.full_resolution`) | `export.mesh FILE [tissues] full=1` | yes | - |
| Per-tissue triangle cap for build/re-mesh/save | Preferences (`mesh.max_triangles`) | `prefs.set mesh.max_triangles N` | yes (cap asserted) | - |
| Interactive key rebinding | click a binding in Preferences | `prefs.rebind ACTION` | - | yes |
| Preferences Settings section expanded (documentation) | - | `ui.prefs_settings [0|1]` | shot | - |
| Default visibility / default view / default plane | on open | `camera.reset`, `plane.base`, `tissue.show` | yes | yes |
| GPU selection (PRIME offload) | automatic on Linux with NVIDIA | `--igpu`, `DICOMVIEW_NO_PRIME=1`, `tools/dicomview-nvidia.sh` | manual (-v) | - |
| Stop at the series picker | open a DICOM dir | `--pick-series` | shot | shot |
| **Display modes and volume rendering** | | | | |
| Display mode mesh / volume / hybrid | V, View > Display, Display settings window | `view.display mesh\|volume\|hybrid\|next` | yes | yes |
| Volume rendering mode label / intensity / MIP | View > Display, Display settings | `volume.mode label\|intensity\|mip` | yes | - |
| Transfer function presets / window ramp / JSON TF | View > Display > Transfer function | `volume.tf window\|ct_bone\|ct_soft_tissue\|ct_skin\|ct_mip\|mr_generic\|mr_mip\|FILE.json` | yes | - |
| Quality (step, resolution), opacity, jitter, shading | Display settings | `volume.quality low\|medium\|high\|ultra\|Q [RES]`, `volume.opacity`, `volume.jitter`, `volume.shading` | yes | - |
| Hidden tissues masked in the volume | Display settings | `volume.maskhidden [0\|1]` | yes | - |
| Clip modes / ROI respected by the ray marcher, depth-correct hybrid | Plane > Clip mode, ROI | `clip.mode`, `roi.set` + `view.display hybrid` | yes (shot) | shot |
| CPU fallback (progressive) | View > Display > CPU ray caster | `volume.cpu [0\|1]`, `--cpu-volume` | yes | - |
| GLSL 150 shaders | automatic on macOS | `--glsl 150` | yes | - |
| **CT window presets** | | | | |
| Window preset (reference table, HU) | W, View > Window preset (references in the tooltip) | `window.preset NAME\|next\|prev\|auto\|list` | yes | yes |
| Manual window / level clears the preset | Plane > Auto window/level | `slice.wl C W` | yes | - |
| HU in the probe / HUD, preset badge | HUD, inset readout | `probe X Y Z`, `probe.inset NX NY` | yes | yes |
| Window presets in the CLI | - | `dicomproc render --window-preset NAME`, `--list-window-presets` | yes | - |
| **MRI bone display** | | | | |
| Bone outline overlay (classes, colour, width) | Shift+B, View > Bone display, Display settings | `bone.outline`, `bone.outline_color R G B`, `bone.outline_width PX`, `bone.outline_classes P` | yes (pixels) | yes |
| Edge-enhanced gray (strength 0..2) | Shift+E, View > Bone display | `bone.edge`, `bone.edge_strength S` | yes (pixels) | yes |
| Bone classes on/off (classification) | View > Bone display | `bone.classes [0\|1]` | yes | - |
| Bone field surface (field_<name>.nii.gz, else from labels) | View > Bone display > Bone field surface | `bone.field [0\|1]` | yes (file + labels) | yes |
| Bone display saved in prefs / state | Preferences | `prefs.save`, `state.dump` | yes | - |
| **Isolation, ROI, label editing** | | | | |
| Pick a structure in 3D | Shift+I then click, Tools > Pick structure | `isolate.mode`, `isolate.seed_screen PX PY`, `isolate.pick X Y Z` | yes | yes |
| Pick a structure on the plane image | pick mode + click on the inset | `isolate.seed_inset NX NY` | yes | - |
| Classes, connectivity, erosion split | Isolate window | `isolate.classes`, `isolate.connectivity`, `isolate.split MM` | yes | - |
| Isolated structure: show / solo / export / clear | Isolate window, Tools menu | `isolate.solo`, `export.model F isolated=1`, `isolate.clear` | yes | - |
| ROI box (LPS mm per axis, from clip) | Isolate window, Tools > ROI from clip | `roi.set`, `roi.axis`, `roi.from_clip`, `roi.clear` | yes | - |
| Paint / erase brush on the inset (disc / sphere, class) | Isolate window + drag on the inset | `paint.mode`, `paint.radius`, `paint.shape`, `paint.class`, `paint.stroke` | yes | yes |
| Undo / redo of label edits | Ctrl+Z / Ctrl+Y, Tools menu | `paint.undo`, `paint.redo` | yes | yes |
| Edit layer saved and re-applied on load | Ctrl+S | `project.save` (labels_edit.nii.gz + sidecar) | yes | - |
| Island cleanup / hole fill | Isolate window | `islands.remove MM3 [classes]`, `holes.fill [classes]` | yes | - |
| Isolation in the CLI | - | `dicomproc isolate PRJ --seed ... --out-labels F \| --export F` | yes | - |
| **3D model export** | | | | |
| Export dialog (GLB / glTF / OBJ / STL / PLY / 3MF, units, frame, orientation, full-res, smooth, decimate, ROI, isolated, report) | Ctrl+E, File > Export 3D model | `export.model FILE key=value...` | yes (re-imported) | yes |
| Model export in the CLI | - | `dicomproc export PRJ --out FILE [options]` | yes (all formats re-imported) | - |
| **View / figure export** | | | | |
| Export current view / high-res tiled (>= 8192 px) | Ctrl+Shift+E, File > Export view | `export.view FILE w=W h=H`, `export.max_tile` | yes (tiles asserted) | yes |
| PNG / JPEG / TIFF, 16-bit gray TIFF, transparent background | Export view dialog | `export.view ... format= bits=16 transparent=1` | yes | - |
| Legend, scale bar (ortho only), orientation labels / cube, title | Export view dialog (scale bar disabled with tooltip in perspective) | `legend= scalebar=1 orient=1 cube=1 title=` | yes (legend pixels) | - |
| Multi-panel figure builder (grid, panel types, titles, shared legend, gap, background, preview, layout JSON) | Export view dialog > Figure | `figure.layout`, `figure.preview`, `export.figure` | yes | shot |
| Figure / annotated render in the CLI | - | `dicomproc figure PRJ --layout JSON --out F`, `dicomproc render --volume --legend --scalebar --orient --size --format --transparent` | yes | - |
| F12 screenshot (kept) | F12 / S | `screenshot` | yes | yes |

Notes
* Num-pad keys are bound by GLFW key code (`GLFW_KEY_KP_*`), which GLFW derives from the physical key name, so
  they behave identically with NumLock on or off (the GUI test sends both `KP_8` and `KP_Up`).
* Base orientations follow radiological display conventions: the image viewer sits on the +n side, u = image right,
  v = image up. AXIAL: u = L, v = A, n = I; CORONAL: u = L, v = S, n = A; SAGITTAL: u = P, v = S, n = L (LPS axes).
