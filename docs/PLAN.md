# dicomviewer -- MRI + CT viewer, tissue analysis and 3D export (implementation plan)

## Context

The existing viewer `<mriviewer>` (C++17/CUDA core `mricore`, CLI `mriproc`, GLFW + ImGui + OpenGL 3.3
viewer `mriview`, command registry with full GUI/CLI parity, headless screenshots, Xvfb/xdotool GUI
tests) works well, but only for MRI and only for the lumbar spine. Its 15 tissue classes and spatial
rules (canal, discs, vertebral bodies) are specific to the lumbar spine. It also has no cortical
bone class: cortex falls into a hidden `low_signal` class, so bone outlines are poor.

`<ctscans>` (Python) contains validated CT physics: a local half-maximum bone surface, noise
floors, the -400 HU air/skin boundary, a metal threshold above 3000 HU, scanner padding handling and
LPS orientation rules. It cites almost no literature.

Goal: a new, public, git-tracked program in `<repo>` (repo root there) that opens
CT or MRI DICOM from any body region. It shows tissue types interactively. CT and MRI thresholds are
editable, start from published defaults, and cite their sources. MRI bone and marrow are much
easier to see. The program exports industry-standard 3D models (one tissue or a set of tissues) and
images of the view with a tissue key. It builds and runs on Linux (with CUDA) and on the Intel iMac
(no CUDA). The old `./plan.md` is a basis and is superseded by this plan. This plan replaces
`<workspace>/plan.md`, and a copy is tracked as `dicomviewer/docs/PLAN.md`.

## Decisions confirmed with the user

- Names: binaries `dicomproc` (CLI) and `dicomview` (GUI); namespace `dicom`; library `dicomcore`;
  CMake options `DV_WITH_CUDA`, `DV_WITH_GDCM`, `DV_WITH_OPENMP`, `DV_BUILD_VIEWER`, `DV_BUILD_TESTS`.
- The UI stays C++ Dear ImGui (no Python UI). Python is used only for test and doc tooling.
- MRI tissue presets: a generic body-agnostic preset plus region presets (spine = existing lumbar
  logic, brain/head, joint/extremity, abdomen/pelvis). The preset is chosen automatically from
  BodyPartExamined, the series description and the FOV, and can be overridden in the GUI and CLI.
- MRI bone. Every one of these is a separate toggle:
  - (a) marrow and cortex classes;
  - (b) bone outline overlay on slices;
  - (c) smoothed bone surface field for meshing;
  - (d) edge-enhanced gray display.
- Volume rendering (ray casting) is added as a toggle next to the existing mesh+slice model. Display
  modes are Mesh | Volume | Hybrid. The renderer runs on any OpenGL 3.3 GPU, including the iMac's
  AMD card, and a multithreaded CPU ray caster covers the case with no GPU (headless and CLI).
- 3D export formats: GLB/glTF, OBJ+MTL, STL, PLY, 3MF. Export can be one tissue, a chosen set of
  tissues, or an isolated structure.
- Image export:
  - direct export of the current view;
  - high-resolution offscreen render;
  - legend/key;
  - scale bar and orientation labels/cube;
  - PNG, TIFF (16-bit for slices) and JPEG, with a transparent background option;
  - an optional multi-panel figure, built in a "View exporter" dialog seeded from the current view.
- Isolation tools: click-pick connected part (with an erosion split strength), crop box/ROI,
  manual paint/erase with undo, island cleanup and hole fill.
- One study is open at a time. There is no CT/MRI fusion.
- Test data: public datasets may be downloaded without a size limit. They go in
  `dicomviewer/testdata/` (git-ignored). A tracked `testdata/MANIFEST.md` and
  `tools/fetch_testdata.py` let anyone download them again exactly.
- Screenshots in the manual may use local studies, as long as no DICOM identifiers (name,
  ID, dates, institution, accession) appear in any image, file or text.
- Mac: portability checks on Linux, plus real builds and tests on an Intel Mac over SSH.

