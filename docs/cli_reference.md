# dicomproc command-line reference

`dicomproc` is the command-line tool of DICOMvisualizer. It inspects DICOM studies, builds processed
projects (channels, tissue labels, meshes), re-classifies them, exports 3D models and label volumes,
reports tissue composition, and renders figures. It uses the same core library as the viewer
`dicomview`, so a project built here opens in the viewer and the other way round.

```
dicomproc [global options] <command> [args]
dicomproc help                   # command list
dicomproc help <command>         # the same text as  dicomproc <command> --help
```

Every option below is the option printed by `dicomproc help <command>`; this page adds the
defaults, the units and examples. The examples use the local study aliases (`local/data/<alias>`),
the public test studies (`testdata/<alias>`, see [testdata/MANIFEST.md](../testdata/MANIFEST.md))
and projects under `out/`. The user manual is [manual.md](manual.md); the viewer commands are in
[viewer_commands.md](viewer_commands.md).

Contents

1. [Global options, threads and the GPU/CPU policy](#1-global-options-threads-and-the-gpucpu-policy)
2. [Coordinates and units](#2-coordinates-and-units)
3. [Study inspection: list, info, convert](#3-study-inspection-list-info-convert)
4. [Processing: build, segment, mesh, export](#4-processing-build-segment-mesh-export)
5. [Analysis: stats, analyze, histogram, roi, qc, presets](#5-analysis-stats-analyze-histogram-roi-qc-presets)
6. [Isolation: isolate](#6-isolation-isolate)
7. [Figures and measurements: render, figure, measure, probe, world](#7-figures-and-measurements-render-figure-measure-probe-world)
8. [Benchmark: bench](#8-benchmark-bench)
9. [Project directory](#9-project-directory)
10. [Environment variables and exit codes](#10-environment-variables-and-exit-codes)

## 1. Global options, threads and the GPU/CPU policy

| Option | Meaning |
|---|---|
| `--cores p\|e\|all` | CPU class of the worker threads: `p` performance cores (default), `e` efficiency cores, `all` every logical CPU. On CPUs without P/E cores (and on macOS) every core is a performance core. Environment: `DV_CORES` (the option wins). |
| `--threads N` | Number of worker threads (default: one per CPU of the chosen class). |
| `-v`, `--verbose` | Detailed log: `build` and `segment` print the whole pipeline log (stack roles, modality and preset decisions, normalization, bone processing, classification options) to stderr. |

Global options come before the command: `dicomproc -v --cores all build ...`.

GPU/CPU policy. CUDA is optional (Linux builds with a CUDA toolkit; never on macOS). Every CUDA
kernel has a CPU implementation with the same result. Per kernel the library uses the GPU only when
the build has CUDA, a device exists, enough video memory is free, the problem is large enough and
the measured policy says the GPU is faster. `--no-gpu` (build, segment, mesh, export, isolate,
figure) forces the CPU paths; `--force-gpu` forces the CUDA paths where available (tests and
benchmarks). `dicomproc bench` measures the kernels and writes the policy file (section 8). The
viewer's OpenGL rendering is independent of this policy.

## 2. Coordinates and units

All coordinates on the command line and in JSON files are DICOM patient coordinates, LPS
millimetres: +x towards the patient's left, +y posterior, +z superior. Voxel indices (i, j, k) have
i fastest. NIfTI files are written in RAS (qform and sform); NRRD uses
`space: left-posterior-superior`. Normalized MR values are ratios to a reference tissue
(`x muscle`, `x white matter`); CT values are Hounsfield units (HU, signed). 3D model frames and
units are described in [export_formats.md](export_formats.md).

## 3. Study inspection: list, info, convert

### `dicomproc list <dir>`

Scans `<dir>` recursively and prints one row per image stack. Non-DICOM files, DICOMDIR and
non-image objects (SR, PR, KO, RT, PDF, ...) are skipped; each series is split into geometrically
consistent stacks.

Columns: global stack id, series number, modality, plane (SAG/COR/AX/OBL), rows x cols x slices,
voxel spacing (row x col x slice), flags, transfer syntax, CT kernel and window or MR TR/TE/TI (ms),
description. Flags: `LOC` localizer, `SEC` secondary capture or dose report, `DER` derived, `MF`
multi-frame, `TILT` gantry tilt, `IRR` irregular spacing (resampled), `PAD` pixel padding, `NOGEO`
no geometry, `DUP` duplicates dropped. Stacks that need GDCM in a build without it are listed
separately. No patient identifying values and no full paths are printed.

```
dicomproc list local/data/mri_lumbar
 ID   SER MOD ORI  ROWSxCOLSxSL  SPACING(mm)       FLAGS  SYNTAX      PARAMS                 DESCRIPTION
  0     1 MR  AX   256x256x3     1.41x1.41x20      LOC    JPEG-LL-SV1 TR/TE/TI 1250/82.7/-   3-Pl Loc fast
  3     2 MR  SAG  512x512x19    0.508x0.508x4.5   -      JPEG-LL-SV1 TR/TE/TI 5648/71.4/160 Sag STIR
  4     3 MR  SAG  512x512x210   0.518x0.518x0.5   -      JPEG-LL-SV1 TR/TE/TI 1328/113.6/-  3D Sag T2 Cube v4
  5     4 MR  SAG  512x512x19    0.508x0.508x4.5   -      JPEG-LL-SV1 TR/TE/TI 643/18.1/-    Sag T1
  ...
```

The stack ids are what `--stack NAME=ID`, `convert --stack` and the viewer's series picker use.

### `dicomproc info <file|dir> [--show-phi] [--tags]`

| Option | Meaning |
|---|---|
| (file) | Transfer syntax, decoder and the key header fields. |
| (directory) | Scan summary, per-stack detail (rescale, padding, tilt, irregular spacing, codec, CT/MR parameters, warnings) and the CT stack ranking. |
| `--tags` | Every tag of a file (patient identifying values masked). |
| `--show-phi` | Also print patient identifying values (names, IDs, dates, institution, physicians, accession, ...); they go to stdout only, after a warning line. `--phi` is an alias. |

```
dicomproc info testdata/ct_chest_01
dicomproc info testdata/ct_chest_01 | grep -A3 'CT ranking'
```

Without `--show-phi` the output never contains patient identifiers, so it can be pasted into
reports and issues.

### `dicomproc convert <dir> --out <outdir> [--stack ID[,ID..]] [--series N[,N..]] [--format nii.gz|nii|nrrd] [--dtype auto|float32|int16]`

Converts stacks to NIfTI or NRRD volumes, each with a `.json` sidecar (acquisition parameters and
the 4x4 affine in LPS and RAS; no patient data).

| Option | Default | Meaning |
|---|---|---|
| `--out DIR` | required | Output directory. |
| `--stack ID[,ID..]` | all stacks | Stack ids from `dicomproc list`. |
| `--series N[,N..]` | all | Series numbers. |
| `--format nii.gz\|nii\|nrrd` | `nii.gz` | Output format. |
| `--dtype auto\|float32\|int16` | `auto` | `auto` stores int16 when every value is an integer in range, else float32. |

Files are named after the series number, the sanitized description and the stack id, e.g.
`s003_3D_Sag_T2_Cube_v4.nii.gz`.

```
dicomproc convert local/data/mri_lumbar --out out/volumes --stack 4
dicomproc convert testdata/ct_head_01 --out out/volumes --format nrrd --dtype int16
```

## 4. Processing: build, segment, mesh, export

### `dicomproc build <dicomdir> --out <prjdir> [options]`

The full pipeline: scan, modality decision (CT if CT image stacks hold more voxels than MR stacks),
preset auto-selection (BodyPartExamined, series descriptions, field of view; see `dicomproc
presets`), channel assembly by stack role (MR: T1/T2/PD/FLAIR/STIR/fat-suppressed/post-contrast;
CT: the best CT stack, never localizers, secondary captures or dose reports), world-space
resampling onto the reference grid, MR denoising and bias correction, normalization (MR reference
tissue, CT identity HU), the CT bone field or the MRI bone detection, tissue classification, mesh
extraction and export. The result is a project directory (section 9).

Study and preset:

| Option | Default | Meaning |
|---|---|---|
| `--out DIR` | required | Project directory (created). |
| `--modality auto\|mr\|ct` | `auto` | Study modality. An explicit preset with `auto` sets the modality to the preset's; a contradicting explicit modality is an error. |
| `--preset NAME\|PATH` | automatic | Tissue preset id (`ct_default`, `mr_spine`, `mr_spine_cervicothoracic`, `mr_brain`, `mr_joint`, `mr_abdomen_pelvis`, `mr_generic`) or a JSON file path. |
| `--config FILE` | - | Tissue configuration JSON (schema v2, [config_schema.md](config_schema.md)); wins over `--preset`. |
| `--stack NAME=ID` | automatic | Force stack ID for the preset channel NAME (repeatable), e.g. `--stack HU=2`, `--stack T2=4`. Bypasses the role check. |
| `--t2 ID`, `--t1 ID`, `--stir ID` | automatic | Aliases of `--stack T2=ID`, `--stack T1=ID`, `--stack STIR=ID`. |

Preprocessing and compute:

| Option | Default | Meaning |
|---|---|---|
| `--no-gpu` | off | CPU paths only. |
| `--force-gpu` | off | CUDA paths where available (tests, benchmarks). |
| `--no-bias` | off | Skip the MR bias-field correction. |
| `--no-denoise` | off | Skip the MR denoising. |
| `--ct-denoise` | off | Denoise CT as well (CT is not denoised by default). |

Post-classification (defaults from the preset's `segment` block; CT: no majority filter, no
opening, 3 mm³ speckle removal; MR: majority radius 1, opening radius 1, 150 mm³ components):

| Option | Meaning |
|---|---|
| `--majority R` | 3-D majority (mode) filter radius, 0..3 (0 = off). |
| `--no-majority` | Same as `--majority 0`. |
| `--morph R` | Per-class binary opening radius, 0..8 (0 = off). |
| `--min-component MM3` | Smallest kept connected component per class (mm³); smaller ones are relabelled from their neighbours. `--min-mm3` is an alias. |
| `--component-frac F` | ... or smaller than this fraction (0..1) of the class volume. |
| `--min-component-voxels N` | Component floor in voxels instead of mm³. |
| `--min-channels N` | Constrained channels (1..4) that must have data for a voxel to match a class. |
| `--no-connectivity` | Disable the class connectivity rules (CT lung only in large air regions, cancellous bone only next to cortical bone). |

CT bone (preset block `ct_bone`, [ct_method.md](ct_method.md)): the `BONE` channel is the local
half-maximum field (HU above the local threshold); the bone classes require `BONE >= 0` and are
meshed on its zero level.

| Option | Default | Meaning |
|---|---|---|
| `--ct-bone local_halfmax\|global\|off` | `local_halfmax` | Bone field method. `global`: field = HU - level; `off`: no field (HU ranges and label meshes only). |
| `--ct-bone-level HU` | 226 | Level of the `global` method. |
| `--ct-bone-floor HU` | 200 | Lower clip of the local threshold. |
| `--ct-bone-ceil HU` | 900 | Upper clip of the local threshold. |
| `--ct-bone-noise-floor on\|off` | on | Raise the floor to soft-tissue mean + 4 x noise SD when the soft-tissue noise SD exceeds 40 HU. |
| `--ct-bone-params rpeak,rbg,sigma_t` | 0.8,1.0,0.4 | Peak and background filter half-widths and the threshold smoothing (mm). |

MRI bone (preset block `mr_bone`, [mri_bone.md](mri_bone.md)):

| Option | Default | Meaning |
|---|---|---|
| `--mr-bone-classes on\|off` | preset (on) | Let the detected marrow and cortex override the marrow / cortex classes. |
| `--mr-bone-field on\|off` | preset (on) | Write `field_BONE.nii.gz` (smooth bone envelope, surface 0.5) and mesh the bone classes from it. |
| `--mr-bone-param NAME=VALUE` | - | Set a detection parameter (repeatable), e.g. `cortexMaxMm=3`, `rimAdaptFrac=0.6`, `fillSlices=off`. |

Meshes and files:

| Option | Default | Meaning |
|---|---|---|
| `--decimate R` | 1.0 | Fraction of triangles kept per mesh. |
| `--smooth N` | 10 | Taubin smoothing iterations. |
| `--max-tris N` | 400000 | Triangle cap per tissue mesh (0 = off); very large surfaces are re-extracted on a coarser grid and decimated. |
| `--max-voxels N\|NM\|auto\|0` | auto | Reference grid cap. Stacks with more voxels are block-averaged (finer axis first) to stay below it, and every other channel is resampled onto the reduced grid. `auto` = available RAM / 32 bytes, clamped to 32M..2048M voxels; `0` = full resolution; the suffix `M` counts 2^20 voxels (`256M`). The log reports the block factors and `project.json` records `options.max_voxels`. The viewer always builds with `auto`. |
| `--no-meshes` | off | Skip meshing (volumes and labels only). |
| `--no-exports` | off | Write only `model.glb` (no PLY/OBJ/STL). |
| `--no-compress` | off | Write `.nii` instead of `.nii.gz` (fastest). |

```
dicomproc build local/data/mri_lumbar --out out/manual/mri_lumbar
dicomproc build local/data/ct_temporal_a --out out/manual/ct_temporal_a
dicomproc -v build local/data/ct_iac_b --out out/iac --stack HU=2 --no-exports
dicomproc build testdata/mr_knee_01 --out out/knee --preset mr_joint --mr-bone-param cortexMaxMm=3
dicomproc build local/data/ct_temporal_a --out out/temporal_global --ct-bone global --ct-bone-level 300
dicomproc build testdata/ct_chest_01 --out out/chest --no-gpu --no-meshes
```

The summary printed at the end lists the modality and preset with the reasons, the stacks used per
channel, stage timings, the normalization QC, class volumes and triangle counts. With `-v` the
whole log is printed. A typical CT build takes 5-20 s, an MR build 3-25 s (see
[validation_data.md](validation_data.md) for every test study).

### `dicomproc segment <prjdir> [options]`

Re-classifies an existing project from its stored normalized channels with the current or a new
tissue configuration, re-extracts the meshes and saves labels, `tissues.json`, the LUT, the models
and the manifest. This is what the viewer's Apply does.

| Option | Meaning |
|---|---|
| `--config FILE` / `--preset NAME\|PATH` | New tissue configuration. Channels are mapped by name onto the project's channels; the modality must match. |
| `--renormalize` | Re-run the normalization from the stored raw channels first. |
| `--decimate R`, `--smooth N`, `--max-tris N` | Meshing as for `build`. |
| `--no-meshes`, `--no-exports`, `--no-compress` | As for `build`. |
| `--no-gpu`, `--force-gpu` | Compute paths. |
| `--majority R`, `--no-majority`, `--morph R`, `--min-component MM3` (`--min-mm3`), `--component-frac F`, `--min-component-voxels N`, `--min-channels N`, `--no-connectivity` | Post-classification overrides as for `build`. |

```
dicomproc presets ct_default --json > my_ct.json      # edit ranges, then:
dicomproc segment out/manual/ct_chest_01 --config my_ct.json --no-meshes
dicomproc segment out/knee --preset mr_generic
```

### `dicomproc mesh <prjdir> [--format glb,ply,obj,stl] [--labels csf,disc_nucleus,...] [--decimate R] [--smooth N] [--downsample S] [--out dir] [--no-gpu | --force-gpu]`

Extracts meshes from `labels.nii.gz` (marching cubes, Taubin smoothing).

| Option | Default | Meaning |
|---|---|---|
| `--format LIST` | `glb` | Comma list of `glb`, `ply`, `obj`, `stl`. |
| `--labels LIST` | all classes | Tissue machine names; the output stem becomes `model_subset`. |
| `--decimate R` | 1.0 | Fraction of triangles kept. |
| `--smooth N` | 10 | Taubin iterations. |
| `--downsample S` | 1 | Use every S-th voxel (previews). |
| `--out DIR` | project directory | Output directory; STL goes to `<out>/stl/<tissue>.stl`. |
| `--no-gpu`, `--force-gpu` | | CPU or CUDA marching cubes. |

Coordinates: PLY/OBJ/STL in RAS mm; GLB in glTF Y-up metres. For full control over frames, units,
3MF, smoothing and the topology report use `export`.

```
dicomproc mesh out/manual/mri_lumbar --format stl,glb --labels csf,spinal_cord --decimate 0.5 --out out/meshes
```

### `dicomproc export <prjdir> --out FILE [--format glb|gltf|obj|stl|ply|3mf] [model options]`

Exports the project's 3D model with the same code as the viewer's `export.model`
([export_formats.md](export_formats.md)). The label edit layer `labels_edit.nii.gz` of the project
(viewer paint / erase / cleanup) is applied unless `--no-edits`.

| Option | Default | Meaning |
|---|---|---|
| `--out FILE` | required | Output file (STL per item: `<base>_<tissue>.stl` next to it). |
| `--format glb\|gltf\|obj\|stl\|ply\|3mf` | from the extension | Format. |
| `--units mm\|m` | `mm` | OBJ/STL/PLY/3MF units (glTF is always metres). |
| `--frame ras\|lps` | `ras` | OBJ/STL/PLY/3MF frame (glTF is always +Y up). |
| `--orient scanner\|facing` | `scanner` | glTF only: scanner frame, or patient facing +Z (front view in glTF viewers whose camera sits on +Z). |
| `--tissues a,b\|all` | every class | Classes to export. |
| `--visible` | off | Only classes visible in `tissues.json`. |
| `--full` | off | Re-extract full-resolution meshes from the labels (instead of the stored, capped meshes). |
| `--smooth N` | 0 | Taubin smoothing iterations. |
| `--decimate F` | 1 | Fraction of triangles kept (0.01..1). |
| `--roi x0,y0,z0,x1,y1,z1` | - | Crop to an LPS mm box (meshes re-extracted). |
| `--merge` | off | STL: one file with all items (per-facet colours keep them apart). |
| `--name TEXT` | `dicomviewer` | Scene name (glTF, 3MF). |
| `--no-sidecar` | off | Do not write `<base>.provenance.json`. |
| `--no-edits` | off | Ignore `labels_edit.nii.gz`. |
| `--no-gpu`, `--force-gpu` | | CPU or CUDA marching cubes for re-extracted meshes. |
| `--seed X,Y,Z` | - | Export only the structure isolated from this LPS seed (with `--classes a,b`, `--split MM`, `--connectivity 6\|18\|26`, `--islands MM3`, `--fill-holes`; see `isolate`). |

Legacy form (kept for scripts of the original program):
`dicomproc export <prjdir> --format ply|obj|stl|glb|nii|nrrd --out path`. With `stl`, `--out` is a
directory receiving one file per tissue; `nii` / `nrrd` write the label volume.

Every model export prints a topology report per item (triangles, boundary and non-manifold edges,
components, volume, watertight yes/no) and writes the provenance sidecar (format, units, frame,
options, an input hash and the per-item report; never dates, source paths or patient data).

```
dicomproc export out/manual/ct_temporal_a --out out/export/temporal.glb --tissues cortical_bone
dicomproc export out/manual/ct_temporal_a --out out/export/temporal.3mf --tissues cortical_bone --smooth 10 --decimate 0.3
dicomproc export out/manual/mri_lumbar --out out/export/spine.stl --tissues marrow_fatty,cortical_bone --merge
dicomproc export out/manual/mri_lumbar --out out/export/spine.obj --visible --units m --frame lps
dicomproc export out/manual/mri_lumbar --out out/export/l3.ply --seed -7,25,60 --split 2
dicomproc export out/manual/ct_chest_01 --format nii --out out/export/chest_labels.nii.gz
```

## 5. Analysis: stats, analyze, histogram, roi, qc, presets

### `dicomproc stats <prjdir>`

Class table: id, name, voxels, cm³ and the mean ± SD of every normalized channel, then the
normalization summary.

```
dicomproc stats out/manual/ct_chest_01
modality CT, preset ct_default, HU in HU, BONE in HU
 ID NAME                 VOXELS         CM3   HU mean+-sd      BONE mean+-sd
  2 lung                5014633     3013.46    -844.1+-79.5    -1044.1+-79.4
  3 fat                 5239586     3148.64     -83.3+-31.6     -283.8+-32.3
  ...
```

### `dicomproc analyze <prjdir> [--json] [--out FILE]`

Tissue composition report. Per class: volume (cm³), percentage of the body-mask volume, and per
channel the mean ± SD (all voxels) and the P5/P25/P50/P75/P95 percentiles (up to 400 000 sampled
voxels per class); also the body volume and the unclassified volume inside the body.
CT adds the cortical-like (> 700 HU) and cancellous-like (150..700 HU) volumes inside the body,
their share of the body, the cortical fraction of bone and the noise (robust sigma of the
6-neighbour residual, HU SD inside fat). MR adds the normalization method, reference tissue,
reference channel, QC result, QC ratios and warnings, and the robust noise sigma.

| Option | Meaning |
|---|---|
| `--json` | Print the report as JSON. |
| `--out FILE` | Write the report to a file instead of stdout. |

```
dicomproc analyze out/manual/ct_abdpelvis_contrast_01
dicomproc analyze out/manual/mri_lumbar --json --out out/lumbar_composition.json
```

### `dicomproc histogram <prjdir> --channel NAME [--label name] [--bins N] [--lo X --hi Y] [--csv out]`

Histogram of a normalized channel, optionally within one tissue class.

| Option | Default | Meaning |
|---|---|---|
| `--channel NAME` | required | A project channel (e.g. `T2`, `T1`, `STIR`, `HU`, `BONE`). |
| `--label NAME` | all voxels | Restrict to one class. |
| `--bins N` | 100 | Number of bins. |
| `--lo X --hi Y` | the channel's display range | Value range (signed, e.g. `--lo -1100 --hi 3100` for HU). |
| `--csv FILE` | stdout | CSV columns `bin_lo,bin_hi,count`. |

```
dicomproc histogram out/manual/ct_chest_01 --channel HU --label lung --bins 60 --lo -1000 --hi -400
dicomproc histogram out/manual/mri_lumbar --channel T2 --label marrow_fatty --bins 20 --csv out/h.csv
```

### `dicomproc roi <prjdir> X Y Z [--r mm]`

Median and P10/P90 of every normalized channel and the label counts inside a sphere (default
radius 3 mm) around an LPS point. Used to calibrate ranges on a study (find a point with the
viewer's probe, then measure here).

```
dicomproc roi out/manual/mri_lumbar -7 30 60 --r 3
T2    n=844  p10 5.14  median 5.57  p90 5.93 x muscle
T1    n=844  p10 2.24  median 2.44  p90 2.59 x muscle
STIR  n=844  p10 0.90  median 0.96  p90 1.07 x muscle
labels: marrow_fatty=508 cortical_bone=336
```

### `dicomproc qc <prjdir> [--out dir]`

Writes QC PNGs with label overlays. Panels: first channel | first channel + labels | the other
channels (e.g. T2 | T2 + labels | T1 | STIR, or HU | HU + labels for CT). For the `mr_spine` preset
the lumbar checks run (canal centre, mid- and para-sagittal planes, axial planes at the detected
L3-L4, L4-L5 and L5-S1 discs); other presets get planes through the volume centre and axial planes
at 30/50/70 % of the z range. Default output directory: `<prjdir>/../qc`.

```
dicomproc qc out/manual/mri_lumbar --out out/qc_lumbar
```

### `dicomproc presets [NAME|PATH] [--json]`

Without NAME: the presets (embedded in the binary; files in `config/presets` or `$DV_PRESET_DIR`
take precedence) and the keyword table of the automatic preset selection. With NAME (preset id,
legacy alias such as `tissues_default`, or a JSON path): channels (units, display range, accepted
source roles), normalization, every class with its ranges (open = no limit), support label
(direct, derived, convention, local_calibration), spatial hint, connectivity rule, notes and
reference keys, the segment and display defaults, the CT window presets and the full reference
list. `--json` prints the parsed configuration as schema v2 JSON (a starting point for a custom
preset).

```
dicomproc presets
dicomproc presets ct_default
dicomproc presets mr_joint --json > my_joint.json
```

## 6. Isolation: isolate

### `dicomproc isolate <prjdir> --seed X,Y,Z [options] --out-labels FILE [--mask | --value V] and/or --export FILE [model options]`

Isolates one connected structure from a seed point, as the viewer's pick tool does
([isolation.md](isolation.md)).

| Option | Default | Meaning |
|---|---|---|
| `--seed X,Y,Z` | required | Seed point, LPS mm (e.g. from the viewer's probe readout). |
| `--classes a,b` | the class at the seed | Classes the structure may grow through. |
| `--split MM` | 0 (off) | Erosion radius that separates structures touching through thin bridges. |
| `--connectivity 6\|18\|26` | 26 | Voxel connectivity. |
| `--roi x0,y0,z0,x1,y1,z1` | - | Restrict to an LPS mm box. |
| `--islands MM3` | 0 | Remove parts of the result smaller than this volume. |
| `--fill-holes` | off | Fill enclosed cavities of the result. |
| `--no-edits` | off | Ignore the project's label edit layer. |
| `--out-labels FILE` | - | Label volume (`.nii.gz` / `.nrrd`): isolated voxels keep their class id, others 0. |
| `--mask` | off | ... write 0/1 instead. |
| `--value V` | - | ... write V instead. |
| `--export FILE` | - | 3D model of the isolated structure; all model options of `export` apply (`--format`, `--units`, `--frame`, `--orient`, `--tissues`, `--visible`, `--full`, `--smooth`, `--decimate`, `--roi`, `--merge`, `--name`, `--no-sidecar`). |
| `--no-gpu`, `--force-gpu` | | CPU or CUDA marching cubes for `--export`. |

```
dicomproc isolate out/manual/mri_lumbar --seed -7,25,60 --split 2 --out-labels out/l3.nii.gz --mask
dicomproc isolate out/manual/mri_lumbar --seed -7,25,60 --split 2 --export out/l3.stl --smooth 10
dicomproc isolate out/manual/ct_temporal_a --seed -30,10,-905 --classes cortical_bone,cancellous_bone \
    --islands 50 --fill-holes --export out/temporal_part.3mf
```

## 7. Figures and measurements: render, figure, measure, probe, world

### `dicomproc render --vol file.nii.gz --out img.png [mode] [options]`

Renders a 2-D view (MPR, oblique, curved or montage) or a 3-D volume rendering of a volume file,
with optional label overlay, legend, scale bar and orientation annotations. Writes `img.png` (or
`.jpg` / `.tiff`) and `img.png.json` (plane centre, u/v axes, pixel size, window and the pixel to
world mapping).

Modes (pick one):

| Mode | Meaning |
|---|---|
| `--plane axial\|sagittal\|coronal` with `--at x,y,z` or `--slice N` | Standard plane through a point or at a slice. |
| `--slice N` | Native slice N (index along the stack normal, 0-based); with `--fov`, `--at` shifts the view in-plane. |
| `--oblique --center x,y,z --normal nx,ny,nz [--up ux,uy,uz]` | Oblique plane. |
| `--three-points "x,y,z;x,y,z;x,y,z"` | Plane through three points (centre = centroid). |
| `--curved "x,y,z;x,y,z;..." [--lateral lx,ly,lz] [--halfwidth mm]` | Curved planar reformat along a polyline. |
| `--montage [--cols N] [--every K] [--first N] [--last N]` | Grid of native slices. |
| `--batch jobs.json` | A list of jobs (JSON array, or `{"defaults": {}, "jobs": []}`). |
| `--volume` | 3-D volume rendering (CPU ray caster) instead of a plane. |

Slab, geometry and display:

| Option | Default | Meaning |
|---|---|---|
| `--slab mm` | - | Slab thickness; combine with `--mip` or `--minip` (default mean). |
| `--fov WxH` | volume extent | Field of view in mm. |
| `--pixel mm` | native | Output pixel size. |
| `--wl center,width` | - | Window. |
| `--auto-wl plo,phi` | 0.5,99.5 | Percentile window. |
| `--window-preset NAME` | - | CT window preset (`soft_tissue`, `lung`, `bone`, `brain`, ...; `--list-window-presets` prints all with centre, width and references). |
| `--interp nearest\|linear\|cubic` | linear | Interpolation. |
| `--labels labels.nii.gz [--config tissues.json] [--alpha 0.4]` | - | Label overlay with the colours of the configuration. |
| `--outline`, `--fill-outline` | - | Draw label outlines (or fill plus outline). |
| `--scale N` | 1 | Resample the output by a real factor. |
| `--annot` | off | A/P/S/I/R/L letters and a 10 mm bar (simple annotation). |
| `--keep-normal` | off | Do not flip the normal to the radiological sign (oblique, three-points). |
| `--no-sidecar` | off | Do not write the `.json` sidecar. |

Output and figure options (single-image modes and `--volume`):

| Option | Meaning |
|---|---|
| `--size WxH` | Output size in pixels (2-D: resampled view; `--volume`: render size, default 512x512). |
| `--format png\|jpg\|tiff` | Output format (default from the extension). A gray slice without labels or annotations written as TIFF is 16-bit, with the data-range mapping in the description tag. |
| `--legend [--legend-corner tl\|tr\|bl\|br] [--legend-volumes]` | Tissue legend (needs `--labels`); optionally with class volumes. |
| `--scalebar` | Scale bar (2-D views and the orthographic `--volume` view). |
| `--orient` | Orientation letters (2-D) or orientation cube (`--volume`). |
| `--transparent` | Transparent background outside the volume / around the 3-D rendering. |
| `--title TEXT`, `--font S` | Title and annotation font scale. |
| `--tf label\|ct_bone\|ct_soft_tissue\|ct_skin\|ct_mip\|mr_generic\|mr_mip` | `--volume` transfer function (default: `label` with `--labels`, else `ct_bone` with `--window-preset`, else `mr_generic`). |
| `--view anterior\|posterior\|left\|right\|superior\|inferior` | `--volume` view direction. |
| `--quality Q` | `--volume` sampling quality (ray step 0.5/Q voxels). |

Display conventions: axial = patient left on image right, anterior up; sagittal = anterior left,
superior up; coronal = patient left on image right, superior up.

```
dicomproc render --list-window-presets
dicomproc render --vol out/manual/ct_chest_01/ch_HU.nii.gz --plane axial --at 0,0,-150 --window-preset lung \
    --labels out/manual/ct_chest_01/labels.nii.gz --config out/manual/ct_chest_01/tissues.json --alpha 0.35 \
    --legend --scalebar --orient --size 900x900 --out out/chest_axial.png
dicomproc render --vol out/manual/ct_temporal_a/ch_HU.nii.gz --volume --tf ct_bone --view left --orient \
    --size 900x700 --out out/temporal_vr.png
dicomproc render --vol out/manual/mri_lumbar/ch_T2.nii.gz --plane sagittal --at -7,40,40 --fov 200x200 \
    --labels out/manual/mri_lumbar/labels.nii.gz --config out/manual/mri_lumbar/tissues.json --outline --out out/sag.png
dicomproc render --vol out/manual/mri_lumbar/ch_T2.nii.gz --montage --cols 6 --every 10 --out out/montage.png
dicomproc render --vol out/manual/ct_iac_b/ch_HU.nii.gz --plane axial --at 0,20,-130 --window-preset temporal_bone \
    --format tiff --out out/iac_axial.tiff
```

### `dicomproc figure <prjdir> --layout LAYOUT.json --out FILE [options]` or `--panels LIST [--rows R --cols C] --out FILE [options]`

Multi-panel figure of a project: 3-D panels (CPU volume rendering) and plane panels, a shared legend,
scale bars and orientation labels. The layout is the JSON written by the viewer's figure builder
(`figure.layout save` or `export.figure ... save_layout=`), or built from the options.

| Option | Meaning |
|---|---|
| `--layout FILE` | Layout JSON (viewer format, `src/core/figure.h`). |
| `--out FILE` | Output `.png`, `.jpg` or `.tiff` (and `FILE.json` with the layout and panel geometry). |
| `--panels a,b,..` | Panel types: `3d`, `axial`, `coronal`, `sagittal`, `oblique`. |
| `--rows R --cols C` | Grid (automatic, near square, when omitted). |
| `--titles A,B,..` | Per-panel titles. |
| `--size WxH` | Size of each panel in pixels. |
| `--gap PX`, `--margin PX` | Spacing. |
| `--title TEXT` | Figure title. |
| `--legend right\|bottom\|overlay\|none` | Shared legend placement. |
| `--font S` | Annotation font scale. |
| `--transparent` | Transparent background. |
| `--no-orient`, `--no-scalebar` | Omit orientation labels / scale bars. |
| `--no-volumes` | Legend without class volumes. |
| `--channel NAME [--raw]` | Gray channel of the plane panels (default: the first; `--raw` = unnormalized). |
| `--wl C,W` / `--window-preset NAME` | Window of the plane panels. |
| `--no-labels` | No label overlay. |
| `--alpha A` | Label overlay opacity. |
| `--tf NAME` | Transfer function of the 3-D panels (`label`, `ct_bone`, `ct_soft_tissue`, `ct_skin`, `ct_mip`, `mr_generic`, `mr_mip`). |
| `--quality Q` | 3-D sampling quality. |
| `--no-edits` | Ignore `labels_edit.nii.gz`. |
| `--save-layout FILE` | Write the effective layout JSON (loadable by the viewer with `figure.layout load FILE`). |
| `--format png\|jpg\|tiff` | Output format (default from the extension). |
| `--no-gpu`, `--force-gpu` | Compute paths of the core library. |

```
dicomproc figure out/manual/mr_knee_01 --panels 3d,sagittal,coronal,axial --rows 1 --cols 4 --size 420x420 \
    --title "Knee MRI" --out out/knee_figure.png
dicomproc figure out/manual/ct_chest_01 --panels 3d,axial --window-preset lung --tf ct_bone --legend bottom --out out/chest.png
dicomproc figure out/manual/mri_lumbar --layout my_layout.json --out out/lumbar_figure.tiff
```

### `dicomproc measure --vol f.nii.gz --landmarks landmarks.json --out results.json [--csv]`

Geometric and region measurements from landmarks. `landmarks.json` is a JSON array (or
`{"vol": ..., "measurements": [...]}`) of items with `name` and `type`; all coordinates are LPS mm.
An optional per-item `vol` overrides the volume for `csa` and `roi` items. `--csv` also writes
`<out stem>.csv`.

| Type | Fields | Result |
|---|---|---|
| `distance` | `p1`, `p2` | distance (mm) |
| `angle` | `l1: [[x,y,z],[x,y,z]]`, `l2: [[..],[..]]`, optional `normal` | acute angle between the lines (degrees) |
| `point_line` | `p`, `a`, `b` | distance of p from the line a-b |
| `listhesis` | `upper_post_inf`, `lower_post_sup`, `lower_post_inf`, `lower_ant_sup` | vertebral slip |
| `dhi` | `upper_ant_inf`, `upper_post_inf`, `lower_ant_sup`, `lower_post_sup`, optional `depth_mm` | disc height index |
| `polygon_area` | `points: [[x,y,z],...]` | area (mm²) |
| `csa` | `plane: {type \| normal, up \| three_points, center}`, `seed`, `threshold` or `lo,hi` or `frac_of_seed`, options `mode above\|below\|auto`, `window_mm 25`, `pixel 0.25`, `fill_holes true`, `open_mm 0`, `snap_mm 2`, `interp` | cross-sectional area of the region grown from the seed |
| `roi` | `plane`, `center`, `radius_mm` or `polygon: [[x,y,z],...]`, options `pixel`, `interp` | region statistics |
| `profile_width` | `p1`, `p2`, options `mode dark\|bright`, `fraction 0.5` | width of a structure along a line (50 % edges) |
| `radial_edges` | `center`, options `normal`, `radius_mm 14`, `n_angles 36`, `mode dark\|bright`, `fraction 0.5`, `min_run_mm 1.5` | radial 50 % edges and a circle fit (value = fitted diameter mm) |
| `peak` | `center`, `radius_mm`, options `mode max\|min`, `normal`, `slab_mm` | extremum of the 3x3x3-smoothed intensity in a sphere |
| `ratio` | `roi1`, `roi2` (ROI objects or names of earlier `roi` items), option `stat mean\|median` | ratio of two ROIs |

```
echo '[{"name":"d","type":"distance","p1":[-7,23,45],"p2":[-7,23,85]}]' > lm.json
dicomproc measure --vol out/manual/mri_lumbar/ch_T2.nii.gz --landmarks lm.json --out m.json --csv
```

### `dicomproc probe --vol f --at x,y,z`

Prints the continuous and nearest voxel index and the nearest and trilinear value at an LPS point.

```
dicomproc probe --vol out/manual/ct_chest_01/ch_HU.nii.gz --at 0,0,-150
```

### `dicomproc world --vol f --ijk i,j,k`

Converts a voxel index to LPS and RAS millimetres.

```
dicomproc world --vol out/manual/mri_lumbar/labels.nii.gz --ijk 256,256,105
```

## 8. Benchmark: bench

### `dicomproc bench [--size N] [--policy file] [--no-write]`

Times resample, denoise (GPU non-local means versus CPU diffusion), bias, box classify, marching
cubes and the CT half-maximum bone field on a 512x512x210 phantom, prints the table and stores the
per-kernel GPU/CPU choice.

| Option | Default | Meaning |
|---|---|---|
| `--size N` | 1 | Divide every phantom dimension by N (quick runs). |
| `--policy FILE` | `~/.config/dicomviewer/compute_policy.json` (or `$DV_POLICY_FILE`) | Policy file to write. |
| `--no-write` | off | Print only. |

```
dicomproc bench --size 4 --no-write
```

The policy file has one entry per kernel (`resample`, `denoise`, `bias`, `classify`,
`marching_cubes`, `ct_bone`) with `gpu_faster` and `min_voxels`. Without a policy file the GPU is
used for large problems when a CUDA device is present.

## 9. Project directory

```
project.json          manifest v2: modality (+ reason), preset (+ reason), channel order and units,
                      source stacks per channel (descriptions only), grid, files, timings, QC
                      (normalization report), class statistics, bone processing, fields, meshes,
                      options, log; no patient identifiers
tissues.json          the tissue configuration used (schema v2)
ch_<NAME>.nii.gz      resampled raw channel (e.g. ch_T2, ch_HU; NaN outside a stack's coverage)
norm_<NAME>.nii.gz    normalized channel (MR: ratio to the reference tissue, CT: HU)
ch_BONE.nii.gz        CT bone field (HU above the local half-maximum threshold; also norm_BONE)
bone_mask.nii.gz      MR bone detection (1 marrow, 2 marrow space, 3 cortex)
field_BONE.nii.gz     MR bone field (smooth bone envelope, surface 0.5)
labels.nii.gz         uint8 tissue labels on the reference grid
labels_lut.txt        ITK-SNAP / 3D Slicer label description file (id, colour, opacity, name)
model.glb             all tissue meshes (glTF binary)
model.ply model.obj model.mtl   combined exports;  stl/<tissue>.stl  ply/<tissue>.ply  per tissue
labels_edit.nii.gz    optional viewer edit layer (+ .json sidecar), applied on top of labels.nii.gz
```

With `--no-compress` the volumes are `.nii`; readers accept both. The details of every file are in
[architecture.md](architecture.md) and [config_schema.md](config_schema.md).

## 10. Environment variables and exit codes

| Variable | Meaning |
|---|---|
| `DV_CORES=p\|e\|all` | Default CPU class (overridden by `--cores`). |
| `DV_POLICY_FILE` | Compute policy file (default `~/.config/dicomviewer/compute_policy.json`). |
| `DV_PRESET_DIR` | Directory searched first for `<id>.json` presets (overrides the shipped and embedded copies). |
| `DV_TISSUE_CONFIG` | Default configuration of tools without study context (benchmarks, the viewer's mesh-only mode). |
| `DV_GZIP_LEVEL=1..9` | gzip level of written `.nii.gz` volumes (default 1). |

Exit codes: 0 success, 1 runtime error (message on stderr), 2 usage error (unknown command or
option, missing argument).
