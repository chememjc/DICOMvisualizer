# DICOM support

This page describes what the DICOM reader in `src/core` (dicom, codec, series,
stack_load, dicom_filter) accepts, how it turns files into stacks and volumes, and
which choices it makes on its own. `dicomproc list` and `dicomproc info` print what
the reader found.

## Files and transfer syntaxes

The reader handles Part 10 files (128-byte preamble + `DICM`) and also raw data
sets without the preamble or meta header. It recognises these by a plausible first
element (group 0002/0008/0010/0018/0020/0028 with a valid explicit VR, or an
implicit length that fits the file). It also handles explicit and implicit VR,
little and big endian, and deflated explicit VR. If the declared VR mode does not
match the data, the reader detects the actual one (some files declare explicit VR
but hold implicit data, or the other way round).

| Transfer syntax | UID | Decoder |
|---|---|---|
| Implicit VR LE, Explicit VR LE/BE, Deflated | 1.2.840.10008.1.2, .1.2.1, .1.2.2, .1.2.1.99 | built in |
| RLE Lossless | 1.2.840.10008.1.2.5 | built in (PackBits byte planes, 8/16/32 bit, 1 or 3 samples) |
| JPEG Lossless (process 14, SV1 and any predictor) | 1.2.840.10008.1.2.4.70 / .57 | built in |
| JPEG Baseline (8 bit) | 1.2.840.10008.1.2.4.50 | built in (vendored stb_image, JPEG only) |
| JPEG Extended (12 bit) | 1.2.840.10008.1.2.4.51 | GDCM |
| JPEG-LS lossless / near lossless | 1.2.840.10008.1.2.4.80 / .81 | GDCM |
| JPEG 2000 lossless / lossy (also HTJ2K if GDCM supports it) | 1.2.840.10008.1.2.4.90 / .91 | GDCM |

When the project is built without GDCM (`DV_WITH_GDCM=OFF` or GDCM not found),
series that need it are not loaded. They appear in `ScanResult::unsupported` with
the message `transfer syntax <name> (<uid>) requires GDCM`, and `dicomproc list`
shows them under a separate heading. The rest of the study still loads.

Encapsulated frames are located in this order:

1. The Extended Offset Table.
2. All fragments (single-frame objects).
3. The Basic Offset Table.
4. One fragment per frame.
5. Grouping fragments by JPEG SOI markers.

## Multi-frame objects

* **Enhanced CT/MR (and other functional-group objects).** For every frame the
  reader reads the Shared and Per-frame Functional Groups: plane position and
  orientation, pixel measures, pixel value transformation (rescale per frame),
  frame content (StackID, temporal position, in-stack position), the CT/MR frame
  type, and the MR echo, timing and modifier groups. Frames are split into stacks
  by StackID and temporal position as well as by geometry. Then they are sorted
  along the slice normal, so a file whose frames are stored out of order is still
  read correctly. Missing per-frame values fall back to the shared groups, then
  to the top-level attributes.
* **Generic multi-frame without functional groups** (for example NM, US and old MR).
  Frames are stacked along the slice normal at SpacingBetweenSlices or
  SliceThickness (1 mm if both are missing). Without any geometry, every file
  becomes its own stack with 1 mm synthetic spacing, flagged `NOGEO`.
* Each frame is decoded on demand. A multi-frame file that GDCM must decode is
  decoded once and kept in a cache.

## Pixel values

* BitsAllocated 8, 16 and 32. BitsStored and HighBit are honoured: values are
  shifted and masked, and when PixelRepresentation = 1 they are sign extended from
  BitsStored, so junk in the unused high bits does no harm.
* Rescale slope and intercept are applied per slice or frame (functional groups
  first, then top level). RescaleType is recorded. The Stack records whether the
  rescale varies between slices (`rescaleVaries`).
* Padding (`LoadOptions::applyPadding`, on by default):
  * PixelPaddingValue is compared with the stored values (including
    PixelPaddingRangeLimit, and US/SS reinterpretation for implicit VR files).
  * For **CT**, padded voxels and any value ≤ -2000 HU become -1024 HU (air).
  * For other modalities, padded voxels become 0.
  * `LoadReport::padVoxels` counts the replaced voxels; `wantPadMask` returns a
    mask of them.
