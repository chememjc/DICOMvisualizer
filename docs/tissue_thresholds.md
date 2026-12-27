# Tissue thresholds

This document lists the tissue-class ranges of every shipped preset, says how each range is
supported, explains the normalization that gives MR ranges their units, and describes how to
edit or override thresholds. Reference keys (e.g. `GEVENOIS1995`) resolve in
`docs/references.md`; the per-study results behind every `local_calibration` value are in
`docs/validation_data.md`. The tables below are generated from `config/presets/*.json`; the
JSON files are the source of truth.

## Support labels

Every class range (per channel) and every CT window preset carries one label:

| label | abbreviation | meaning |
|-------|--------------|---------|
| `direct` | D | The value or bound is reported in the cited study (e.g. fat -190..-30 HU in CT body-composition work; cortical bone T2* < 1 ms on UTE). |
| `derived` | Dv | Computed from cited measurements, e.g. MR signal ratios from published T1/T2 relaxation times through a signal equation, or HU bounds derived from tissue-equivalent calibration data. |
| `convention` | C | Common clinical practice or textbook value without a single measuring study (window settings, fluid near 0 HU, the reference tissue = 1.0 by definition). |
| `local_calibration` | L | Set or adjusted on the validation studies; the class note names the study and what was observed. |

## Normalization

### CT: `ct_hu`

Hounsfield units are already a calibrated scale (water 0 HU, air -1000 HU; Hounsfield 1973), so
the normalized value is the HU value itself. Only the body mask needs a threshold: voxels above
-400 HU (local calibration: the air/skin partial-volume edge lies around -400..-500 HU), closed,
holes filled in 3-D and per slice (so the airways and lungs belong to the body even when the
trachea leaves the field of view), largest component.

### MR: ratio to a reference tissue

MR intensities have no absolute scale, so every channel is divided by the median signal of a
reference tissue found automatically in the same study, after subtracting the noise floor
(median of the lowest 20 % of voxels outside the body):

- **Muscle** (`mr_spine`, `mr_spine_cervicothoracic`, `mr_joint`, `mr_abdomen_pelvis`,
  `mr_generic`): on the T1 channel, the fat mode of the body histogram is found and the muscle
  mode at 0.25-0.65 of it; the eroded largest connected component of voxels within +-15 % of
  the muscle mode (posterior 40 % of the body for spine presets) is the reference. Muscle =
  1.0 in every channel; units "x muscle". QC: fat / muscle on T1 within 2-3.5, and for spine
  presets the CSF P99 in the canal on T2 within 4-30 x muscle.
- **White matter** (`mr_brain`): WhiteStripe-like (Shinohara 2014): the white-matter mode of
  the body histogram searched inside the body eroded in-plane by 15 mm (scalp fat and skull
  excluded); units "x white matter".
- **Percentile** fallback: the median of the body voxels between P40 and P60, used when the
  reference tissue is not found. The project is then flagged for review (QC FLAGGED); the
  ranges assume a tissue reference and should not be trusted.

### How the MR ranges were derived

`docs/research/threshold_sources.json` (`mr_ratios`) lists, per tissue, the signal ratio to
muscle predicted by the spin-echo model *S = PD (1 - e^(-TR/T1)) e^(-TE/T2)* (STIR:
*S = PD |1 - 2e^(-TI/T1) + e^(-TR/T1)| e^(-TE/T2)* with TI = 0.693 T1(fat)) for T1w SE
500/15 ms, T2w FSE 4000/100 ms, PD 2500/15 ms, from published relaxation times at 1.5 T and
3 T (Bottomley 1984, de Bazelaire 2004, Jordan 2013, Stanisz 2005, Wansapura 1999, Bojorquez
2017), widened x0.8 / x1.25 for the spread of relaxation times. Assumptions and what was
changed on real data:

1. **T1 and PD ranges are `derived`** from these ratios (lower/upper bounds placed between the
   model intervals of neighbouring tissues). The T1 model holds well on spin-echo T1 images:
   observed fat/muscle was 2.2-3.7 across the studies (model 2.1-3.6).
2. **T2, STIR and FLAIR ranges are `local_calibration`.** Real fluid-sensitive ratios are
   strongly compressed versus the model: CSF or joint fluid were 2-9 x muscle instead of 16-35
   (fast spin echo with long echo trains, shorter effective TE, partial volume, coil bias), and
   fat is bright on fast spin echo (J-coupling) at 5-6 x muscle. The bounds are therefore set
   from the observed values of the validation studies, named in each class note.
