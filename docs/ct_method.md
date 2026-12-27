# CT bone surface: local half-maximum field

Source: `src/core/ct_bone.h`, `src/core/ct_bone.cpp`, `src/core/ct_bone_gpu.cu`
(stub `src/core/ct_bone_gpu_stubs.cpp`), building blocks in `src/core/vol_morph.*`.
Tests: `tests/test_ct_bone.cpp` (ctest `ctbone_*`).

## Why not a global threshold

A thin bony plate (temporal bone, orbital walls, ossicles, cortex of a vertebra) is
blurred by the scanner point spread function. Its peak HU drops with thickness, so a
single global level (for example 226 HU or 600 HU) places the edge at a
thickness-dependent position: thick plates are over-sized by about 0.43 mm at 226 HU,
thin plates are lost at 600 HU. Half-maximum edge detection puts the edge where the
profile crosses the mean of the *local* peak and the *local* background, which is
unbiased for any plate that is thick compared with the blur and degrades gracefully
below that. Prevrhal et al. 1999 (PREVRHAL1999, Phys Med Biol 44(3):751-764, PMID 10211808)
show that cortical width is measured within 10 % only above about the PSF FWHM (0.9 mm with a
standard kernel); Belden et al. 2003 (BELDEN2003, Radiology 226(2):337-343, PMID 12563123)
found apparent dehiscence of the superior semicircular canal in 18 of 100 control ears on
1.0 mm collimation that was intact bone on 0.5 mm collimation (partial-volume loss of thin
bone); Hangartner 2007 (HANGARTNER2007, J Musculoskelet Neuronal Interact 7(1):9-16, PMID
17396001) puts the geometrically accurate edge threshold at 49 % of the density difference
between adjacent tissues, i.e. the half maximum; Treece et al. 2010 (TREECE2010, Med Image Anal
14(3):276-290, PMID 20163980) quantify the threshold bias below about 1 mm. All four were checked
against PubMed (keys in `docs/research/threshold_sources.json`, list in `docs/references.md`).

## Method (port of the ctscans `iso.py` field)

For every voxel, with I the HU volume and G(s) a Gaussian of standard deviation s mm:

    P = max filter, half-width r_peak, of G(sigma_peak) * I        (local peak)
    B = clip( min filter, half-width r_bg, of G(sigma_bg) * I , bg_lo, bg_hi )
    T = G(sigma_T) * clip( (P + B) / 2 , T_floor, T_ceil )
    field = I - T                                                (bone where field > 0)

The 0 level of the field is the bone surface (marching cubes on `field`).

| parameter | default | meaning |
|---|---|---|
| rPeakMm | 0.8 mm | half-width of the box max filter (per axis, round-half-even in voxels) |
| rBgMm | 1.0 mm | half-width of the box min filter |
| sigmaPeakMm | 0.15 mm | pre-smoothing before the max (suppresses single-voxel noise peaks) |
| bgSigmaMm | 0.25 mm | pre-smoothing before the min |
| sigmaTMm | 0.4 mm | smoothing of the threshold map |
| bgLo, bgHi | -1000, 100 HU | background clip (air .. soft tissue) |
| tFloor, tCeil | 200, 900 HU | threshold clip: never below 200 HU, never above 900 HU |
| globalLevelHu | 226 HU | level of the `Global` method (field = I - level) |

Implementation details:

* Anisotropic spacing: every radius and sigma is converted per axis (mm / spacing). The
  Gaussian kernel radius is int(4 sigma + 0.5) voxels (scipy convention); box half-widths
  use round-half-even, as numpy does.
* Max/min filters: van Herk / Gil-Werman running max/min, O(1) per voxel and axis,
  separable.
* NaN-aware: NaN voxels (outside the reconstructed field of view) are ignored by the
  Gaussian (normalized by the weight sum of finite voxels) and treated as padding by the
  max/min; a voxel whose window has no finite voxel stays NaN.
* Boundary: nearest (edge replication) for all filters.
* z-slabs with halo: the volume is processed in slabs of at most maxSlabVoxels voxels.
  The halo is exact, H = R_T,z + max(r_peak,z + R_peak,z, r_bg,z + R_bg,z) slices
  (R = Gaussian radius), so the result is bit-identical for any slab size (tested).
