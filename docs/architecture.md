# Architecture

DICOMvisualizer turns a DICOM study (MR or CT) into a *project*: resampled channels, normalized
channels, a tissue label volume, per-tissue meshes and exports. Two programs share one core
library:

- `dicomproc` - command-line processing (`list`, `info`, `build`, `segment`, `mesh`, `export`, `stats`,
  `analyze`, `presets`, `histogram`, `roi`, `qc`, `bench`, `render`, `figure`, `isolate`, `measure`, `probe`,
  `world`, `convert`); reference: [cli_reference.md](cli_reference.md).
- `dicomview` - OpenGL 3.3 viewer: opens DICOM studies (building a cached project in a
  background thread, one cache per study in `<parent>/dicomview_cache/<study name>`), projects,
  NIfTI/NRRD volumes and meshes; scriptable through a command registry (`--cmd`, `--script`,
  `--repl`, `state.dump`; [viewer_commands.md](viewer_commands.md)). User manual: [manual.md](manual.md).

Both are C++17. CUDA (optional) accelerates resampling, denoising, classification and
marching cubes; every kernel has a CPU path with the same result (`ComputePolicy` decides,
`--no-gpu` forces the CPU). GDCM is optional (JPEG 2000 and other codecs).

## Pipeline

```
scan_directory            series.cpp   headers only, parallel; group by SeriesInstanceUID,
      |                                split into geometrically consistent stacks
stack roles               modality.cpp T1/T1C/T1FS/T2/T2FS/PD/PDFS/FLAIR/STIR/CT/OTHER;
      |                                excluded: LOCALIZER, CALIBRATION, DWI, ADC, TRACE,
      |                                SECONDARY, dose reports, tiny stacks
modality + preset         modality.cpp CT if CT voxels dominate; preset from --config,
      |  (resolve_study_config,        --preset, or the keyword / field-of-view table
      |   project.cpp)                 (docs/config_schema.md)
assemble_channels         channels.cpp config slot c <- best stack whose role is in
      |                                channels[c].accept (priority order); CT: best CT
      |                                stack; --stack NAME=ID forces; resampled (world
      |                                space) onto the reference channel's grid
preprocess_channels       channels.cpp MR: edge-preserving denoise + N4-style bias
      |                                correction; CT: nothing (denoise only with --ct-denoise)
normalize_channels        normalize.cpp body mask, then by method:
      |                                muscle_ratio | reference_tissue (muscle, white_matter,
      |                                percentile, fallback to percentile) | ct_hu (identity)
bone (bone_pipeline.cpp)  ct_bone.cpp  CT: local half-maximum field -> BONE channel (GPU/CPU
      |                   mr_bone.cpp  per compute policy, z slabs); MR: marrow / cortex
      |                                detection on a ~1 mm grid -> bone_mask, field_BONE,
      |                                bone spatial hints (docs/ct_method.md, mri_bone.md)
classify                  classify.cpp range (box) classifier with priorities, spatial hint
      |                   spatial.cpp  masks (spine anatomy only for spine presets, body mask
      |                   gpu_kernels  for all), morphology, majority filter, small components,
      |                                field band / fallback (CT bone), MR bone class override
extract_all_meshes        mesh.cpp     marching cubes per class (label, or the level of a
      |                                field: mesh_field), Taubin smoothing, decimation
      |
save (project dir)        project.cpp  NIfTI volumes, project.json, tissues.json, meshes
```

`build_project` (project.cpp) runs the whole chain; `dicomproc segment` and the viewer's
`tissue.apply` re-run `classify` (and meshing) on a loaded project with an edited
configuration.

## Channels