3. **Gradient-echo T1** (Dixon in-phase, VIBE) gives lower fat ratios (about 2.3) than spin
   echo; `mr_abdomen_pelvis` uses a fat lower bound of 1.8 (local calibration).
4. **White-matter units** (`mr_brain`): model ratios to muscle are divided by the white-matter
   ratio (e.g. GM/WM on T1 about 0.84, CSF/WM about 0.46).
5. **Cortical bone, tendon and air** have T2* below about 1 ms and give no signal at
   conventional echo times (Reichert 2005, Du 2010, Robson 2003): `low_signal` classes are
   `direct` near-zero bounds; they cannot separate bone cortex from air or flow voids.
6. `mr_spine` ranges are the calibrated values of the original lumbar program and are kept
   unchanged (the lumbar regression test requires identical voxel counts); only support labels
   and references were added.

Every MR preset has bone classes: fatty marrow, red marrow / marrow edema (disabled where it is
not separable from other tissue without a bone mask) and cortex / low signal.

## Editing and overriding thresholds

- **Inspect**: `dicomproc presets <id>` prints channels, ranges with support labels,
  connectivity rules, window presets and the references; `--json` prints the parsed
  configuration.
- **One-off change**: copy a preset (`dicomproc presets <id> --json > my.json`), edit ranges,
  priorities, `enabled` flags or the `segment` block, and use `dicomproc build <study> --config
  my.json` or `dicomproc segment <project> --config my.json` (re-classification only, no
  re-normalization). In the viewer: `tissue.range <class> <channel> <lo> <hi>` (use `-inf`/`inf`
  for open ends), `config.save`, `config.load`.
- **Post-filtering from the command line**: `--morph R`, `--majority R`, `--no-majority`,
  `--min-component MM3`, `--min-component-voxels N`, `--component-frac F`, `--min-channels N`,
  `--no-connectivity` override the preset's `segment` block and connectivity rules.
- **Changing a shipped preset**: edit `config/presets/<id>.json`, add `support` and `refs` for
  every changed range (new reference keys go into `docs/research/threshold_sources.json`), run
  `python3 tools/make_references.py --sync-presets` and `python3 tools/make_references.py`
  (regenerates `docs/references.md`), re-run `cmake` (presets are embedded at configure time),
  then run `ctest -L data` and update `tests/data_expectations.json` and
  `docs/validation_data.md` if the class volumes change on purpose. Do not change `mr_spine`
  ranges: `presets_lumbar_*` compares voxel counts with `tests/baselines`.
- **Preset directory**: `$DV_PRESET_DIR/<id>.json` overrides the shipped and embedded copies
  without rebuilding.

## Preset tables

Ranges are `lo..hi` in the normalized units of each channel (`-inf`/`inf` = open end; `-` =
channel unconstrained). Priority: the highest-priority matching class wins. Support per channel
uses the abbreviations above. "connectivity rule": the class is only kept in qualifying
connected regions (see `docs/config_schema.md`). "mesh: BONE = x": the class mesh is the level x
of the bone field (CT: the BONE channel, `docs/ct_method.md`; MR: `field_BONE`, `docs/mri_bone.md`).
"band", "fallback": `field_band_mm` / `field_fallback` (the BONE range shapes only the outer
band of the bone; the partial-volume layer outside it becomes the fallback class). "assigned by
mr_bone": the class has no ranges and is set by the MRI bone detection. "no post-filter":
`post_filter: false`.

Known limitations of the presets that the ranges cannot fix:

- `mr_generic` on breast MRI: the fat-suppressed channel of the public breast study is not
  nulled (fat FS 1.0-1.3 x muscle), so fat and fibroglandular tissue overlap on it and 90 % of
  the body stays unlabelled (QC flagged); a dedicated breast preset would need a Dixon or a
  well-suppressed series.
- `mr_abdomen_pelvis`: T2, T1 and STIR of the abdomen are separate breath-holds and are not
  registered (resampling is in world space only), so organ borders are misaligned between the
  channels and many border voxels match no class (74 % unlabelled on the Dixon study).
- `mr_abdomen_pelvis` on prostate MRI: the T1 series does not cover the posterior muscle that
  the muscle finder uses; with `normalization.t2_muscle_fallback` the reference comes from the
  most populated T2 mode between the body P5 and P60 (pelvic floor and obturator muscles) and
  T1 is normalized by its median in that band. The T2 muscle mask is small (1.6 cm3 on the
  public prostate study) and T1 fat / muscle is 6.0 (expected 2.0-3.5), so the study stays QC
  flagged; the abdominal organ classes (liver, kidney) mostly disappear from the pelvis with
  the muscle reference (liver 90 -> 7 cm3).

