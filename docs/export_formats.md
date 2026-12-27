# 3D model export formats

All 3D exports go through one function, `export_models()` in `src/core/model_export.h`. It takes a list
of `ExportItem`s (name, label id, RGBA colour, mesh) and a `ModelExportOptions`. The same code is used
by the viewer's 3D export dialog and by the CLI. Meshes come in DICOM patient coordinates
(LPS, millimetres) with counter-clockwise triangles seen from outside. Each export writes the model
file(s), a provenance sidecar, and a per-item topology report.

## Coordinate frames and units

| Format | Units | Frame |
|---|---|---|
| GLB / glTF | always metres | glTF +Y up: `(x, y, z) = (x_ras, z_ras, -y_ras) / 1000 = (-x_lps, z_lps, y_lps) / 1000` |
| OBJ, STL, PLY, 3MF | `units`: mm (default) or m | `frame`: RAS (default) or LPS |

- **RAS**: +x is the patient's right, +y anterior, +z superior. This is the default because most mesh
  tools and slicers treat +z as up, so the patient stands upright. It is also the convention of
  3D Slicer and NIfTI.
- **LPS**: the DICOM frame (+x patient left, +y posterior, +z superior). Use it to overlay the mesh
  on DICOM coordinates directly.
- **glTF** fixes metres and +Y up (glTF 2.0 spec, section 3.4). Blender's glTF importer turns
  +Y up into its +Z up, so a GLB opens upright in Blender with real-world size, and superior points
  up. glTF +Z is patient posterior, so the patient faces -Z. A viewer whose default camera sits on
  +Z sees the patient from behind. After Blender's import conversion the model is in RAS
  orientation: the patient faces +Y, so Blender's Back view (Ctrl+Numpad 1) shows the face.
- RAS <-> LPS is a 180° rotation about z (det +1). Unit scaling is uniform. Triangle winding, and so
  outward normals, is therefore kept in every format.

## Processing options

- `smoothIterations`, `smoothLambda`, `smoothMu`: Taubin λ/μ smoothing (`mesh_taubin_smooth` from
  `mesh.h`). It reduces marching-cubes terracing without shrinking the mesh. Default off.
- `decimateFraction`: the fraction of triangles to keep, via quadric-error edge collapse
  (`mesh_decimate_qem` from `mesh.h`). 1 = off.
- `normals`: write vertex normals (glTF, OBJ, PLY). After smoothing or decimation they are
  recomputed as area-weighted face normals, and computed whenever the input has none.
- Smoothing runs before decimation. Items with no triangles are skipped.

## Topology report (per item)

`analyze_mesh()` first welds vertices by exact position, so triangle soups (STL) are measured
correctly. It then reports:

- `boundaryEdges`: edges used by exactly one triangle (holes).
- `nonManifoldEdges`: edges used by more than two triangles.
- `inconsistentEdges`: edges shared by two triangles that traverse it in the same direction
  (flipped orientation).
- `degenerateTriangles`: triangles with a repeated vertex or zero area.
- `components`: connected parts (triangles sharing a vertex).
- `euler`: V - E + F. A closed genus-g surface has 2 - 2g per component.
- `areaMm2` and `volumeMm3`: the volume is the signed divergence sum, which is positive for
  outward-oriented closed meshes. It is only meaningful when the item is watertight.
- `watertight`: no boundary, non-manifold or inconsistent edges.

The text report has one line per item. The same numbers go in the sidecar. 3MF consumers and
slicers expect watertight, consistently oriented objects; the report shows whether an item meets
this.

## Provenance sidecar

Every export writes `<dir>/<base>.provenance.json` (`writeSidecar`, default on). It contains:

- generator and version;
- format, the list of written files (base names), units, frame and scene name;
- `inputHash`: FNV-1a 64 over the item names, labels, colours, positions and indices before
  processing. It contains no date, so identical input always gives the same hash;
- the processing options;
- per item: name, label, colour, input and output triangle counts, vertex count and the topology
  report above.

The sidecar never contains dates, file system paths of the source study or DICOM identifiers. Only
item names and an optional caller-supplied `inputDescription` are free text, and callers must not
put patient data there.

## GLB (glTF 2.0 binary) and glTF (.gltf + .bin)

- One scene named `sceneName` (default `dicomviewer`). Scene extras record `units` and `frame`.
- For each item: one node, one mesh and one material, all named after the item. The node and
  material `extras` hold `{"label": id}`.
- Primitive: `POSITION` (float VEC3 with min/max), `NORMAL` (when enabled) and uint32 indices,
  mode 4 (triangles).
- Material: `pbrMetallicRoughness.baseColorFactor` = RGBA/255, metallic 0, roughness 0.6,
  `doubleSided: true`, and `alphaMode: BLEND` when alpha < 255 (otherwise `OPAQUE`).
- `.gltf` writes the same JSON (indented) with `buffers[0].uri = "<base>.bin"` next to it.
- Files must stay under 4 GiB (GLB header limit).
- Import:
  - Blender: File > Import > glTF 2.0. Objects keep their names and translucent materials. Sizes
    are in metres.
  - Three.js, Windows 3D Viewer and online glTF viewers open GLB directly.

## OBJ + MTL

- `<base>.obj` and `<base>.mtl`. The header comment records `# units mm frame RAS`.
- Per item: `o <name>`, `g <name>`, a comment `# label <id>`, `usemtl mat_<name>`, then `v`,
  `vn` (optional) and `f v//vn` with global 1-based indices.