`kNumChannels = 4` named slots (`tissue.h`). The tissue configuration lists the channels of
a preset (name, units, display range, accepted roles); `MultiChannel` (segment.h) holds per
slot the raw resampled volume `ch[c]`, the normalized volume `norm[c]`, `has[c]`, `name[c]`,
`units[c]` and the study `modality`. Class ranges are stored per *configuration* slot and are
mapped to data slots by channel name (`class_slot_map`, `class_in_mc_slots`), so a
configuration can be applied to a project whose channel order differs. Missing data (outside a
stack's coverage) is NaN and leaves the channel unconstrained.

Values are signed throughout: normalized MR values are ratios to a reference tissue
(`x muscle`, `x white matter`), CT values are HU. Open range ends are +-1e30 in the core
(JSON `null`), +-3e38 inside the GPU rows. The viewer uploads gray textures as R16 with a
per-volume offset (`uVmin`) so negative HU are represented exactly.

## Modules

| file | role |
|------|------|
| `src/core/dicom.*`, `dicom_dict.*`, `dicom_filter.*` | DICOM parsing, tag dictionary, SOP class / image filter |
| `src/core/codec*`, `jpeg_lossless.*`, `jpeg_baseline.*`, `rle.*` | pixel decoding (built-in lossless JPEG, baseline JPEG, RLE; GDCM fallback in `codec_gdcm.cpp`) |
| `src/core/series.*`, `stack_load.*` | directory scan, stacks, `load_stack` (multi-frame, tilt, irregular spacing) |
| `src/core/volume.*`, `vec.*` | volumes, affines, NIfTI / NRRD I/O |
| `src/core/platform.*` | operating system layer: paths, directories, home / configuration / temporary folders, memory, program start on Linux, macOS and Windows |
| `src/core/cpu_affinity.*` | P-core / E-core detection, thread pinning, thread pool (`--cores`, `DV_CORES`) |
| `src/core/json.*`, `minijson.*` | JSON reader / writer |
| `src/core/modality.*` | stack roles, CT stack choice, study modality, preset auto-selection |
| `src/core/tissue.*` | tissue configuration (schema v1/v2), presets (disk + embedded) |
| `src/core/channels.cpp` | channel assembly, resampling, MR preprocessing |
| `src/core/normalize.cpp` | body masks (MR Otsu, CT HU threshold), normalization methods, QC report |
| `src/core/spatial.*` | spatial hint masks (body; spine canal/disc/vertebra/column for spine presets) |
| `src/core/ct_bone.*`, `mr_bone.*`, `bone_pipeline.*` | CT bone field, MRI bone detection, their pipeline settings, results and field meshes |
| `src/core/compute_policy.*` | per-kernel GPU / CPU choice (`dicomproc bench`) |
| `src/core/classify.cpp`, `gpu_kernels.*` | range classifier (CPU and CUDA), statistics, histograms |
| `src/core/mesh*.cpp` | marching cubes, smoothing, decimation, GLB/PLY/OBJ/STL I/O |
| `src/core/model_export.*` | 3D model export (GLB, glTF, OBJ+MTL, STL, PLY, 3MF), topology report, provenance sidecar, readers ([export_formats.md](export_formats.md)) |
| `src/core/isolate.*`, `vol_morph.*` | seed component with erosion split, ROI box, islands, holes, EDT and morphology ([isolation.md](isolation.md)) |
| `src/core/image_io.*`, `annotate.*`, `volume_render.*`, `font_embedded.*` | PNG/JPEG/TIFF output, legends, scale bars, orientation labels and cube, CPU volume rendering ([image_export.md](image_export.md)) |
| `src/core/project.*` | build/load/save projects, `project.json` |
| `src/core/analyze.*` | tissue composition report of a project (`dicomproc analyze`) |
| `src/core/render.*`, `measure.*` | figure rendering and measurements for `dicomproc render/measure` |
| `src/core/window_presets.*` | CT window presets (reference table of `threshold_sources.json` keys; hook for config presets) |
| `src/core/project_tools.*` | label edit layer file, bone field files and meshes, isolation pipeline, 3D export items (viewer + CLI) |
| `src/core/figure.*` | figure layouts (JSON / key=value), legends, CPU figure renderer for `dicomproc figure` / `render --volume` |
| `src/cli/` | `dicomproc` subcommands (one registrar per file; `cli_project.*` shared by export / isolate / figure) |
| `src/viewer/` | `dicomview`: app state (`app.h`), data/jobs (`model.cpp`), commands and state JSON (`cmds.cpp`), rendering (`gfx.cpp`), ImGui panels (`ui.cpp`), navigation, preferences; display modes and the GLSL ray marcher / CPU fallback (`volren.cpp`), window presets, bone display, ROI, isolation, paint and cleanup (`tools.cpp`), model / view / figure export (`export.cpp`), menus and tool windows (`ui_tools.cpp`); command reference: `docs/viewer_commands.md` |
| `config/presets/*.json` | presets; CMake embeds every file into `presets_embedded.h` (re-run `cmake` after editing) |
| `tools/make_references.py` | `docs/references.md` and preset `refs` from `docs/research/threshold_sources.json` |

## Project directory

```
project.json          manifest v2: modality (+reason), preset (+reason), channel_order,
                      channel_units, channels (source stacks), grid, files, timings,
                      qc (normalization report), class_stats, bone, fields, meshes,
                      options, log
tissues.json          the tissue configuration used (schema v2)
ch_<NAME>.nii.gz      raw resampled channel per present channel (e.g. ch_T2, ch_HU)
norm_<NAME>.nii.gz    normalized channel (MR: ratio, CT: HU)
ch_BONE.nii.gz        CT bone field (HU above the local half-maximum threshold; also norm_BONE)
bone_mask.nii.gz      MR bone detection (uint8: 1 marrow, 2 marrow space, 3 cortex)
field_BONE.nii.gz     MR bone field (smooth bone envelope, surface 0.5)
labels.nii.gz         uint8 label volume (class ids)
labels_lut.txt        id -> name, color
model.glb/.ply/.obj   all tissue meshes (+ model.mtl)
stl/, ply/            one mesh file per tissue (exports)
labels_edit.nii.gz    optional: paint / erase / cleanup edit layer (uint16, label + 1 where edited)
                      + labels_edit.nii.gz.json sidecar; applied on top of labels.nii.gz on load
field_<NAME>.nii.gz   optional: smooth scalar field (e.g. field_BONE), surface at 0.5 (bone field display)
```

Projects of the original lumbar program (no `channel_order`) load with the channel names of
their `tissues.json` (T2, T1, STIR), modality MR.

## Tests

`ctest --test-dir build -E viewer_cli_gui` runs the core, render, processing and preset
suites (`tests/test_core.cpp`, `test_render.cpp`, `test_processing.cpp`, `test_presets.cpp`);
studies under `local/data/<alias>` are used when present (tests skip with code 77 otherwise).
`presets_lumbar_gpu` / `presets_lumbar_cpu` require class voxel counts identical to
`tests/baselines/mri_lumbar_{gpu,cpu}.txt` (MR bone classes and field off);
`presets_lumbar_bone_{gpu,cpu}` the same with the default bone processing
(`mri_lumbar_bone_{gpu,cpu}.txt`). The `data` label (`ctest -L data`) builds every
public and local validation study and checks preset, stacks, QC and class volumes against
`tests/data_expectations.json` (see `docs/validation_data.md`). `test_viewer_core.cpp` (`vcore_*`) covers window
presets, project tools, isolation, export items and figures on a synthetic project.
Further suites: `test_dicom.cpp` (decoders, multi-frame, geometry), `test_ct_bone.cpp`, `test_mr_bone.cpp`,
`test_bone_pipeline.cpp`, `test_isolate.cpp` and `test_writers.cpp` (every model format, read back with the
in-house readers and, when installed, headless Blender). `ctest -N` lists 154 tests.
`viewer_cli_gui` (`tests/gui/run_all.sh`: headless CLI suite then the Xvfb + xdotool GUI suite, on
a private Xvfb display :97) drives the viewer and `dicomproc` on the MR study, a CT study and the
synthetic project; it creates every prerequisite itself. `tests/gui/make_manual_screenshots.sh` renders
the screenshots of the manual ([screenshots/README.md](screenshots/README.md)).