* Threads: per-axis passes are parallel over rows with the project ThreadPool.
* Accumulation in double; the CUDA path (`ct_bone_gpu.cu`) uses the same kernels, the
  same accumulation order and __fadd_rn/__fmul_rn in the combination step, so CPU and
  GPU agree to 0 HU (requirement: 1e-3 HU). The GPU is used when the compute policy
  allows it (`ComputePolicy::mode()`, `gpuAvailable()`), the volume has at least
  minGpuVoxels voxels and VRAM suffices (slab size = free VRAM minus 768 MB); any CUDA
  failure falls back to the CPU path.

## Noise-adaptive floor (iso.py lines 296-318)

On noisy reconstructions (sharp kernels, thin slices, low dose) the 200 HU floor lets
noise peaks in soft tissue become bone. With `noiseAdaptiveFloor` the floor is raised
from the measured noise:

1. In the central noiseBoxMm sub-box, on a subgrid with a sample spacing of about
   0.32 mm: soft tissue = voxels of the 1 mm Gaussian-smoothed image in (5, 90) HU whose
   smoothed range over a 5-sample window is below 40 HU, eroded twice with the
   6-neighbourhood.
2. Noise sd = population standard deviation of I - G(1 mm, reflect) * I in that mask;
   soft mean = mean of I there.
3. Only when sd > noiseTargetHu (40 HU) the floor is raised:
   T_floor = max(T_floor, soft mean + floorKSd x sd), floorKSd = 4.
4. Extension (not in iso.py): when the central box holds fewer than 1000 soft-tissue
   samples (the box lies in air, bone or bowel gas, or spans few thick slices -- foot,
   pelvis and whole-body CT), the estimate is repeated once with a box of 3 x noiseBoxMm
   (at most about 27 x the voxels of the first box, so memory stays bounded). The box used is
   logged and written to `project.json` (`bone.ct.noise.box_mm`). Test: `ctbone_noise_floor`
   (air core: 40 mm box without samples, 120 mm box finds the noisy shell and raises the
   floor).

| case | measured sd | floor |
|---|---|---|
| white noise sd 20 HU | 19.94 HU (MAD 19.90) | 200 HU (unchanged) |
| white noise sd 100 HU | 99.72 HU | 438.9 HU |
| plate phantom, sd 100 HU | | 437.9 HU; soft-tissue false positives 5.33 % -> 0.0038 % |
| real temporal-bone CT | 96.1 HU (soft mean 47.6 HU) | 432.1 HU |

Cross-check against the Python reference on a 200x200x120 crop of the real CT: floor
435.781126 (C++) versus 435.781075 (Python), identical sample count (1,263,765); field
maximum difference 2.4e-4 HU, no sign disagreement.

## Phantom results

Plate phantom (port of `plate_phantom`/`measure_plates`): plates of thickness t in soft
tissue (40 HU) with bone 1600 HU, 0.08 mm voxels, Gaussian blur, noise, seed 0; bias =
measured thickness (from the field zero crossings) minus t, in mm.

| t (mm) | 0.1 | 0.2 | 0.3 | 0.4 | 0.5 | 0.6 | 0.7 | 0.8 | 0.9 | 1.0 |
|---|---|---|---|---|---|---|---|---|---|---|
| local half-max | +0.377 | +0.310 | +0.236 | +0.178 | +0.132 | +0.093 | +0.067 | +0.046 | +0.035 | +0.027 |
| global 226 HU | +0.335 | +0.419 | +0.423 | +0.435 | +0.435 | +0.428 | +0.436 | +0.431 | +0.431 | +0.437 |
| global 600 HU | lost | +0.091 | +0.151 | +0.159 | +0.164 | +0.165 | +0.162 | +0.165 | +0.163 | +0.163 |

