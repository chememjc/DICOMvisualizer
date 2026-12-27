# DICOMvisualizer

[![build](https://github.com/chememjc/DICOMvisualizer/actions/workflows/build.yml/badge.svg)](https://github.com/chememjc/DICOMvisualizer/actions/workflows/build.yml)

DICOMvisualizer opens MRI and CT DICOM studies of any body region, classifies the tissues with editable,
literature-based thresholds, and exports 3D models and annotated images. It consists of an interactive
OpenGL viewer, `dicomview`, and a command-line processor, `dicomproc`, built on one C++17 core
library. CUDA is optional. It runs on Linux, macOS and Windows.

![dicomview: six body regions](docs/screenshots/regions_overview.png)

## Features

- **DICOM input**: uncompressed and lossless JPEG built in; JPEG, JPEG-LS, JPEG 2000 and RLE through
  optional GDCM. Handles classic and enhanced multi-frame images, pixel padding, gantry tilt and
  irregular spacing. Localizers, secondary captures and dose reports are filtered out, and CT stacks
  are ranked so the best one is used.
- **Automatic set-up**: chooses MR or CT, picks a tissue preset from the body part, the series
  descriptions and the field of view, and assigns stacks to channels by sequence parameters. Every
  choice can be changed in a series picker or on the command line.
- **Tissue classification**: CT uses signed HU ranges. MR uses ratios to a reference tissue (muscle,
  white matter), so the ranges carry over between scanners. Every range cites its source and has a
  support label (direct, derived, convention, local calibration). Edit the ranges with histograms,
  apply them, and reset single classes to the preset defaults.
- **Bone**: for CT, a local half-maximum bone surface keeps thin bone intact. For MRI, marrow and cortex
  are detected, with a smooth bone surface, a bone outline and an edge-enhanced gray display, each a
  separate toggle.
- **Viewer**: free slicing plane with clip, slab and ghost modes; gray, label and blended
  cross-sections; 11 CT window presets with sources; HU probe; mesh, volume and hybrid display with
  transfer functions and a CPU fallback.
- **Isolation and editing**: pick a connected structure, with an erosion split for touching bones; ROI
  box; paint and erase with undo and redo; island removal and hole filling.
- **3D export**: GLB/glTF, OBJ+MTL, STL (per tissue or merged with colours), PLY and 3MF. Choose units
  and frame, smoothing and decimation. Each export writes a watertight report and a provenance sidecar
  with no patient data.
- **Image export**: high-resolution tiled renders, legend, scale bar, orientation labels and cube, a
  transparent background, PNG/TIFF (16-bit)/JPEG, and a multi-panel figure builder.
- **Scripting**: every viewer action is a named command (console, `--cmd`, `--script`, headless
  screenshots, JSON state dumps). Everything is also available in `dicomproc`.

| | |
|---|---|
| ![Tissue panel](docs/screenshots/tissue_panel_ct_range_editor.png) | ![Bone surface](docs/screenshots/ctbone_halfmax_surface_outline.png) |
| Tissue panel with the range editor (chest CT) | Temporal bone CT: half-maximum bone surface and outline |
| ![Volume rendering](docs/screenshots/display_volume_ct_bone.png) | ![Figure](docs/screenshots/viewexport_figure_output.png) |
| Volume rendering, `ct_bone` transfer function | Multi-panel figure export (lumbar MRI) |

## Download and run

Ready-to-run packages for Linux (AppImage), Windows 11 and macOS (Intel and Apple silicon) are on the
[releases page](https://github.com/chememjc/DICOMvisualizer/releases). [docs/running.md](docs/running.md)
explains how to start them on each system, including unsigned programs on macOS and Windows.

CUDA is optional: on Linux and Windows it is used automatically when an NVIDIA GPU is present, otherwise
the programs run on the processor.

This is beta software and not a medical device. Do not use it for diagnosis.

## Build

```
sudo apt install build-essential cmake ninja-build zlib1g-dev libpng-dev libglfw3-dev libglew-dev libgdcm-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release      # CUDA, OpenMP and GDCM are used when found
cmake --build build
```

[docs/building.md](docs/building.md) covers Linux, macOS, Windows, the options, the tests and the release packages.

## Quick start

```
build/dicomview path/to/dicom/study            # series picker, build, view
build/dicomview out/project                    # open a built project

build/dicomproc list path/to/study             # stacks (no patient data)
build/dicomproc build path/to/study --out out/project
build/dicomproc export out/project --out bone.stl --tissues cortical_bone --smooth 10
build/dicomproc figure out/project --panels 3d,axial,coronal,sagittal --out figure.png
```

In the viewer: `T` opens the tissue panel, `G` changes the slice display, `Numpad Enter` changes the clip
mode, `V` changes the display mode, `W` switches CT windows, `Ctrl+E` exports a 3D model and `H` shows
all keys.

## Documentation

- [docs/running.md](docs/running.md): installing and running the packages on every system
- [docs/building.md](docs/building.md): building from source, tests, packages and releases
- [CONTRIBUTING.md](CONTRIBUTING.md): commit, text and privacy rules
- [CHANGELOG.md](CHANGELOG.md): changes per version
- [docs/manual.md](docs/manual.md): user manual with screenshots of every feature
- [docs/cli_reference.md](docs/cli_reference.md): every `dicomproc` command and option
- [docs/viewer_commands.md](docs/viewer_commands.md): every viewer command, key binding and state field
- [docs/parity_matrix.md](docs/parity_matrix.md): feature matrix (GUI access, command, CLI, tests)
- [docs/architecture.md](docs/architecture.md): pipeline, modules, project files, tests
- [docs/dicom_support.md](docs/dicom_support.md): DICOM syntaxes, geometry, filtering, CT stack ranking
- [docs/config_schema.md](docs/config_schema.md): tissue configuration and preset JSON (schema v2)
- [docs/tissue_thresholds.md](docs/tissue_thresholds.md): every preset's ranges with support labels and sources
- [docs/references.md](docs/references.md): literature references of thresholds and window presets
- [docs/ct_method.md](docs/ct_method.md): CT bone surface (local half-maximum field)
- [docs/mri_bone.md](docs/mri_bone.md): MRI marrow, cortex, bone field and outline
- [docs/isolation.md](docs/isolation.md): structure isolation, ROI, islands, holes, edit layer
- [docs/export_formats.md](docs/export_formats.md): 3D model formats, frames, units, reports
- [docs/image_export.md](docs/image_export.md): image formats, annotations, figures, volume rendering
- [docs/validation_data.md](docs/validation_data.md): results on every test study
- [docs/mac_testing.md](docs/mac_testing.md): building and testing the viewer on macOS (GUI tests on the Mac console)
- [docs/PLAN.md](docs/PLAN.md): implementation plan, status and known limitations
- [docs/research/mri_signal_research.md](docs/research/mri_signal_research.md): MRI signal model behind the spine ranges
- [docs/research/threshold_sources.md](docs/research/threshold_sources.md): survey of threshold sources
- [docs/screenshots/README.md](docs/screenshots/README.md): list of screenshots and how they are made
- [testdata/MANIFEST.md](testdata/MANIFEST.md): public test studies, licences and citations

## Data and privacy

- Project files, logs, sidecars, exports and screenshots contain no patient identifying DICOM values
  (names, IDs, dates, institution, accession, physicians, stations). `dicomproc list` and `info` hide
  them; `info --show-phi` prints them to the terminal only.
- The viewer shows the study path as given and never resolves symbolic links. Local studies can stay
  outside the repository behind alias links (`local/data/<alias>`, git-ignored).
- Public test data is not stored in the repository. `python3 tools/fetch_testdata.py` downloads it into
  `testdata/` (git-ignored).

## License

DICOMvisualizer is released under the [MIT licence](LICENSE).

Third-party components included in this repository:

- Dear ImGui 1.91.9 (`third_party/imgui`): MIT licence
- stb_image, stb_image_write, stb_truetype (`third_party/stb`): public domain or MIT (dual licence)
- cgltf (`third_party/cgltf`): MIT licence
- Roboto Medium font (`third_party/fonts`): Apache License 2.0

The public test studies are under the licences listed for each entry in
[testdata/MANIFEST.md](testdata/MANIFEST.md) (CC BY 3.0, CC BY 4.0, MIT).

## Data sources

The screenshots use local studies (shown without identifiers) and the following public
collections of The Cancer Imaging Archive (TCIA). Full citations are in
[testdata/MANIFEST.md](testdata/MANIFEST.md).

- VAREPOP-APOLLO (head CT `ct_head_01`), https://doi.org/10.7937/ghkn-md15, CC BY 4.0
- LIDC-IDRI (chest CT `ct_chest_01`), https://doi.org/10.7937/K9/TCIA.2015.LO9QL9SX, CC BY 3.0
- Pancreas-CT (abdominal CT `ct_abdpelvis_contrast_01`), https://doi.org/10.7937/K9/TCIA.2016.tNB1kqBU, CC BY 3.0
- Prostate Anatomical Edge Cases (pelvic CT with hip implant `ct_hip_implant_01`), https://doi.org/10.7937/QSTF-ST65, CC BY 4.0
- ACRIN 6668 NSCLC-FDG-PET (brain MRI `mr_brain_01`), https://doi.org/10.7937/tcia.2019.30ilqfcl, CC BY 3.0
- Soft-tissue-Sarcoma (knee MRI `mr_knee_01`), https://doi.org/10.7937/K9/TCIA.2015.7GO2GSKS, CC BY 3.0

TCIA: Clark K, Vendt B, Smith K, et al. The Cancer Imaging Archive (TCIA): Maintaining and Operating a
Public Information Repository. Journal of Digital Imaging 26(6):1045-1057, 2013.
doi:10.1007/s10278-013-9622-7
