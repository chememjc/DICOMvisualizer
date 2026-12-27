// project_tools.cpp - see project_tools.h.
#include "project_tools.h"


#include <algorithm>
#include <cctype>
#include <cmath>

#include "platform.h"
#include "vol_morph.h"

namespace dicom {

static bool file_exists(const std::string& p) { return plat::is_file(p); }

static std::string lower_s(const std::string& s) {
    std::string r = s;
    for (char& c : r) c = (char)std::tolower((unsigned char)c);
    return r;
}

// ---------------------------------------------------------------- edit layer
const char* label_edits_file_name() { return "labels_edit.nii.gz"; }

std::string label_edits_path(const std::string& dir) { return dir + "/" + label_edits_file_name(); }

bool apply_project_label_edits(Project& prj, bool* found, LabelEdits* edits, std::string* err) {
    if (found) *found = false;
    std::string p = label_edits_path(prj.dir);
    if (prj.dir.empty() || !file_exists(p)) return true;
    if (found) *found = true;
    LabelEdits e;
    if (!e.load(p, err)) return false;
    if (!e.compatible(prj.labels)) {
        if (err) *err = "label edit layer " + p + " does not match the label grid";
        return false;
    }
    e.merge_into(prj.labels);
    if (edits) *edits = std::move(e);
    return true;
}

// ---------------------------------------------------------------- field files
std::string field_volume_path(const std::string& dir, const std::string& name) { return dir + "/field_" + name + ".nii.gz"; }

std::string find_field_volume(const std::string& dir, std::string* nameOut) {
    if (dir.empty()) return "";
    std::string p = field_volume_path(dir, "BONE");
    if (file_exists(p)) {
        if (nameOut) *nameOut = "BONE";
        return p;
    }
    std::vector<std::string> names;
    for (const std::string& n : plat::list_dir(dir)) {
        if (n.compare(0, 6, "field_") != 0) continue;
        size_t ext = n.find(".nii");
        if (ext == std::string::npos || ext <= 6) continue;
        if (n.substr(ext) != ".nii" && n.substr(ext) != ".nii.gz") continue;
        names.push_back(n);
    }
    if (names.empty()) return "";
    std::sort(names.begin(), names.end());
    if (nameOut) *nameOut = names[0].substr(6, names[0].find(".nii") - 6);
    return dir + "/" + names[0];
}

// ---------------------------------------------------------------- bone classes
const std::vector<std::string>& default_bone_patterns() {
    static const std::vector<std::string> p = {"marrow", "cortex", "cortical", "cancellous", "bone", "posterior_elements"};
    return p;
}

std::vector<int> bone_class_ids(const TissueConfig& cfg, const std::string& patterns) {
    std::vector<std::string> pats;
    std::string cur;
    for (char c : patterns + ",") {
        if (c == ',' || c == ' ') {
            if (!cur.empty()) pats.push_back(lower_s(cur));
            cur.clear();
        } else cur += c;
    }
    if (pats.empty()) pats = default_bone_patterns();
    std::vector<int> ids;
    for (auto& c : cfg.classes) {
        if (c.id <= 0 || c.id > 255) continue;
        std::string n = lower_s(c.name);
        for (auto& p : pats)
            if (n.find(p) != std::string::npos) {
                ids.push_back(c.id);
                break;
            }
    }
    return ids;
}

// ---------------------------------------------------------------- field meshes
// Marching cubes on a padded sub-grid; offset = index of the sub-grid origin in the source.
static bool mc_to_lps(const std::vector<float>& f, int nx, int ny, int nz, float iso, bool useGpu, const Mat4& ijk2lps,
                      const int off[3], Mesh& out, std::string* err) {
    std::vector<float> verts;
    std::vector<uint32_t> idx;
    if (!marching_cubes_field(f, nx, ny, nz, iso, useGpu, verts, idx)) {
        if (err) *err = "marching cubes failed";
        return false;
    }
    out.pos.resize(verts.size());
    for (size_t i = 0; i + 2 < verts.size(); i += 3) {
        Vec3 p = ijk2lps.apply(Vec3(verts[i] + off[0], verts[i + 1] + off[1], verts[i + 2] + off[2]));
        out.pos[i] = (float)p.x;
        out.pos[i + 1] = (float)p.y;
        out.pos[i + 2] = (float)p.z;
    }
    // index space orientation -> LPS: a reflection flips the winding
    double det = ijk2lps.m[0][0] * (ijk2lps.m[1][1] * ijk2lps.m[2][2] - ijk2lps.m[1][2] * ijk2lps.m[2][1]) -
                 ijk2lps.m[0][1] * (ijk2lps.m[1][0] * ijk2lps.m[2][2] - ijk2lps.m[1][2] * ijk2lps.m[2][0]) +
                 ijk2lps.m[0][2] * (ijk2lps.m[1][0] * ijk2lps.m[2][1] - ijk2lps.m[1][1] * ijk2lps.m[2][0]);
    if (det < 0)
        for (size_t t = 0; t + 2 < idx.size(); t += 3) std::swap(idx[t + 1], idx[t + 2]);
    out.idx = std::move(idx);
    mesh_compute_normals(out);
    return true;
}

bool field_mesh_from_volume(const VolumeF& field, float iso, bool useGpu, Mesh& out, std::string* err) {
    if (field.empty()) {
        if (err) *err = "empty field volume";
        return false;
    }
    // pad by one voxel below the iso level so surfaces touching the grid border close
    int nx = field.nx + 2, ny = field.ny + 2, nz = field.nz + 2;
    float lowV = iso - 1.f;
    for (float v : field.data)
        if (v == v) lowV = std::min(lowV, v);
    std::vector<float> f((size_t)nx * ny * nz, lowV);
    for (int k = 0; k < field.nz; k++)
        for (int j = 0; j < field.ny; j++)
            for (int i = 0; i < field.nx; i++) {
                float v = field.at(i, j, k);
                f[((size_t)(k + 1) * ny + (j + 1)) * nx + (i + 1)] = v == v ? v : lowV;
            }
    int off[3] = {-1, -1, -1};
    return mc_to_lps(f, nx, ny, nz, iso, useGpu, field.ijk2lps, off, out, err);
}

bool field_mesh_from_labels(const LabelVolume& labels, const std::vector<int>& ids, double sigmaMm, bool useGpu, Mesh& out,
                            std::string* err) {
    if (labels.empty()) {
        if (err) *err = "no labels";
        return false;
    }
    bool sel[256] = {false};
    for (int id : ids)
        if (id > 0 && id < 256) sel[id] = true;
    int lo[3] = {labels.nx, labels.ny, labels.nz}, hi[3] = {-1, -1, -1};
    for (int k = 0; k < labels.nz; k++)
        for (int j = 0; j < labels.ny; j++)
            for (int i = 0; i < labels.nx; i++)
                if (sel[labels.at(i, j, k)]) {
                    lo[0] = std::min(lo[0], i); hi[0] = std::max(hi[0], i);
                    lo[1] = std::min(lo[1], j); hi[1] = std::max(hi[1], j);
                    lo[2] = std::min(lo[2], k); hi[2] = std::max(hi[2], k);
                }
    out = Mesh();
    if (hi[0] < 0) return true;  // no bone voxels: empty mesh
    Vec3 sp = labels.spacing();
    double sv[3] = {sigmaMm / sp.x, sigmaMm / sp.y, sigmaMm / sp.z};
    int n[3] = {labels.nx, labels.ny, labels.nz};
    int o[3], d[3];
    for (int a = 0; a < 3; a++) {
        int m = (int)std::ceil(4 * std::max(0.0, sv[a])) + 2;
        o[a] = lo[a] - m;   // may lie outside the grid: padding with zeros
        d[a] = hi[a] + m - o[a] + 1;
    }
    std::vector<float> f((size_t)d[0] * d[1] * d[2], 0.f);
    for (int k = std::max(0, o[2]); k < std::min(n[2], o[2] + d[2]); k++)
        for (int j = std::max(0, o[1]); j < std::min(n[1], o[1] + d[1]); j++)
            for (int i = std::max(0, o[0]); i < std::min(n[0], o[0] + d[0]); i++)
                if (sel[labels.at(i, j, k)]) f[((size_t)(k - o[2]) * d[1] + (j - o[1])) * d[0] + (i - o[0])] = 1.f;
    if (sigmaMm > 0) vm::gauss_separable(f, vm::Dims(d[0], d[1], d[2]), sv, vm::Boundary::Nearest, nullptr);
    return mc_to_lps(f, d[0], d[1], d[2], 0.5f, useGpu, labels.ijk2lps, o, out, err);
}

// ---------------------------------------------------------------- isolation
VoxelBox lps_roi_box(const LabelVolume& ref, const Vec3& lo, const Vec3& hi) {
    return roi_box_from_lps(lo, hi, ref.ijk2lps, ref.nx, ref.ny, ref.nz);
}

bool run_isolation(const LabelVolume& labels, const IsolationRequest& req, IsolationOutput& out, std::string* err) {
    out = IsolationOutput();
    if (labels.empty()) {
        if (err) *err = "no label volume";
        return false;
    }
    Vec3 q = labels.worldToIndex(req.seedLps);
    int seed[3] = {(int)std::lround(q.x), (int)std::lround(q.y), (int)std::lround(q.z)};
    if (!labels.inside(seed[0], seed[1], seed[2])) {
        if (err) *err = "seed point lies outside the label volume";
        return false;
    }
    out.seedLabel = labels.at(seed[0], seed[1], seed[2]);
    ClassSelection sel;
    if (req.classes.empty()) {
        if (out.seedLabel == 0) {
            if (err) *err = "seed point lies on background (label 0); give the classes explicitly";
            return false;
        }
        sel.add(out.seedLabel);
        out.classes.push_back(out.seedLabel);
    } else {
        for (int c : req.classes) {
            sel.add(c);
            out.classes.push_back(c);
        }
    }
    const LabelVolume* src = &labels;
    LabelVolume work;
    if (req.roi || req.islandsMm3 > 0) {
        work = labels;
        src = &work;
        if (req.roi) {
            VoxelBox b = lps_roi_box(labels, req.roiLo, req.roiHi);
            if (b.empty()) {
                if (err) *err = "ROI box does not intersect the label volume";
                return false;
            }
            out.roiVoxels = roi_apply(work, b, 0);
        }
        if (req.islandsMm3 > 0) {
            IslandOptions io;
            io.minMm3 = req.islandsMm3;
            out.islandVoxels = remove_islands(work, sel, io).voxelsChanged;
        }
    }
    if (!sel(src->at(seed[0], seed[1], seed[2]))) {
        if (err) *err = "seed voxel is not in the selected classes (or was removed by the ROI / island cleanup)";
        return false;
    }
    IsolateOptions io;
    io.connectivity = req.connectivity;
    io.erodeMm = req.splitMm;
    if (!isolate_component(*src, sel, seed, io, out.mask, &out.res)) {
        if (err) *err = out.res.message.empty() ? "isolation failed" : out.res.message;
        return false;
    }
    if (req.fillHoles) {
        out.holeVoxels = fill_holes_per_class(out.mask, ClassSelection::of({1}));
        if (out.holeVoxels) {
            size_t n = 0;
            for (uint8_t v : out.mask.data) n += v != 0;
            out.res.voxels = n;
            Vec3 sp = labels.spacing();
            out.res.volumeMm3 = n * sp.x * sp.y * sp.z;
        }
    }
    return true;
}

// ---------------------------------------------------------------- export items
static void color_item(const TissueConfig& cfg, const Mesh& m, ExportItem& it) {
    it.name = m.name;
    it.label = m.label;
    for (int k = 0; k < 4; k++) it.rgba[k] = m.rgba[k];
    if (const TissueClass* c = cfg.byId(m.label)) {
        if (it.name.empty()) it.name = c->name;
        for (int k = 0; k < 3; k++) it.rgba[k] = c->color[k];
        it.rgba[3] = (uint8_t)std::lround(std::max(0.f, std::min(1.f, c->opacity)) * 255);
    }
}

static void crop_triangles(Mesh& m, const Vec3& lo, const Vec3& hi) {
    std::vector<uint32_t> keep;
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        Vec3 c;
        for (int k = 0; k < 3; k++) {
            uint32_t v = m.idx[t + k];
            c = c + Vec3(m.pos[v * 3], m.pos[v * 3 + 1], m.pos[v * 3 + 2]);
        }
        c = c / 3.0;
        if (c.x < lo.x || c.y < lo.y || c.z < lo.z || c.x > hi.x || c.y > hi.y || c.z > hi.z) continue;
        keep.insert(keep.end(), m.idx.begin() + (long)t, m.idx.begin() + (long)t + 3);
    }
    m.idx = std::move(keep);
}