Seeds 1-4: 0.6 mm bias in [+0.0922, +0.0928], 1.0 mm bias in [+0.0261, +0.0265]. The
Python reference gives the same local values (+0.377 ... +0.026) and global 226 HU values
(+0.335 ... +0.436). The test tolerance is 0.02 mm against this table (table values are
rounded to 0.005, noise jitter about 1e-3, seed spread below 0.005).

Plates with air on one side (mastoid air cells, sinus walls):

| t (mm) | 0.1 | 0.2 | 0.3 | 0.4 | 0.5 | 0.6 | 0.7 | 0.8 | 0.9 | 1.0 |
|---|---|---|---|---|---|---|---|---|---|---|
| local half-max | lost | +0.215 | +0.236 | +0.221 | +0.188 | +0.152 | +0.114 | +0.088 | +0.068 | +0.058 |
| global 226 HU | lost | +0.191 | +0.228 | +0.243 | +0.244 | +0.241 | +0.246 | +0.242 | +0.243 | +0.245 |

Spheres (0.4 mm blur), mean radius of the field zero level:

| sphere | local half-max error | global 226 HU error |
|---|---|---|
| R 2.5 mm | -0.0043 mm (sd 0.0045) | +0.204 mm |
| R 5.0 mm | +0.0007 mm | +0.210 mm |

Anisotropic voxels (0.08 x 0.3 x 0.5 mm, rotated affine): half-widths r_peak 10/3/2,
r_bg 12/3/2 voxels; in-plane plate biases +0.376 ... +0.026 (as isotropic); across
0.5 mm slices a 1.0 mm plate +0.096 mm and a 2.0 mm plate +0.032 mm.

## Real CT and timing

Temporal-bone CT (local alias `ct_temporal_a`, series 4, 512 x 512 x 214,
0.192 x 0.192 x 0.300 mm), noise floor enabled:

| item | value |
|---|---|
| load | 0.11 s |
| CPU field | 1.12 s (3 slabs of 106 slices, halo 11) |
| GPU field | 0.33 s; CPU/GPU maximum difference 0 HU |
| voxels > 1000 HU | 2,702,953, all with field > 0 (fraction 1.00000, required > 0.99) |
| bone volume | 35.6 cm3; > 700 HU 0.959, 150..700 HU 0.041 |
| noise | sd 96.1 HU (MAD 91.8 HU), floor 432.1 HU |
| HU percentiles | P1 -2048, P50 -24, P99 1770 |

GPU equality on synthetic volumes with NaN (160 x 150 x 120 and 96 x 96 x 60): maximum
difference 0 HU (CPU 0.040 s, GPU 0.010 s for the first).

## Pipeline integration

`dicomproc build` / `build_project` compute the field after normalization for every CT build
(`src/core/bone_pipeline.*`, stage `ct_bone` in the timing table):

1. The preset block `ct_bone` (`docs/config_schema.md`) and the command line give the method
   and parameters: `--ct-bone local_halfmax|global|off`, `--ct-bone-level HU` (global level,
   default 226), `--ct-bone-floor HU` / `--ct-bone-ceil HU` (default 200 / 900),
   `--ct-bone-noise-floor on|off` (default on in the pipeline), `--ct-bone-params
   rpeak,rbg,sigma_t` (mm, default 0.8,1.0,0.4). The values used are written to `tissues.json`
   (block `ct_bone`), `project.json` (`bone.ct`: parameters, floor used, noise sd, soft-tissue
   mean, GPU, slabs, halo, seconds, bone volume) and the build log (`ct bone: ...`).
2. The field is stored as the `BONE` channel (`ch_BONE.nii.gz` = `norm_BONE.nii.gz`, units HU:
   HU above the local threshold) and listed in `project.json` `fields` with level 0.
3. GPU or CPU: compute policy kernel `ct_bone` (measured by `dicomproc bench`, default: GPU
   from 1 Mvoxel when a CUDA device is present), `--no-gpu` forces the CPU path. The CPU path
   works in z slabs of at most 32 Mvoxels with an exact halo, so memory stays bounded on
   whole-body CT.