## Hard rules (applied every phase)

- Location: all work stays under `<repo>` (scratch files go in the session
  scratchpad). `<mriviewer>`, `<ctscans>`, `./ct` and `./mri` are read-only references.
- ASCII: code, comments, scripts, config and commit messages are pure 7-bit ASCII. Docs may also use
  the degree sign, delta and math symbols. They must never contain em dashes, smart quotes or the
  ellipsis character (use `--` and `...`). This is enforced by `tools/check_ascii.py` in the
  pre-commit hook and run by hand before every commit.
- Commit messages:
  - ASCII only and describe the change;
  - describe the change only: no tool names, no generated metadata;
  - no session IDs, no metadata, no Co-Authored-By, Signed-off-by or other trailers;
  - enforced by a `commit-msg` hook.
- Git: commit each major, independently tested milestone (see phases); push when its tests pass.
- No patient information in tracked files:
  - Raw DICOM, generated volumes, meshes and local data paths are git-ignored.
  - Data paths go through untracked `local/datasets.json` aliases (`ct_temporal_a`, `ct_iac_b`,
    `mri_lumbar`). Folder names of the local studies never appear in tracked files.
  - `tools/make_phi_denylist.py` builds an untracked list of every PatientName, ID, BirthDate,
    Accession, Institution, physician and station value in the local studies.
  - The pre-commit hook rejects any staged file, including PNG text chunks and JSON sidecars, that
    contains one of those values.
  - `project.json` and sidecars never store patient tags. The HUD and exports never show them.
- No warnings or disclaimers about medical advice anywhere in the program or docs.
- Cleanup: at the end of every round, stop all background agents, Xvfb, dicomview/dicomproc and
  ssh processes (`pgrep -u <user> -f 'Xvfb|dicomview|dicomproc'` must be empty).
- Docs: updated at the end of every round so they match the code.
- Subagents:
  - Cheaper models (sonnet/haiku) handle mechanical work: renames, data fetching, literature
    verification, screenshot generation, doc drafting.
  - Core algorithms are written or reviewed by the orchestrator.
  - Each subagent gets an explicit, complete acceptance checklist.
  - The orchestrator checks its output by building, running the tests and reading the diff. Partial
    or stubbed work is sent back.

## Architecture (reuse the base design)

Copy from `<mriviewer>`: `src/core`, `src/cli`, `src/viewer`, `tests`, `tools/check_ascii.sh` (ported
to Python), `install_hooks.sh`, `third_party` (ImGui 1.91.9, stb, cgltf) and `CMakeLists.txt`. Do not
copy the report, review, drnotes, out or physics primer. Then rename the files mechanically and
generalize them.

The pipeline from `project.cpp:build_project` is kept:

`scan_directory` -> modality decision -> `assemble_channels` -> `preprocess` (MR only: denoise,
N4) -> `normalize` (MR: reference-tissue ratio; CT: identity HU plus derived fields) -> `classify`
(CPU/CUDA) -> post-filters -> meshes -> project.

### Core changes (src/core)

1. Modality and channels:
   - `ScanResult.studyModality` and per-stack `is_ct()`/`is_mr()`, with a `--modality auto|mr|ct`
     override.
   - Replace the fixed T2/T1/STIR enum with up to `kMaxChannels = 4` named slots taken from config.
     Each slot has a name, units, a role and detection aliases.
   - CT channels are `HU` and `BONE` (the half-max field). MRI channels are drawn from T1, T2,
     STIR/FS, PD and FLAIR, with matching rules on description, TR, TE and TI. The rules
     generalize `channels.cpp:88-105`.
   - The GPU class-row layout (`ClassRowGpu`) and `row_match` change to 4 slots.
2. Signed ranges:
   - Remove the "hi < 0 means open" sentinel in `tissue.h:26`, `classify.cpp:37`, `spatial.cpp:183`,
     `tissue.cpp:149`, `cmds.cpp:793` and `ui.cpp:404`, and use explicit open flags instead.
   - Fix the negative-index body-mask histogram (`normalize.cpp:54`).
   - Remove every `max(0, ...)` clamp from shared code paths.