### `ct_default`: CT (any body region), status literature + local calib.

CT tissue classes by Hounsfield units for any body region. Ranges and window presets carry literature references (docs/references.md) and a support label (direct, derived, convention, local_calibration; docs/tissue_thresholds.md). Light post-filtering only (CT is quantitative): no majority filter, no opening, 3 mm3 speckle removal; connectivity rules for lung and cancellous bone.

Normalization `ct_hu` on -; units: Hounsfield units (identity). Post-filtering: opening 0, majority 0, speckle 3 mm3, component fraction 0, min. channels 1.

| id | class | en. | prio | HU | BONE | support | spatial | refs |
|---|---|---|---|---|---|---|---|---|
| 0 | background | yes | 0 | - | - | C | outside_body | HOUNSFIELD1973 |
| 1 | internal_air | yes | 45 | -inf..-500 | - | HU C | inside_body | HOUNSFIELD1973, GEVENOIS1996 |
| 2 | lung (connectivity rule) | yes | 50 | -950..-500 | - | HU C | inside_body | GEVENOIS1995, GEVENOIS1996 |
| 3 | fat | yes | 65 | -190..-30 | - | HU D | inside_body | AUBREY2014, MITSIOPOULOS1998, KVIST1988, LAMBA2014 |
| 4 | fluid | yes | 70 | -10..15 | - | HU C | inside_body | HOUNSFIELD1973 |
| 5 | soft_tissue | yes | 60 | -30..150 | - | HU D | inside_body | AUBREY2014, LAMBA2014, BOYCE2010 |
| 6 | muscle | no | 62 | -29..150 | - | HU D | inside_body | AUBREY2014, MITSIOPOULOS1998, LAMBA2014 |
| 7 | contrast_enhanced | yes | 80 | 150..700 | - | HU C | inside_body | BAE2010 |
| 8 | cancellous_bone (connectivity rule; mesh: BONE = 0; band 1.5 mm; fallback soft_tissue) | yes | 85 | 150..700 | 0..inf | HU Dv, BONE Dv | inside_body | PICKHARDT2013, SCHREIBER2011, PREVRHAL1999, HANGARTNER2007 |
| 9 | cortical_bone (mesh: BONE = 0; fallback soft_tissue) | yes | 90 | 700..2900 | 0..inf | HU Dv, BONE Dv | inside_body | SCHNEIDER1996, SCHNEIDER2000, CASEY2015, PREVRHAL1999, HANGARTNER2007 |
| 10 | metal | yes | 95 | 2900..inf | - | HU C | inside_body | COOLENS2003, KATSURA2018 |
| 11 | blood_unenhanced | no | 66 | 30..55 | - | HU Dv | inside_body | NEW1976, DELAVEGAMUNS2019 |
| 12 | hemorrhage | no | 67 | 50..90 | - | HU Dv | inside_body | DELAVEGAMUNS2019, KAMALIAN2016 |
| 13 | calcification | no | 82 | 130..700 | - | HU C | inside_body | AGATSTON1990 |
| 14 | dental_enamel | no | 92 | 2500..2900 | - | HU Dv | inside_body | CASEY2015 |

CT bone block (`ct_bone`, docs/ct_method.md): method local_halfmax, BONE = HU - T with T = clip((P + B)/2, 200, 900) HU, r_peak 0.8 mm, r_bg 1 mm, sigma_T 0.4 mm, noise floor on (soft-tissue mean + 4 sd when sd > 40 HU); support Dv (HANGARTNER2007, PREVRHAL1999, TREECE2010).

Window presets (center / width HU):

| name | center | width | support | refs |
|---|---|---|---|---|
| brain | 40 | 80 | C | RADIOPAEDIA_WINDOWING, LEV1999 |
| subdural | 50 | 130 | C | RADIOPAEDIA_WINDOWING |
| subdural_alt | 75 | 215 | C | RADIOPAEDIA_WINDOWING |
| stroke | 32 | 8 | D | LEV1999 |
| temporal_bone | 600 | 2800 | C | RADIOPAEDIA_WINDOWING |
| temporal_bone_alt | 700 | 4000 | C | RADIOPAEDIA_WINDOWING |
| soft_tissue | 40 | 400 | C | WEBB2020 |
| soft_tissue_alt | 50 | 350 | C | WEBB2020, RADIOPAEDIA_WINDOWING |
| liver | 60 | 150 | C | RADIOPAEDIA_WINDOWING |
| mediastinum | 50 | 350 | C | RADIOPAEDIA_WINDOWING, WEBB2020 |
| lung | -600 | 1500 | C | RADIOPAEDIA_WINDOWING, WEBB2020 |
| lung_alt | -700 | 1500 | C | WEBB2020 |
| bone | 400 | 1800 | C | RADIOPAEDIA_WINDOWING |
| bone_alt | 500 | 2000 | C | WEBB2020 |
| bone_alt2 | 300 | 1500 | C | WEBB2020 |
| metal | 1000 | 4000 | L | COOLENS2003 |
| full | 1000 | 4200 | C | HOUNSFIELD1973 |

