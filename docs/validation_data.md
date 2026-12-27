# Validation data

Results of the preset calibration on the public test studies
(`testdata/<alias>` next to the source tree) and the local studies (`local/data/<alias>`). Every
study was built with automatic modality, preset and stack selection
(`dicomproc build <study> --out <dir> --no-meshes`, CUDA build, 16 threads) and analysed with
`dicomproc analyze`. The expectations in `tests/data_expectations.json` (about 0.5x-2x of the
volumes below, plus preset, stacks and QC) are checked by `ctest -L data`.

Volumes are in cm3. "% body" is the share of the body mask. MR channel values are medians in the
units of the preset (x muscle, x white matter). Build times include scanning, decoding,
preprocessing, normalization, the bone processing and classification (no meshes); they were
re-measured with the bone processing on a shared host (load average 14-25) and are about 2 x
the idle times (see "Build times before and after the bone processing").

## Summary

| alias | preset | stacks (channel = stack id) | body cm3 | unlabelled in body | QC | build s |
|---|---|---|---|---|---|---|
| ct_head_01 | ct_default | HU = 0 | 1992 | 53 (3 %) | n/a (HU) | 12.8 |
| ct_chest_01 | ct_default | HU = 0 | 13298 | 307 (2 %) | n/a (HU) | 13.5 |
| ct_abdpelvis_contrast_01 | ct_default | HU = 0 | 10027 | 210 (2 %) | n/a (HU) | 11.3 |
| ct_foot_01 | ct_default | HU = 0 | 1130 | 41 (4 %) | n/a (HU) | 3.9 |
| ct_hip_implant_01 | ct_default | HU = 0 | 34727 | 595 (2 %) | n/a (HU) | 6.5 |
| ct_wholebody_01 | ct_default | HU = 0 | 67498 | 1112 (2 %) | n/a (HU) | 41.7 |
| ct_cspine_01 | ct_default | HU = 0 | 2657 | 31 (1 %) | n/a (HU) | 8.1 |
| enh_ct_01 | ct_default | HU = 0 | 308 | 0 (0 %) | n/a (HU) | 0.9 |
| ct_temporal_a | ct_default | HU = 4 | 435 | 17 (4 %) | n/a (HU) | 17.8 |
| ct_iac_b | ct_default | HU = 2 | 2036 | 38 (2 %) | n/a (HU) | 6.5 |
| mr_brain_01 | mr_brain | T2 = 6, T1 = 10, FLAIR = 9 | 3091 | 455 (15 %) | pass | 8.8 |
| mr_knee_01 | mr_joint | PDFS = 1, T1 = 0 | 4017 | 1130 (28 %) | pass | 2.8 |
| mr_shoulder_01 | mr_joint | PD = 5, PDFS = 4, T1 = 8 | 2040 | 552 (27 %) | pass | 5.7 |
| mr_abd_dixon_01 | mr_abdomen_pelvis | T2 = 0, T1 = 2, STIR = 5 | 24170 | 17686 (73 %) | pass | 8.0 |
| mr_prostate_01 | mr_abdomen_pelvis | T2 = 0, T1 = 9 | 1810 | 1633 (90 %) | FLAGGED (fallback) | 3.5 |
| mr_cspine_01 | mr_spine_cervicothoracic | T2 = 3, T1 = 4, STIR = 5 | 3857 | 1266 (33 %) | FLAGGED | 7.3 |
| mr_tspine_01 | mr_spine_cervicothoracic | T2 = 7, T1 = 5, STIR = 6 | 2479 | 1598 (64 %) | FLAGGED | 5.5 |
| mr_breast_01 | mr_generic | T2 = 1, T1 = 0, STIR = 2 | 3205 | 2888 (90 %) | FLAGGED | 10.2 |
| mri_lumbar | mr_spine | T2 = 4, T1 = 5, STIR = 3 | 4939 | 3246 (66 %) | pass | 20.9 |

General observations:

- CT: with light post-filtering every class mean lies inside its HU range and the SD stays
  within 0.6 x the range width (checked by the data tests). Lung appears only in the chest,
  abdomen and whole-body studies; sinus, mastoid and bowel gas stay internal air.
- MR: T1 ratios agree with the relaxation-time model (fat / muscle 2.2-3.7); fluid-sensitive
  ratios are compressed (fluid 2-9 x muscle) and needed local calibration. Large unlabelled
  fractions come from unregistered multi-breath-hold stacks with different coverage (abdomen),
  failed or incomplete fat suppression (breast), and anatomy outside the preset classes
  (mediastinum, lung, heart in the thoracic spine).
- QC FLAGGED studies (prostate, cervical and thoracic spine, breast) are reported honestly; their
  volumes are shown for reference only.

## Build times before and after the bone processing

Full builds (`dicomproc build <study> --out <dir>`, meshes and exports included, CUDA build).
"before" = the merge base of this branch (no bone processing), "after" = this branch with the
preset defaults. The host was shared with other jobs (load average 12-28), so the two binaries
were run interleaved per study (before, then after, at the same load); absolute numbers are
1.5-4 x the idle values ("idle before" = an earlier run of the old binary at low load) and the
per-study change is noisy (+-30 %). Stage times (bone stage, classify, meshes) are from the
after `project.json`.