3. Config schema v2 (JSON, embedded fallbacks):
   - Top-level fields: `modality`, `region`, `channels[]` (name/units/aliases), `normalization`
     (MR reference tissue: muscle | white_matter | percentile), `classes[]` and `refs[]`.
   - Class fields: `color`, `opacity`, `priority`, `enabled`, `ranges`, `spatial`, `mesh_field`,
     `mesh_iso`, `refs` and `notes`.
   - Presets live in `config/presets/`: `ct_default.json`, `mr_generic.json`, `mr_spine.json` (the
     current lumbar classes and rules), `mr_brain.json`, `mr_joint.json` and
     `mr_abdomen_pelvis.json`.
   - An auto-select table maps BodyPartExamined, description keywords and FOV to a preset.
   - Users can save and load their own configs.
4. DICOM robustness (`dicom.cpp`, `series.cpp`, `codec*.cpp`):
   - Enhanced multi-frame CT/MR with per-frame functional groups.
   - A native RLE decoder; baseline 8-bit JPEG via stb; JPEG 2000 and JPEG-LS via optional GDCM.
   - PixelPaddingValue and values at or below -2000 are mapped to -1024 with a pad mask.
   - Signed and unsigned pixels, and the rescale slope and intercept.
   - Gantry tilt: detected and corrected by shear resampling.
   - Irregular slice spacing: resampled to a uniform grid.
   - Series with mixed geometry are split into stacks.
   - Filtered out: localizers (including MR "3-Pl Loc" tagged OTHER), secondary captures,
     dose/PR/KO/SR objects, DICOMDIR and non-DICOM files.
   - CT stack ranking: slices, coverage, isotropy, axial preferred, no scout or dose series.
   - Large volumes: an automatic `--max-voxels` downsample based on available RAM, and int16
     storage of the HU channel.
5. CT (`ct.h/.cpp` and CUDA kernels):
   - Ported from `ctscans/ctpipe/iso.py:45-90,296-318`.
   - HU body mask: above -400 HU, closing, hole fill, largest component.
   - Local half-maximum bone field with a noise-adaptive floor (soft-tissue mean + 4 x noise SD).
   - Separable slab filters with a halo, on CPU and CUDA.
   - The bone mesh is the zero level of the field.
   - Self-test: the plate phantom from `ctscans iso.py:112-139`.
   - CT analysis covers volumes, HU statistics, cortical-like/cancellous-like fractions and noise.
6. MRI bone (`mrbone.cpp`), all toggles stored in config/prefs:
   - (a) Marrow is the fat-like signal (T1-bright, STIR/FS-dark) in components enclosed by a
     low-signal rim and not connected to the subcutaneous fat layer next to the body boundary.
   - (a) Cortex is low-signal voxels in a configurable shell (default 1-4 mm) outside the marrow.
   - (a) The spine preset reuses the vertebral-body masks.
   - (b) The bone outline overlay is drawn in the slice shader from the marrow+cortex mask (color
     and width are prefs).
   - (c) The bone field is the Gaussian-smoothed marrow+cortex indicator, meshed at 0.5 (smooth,
     not voxel-stepped).
   - (d) Edge enhancement is an unsharp/gradient blend in the gray shader, with adjustable strength.
7. Generic MRI normalization:
   - The reference tissue comes from the preset: muscle (existing finder, without the
     prone-posterior assumption when the region is not spine) or white matter (WhiteStripe-style)
     for brain.
   - A robust percentile fallback is used when no reference is found, and is reported in QC.
8. Isolation (`isolate.cpp`, CPU+CUDA where it helps):
   - Connected component from a seed, with an optional erosion split radius.
   - Crop box/ROI applied to classify, display and export.
   - A paint/erase edit layer (`labels_edit.nii.gz` plus an undo stack).
   - Island removal (min mm³ per class) and hole fill.