Default display: channel HU, window soft_tissue.

### `mr_brain`: MR brain / head, status derived + local calib.

Brain and head MRI (T2, T1, FLAIR). Normalization to white matter (WhiteStripe-like mode on the first available channel, searched in the body eroded in-plane by 15 mm so scalp fat and skull are excluded); ranges in white-matter units. T1 ranges derived from relaxation-time ratios (model ratio to muscle divided by the white-matter ratio); T2/FLAIR ranges calibrated on the public brain study.

Normalization `reference_tissue`, reference white_matter on T2; units: white matter mode = 1.0 in every channel. Post-filtering: opening 1, majority 1, speckle 150 mm3, component fraction 0.002, min. channels 2.

| id | class | en. | prio | T2 | T1 | FLAIR | support | spatial | refs |
|---|---|---|---|---|---|---|---|---|---|
| 0 | background | yes | 0 | - | - | - | C | outside_body |  |
| 1 | csf | yes | 80 | 2..inf | -inf..0.6 | -inf..0.6 | T2 L, T1 Dv, FLAIR L | inside_body | WANSAPURA1999, STANISZ2005, BOJORQUEZ2017, BOTTOMLEY1984, SHINOHARA2014 |
| 2 | gray_matter | yes | 60 | 1.1..2 | 0.6..0.95 | 0.85..1.7 | T2 L, T1 Dv, FLAIR L | inside_body | WANSAPURA1999, STANISZ2005, BOJORQUEZ2017, BOTTOMLEY1984, SHINOHARA2014 |
| 3 | white_matter | yes | 65 | 0.7..1.2 | 0.88..1.25 | 0.7..1.15 | T2 C, T1 C, FLAIR C | inside_body | WANSAPURA1999, STANISZ2005, BOJORQUEZ2017, BOTTOMLEY1984, SHINOHARA2014 |
| 4 | fat | yes | 56 | 1.6..inf | 1.6..inf | 1.3..inf | T2 L, T1 Dv, FLAIR L | inside_body | BOTTOMLEY1984, STANISZ2005, WANSAPURA1999 |
| 5 | marrow | yes | 50 | 0.8..2.2 | 1.2..1.6 | 0.8..2.2 | T2 L, T1 Dv, FLAIR L | inside_body | JORDAN2013, KUGEL2001, BOTTOMLEY1984 |
| 6 | marrow_red_edema | no | 52 | 1.4..3 | 0.6..1.1 | 1.2..2.5 | T2 C, T1 Dv, FLAIR C | inside_body | DEBAZELAIRE2004, KUGEL2001 |
| 7 | low_signal | yes | 20 | -inf..0.35 | -inf..0.35 | -inf..0.35 | T2 D, T1 D, FLAIR D | inside_body | REICHERT2005, DU2010, ROBSON2003 |
| 8 | vessels | no | 25 | -inf..0.25 | -inf..0.25 | -inf..0.25 | T2 C, T1 C, FLAIR C | inside_body |  |
| 9 | soft_tissue | yes | 15 | 0.35..3.5 | 0.35..1.6 | 0.35..3 | T2 C, T1 C, FLAIR C | inside_body |  |
| 10 | cortical_bone (assigned by mr_bone; mesh: BONE = 0.5) | yes | 95 | - | - | - | Dv | inside_bone_cortex | REICHERT2005, DU2010 |

MRI bone block (`mr_bone`, docs/mri_bone.md): classes on, field on, marrow class marrow, cortex class cortical_bone, keep marrow_red_edema, refine beyond 5 mm, adjacent_to_bone 3 mm; support L (REICHERT2005, DU2010).

### `mr_spine`: MR spine (lumbar), status calibrated (lumbar)

Lumbar spine MRI (T2 3D FSE, T1, STIR) with canal, conus, disc and vertebral-body spatial hints. Ranges in muscle units (paraspinal muscle median = 1.0), calibrated on the 1.5 T lumbar study; identical to the legacy config/tissues_default.json.