| alias | idle before s | before s | after s | change | load | bone stage s | classify s | meshes s |
|---|---|---|---|---|---|---|---|---|
| ct_head_01 | 10.4 | 40.3 | 44.1 | +9 % | 22 | 2.02 | 12.24 | 16.46 |
| ct_chest_01 | 8.7 | 23.3 | 32.6 | +40 % | 20 | 1.39 | 7.04 | 9.21 |
| ct_abdpelvis_contrast_01 | 11.5 | 23.7 | 25.8 | +9 % | 21 | 0.93 | 3.10 | 8.46 |
| ct_foot_01 | 4.4 | 10.7 | 12.0 | +13 % | 21 | 0.67 | 1.18 | 6.42 |
| ct_hip_implant_01 | 8.2 | 31.1 | 31.5 | +1 % | 23 | 3.42 | 3.70 | 7.64 |
| ct_wholebody_01 | 16.4 | 42.9 | 54.1 | +26 % | 28 | 0.71 | 4.67 | 33.59 |
| ct_cspine_01 | 7.4 | 15.5 | 15.4 | -0 % | 20 | 0.43 | 2.86 | 6.93 |
| enh_ct_01 | 1.0 | 1.3 | 3.1 | +141 % | 20 | 0.13 | 0.04 | 1.33 |
| ct_temporal_a | 11.6 | 16.8 | 26.7 | +59 % | 18 | 0.99 | 5.44 | 12.60 |
| ct_iac_b | 8.5 | 13.6 | 14.9 | +10 % | 15 | 0.63 | 1.75 | 4.75 |
| mr_brain_01 | 7.0 | 10.8 | 13.9 | +29 % | 13 | 0.48 | 0.28 | 4.62 |
| mr_knee_01 | 3.3 | 4.7 | 6.6 | +39 % | 13 | 1.01 | 0.12 | 0.77 |
| mr_shoulder_01 | 5.0 | 7.9 | 8.1 | +3 % | 13 | 0.40 | 0.28 | 2.22 |
| mr_abd_dixon_01 | 3.8 | 6.7 | 6.7 | +1 % | 13 | 0.43 | 0.08 | 0.62 |
| mr_prostate_01 | 1.9 | 2.6 | 2.2 | -13 % | 12 | 0.15 | 0.07 | 0.16 |
| mr_cspine_01 | 6.9 | 5.8 | 14.2 | +145 % | 15 | 1.24 | 0.26 | 1.87 |
| mr_tspine_01 | 5.5 | 11.4 | 22.2 | +95 % | 23 | 3.10 | 0.47 | 6.92 |
| mr_breast_01 | 3.6 | 8.7 | 8.8 | +1 % | 23 | 0.77 | 0.05 | 0.13 |
| mri_lumbar | 12.9 | 33.2 | 35.2 | +6 % | 19 | 3.68 | 2.27 | 9.16 |

Sums: CT 219 s -> 260 s (+19 %), MR 92 s -> 118 s (+28 %).

- CT: the BONE field itself takes 0.2-0.9 s on the GPU at low load (`docs/ct_method.md`; 2.0 s
  on the CPU for the whole-body CT, 3 slabs); classify grows by the field band (fill of the
  bone union and a distance transform) and the field fallback (one distance transform shared
  by both bone classes), 1-4 s under load. Meshing the bone classes from the field and writing
  the BONE channel (`ch_BONE`, `norm_BONE`) add the rest. Whole-body CT on the CPU
  (`--no-gpu --no-meshes`): 27.5 s against 17.5 s with `--ct-bone off`, peak memory 2.84 GB
  against 2.06 GB.
- MR: the `mr_bone` stage takes 0.2-3 s (detection 0.2-2.2 s); on the 0.5 mm lumbar grid the
  resampling to the 1 mm detection grid and back takes about 1 s (parallel over slices; 11.9 s
  for the whole stage in a first run with the serial resampling). The spine and knee builds
  also mesh the new cortical_bone class and the larger marrow class from the field.

## Bone processing summary

CT (BONE field, `docs/ct_method.md`): every CT study is built with the local half-maximum
field; the threshold floor is raised on the noisy head (313 HU), foot (250 HU) and temporal-bone
(432 HU) CT. Bone (BONE > 0) and the cancellous / cortical / contrast-enhanced volumes before
and after are tabulated in `docs/ct_method.md` (Pipeline results). MR (bone detection,
`docs/mri_bone.md`): used on the lumbar spine, knee, Dixon abdomen and prostate; not used
(marrow space below 20 cm3) on the cervical and thoracic spine (after the spine filter),
shoulder, brain and breast.

## Per study

### ct_head_01

