// cli_project.cpp - see cli_project.h
#include "cli_project.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <set>

#include "cli_util.h"

namespace cliproj {

using dicom::Vec3;

static std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool load(const std::string& dir, dicom::Project& p, bool meshes, bool noEdits, std::string* err) {
    if (!dicom::load_project(dir, p, meshes, err)) return false;
    if (noEdits) return true;
    bool found = false;
    dicom::LabelEdits ed;
    if (!dicom::apply_project_label_edits(p, &found, &ed, err)) return false;
    if (found) std::printf("applied %zu edited voxel(s) from %s\n", ed.edited_count(), dicom::label_edits_file_name());
    return true;
}

bool parse_tissues(const dicom::TissueConfig& cfg, const std::string& spec, std::vector<int>& ids, std::string* err) {
    ids.clear();
    if (lower(spec) == "all") {
        for (auto& c : cfg.classes)
            if (c.id > 0) ids.push_back(c.id);
        return true;
    }
    for (auto& t : cliutil::split(spec, ',')) {
        if (t.empty()) continue;
        const dicom::TissueClass* c = cfg.byName(t);
        if (!c) {
            char* e = nullptr;
            long v = std::strtol(t.c_str(), &e, 10);
            if (e && *e == 0) c = cfg.byId((int)v);
        }
        if (!c) {
            if (err) *err = "unknown tissue '" + t + "'";
            return false;
        }
        ids.push_back(c->id);
    }
    if (ids.empty()) {
        if (err) *err = "empty tissue list";
        return false;
    }
    return true;
}

bool parse_roi(const std::string& s, Vec3& lo, Vec3& hi) {
    std::vector<double> d;
    if (!cliutil::parse_list(s, d) || d.size() != 6) return false;
    lo = Vec3(d[0], d[1], d[2]);
    hi = Vec3(d[3], d[4], d[5]);
    return true;
}

bool parse_isolation(const Args& a, const dicom::TissueConfig& cfg, dicom::IsolationRequest& rq, std::string* err) {
    if (!cliutil::parse_vec3(a.get("--seed"), rq.seedLps)) {
        if (err) *err = "--seed X,Y,Z (LPS mm)";
        return false;
    }
    if (a.has("--classes") && !parse_tissues(cfg, a.get("--classes"), rq.classes, err)) return false;
    double v;
    if (a.has("--split")) {
        if (!cliutil::parse_double(a.get("--split"), v) || v < 0 || v > 50) {
            if (err) *err = "--split MM (0..50)";
            return false;
        }
        rq.splitMm = v;
    }
    if (a.has("--connectivity")) {
        int c = std::atoi(a.get("--connectivity").c_str());
        if (c != 6 && c != 18 && c != 26) {
            if (err) *err = "--connectivity 6|18|26";
            return false;
        }
        rq.connectivity = c;
    }
    if (a.has("--roi")) {
        if (!parse_roi(a.get("--roi"), rq.roiLo, rq.roiHi)) {
            if (err) *err = "--roi x0,y0,z0,x1,y1,z1 (LPS mm)";
            return false;
        }
        rq.roi = true;
    }
    if (a.has("--islands")) {
        if (!cliutil::parse_double(a.get("--islands"), v) || v < 0) {
            if (err) *err = "--islands MM3 (>= 0)";
            return false;
        }
        rq.islandsMm3 = v;
    }
    rq.fillHoles = a.flag("--fill-holes");
    return true;
}

bool isolate_mesh(const dicom::LabelVolume& labels, const dicom::IsolationRequest& rq, int isoId, dicom::IsolationOutput& out,
                  dicom::Mesh& mesh, std::string* err) {
    if (!dicom::run_isolation(labels, rq, out, err)) return false;
    dicom::MeshOptions mo;
    mo.downsample = 1;
    if (!dicom::extract_label_mesh(out.mask, 1, mesh, mo, err)) return false;
    mesh.name = "isolated";
    mesh.label = isoId;
    return true;
}

const std::vector<std::string>& model_valued_options() {
    static const std::vector<std::string> v = {"--format", "--units", "--frame", "--orient", "--tissues",
                                               "--smooth", "--decimate", "--roi", "--name"};
    return v;
}
const std::vector<std::string>& model_flag_options() {
    static const std::vector<std::string> v = {"--full", "--merge", "--visible", "--no-sidecar"};
    return v;
}

const char* model_options_help() {
    return "  model options (same as the viewer's export.model):\n"
           "    --format glb|gltf|obj|stl|ply|3mf   (default: from the extension of --out)\n"
           "    --units mm|m  --frame ras|lps        (OBJ/STL/PLY/3MF; glTF is always metres, +Y up)\n"
           "    --orient scanner|facing              (glTF: scanner frame, or patient facing +Z)\n"
           "    --tissues a,b|all  --visible         (default: every class; --visible: classes visible in tissues.json)\n"
           "    --full                               re-extract full-resolution meshes from the labels\n"
           "    --smooth N  --decimate F             Taubin iterations, fraction of triangles kept (0.01..1)\n"
           "    --roi x0,y0,z0,x1,y1,z1              crop to an LPS mm box (re-extracted)\n"
           "    --merge                              STL: one file with all items\n"
           "    --name TEXT                          scene name (glTF / 3MF)\n"
           "    --no-sidecar                         no <base>.provenance.json\n";
}

int export_model(const Args& a, const dicom::Project& p, const std::string& out, const std::vector<dicom::Mesh>& extra,
                 bool onlyExtra) {
    std::string err;
    dicom::ModelExportOptions opt;
    bool ok = true;
    opt.format = dicom::model_format_from_path(out, &ok);
    if (a.has("--format")) {
        if (!dicom::parse_model_format(lower(a.get("--format")), opt.format)) {
            std::fprintf(stderr, "error: unknown model format '%s' (glb gltf obj stl ply 3mf)\n", a.get("--format").c_str());
            return 2;
        }
    } else if (!ok) {
        std::fprintf(stderr, "error: cannot tell the model format from '%s'; give --format\n", out.c_str());
        return 2;
    }
    if (a.has("--units")) {
        std::string u = lower(a.get("--units"));
        if (u == "mm") opt.units = dicom::ModelUnits::Millimeter;
        else if (u == "m") opt.units = dicom::ModelUnits::Meter;
        else { std::fprintf(stderr, "error: --units mm|m\n"); return 2; }
    }
    if (a.has("--frame")) {
        std::string f = lower(a.get("--frame"));
        if (f == "ras") opt.frame = dicom::ModelFrame::RAS;
        else if (f == "lps") opt.frame = dicom::ModelFrame::LPS;
        else { std::fprintf(stderr, "error: --frame ras|lps\n"); return 2; }
    }
    bool facing = false;
    if (a.has("--orient")) {
        std::string o = lower(a.get("--orient"));
        if (o == "facing" || o == "facing+z" || o == "front") facing = true;
        else if (o != "scanner") { std::fprintf(stderr, "error: --orient scanner|facing\n"); return 2; }
    }
    double d;
    if (a.has("--smooth")) {
        if (!cliutil::parse_double(a.get("--smooth"), d) || d < 0 || d > 200) { std::fprintf(stderr, "error: --smooth 0..200\n"); return 2; }
        opt.smoothIterations = (int)d;
    }
    if (a.has("--decimate")) {
        if (!cliutil::parse_double(a.get("--decimate"), d) || d < 0.01 || d > 1) { std::fprintf(stderr, "error: --decimate 0.01..1\n"); return 2; }
        opt.decimateFraction = (float)d;
    }
    opt.mergeStl = a.flag("--merge");
    opt.writeSidecar = !a.flag("--no-sidecar");
    if (a.has("--name")) opt.sceneName = a.get("--name");
    opt.path = out;
    opt.inputDescription = "project, modality " + p.mc.modality + ", preset " + p.cfg.presetName;

    dicom::ExportSelection sel;
    sel.full = a.flag("--full");
    sel.mesh.downsample = 1;
    if (a.has("--roi")) {
        if (!parse_roi(a.get("--roi"), sel.roiLo, sel.roiHi)) { std::fprintf(stderr, "error: --roi x0,y0,z0,x1,y1,z1\n"); return 2; }
        sel.roi = true;
    }
    if (onlyExtra) {
        for (auto& m : extra) sel.ids.push_back(m.label);
    } else if (a.has("--tissues")) {
        if (!parse_tissues(p.cfg, a.get("--tissues"), sel.ids, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 2; }
        for (auto& m : extra) sel.ids.push_back(m.label);
    } else {
        for (auto& c : p.cfg.classes)
            if (c.id > 0 && (!a.flag("--visible") || (c.visible && c.opacity > 0.001f))) sel.ids.push_back(c.id);
        for (auto& m : extra) sel.ids.push_back(m.label);
    }
    if (sel.ids.empty()) { std::fprintf(stderr, "error: nothing to export\n"); return 1; }
    // The isolated structure: a temporary class so build_export_items finds name and colour.
    dicom::Project q;
    const dicom::Project* src = &p;
    if (!extra.empty()) {
        q.dir = p.dir;
        q.cfg = p.cfg;
        q.labels = p.labels;
        q.meshes = p.meshes;
        q.mc.modality = p.mc.modality;
        for (auto& m : extra) {
            if (q.cfg.byId(m.label)) continue;
            dicom::TissueClass c;
            c.id = m.label;
            c.name = m.name;
            c.label = "Isolated structure";
            c.color[0] = 255; c.color[1] = 70; c.color[2] = 200;
            c.enabled = false;
            q.cfg.classes.push_back(c);
        }
        src = &q;
    }
    std::vector<dicom::ExportItem> items;
    if (!dicom::build_export_items(*src, sel, extra, items, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
    if (items.empty()) { std::fprintf(stderr, "error: no geometry to export (empty tissues / ROI)\n"); return 1; }
    bool glTF = opt.format == dicom::ModelFormat::GLB || opt.format == dicom::ModelFormat::GLTF;
    if (facing && glTF) dicom::orient_items_facing_plus_z(items);
    std::string report;
    dicom::ModelExportResult res;
    if (!dicom::export_models(items, opt, &report, &err, &res)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
    std::fputs(report.c_str(), stdout);
    std::printf("wrote %s (%s, %zu item(s))\n", out.c_str(), dicom::model_format_name(opt.format), items.size());
    return 0;
}

}  // namespace cliproj