Normalization `muscle_ratio` on T1; units: muscle median = 1.0 in every channel. Post-filtering: opening 1, majority 1, speckle 150 mm3, component fraction 0.002, min. channels 2.

| id | class | en. | prio | T2 | T1 | STIR | support | spatial | refs |
|---|---|---|---|---|---|---|---|---|---|
| 0 | background | yes | 0 | 0..0.4 | 0..0.3 | 0..0.4 | C | outside_body |  |
| 1 | csf | yes | 90 | 3.5..inf | 0..0.9 | 3..inf | T2 L, T1 Dv, STIR L | inside_canal | BOTTOMLEY1984, BOJORQUEZ2017 |
| 2 | spinal_cord | yes | 70 | 2.5..5.5 | 0.9..1.8 | 1.2..3 | T2 L, T1 L, STIR L | inside_canal | BOTTOMLEY1984 |
| 3 | cauda_equina | yes | 60 | 1.8..3.5 | 0.8..1.5 | 1.1..2.5 | T2 L, T1 L, STIR L | inside_canal_below_conus | BOTTOMLEY1984 |
| 4 | disc_nucleus | yes | 75 | 3..7 | 0.8..1.5 | 2..4.5 | T2 L, T1 Dv, STIR L | inside_disc | BOJORQUEZ2017, BOTTOMLEY1984 |
| 5 | disc_annulus | yes | 50 | 0.4..3 | 0.6..1.3 | 0.2..1.8 | T2 L, T1 L, STIR L | inside_disc | BOTTOMLEY1984 |
| 6 | marrow_fatty | yes | 57 | 3..6.5 | 1.3..2.9 | 0.3..1.6 | T2 L, T1 Dv, STIR Dv | inside_vertebral_body | KUGEL2001, GRIFFITH2005, BAUM2012, DEBAZELAIRE2004 |
| 7 | marrow_edema | yes | 62 | 3..6.5 | 0.5..1.5 | 1.8..5 | T2 L, T1 Dv, STIR L | inside_vertebral_body | DEBAZELAIRE2004, KUGEL2001 |
| 8 | low_signal | yes | 20 | 0..0.45 | 0..0.7 | 0..0.5 | T2 D, T1 D, STIR D | spine_region | REICHERT2005, DU2010, ROBSON2003, SILVA1994 |
| 9 | fat | yes | 56 | 3..inf | 2.3..inf | 0..1.5 | T2 L, T1 Dv, STIR Dv | outside_vertebral_body | BOTTOMLEY1984, DEBAZELAIRE2004, JORDAN2013, STANISZ2005, BOJORQUEZ2017 |
| 10 | muscle | yes | 40 | 0.2..2 | 0.6..1.35 | 0.5..1.6 | T2 C, T1 C, STIR C | outside_spine | MITSIOPOULOS1998 |
| 11 | fluid | yes | 80 | 3.5..inf | 0.4..1.1 | 3..inf | T2 L, T1 Dv, STIR L | outside_canal | BOTTOMLEY1984 |
| 12 | viscera | yes | 30 | 1.8..4 | 0.9..1.7 | 1.2..3 | T2 L, T1 Dv, STIR L | outside_spine | DEBAZELAIRE2004 |
| 13 | vessels | yes | 45 | 3..inf | 0.8..1.4 | 2.5..inf | T2 L, T1 L, STIR L | anterior_to_vertebral_body | BOTTOMLEY1984 |
| 14 | posterior_elements | yes | 58 | 3..6.5 | 1.7..2.9 | 0.3..1.6 | T2 L, T1 L, STIR Dv | posterior_arch | KUGEL2001 |
| 15 | cortical_bone (assigned by mr_bone; mesh: BONE = 0.5) | yes | 95 | - | - | - | Dv | inside_bone_cortex | REICHERT2005, DU2010 |

MRI bone block (`mr_bone`, docs/mri_bone.md): classes on, field on, marrow class marrow_fatty, cortex class cortical_bone, keep marrow_edema, posterior_elements, disc_nucleus, disc_annulus, csf, spinal_cord, cauda_equina, refine beyond 5 mm, adjacent_to_bone 3 mm; support L (REICHERT2005, DU2010).

### `mr_spine_cervicothoracic`: MR spine (cervical / thoracic), status derived + local calib.

Cervical and thoracic spine MRI (T2, T1, STIR). Uses the canal and a generic spinal-column band (in front of the canal over its whole length) instead of the lumbar vertebral-body, disc and conus detection; spinal cord over the whole canal, no cauda equina. Ranges in muscle units (lumbar preset values, cord and marrow re-calibrated on the public cervical and thoracic studies).