Channels: HU = stack 0 "Bone thins".

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 56.0 | 2.8 | -920 ± 132 HU |
| fat | 561.1 | 28.2 | -77 ± 49 HU |
| fluid | 8.4 | 0.4 | 1 ± 13 HU |
| soft_tissue | 1113.0 | 55.9 | 69 ± 89 HU |
| contrast_enhanced | 19.6 | 1.0 | 224 ± 94 HU |
| cancellous_bone | 91.8 | 4.6 | 398 ± 166 HU |
| cortical_bone | 89.9 | 4.5 | 1090 ± 253 HU |
| metal | 0.0 | 0.0 | 3045 ± 196 HU |

HU > 700: 90 cm3; 150-700 HU: 237 cm3; noise σ 19.9 HU; HU SD in fat 49.2.

BONE field (local half maximum, GPU): threshold floor 313 HU (raised by the noise floor), soft-tissue noise sd 66.0 HU, bone (BONE > 0) 138.6 cm3.

Observations: Bone-kernel head CT (noise σ about 20 HU, SD in fat 50 HU). No lung (sinus and mastoid air stays internal air through the lung connectivity rule). With the BONE field (noise floor raised to 313 HU) cancellous bone is 92 cm3 at 398 ± 166 HU (180 cm3 at 335 HU before: the partial-volume layer outside the half-maximum surface is soft tissue now). Contrast-enhanced 20 cm3 are dense dural sinus / partial volume at the skull, not contrast.

### ct_chest_01

Channels: HU = stack 0.

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 61.9 | 0.5 | -913 ± 120 HU |
| lung | 3013.5 | 22.7 | -844 ± 80 HU |
| fat | 3148.6 | 23.7 | -83 ± 32 HU |
| fluid | 591.5 | 4.4 | 3 ± 9 HU |
| soft_tissue | 5464.2 | 41.1 | 56 ± 60 HU |
| contrast_enhanced | 27.2 | 0.2 | 329 ± 133 HU |
| cancellous_bone | 448.2 | 3.4 | 418 ± 138 HU |
| cortical_bone | 235.2 | 1.8 | 951 ± 211 HU |
| metal | 0.2 | 0.0 | 3007 ± 280 HU |

HU > 700: 230 cm3; 150-700 HU: 643 cm3; noise σ 8.0 HU; HU SD in fat 31.6.

BONE field (local half maximum, GPU): threshold floor 200 HU, soft-tissue noise sd 16.4 HU, bone (BONE > 0) 582.9 cm3.

Observations: ImageType DERIVED\SECONDARY on CT Image storage: previously rejected ("no usable CT image stack"), now usable. Lung 3.0 L only after the per-slice hole fill of the body mask (the trachea leaves the top of the field of view, so the 3-D fill missed the lungs). Metal 0.1 cm3 (ECG lead / clip).

### ct_abdpelvis_contrast_01

Channels: HU = stack 0 "Pancreas".

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 88.7 | 0.9 | -848 ± 142 HU |
| lung | 1186.9 | 11.8 | -854 ± 77 HU |
| fat | 1032.9 | 10.3 | -75 ± 31 HU |
| fluid | 236.3 | 2.4 | 3 ± 8 HU |
| soft_tissue | 6205.7 | 61.9 | 80 ± 44 HU |
| contrast_enhanced | 685.6 | 6.8 | 234 ± 54 HU |
| cancellous_bone | 312.3 | 3.1 | 364 ± 123 HU |
| cortical_bone | 68.8 | 0.7 | 903 ± 156 HU |

HU > 700: 67 cm3; 150-700 HU: 1116 cm3; noise σ 7.5 HU; HU SD in fat 30.5.

BONE field (local half maximum, GPU): threshold floor 200 HU, soft-tissue noise sd 13.0 HU, bone (BONE > 0) 811.8 cm3.

Observations: Portal-venous phase: contrast-enhanced 615 cm3 (243 ± 51 HU) = enhancing vessels, kidneys, bowel wall; the 150-700 HU bone interior stays cancellous (field band) and the bone boundary follows the half-maximum surface (cancellous 489 -> 312 cm3); contrast-enhanced 615 -> 686 cm3: enhanced voxels next to bone outside the surface that the cancellous connectivity rule took before. Lung bases 1.2 L.

### ct_foot_01

Channels: HU = stack 0 "BONE Bone Axial 3.0".

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 13.7 | 1.2 | -881 ± 329 HU |
| fat | 150.9 | 13.3 | -73 ± 51 HU |
| fluid | 5.9 | 0.5 | 1 ± 12 HU |
| soft_tissue | 659.6 | 58.4 | 100 ± 86 HU |
| contrast_enhanced | 1.6 | 0.1 | 250 ± 115 HU |
| cancellous_bone | 201.1 | 17.8 | 353 ± 169 HU |
| cortical_bone | 56.2 | 5.0 | 1160 ± 511 HU |
| metal | 0.1 | 0.0 | 3128 ± 641 HU |

HU > 700: 59 cm3; 150-700 HU: 330 cm3; noise σ 19.4 HU; HU SD in fat 51.2.