4. Classes (`ct_default`): `cancellous_bone` and `cortical_bone` require `BONE >= 0`, so their
   outer label boundary is the half-maximum surface. Metal has no BONE range: its HU (>= 2900)
   always exceeds the 900 HU ceiling of the threshold, so BONE > 0 holds anyway.
   `cancellous_bone` has `field_band_mm: 1.5`: trabecular bone deeper than 1.5 mm inside the
   (hole-filled) bone keeps the class even below the local threshold of its cortex. Both bone
   classes have `field_fallback: soft_tissue`: the partial-volume layer outside the surface
   next to accepted bone becomes soft tissue. For the cancellous connectivity rule, voxels in
   the HU range that fail only the BONE range still connect the bone.
5. Meshes: both bone classes have `mesh_field: "BONE"`, `mesh_iso: 0`; the mesh is the zero
   level of BONE restricted to the class region dilated by 2 voxels, with vertices on the field
   crossing locked during smoothing (`docs/config_schema.md`). Tests: `bonepipe_field_mesh`
   (sphere phantom: all vertices on the field crossing, mean |field| 7e-7 mm against 0.058 mm
   for the label mesh) and `ctbone_field_mesh_real` (192 x 192 x 96 crop of the temporal-bone
   CT, label BONE >= 0 & HU >= 150: 94 % of 465 320 vertices locked, |BONE| at the vertices
   median 0.015 HU, P90 0.05 HU).

`--ct-bone off` restores the previous behaviour (HU ranges only, label meshes).

### Pipeline results (10 CT studies)

`dicomproc build` with the defaults (CUDA build; the field on the GPU). Floor = threshold floor
used (raised by the noise floor when the soft-tissue noise sd exceeds 40 HU); bone = BONE > 0 in
the body; class volumes in cm3 without -> with the BONE field (`--ct-bone off` gives the
"without" values).

| alias | floor HU | noise sd HU | samples (box) | field s | bone cm3 | cancellous | cortical | contrast_enhanced | soft_tissue |
|---|---|---|---|---|---|---|---|---|---|
| ct_head_01 | 313 (raised) | 66.0 | 342498 (40 mm) | 0.50 | 138.6 | 180.1 -> 91.8 | 89.4 -> 89.9 | 22.2 -> 19.6 | 1018.6 -> 1113.0 |
| ct_chest_01 | 200 | 16.4 | 21734 (40 mm) | 0.26 | 582.9 | 615.2 -> 448.2 | 231.9 -> 235.2 | 29.0 -> 27.2 | 5294.7 -> 5464.2 |
| ct_abdpelvis_contrast_01 | 200 | 13.0 | 282418 (120 mm) | 0.66 | 811.8 | 489.1 -> 312.3 | 67.5 -> 68.8 | 615.0 -> 685.6 | 6100.8 -> 6205.7 |
| ct_foot_01 | 250 (raised) | 43.7 | 297 (120 mm) | 0.40 | 169.7 | 321.9 -> 201.1 | 58.2 -> 56.2 | 9.5 -> 1.6 | 527.2 -> 659.6 |
| ct_hip_implant_01 | 200 | 14.3 | 53 (120 mm) | 0.28 | 1077.4 | 1167.1 -> 987.7 | 294.6 -> 291.0 | 10.1 -> 6.8 | 7588.1 -> 7778.5 |
| ct_wholebody_01 | 200 | 16.6 | 1571 (120 mm) | 0.88 | 2655.1 | 3988.1 -> 3255.9 | 255.3 -> 254.2 | 135.7 -> 123.3 | 20861.1 -> 21620.6 |
| ct_cspine_01 | 200 | 7.4 | 95813 (40 mm) | 0.67 | 276.9 | 255.7 -> 201.2 | 113.5 -> 113.2 | 6.2 -> 5.8 | 1640.4 -> 1696.0 |
| enh_ct_01 | 200 | n/a | 0 (40 mm) | 0.46 (CPU) | 0.0 | 0.0 -> 0.0 | 0.0 -> 0.0 | 0.0 -> 0.0 | 217.7 -> 217.7 |
| ct_temporal_a | 432 (raised) | 96.1 | 1790549 (40 mm) | 1.71 | 35.6 | 38.8 -> 6.1 | 37.0 -> 35.1 | 5.9 -> 20.0 | 229.7 -> 251.9 |
| ct_iac_b | 200 | 39.5 | 167051 (40 mm) | 0.30 | 162.2 | 35.2 -> 23.1 | 180.7 -> 165.9 | 9.7 -> 9.2 | 1244.9 -> 1275.1 |