bool build_export_items(const Project& prj, const ExportSelection& sel, const std::vector<Mesh>& extra,
                        std::vector<ExportItem>& out, std::string* err) {
    out.clear();
    std::vector<int> ids = sel.ids;
    bool explicitIds = !ids.empty();
    if (!explicitIds)
        for (auto& c : prj.cfg.classes)
            if (c.id > 0 && c.visible) ids.push_back(c.id);
    for (auto& m : extra)
        if (!explicitIds && std::find(ids.begin(), ids.end(), m.label) == ids.end()) ids.push_back(m.label);
    Vec3 lo(std::min(sel.roiLo.x, sel.roiHi.x), std::min(sel.roiLo.y, sel.roiHi.y), std::min(sel.roiLo.z, sel.roiHi.z));
    Vec3 hi(std::max(sel.roiLo.x, sel.roiHi.x), std::max(sel.roiLo.y, sel.roiHi.y), std::max(sel.roiLo.z, sel.roiHi.z));
    LabelVolume cropped;
    const LabelVolume* lab = prj.labels.empty() ? nullptr : &prj.labels;
    if (sel.roi && lab) {
        VoxelBox b = lps_roi_box(*lab, lo, hi);
        if (b.empty()) {
            if (err) *err = "ROI box does not intersect the label volume";
            return false;
        }
        // one voxel of background around the crop so the re-extracted surfaces close at the box
        VoxelBox pb = b;
        for (int a = 0; a < 3; a++) { pb.lo[a] -= 1; pb.hi[a] += 1; }
        cropped.resize(pb.hi[0] - pb.lo[0], pb.hi[1] - pb.lo[1], pb.hi[2] - pb.lo[2], 0);
        cropped.ijk2lps = lab->ijk2lps;
        Vec3 origin = lab->ijk2lps.apply(Vec3(pb.lo[0], pb.lo[1], pb.lo[2]));
        cropped.ijk2lps.m[0][3] = origin.x;
        cropped.ijk2lps.m[1][3] = origin.y;
        cropped.ijk2lps.m[2][3] = origin.z;
        for (int k = b.lo[2]; k < b.hi[2]; k++)
            for (int j = b.lo[1]; j < b.hi[1]; j++)
                for (int i = b.lo[0]; i < b.hi[0]; i++) cropped.at(i - pb.lo[0], j - pb.lo[1], k - pb.lo[2]) = lab->at(i, j, k);
    }
    for (int id : ids) {
        const Mesh* em = nullptr;
        for (auto& m : extra)
            if (m.label == id) em = &m;
        if (em) {
            ExportItem it;
            color_item(prj.cfg, *em, it);
            it.mesh = *em;
            if (sel.roi) crop_triangles(it.mesh, lo, hi);
            if (it.mesh.triangleCount() > 0) out.push_back(std::move(it));
            continue;
        }
        const TissueClass* c = prj.cfg.byId(id);
        if (!c && explicitIds) {
            if (err) *err = "unknown tissue id " + std::to_string(id);
            return false;
        }
        Mesh m;
        const Mesh* pm = nullptr;
        for (auto& x : prj.meshes)
            if (x.label == id) pm = &x;
        bool extract = (sel.full || sel.roi || !pm) && lab;
        if (extract) {
            MeshOptions mo = sel.mesh;
            mo.downsample = 1;
            mo.decimateRatio = 1;
            mo.maxTriangles = 0;
            std::string e;
            if (!extract_label_mesh(sel.roi ? cropped : *lab, id, m, mo, &e)) {
                if (err) *err = "mesh extraction failed for " + (c ? c->name : std::to_string(id)) + ": " + e;
                return false;
            }
            m.label = id;
            m.name = c ? c->name : (pm ? pm->name : "label" + std::to_string(id));
        } else if (pm) {
            m = *pm;
            if (sel.roi) crop_triangles(m, lo, hi);
        } else continue;
        if (m.triangleCount() == 0) continue;
        ExportItem it;
        color_item(prj.cfg, m, it);
        it.mesh = std::move(m);
        out.push_back(std::move(it));
    }
    if (out.empty()) {
        if (err) *err = "nothing to export (no non-empty meshes in the selection)";
        return false;
    }
    return true;
}

void orient_items_facing_plus_z(std::vector<ExportItem>& items) {
    for (auto& it : items) {
        for (size_t i = 0; i + 2 < it.mesh.pos.size(); i += 3) {
            it.mesh.pos[i] = -it.mesh.pos[i];
            it.mesh.pos[i + 1] = -it.mesh.pos[i + 1];
        }
        for (size_t i = 0; i + 2 < it.mesh.nrm.size(); i += 3) {
            it.mesh.nrm[i] = -it.mesh.nrm[i];
            it.mesh.nrm[i + 1] = -it.mesh.nrm[i + 1];
        }
    }
}

}  // namespace dicom