Normalization `muscle_ratio` on T1; units: muscle median = 1.0 in every channel. Post-filtering: opening 1, majority 1, speckle 150 mm3, component fraction 0.002, min. channels 2.

| id | class | en. | prio | T2 | T1 | STIR | support | spatial | refs |
|---|---|---|---|---|---|---|---|---|---|
| 0 | background | yes | 0 | 0..0.4 | 0..0.3 | 0..0.4 | C | outside_body |  |
| 1 | csf | yes | 90 | 3.5..inf | 0..0.9 | 2.5..inf | T2 L, T1 Dv, STIR L | inside_canal_any | BOTTOMLEY1984, BOJORQUEZ2017 |
| 2 | spinal_cord | yes | 70 | 1.3..3.5 | 0.75..1.6 | 0.9..3 | T2 L, T1 L, STIR L | inside_canal_any | BOTTOMLEY1984 |
| 3 | disc | yes | 60 | 1.5..7 | 0.6..1.3 | 1.3..4.5 | T2 L, T1 Dv, STIR L | inside_spinal_column | BOJORQUEZ2017, BOTTOMLEY1984 |
| 4 | marrow_fatty | yes | 57 | 1.5..6.5 | 1.3..3.2 | -inf..1.6 | T2 L, T1 Dv, STIR Dv | inside_spinal_column | KUGEL2001, GRIFFITH2005, BAUM2012 |
| 5 | marrow_edema | yes | 62 | 3..6.5 | 0.5..1.3 | 1.8..5 | T2 L, T1 Dv, STIR L | inside_spinal_column | DEBAZELAIRE2004, KUGEL2001 |
| 6 | low_signal | yes | 20 | 0..0.45 | 0..0.7 | 0..0.5 | T2 D, T1 D, STIR D | spine_region | REICHERT2005, DU2010, ROBSON2003, SILVA1994 |
| 7 | fat | yes | 56 | 3..inf | 2.3..inf | 0..1.5 | T2 L, T1 Dv, STIR Dv | outside_spinal_column | BOTTOMLEY1984, DEBAZELAIRE2004, JORDAN2013, STANISZ2005, BOJORQUEZ2017 |
| 8 | muscle | yes | 40 | 0.2..2 | 0.6..1.35 | 0.5..1.6 | T2 C, T1 C, STIR C | outside_spinal_column | MITSIOPOULOS1998 |
| 9 | fluid | yes | 80 | 3.5..inf | 0.3..1.1 | 3..inf | T2 L, T1 Dv, STIR L | outside_canal | BOTTOMLEY1984 |
| 10 | soft_tissue | yes | 30 | 1.3..5 | 0.8..2.3 | 0.4..3 | T2 L, T1 Dv, STIR L | outside_spinal_column | DEBAZELAIRE2004, WANSAPURA1999 |
| 11 | posterior_elements | yes | 58 | 2..5.5 | 1.5..2.6 | 0.2..1.6 | T2 L, T1 L, STIR Dv | posterior_arch | KUGEL2001 |
| 12 | cortical_bone (assigned by mr_bone; mesh: BONE = 0.5) | yes | 95 | - | - | - | Dv | inside_bone_cortex | REICHERT2005, DU2010 |

MRI bone block (`mr_bone`, docs/mri_bone.md): classes on, field on, marrow class marrow_fatty, cortex class cortical_bone, keep marrow_edema, posterior_elements, disc, csf, spinal_cord, refine beyond 5 mm, adjacent_to_bone 3 mm; support L (REICHERT2005, DU2010).

### `mr_joint`: MR joint / extremity, status derived + local calib.

Joint and extremity MRI (PD, PD fat-sat, T1, T2). Muscle reference over the whole body mask; ranges in muscle units. PD/T1 ranges derived from relaxation-time ratios; fat-suppressed and T2 ranges calibrated on the public knee and shoulder studies.

Normalization `reference_tissue`, reference muscle on T1; units: muscle median = 1.0 in every channel. Post-filtering: opening 1, majority 1, speckle 150 mm3, component fraction 0.002, min. channels 2.