BONE field (local half maximum, GPU): threshold floor 250 HU (raised by the noise floor), soft-tissue noise sd 43.7 HU, bone (BONE > 0) 169.7 cm3.

Observations: Small bones: cancellous 201 cm3 (322 cm3 without the BONE field), cortical 56 cm3. Sharp kernel (noise σ 19 HU; soft-tissue sd 44 HU in the 120 mm noise box), so the noise floor raises the threshold floor to 250 HU.

### ct_hip_implant_01

Channels: HU = stack 0 "Pelvis".

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 62.4 | 0.2 | -629 ± 151 HU |
| fat | 22296.4 | 64.2 | -97 ± 29 HU |
| fluid | 2613.7 | 7.5 | 3 ± 8 HU |
| soft_tissue | 7778.5 | 22.4 | 38 ± 53 HU |
| contrast_enhanced | 6.8 | 0.0 | 204 ± 83 HU |
| cancellous_bone | 987.7 | 2.8 | 346 ± 147 HU |
| cortical_bone | 291.0 | 0.8 | 1143 ± 521 HU |
| metal | 95.2 | 0.3 | 2965 ± 114 HU |

HU > 700: 390 cm3; 150-700 HU: 1175 cm3; noise σ 6.2 HU; HU SD in fat 28.9.

BONE field (local half maximum, GPU): threshold floor 200 HU, soft-tissue noise sd 14.3 HU, bone (BONE > 0) 1077.4 cm3.

Observations: The scanner saturates at 2976 HU, so metal was 0 with a 3000 HU threshold; the metal bound was lowered to 2900 HU and cortical bone to 700-2900 HU (dense petrous bone stays below about 2800 HU). Metal 95 cm3 (implant), streak artifacts fall into fat/fluid/contrast classes near the implant.

### ct_wholebody_01

Channels: HU = stack 0 "GK p.v.3 s".

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 114.9 | 0.2 | -789 ± 143 HU |
| lung | 3900.3 | 5.8 | -753 ± 82 HU |
| fat | 31912.4 | 47.3 | -84 ± 27 HU |
| fluid | 5204.1 | 7.7 | 3 ± 8 HU |
| soft_tissue | 21620.6 | 32.0 | 51 ± 52 HU |
| contrast_enhanced | 123.3 | 0.2 | 230 ± 95 HU |
| cancellous_bone | 3255.9 | 4.8 | 305 ± 121 HU |
| cortical_bone | 254.2 | 0.4 | 968 ± 213 HU |
| metal | 0.0 | 0.0 | 2980 ± 36 HU |

HU > 700: 257 cm3; 150-700 HU: 4119 cm3; noise σ 6.4 HU; HU SD in fat 27.1.

BONE field (local half maximum, GPU): threshold floor 200 HU, soft-tissue noise sd 16.6 HU, bone (BONE > 0) 2655.1 cm3.

Observations: SECONDARY image type (as ct_chest_01). Largest study (67 L body). Lung 3.9 L. Cancellous 3988 -> 3256 cm3 with the BONE field (2.5 mm slices: the partial-volume layer is up to two slices thick).

### ct_cspine_01

Channels: HU = stack 0 "Spine 2.0  Axial".

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 29.6 | 1.1 | -799 ± 161 HU |
| fat | 396.4 | 14.9 | -73 ± 30 HU |
| fluid | 184.2 | 6.9 | 4 ± 8 HU |
| soft_tissue | 1696.0 | 63.8 | 55 ± 56 HU |
| contrast_enhanced | 5.8 | 0.2 | 317 ± 126 HU |
| cancellous_bone | 201.2 | 7.6 | 394 ± 145 HU |
| cortical_bone | 113.2 | 4.3 | 1131 ± 290 HU |

HU > 700: 114 cm3; 150-700 HU: 260 cm3; noise σ 5.5 HU; HU SD in fat 30.3.

BONE field (local half maximum, GPU): threshold floor 200 HU, soft-tissue noise sd 7.4 HU, bone (BONE > 0) 276.9 cm3.

Observations: No lung (apices outside the field of view or below the connectivity thresholds). Cortical 113 cm3, cancellous 201 cm3 (256 cm3 without the BONE field).

### enh_ct_01

Channels: HU = stack 0.

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 25.8 | 8.4 | -1002 ± 6 HU |
| fluid | 64.2 | 20.9 | 2 ± 6 HU |
| soft_tissue | 217.7 | 70.7 | 48 ± 20 HU |
| contrast_enhanced | 0.0 | 0.0 | 172 ± 0 HU |

HU > 700: 0 cm3; 150-700 HU: 0 cm3; noise σ 0.0 HU; HU SD in fat 0.0.

BONE field (local half maximum, CPU): threshold floor 200 HU, soft-tissue noise sd n/a, bone (BONE > 0) 0.0 cm3.

Observations: Two-slice Enhanced CT test object: excluded as too small, used through the small-stack fallback (warning). No bone; fluid and soft tissue only.

### ct_temporal_a