9. Export (`mesh_io.cpp` plus new writers):
   - GLB: generalize the scene name and keep meters and Y-up per the glTF spec.
   - OBJ+MTL, PLY with vertex colors, and per-tissue or merged STL.
   - New 3MF writer: zip store via a minimal in-house writer, colors, mm units.
   - Options: units mm/m, frame RAS/LPS, full-resolution re-extraction, smoothing, decimation and a
     watertight report.
   - A sidecar JSON records provenance and contains no patient data.
   - Image writers: PNG (stb), JPEG (stb) and a new minimal baseline TIFF writer (8/16-bit, deflate
     via zlib).
10. Volume rendering: shared transfer-function code used by:
    - the GLSL ray marcher in the viewer (3D textures; label TF and intensity TF; clip and ROI
      aware; jitter; early exit);
    - a multithreaded CPU ray caster used by `dicomproc render --volume` and by headless/no-GL
      runs.

### CLI (`dicomproc`)

All existing subcommands are kept: list, info, convert, build, segment, mesh, export, stats,
histogram, roi, qc, bench, render, measure, probe, world and help. Changes:

- Every subcommand becomes modality-aware.
- `list` and `info` show modality and CT/MR tags. They never print patient tags unless the user
  passes `--show-phi`.
- `build` gains `--modality`, `--preset`, `--stack`, `--ct-bone local_halfmax|global|off` and the
  bone parameters, `--mr-bone a,b,c,d` and `--max-voxels`.
- New subcommands:
  - `analyze`: tissue composition as text or JSON;
  - `isolate`: seed, ROI and islands;
  - `presets`: list or show presets with references;
  - `figure`: multi-panel image export.
- `render` gains window presets, `--volume`, legend, scale bar, orientation, size and format
  options.

### Viewer (`dicomview`)

- A modality badge. Gray sources are named from config. The probe shows HU for CT. CT window
  presets (soft tissue, bone, lung, brain, subdural, stroke, temporal bone, liver, mediastinum,
  metal, full), each with a cited source.
- Tissue panel range editor:
  - signed ranges in HU for CT, reference-tissue ratios for MR;
  - a histogram on the true value axis;
  - each class shows its default, its literature references and a "Reset to default" button;
  - preset switcher.
- Toggles: the MRI bone features, volume rendering mode and its quality, and the CT bone method.
- Isolation UI: a pick mode, an ROI box gizmo with numeric fields, a paint/erase brush on slices
  with an undo/redo stack, and island cleanup.
- Export dialogs:
  - 3D export: pick tissues or the isolated structure; format; options.
  - View exporter: current view or offscreen size; legend corner and font scale; scale bar;
    orientation; background; format; optional multi-panel grid seeded from the current
    plane/camera with per-panel type (3D, axial, coronal, sagittal, oblique).
- Every new action is a registry command (`series.*`, `window.preset`, `bone.*`, `volume.*`,
  `isolate.*`, `roi.*`, `paint.*`, `export.model`, `export.view`, `export.figure`, `preset.*`).
  `state.dump` gains all the new state.

### Build and Mac portability

- CUDA is auto-off on APPLE. OpenMP and GDCM are optional.
- OpenGL 3.3 core with forward-compat. GLSL 150 on Apple: every new shader is written in the
  shared subset, with a `#version` prefix injected at runtime.
- `-march` is only set on non-Apple x86-64. Linux-only code stays behind `#ifdef __linux__`.
- The test-data path is configurable (no hard-coded absolute paths).
- Linux CI-style matrix: gcc+CUDA, gcc CPU-only, and clang CPU-only with `-Werror=deprecated`
  for the Mac-like settings.
- `tools/mac_sync_build.sh` rsyncs the tracked tree to the iMac and runs cmake/ctest over SSH.
- `tools/mac_gui_test.sh` is run at the iMac console as the final step.

## Literature-sourced defaults

A research subagent gathers sources for every default threshold, window preset and MRI signal ratio
and verifies each one through the PubMed tools and the primary sources. Each source is recorded with
authors, year, title, journal and DOI/PMID in `docs/references.md`, and every class and preset
carries a `refs` list. The baseline sources to verify and extend:

- CT:
  - Hounsfield 1973 (HU definition);
  - Mitsiopoulos 1998 and Aubrey 2014 (adipose -190..-30, muscle -29..150 HU);
  - Kvist 1988;
  - Gevenois 1996 (lung and emphysema below -950);
  - Pickhardt 2013 and Schreiber 2011 (trabecular bone HU);
  - cortical bone and metal/streak literature;
  - standard window settings;
  - Belden 2003 (thin-bone partial volume, from ctscans);
  - the half-maximum edge principle (Prevrhal 1999 / Hangartner 2007 on CT edge and thickness
    measurement).
- MRI:
  - the 17 references already in `<mriviewer>/docs/tissue_signal_research.md`;
  - brain relaxometry (Wansapura 1999, Stanisz 2005);
  - WhiteStripe (Shinohara 2014);
  - marrow, cortex and cartilage signal at 1.5/3 T.

Defaults that come from local calibration rather than literature are labelled as such.

## Phases (each ends with: build, tests, docs updated, ASCII + PHI check, local commit)

0. **Scaffold and safety:**
   - Copy and rename the tree; `git init` in `dicomviewer`; hooks (ASCII, commit-msg, PHI
     denylist); `.gitignore`; `local/` aliases; `docs/PLAN.md`.
   - Get a Linux gcc+CUDA build and a clang CPU-only build passing the existing tests.
   - Record an MRI regression baseline (label counts and volumes from `<mriviewer>`).
   - Start the first Mac build, which shows whether brew needs fixing.
   - Start a background subagent that picks datasets, writes `testdata/MANIFEST.md` and
     `tools/fetch_testdata.py` (source URL, license, DOI, size, checksum, region, modality) and
     downloads them.
   - Target coverage: CT head non-contrast, CT chest/lung, CT abdomen/pelvis with contrast, CT
     extremity, CT with metal implant, whole-body CT, enhanced multi-frame CT and MR, a JPEG 2000
     study, MR brain multi-sequence, MR knee/joint, MR abdomen/pelvis (Dixon if available), MR
     cervical/thoracic spine.
1. **Core generalization:** modality, named channels, signed ranges, schema v2 and presets, and
   preset auto-selection. MRI regression must match the baseline.
2. **DICOM robustness:** multi-frame, RLE, JPEG, GDCM, padding, tilt, irregular spacing, filtering
   and stack ranking. `dicomproc list/info` must work on every downloaded study.
3. **CT pipeline:** HU body mask, half-max bone field (CPU+CUDA, plate phantom), CT classes, field
   meshing and CT analysis.
4. **MRI generalization and bone features (a)-(d):** region presets and reference tissues, tested
   on the lumbar spine, brain, joint and abdomen.
5. **Literature defaults:** finalize the references, presets and window presets, and write
   `docs/tissue_thresholds.md` (a table of every default with its sources).
6. **Viewer core:** modality UI, window presets, range editor with refs and reset, MRI bone toggles,
   and volume rendering (GL plus CPU fallback).
7. **Isolation tools and exports:** pick, ROI, paint/undo, islands; GLB/OBJ/STL/PLY/3MF; view
   exporter, offscreen high-res, legend, scale bar, orientation, PNG/TIFF/JPEG; multi-panel.
   CLI parity for all of these.
8. **Testing:**
   - Unit tests and synthetic phantoms (HU decode, signed ranges, modality, half-max plate,
     MRI marrow/cortex phantom, CC/ROI/paint, each exporter round-trip, TIFF/3MF validity).
   - CLI suite over every dataset.
   - GUI suites (Xvfb + xdotool) for CT and MR.
   - CPU vs CUDA label comparison.
   - Clang CPU-only build.
   - Mac CLI tests over SSH.
   - Exported meshes imported into Blender headless, if Blender is available, otherwise validated
     with cgltf and an in-house parser.