| id | class | en. | prio | PD | PDFS | T1 | T2 | support | spatial | refs |
|---|---|---|---|---|---|---|---|---|---|---|
| 0 | background | yes | 0 | - | - | - | - | C | outside_body |  |
| 1 | fluid | yes | 80 | 1.3..inf | 1.6..inf | -inf..1 | 2.5..inf | PD Dv, PDFS L, T1 Dv, T2 L | inside_body | JORDAN2013, BOTTOMLEY1984 |
| 2 | fat | yes | 56 | 1.3..inf | -inf..0.6 | 2.2..inf | 2..inf | PD Dv, PDFS Dv, T1 Dv, T2 L | inside_body | BOTTOMLEY1984, DEBAZELAIRE2004, JORDAN2013, STANISZ2005, BOJORQUEZ2017 |
| 3 | marrow | yes | 55 | 1..2.2 | -inf..0.8 | 1.4..2.2 | 1..4 | PD Dv, PDFS Dv, T1 L, T2 L | inside_body | JORDAN2013, BOTTOMLEY1984 |
| 4 | cartilage (no post-filter) | yes | 45 | 1.1..1.8 | 1.3..2.2 | 0.7..1.2 | 0.5..1.5 | PD Dv, PDFS L, T1 Dv, T2 L | adjacent_to_bone | JORDAN2013, GOLD2004 |
| 5 | muscle | yes | 40 | 0.6..1.4 | 0.6..1.5 | 0.6..1.35 | 0.5..1.6 | PD C, PDFS C, T1 C, T2 C | inside_body | MITSIOPOULOS1998 |
| 6 | tendon_ligament | yes | 20 | -inf..0.5 | -inf..0.5 | -inf..0.6 | -inf..0.45 | PD C, PDFS C, T1 C, T2 C | inside_body | ROBSON2003 |
| 7 | low_signal | yes | 21 | -inf..0.15 | -inf..0.15 | -inf..0.2 | -inf..0.15 | PD D, PDFS D, T1 D, T2 D | inside_body | REICHERT2005, DU2010, ROBSON2003 |
| 8 | marrow_red_edema | no | 47 | 0.8..1.8 | 1.3..3 | 0.6..1.3 | 1.2..3 | PD Dv, PDFS L, T1 Dv, T2 L | inside_body | DEBAZELAIRE2004, KUGEL2001 |
| 9 | soft_tissue | yes | 15 | 0.3..2.5 | 0.3..3 | 0.3..2.4 | 0.3..3 | PD C, PDFS C, T1 C, T2 C | inside_body |  |
| 10 | cortical_bone (assigned by mr_bone; mesh: BONE = 0.5) | yes | 95 | - | - | - | - | Dv | inside_bone_cortex | REICHERT2005, DU2010 |

MRI bone block (`mr_bone`, docs/mri_bone.md): classes on, field on, marrow class marrow, cortex class cortical_bone, keep marrow_red_edema, refine beyond 5 mm, adjacent_to_bone 4 mm; params marrowFsMinRel 0.6; support L (REICHERT2005, DU2010).

### `mr_abdomen_pelvis`: MR abdomen / pelvis, status derived + local calib.

Abdomen and pelvis MRI (T2, T1 / Dixon in-phase, STIR or T2 fat-sat). Muscle reference over the whole body mask; ranges in muscle units. T1 ranges derived from relaxation-time ratios; T2 and fat-suppressed ranges calibrated on the public Dixon abdomen and prostate studies. Separate breath-holds are not registered: expect unlabelled voxels at organ borders.

Normalization `reference_tissue`, reference muscle on T1; units: muscle median = 1.0 in every channel. Post-filtering: opening 1, majority 1, speckle 150 mm3, component fraction 0.002, min. channels 2.