Channels: HU = stack 4.

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 10.0 | 2.3 | -969 ± 267 HU |
| fat | 95.5 | 21.9 | -80 ± 49 HU |
| soft_tissue | 251.9 | 57.8 | 84 ± 106 HU |
| contrast_enhanced | 20.0 | 4.6 | 205 ± 48 HU |
| cancellous_bone | 6.1 | 1.4 | 397 ± 205 HU |
| cortical_bone | 35.1 | 8.1 | 1425 ± 377 HU |

HU > 700: 36 cm3; 150-700 HU: 62 cm3; noise σ 18.8 HU; HU SD in fat 49.2.

BONE field (local half maximum, GPU): threshold floor 432 HU (raised by the noise floor), soft-tissue noise sd 96.1 HU, bone (BONE > 0) 35.6 cm3.

Observations: Local study (temporal bone). The auto choice is stack 4 (full-length axial); the forced-stack test uses stack 3. Dense petrous bone: cortical 37 cm3 at 1387 ± 403 HU. No lung, no fluid. Noisy reconstruction (soft-tissue sd 96 HU): the threshold floor is raised to 432 HU and cancellous bone drops to 6 cm3 (the pneumatized temporal bone has little trabecular bone); 20 cm3 of 150-700 HU noise away from bone stays contrast-enhanced.

### ct_iac_b

Channels: HU = stack 2.

| class | cm3 | % body | HU mean ± SD |
|---|---|---|---|
| internal_air | 73.0 | 3.6 | -866 ± 271 HU |
| fat | 380.6 | 18.7 | -78 ± 44 HU |
| fluid | 71.2 | 3.5 | 1 ± 13 HU |
| soft_tissue | 1275.1 | 62.6 | 48 ± 76 HU |
| contrast_enhanced | 9.2 | 0.5 | 245 ± 140 HU |
| cancellous_bone | 23.1 | 1.1 | 372 ± 233 HU |
| cortical_bone | 165.9 | 8.1 | 1486 ± 518 HU |
| metal | 0.0 | 0.0 | 3061 ± 31 HU |

HU > 700: 159 cm3; 150-700 HU: 70 cm3; noise σ 19.0 HU; HU SD in fat 44.5.

BONE field (local half maximum, GPU): threshold floor 200 HU, soft-tissue noise sd 39.5 HU, bone (BONE > 0) 162.2 cm3.

Observations: Local study (internal auditory canal, thin slices). Cortical fraction of bone 0.69 (petrous bone dominates). No lung.

### mr_brain_01

Channels: T2 = stack 6 "AXIAL T2"; T1 = stack 10 "AX T1"; FLAIR = stack 9 "AXIAL FLAIR".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| csf | 37.0 | 1.2 | T2 2.51, T1 0.40, FLAIR 0.33 |
| gray_matter | 557.5 | 18.0 | T2 1.34, T1 0.79, FLAIR 1.12 |
| white_matter | 405.0 | 13.1 | T2 1.02, T1 0.99, FLAIR 1.01 |
| fat | 245.9 | 8.0 | T2 2.42, T1 1.84, FLAIR 1.49 |
| marrow | 95.4 | 3.1 | T2 1.77, T1 1.41, FLAIR 1.14 |
| low_signal | 167.1 | 5.4 | T2 0.11, T1 0.10, FLAIR 0.11 |
| soft_tissue | 1130.3 | 36.5 | T2 1.13, T1 0.75, FLAIR 0.74 |

Reference white_matter on T2.

MRI bone detection: detected marrow space 1.9 cm3 < min_marrow_cm3 20: not used.

Observations: Channel order T2, T1, FLAIR: the reference is the axial T2 (before the reorder the sagittal T1 became the reference grid). AXIAL GRE (TR 476, TE 25) is now a T2* gradient echo (role OTHER) instead of T1. The white-matter search in the 15 mm eroded core fixed a reference taken from the scalp fat mode. GM 558 cm3, WM 405 cm3; CSF only 37 cm3 because the ventricles are small and CSF on this T2 is only about 2.5 x WM (partial volume).

### mr_knee_01

Channels: PDFS = stack 1 "AXIAL  FSE T2 FATSAT - RESEARCH"; T1 = stack 0 "AXIAL  T1- RESEARCH".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| fluid | 25.8 | 0.6 | PDFS 2.41, T1 0.88 |
| fat | 303.1 | 7.5 | PDFS 0.53, T1 3.01 |
| marrow | 621.4 | 15.5 | PDFS 0.57, T1 1.99 |
| cartilage | 9.1 | 0.2 | PDFS 1.47, T1 1.04 |
| muscle | 1278.6 | 31.7 | PDFS 1.08, T1 1.01 |
| tendon_ligament | 0.4 | 0.0 | PDFS 0.47, T1 0.20 |
| soft_tissue | 552.2 | 13.7 | PDFS 1.44, T1 1.37 |
| cortical_bone | 102.0 | 2.5 | PDFS 0.63, T1 0.81 |

Reference muscle on T1, fat / reference 3.18.

