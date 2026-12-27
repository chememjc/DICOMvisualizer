# MRI bone: marrow, cortex, bone field and outline

Source: `src/core/mr_bone.h`, `src/core/mr_bone.cpp` (building blocks in
`src/core/vol_morph.*`). Tests: `tests/test_mr_bone.cpp` (ctest `mrbone_*`).

Cortical bone has almost no MR signal, so bone is found from what it encloses: marrow is
fat (yellow marrow) or fat/water mixture (red marrow) surrounded by a thin dark shell.
`mr_bone_detect()` takes normalized channels on one grid (reference tissue, normally
muscle, = 1.0), each optional -- T1w, T2w, a fat-suppressed fluid-sensitive channel "FS"
(STIR, T2 FS, PD FS) and PD -- plus the body mask, and returns:

* `marrow`, `cortex`, `envelope` (marrow + cortex, hole-filled), `outline` (1-voxel
  boundary of the envelope, for slice overlays): 0/1 label volumes on the input grid;
* `field`: Gaussian of the envelope indicator, surface at 0.5 (marching cubes);
* volumes, component table and a text log.

NaN voxels (outside a stack's coverage) leave that channel unconstrained there.

## Algorithm

1. **Subcutaneous reference.** depth = Euclidean distance (mm, anisotropic EDT) to the
   nearest non-body voxel. The medians of T1 and FS of bright voxels (T1 >= 1.25 x
   t1FatLo) within subcutDepthMm of the skin are the study's adipose-tissue reference.
   Adaptive FS fat threshold: max(fsFatHi, fsAdaptK x FS median), capped at fsFatCap
   (STIR fat suppression is never complete; in the lumbar study subcutaneous fat reads
   1.05 x muscle, so the fixed 0.8 would reject all fat).
2. **Fat-like and low-signal masks.** Fat: T1 >= t1FatLo and (FS <= FS threshold, or
   without FS: T2 >= t2FatLo, or PD >= pdFatLo). Without T1: T2 (or PD) high and FS low.
   Low signal: every available channel <= lowHi (FS: fsLowHi). Red-marrow-like: T1 >=
   redT1Lo and FS <= redFsHi (accepted only inside the marrow envelope).
3. **Outer fat layer.** Fat with depth <= subcutDepthMm connected (within that band) to
   fat touching the skin (depth <= skinTouchMm), by flood fill. The rest is candidate fat.
4. **Enclosure** (`rimMethod`):
   * `Rays` (default): from each candidate voxel 26 rays walk through fat (at most
     maxRayMm). A ray is *rimmed* when, within rimReachVox voxels after leaving the fat,
     it meets a dark voxel (any channel <= rimDarkHi, not fat) and the dark run ends
     within cortexMaxMm in body tissue (a thin shell, not air, bowel gas or a large dark
     organ). Rays leaving the grid or still in fat are not counted; rays leaving the body
     are not rimmed. The per-voxel rimmed fraction is averaged over the candidate fat with
     a normalized Gaussian (enclosureSigmaMm) and voxels >= enclosureFrac are kept.
   * `Component`: per 6-connected fat component the boundary shell is rimmed where an
     all-channel low-signal voxel lies within rimReachVox - 1 voxels; components need a
     rim fraction >= rimFrac. Exact when the cortex is resolved (phantoms), but on real
     1 mm data the cortex is partial-volumed (T1 0.66..0.86 x muscle) and the vertebral
     marrow merges with retroperitoneal and paraspinal fat into one component (1445 cm3,
     rim 0.04 in the lumbar study), so it finds nothing there.
5. **Marrow components.** Kept voxels form 6-connected components (optional erosion
   split, splitMm). Marrow: volume >= minMarrowMm3, shell touching the outer fat layer on
   <= subcutContactFrac, and, when the reference exists, median T1 <= marrowT1MaxRel x
   the subcutaneous-fat T1 and median FS >= marrowFsMinRel x the subcutaneous-fat FS
   (marrow is not pure adipose tissue: hematopoietic cells, water and trabeculae lower
   its fat signal and raise its fat-suppressed signal).
6. **Field-of-view edge.** Marrow components touching the coverage boundary (the grid
   border or a voxel where a used channel is NaN) are dropped unless they hold at least
   edgeKeepMm3 (2 cm3): enclosed-fat false positives cut by the field of view (lumbar study:
   11 components, 5.2 cm3 at 1 mm).
7. **Growth, fill and envelope.** Marrow grows geodesically by marrowGrowMm (6-connected)
   through fat-like or red-marrow-like voxels that are not outer fat and not low signal
   (the enclosure keeps only the well-enclosed core of a cavity). Marrow fill (fillSlices):
   per 26-connected marrow component (its bounding box plus one voxel), holes are filled per
   slice in all three orientations and in 3-D (patchy vertebral marrow: a cavity open to one
   side in 3-D is usually closed in one slice orientation). Marrow envelope = filled marrow
   united with its closing by envelopeCloseMm (gaps <= 2 mm), 3-D hole-filled; fat-like and
   red-marrow-like voxels inside it join the marrow (red/fat partial-volume mixtures).
8. **Cortex: the dark rim outside the marrow envelope.** A voxel is dark when every
   available channel is at or below its threshold; with rimAdaptive the threshold of each
   channel is study-adaptive, max(lowHi, P + rimAdaptFrac x (1 - P)) with P the rimDarkPct
   (5 %) percentile of the body voxels of that channel, i.e. halfway between the darkest 5 %
   and the reference tissue (muscle = 1). Dark voxels outside the envelope, not fat and
   within cortexMaxMm of it are flood-filled (26-connected) from the layer touching the
   envelope (so the cortex is connected to it), cleaned by a 2x2x2 opening that keeps the
   touching layer, and components below cortexMinMm3 are removed. Minimum shell: body voxels
   within minShellVox (1) 6-neighbour steps of the envelope are cortex too, so the outer
   bone surface is closed even where the cortex is partial-volumed.
9. **Bone envelope and field.** 3-D hole fill of the closing (boneCloseMm) of marrow +
   cortex; field = Gaussian (sigmaMm, per axis in mm) of the indicator; 0.5 level = outer
   bone surface. Outline = envelope voxels with a 6-neighbour outside.

Channel combinations: T1 only (fat = T1 high; bright contrast or blood products are
fat-like), T2 + FS (no red-marrow step), T1 + T2, T1 + FS, all. T2 or PD alone cannot
separate fat from fluid and is refused unless allowT2Only.

## Parameters

| parameter | default | meaning |
|---|---|---|
| t1FatLo, fsFatHi, t2FatLo, pdFatLo | 1.6, 0.8, 1.5, 1.5 | fat-like thresholds (x muscle) |
| fsAdaptive, fsAdaptK, fsFatCap | true, 2.0, 2.5 | adaptive FS fat threshold |
| lowHi, fsLowHi | 0.5, 0.5 | low signal (cortex) |
| subcutDepthMm, skinTouchMm, subcutContactFrac | 15, 3, 0.05 | outer fat layer and contact |
| rimMethod | Rays | enclosure criterion |
| rimReachVox | 3 | voxels after the fat in which the dark shell must start |
| rimFrac | 0.6 | Component method: shell rim fraction |
| rimDarkHi | 0.6 | Rays: dark = any channel <= this |
| maxRayMm | 40 | Rays: longest walk through fat |
| enclosureFrac, enclosureSigmaMm | 0.38, 2.0 mm | Rays: smoothed enclosure threshold |
| marrowT1MaxRel, marrowFsMinRel | 0.9, 0.8 | marrow versus adipose tissue |
| minMarrowMm3 | 100 | smallest marrow component |
| splitMm | 0 | erosion split of the components (off) |
| marrowGrowMm | 3.0 | geodesic growth of the marrow |
| envelopeCloseMm | 2.0 | closing of the marrow envelope |
| redT1Lo, redFsHi | 0.9, 2.0 | red-marrow-like voxels inside the envelope |
| fillSlices | true | per-component hole fill per slice (3 orientations) and in 3-D |
| edgeKeepMm3 | 2000 | marrow components touching the coverage boundary are dropped below this |
| rimAdaptive, rimAdaptFrac, rimDarkPct | true, 0.5, 5 | study-adaptive cortex darkness threshold |
| minShellVox | 1 | minimum cortex shell around the marrow envelope (voxels, 0 = off) |
| cortexMaxMm, cortexMinMm3, cortexOpen | 4, 5, true | cortex shell |
| boneCloseMm, sigmaMm | 1.0, 0.8 | bone envelope and field |

## Phantom results

Long bone: 121 x 121 x 40 voxels of 0.5 x 0.5 x 1.0 mm, 3 x 3 in-plane supersampling,
noise sd 0.05; marrow r < 8 mm (T1 2.5, T2 2.2, FS 0.3), cortex r < 10 mm (0.1), muscle
r < 22 mm (1.0), subcutaneous fat r < 27 mm (T1 2.8, T2 2.5, FS 0.3).

| channels | marrow Dice | cortex Dice | envelope Dice | subcut fat as marrow | field radius (truth 10 mm) |
|---|---|---|---|---|---|
| T1 + STIR | 0.988 | 0.939 | 0.997 | 0 | 9.899 mm (sd 0.062) |
| T1 only | 0.988 | 0.942 | 0.998 | 0 | 9.909 mm (sd 0.064) |
| T2 + STIR | 0.995 | 0.940 | 0.997 | 0 | 9.899 mm (sd 0.062) |
| T1 + T2 | 0.988 | 0.939 | 0.997 | 0 | 9.898 mm (sd 0.062) |
| T1 + T2 + STIR | 0.988 | 0.938 | 0.997 | 0 | 9.896 mm (sd 0.061) |
| T1 + STIR, Component method | 0.988 | 0.939 | 0.997 | 0 | 9.899 mm |
| T1 only, Component method | 0.988 | 0.942 | 0.998 | 0 | 9.909 mm |

Muscle labelled cortex: 0 in every run. Without a body mask: marrow Dice 0.988, no
subcutaneous fat as marrow. T1 NaN in 10 of 40 slices: no marrow there (24361 voxels
elsewhere). T2 only and FS only are refused.

Vertebra phantom (0.7 mm voxels): two vertebral bodies with 1.5 mm cortex, red-marrow
islands (T1 1.2, T2 1.1, FS 1.3), a degenerated disc (T1 1.0, T2 3.0, FS 2.5), a deep fat
pad and subcutaneous fat:

| channels | marrow Dice | red islands | envelope Dice | cortex labelled (in envelope) | disc / fat pad / subcut |
|---|---|---|---|---|---|
| T1 + FS | 0.971 | 1.000 | 0.999 | 0.776 (0.993) | 0 / 0 / 0 |
| T1 + T2 + FS | 0.971 | 1.000 | 0.998 | 0.769 (0.991) | 0 / 0 / 0 |

The outer cortex voxel is a partial volume with muscle (T1 0.4..0.7), so about 3/4 of the
cortex is labelled low signal while almost all of it lies in the bone envelope.

## Real data: lumbar spine

Local alias `mri_lumbar`: T1 sagittal, STIR sagittal and 3-D T2 (CUBE), loaded with
series.h, bias-corrected (segment.h, N4-style), resampled onto the T2 CUBE grid at twice
its voxel size (256 x 256 x 105, 1.04 x 1.04 x 1.0 mm). Body mask: smoothed T2 above
0.08 x the median of the Otsu foreground, closed 3 mm, filled per slice and in 3-D,
largest component (5630 cm3). Normalization (test helper): muscle = T1 histogram mode in
0.25..0.65 x the fat mode, +-15 % region eroded, per-channel median.

| item | value |
|---|---|
| subcutaneous fat (x muscle) | T1 3.01, STIR 1.05 -> FS fat threshold 2.10 |
| fat-like / low signal / outer fat | 1690.7 / 286.2 / 233.4 cm3 |
| enclosed fat (smoothed enclosure >= 0.38) | 130.0 cm3, 63 components >= 100 mm3 |
| marrow components | 38 (largest: T1 0.79..0.84, FS 0.98..1.13 x subcutaneous fat) |
| geodesic growth | +109.9 cm3 |
| **marrow inside the body** | **191.2 cm3** (test requires > 50 and < 400) |
| cortex | 0.6 cm3 |
| bone envelope | 192.0 cm3 |
| time | 0.73 s (whole test about 4 s) |
| T1 only | marrow 2.8 cm3 |
| T2 + STIR only | marrow 391.1 cm3, cortex 14.7 cm3 |

Rejected examples: a deep part of the subcutaneous fat (T1 0.91 x subcutaneous fat,
contact 0.31), two enclosed fat regions 6..9 mm below the skin with well-suppressed fat
(FS 0.39 and 0.60 x subcutaneous fat). The overlays (marrow red,
cortex green, outline yellow) show the L1..S1 vertebral bodies and parts of the posterior
elements; small false positives remain in the posterior soft tissue at the lower edge of
the field of view.

## Pipeline integration

`dicomproc build` runs the detection after normalization (`src/core/bone_pipeline.*`, stage
`mr_bone`) when the preset has an `mr_bone` block with `classes` or `field` on (all six MR
presets) or a class uses a bone spatial hint; `docs/config_schema.md` has the block, the
toggles (`--mr-bone-classes on|off`, `--mr-bone-field on|off`, `--mr-bone-param NAME=VALUE`) and
the priority rule of the class override.

* Detection grid: the channels are box-averaged onto a grid of integer factors of the project
  grid with voxels of at least `grid_mm` (1 mm), because the parameters were calibrated at
  about 1 mm (on the 0.5 mm lumbar project grid the rays and the enclosure find little marrow).
  The field and the masks are interpolated back (trilinear; the masks at 0.5).
* Body mask for the detection: the pipeline body mask united with a loose mask (Otsu-based,
  low threshold) of the first of T2 / T1 / FS / PD, closed by 3 mm and hole-filled per slice in
  three orientations and in 3-D, so dark interior regions are not taken for the skin.
* Spine filter (presets with spine anatomy and a detected canal): 26-connected bone components
  with less than `spine_overlap` (25 %) of their voxels in the vertebral bodies or the spinal
  column band (spatial hint masks) are dropped and the field is recomputed from the kept
  envelope (`bone.mr.spine_filter` in project.json).
* Gate: a detection with a marrow space below `min_marrow_cm3` (20 cm3) is not used.
  Refinement of the range-based marrow class is skipped when the detected marrow space is
  below `refine_min_ratio` (0.5) x that class (partial detection).
* Output: `bone_mask.nii.gz` (1 marrow, 2 marrow space, 3 cortex), `field_BONE.nii.gz`
  (surface 0.5) and `project.json` `bone.mr` (volumes, mode, components, timings, every
  parameter). The `cortical_bone` class (`assigned_by: mr_bone`) and the marrow class are
  meshed from the field (`mesh_field: "BONE"`, `mesh_iso: 0.5`).
* `--mr-bone-classes off --mr-bone-field off` reproduces the earlier labels exactly
  (`presets_lumbar_gpu/cpu`: identical voxel counts); the defaults are covered by
  `presets_lumbar_bone_gpu/cpu` (`tests/baselines/mri_lumbar_bone_*.txt`).

### Pipeline results (9 MR studies)

Volumes in cm3 from `dicomproc build` with the preset defaults; marrow class before -> after
the override (before = `--mr-bone-classes off --mr-bone-field off`). Overlays (sagittal and
axial; marrow red, cortex yellow, envelope outline cyan) were inspected for every study.

| alias | channels | marrow space | cortex (dark rim) | envelope | marrow class | cortical_bone | used |
|---|---|---|---|---|---|---|---|
| mri_lumbar | T1+T2+FS | 120.1 | 32.8 (42.4) | 153.0 | marrow_fatty 149.7 -> 162.2 | 25.6 | yes |
| mr_cspine_01 | T1+T2+FS | 3.8 (360.7 before the spine filter) | - | - | marrow_fatty unchanged (27.2) | 0 | no (< 20 cm3) |
| mr_tspine_01 | T1+T2+FS | 5.7 (52.5 before the spine filter) | - | - | marrow_fatty unchanged (30.5) | 0 | no (< 20 cm3) |
| mr_knee_01 | T1+FS | 571.6 | 119.2 (114.1) | 690.8 | marrow 405.8 -> 621.6 | 102.0 | yes |
| mr_abd_dixon_01 | T1+T2+FS | 125.1 | 127.2 (127.2) | 252.3 | marrow 677.6 -> 789.2 | 127.2 | yes |
| mr_prostate_01 | T1+T2 | 77.4 | 26.3 (27.3) | 103.7 | marrow 0.2 -> 75.2 | 23.5 | yes |
| mr_shoulder_01 | PD+PDFS+T1 | 2.9 | - | - | marrow unchanged | 0 | no (< 20 cm3) |
| mr_brain_01 | T1+T2 | 1.9 | - | - | marrow unchanged | 0 | no (< 20 cm3) |
| mr_breast_01 | T1+T2+FS | 0.0 | - | - | marrow unchanged | 0 | no (< 20 cm3) |

* Lumbar: L1-S1 vertebral bodies; the marrow fill is incomplete in some bodies (disc-level
  partial volume); the spine filter drops 12 components (21 cm3, posterior
  soft tissue and posterior elements), 4 field-of-view edge components dropped.
* Cervical and thoracic spine (5 mm sagittal slices): the vertebral marrow is red marrow (T1
  close to muscle), so it is not fat-like and the rays find no enclosure in the bodies; what
  the detection found was enclosed fat between the paraspinal muscles and in the posterior
  soft tissue (seen on the slice overlays). The spine filter removes it (481 and 67
  cm3) and the rest is below the gate, so these studies keep their range labels.
* Knee: femoral and tibial epiphyses and the patella; marrow +216 cm3 (the subchondral
  marrow that the T1 range called fat), the dark rim is the cortex and the subchondral plate.
  Cartilage (`adjacent_to_bone`, `post_filter: false`): 204 cm3 -> about 9 cm3.
* Abdomen (Dixon): vertebral bodies, pelvis and ribs; the cortex volume equals the minimum
  shell (one 1-2 mm voxel around a fragmented marrow envelope, 64 components).
* Prostate: pelvic bones and femoral heads on T1 + T2 (no fat-suppressed channel); the
  marrow class was 0.2 cm3 before (marrow T1 above its range), 75 cm3 after. Without a
  fat-suppressed channel the detection is sensitive to the preprocessing: the CPU-only build
  (CPU denoise and bias correction) gives a marrow space of 31 cm3 instead of 77 cm3.
* Shoulder (4 mm slices, coil field of view without skin around it), brain (thin diploe) and
  breast (fat suppression incomplete, no enclosed marrow in the field of view): below the
  gate, no override, no field; bone hints are ignored there.

Timing (shared host, load average 12-23): the `mr_bone` stage (coarse grid, loose body mask,
detection, interpolation back) takes 0.2-3 s and the detection itself 0.2-2.2 s; on the 0.5 mm
lumbar project grid (512 x 512 x 210) the stage took 3.7 s before the spine filter (which adds the
spine masks, otherwise computed by classify, and a component labelling), of which 0.1 s resampling to the
detection grid and 0.9 s interpolation back (both parallel over z slices).

## Limitations

* Cortex at 1 mm is partial-volumed and rarely dark on all channels: the dark rim is
  sparse on real data (0.4-1.8 cm3 on the pipeline studies); the minimum shell (one voxel
  of the detection grid around the marrow envelope) closes the bone surface, so the bone
  field lies about one voxel outside the endosteal surface rather than on the periosteum.
* Thick slices (knee 6 mm, shoulder and brain 4-5 mm): the minimum shell is one slice
  thick across slices; the shoulder (no skin around the coil field of view, humeral head
  not enclosed by a dark rim on 4 mm slices) and the brain (thin diploe, T1 + T2 only)
  give less than min_marrow_cm3 of marrow and the detection is not used there.
* The marrow/adipose rules (marrowT1MaxRel, marrowFsMinRel) use the patient's own
  subcutaneous fat. In very fatty (elderly, irradiated) marrow the marrow T1 approaches
  that of fat and the test can reject marrow; set marrowT1MaxRel = 0 to disable.
* T1 only (no FS channel) uses only the T1 darkness for the rays: on the lumbar study
  this found 2.8 cm3; T2 + STIR without T1 over-segments (391 cm3, fluid-like fat
  boundaries). The full T1 + T2 + FS combination is recommended.
* The Rays parameters (rimDarkHi 0.6, enclosureFrac 0.38) were chosen on the lumbar study
  and the phantoms; on joint coils the fat saturation is weaker near the skin, so the
  `mr_joint` preset lowers marrowFsMinRel to 0.6 (knee: epiphyseal marrow 0.73-0.75 x the
  subcutaneous-fat FS signal).
* Larger growth (marrowGrowMm 6) fills the vertebral bodies more completely but leaks
  through lower lumbar discs (disc T1 is close to red marrow); the default stays 3 mm and
  the spine presets keep disc classes out of the override.
* Normalization and the body mask are the caller's job (the test helpers are simple).