| id | class | en. | prio | T2 | T1 | STIR | support | spatial | refs |
|---|---|---|---|---|---|---|---|---|---|
| 0 | background | yes | 0 | - | - | - | C | outside_body |  |
| 1 | fluid | yes | 80 | 3.5..inf | -inf..0.9 | 3..inf | T2 L, T1 Dv, STIR L | inside_body | BOTTOMLEY1984, DEBAZELAIRE2004 |
| 2 | fat | yes | 56 | 3..inf | 1.8..inf | -inf..1.2 | T2 L, T1 L, STIR Dv | inside_body | BOTTOMLEY1984, DEBAZELAIRE2004, JORDAN2013, STANISZ2005, BOJORQUEZ2017 |
| 3 | marrow | yes | 50 | 1.5..3.8 | 1.1..2 | -inf..1.4 | T2 Dv, T1 Dv, STIR Dv | inside_body | DEBAZELAIRE2004, KUGEL2001 |
| 4 | liver | yes | 45 | 0.8..2.2 | 1.15..1.9 | 0.4..1.4 | T2 Dv, T1 Dv, STIR Dv | inside_body | DEBAZELAIRE2004 |
| 5 | kidney | yes | 38 | 2.4..5 | 0.9..1.6 | 1.5..3.5 | T2 L, T1 Dv, STIR L | inside_body | DEBAZELAIRE2004 |
| 6 | spleen_soft_tissue | yes | 35 | 1.8..4 | 0.8..1.4 | 1.2..3 | T2 L, T1 Dv, STIR L | inside_body | DEBAZELAIRE2004 |
| 7 | muscle | yes | 40 | 0.3..1.8 | 0.6..1.3 | 0.5..1.5 | T2 C, T1 C, STIR C | inside_body | MITSIOPOULOS1998 |
| 8 | low_signal | yes | 20 | -inf..0.45 | -inf..0.6 | -inf..0.5 | T2 D, T1 D, STIR D | inside_body | REICHERT2005, DU2010, ROBSON2003 |
| 9 | marrow_edema | no | 52 | 2..4.5 | 0.6..1.3 | 1.8..4 | T2 L, T1 Dv, STIR L | inside_body | DEBAZELAIRE2004, KUGEL2001 |
| 10 | cortical_bone (assigned by mr_bone; mesh: BONE = 0.5) | yes | 95 | - | - | - | Dv | inside_bone_cortex | REICHERT2005, DU2010 |

MRI bone block (`mr_bone`, docs/mri_bone.md): classes on, field on, marrow class marrow, cortex class cortical_bone, keep marrow_edema, refine beyond 5 mm, adjacent_to_bone 3 mm; support L (REICHERT2005, DU2010).

T2 muscle fallback: on (most populated T2 mode between the body P5 and P60).

### `mr_generic`: MR generic (any body region), status derived + local calib.

Generic MRI (T2, T1, STIR or T2 fat-sat) for regions without a dedicated preset. Muscle reference over the whole body mask; ranges in muscle units; T1 derived, fluid-sensitive ranges calibrated on the public breast, knee and abdomen studies.

Normalization `reference_tissue`, reference muscle on T1; units: muscle median = 1.0 in every channel. Post-filtering: opening 1, majority 1, speckle 150 mm3, component fraction 0.002, min. channels 2.

| id | class | en. | prio | T2 | T1 | STIR | support | spatial | refs |
|---|---|---|---|---|---|---|---|---|---|
| 0 | background | yes | 0 | - | - | - | C | outside_body |  |
| 1 | fluid | yes | 80 | 3.5..inf | -inf..1 | 3..inf | T2 L, T1 Dv, STIR L | inside_body | BOTTOMLEY1984, JORDAN2013 |
| 2 | fat | yes | 56 | 2.5..inf | 2..inf | -inf..1.2 | T2 L, T1 Dv, STIR Dv | inside_body | BOTTOMLEY1984, DEBAZELAIRE2004, JORDAN2013, STANISZ2005, BOJORQUEZ2017 |
| 3 | marrow | yes | 55 | 1.5..6.5 | 1.3..2 | -inf..1.4 | T2 L, T1 L, STIR Dv | inside_body | JORDAN2013, KUGEL2001 |
| 4 | marrow_edema | no | 62 | 2.5..6.5 | 0.5..1.5 | 1.8..5 | T2 L, T1 Dv, STIR L | inside_body | DEBAZELAIRE2004, KUGEL2001 |
| 5 | soft_tissue | yes | 30 | 1.8..4 | 0.8..1.8 | 1.1..3 | T2 L, T1 Dv, STIR L | inside_body | DEBAZELAIRE2004, STANISZ2005 |
| 6 | muscle | yes | 40 | 0.45..1.8 | 0.6..1.35 | 0.5..1.6 | T2 C, T1 C, STIR C | inside_body | MITSIOPOULOS1998 |
| 7 | low_signal | yes | 20 | -inf..0.45 | -inf..0.6 | -inf..0.5 | T2 D, T1 D, STIR D | inside_body | REICHERT2005, DU2010, ROBSON2003 |
| 8 | flow_void | no | 25 | -inf..0.3 | -inf..0.4 | -inf..0.3 | T2 C, T1 C, STIR C | inside_body |  |
| 9 | cortical_bone (assigned by mr_bone; mesh: BONE = 0.5) | yes | 95 | - | - | - | Dv | inside_bone_cortex | REICHERT2005, DU2010 |

MRI bone block (`mr_bone`, docs/mri_bone.md): classes on, field on, marrow class marrow, cortex class cortical_bone, keep marrow_edema, refine beyond 5 mm, adjacent_to_bone 3 mm; support L (REICHERT2005, DU2010).