9. **Documentation:**
   - README (overview, build Linux/Mac, quick start).
   - `docs/manual.md`, with a screenshot for every feature, generated by
     `tests/gui/make_manual_screenshots.sh` and checked against the PHI denylist.
   - `docs/cli_reference.md`, `docs/parity_matrix.md`, `docs/tissue_thresholds.md`,
     `docs/references.md`, `docs/ct_method.md`, `docs/mri_bone.md`, `docs/architecture.md`,
     `docs/mac_build.md` and `testdata/MANIFEST.md`.
   - Final audit against this plan.
10. **Mac GUI (last step):** give the user a heads-up to log in as <user>, run
    `tools/mac_gui_test.sh`, read the report and screenshots back over SSH, fix any issues and
    commit.

## Verification (definition of done)

- `cmake` + `ctest` pass for gcc+CUDA, gcc CPU-only and clang CPU-only on Linux, and for the clang
  build on the iMac.
- `dicomproc build` succeeds on both local CTs, the local MRI and every downloaded study. The preset
  is auto-selected correctly. Label statistics are plausible and match the per-dataset expectations
  in `tests/data_expectations.json`.
- The MRI lumbar results do not regress against the baseline. CPU and CUDA label volumes agree
  within the documented tolerance.
- GUI tests (scripted, headless, and a real window via xdotool) cover every menu, key, panel,
  dialog, toggle and export for CT and MR. `state.dump` assertions pass.
- Exported GLB/OBJ/STL/PLY/3MF files re-import with correct names, colors, units and triangle
  counts. Images have the requested size and format, with legend, scale bar and orientation
  visible.
- Every default threshold and preset has a reference in `docs/references.md`.
- `tools/check_ascii.py` and the PHI denylist scan pass on the whole tracked tree. The git log is
  ASCII and free of AI references and trailers. Nothing is pushed.
- No leftover processes; all agents are stopped.

## Status

State of every plan item at the end of the documentation phase. "Docs" names where the feature is
described; the user manual is [manual.md](manual.md), the CLI reference [cli_reference.md](cli_reference.md),
the viewer command reference [viewer_commands.md](viewer_commands.md) and the feature / test matrix
[parity_matrix.md](parity_matrix.md).

### Core

