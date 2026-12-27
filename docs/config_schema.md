# Tissue configuration and presets (schema v2)

A *tissue configuration* tells the pipeline which image channels a study provides, how the
channels are normalized and which voxel-value ranges define each tissue class. Every
configuration that ships with the program is a *preset* in `config/presets/<id>.json`; all of
them are also compiled into the binaries, so the programs work without the source tree.

- List the presets and the auto-selection table: `dicomproc presets`
- Print one preset (channels, normalization, classes, ranges, notes, references):
  `dicomproc presets mr_spine` (`--json` prints the parsed configuration as schema v2 JSON)
- Use a preset: `dicomproc build <study> --out <dir> --preset ct_default`,
  `dicomview <study> --preset mr_brain`, viewer command `config.preset NAME`
- Use an ad-hoc file: `--config my.json` (CLI) or `config.load my.json` (viewer); a path given
  to `--preset` (anything containing `/` or ending in `.json`) works too.

Preset lookup order for an id: `$DV_PRESET_DIR/<id>.json`, `<exe dir>/../config/presets/<id>.json`,
`<source dir>/config/presets/<id>.json`, then the embedded copy. Aliases: `default`,
`tissues_default`, `lumbar`, `spine` -> `mr_spine`; `ct` -> `ct_default`.
`$DV_TISSUE_CONFIG` (a file path) overrides the default configuration of tools that have no
study context (benchmarks, the viewer's mesh-only mode).

## Shipped presets

| id | modality | region | status | channels (slot order) | normalization |
|----|----------|--------|--------|-----------------------|---------------|
| `mr_spine` | MR | spine | calibrated (lumbar) | T2, T1, STIR | `muscle_ratio` (posterior-40 % muscle on T1) |
| `mr_spine_cervicothoracic` | MR | spine | derived + local calib. | T2, T1, STIR | `muscle_ratio` (posterior-40 % muscle on T1) |
| `mr_generic` | MR | generic | derived + local calib. | T2, T1, STIR | `reference_tissue` / muscle |
| `mr_brain` | MR | brain | derived + local calib. | T2, T1, FLAIR | `reference_tissue` / white_matter (eroded core) |
| `mr_joint` | MR | joint | derived + local calib. | PD, PDFS, T1, T2 | `reference_tissue` / muscle |
| `mr_abdomen_pelvis` | MR | abdomen_pelvis | derived + local calib. | T2, T1 (T1C fallback), STIR | `reference_tissue` / muscle |
| `ct_default` | CT | any | literature + local calib. | HU, BONE (computed bone field, [ct_method.md](ct_method.md)) | `ct_hu` (identity) |

Every range carries a support label and literature reference keys; the tables, the derivation
of the MR ranges and the editing/override rules are in `docs/tissue_thresholds.md`, the
numbered reference list in `docs/references.md` and the per-study calibration results in
`docs/validation_data.md`.

`config/tissues_default.json` (schema v1) is kept as the legacy file of the original lumbar
program; it loads to exactly the `mr_spine` preset (same channels, ranges, priorities, colors,
spatial hints and normalization parameters; checked by the `presets_legacy_v1` test).

## Top-level keys

| key | type | required | meaning |
|-----|------|----------|---------|
| `version` | int | no (default 1 when absent) | `2` for this schema. v1 files (no `version`, `"channels": ["T2","T1","STIR"]`) still load. |
| `id` | string | v2 | Preset id, e.g. `mr_spine`. Written to `project.json` as `preset`. v1 files get `mr_spine`. |
| `label` | string | no | Display name. |
| `modality` | `"MR"` \| `"CT"` | no (default `"MR"`) | Data the preset is for. A project and its configuration must have the same modality. |
| `region` | string | no | `spine`, `brain`, `joint`, `abdomen_pelvis`, `generic`, `any`. `spine` enables the lumbar-specific anatomy (spatial hint masks, posterior-40 % muscle search, lumbar QC figures). v1 files get `spine`. |
| `description` | string | no | Free text. |
| `status` | string | no | Short validation status shown by `dicomproc presets` (at most 32 characters, e.g. `"derived + local calib."`). |
| `channels` | array | no (default T2, T1, STIR) | At most 4 entries (`kNumChannels`), strings (v1) or channel objects (below). The array index is the channel *slot*. |
| `normalization` | object | no | Normalization method and parameters (below). Default method: `ct_hu` for CT, `muscle_ratio` for MR. |
| `classes` | array | yes | Tissue classes (below). |
| `refs` | array | no | Preset-level reference list: one object `{key, citation, doi, pmid}` for every key cited anywhere in the preset (written by `tools/make_references.py --sync-presets`; checked by the `references_in_sync` test). |
| `segment` | object | no | Post-classification defaults (below). |
| `window_presets` | array | no | Named display windows (CT; below). |
| `display` | object | no | Default gray channel and window (below). |
| `ct_bone` | object | no | CT bone field (local half-maximum; below). Kept verbatim when the viewer saves a configuration. |
| `mr_bone` | object | no | MRI bone detection in the pipeline (below). Kept verbatim when the viewer saves a configuration. |

Unknown keys are ignored (and dropped when the viewer saves a configuration).

### `segment`: post-classification defaults

```json
"segment": {"morphOpenRadius": 0, "majorityRadius": 0, "minComponentMm3": 3, "componentFrac": 0, "minPresentChannels": 1}
```

| key | built-in default | range | meaning |
|-----|------------------|-------|---------|
| `morphOpenRadius` | 1 | 0-8 | Per-class binary opening radius (voxels); 0 = off. |
| `majorityRadius` | 1 | 0-3 | Majority (mode) filter radius; 0 = off. |
| `minComponentMm3` | 150 | >= 0 | Connected components of a class smaller than this volume are relabelled (speckle removal). |
| `componentFrac` | 0.002 | 0-1 | ... or smaller than this fraction of the class's largest component. |
| `minPresentChannels` | 2 | 1-4 | Constrained channels that must have data for a voxel to match a class. |

A missing key uses the built-in default. Command-line flags win over the preset:
`--morph R`, `--majority R` / `--no-majority`, `--min-component MM3` (alias `--min-mm3`;
`--min-component-voxels N` gives a voxel count instead), `--component-frac F`,
`--min-channels N`, `--no-connectivity`. The values used are logged (`classify options: ...`)
and stored in `project.json` under `options.segment`. `ct_default` uses light post-filtering
(0, 0, 3 mm3, 0, 1) because HU are quantitative; the MR presets keep the lumbar defaults
(1, 1, 150 mm3, 0.002, 2), so the lumbar regression is unchanged.

### `window_presets` and `display`

```json
"window_presets": [{"name": "lung", "label": "Lung", "center": -600, "width": 1500,
                    "support": "convention", "refs": ["RADIOPAEDIA_WINDOWING"], "notes": "..."}],
"display": {"gray_channel": "HU", "window": "soft_tissue"}
```

Window names are unique (case-insensitive), `width` > 0, `support` is a support label (below).
`display.gray_channel` must name a channel; `display.window` is `auto` (percentile window) or a
window preset name. `ct_default` ships 17 windows (brain, subdural, stroke, temporal bone,
soft tissue, mediastinum, liver, lung, bone, ..., `full` 1000/4200).

## Channels

```json
{"name": "STIR", "units": "x muscle", "display_range": [0, 8], "accept": ["STIR", "T2FS", "PDFS"], "notes": "..."}
```

| key | meaning |
|-----|---------|
| `name` | Channel name (unique, case-insensitive everywhere: `--stack NAME=ID`, `tissue.range`, `slice.channel`, `histogram --channel`). Files are `ch_<NAME>.nii.gz` (raw) and `norm_<NAME>.nii.gz` (normalized). |
| `units` | Units of the *normalized* values, shown next to probe values, histograms and range editors (`x muscle`, `x white matter`, `HU`). |
| `display_range` | `[lo, hi]` default value axis of the viewer range editor/histogram and of `dicomproc histogram` (signed; e.g. `[-1100, 3100]` for HU). |
| `accept` | Source *roles* that may fill this slot, in priority order. An empty list means the slot is never filled from a stack of the study; it is a computed channel (the CT `BONE` field) or stays empty. |
| `notes` | Free text. |

A string entry (`"T2"`, v1 style) expands to built-in defaults: `STIR` accepts
`[STIR, T2FS, PDFS]`; `HU` has units `HU`, display range `[-1100, 3100]` and accepts `[CT]`;
`BONE` has units `HU` and accepts nothing; any other name accepts only its own role and has
units `x muscle`, display range `[0, 8]`.

### Channel roles

Every scanned image stack gets one role (`modality.h: stack_role`, shown by `dicomproc build -v`
and in the viewer's series picker). Roles a channel can accept:

| role | how it is recognised (first match wins) |
|------|------------------------------------------|
| `STIR` | inversion time 100-250 ms, or description contains `stir` / `tirm` |
| `FLAIR` | TI >= 1500 ms with TE > 60 ms (or no TE), or `flair` in the description with TE > 60 ms |
| `T1` | TR < 1000 ms and TE < 30 ms; IR-prepared with TI > 250 ms and TE < 30 ms (MPRAGE); without timing tags the T1 keywords (`t1`, `mprage`, `spgr`, `bravo`, `tfe`, `vibe`, `lava`, ...) |
| `T1C` | a T1 with contrast keywords (`+c`, `post gad`, `contrast`, tokens `post`, `gad`, `gd`, `ce`, ...) or a ContrastBolusAgent; "w/o", "without", "pre contrast", ... cancel it |
| `T1FS` | a T1 with fat-suppression keywords (`fs`, `fat sat`, `spair`, `spir`, `chess`, `water`, ...) |
| `T2` | TE > 60 ms (not IR); without timing tags the T2 keywords (`t2`, `cube`, `space`, `vista`, `fse`, `tse`) |
| `T2FS` | a T2 with fat-suppression keywords |
| `PD` | TR >= 1000 ms and TE < 60 ms (not IR); without timing tags `pd`, `proton dens`, `pdw` |
| `PDFS` | a PD with fat-suppression keywords |
| `CT` | Modality CT, not excluded (below) |
| `OTHER` | anything else: Dixon fat-only and opposed-phase images, T2*-weighted gradient echo (TR < 1000 ms, TE 15-30 ms with `gre`, `t2*`, `swi`, `medic`, `merge`, `ffe`, ... or GE/FE scanning sequence), unusual timing |

Dixon / IDEAL outputs: the in-phase image is a plain `T1`, the water image `T1FS`. Proton-density
reference scans of perfusion protocols (`pd ref`, TR < 1000 ms, TE < 10 ms) are `PD`. Dynamic
contrast series (`dyn`, `dce`, `twist`, `tricks`, `disco`, `perfusion`, `views`, token `perf`)
are `T1C` even for the pre-contrast phase, so an anatomical T1 is preferred for the T1 slot.

Excluded roles (never used for a channel): `LOCALIZER` (ImageType LOCALIZER or `localizer`,
`scout`, `survey`, `3-pl`, `tri-pilot`, `loc`, `pilot`), `CALIBRATION` (`calib`, `asset cal`,
`coil sens`, `refscan`, `prescan`, ...), `DWI`, `ADC`, `TRACE` (diffusion images and maps),
`SECONDARY` (CT ImageType SECONDARY: secondary captures and reformats; a SECONDARY stack stored
with the CT / Enhanced CT image SOP class, with geometry, >= 8 slices and no reformat/MPR/MIP
keyword stays usable). CT stacks are also excluded for `dose`/`report`/`screen save`
descriptions and below 8 slices or a 64 x 64 matrix; when no CT stack qualifies, the best stack
excluded only for its size (>= 2 slices) is used with a warning.

Within the stacks of the best accepted role the original lumbar ranking is kept (3-D over 2-D,
resolution, overlap with the reference channel). CT slots take the best CT stack:
ImageType ORIGINAL before DERIVED, then slices x matrix area, axial, the smallest voxel volume
and the lower stack id. `--stack NAME=ID` (repeatable; `--t2/--t1/--stir ID` are aliases)
forces a stack for a channel, bypassing the role check. If no MR channel can be filled, the
largest usable MR stack becomes the first channel with "contrast unknown" (QC not applicable).

## Normalization

`"normalization": {"method": ..., ...}`. The report (`project.json` -> `qc`, `dicomproc build`
summary, `dicomproc stats`) records `method`, `reference`, `ref_channel`, `fallback`,
`noise_floor[4]`, `ref_raw[4]` (the divisor per slot), the QC values, `qc_applicable`,
`qc_pass` and `warnings`.

### `muscle_ratio` (MR; `mr_spine`)

Per channel *n = (I - noise floor) / median(muscle)*; the muscle median is 1.0 in every channel.
Noise floor: median of the lowest 20 % of finite voxels outside the body mask. Muscle: on the
reference channel's smoothed body histogram, the fat mode and the muscle mode at
`muscle_center_frac_of_fat` of it, a +- `mode_halfwidth_frac` window, erosion, the largest
connected component; when `region` is `spine` only the posterior `posterior_fraction` (default
0.40) of the body is searched. The same voxels give the medians of all channels. Bit-identical
to the original lumbar program.

| key | default | meaning |
|-----|---------|---------|
| `reference_channel` | `T1` | Channel the muscle is searched on (then T1, PD, T2, FLAIR, STIR, any). |
| `muscle_finder.histogram_bins` | 256 | |
| `muscle_finder.range_percentiles` | [1, 99.5] | Histogram range. |
| `muscle_finder.fat_mode_min_count_frac` | 0.15 | Minimum height of the fat mode (fraction of the maximum). |
| `muscle_finder.muscle_center_frac_of_fat` | [0.25, 0.65] | Muscle mode search window relative to the fat mode. |
| `muscle_finder.mode_halfwidth_frac` | 0.15 | Muscle voxel window around the mode. |
| `muscle_finder.posterior_fraction` | 0.40 | Spine region only. |
| `muscle_finder.trim_mad`, `trim_rounds` | 1.5, 2 | MAD trimming of the reference voxels. |
| `qc.csf_over_muscle_T2_p99` | [4, 30] | Optional: QC range of P99(CSF in canal on T2) / muscle (spine, needs a T2 channel). |
| `qc.fat_over_muscle_T1` | [2, 3.5] | Optional: QC range of fat mode / muscle on the reference channel. |
| `alt_T2_reference` | disabled | `{enabled, csf_to_muscle_ratio}`: T2 referenced to CSF P99 instead of muscle. |

Other keys (`units`, `bias_correction`, `body_mask`, `noise_floor`, `notes`, ...) are
documentation only.

### `reference_tissue` (MR)

Same noise floor and division as `muscle_ratio`; `reference` selects the reference tissue:

- `muscle`: the muscle finder above over the whole body mask (no posterior constraint unless
  `region` is `spine`).
- `white_matter`: WhiteStripe-like (Shinohara et al., NeuroImage Clin 2014). On the reference
  channel (default T1) the smoothed body histogram is searched for large modes (>=
  `white_matter.min_peak_frac` of the maximum, default 0.10) inside the body eroded in-plane by
  `white_matter.core_erosion_mm` (default 15 mm; used when the core keeps >= 20 % of the body;
  excludes scalp fat and skull). T1-like channels: the brightest
  such mode below the top `exclude_top_frac` (0.05) tail; T2/FLAIR: the darkest mode above the
  `t2_min_percentile` (15). Reference voxels: +- `halfwidth_frac` (0.05) of the mode; at least
  500 voxels.
- `percentile`: per channel the median of the body voxels between the percentiles
  `percentile.range` (default [40, 60]). Used directly, QC is "not applicable".

Muscle finder retry: when no muscle mode lies below the fat mode (muscle-dominated fields of
view with surface-coil bias, e.g. the shoulder), the brightest mode holding at least a quarter
of `fat_mode_min_count_frac` is taken as fat and the search is repeated (QC warning "weak fat
mode"). Studies that passed the first search are unaffected.

If the configured reference tissue is not found the pipeline falls back to `percentile`, sets
`fallback`, adds a QC warning and marks QC as failed (FLAGGED), so such projects are visible.

### `ct_hu` (CT)

Identity: normalized value = HU (NaN, i.e. no coverage, preserved). No bias-field correction;
no denoising unless `--ct-denoise` is given. Body mask: HU > `body_threshold_hu` (default
-400) on a ~1 mm grid, 3-D closing (radius 2), hole filling (internal air belongs to the body),
largest connected component, boundary refined at full resolution.

## Classes

```json
{"id": 9, "name": "cortical_bone", "label": "Cortical bone", "color": [245, 245, 240],
 "opacity": 0.9, "visible": true, "enabled": true, "priority": 90,
 "ranges": {"HU": [700, 3000]}, "spatial": "inside_body",
 "notes": "...", "refs": []}
```

| key | default | meaning |
|-----|---------|---------|
| `id` | required | Label value 0-254, unique. 0 is the background/unlabelled class. |
| `name` | required | Machine name, unique (`tissue.*` commands, mesh names, exports). |
| `label` | name | Display name. |
| `color` | [200,200,200] | RGB 0-255. |
| `opacity`, `visible` | 1, true | Viewer display defaults. |
| `enabled` | true | `false`: the classifier never assigns the class (kept for documentation and the editor). |
| `priority` | 0 | Higher wins where several classes match a voxel. |
| `ranges` | {} | Per channel name: `[lo, hi]` (inclusive). |
| `spatial` | "" | Spatial hint (below). |
| `allow_single_channel` | false | The class may match with a single channel having data (for classes with a restrictive spatial hint). |
| `support` | "" | How the range is supported: one label for all channels or `{channel: label}`. Labels: `direct` (value measured in the cited study), `derived` (computed from cited measurements, e.g. relaxation times through a signal equation), `convention` (common clinical practice / textbook value), `local_calibration` (set on the validation studies; the note names the study and what was observed). Unknown labels are load errors. |
| `connectivity` | none | Connected-region rule (below). |
| `mesh_field` | "" | Mesh the class from a scalar field instead of its label: a channel name (CT `BONE`) or a project field (`field_BONE.nii.gz`, MR). Below. |
| `mesh_iso` | field default | Surface level of `mesh_field` (CT BONE 0, MR field 0.5). |
| `mesh_dilate` | 2 | Voxels (1..8): the field surface is extracted only within the class region dilated by this many voxels (26-neighbourhood). |
| `field_band_mm` | 0 | With `mesh_field`: the range on the field channel applies only within this distance of the bone exterior (below). |
| `field_fallback` | "" | With `mesh_field`: class for voxels in the class ranges that fail the field range next to the accepted bone (below). |
| `post_filter` | true | `false`: voxels the range classification and the connectivity rules gave the class are restored after the opening, majority filter and speckle removal (thin layers such as knee cartilage on the bone, `mr_joint`). Not applied while the class's bone spatial hint is ignored (no usable MRI bone detection). |
| `assigned_by` | "" | `"mr_bone"`: the range classifier never assigns the class; only the MRI bone detection does (the `cortical_bone` class of the MR presets). |
| `notes`, `refs` | "", [] | Documentation; `refs` holds reference keys of `docs/research/threshold_sources.json` (list: `docs/references.md`). |

### `connectivity`: class kept only in qualifying connected regions

```json
"connectivity": {"with": ["internal_air"], "min_component_mm3": 50000, "min_class_mm3": 30000,
                 "min_fraction": 0.5, "require_with_mm3": 0, "fallback": "internal_air"}
```

After the range classification (before morphology), the voxels of the class and of the `with`
classes form 6-connected components. A component keeps the class only if its total volume is
>= `min_component_mm3`, its class volume >= `min_class_mm3`, the class fraction >=
`min_fraction` and the volume of `with` voxels >= `require_with_mm3`. Rejected class voxels are
re-matched against the other classes (excluding this one), or set to `fallback` when given.
Rules run in descending class priority. `ct_default` uses it for lung (large air-containing
regions only: no lung in sinus, mastoid or bowel-gas rims) and for cancellous bone (must touch
>= 500 mm3 of cortical bone, otherwise contrast-enhanced tissue). `--no-connectivity`
disables the rules.

### `mesh_field`: meshes on the zero level of a field

A class with `mesh_field` is meshed with marching cubes on the scalar

    g = s * max(|f - iso|, eps),  s = +1 inside the class label, -1 elsewhere,

evaluated inside the class region dilated by `mesh_dilate` voxels (outside: g < 0). Where the
label and the field agree (f >= iso exactly on the labelled side of an edge) g = f - iso, so the
vertex is the linear interpolation of the field crossing: the surface is the field level, not the
voxel staircase of the label. Where they disagree (a label boundary with another class, e.g.
cancellous / cortical bone) the vertex falls between the two voxels as for a label mesh. Vertices
on consistent edges are locked: Taubin smoothing moves only the others, so the mesh stays on the
field. Very large surfaces (more than 3 x `--max-triangles`) are extracted on a point-sampled
coarse grid (no locking), and decimation may move vertices. The build log reports per mesh the
field, the level and the fraction of vertices on the field crossing. When the named field is
not available (e.g. `--ct-bone off`) the class falls back to its label mesh.

Used by `ct_default` (`cancellous_bone`, `cortical_bone`: BONE = 0, the half-maximum surface)
and the MR presets (`cortical_bone`: field_BONE = 0.5, the smooth bone envelope).

### `field_band_mm` and `field_fallback`: the field shapes the boundary only

With a range on the field channel (CT: `"BONE": [0, null]`) a class is restricted to the
half-maximum bone. Trabecular bone inside a vertebra or the skull diploe can lie below the local
threshold set by its own cortex, so the field alone would remove the bone interior. After the
range classification, voxels that match all other ranges of the class (HU 150..700 for
cancellous bone), do not carry a higher-priority label, and lie deeper than `field_band_mm`
inside the filled union of the class, its connectivity `with` classes, the classes meshed from
the same field and those candidates (3-D cavities and per-slice holes in all three orientations
filled) get the class. The field range therefore only decides the outer band, where the
half-maximum surface lies.

`field_fallback` (applied after the connectivity rules) gives the named class to voxels that
match the other ranges, fail the field range and lie within max(`field_band_mm`, 2 x the coarsest voxel size) of the
accepted bone: the partial-volume layer just outside the half-maximum surface (median about
165 HU on the test studies) becomes soft tissue instead of contrast-enhanced tissue. Rejected
connectivity components are not near accepted bone, so enhanced vessels keep their next matching
class. For the connectivity rule of such a class, field-failed voxels in the other ranges also
connect the union (they count in no volume), so a thin cortex blurred below the half-maximum
does not split a bone into pieces.

### `ct_bone`: CT bone field

```json
"ct_bone": {"method": "local_halfmax", "channel": "BONE", "source": "HU",
            "r_peak_mm": 0.8, "r_bg_mm": 1.0, "sigma_peak_mm": 0.15, "bg_sigma_mm": 0.25, "sigma_t_mm": 0.4,
            "bg_lo_hu": -1000, "bg_hi_hu": 100, "floor_hu": 200, "ceil_hu": 900, "level_hu": 226,
            "noise_floor": true, "noise_target_hu": 40, "floor_k_sd": 4, "noise_box_mm": 40}
```

After normalization the field of `source` (`docs/ct_method.md`) is stored in the `channel` slot
(ch = norm, units HU: "HU above the local threshold", > 0 = bone). `method`: `local_halfmax`
(default), `global` (field = HU - `level_hu`) or `off` (the channel stays absent; ranges on it
are dropped, so the bone classes use their HU ranges and label meshes). Without the block the
defaults above apply (noise floor on). Command line: `--ct-bone local_halfmax|global|off`,
`--ct-bone-level HU`, `--ct-bone-floor HU`, `--ct-bone-ceil HU`, `--ct-bone-noise-floor on|off`,
`--ct-bone-params rpeak,rbg,sigma_t` (mm). The GPU is used per the compute policy kernel
`ct_bone` (`dicomproc bench`), else the CPU (z slabs with an exact halo, bounded memory).

### `mr_bone`: MRI bone detection

```json
"mr_bone": {"classes": true, "field": true, "refine": true, "refine_mm": 5, "refine_min_ratio": 0.5,
            "min_marrow_cm3": 20, "spine_overlap": 0.25, "marrow_class": "marrow_fatty", "cortex_class": "cortical_bone",
            "keep_classes": ["marrow_edema", "posterior_elements"], "adjacent_mm": 3,
            "field_name": "BONE", "field_iso": 0.5, "grid_mm": 1.0,
            "channels": {"t1": "", "t2": "", "fs": "", "pd": ""}, "params": {"cortexMaxMm": 4}}
```

`mr_bone_detect` (`docs/mri_bone.md`) runs after normalization when `classes` or `field` is on,
or when a range class uses a bone spatial hint. Each feature is an independent toggle:

* `classes` (`--mr-bone-classes on|off`): the detected marrow space and cortex override the
  labels at the end of the classification (after the post-filters, so a one-voxel cortex
  survives). Priority rule: (1) voxels of `keep_classes` (default: the other `*marrow*` classes
  and `posterior_elements`; the spine presets add discs, CSF and cord) and voxels outside the
  body are never changed; (2) marrow space -> `marrow_class` (default: the first class named
  `*marrow*` that is not edema / red marrow); (3) cortex -> `cortex_class` (default
  `cortical_bone`; the codes are disjoint, so marrow wins over cortex); (4) `refine`: voxels of
  the marrow class farther than `refine_mm` from the bone envelope and voxels of the cortex
  class outside the cortex are re-classified without those classes. Refinement is skipped when
  the detected marrow space is smaller than `refine_min_ratio` x the range-based marrow class
  (partial detection).
* `field` (`--mr-bone-field on|off`): `field_BONE.nii.gz` (smooth bone envelope, surface at
  `field_iso`) is written and classes with `mesh_field: "BONE"` are meshed from it.
* Bone hints are always available when the detection ran: `inside_bone`, `outside_bone`,
  `inside_marrow`, `inside_bone_cortex`, `adjacent_to_bone` (within `adjacent_mm` of the bone
  envelope).

Spine presets (spine anatomy masks with a detected canal): bone components (26-connected bone
envelope) with less than `spine_overlap` (0..1, default 0.25, 0 = off) of their voxels in the
vertebral bodies or the spinal column band are dropped before the gate, and the field is
recomputed from the kept envelope (`bone.mr.spine_filter`: overlap, kept, dropped, dropped_cm3).
A detection with a marrow space below `min_marrow_cm3` is not used (log and project.json
`bone.mr.skipped`): no override, no field, and bone hints are ignored (range classification as
without the detection). `grid_mm`: the detection runs on a grid with voxels of at least this
size (integer factors of the project grid; channels box-averaged, the masks and the field
interpolated back), because its parameters are calibrated at about 1 mm. `params` sets
`MrBoneParams` fields by name (`--mr-bone-param NAME=VALUE`, repeatable; e.g. `marrowGrowMm`,
`cortexMaxMm`, `rimAdaptFrac`, `minShellVox`, `fillSlices`, `edgeKeepMm3`, `marrowFsMinRel`).
Without the block the detection is off.

### Ranges and open ends

- Values are signed and in the units of the normalized channel (HU for CT): `[-1000, -900]` is a
  valid range.
- An open end is JSON `null`: `[3000, null]` = 3000 HU and above, `[null, -950]` = below -950 HU,
  `[null, null]` = any value (but the channel must have data, see below). Internally open ends
  are stored as -1e30 / +1e30 (`kOpenRange`); the viewer shows and accepts them as `-inf`/`inf`
  (`tissue.range fat HU -inf -30`).
- There is no other sentinel: a negative `hi` is a real negative upper bound. (The original
  program treated `hi < 0` as "open"; v1 files never used that, they use `null`.)
- `"T2": null` or a missing key: the channel is unconstrained for the class.
- `lo > hi`, unknown channel names and duplicate ids/names are load errors.

A voxel matches a class when every constrained channel with data is inside its range and at
least `min(--min-channels (default 2), #constrained channels, #channels of the study)` of the
constrained channels have data. Channels without data (NaN: outside a stack's coverage) are
unconstrained. Ranges are matched to the data by channel *name*, so a configuration whose
channel order differs from the project's still classifies correctly.

### Spatial hints

`inside_body`, `outside_body`; spine-specific (need `region: spine` or the hint itself; the
masks are computed from the T2/T1/STIR channels): `inside_canal`, `inside_canal_below_conus`,
`outside_canal`, `inside_disc`, `inside_vertebral_body`, `outside_vertebral_body`,
`outside_spine`, `spine_region`, `posterior_arch`, `anterior_to_vertebral_body` (lumbar
anatomy: vertebral bodies, discs and the conus are detected), and the level-independent hints
used by `mr_spine_cervicothoracic`: `inside_canal_any` (the whole canal, no conus split),
`inside_spinal_column` (a band 30 mm deep and +-20 mm wide in front of the canal along its
whole length: vertebral bodies and discs), `outside_spinal_column` (neither that band nor the
canal). Presets without spine anatomy use only the body mask.

MRI bone hints (any region; need the `mr_bone` detection, see above): `inside_bone` (bone
envelope), `outside_bone`, `inside_marrow` (marrow space), `inside_bone_cortex` (envelope minus
marrow space), `adjacent_to_bone` (within `mr_bone.adjacent_mm` of the envelope; `mr_joint`
cartilage). Without a usable detection these hints are ignored.

## Preset auto-selection

`dicomproc build` and `dicomview` choose the modality and preset unless `--modality`,
`--preset` or `--config` is given (`select_preset` in `src/core/modality.cpp`; the reason is
logged and stored in `project.json` as `modality_reason` / `preset_reason`):

1. **Modality**: CT if the CT image stacks hold more voxels (rows x cols x slices) than the MR
   stacks, otherwise MR. An explicit `--preset`/`--config` with `--modality auto` sets the
   modality to the preset's; an explicit modality that contradicts the preset is an error.
2. **CT** -> `ct_default`.
3. **MR**: keywords are matched against the BodyPartExamined value that covers the most voxels
   of the usable (non-excluded) stacks first; if none matches, against the series descriptions
   and protocol names (the preset matched by the most series wins); if none matches, the field
   of view of the largest stack decides.

| preset | keywords (whole token; keywords of >= 5 characters also match as substrings) |
|--------|---------------------------------------------------------------------------------|
| `mr_spine_cervicothoracic` | CSPINE TSPINE C-SPINE T-SPINE CSP TSP CERVICAL THORACIC CTSPINE WSPINE |
| `mr_spine` | LSPINE SPINE L-SPINE LUMBAR SACRUM COCCYX MYELO LSP |
| `mr_brain` | BRAIN HEAD NEURO CEREBR IAC PITUITARY SELLA SKULL |
| `mr_joint` | KNEE SHOULDER HIP ANKLE WRIST ELBOW EXTREMITY EXTREM JOINT FOOT HAND FINGER THUMB TOE FOREARM THIGH MSK ARTHRO |
| `mr_abdomen_pelvis` | ABDOMEN ABD PELVIS PELVIC PROSTATE LIVER KIDNEY RENAL PANCREAS MRCP UTERUS RECTUM BLADDER ENTEROGRAPHY ADRENAL |
| field of view <= 180 mm | `mr_joint` |
| field of view >= 350 mm | `mr_abdomen_pelvis` |
| otherwise | `mr_generic` |

The table is checked in the order shown (cervical/thoracic keywords before the generic `SPINE`;
a body part matching both spine and brain keywords selects a spine preset). Examples: BodyPartExamined `LSPINE` -> `mr_spine`; no body part and
descriptions "AX FLAIR brain" -> `mr_brain`; "hippocampus" does not match `HIP` (token-only
keyword) and falls through to the field-of-view rule.

## Project files (`project.json`, version 2)

Keys added by schema v2 projects: `modality`, `modality_reason`, `preset`, `preset_reason`,
`channel_order` (names by slot, including absent placeholder channels), `channel_units`,
`channels` (per present channel name: the source stack description), `qc.method`, `qc.reference`, `qc.ref_channel`,
`qc.fallback`, `qc.ref_raw`, `qc.qc_applicable`, `qc.warnings`. Older projects without
`channel_order` load with the names of their `tissues.json` channels (T2, T1, STIR for the
lumbar program), modality MR, and `qc.muscle_ref_raw` read as `ref_raw`.

Bone processing adds `bone` and `fields`. `bone.ct`: method, channel, units, `params` (all
`ct_bone` values used), `computed`, `floor_used_hu`, `noise` (`noise_sd_hu`, `soft_mean_hu`,
`samples`, `raised`), `gpu`, `slabs`, `halo_slices`, `r_peak_vox`, `r_bg_vox`, `seconds`,
`bone_volume_cm3` (BONE > 0 inside the body). `bone.mr`: `classes`, `field`, `refine`,
`marrow_class`, `cortex_class`, `computed`, `skipped` (reason), `mode`, `marrow_cm3`,
`marrow_space_cm3`, `cortex_rim_cm3` (dark rim), `cortex_cm3` (envelope minus marrow space),
`envelope_cm3`, `marrow_components`, `edge_components_dropped`, `fill_added_cm3`,
`min_shell_cm3`, `cortex_dark_threshold_t1_t2_fs_pd`, `fs_fat_threshold`, `seconds`, `params`
(every detection parameter). `fields`: `[{name, file, iso}]`, e.g. `{"name": "BONE", "file":
"field_BONE.nii.gz", "iso": 0.5}` (MR) or `{"name": "BONE", "file": "ch_BONE.nii.gz", "iso": 0}`
(CT). MR projects with a detection also store `bone_mask.nii.gz` (uint8: 1 marrow, 2 marrow space,
3 cortex).

## Composition report (`dicomproc analyze`)

`dicomproc analyze <project> [--json] [--out FILE]` reads a built project and reports the body
volume, the unlabelled volume inside the body and, per class, voxels, volume (cm3), percent of
the body, and per channel mean, SD and P5/P25/P50/P75/P95 (percentiles from up to 400 000
samples per class). CT adds the cortical-like (HU > 700) and cancellous-like (150-700 HU)
volumes and body percentages, the cortical fraction of bone, a robust noise estimate (MAD of the
6-neighbour residual) and the HU SD inside fat. MR adds the normalization method, reference
tissue and channel, fallback flag, QC result and warnings, and (muscle reference) the median of
each fat-suppressed channel over fat-like voxels (T1 >= 2 x muscle; > 1.5 is reported as
incomplete fat suppression).