Samples (box): soft-tissue samples of the noise estimate and the central box used (120 mm =
the retry, step 4 of the noise floor); "n/a": no homogeneous soft tissue (enh_ct_01 is a small
phantom-like volume), the floor stays at 200 HU. Field times (machine load average about 15 from
other jobs): 0.2-0.8 s on the GPU; the whole-body CT on the CPU (`--no-gpu`) 2.0 s in 3 slabs.
Cancellous bone drops by 15-45 % on body CT: the partial-volume layer outside the half-maximum
surface (150-700 HU, median about 165 HU) is soft tissue now, and the cancellous volume is the
bone inside the surface. Cortical bone is unchanged within 4 % (ct_iac_b -8 %: thin
temporal-bone plates above 700 HU outside the local half maximum of the petrous bone).
contrast_enhanced rises only on the contrast abdomen (+71 cm3): 150-700 HU voxels that were
cancellous bone by connection to the skeleton but lie outside the half-maximum surface and
farther than max(1.5 mm, 2 x the slice spacing) from it, mainly enhanced vessels next to bone;
on the foot and whole-body CT it falls (9.5 -> 1.6, 135.7 -> 123.3 cm3) because the field
fallback turns the partial-volume layer next to bone into soft tissue. The band and the
fallback only assign a class where its row accepts the voxel's spatial hints (inside the body):
no voxel outside the body mask gets a tissue class (checked on all 10 studies). The foot CT (bone kernel, soft-tissue
sd 44 HU in the 120 mm box) gets a raised floor of 250 HU like the head CT (313 HU). On the
noisy temporal-bone CT the raised floor (432 HU) leaves only 6 cm3 of cancellous bone (the
pneumatized temporal bone has little trabecular bone; the rest is partial volume and noise) and
20 cm3 of 150-700 HU voxels away from the bone stay contrast-enhanced tissue (noise, sd 96 HU).

Whole-body CT on the CPU (`--no-gpu`, 512 x 512 x 374 voxels of 0.93 x 0.93 x 2.5 mm,
`--no-meshes`): field 2.0 s (3 slabs of 126 slices, halo 1), field band 2.5 s, fallback 1.3 s;
build 27.5 s against 17.5 s with `--ct-bone off`; peak memory 2.84 GB against 2.06 GB (the
BONE channel is held twice, as `ch` and `norm`, 0.39 GB each; the slab buffers are bounded by
`maxSlabVoxels`).

## CT analysis helpers

`ct_analysis()` reports finite voxels, voxel volume, HU percentiles (1, 5, 25, 50, 75, 95,
99), MAD noise sd and soft-tissue mean, and with a bone field the bone volume and the
fractions of bone voxels above 700 HU (cortical-like), 150..700 HU (cancellous-like) and
below 150 HU. `ct_noise_sd_mad()` estimates noise as 1.4826 x MAD of the high-pass
residual in soft tissue; `ct_hu_percentiles()` samples at most maxSamples voxels.

## Limitations

* Plates thinner than about 2 x blur sd are over-sized (the half-max of a blurred thin
  plate is wider than the plate); the bias is still smaller than with a global level for
  t >= 0.2 mm in soft tissue.
* The background is clipped at 100 HU, so bone next to contrast-filled vessels uses a
  100 HU background.
* On thick-slice data (2.5-3 mm) the radii round to one voxel across slices, so the field
  follows the in-plane half maximum and the slice partial volume.
* The noise floor (sd > 40 HU) raises the threshold above trabecular bone (temporal-bone CT:
  432 HU): thin trabecular bone that is not deeper than `field_band_mm` inside the bone is
  then soft tissue; very noisy soft-tissue voxels above 150 HU away from bone stay
  contrast-enhanced tissue.