| Item | Implemented in | Docs |
|---|---|---|
| 1. Modality, named channels (4 slots), 4-slot GPU rows | `modality.*`, `tissue.*`, `channels.cpp`, `gpu_kernels.*` | [architecture.md](architecture.md), [config_schema.md](config_schema.md) |
| 2. Signed ranges, open flags, no clamps | `tissue.*`, `classify.cpp`, `spatial.*`, `normalize.cpp`, viewer range editor | [config_schema.md](config_schema.md#ranges-and-open-ends) |
| 3. Config schema v2, presets, auto-selection, user configs | `tissue.*`, `config/presets/*.json` (embedded at build time) | [config_schema.md](config_schema.md), [tissue_thresholds.md](tissue_thresholds.md), manual section 20 |
| 4. DICOM robustness (multi-frame, RLE, JPEG, GDCM, padding, tilt, irregular spacing, filtering, CT ranking) | `dicom*`, `codec*`, `jpeg_*`, `rle.*`, `series.*`, `stack_load.*` | [dicom_support.md](dicom_support.md) |
| 4. Large volumes: memory budget and block averaging | `stack_load.cpp` (`LoadOptions::maxVoxels`, `suggest_max_voxels`) | [dicom_support.md](dicom_support.md#large-volumes) |
| 5. CT: HU body mask, local half-maximum bone field (CPU + CUDA, noise floor), field meshes, plate phantom, CT analysis | `normalize.cpp`, `ct_bone.*`, `ct_bone_gpu.cu`, `bone_pipeline.*`, `analyze.*` | [ct_method.md](ct_method.md), manual section 13 |
| 6. MRI bone (a) classes, (b) outline, (c) bone field, (d) edge enhancement, separate toggles | `mr_bone.*`, `bone_pipeline.*`, viewer `tools.cpp`, `gfx.cpp` | [mri_bone.md](mri_bone.md), manual section 12 |
| 7. Generic MRI normalization (muscle, white matter, percentile fallback, QC) | `normalize.cpp` | [config_schema.md](config_schema.md#normalization), [tissue_thresholds.md](tissue_thresholds.md#normalization) |
| 8. Isolation: seed component with erosion split, ROI, paint/erase layer with undo, islands, holes | `isolate.*`, `vol_morph.*`, `project_tools.*`, viewer `tools.cpp` (CPU only; deterministic and below 1 s on 512 x 512 x 400) | [isolation.md](isolation.md), manual section 14 |
| 9. Export GLB/glTF, OBJ+MTL, STL (per item / merged), PLY, 3MF, units, frames, smoothing, decimation, topology report, provenance sidecar; PNG/JPEG/TIFF writers | `model_export.*`, `mesh_io.cpp`, `image_io.*` | [export_formats.md](export_formats.md), [image_export.md](image_export.md), manual sections 15-16 |
| 10. Volume rendering: GLSL ray marcher and multithreaded CPU ray caster with shared transfer functions | viewer `volren.cpp`, `volume_render.*` | [image_export.md](image_export.md#volume-rendering-volume_renderh), manual section 10 |

### CLI, viewer, build

| Item | Implemented in | Docs |
|---|---|---|
| All subcommands kept and modality-aware; `list` / `info` without patient tags unless `--show-phi` | `src/cli/` | [cli_reference.md](cli_reference.md) |
| `build`: `--modality`, `--preset`, `--stack`, `--ct-bone*`, MRI bone options | `cmd_build.cpp` (the planned `--mr-bone a,b,c,d` became `--mr-bone-classes`, `--mr-bone-field`, `--mr-bone-param`) | [cli_reference.md](cli_reference.md#4-processing-build-segment-mesh-export) |
| New subcommands `analyze`, `isolate`, `presets`, `figure`; `render` window presets, `--volume`, legend, scale bar, orientation, size, format | `cmd_analyze.cpp`, `cmd_isolate.cpp`, `cmd_presets.cpp`, `cmd_figure.cpp`, `cmd_render.cpp` | [cli_reference.md](cli_reference.md) |
| Viewer: modality badge, gray sources from config, HU probe, 11 CT window presets with sources | `ui.cpp`, `tools.cpp`, `window_presets.*` | manual section 9 |
| Range editor: signed ranges, histogram, per-class default, support label, notes, references, "Reset to default", preset switcher | `ui.cpp`, `model.cpp` (`tissue.reset NAME`, `config.preset`) | manual section 11 |
| Toggles: MRI bone features, display mode, volume mode and quality; CT bone method as build option | `ui_tools.cpp`, `volren.cpp`, `tools.cpp` | manual sections 10, 12, 13 |
| Isolation UI, ROI fields, paint brush with undo/redo, cleanup | `ui_tools.cpp`, `tools.cpp` | manual section 14 |
| 3D export dialog, view exporter with figure builder | `ui_tools.cpp`, `export.cpp` | manual sections 15-16 |
| Every action a registry command, all state in `state.dump` (the planned `preset.*` commands are `config.preset` and `tissue.reset`) | `cmds.cpp` and extensions | [viewer_commands.md](viewer_commands.md) |
| CUDA off on Apple, optional OpenMP / GDCM, GLSL 150 subset, `-march` only on non-Apple x86-64, configurable test data paths | `CMakeLists.txt`, `tests/CMakeLists.txt`, viewer shaders | manual section 2 |
| `tools/mac_sync_build.sh` (rsync, build, ctest over SSH) | `tools/` | manual section 2 |

### Literature defaults, phases, verification

- Literature defaults: every class range, window preset and normalization reference carries `refs` and
  a support label (direct, derived, convention, local_calibration); sources in
  [references.md](references.md) (generated from `docs/research/threshold_sources.json`), tables in
  [tissue_thresholds.md](tissue_thresholds.md), the MR signal model in
  [research/mri_signal_research.md](research/mri_signal_research.md).
- Phases 0-7: done (see the tables above). Phase 8 (testing): unit and phantom tests, the `data` label
  over every public and local study, the CLI and GUI suites (`viewer_cli_gui`), CPU / CUDA label
  baselines (`presets_lumbar_{gpu,cpu}`, `presets_lumbar_bone_{gpu,cpu}`), Blender re-import of every
  model format (`writers_model_blender`), Mac builds and tests over SSH with `tools/mac_sync_build.sh`.
  Phase 9 (documentation): README, [manual.md](manual.md) with screenshots generated by
  `tests/gui/make_manual_screenshots.sh` ([screenshots/README.md](screenshots/README.md)), the CLI reference,
  parity matrix, thresholds, references, CT and MRI bone methods, architecture and
  `testdata/MANIFEST.md`.
- The text policy check is `tools/check_policy.py` (ASCII and denylist scan; it replaces the planned
  `tools/check_ascii.py`), installed as a hook by `tools/install_hooks.sh`.

### Not done or changed

- `docs/mac_build.md` was not written; building on macOS is section 2 of [manual.md](manual.md), and
  testing on macOS (suites, Accessibility permission, results, limitations) is
  [mac_testing.md](mac_testing.md).
- Phase 10 (Mac GUI): `tools/mac_gui_test.sh` runs from Linux over SSH against the logged-in iMac desktop
  (sync, build, `tests/gui/run_cli_tests.sh` and `tests/gui/run_gui_tests_mac.sh` with real windows and
  real keyboard / mouse input) and copies the logs and screenshots back; results in
  [mac_testing.md](mac_testing.md).
- CI: `.github/workflows/build.yml` builds, tests and packages Linux, macOS (Intel and Apple silicon) and
  Windows ([building.md](building.md)). The clang CPU-only build is manual (`-DDV_WITH_CUDA=OFF`, `CXX=clang++`).
- Isolation runs on the CPU only (fast enough: 0.3-0.5 s for a 38.7 M voxel component).
- The `isolate_speed` unit test has a 1 s limit on an idle host (best of three runs, run serially by
  ctest); the limit scales with the 1-minute load average above a quarter of the cores, so a busy
  shared machine does not fail it.

### Known limitations

- MR breast: fat is not nulled on the available DCE study (failed or incomplete fat suppression), so
  fat and glandular tissue overlap; `mr_breast_01` is QC FLAGGED and 90 % of the body stays unlabelled.
- MR abdomen: multi-breath-hold stacks are not registered to each other; differing coverage leaves
  large unlabelled fractions (`mr_abd_dixon_01` 73 %).
- MR cervical and thoracic spine: red (haematopoietic) marrow is not detected by the MRI bone module, and
  structures outside the preset classes (lung, heart, mediastinum) stay unlabelled; the QC of
  `mr_cspine_01` and `mr_tspine_01` is FLAGGED.
- MR prostate: no usable muscle reference, the normalization falls back to percentiles (QC FLAGGED).
- MRI bone on thick slices (knee 6 mm, shoulder and brain 4-5 mm): the cortex shell is one slice thick
  across slices; shoulder and brain give too little marrow and the detection is not used there. The bone
  field lies about one detection voxel outside the endosteal surface.
- CT bone: plates thinner than about twice the blur SD are over-sized; on noisy scans the noise floor
  raises the threshold above trabecular bone (temporal bone CT: 432 HU); the background is clipped at
  100 HU next to contrast-filled vessels.
- Viewer: hybrid compositing with the CPU ray caster is not depth-correct (the volume image is blended
  over the surfaces without a depth test); only the GPU path merges by depth.
- Viewer: one study at a time, no CT/MR fusion (by design).
- Software rendering (llvmpipe) of large meshes is slow (a few frames per second for 2.5 M triangles).

Validation numbers per study are in [validation_data.md](validation_data.md).