MRI bone detection (T1+FS): marrow space 571.6 cm3, cortex 119.2 cm3 (dark rim 114.1 cm3), bone envelope 690.8 cm3; classes and field used.

Observations: No TR/TE tags: roles from the descriptions (T2 FATSAT -> T2FS in the PDFS slot). Marrow T1 1.9 x muscle (model 1.85-3.1) separates from fat at 2.2. Cartilage was 204 cm3 by intensity (fluid/muscle borders have cartilage-like intensities); with `adjacent_to_bone` (within 4 mm of the MRI bone envelope) and `post_filter: false` it is 9 cm3 on the femoral, tibial and patellar surfaces. The bone detection adds the subchondral marrow (marrow 406 -> 621 cm3) and a cortical_bone class (102 cm3).

### mr_shoulder_01

Channels: PD = stack 5 "COR PD"; PDFS = stack 4 "COR PD FS"; T1 = stack 8 "SAG T1".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| fluid | 29.4 | 1.4 | PD 2.06, PDFS 2.04, T1 0.55 |
| fat | 22.9 | 1.1 | PD 1.44, PDFS 0.46, T1 3.06 |
| marrow | 122.0 | 6.0 | PD 1.19, PDFS 0.54, T1 1.70 |
| cartilage | 26.7 | 1.3 | PD 1.34, PDFS 1.54, T1 1.01 |
| muscle | 503.8 | 24.7 | PD 1.02, PDFS 0.92, T1 1.01 |
| tendon_ligament | 0.8 | 0.0 | PD 0.30, PDFS 0.09 |
| low_signal | 1.5 | 0.1 | PD 0.00, PDFS 0.00 |
| soft_tissue | 781.9 | 38.3 | PD 1.09, PDFS 0.78, T1 1.22 |

Reference muscle on T1, fat / reference 3.10. Warnings: weak fat mode (muscle-dominated field of view).

MRI bone detection: detected marrow space 2.9 cm3 < min_marrow_cm3 20: not used.

Observations: The muscle finder failed on the first pass (strong surface-coil bias, fat mode weak); the retry takes the weak bright mode at 6014 as fat (fat / muscle 3.10) instead of the percentile fallback. Large "soft tissue" (catch-all) volume. The MRI bone detection finds only 2.9 cm3 of marrow (4 mm slices, coil field of view without skin around it) and is not used, so cartilage keeps its intensity-only result (27 cm3).

### mr_abd_dixon_01

Channels: T2 = stack 0 "t2_haste_cor_p3_mbh"; T1 = stack 2 "t1_vibe_dixon_tra_p4_bh_320_in"; STIR = stack 5 "t2_tse_fs_tra_p2_mbh_320".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| fluid | 154.9 | 0.6 | T2 4.79, T1 0.61, STIR 7.30 |
| fat | 2817.5 | 11.7 | T2 5.20, T1 2.22, STIR 0.61 |
| marrow | 789.2 | 3.3 | T2 2.35, T1 1.32, STIR 0.82 |
| liver | 380.8 | 1.6 | T2 1.22, T1 1.47, STIR 1.19 |
| kidney | 138.3 | 0.6 | T2 3.05, T1 1.17, STIR 2.18 |
| spleen_soft_tissue | 90.1 | 0.4 | T2 2.22, T1 1.01, STIR 1.83 |
| muscle | 1909.4 | 7.9 | T2 1.06, T1 0.97, STIR 0.92 |
| low_signal | 78.7 | 0.3 | T2 0.10, T1 0.13, STIR 0.26 |
| cortical_bone | 127.2 | 0.5 | T2 1.89, T1 1.22, STIR 1.00 |

Reference muscle on T1, fat / reference 2.20.

MRI bone detection (T1+T2+FS): marrow space 125.1 cm3, cortex 127.2 cm3 (dark rim 127.2 cm3), bone envelope 252.3 cm3; classes and field used.

Observations: Dixon in-phase is now the T1 channel (before: the water image). Separate breath-holds are not registered and the coronal HASTE reference covers more than the axial T1/STIR (22-23 % of the body has no T1/STIR data), so 74 % of the body stays unlabelled. Marrow dropped from 1870 cm3 (visceral fat) to 678 cm3 with the T2 < 3.8 bound; the bone detection (vertebrae, pelvis, ribs) raises it to 789 cm3 and adds cortical_bone 127 cm3 (mostly the one-voxel minimum shell).

### mr_prostate_01

Channels: T2 = stack 0 "t2_tse_sag"; T1 = stack 9 "tfl_dyn_fast_tra_1.5x1.5_t3.5sec".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| fluid | 0.2 | 0.0 | T2 3.99, T1 0.23 |
| fat | 46.8 | 2.6 | T2 3.12, T1 13.72 |
| marrow | 75.2 | 4.2 | T2 1.93, T1 5.72 |
| liver | 6.6 | 0.4 | T2 1.52, T1 1.47 |
| kidney | 2.9 | 0.2 | T2 2.72, T1 1.30 |
| spleen_soft_tissue | 0.7 | 0.0 | T2 2.26, T1 1.12 |
| muscle | 19.9 | 1.1 | T2 1.30, T1 0.82 |
| low_signal | 1.3 | 0.1 | T2 0.21, T1 0.00 |
| cortical_bone | 23.5 | 1.3 | T2 1.78, T1 3.95 |