- Names are sanitised to `[A-Za-z0-9_.-]` (anything else becomes `_`), and duplicates get `_2`,
  `_3`, and so on.
- MTL per item: `Kd` = colour, `Ka` = 0.2 x colour, `Ks 0.1`, `Ns 20`, `d` = alpha, `Tr` = 1 - alpha,
  `illum 2`.
- Import:
  - Blender: use Forward = Y and Up = Z in the OBJ importer, so the RAS/LPS coordinates are kept
    as they are. Blender's defaults assume a -Z forward / Y up file and would rotate the model.
  - One Blender unit = 1 mm (or 1 m with `units = m`). Set Scene > Units > Unit Scale = 0.001 to
    see true sizes with mm files.
  - MeshLab and most CAD tools read the file as is.

## STL (binary)

- Per-item mode (default): one file per item, `<dir>/<base>_<name>.stl`. With `mergeStl`, one
  file `<path>` holds all items.
- 80-byte header: `dicomviewer STL name=<name> units=mm frame=RAS` (merged:
  `merged items=N`). It never starts with `solid`, so readers do not mistake it for ASCII STL.
- Facet normals are recomputed from the written vertices.
- Colour (`stlFaceColors`, default on): the 16-bit attribute word of each facet carries the
  VisCAM/SolidView 15-bit colour, with bit 15 = 1 (colour valid), red in bits 10-14, green in
  5-9 and blue in 0-4. This keeps items apart in a merged STL. Most tools ignore the attribute
  word. Materialise Magics uses a different convention (it needs a `COLOR=` header), so turn
  this option off for Magics.
- STL stores no units. Slicers assume mm, so keep `units = mm` for 3D printing.

## PLY (binary little endian)

- Single file (default) holding all items, or one `<dir>/<base>_<name>.ply` per item
  (`plySingleFile = false`).
- Header comments:
  - `comment units mm frame RAS`;
  - per item: `comment object vstart V vcount N fstart F fcount M label L name <name>`. Items are
    contiguous vertex and face ranges, so they can be split again exactly.
- Vertex properties: `float x y z`, optional `float nx ny nz`, `uchar red green blue alpha`, and
  optional `int label` (`plyLabel`).
- Faces: `list uchar int vertex_indices`.
- Import:
  - Blender's PLY importer keeps the coordinates and shows the vertex colours as a colour
    attribute.
  - MeshLab shows the vertex colours, and the label as a per-vertex quality or custom attribute.

## 3MF (3D Manufacturing Format, core specification)

The 3MF is a ZIP (OPC) package written by an in-house writer:

- `[Content_Types].xml`: default content types for `rels`
  (`application/vnd.openxmlformats-package.relationships+xml`) and `model`
  (`application/vnd.ms-package.3dmanufacturing-3dmodel+xml`).
- `_rels/.rels`: one relationship of type
  `http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel` pointing to `/3D/3dmodel.model`.
- `3D/3dmodel.model`, which holds:
  - the core 2015/02 namespace and `unit="millimeter"` (or `meter`);
  - metadata `Title` (the scene name), `Application` and `Description` (`frame=RAS units=mm`);
  - `<resources>` with one `<basematerials id="1">`. Each item has one `<base name="..."
    displaycolor="#RRGGBB"/>`, written as `#RRGGBBAA` when alpha < 255;
  - one `<object type="model" id="N" name="..." partnumber="<label>" pid="1" pindex="i">` per
    item, with `<mesh><vertices>` and `<triangles>` (in the default RAS frame, +z is up on the
    build plate);
  - `<build>` with one `<item objectid="N"/>` per object.
- ZIP details:
  - local file headers plus a central directory with a correct CRC-32 (zlib);
  - raw deflate (method 8), or stored (method 0) when deflate would not shrink the part;
  - a fixed 1980-01-01 time stamp, so the output is byte-for-byte deterministic;
  - no ZIP64, so each part must be under 4 GiB.
- Coordinates are not shifted to the positive octant. Slicers (PrusaSlicer, Cura, Bambu Studio)
  centre imported objects on the plate themselves.
- Validation: the tests re-read the package with the in-house reader, which checks the CRC, the
  sizes, the content types, the relationship target and the XML. They also check it with Python's
  `zipfile.testzip()` and `unzip -t` when available.

## Readers (verification)

- `read_model_file()` reads every format above:
  - GLB/glTF through the vendored cgltf, with `cgltf_validate`;
  - OBJ+MTL, binary STL, PLY (binary little endian or ASCII) and 3MF (ZIP + minimal XML scanner)
    through in-house parsers.
- It returns item names, labels, colours, triangles and the declared units and frame.
  `imported_to_lps_mm()` converts the coordinates back to LPS mm.
- The tests (`tests/test_writers.cpp`, `writers_model_*`) do the following:
  - round-trip every format: names, colours, labels, triangle counts, units, frame, and every
    triangle corner within float tolerance;
  - check the topology numbers on a sphere, a box and an open box;
  - check the sidecar, merged STL, per-item PLY in metres/LPS, 3MF in metres, decimation and hash
    stability;
  - check ZIP CRC corruption detection;
  - import GLB, OBJ, STL and PLY in headless Blender when it is installed
    (`writers_model_blender`; skipped otherwise, or with `DV_SKIP_BLENDER=1`).