* Color data is reduced to luminance (Y = 0.299 R + 0.587 G + 0.114 B), with a
  warning on the stack:
  * RGB and PALETTE COLOR are converted with that formula.
  * For YBR_FULL and YBR_FULL_422 the Y channel is used directly.
  * Planar configuration 0 and 1 are both read.
  * For JPEG Baseline with PhotometricInterpretation RGB, the three components are
    always taken as RGB, as PS3.5 requires, whatever the JFIF or Adobe markers say.
* MONOCHROME1 is **not** inverted; values keep their stored meaning. Window and
  display handling belong to the viewer.

## Geometry

* The affine maps voxel (i,j,k) to LPS millimetres:
  * Column 0 is the row direction × column spacing.
  * Column 1 is the column direction × row spacing.
  * Column 2 is the step from one slice origin to the next.
* **Gantry tilt.** When slice origins drift in-plane by more than 0.05 mm across
  the stack, column 2 is the actual step vector rather than the normal. The affine
  is then sheared and the volume is not resampled.
  * `Stack::tilted`, `tiltDeg` and `maxShearMm` record the tilt, and the stack
    gets the `TILT` flag.
  * World-space resampling (`resample_volume` in channels.cpp) uses the full
    inverse affine, so it handles this exactly. A test checks this against an
    analytic field.
  * *Caveat for other code:* `Volume::spacing()` returns column norms, so for a
    tilted stack `spacing().z` is the oblique step (larger than the distance
    between planes). `Stack::sliceSpacing` holds the distance along the normal.
* **Irregular spacing.** If any step along the normal deviates from the median by
  more than 1%, the stack is resampled on load to a regular grid. The new step is
  the smallest step if that is at least half the median, otherwise the median.
  Each output slice interpolates linearly between its two neighbouring source
  slices.
  * The stack is flagged `IRR`.
  * `nslices` is the resampled count; `slices` (and `sourcePositions`) are the
    source slices.
* **Gaps.** A series is split into separate stacks where a gap is more than 3× the
  global median step *and* more than 3× the local median.
* **Duplicates.**
  * Occasional repeats at one position: the latest acquisition or instance is
    kept, `duplicatesRemoved` is counted, the stack is flagged `DUP` and a warning
    is added.
  * If most positions are repeated (several time points, echoes or FOV stations),
    the slices are layered into separate stacks instead.
* **Mixed geometry.** A series becomes several stacks when the following differ:
  * orientation
  * pixel spacing
  * matrix size
  * slice thickness
  * frame type
  * samples per pixel
  * enhanced stack or temporal keys

  Example: in the `ct_iac_b` alias, reformat series 601 and 611 each split into
  0.352 mm and 0.469 mm stacks.

## Scanning and filtering

`scan_directory` walks the tree. It never opens:

* files whose extension is clearly not DICOM (images, web pages, archives,
  executables, documents, viewer bundles); counted in `extensionSkipped`;
* DICOMDIR files (by name, by SOP class 1.2.840.10008.1.3.10, or by a Directory
  Record Sequence);
* files that fail the short header check (`nonDicomFiles`).

Each file is checked by reading 256 bytes, so large non-DICOM trees scan quickly.

These non-image objects are counted per family in `skippedSopClasses` and are not
loaded:

* SR (including dose SR)
* key object selection
* presentation states
* RT
* raw data and segmentation
* encapsulated PDF/CDA
* waveforms, spectroscopy, surfaces, measurements, hanging protocols
* files without pixel data

Localizers and secondary captures are **marked but kept**:

* `localizer`: ImageType/FrameType LOCALIZER; a description such as scout,
  survey, topogram, 3-plane localizer or pilot; or a single-slice stack.
* `secondary`:
  * a Secondary Capture SOP class, or
  * a screen-save or dose-report description, or
  * ImageType SECONDARY on a stack without geometry or with a non-cross-sectional
    SOP class.

  Cross-sectional reformats that vendors label `DERIVED\SECONDARY\REFORMATTED`
  are not flagged as secondary; they get `derived` instead.

