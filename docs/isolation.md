# Isolation tools

Source: `src/core/isolate.h`, `src/core/isolate.cpp` (building blocks in
`src/core/vol_morph.*`). Tests: `tests/test_isolate.cpp` (ctest `isolate_*`).

All functions work on plain `LabelVolume`s (uint8 class ids with the voxel-to-LPS affine)
and are CPU, deterministic and linear in the voxels touched. Class sets are given as a
`ClassSelection` (`of({1, 3})`, `all_nonzero()`).

## 1. Seed component with erosion split

`isolate_component(labels, sel, seed, opt, outMask, res)`

* Plain mode (`erodeMm = 0`): the connected component of the seed voxel inside the
  selected classes, 6-, 18- or 26-connected. Scanline flood fill on a single state array
  (one memory stream).
* Erosion split (`erodeMm > 0`): thin bridges (for example a vessel touching a bone, two
  bones in contact through partial volume) are cut.
  1. The work is restricted to the plain component's bounding box plus ceil(r / spacing)
     + 1 voxels.
  2. The selection is eroded by the ellipsoid of radius erodeMm (anisotropic exact EDT,
     Felzenszwalb-Huttenlocher).
  3. The seed's component of the eroded mask is taken. If the seed was eroded away, the
     nearest surviving voxel within erodeMm is used (`seedMoved`); if there is none, the
     plain component is returned.
  4. Competitive geodesic reconstruction inside the plain component (Dial bucket queue,
     quantum min(spacing) / 8, ties to the smaller label): every voxel goes to the eroded
     core it is geodesically nearest to, so a bridge thinner than 2 x erodeMm is split
     where the fronts meet and no voxel of the seed's own structure is lost.
* `IsolateResult`: voxels, mm3, plain voxels, number of eroded cores, seed used,
  bounding box, seconds.

Measured:

| case | result |
|---|---|
| dumbbell (two spheres joined by a rod), erodeMm 2.0 | sphere A 5137/5137 kept, sphere B 0, rod 98/185, 2 cores, 0.008 s |
| 512 x 512 x 400, one 38.7 M voxel component with 5 % inclusions, 6-connected | 0.30 s |
| same, 26-connected | 0.49 s (requirement < 1 s; the test asserts it in release builds) |

## 2. ROI box

* `roi_box_from_voxels(a, b, nx, ny, nz)`: every voxel whose centre lies in the box
  spanned by two continuous voxel-coordinate corners, clipped to the grid.
* `roi_box_from_lps(a, b, ijk2lps, ...)`: the 8 corners of an LPS (mm) box are mapped to
  voxel space and their per-axis extent is used (axis-aligned in voxel space; for an
  oblique grid this is the voxel box enclosing the LPS box).
* `roi_mask` (1 inside), `roi_apply` (set outside voxels to a value), `roi_crop` (any
  volume type; the affine origin is shifted so world positions are preserved).

## 3. Island removal

`remove_islands(labels, sel, {minMm3, connectivity, reassignToNeighbour})`: per selected
class, components strictly smaller than minMm3 are relabelled with the majority class of
their face neighbours (ties to the smaller label) or set to 0.

## 4. Hole filling

`fill_holes_per_class(labels, sel, {fill3d, perSlice2d, sliceAxis, overwriteOtherClasses})`:
per selected class, 3-D cavities (background not 6-connected to the volume border) and/or
per-slice 2-D holes (4-connected background in the slice; sliceAxis 0/1/2 or -1 for all
three) are filled. By default only background voxels are filled; other classes inside the
hole are kept unless overwriteOtherClasses.

## 5. Label edit layer

`LabelEdits` is a sparse overlay (voxel index -> label) on top of a base label volume, so
edits survive recomputation of the base segmentation and are cheap to store.

* `apply_brush(base, Brush)`: sphere or disc of radiusMm (in mm, anisotropic spacing),
  centre in continuous voxel coordinates. The disc is the slab of voxels whose signed
  distance from the plane (LPS normal) lies in the half-open interval (-h, h], h = half
  the voxel extent along the normal, so exactly one voxel layer is painted even for a
  half-integer centre. Modes: paint a label, erase to background, erase to previous (drop
  the overlay entry). Optional restriction to voxels whose current label is in a set.
* Undo/redo: each brush call (or each `begin_stroke()` ... `end_stroke()` group) is one
  step storing only the changed voxels (index, before, after; -1 = no overlay entry).
  Painting the base label stores nothing.
* `merge_into(labels)`, `merged(base)`.
* `save/load`: `.nii` / `.nii.gz` -> uint16 volume, value = label + 1 for edited voxels;
  anything else -> compact binary (gzip, magic `DVLEDIT1`, version, dims, affine, count,
  varint index deltas + label byte). Both write `<path>.json` with format, version, dims
  and counts (no patient data). History is not saved. Measured: 1881 edited voxels ->
  383 bytes binary, 1354 bytes NIfTI.
