# DICOMvisualizer user manual

DICOMvisualizer turns MRI and CT DICOM studies into labelled 3-D models. It has two programs that share one
processing library:

- `dicomview`, the interactive OpenGL viewer: open a study, pick series, build a project, slice it with a
  free plane, look at surfaces or volume renderings, edit tissue ranges, isolate structures, export 3-D
  models and figures;
- `dicomproc`, the command-line tool: the same pipeline and exports for scripts and batch work
  ([cli_reference.md](cli_reference.md)).

![Six body regions in dicomview](screenshots/regions_overview.png)

*Six studies opened in dicomview: CT skull base (volume rendering, ct_bone transfer function), chest CT
(lung and bone surfaces), abdominal CT (maximum intensity projection), pelvic CT with metal implants, brain
MRI and knee MRI (label overlay blended on the gray image).*

Contents

1. [Overview](#1-overview)
2. [Installing and building](#2-installing-and-building)
3. [Quick start](#3-quick-start)
4. [Supported data](#4-supported-data)
5. [Opening studies](#5-opening-studies)
6. [Window layout](#6-window-layout)
7. [Camera and navigation](#7-camera-and-navigation)
8. [Slicing plane and clip modes](#8-slicing-plane-and-clip-modes)
9. [Slice display, CT windows and the probe](#9-slice-display-ct-windows-and-the-probe)
10. [Display modes: mesh, volume, hybrid](#10-display-modes-mesh-volume-hybrid)
11. [Tissue panel and range editor](#11-tissue-panel-and-range-editor)
12. [MRI bone features](#12-mri-bone-features)
13. [CT bone surface](#13-ct-bone-surface)
14. [Isolation and label editing](#14-isolation-and-label-editing)
15. [3D model export](#15-3d-model-export)
16. [Image and view export, figures](#16-image-and-view-export-figures)
17. [Preferences and key bindings](#17-preferences-and-key-bindings)
18. [Console, scripting, headless use and state dumps](#18-console-scripting-headless-use-and-state-dumps)
19. [dicomproc](#19-dicomproc)
20. [Presets and thresholds](#20-presets-and-thresholds)
21. [GPU and CPU](#21-gpu-and-cpu)
22. [Privacy](#22-privacy)
23. [Testing](#23-testing)
24. [Troubleshooting](#24-troubleshooting)
25. [Glossary](#25-glossary)

## 1. Overview

What happens when a study is opened:

1. **Scan.** Every file below the folder is read; non-image objects (structured reports, presentation
   states, PDFs, RT objects) are skipped, and each series is split into geometrically consistent stacks
   (orientation, spacing, matrix). Localizers, secondary captures and dose reports are recognised.
2. **Modality and preset.** CT if CT image stacks hold more voxels than MR stacks, else MR. The tissue
   preset is chosen from BodyPartExamined, the series descriptions and the field of view (section 20).
3. **Channels.** The preset names its channels: `HU` and `BONE` for CT; `T2`, `T1`, `STIR` (and others) for
   MR. The best stack of the right role fills each channel; all channels are resampled onto one
   reference grid in patient space.
4. **Preprocessing and normalization.** MR: denoising, bias-field correction, then the intensities are
   divided by the median of a reference tissue (muscle, white matter), so a value of 2.0 means "twice as
   bright as the reference". CT: values stay in Hounsfield units.
5. **Bone.** CT: a local half-maximum bone field gives a bone surface that does not depend on one global
   threshold. MR: marrow and cortex are detected from their shape and signal, and a smooth bone field
   is computed.
6. **Classification.** Each voxel gets the highest-priority tissue class whose ranges contain its values
   (box classifier), followed by majority filtering, opening and small-component removal.
7. **Meshes and project.** Marching cubes per class (or on the bone field), Taubin smoothing, export to
   GLB/PLY/OBJ/STL; everything is written to a project directory that opens instantly next time.

The viewer then shows the meshes, a slicing plane with gray, label or blended cross-sections, optional
volume rendering, and the tools of the following sections. Every action is also a named command
(section 18), so anything shown here can be scripted and tested.

## 2. Installing and building

Packages for Linux (AppImage), Windows 11 and macOS (Intel and Apple silicon) are on the
[releases page](https://github.com/chememjc/DICOMvisualizer/releases). [running.md](running.md) describes how to
start them, including how to allow the unsigned programs on macOS and Windows. The examples in this manual
call `dicomview` and `dicomproc`:

| System | `dicomview` | `dicomproc` |
|---|---|---|
| Linux AppImage | `./DICOMvisualizer-*.AppImage` | `./DICOMvisualizer-*.AppImage dicomproc` |
| macOS | `DICOMvisualizer.app/Contents/MacOS/dicomview` | `DICOMvisualizer.app/Contents/MacOS/dicomproc` |
| Windows | `.\dicomview.exe` | `.\dicomproc.exe` |

The rest of this section is about building from source; [building.md](building.md) has the details for all
systems, Windows included.

Requirements: a C++17 compiler (GCC 11+, Clang 14+, Apple Clang), CMake 3.20+, zlib; for the viewer GLFW
3.3+, GLEW and OpenGL 3.3 (macOS: 3.3 core with GLSL 150). libpng is used when present. Optional: OpenMP
(parallel CPU loops), GDCM (decoders for JPEG 2000, JPEG baseline/extended, RLE and other syntaxes
besides the built-in lossless JPEG), CUDA (Linux and Windows).

### Linux

```
sudo apt install build-essential cmake ninja-build zlib1g-dev libpng-dev libglfw3-dev libglew-dev
# optional: libgdcm-dev (more codecs), nvidia-cuda-toolkit (GPU kernels)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j16
```

The configure step prints what it found:

```
-- DICOMvisualizer 0.7.1: CUDA = ON 75;86;89;120
-- DICOMvisualizer: OpenMP = ON, GDCM = ON
```

CMake options: `DV_WITH_CUDA` (default ON, off when no toolkit is found; `DV_CUDA_ARCHS`
selects the GPU generations, by default all that the toolkit supports), `DV_WITH_OPENMP` (ON), `DV_WITH_GDCM` (ON), `DV_BUILD_VIEWER` (ON; OFF builds only the
library and `dicomproc`, no OpenGL needed), `DV_BUILD_TESTS` (ON), `DV_TEST_DICOM_DIR` (study used by the
tests, default `local/data/mri_lumbar`). On x86-64 Linux and Windows the code is compiled for `x86-64-v3` (AVX2).

On laptops with an NVIDIA GPU and PRIME render offload, `dicomview` re-executes itself with the offload
variables so that the discrete GPU renders; `tools/dicomview-nvidia.sh` forces this, `--igpu` (or
`DICOMVIEW_NO_PRIME=1`) prevents it.

### macOS (Intel iMac and Apple Silicon)

```
brew install cmake ninja glfw glew libpng zlib
brew install libomp gdcm          # optional: OpenMP and the GDCM codecs
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOpenMP_ROOT=$(brew --prefix)/opt/libomp
cmake --build build
```

macOS builds are CPU-only: CUDA is switched off on Apple platforms, and every kernel has a CPU
implementation with identical results (section 21). Apple Clang has no built-in OpenMP; with Homebrew's
`libomp` and `OpenMP_ROOT` the configure step reports `OpenMP = ON`, otherwise the code runs with its own
thread pool (`OpenMP = OFF`, still multi-threaded). GDCM is found through Homebrew's CMake package files
when installed. The viewer uses an OpenGL 3.3 core context with GLSL 150 on macOS (`--glsl 150` is the
default there).

`tools/mac_sync_build.sh` builds and tests on a Mac from a Linux checkout: it reads `MAC_HOST` and
`MAC_DIR` from `local/mac.env` (untracked), copies the tracked files with rsync, configures `build-mac`
with Ninja (using `/usr/local/opt/libomp` when present), builds and runs
`ctest -E viewer_cli_gui`. Options: `--no-test`, `--clean` (fresh build directory), `--data ALIAS` (also
copy `local/data/ALIAS` for the data tests). Testing the viewer on the Mac console (GUI suite, screenshots) is
described in [mac_testing.md](mac_testing.md).

### macOS testing

`tools/mac_gui_test.sh` runs the whole macOS validation from a Linux checkout. It syncs and builds
`build-mac`, then runs the headless command suite (`tests/gui/run_cli_tests.sh`) and the macOS window
suite (`tests/gui/run_gui_tests_mac.sh`: scripted windows plus real keyboard and mouse input) on the
logged-in Mac desktop. Afterwards it closes every viewer and copies the logs and screenshots back
(`--out DIR`, `--gui-only`, `--cli-only`, `--no-build`, `--no-input`). For the Accessibility permission,
the results of the validation run and the known macOS limitations (for example, Ctrl+Shift shortcuts),
see [mac_testing.md](mac_testing.md).

## 3. Quick start

### CT

```
build/dicomview local/data/ct_temporal_a
```

The series picker opens with the best CT stack preselected (section 5). Press **Build project**; after a
few seconds the bone surfaces appear. Then:

- press `T` for the tissue panel, untick the classes you do not need (for a temporal bone keep
  `cortical_bone`);
- press `W` to step through the CT window presets, `G` for the slice display mode;
- drag with the left mouse button to rotate, use the wheel to zoom, press `3`/`4` for side views;
- press `Ctrl+E` to export the visible tissues as GLB/STL/3MF.

Without the GUI:

```
build/dicomproc build local/data/ct_temporal_a --out out/temporal
build/dicomproc export out/temporal --out out/temporal_bone.stl --tissues cortical_bone --smooth 10
```

### MRI

```
build/dicomview local/data/mri_lumbar
```

The picker shows the lumbar study with preset `mr_spine` (BodyPartExamined LSPINE) and the T2, T1 and
STIR stacks chosen by sequence parameters. After the build, press `Numpad 0` until the base
orientation is sagittal, `Numpad Enter` for a clip mode, and `G` for the blended label display. The
tissue panel (`T`) shows the classes (CSF, discs, marrow, cortex, muscle, fat, ...) and their ranges in
multiples of the muscle signal.

```
build/dicomproc build local/data/mri_lumbar --out out/lumbar
build/dicomview out/lumbar                  # opens the project directly
```

## 4. Supported data

- DICOM Part 10 files and raw DICOM files, with or without DICOMDIR, any file names, nested folders.
- Uncompressed (implicit/explicit little endian, explicit big endian, deflated), lossless JPEG
  (process 14, selection value 1 and others) built in; JPEG baseline/extended, JPEG-LS, JPEG 2000 and RLE
  through GDCM when available. Without GDCM such stacks are listed as not decodable.
- Classic and enhanced multi-frame CT and MR, legacy converted enhanced images.
- Signed and unsigned 8/16-bit pixels, rescale slope/intercept, pixel padding values, MONOCHROME1/2.
- Gantry tilt, irregular slice spacing (resampled), missing slices and duplicates are detected and
  handled; oblique acquisitions are resampled onto the reference grid.
- Besides DICOM, the viewer opens project directories, NIfTI / NRRD volumes (`.nii`, `.nii.gz`, `.nrrd`,
  `.nhdr`) and meshes (`.glb`, `.gltf`, `.ply`, `.obj`, `.stl`).

Details, limits and the tests are in [dicom_support.md](dicom_support.md). The public test studies used
in this manual (`testdata/<alias>`) are listed with their licences in
[testdata/MANIFEST.md](../testdata/MANIFEST.md).

## 5. Opening studies

### File dialog

**File > Open...** (`Ctrl+O`) shows a simple folder browser. It starts in the working directory as you
typed it (symbolic links are not resolved, so a study opened through an alias path keeps that path in
every dialog and title). Select a folder or file and press **Open selected**, or **Open this folder as
study/project** for the folder shown. A path can also be given on the command line or with
`file.open PATH`.

![Open dialog](screenshots/open_file_dialog.png)

*The Open dialog in a folder of studies.*

### Series picker

A DICOM folder is scanned first, then the series picker shows every stack:

![Series picker of a CT study](screenshots/open_series_picker_ct.png)

*Public cervical spine CT with three CT stacks: two axial kernels and a sagittal reformat. The second line
shows the modality and preset decision and its reason.*

- Columns: stack id, series number, description, orientation, matrix, TR/TE/TI, role, and one radio
  column per preset channel (`HU`, `BONE` for CT; `T2`, `T1`, `STIR` for the spine preset).
- Roles come from the sequence parameters and image type: `T1`, `T2`, `PD`, `FLAIR`, `STIR`, `FS`
  (fat-suppressed), `POST` (contrast), `CT`, and the excluded roles `LOCALIZER` and `SECONDARY` (never
  chosen automatically, grayed in the table).
- The **auto** buttons under the table show the automatic choice per channel; clicking a radio button
  overrides it (`series.pick CH ID`, or `--stack NAME=ID` on the command line). For CT the default choice
  is the best-ranked CT stack (most slices, thinnest slices, original over derived, soft over very sharp
  kernels; see [dicom_support.md](dicom_support.md#ct-stack-ranking)).
- **cache dir** is where the project is written: by default `<parent>/dicomview_cache/<study name>`, one
  cache per study. An existing cache of the same study is opened directly next time; `--rebuild` forces a
  new build, `--cache DIR` chooses another place.
- **Build project** runs the pipeline in the background; the progress and log lines appear in the status
  bar and the console.

![Series picker of an MR study](screenshots/open_series_picker_mr.png)

*Lumbar MRI: BodyPartExamined "LSPINE" selects the `mr_spine` preset; the T2, T1 and STIR stacks are
chosen from TR/TE/TI and the descriptions.*

### Modality and preset overrides

`--modality mr|ct` and `--preset NAME|PATH` (viewer and `dicomproc build`) override the automatic
decisions. After loading, **Tissues > preset** in the tissue panel switches to another preset of the same
modality (section 11). `--pick-series` stops at the picker even when the automatic choice would build
directly (headless runs build automatically).

## 6. Window layout

![Main window](screenshots/layout_main_window.png)

*Main window with the lumbar project: menu bar, HUD (top left), tissue legend (top right), 3-D view with
the meshes clipped by a sagittal plane, the plane image inset (right) with the probe readout, and the
orientation axes (bottom left).*

- **Menu bar**: File, View, Plane, Tissues, Tools, Help. Every item shows its key binding.
- **HUD** (View > HUD): modality, preset, CT window, plane orientation and normal, centre (LPS mm),
  angles relative to the base orientation, step sizes, clip mode and kept side, slice display mode and
  gray source, camera view.
- **Legend** (`L`): colour and name of every visible class.
- **Plane image inset** (`I`): the cross-section as a 2-D image with A/P/S/I/R/L letters; a click
  probes the point (section 9), and in paint or pick mode the click edits or isolates.
- **Orientation axes**: red = patient left (L), green = posterior (P), blue = superior (S).
- **Bounding box** (`B`), **help overlay** (`H` or `F1`), **command console** (backquote).

![HUD and legend](screenshots/layout_hud_legend_closeup.png)

*HUD and legend enlarged.*

![Help overlay](screenshots/layout_help_overlay.png)

*The help overlay lists the current key bindings.*

## 7. Camera and navigation

| Action | Mouse / key | Command |
|---|---|---|
| Rotate (trackball) | left drag | `camera.arcball X0 Y0 X1 Y1` |
| Pan | right or middle drag | `camera.pan DX DY` |
| Zoom | wheel | `camera.zoom FACTOR` |
| Recentre on a surface point | double click | `camera.pick PX PY` |
| Preset views | `1` anterior, `2` posterior, `3` left, `4` right, `5` superior, `6` inferior | `camera.view NAME` |
| Reset | `R` | `camera.reset` |
| Orthographic / perspective | `O` | `camera.ortho [0\|1]` |
| Meshes on/off (pure MPR) | `M` | `ui.meshes [0\|1]` |

"Left" means looking at the patient's left side. The orthographic camera is the right choice for
measurements on screen and for figures with scale bars; the perspective field of view is a preference
(`camera.fov`).

![Camera preset views](screenshots/camera_preset_views.png)

*Preset views anterior, left and superior of a skull base CT (bone classes).*

With the meshes hidden (`M`) the plane alone is shown, which is a multi-planar reformat that can be
tilted to any angle:

![Plane only](screenshots/camera_plane_only_mpr.png)

*Meshes hidden: the tilted axial plane alone, as a free multi-planar reformat.*

## 8. Slicing plane and clip modes

The plane has a base orientation (axial, coronal, sagittal) and can be rotated and moved freely:

| Action | Key (numeric keypad) | Command |
|---|---|---|
| Rotate about the in-plane U axis | `8` / `2` | `plane.rotate u DEG` |
| Rotate about the in-plane V axis | `4` / `6` | `plane.rotate v DEG` |
| Roll about the normal | `7` / `9` | `plane.rotate n DEG` |
| Move along the normal | `+` / `-` (keypad), `Ctrl` + wheel | `plane.translate n MM` |
| Move in-plane | arrow keys | `plane.translate u\|v MM` |
| Reset (base orientation, centred) | `5` | `plane.reset` |
| Next base orientation | `0` | `plane.base axial\|coronal\|sagittal\|next` |
| Step sizes smaller / larger | `/` / `*` | `plane.stepscale F` |
| Trackball-rotate the plane | `Ctrl` + left drag | `plane.arcball ...` |
| Set exactly | | `plane.set CX CY CZ NX NY NZ`, `plane.center X Y Z` |

`Shift` makes every step 5x finer, `Ctrl` 5x coarser (preferences `plane.fine_factor`,
`plane.coarse_factor`; default steps 5 degrees and 2 mm).

Clip modes (`Numpad Enter` cycles, `Numpad .` flips the kept side):

| Mode | Shows |
|---|---|
| `off` | everything; the plane is drawn as a cross-section |
| `above` / `below` | only the part on one side of the plane, the cut capped with the cross-section |
| `slab` | a slab of `clip.slab MM` around the plane (Plane > Slab mm) |
| `ghost` | the removed side faint (`clip.ghost ALPHA`) |

![Clip below](screenshots/plane_clip_below.png)

*Clip mode `below`: the meshes on the near side of a sagittal plane are removed and the cut is capped
with the cross-section.*

![Clip above](screenshots/plane_clip_above.png)

*Clip mode `above` keeps the other side.*

![Slab](screenshots/plane_clip_slab.png)

*Clip mode `slab` (24 mm).*

![Ghost](screenshots/plane_clip_ghost.png)

*Clip mode `ghost`: the removed side stays visible at low opacity.*

![Oblique plane](screenshots/plane_oblique.png)

*An oblique plane (rotated about U, V and the normal) through the lumbar spine.*

The cap (cross-section on the cut) is shown automatically when clipping or with hidden meshes;
`plane.cap on|off|auto` overrides this.

## 9. Slice display, CT windows and the probe

### Slice display modes

`G` cycles the cross-section display (`slice.mode`):

- **gray**: the gray image of the chosen source (Plane > Gray source: any raw channel such as `T2` or
  `HU`, a normalized channel `nT2`, or a plain volume);
- **label**: the tissue colours; hidden tissues are dark or transparent (`slice.hidden`);
- **blend**: labels over the gray image with `slice.blend ALPHA` opacity.

![Slice modes](screenshots/slice_gray_label_blend.png)

*The mid-sagittal lumbar slice in gray, label and blend mode.*

Window and level of MR gray images are automatic (percentiles) unless set with `slice.wl CENTER WIDTH`
or Plane > Auto window/level. `slice.maskbody 1` restricts the gray display to the body.

### CT window presets

CT gray images use named windows in HU (View > Window preset, `W` steps through them,
`window.preset NAME|next|prev|auto|list`). The tooltip of each menu item and `window.preset list` show
the centre, width and source:

| Preset | Centre / width (HU) | Source |
|---|---|---|
| soft_tissue | 40 / 400 | Webb et al. 2020 (convention) |
| mediastinum | 50 / 350 | Radiopaedia windowing, Webb et al. 2020 |
| liver | 60 / 150 | Radiopaedia windowing |
| lung | -600 / 1500 | Radiopaedia windowing, Webb et al. 2020 |
| bone | 400 / 1800 | Radiopaedia windowing |
| brain | 40 / 80 | Radiopaedia windowing, Lev et al. 1999 |
| subdural | 50 / 130 | Radiopaedia windowing |
| stroke | 32 / 8 | Lev et al. 1999 (narrow window for early ischaemic change) |
| temporal_bone | 600 / 2800 | Radiopaedia windowing |
| metal | 1000 / 4000 | Coolens and Childs 2003 (extended CT scale), local calibration |
| full | 1000 / 4096 | whole 12-bit range |

The full citations are in [references.md](references.md) (keys `RADIOPAEDIA_WINDOWING`, `WEBB2020`,
`LEV1999`, `COOLENS2003`). `auto` uses the preset given by the tissue configuration of the study
(`display.window` in the preset; e.g. bone for skull CT). A manual `slice.wl` clears the preset name.

![CT window presets](screenshots/ct_window_presets.png)

*The same chest CT slice in four window presets.*

### HU probe

A click on the plane image (or `probe X Y Z`, `probe.inset NX NY`) prints the position in LPS mm and
voxel indices, the value of the gray source (HU for CT, raw and normalized values for MR) and the tissue
label at that point, under the inset:

![Brain window and probe](screenshots/ct_window_brain_hu_probe.png)

*Head CT (standard kernel series, chosen with `--stack HU=1`) in the brain window; the inset readout shows
LPS position, voxel index, HU value and label of the probed point.*

## 10. Display modes: mesh, volume, hybrid

`V` cycles the display mode (`view.display mesh|volume|hybrid`; View > Display):

- **Mesh**: the tissue surfaces (default).
- **Volume**: GPU ray casting of the volume, no surfaces.
- **Hybrid**: surfaces and volume rendering together, composited by depth.

Volume rendering modes (`volume.mode`): `label` (tissue colours and opacities from the tissue panel),
`intensity` (1-D transfer function of the gray value) and `mip` (maximum intensity projection).
Transfer functions (`volume.tf`, View > Display > Transfer function): `ct_bone`, `ct_soft_tissue`,
`ct_skin`, `ct_mip`, `mr_generic`, `mr_mip`, `window` (a ramp over the current window) or a TF JSON
file. The clip modes, the ROI box and the tissue visibility apply to the volume rendering too
(`volume.maskhidden 1` also hides hidden tissues in intensity and MIP mode).

![Volume rendering, label mode](screenshots/display_volume_label_mr.png)

*Lumbar MRI, volume rendering in label mode (tissue colours from the panel).*

![Volume rendering of the temporal bone](screenshots/display_volume_ct_bone.png)

*Temporal bone CT, intensity mode with the `ct_bone` transfer function.*

![Soft-tissue transfer function](screenshots/display_volume_ct_soft_tissue.png)

*Abdominal CT with contrast, `ct_soft_tissue` transfer function.*

![Hybrid MIP slab](screenshots/display_hybrid_mip_slab.png)

*Hybrid mode: surfaces together with a MIP of a 30 mm slab.*

**Display settings** (View > Display > Display settings..., `ui.display 1`) collects the volume
rendering controls: transfer function, quality (ray step 0.5/Q voxels), resolution scale, opacity,
jitter, gradient shading, hiding of hidden tissues, the CPU ray caster, the CT window and the bone
display toggles of section 12.

![Display settings](screenshots/display_settings_window.png)

*The Display settings window.*

**CPU fallback.** When the GPU path is unavailable (old drivers, a software renderer without 3-D
textures, or a volume larger than the texture limit) the CPU ray caster renders the same image
(`volume.cpu 1`, `--cpu-volume`, View > Display > CPU ray caster). It is slower; the state dump reports
the path in use (`volume.path`). In hybrid mode the CPU path blends the volume image over the
surfaces without a depth test; only the GPU path merges volume and surfaces by depth.

![CPU ray caster](screenshots/display_volume_cpu_fallback.png)

*The same label rendering with the CPU ray caster.*

## 11. Tissue panel and range editor

`T` (Tissues > Tissue panel) opens the tissue panel.

![Tissue panel, CT](screenshots/tissue_panel_ct_range_editor.png)

*Chest CT: tissue table and the range editor of the `fat` class with its signed HU range, the histogram
of the whole volume (gray) and of the class (coloured), defaults, support label and reference.*

Top of the panel:

- **preset**: the presets of the study's modality; choosing one loads it (`config.preset ID`) and shows
  its status (calibrated, derived, literature);
- **Show all / Show none**, **Reset** (all classes to the preset defaults, `tissue.reset`),
  **Auto-apply**, **Apply**, **Load config... / Save config...** (tissue configuration JSON).

The table has one row per class: visibility checkbox, colour (click to change), **solo** (show only
this class, `tissue.solo NAME`), opacity slider (`tissue.opacity NAME A`), voxel count and volume.
Selecting a row opens its range editor below.

### Range editor

- One row per channel with the lower and upper limit. CT limits are signed HU (fat -190..-30, lung
  -950..-500, ...); MR limits are ratios to the reference tissue (e.g. `x muscle`: CSF T2 above 5).
- **open lo / open hi** make a limit open-ended (no lower or upper bound, stored as `-inf` / `inf`).
- The histogram shows the channel over the whole volume (gray), the voxels of this class (coloured) and
  the active range (shaded).
- Below each channel: `default: lo..hi` (the preset's range) and `support: LABEL` (section 20).
- **Reset to default** restores this class's ranges, priority and enabled state from the preset
  (`tissue.reset NAME`); the marker "edited" shows when the class differs from the default. Colour,
  opacity and visibility are kept.
- Spatial rule (for classes restricted to a region, e.g. the spinal canal), notes, and the
  **References** of the class with their citation, DOI or PubMed id (keys of
  [references.md](references.md)).

![Tissue panel, MRI](screenshots/tissue_panel_mr_range_editor.png)

*Lumbar MRI: CSF selected; the T2, T1 and STIR ranges are in multiples of the muscle signal.*

### Apply

Range edits change the classification only after **Apply** (`tissue.apply`): the labels are recomputed
from the stored normalized channels and the affected meshes re-extracted in the background. With
**Auto-apply** (`tissue.auto 1`) this happens automatically after a short pause
(`tissue.auto_apply_ms`, default 400 ms). `project.save` (`Ctrl+S`) writes labels, configuration and
meshes back into the project.

![Before apply](screenshots/tissue_range_before_apply.png)

*CSF T2 lower limit lowered to 5.0 (not applied yet).*

![After apply](screenshots/tissue_range_after_apply.png)

*After Apply: the CSF label grows into the voxels that now match.*

![Solo](screenshots/tissue_solo_metal_ct.png)

*Pelvic CT: `solo` on the metal class (hip implant), with the cortical bone added back at low opacity.*

Switching presets (panel combo or `config.preset`) replaces the classes and ranges and keeps the
project's channels; channels of the new preset that the project lacks are reported as not present.
A tissue configuration file (schema in [config_schema.md](config_schema.md)) can be loaded with
`config.load FILE` or `--preset FILE`.

## 12. MRI bone features

Plain intensity ranges separate bone poorly on MRI: cortex is dark on every sequence like air, tendons
and ligaments, and marrow looks like fat. The MRI bone module ([mri_bone.md](mri_bone.md)) detects
marrow as bright, compact regions enclosed by a dark rim and the cortex as that rim, and builds a smooth
bone field. Each part has its own toggle (View > Bone display, and the Display settings window):

| Toggle | Key / command | What it does | When to use | Limitations |
|---|---|---|---|---|
| Bone classes (marrow / cortex) | `bone.classes [0\|1]` | Lets the detected marrow and cortex override the range classes `marrow_*` and `cortical_bone` (re-apply to take effect) | Default on for spine, joint and brain presets | Red (haematopoietic) marrow of the cervical and thoracic spine is not detected; very thin cortex below the voxel size is missed |
| Bone outline | `Shift+B`, `bone.outline` | Draws the outline of the bone classes on the slice and the cap; colour, width and class patterns are preferences | Checking the bone boundary against the gray image | Follows the labels, so it shows their errors too |
| Smoothed bone field surface | `bone.field` | Shows the surface of `field_BONE.nii.gz` (iso-level 0.5), a smooth envelope of marrow + cortex, instead of the blocky label surface | 3-D models and printing of vertebrae and joint bones | Neighbouring bones touching across a thin gap can merge; use isolation (section 14) to separate them |
| Edge-enhanced gray | `Shift+E`, `bone.edge`, `bone.edge_strength` | Unsharp-mask display of the gray image, which makes the thin dark cortex visible | Inspecting cortex and endplates | Display only; noise is enhanced too |

![MRI bone classes](screenshots/mrbone_classes_label.png)

*Lumbar MRI, label display of the bone classes only (fatty marrow, cortical bone, posterior elements).*

![Bone outline](screenshots/mrbone_outline.png)

*Bone outline on the gray T2 slice.*

![Edge enhancement](screenshots/mrbone_edge_enhanced.png)

*Gray slice without and with edge enhancement (strength 1.5).*

![Bone field surface](screenshots/mrbone_field_surface.png)

*The smoothed bone field surface of the lumbar vertebrae.*

![Knee](screenshots/mrbone_knee_field_outline.png)

*Knee MRI (axial, 6 mm slices): bone field surface below an axial plane through the femoral condyles,
with the bone outline on the slice.*

Build options (`dicomproc build`): `--mr-bone-classes on|off`, `--mr-bone-field on|off`,
`--mr-bone-param NAME=VALUE` (parameters in [mri_bone.md](mri_bone.md#parameters)).

## 13. CT bone surface

A single global threshold makes thin bone (temporal bone, orbital walls, the cortex of osteoporotic
vertebrae) disappear and thick bone look swollen, because partial volume lowers the peak HU of thin
structures. DICOMvisualizer computes a **local half-maximum field** instead ([ct_method.md](ct_method.md)):
for every voxel the local bone peak and the local background are estimated, the threshold is half way
between them (clipped to 200..900 HU, raised above the noise of noisy scans), and the `BONE` channel
stores HU minus that threshold. The bone classes require `BONE >= 0`, and their meshes are extracted on
the zero level of the field, which places the surface at the half-maximum edge.

Parameters (preset block `ct_bone`, `dicomproc build` options):

| Option | Default | Meaning |
|---|---|---|
| `--ct-bone local_halfmax\|global\|off` | local_halfmax | method; `global` = HU - level |
| `--ct-bone-level HU` | 226 | level of the global method |
| `--ct-bone-floor HU`, `--ct-bone-ceil HU` | 200, 900 | clip range of the local threshold |
| `--ct-bone-noise-floor on\|off` | on | raise the floor to soft-tissue mean + 4 SD on noisy scans (SD > 40 HU) |
| `--ct-bone-params rpeak,rbg,sigma_t` | 0.8,1.0,0.4 | peak and background radii and the threshold smoothing in mm |

![CT bone surface and outline](screenshots/ctbone_halfmax_surface_outline.png)

*Temporal bone CT: half-maximum bone surface clipped by an axial plane, with the bone outline on the
slice (temporal bone window).*

![CT bone slice](screenshots/ctbone_slice_blend_outline.png)

*The same plane as a blended slice with the outline.*

![Local versus global](screenshots/ctbone_local_vs_global.png)

*The bone outline on the same axial slice of the temporal bone (temporal bone window). Left: local
half-maximum field (default). Right: global 226 HU threshold, built with `--ct-bone global`.*

## 14. Isolation and label editing

Tools > Isolate / edit labels... (`ui.isolate 1`) groups the tools of [isolation.md](isolation.md).

![Isolate window](screenshots/isolate_window.png)

*The Isolate / edit labels window with the sections Isolate structure, ROI box, Paint / erase and
Cleanup.*

### Pick a structure

`Shift+I` (or the **pick mode** checkbox) turns on pick mode: a click on a surface in 3-D or on the
plane image isolates the connected structure under it (`isolate.pick X Y Z`, `isolate.seed_screen`,
`isolate.seed_inset`). It grows through the class at the seed (or the classes chosen with
`isolate.classes`), with 6-, 18- or 26-connectivity. Structures touching through thin bridges (two
vertebrae through a partial-volume bridge, a vessel against a bone) are separated with the **erosion
split** radius (`isolate.split MM`): cores are found after eroding by that radius and every voxel goes
to the nearest core, so the seed's structure keeps its full shape. The result becomes the temporary
class `isolated`; **Solo** shows it alone, **Export...** opens the model export with "isolated structure
only", **Clear** removes it.

![Isolated vertebra](screenshots/isolate_vertebra_solo.png)

*One lumbar vertebral body isolated from a seed in the marrow with a 2 mm erosion split, shown solo.*

### ROI box

`roi.set X0 Y0 Z0 X1 Y1 Z1` (LPS mm), the ROI box section, or **ROI from clip / slab** (the bounding box
of what the current clip mode keeps) restrict display, volume rendering, classification and export to a
box. `roi.clear` removes it.

![ROI box](screenshots/isolate_roi_box.png)

*An ROI box around the lower lumbar spine.*

### Paint and erase

In the plane image, the brush paints the chosen class (`paint.mode paint`), erases to background
(`erase`) or restores the classifier result (`restore`). Radius in mm, disc (in the plane) or sphere
shape. Every stroke, island removal and hole fill is one undo step (`Ctrl+Z`, `Ctrl+Y`). Edits are a
separate layer `labels_edit.nii.gz` saved with the project; the classifier output is never overwritten,
and the layer is applied whenever the project is opened, exported or rendered (`--no-edits` ignores it
in `dicomproc`).

![Paint](screenshots/isolate_paint_inset.png)

*A CSF stroke painted on the sagittal plane image.*

### Islands and holes

**Remove islands** relabels components smaller than a volume (mm³) from their neighbours
(`islands.remove MM3 [all|selected|NAMES]`); **Fill holes** fills enclosed cavities of the chosen classes
(`holes.fill`). Both are undoable.

## 15. 3D model export

File > Export 3D model... (`Ctrl+E`, `export.model FILE ...`, `dicomproc export`).

![Export dialog](screenshots/export_model_dialog.png)

*Export 3D model dialog: format, tissue selection, units, frame, glTF orientation, merged STL,
full-resolution re-extraction, smoothing, decimation and ROI cropping.*

| Format | Use | Units / frame |
|---|---|---|
| GLB / glTF | Blender, web viewers, Windows 3D Viewer; one object per tissue with its colour and opacity | metres, +Y up |
| OBJ + MTL | Blender, MeshLab, CAD; per-tissue objects and materials | mm or m; RAS or LPS |
| STL | 3-D printing; one file per tissue, or one merged file with per-facet colours | mm (keep mm for slicers); RAS or LPS |
| PLY | MeshLab, Blender; vertex colours and an optional label property | mm or m; RAS or LPS |
| 3MF | slicers (PrusaSlicer, Cura, Bambu Studio); one object per tissue with colour | mm or m; RAS or LPS |

- **Frames**: RAS (default; +z up, the patient stands upright on the build plate) or LPS (the DICOM frame,
  to overlay on DICOM coordinates). glTF is always metres with +Y up.
- **glTF orientation**: `scanner` keeps the scanner frame (in a glTF viewer whose camera sits on +Z the
  patient is seen from behind); `facing` turns the patient to face +Z, i.e. the front view of most
  glTF viewers.
- **Options**: visible tissues only, isolated structure only, full-resolution re-extraction from the
  labels (instead of the capped display meshes), Taubin smoothing iterations, decimation (keep fraction),
  crop to the ROI box, merged STL.
- **Provenance sidecar** `<base>.provenance.json`: format, units, frame, options, an input hash and the
  per-item report. No dates, paths or patient data.
- **Watertight report**: per item the triangle count, boundary and non-manifold edges, components,
  surface area, enclosed volume and whether it is watertight (printed in the dialog, the console and by
  `dicomproc export`). Slicers need watertight objects; label surfaces from marching cubes are closed
  unless cut by the ROI or the volume border.

Details of each format: [export_formats.md](export_formats.md).

### Importing in Blender

- **GLB/glTF**: File > Import > glTF 2.0 (.glb/.gltf). One object per tissue with its name and
  (translucent) material, real size in metres, superior up. With the default scanner orientation the
  patient faces Blender's +Y, so the Back view (`Ctrl+Numpad 1`) shows the front of the patient; with
  `orient facing` the Front view (`Numpad 1`) does.
- **OBJ**: File > Import > Wavefront (.obj), set **Forward: Y** and **Up: Z** so the RAS coordinates
  stay as they are. One Blender unit is 1 mm (Scene > Units > Unit Scale 0.001 shows true sizes) or 1 m
  with `units m`.
- **STL**: File > Import > STL; same axes as OBJ (Forward Y, Up Z), mm.
- **PLY**: File > Import > Stanford (.ply); vertex colours appear as a colour attribute.

![Blender render of an exported GLB](screenshots/export_blender_glb_import.png)

*The temporal bone cortex exported as GLB (`dicomproc export ... --tissues cortical_bone`), imported
in headless Blender with the default glTF importer and rendered with the Workbench engine.*

### 3MF for slicers

3MF stores units, so slicers import the model at the right size. Each tissue is an object with its colour;
the slicer centres the objects on the plate. Export only the tissues to print (e.g. `cortical_bone`),
smooth (10 iterations) and decimate (0.3-0.5) for manageable files, and check the watertight report.

## 16. Image and view export, figures

- **Screenshot** (`S`, `F12`, `screenshot [FILE [W H]]`): a PNG of the window as shown, in
  `screenshot.dir` (default `~/dicomview_screenshots`).
- **Export slice image** (File menu, `export.slice FILE.png`): the plane image.
- **Export view** (`Ctrl+Shift+E`, `export.view FILE ...`): the 3-D view or the plane image rendered
  offscreen at any size (tiled above the GPU limit), with annotations.
- **Figure builder** (in the Export view dialog, `export.figure`): multi-panel figures.

![Export view dialog](screenshots/viewexport_dialog.png)

*Export view dialog: format (PNG, TIFF, JPEG), size, transparent background, legend (corner, volumes),
font scale, scale bar, orientation cube or labels; the figure builder below.*

Options of `export.view`:

| Option | Meaning |
|---|---|
| `w=W h=H` | output size in pixels (e.g. 6000x4000 for print; rendered in tiles) |
| `view=3d\|plane` | the 3-D view or the plane image |
| `legend=tl\|tr\|bl\|br`, `volumes=1` | tissue legend in a corner, optionally with class volumes |
| `scalebar=1` | scale bar (plane images and the orthographic 3-D view) |
| `orient=1`, `cube=1` | orientation letters (plane) or orientation cube (3-D) |
| `transparent=1` | transparent background (PNG, TIFF) |
| `title=T`, `font=S` | title and font scale |
| `format=png\|jpg\|tiff`, `bits=16` | file format; 16-bit TIFF of gray plane images |

![Annotated 3-D view](screenshots/viewexport_annotated_3d.png)

*`export.view` of the orthographic 3-D view with legend, scale bar, orientation cube and title.*

![Transparent plane image](screenshots/viewexport_plane_legend_transparent.png)

*`export.view view=plane` of a chest CT slice (lung window) with legend, scale bar and orientation
letters on a transparent background.*

### Figure builder

Set rows and columns, a type per panel (`3d`, `axial`, `coronal`, `sagittal`, `oblique`; **at current
plane** takes the plane as it is), panel size and gap, the shared legend position, then **Preview** and
**Export figure**. **Save layout / Load layout** store the layout as JSON; `dicomproc figure --layout`
renders the same layout without the GUI.

![Figure builder](screenshots/viewexport_figure_builder.png)

*Figure builder with a 2 x 2 layout and its preview.*

![Figure output](screenshots/viewexport_figure_output.png)

*The exported figure: 3-D panel and three orthogonal planes with a shared legend, scale bars and
orientation labels.*

## 17. Preferences and key bindings

`P` (Tools > Preferences) opens the preferences: tissue colours (with a **Contrasting palette** button
that assigns maximally distinct colours), key bindings and settings. **Save** writes
`~/.config/dicomview/prefs.json`, on Windows `%APPDATA%\dicomview\prefs.json` (`--prefs FILE` or `DICOMVIEW_PREFS` choose another file, `--no-prefs`
ignores it); **Defaults** resets everything.

![Preferences: colours and keys](screenshots/prefs_colors_key_bindings.png)

*Preferences with the tissue colours and the key binding list.*

![Preferences: settings](screenshots/prefs_settings.png)

*The Settings section: lighting, plane steps, mouse sensitivity, slice defaults, meshing, volume
rendering and bone display defaults.*

To rebind a key, click the action in the list and press the new key (Esc cancels); `prefs.bind ACTION
KEYSPEC` does the same from a script (e.g. `prefs.bind ui_tissues Ctrl+T`).

![Rebinding](screenshots/prefs_key_rebinding.png)

*Waiting for the new key of "Rotate plane about U (+)".*

Default bindings:

| Key | Action | Key | Action |
|---|---|---|---|
| Numpad 8 / 2 | rotate plane about U | 1 to 6 | views anterior, posterior, left, right, superior, inferior |
| Numpad 4 / 6 | rotate plane about V | R | reset camera |
| Numpad 7 / 9 | roll plane | O | orthographic |
| Numpad + / - | move plane along normal | M | meshes on/off |
| arrows | move plane in-plane | V | display mode |
| Numpad 5 | reset plane | W | next CT window preset |
| Numpad 0 | next base orientation | G | slice display mode |
| Numpad . | flip kept side | L | legend |
| Numpad Enter | next clip mode | T | tissue panel |
| Numpad / and * | step sizes | P | preferences |
| Shift+B | bone outline | B | bounding box |
| Shift+E | edge-enhanced gray | I | plane image inset |
| Shift+I | isolation pick mode | H, F1 | help overlay |
| Ctrl+Z / Ctrl+Y | undo / redo label edit | backquote | console |
| Ctrl+E | export 3D model | S, F12 | screenshot |
| Ctrl+Shift+E | export view | Escape | close dialogs |
| Ctrl+O / Ctrl+S / Ctrl+Q | open / save project / quit | Ctrl+Shift+D | dump state JSON |

Important settings (`prefs.set KEY VALUE`): `background`, `light.*`, `plane.rot_step` (5 degrees),
`plane.trans_step` (2 mm), `mouse.*_sens`, `mouse.invert_*`, `slice.default_mode`, `clip.slab_mm`,
`clip.ghost_alpha`, `slice.blend_alpha`, `mesh.smooth_iters`, `mesh.decimate`, `mesh.max_triangles`,
`view.max_display_tris`, `tissue.auto_apply_ms`, `camera.fov`, `bone.*`, `volume.quality`,
`volume.opacity`, `screenshot.dir`.

## 18. Console, scripting, headless use and state dumps

Every action is a command of one registry; menus, keys, dialogs and scripts all call it.
[viewer_commands.md](viewer_commands.md) lists every command with its arguments and key.

- **Console**: backquote opens it; type a command (`help` lists them, `help NAME` explains one). Results
  and log lines appear above the input; the history is kept.

![Console](screenshots/layout_console.png)

*The command console after a few commands; each command is echoed with its result (`window.preset list`
answers that window presets are for CT studies).*

- **Command line**: `--cmd "CMD"` (repeatable), `--script FILE` (one command per line, `#` comments),
  `--repl` (commands from stdin).
- **Headless**: `--headless` renders offscreen in a hidden window (on Linux without a display it wraps
  itself in `xvfb-run`; `DICOMVIEW_NO_XVFB=1` prevents that). `--screenshot FILE` and `--dump-state FILE`
  run the commands, write the file and exit. `wait jobs` waits for background work (builds, Apply,
  isolation), `wait frames N` for N rendered frames.
- **State dump**: `state.dump [FILE]` (`Ctrl+Shift+D`, default file `$DICOMVIEW_STATE_FILE` or
  `/tmp/dicomview_state.json`, on Windows in the temporary folder) writes the complete viewer state as JSON: camera, plane, clip, slice,
  tissues with counts and ranges, project, volume rendering, tools, dialogs, counters. The GUI tests
  are written against it.
- The exit status is non-zero if any command or job failed.

```
dicomview --headless --size 1600x1000 out/lumbar \
    --cmd "plane.base sagittal" --cmd "clip.mode below" --cmd "slice.mode blend" \
    --cmd "export.view out/lumbar.png w=4000 h=2500 legend=tr cube=1" --dump-state out/state.json
```

The screenshots of this manual are produced this way by `tests/gui/make_manual_screenshots.sh`
([screenshots/README.md](screenshots/README.md)).

## 19. dicomproc

`dicomproc <command> --help` prints the options of each command; [cli_reference.md](cli_reference.md)
documents all of them with defaults and examples.

| Command | Purpose |
|---|---|
| `list DIR` | stacks of a study (no patient data) |
| `info FILE\|DIR` | header details, CT ranking (`--show-phi` adds identifiers on stdout) |
| `build DIR --out PRJ` | full pipeline to a project |
| `segment PRJ` | re-classify with a new configuration or preset |
| `mesh PRJ` | meshes from the labels |
| `export PRJ --out FILE` | 3-D model (GLB, glTF, OBJ, STL, PLY, 3MF) or label volume |
| `stats PRJ` | class volumes and channel means |
| `analyze PRJ` | tissue composition report (text or JSON) |
| `presets [NAME]` | presets, auto-selection rules, classes and references |
| `histogram PRJ --channel C` | histogram of a channel (optionally per class) |
| `roi PRJ X Y Z` | channel statistics in a sphere |
| `qc PRJ` | QC images with label overlays |
| `bench` | GPU/CPU kernel timings and the compute policy |
| `render --vol FILE --out IMG` | planes, oblique and curved reformats, montages, volume rendering |
| `figure PRJ --out IMG` | multi-panel figures |
| `isolate PRJ --seed X,Y,Z` | isolate one structure to a mask or model |
| `measure --vol FILE --landmarks JSON` | distances, angles, areas, cross-sections, ROI statistics |
| `probe --vol FILE --at X,Y,Z` | value at a point |
| `world --vol FILE --ijk I,J,K` | voxel index to LPS/RAS |
| `convert DIR --out DIR` | stacks to NIfTI or NRRD |

![CLI plane render](screenshots/cli_render_plane.png)

*`dicomproc render` of a chest CT plane in the lung window with labels, legend, scale bar and orientation
letters.*

![CLI volume render](screenshots/cli_render_volume.png)

*`dicomproc render --volume --tf ct_bone` of the temporal bone CT.*

![CLI figure](screenshots/cli_figure.png)

*`dicomproc figure` of the chest CT: 3-D panel (`ct_bone`) and three planes in the lung window.*

![CLI QC](screenshots/cli_qc_midsagittal.png)

*`dicomproc qc` mid-sagittal panel of the lumbar study (T2, T2 with labels, T1, STIR).*

## 20. Presets and thresholds

A preset is a tissue configuration (JSON, schema v2): channels with their roles, the normalization,
the classes with their ranges, priorities, colours, spatial hints, connectivity rules, notes,
support labels and references, and defaults for post-processing and display. Shipped presets:

| Preset | Modality | Region | Status |
|---|---|---|---|
| `ct_default` | CT | any | literature + local calibration |
| `mr_spine` | MR | lumbar spine | calibrated on a lumbar study |
| `mr_spine_cervicothoracic` | MR | cervical / thoracic spine | derived + local calibration |
| `mr_brain` | MR | brain / head | derived + local calibration |
| `mr_joint` | MR | joints / extremities | derived + local calibration |
| `mr_abdomen_pelvis` | MR | abdomen / pelvis | derived + local calibration |
| `mr_generic` | MR | any | derived + local calibration |

Automatic selection: CT studies use `ct_default`. MR studies are matched by BodyPartExamined keywords
(LSPINE, CSPINE, BRAIN, KNEE, PELVIS, ...), then by the series descriptions, then by the field of view
(180 mm or less: `mr_joint`, 350 mm or more: `mr_abdomen_pelvis`), otherwise `mr_generic`.
`dicomproc presets` prints the keyword table.

Every class range carries a **support label**:

- `direct`: the limit is a published value for that tissue and sequence;
- `derived`: computed from published relaxation times or HU with the signal equations;
- `convention`: a common radiological convention (e.g. window or HU bands);
- `local_calibration`: measured on the local studies.

The tables of all presets with their limits, labels and sources are in
[tissue_thresholds.md](tissue_thresholds.md); the citations in [references.md](references.md); the MR
signal research behind the spine ranges in
[research/mri_signal_research.md](research/mri_signal_research.md) and the threshold source survey in
[research/threshold_sources.md](research/threshold_sources.md).

### A custom preset

1. Start from a shipped preset: `dicomproc presets mr_joint --json > my_joint.json`.
2. Edit `id`, `label`, the class ranges (`null` = open end), colours, or add classes (unique `id`,
   priority decides overlaps).
3. Use it: `dicomproc build STUDY --out PRJ --preset my_joint.json`, `dicomproc segment PRJ --config
   my_joint.json`, `dicomview --preset my_joint.json STUDY`, or `config.load my_joint.json` in the viewer.
4. To make it selectable by id, put it in a directory and point `DV_PRESET_DIR` at it (files there take
   precedence over the shipped `config/presets` and the copies embedded in the binaries).

The viewer's **Save config...** writes the current (edited) configuration in the same format. All keys
are described in [config_schema.md](config_schema.md).

## 21. GPU and CPU

- **Processing** (resampling, denoising, bias correction, classification, marching cubes, the CT bone
  field) has a CUDA and a CPU implementation of every kernel with the same results. CUDA is used only
  when the build has it, a device is present, enough video memory is free and the policy says the GPU is
  faster for that problem size. `dicomproc bench` measures this and writes
  `~/.config/dicomviewer/compute_policy.json`, on Windows
  `%APPDATA%\dicomviewer\compute_policy.json` (`DV_POLICY_FILE`). `--no-gpu` forces the CPU, `--force-gpu`
  the GPU (tests).
- **CPU threads** use the performance cores by default (`--cores p|e|all`, `DV_CORES`, `--threads N`); with
  OpenMP the threads are pinned.
- **Rendering** uses OpenGL 3.3 (any vendor, also software renderers such as llvmpipe); the volume
  rendering has the CPU ray caster as fallback.
- macOS builds are CPU-only; the results are the same.

## 22. Privacy

- Project files (`project.json`, `tissues.json`, sidecars, provenance files, logs, QC images) store no
  patient identifying values: no names, IDs, birth dates, accession numbers, institutions, physicians,
  operators, stations or study dates. Sources are recorded by series description and stack id only.
- `dicomproc list` and `info` never print these values; `info --show-phi` prints them to stdout only,
  after a warning line, for checking a study on screen.
- The viewer shows no identifiers: the HUD, dialogs and window title show modality, preset, series
  descriptions and the path as you typed it (an alias directory is never resolved to its target).
  Screenshots and exported views therefore contain no identifiers either.
- 3-D model exports carry the scene name you give (default `dicomviewer`) and no patient data.
- In this repository, local studies are referenced only through alias directories
  (`local/data/<alias>`); the repository check `tools/check_policy.py` rejects text that contains
  identifiers of the local studies.

## 23. Testing

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DDV_TEST_DICOM_DIR=$PWD/local/data/mri_lumbar
cmake --build build -j16
ctest --test-dir build -E viewer_cli_gui          # unit, pipeline and CLI tests
ctest --test-dir build -L data                    # public test studies (needs testdata/)
ctest --test-dir build -R viewer_cli_gui          # GUI suites (Xvfb)
```

- Unit and pipeline tests cover DICOM decoding, geometry, normalization, classification, CT and MR
  bone, isolation, writers and readers of every format, rendering and the viewer core. Tests that need
  a missing study are skipped.
- The `data` label runs the pipeline on every public test study and compares with
  `tests/data_expectations.json`.
- `viewer_cli_gui` runs `tests/gui/run_all.sh`: the scripted viewer suite (`run_cli_tests.sh`, every
  command through the state dump) and the interactive suite (`run_gui_tests.sh`, real key and mouse
  events with xdotool on a private Xvfb display).
- `tests/gui/run_appimage.sh APPIMAGE TEST_VIEWER_CORE` runs the same two suites on a packaged AppImage.
- Public test data: `python3 tools/fetch_testdata.py` downloads the studies listed in
  `tools/testdata_items.json` into `testdata/<alias>` (`--list`, `--only ALIAS`, `--verify`).
- macOS: builds and CLI tests over SSH with `tools/mac_sync_build.sh` (section 2), GUI testing on the Mac
  console in [mac_testing.md](mac_testing.md).
- `python3 tools/check_policy.py` checks the text policy (ASCII in code, no identifiers);
  `tools/install_hooks.sh` installs it as a pre-commit hook.

## 24. Troubleshooting

| Problem | What to do |
|---|---|
| "no usable channel" / the study opens as a plain volume | The stacks have no role the preset needs (e.g. only localizers). Pick a stack in the series picker or use `--stack NAME=ID`; `dicomproc info DIR` shows the roles. |
| A stack is listed as not decodable | Its transfer syntax needs GDCM; build with `DV_WITH_GDCM=ON` and GDCM installed. |
| Wrong preset chosen | Use the preset combo in the tissue panel or `--preset NAME`; `dicomproc build -v` prints the reason. |
| MR ranges do not fit a study | Check the normalization QC in the build summary (`dicomproc analyze`); probe tissues (`dicomproc roi`) and adjust ranges in the range editor, then Apply. |
| Bone surface missing thin parts (CT) | Keep `--ct-bone local_halfmax`; lower `--ct-bone-floor` for very thin bone; check the noise floor message on noisy scans. |
| Volume rendering black or missing | Use the CPU ray caster (`volume.cpu 1`, `--cpu-volume`); very large volumes exceed the texture limit (`DICOMVIEW_MAX_TEX`). |
| Slow rendering with huge meshes | Lower `view.max_display_tris` or `mesh.max_triangles`; exports can still use `full=1`. |
| The viewer uses the integrated GPU | Run `tools/dicomview-nvidia.sh` or check `-v` output for GL_RENDERER. |
| Headless run hangs or fails without a display | Install Xvfb (`xvfb-run`); or set `DISPLAY` to a running X server. |
| A cached project is outdated | `--rebuild`, or delete `dicomview_cache/<study name>`. |
| Exported STL is not watertight | Clear the ROI crop, enable full-resolution re-extraction, use Fill holes, or export the bone field surface. |

## 25. Glossary

- **Box classifier**: a voxel belongs to the first class (by priority) whose range on every constrained
  channel contains the voxel's values.
- **Channel**: one image contrast on the reference grid (`T2`, `T1`, `STIR`, `HU`, `BONE`).
- **Erosion split**: separating touching structures by eroding, finding cores and growing them back.
- **Half-maximum**: the level half way between a structure's peak and its background; the position of an
  edge blurred by the scanner.
- **HU (Hounsfield unit)**: CT value scale, water 0, air -1000.
- **LPS / RAS**: patient coordinate frames; DICOM uses LPS (+x left, +y posterior, +z superior), NIfTI and
  most mesh tools RAS (+x right, +y anterior, +z superior).
- **MIP**: maximum intensity projection.
- **MPR**: multi-planar reformat, a cross-section of the volume in any orientation.
- **Normalization (MR)**: dividing intensities by the median of a reference tissue, so ranges are
  comparable between scanners.
- **Preset**: a tissue configuration for a modality and body region.
- **Project**: the directory with channels, labels, meshes and the manifest produced by a build.
- **Stack**: a geometrically consistent set of slices from one series.
- **Support label**: how a range limit is backed (direct, derived, convention, local calibration).
- **Transfer function**: the mapping from value to colour and opacity in volume rendering.
- **Watertight**: a closed surface without holes or non-manifold edges.