`acquisitionType` gives one of LOCALIZER, SECONDARY, DERIVED, ORIGINAL or UNKNOWN,
and `classifyReason` explains why. `is_ct()`, `is_mr()`, `is_localizer()`,
`is_secondary()` and `is_derived()` are convenience accessors.

`ScanResult::modalityCounts` counts stacks per modality. `studyModality` is the
modality with the most voxels among stacks that are neither localizers nor
secondary.

## CT stack ranking

`rank_stacks_for_ct(scan)` returns the stack indices that are usable as the main CT
volume, best first. It excludes:

* non-CT stacks;
* localizers, secondary and dose stacks;
* undecodable stacks;
* stacks with fewer than 2 slices.

The score (`ct_rank_score`) adds up:

| Term | Score |
|---|---|
| Voxel count | log2(voxels) |
| Coverage | log2(cm³) |
| Original (not derived) | +3 |
| Axial | +1 |
| Slice step more than 2× the in-plane spacing | -2·log2(ratio/2) |
| Irregular spacing | -0.5 |
| Tilted | -0.25 |

Ties go to the smaller voxel volume, then to the lower id.

## Large volumes

`LoadOptions::maxVoxels` limits the size of the loaded volume:

* Integer block averaging is applied, increasing the factor along the finer axis
  first (`choose_block_factors`).
* The affine is updated: columns are scaled and the origin moves to the first
  block centre.
* `LoadReport` records the factors.

`suggest_max_voxels()` derives a budget from available memory:

* Memory source: MemAvailable from /proc/meminfo on Linux, or half of
  `hw.memsize` on macOS.
* Budget: bytes / 32, clamped to 32M to 2G voxels.
* If memory cannot be read, the budget is 512M voxels.

Project builds apply the budget: `dicomproc build --max-voxels N|NM|auto|0`
(default `auto`, see [cli_reference.md](cli_reference.md)) and the viewer (always
`auto`) pass it to `assemble_channels`, which loads every channel stack with the cap
and logs the block factors of the reference stack. On typical studies the budget is
far above the stack size, so nothing changes; it only engages on very large volumes
or machines with little free memory.

## Privacy

The reader never stores patient identifying values: Stack, ScanResult and the
warnings hold technical fields only. `dicomproc list` and `dicomproc info` print no
patient tags and no full paths. The tags they hide include:

* names and IDs;
* birth dates;
* study, series and acquisition dates and times;
* accession number;
* institution, physicians, operators and station;
* request and procedure-step attributes;
* free text (LT/UT), PN/DA/DT values, private tags and unknown elements.

The `--tags` dump masks the same tags. `dicomproc info --show-phi` prints them to
stdout only, after a warning line. The test `dicom_real_privacy` runs
list/info/`--tags` on the local studies and compares the output against
`local/phi_denylist.txt` (whole-token, case-insensitive). It reports only hit
counts, never the matched values.

## Tests

`tests/test_dicom.cpp` (ctest `dicom_*`) writes synthetic files covering:

* every native syntax and bit depth;
* sign extension and rescale;
* RLE (test-side PackBits encoder) and JPEG baseline (stb_image_write);
* GDCM-only syntaxes: the clear error without GDCM, and a GDCM transcode
  round trip with it;
* padding and range limits;
* enhanced CT with shuffled per-frame groups, per-frame rescale and a BOT;
* gantry tilt with resampling;
* irregular spacing, gaps, duplicates and mixed geometry;
* filtering (localizer, secondary capture, SR/KO/PR/PDF/RT/ECG, DICOMDIR,
  random files);
* ranking, block averaging, color conversion and PHI masking.

Real-data cases skip (exit code 77) when the data is absent. They cover:

* HU plausibility for `ct_temporal_a` and `ct_iac_b`;
* the 601/611 split;
* loading every stack of the local studies and of `testdata/`;
* built-in decoders compared with GDCM;
* scan speed;
* privacy.

The local and testdata roots come from `DV_LOCAL_DIR` and `DV_TESTDATA_DIR` (CMake
cache, derived from `DV_TEST_DICOM_DIR`).