Reference muscle on T1. Warnings: reference tissue (muscle) not found: no muscle mode between 0.25 and 0.65 of the fat mode 43.7; using the percentile fallback.

MRI bone detection (T1+T2): marrow space 77.4 cm3, cortex 26.3 cm3 (dark rim 27.3 cm3), bone envelope 103.7 cm3; classes and field used.

Observations: Only dynamic (DCE) T1 series exist; the first phase fills the T1 slot as a fallback (T1C accepted after T1). The muscle finder fails on it (fat mode 44); the T2 muscle fallback (`normalization.t2_muscle_fallback`) now takes the reference from the most populated T2 mode between the body P5 and P60 and normalizes T1 by its median in that band (T1 has no coverage of the small T2 muscle mask). QC stays FLAGGED (fat / muscle on T1 6.0); liver 90 -> 7 cm3, muscle 108 -> 20 cm3 (the percentile fallback had scaled everything to muscle-like values). The bone detection on T1 + T2 finds the pelvic bones and femoral heads (marrow 0.2 -> 75 cm3); it is sensitive to the preprocessing: the CPU-only build (CPU denoise and bias correction) finds a marrow space of 31 cm3 instead of 77 cm3 (the data expectations cover both).

### mr_cspine_01

Channels: T2 = stack 3 "T2 SAG"; T1 = stack 4 "T1 SAG"; STIR = stack 5 "STIR SAG".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| csf | 13.0 | 0.3 | T2 5.44, T1 0.55, STIR 3.71 |
| spinal_cord | 13.1 | 0.3 | T2 2.72, T1 1.00, STIR 2.05 |
| disc | 1.7 | 0.0 | T2 1.94, T1 0.80, STIR 1.97 |
| marrow_fatty | 27.2 | 0.7 | T2 2.89, T1 1.91, STIR 0.74 |
| low_signal | 3.9 | 0.1 | T2 0.26, T1 0.45, STIR 0.22 |
| fat | 896.9 | 23.3 | T2 5.64, T1 3.51, STIR 0.92 |
| muscle | 901.2 | 23.4 | T2 1.08, T1 1.03, STIR 0.93 |
| fluid | 3.3 | 0.1 | T2 4.58, T1 0.76, STIR 3.41 |
| soft_tissue | 612.3 | 15.9 | T2 2.52, T1 1.55, STIR 0.88 |
| posterior_elements | 118.8 | 3.1 | T2 3.02, T1 1.96, STIR 0.86 |

Reference muscle on T1, fat / reference 3.72, CSF P99 / muscle on T2 7.4. Warnings: fat / muscle on T1 outside the expected range.

MRI bone detection: detected marrow space 3.8 cm3 < min_marrow_cm3 20: not used.

Observations: New preset mr_spine_cervicothoracic (BodyPartExamined CSPINE). The lumbar preset found no cord (cervical cord T2 2.3 x muscle, below the lumbar cord range) and no vertebral bodies or discs; the generic column band and whole-canal cord range give cord 12.5 cm3 and marrow 24 cm3. QC flagged: fat / muscle 3.72 > 3.5. The MRI bone detection is not used: the vertebral marrow is red marrow (T1 close to muscle, not fat-like), and the enclosed fat it found (paraspinal and posterior soft tissue, 481 cm3) lies outside the vertebral bodies and the column band and is removed by the spine filter (3.8 cm3 left, below the 20 cm3 gate).

### mr_tspine_01

Channels: T2 = stack 7 "Tsp Sag T2"; T1 = stack 5 "Tsp Sag T1"; STIR = stack 6 "Tsp Sag STIR".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| csf | 31.0 | 1.3 | T2 5.44, T1 0.59, STIR 5.06 |
| spinal_cord | 9.3 | 0.4 | T2 2.28, T1 1.04, STIR 2.69 |
| disc | 6.5 | 0.3 | T2 2.27, T1 1.05, STIR 2.64 |
| marrow_fatty | 30.5 | 1.2 | T2 3.93, T1 2.50, STIR 1.38 |
| low_signal | 2.0 | 0.1 | T2 0.29, T1 0.39, STIR 0.29 |
| fat | 164.3 | 6.6 | T2 4.76, T1 3.15, STIR 1.14 |
| muscle | 199.1 | 8.0 | T2 1.09, T1 1.00, STIR 1.20 |
| fluid | 1.8 | 0.1 | T2 4.19, T1 0.75, STIR 4.44 |
| soft_tissue | 360.7 | 14.5 | T2 2.41, T1 1.54, STIR 1.56 |
| posterior_elements | 76.4 | 3.1 | T2 3.25, T1 2.06, STIR 1.26 |

Reference muscle on T1, fat / reference 3.42, CSF P99 / muscle on T2 7.0. Warnings: muscle component small; spatial/erosion constraints relaxed; fat suppression incomplete on STIR: fat-like voxels (T1 >= 2 x muscle) have median 1.61 x muscle (expected < 1.5); fat may stay unlabelled.

MRI bone detection: detected marrow space 5.7 cm3 < min_marrow_cm3 20: not used.

Observations: mr_spine_cervicothoracic. Muscle component small (thin paraspinal muscle in the posterior 40 %), QC flagged. Mediastinum, lung and heart dominate the unlabelled volume. The MRI bone detection is not used: the spine filter keeps 5.7 cm3 in the vertebral bodies / column band (67 cm3 of enclosed fat elsewhere dropped), below the 20 cm3 gate.

### mr_breast_01

Channels: T2 = stack 1 "T2 fse ax bilat"; T1 = stack 0 "T1 se ax bilat"; STIR = stack 2 "Ir fse ax bilat".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| fat | 0.2 | 0.0 | T2 3.10, T1 2.46, STIR 0.76 |
| marrow | 130.7 | 4.1 | T2 1.94, T1 1.57, STIR 1.12 |
| soft_tissue | 13.7 | 0.4 | T2 2.14, T1 1.61, STIR 1.56 |
| muscle | 172.6 | 5.3 | T2 1.05, T1 1.04, STIR 0.96 |
| low_signal | 2.6 | 0.1 | T2 0.00, T1 0.00, STIR 0.00 |

Reference muscle on T1, fat / reference 3.67. Warnings: muscle component small; spatial/erosion constraints relaxed; fat / muscle on T1 outside the expected range; fat suppression incomplete on STIR: fat-like voxels (T1 >= 2 x muscle) have median 2.93 x muscle (expected < 1.5); fat may stay unlabelled.

MRI bone detection: detected marrow space 0.0 cm3 < min_marrow_cm3 20: not used.

Observations: The dynamic VIEWS series (fat-suppressed 3-D GRE) was the T1 channel; it is now T1C and the spin-echo T1 is used. Fat is not suppressed on the inversion-recovery series (fat-like voxels STIR 2.9 x muscle; analyze warns), so fat fails the STIR bound and 90 % of the body stays unlabelled; the pectoral muscle is thin (QC flagged). Known limitation: without a nulled fat channel the generic preset cannot separate fat from fibroglandular tissue; the bone detection finds no enclosed marrow and is not used.

### mri_lumbar

Channels: T2 = stack 4 "3D Sag T2 Cube v4"; T1 = stack 5 "Sag T1"; STIR = stack 3 "Sag STIR".

| class | cm3 | % body | channel medians |
|---|---|---|---|
| csf | 20.0 | 0.4 | T2 8.57, T1 0.65, STIR 4.58 |
| spinal_cord | 0.9 | 0.0 | T2 3.07, T1 1.02, STIR 2.28 |
| cauda_equina | 0.5 | 0.0 | T2 2.90, T1 0.98, STIR 2.15 |
| disc_annulus | 70.7 | 1.4 | T2 1.25, T1 1.02, STIR 0.63 |
| marrow_fatty | 162.2 | 3.3 | T2 5.65, T1 2.36, STIR 1.11 |
| marrow_edema | 0.0 | 0.0 | T2 3.95, T1 1.27, STIR 2.24 |
| low_signal | 6.0 | 0.1 | T2 0.26, T1 0.57, STIR 0.24 |
| fat | 769.1 | 15.6 | T2 7.04, T1 2.90, STIR 1.02 |
| muscle | 536.1 | 10.8 | T2 1.04, T1 1.02, STIR 0.96 |
| fluid | 0.2 | 0.0 | T2 6.68, T1 0.76, STIR 4.05 |
| viscera | 7.9 | 0.2 | T2 2.76, T1 1.21, STIR 1.86 |
| vessels | 0.2 | 0.0 | T2 3.35, T1 1.10, STIR 2.73 |
| posterior_elements | 94.6 | 1.9 | T2 4.89, T1 2.12, STIR 1.07 |
| cortical_bone | 25.6 | 0.5 | T2 5.26, T1 2.14, STIR 1.06 |

Reference muscle on T1, fat / reference 3.01, CSF P99 / muscle on T2 13.8.

MRI bone detection (T1+T2+FS): marrow space 120.1 cm3, cortex 32.8 cm3 (dark rim 42.4 cm3), bone envelope 153.0 cm3; classes and field used.

Observations: Local study; mr_spine ranges unchanged. With `--mr-bone-classes off --mr-bone-field off` the class voxel counts are identical to tests/baselines (presets_lumbar_gpu / presets_lumbar_cpu); the defaults (bone override: marrow_fatty 150 -> 162 cm3, cortical_bone 26 cm3; spine filter: 6 bone components kept, 12 outside the vertebral bodies dropped, 21 cm3) are the baselines mri_lumbar_bone_{gpu,cpu}.txt.

