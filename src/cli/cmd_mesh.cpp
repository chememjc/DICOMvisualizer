// cmd_mesh.cpp - dicomproc mesh / export
#include <cstdio>
#include <sstream>

#include <set>

#include "cli_project.h"
#include "platform.h"
#include "proc_common.h"

static std::vector<std::string> split(const std::string& s, char c) {
    std::vector<std::string> r;
    std::stringstream ss(s);
    std::string t;
    while (std::getline(ss, t, c))
        if (!t.empty()) r.push_back(t);
    return r;
}

static bool write_meshes(const std::vector<dicom::Mesh>& meshes, const std::string& dir, const std::string& fmt,
                         const std::string& stem, std::string* err) {
    dicom::plat::make_dir(dir);
    if (fmt == "glb") return dicom::write_glb(dir + "/" + stem + ".glb", meshes, err);
    if (fmt == "ply") return dicom::write_ply(dir + "/" + stem + ".ply", meshes, true, err);
    if (fmt == "obj") return dicom::write_obj(dir + "/" + stem + ".obj", meshes, err);
    if (fmt == "stl") {
        dicom::plat::make_dir(dir + "/stl");
        for (auto& m : meshes)
            if (!dicom::write_stl(dir + "/stl/" + m.name + ".stl", m, err)) return false;
        return true;
    }
    if (err) *err = "unknown mesh format " + fmt;
    return false;
}

static int run_mesh(const std::vector<std::string>& args, const GlobalOpts& g) {
    Args a(args, {"--format", "--labels", "--decimate", "--smooth", "--out", "--downsample"});
    if (a.positional().size() != 1) {
        std::fprintf(stderr, "usage: dicomproc mesh <prjdir> [--format glb,ply,obj,stl] [--labels csf,...] [--decimate R]\n");
        return 2;
    }
    apply_gpu_flags(a);
    dicom::Project p;
    std::string err;
    if (!dicom::load_project(a.positional()[0], p, false, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    dicom::MeshOptions mo;
    if (a.flag("--no-gpu")) mo.useGpu = false;
    if (a.has("--decimate")) mo.decimateRatio = (float)std::atof(a.get("--decimate").c_str());
    if (a.has("--smooth")) mo.smoothIterations = std::atoi(a.get("--smooth").c_str());
    if (a.has("--downsample")) mo.downsample = std::atoi(a.get("--downsample").c_str());
    dicom::TissueConfig cfg = p.cfg;
    if (a.has("--labels")) {
        std::vector<dicom::TissueClass> keep;
        for (auto& n : split(a.get("--labels"), ',')) {
            const dicom::TissueClass* c = cfg.byName(n);
            if (!c) {
                std::fprintf(stderr, "error: unknown tissue '%s'\n", n.c_str());
                return 2;
            }
            keep.push_back(*c);
        }
        cfg.classes = keep;
    }
    std::string log;
    std::vector<dicom::Mesh> meshes;
    if (!dicom::extract_all_meshes(p.labels, cfg, meshes, mo, &log, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    std::fputs(log.c_str(), stdout);
    std::string dir = a.get("--out", p.dir);
    std::string stem = a.has("--labels") ? "model_subset" : "model";
    for (auto& f : split(a.get("--format", "glb"), ',')) {
        if (!write_meshes(meshes, dir, f, stem, &err)) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
        std::printf("wrote %s (%s)\n", dir.c_str(), f.c_str());
    }
    (void)g;
    return 0;
}

// Legacy form (kept): --format ply|obj|stl|glb|nii|nrrd with no model options; stl writes one
// file per tissue into the directory --out. Any model option, a 3mf/gltf format, or no
// --format (format from the extension) selects the model exporter (model_export.h).
static bool legacy_export(const Args& a) {
    if (!a.has("--format")) return false;
    std::string f = a.get("--format");
    if (f == "nii" || f == "nrrd") return true;
    if (f != "ply" && f != "obj" && f != "stl" && f != "glb") return false;
    for (auto& o : cliproj::model_valued_options())
        if (o != "--format" && a.has(o)) return false;
    for (auto& o : cliproj::model_flag_options())
        if (a.flag(o)) return false;
    return !a.has("--seed") && !a.flag("--no-edits");
}

static int run_export(const std::vector<std::string>& args, const GlobalOpts& g) {
    std::set<std::string> valued = {"--out", "--seed", "--classes", "--split", "--connectivity", "--islands"};
    for (auto& o : cliproj::model_valued_options()) valued.insert(o);
    Args a(args, valued);
    if (a.positional().size() != 1 || !a.has("--out")) {
        std::fprintf(stderr, "usage: dicomproc export <prjdir> --out FILE [--format F] [model options]   (see dicomproc help export)\n");
        return 2;
    }
    std::set<std::string> known = valued;
    for (auto& o : cliproj::model_flag_options()) known.insert(o);
    for (const char* f : {"--no-gpu", "--force-gpu", "--no-edits", "--fill-holes"}) known.insert(f);
    auto unk = a.unknown(known);
    if (!unk.empty()) {
        std::fprintf(stderr, "error: unknown option %s\n", unk[0].c_str());
        return 2;
    }
    apply_gpu_flags(a);
    std::string out = a.get("--out"), err;
    dicom::Project p;
    if (!legacy_export(a)) {
        bool needMeshes = !a.flag("--full") && !a.has("--roi");
        if (!cliproj::load(a.positional()[0], p, needMeshes, a.flag("--no-edits"), &err)) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
        std::vector<dicom::Mesh> extra;
        if (a.has("--seed")) {   // export only the isolated structure
            dicom::IsolationRequest rq;
            if (!cliproj::parse_isolation(a, p.cfg, rq, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 2; }
            rq.roi = false;      // --roi crops the export
            dicom::IsolationOutput io;
            dicom::Mesh m;
            if (!cliproj::isolate_mesh(p.labels, rq, 250, io, m, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
            std::printf("isolated %zu voxel(s), %.1f mm3\n", io.res.voxels, io.res.volumeMm3);
            extra.push_back(std::move(m));
        }
        return cliproj::export_model(a, p, out, extra, !extra.empty());
    }
    std::string fmt = a.get("--format");
    bool meshFmt = fmt == "ply" || fmt == "obj" || fmt == "stl" || fmt == "glb";
    if (!dicom::load_project(a.positional()[0], p, meshFmt, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (fmt == "nii" || fmt == "nrrd") {
        std::string path = out;
        if (!(path.size() > 4 && (path.find(".nii") != std::string::npos || path.find(".nrrd") != std::string::npos)))
            path += fmt == "nii" ? ".nii.gz" : ".nrrd";
        if (!dicom::write_volume(path, p.labels, &err)) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
        std::printf("wrote %s\n", path.c_str());
        return 0;
    }
    if (p.meshes.empty()) {
        dicom::MeshOptions mo;
        if (a.has("--decimate")) mo.decimateRatio = (float)std::atof(a.get("--decimate").c_str());
        if (!dicom::extract_all_meshes(p.labels, p.cfg, p.meshes, mo, nullptr, &err)) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
    }
    if (fmt == "stl") {
        dicom::plat::make_dir(out);
        for (auto& m : p.meshes)
            if (!dicom::write_stl(out + "/" + m.name + ".stl", m, &err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
    } else {
        bool ok = fmt == "glb" ? dicom::write_glb(out, p.meshes, &err)
                  : fmt == "ply" ? dicom::write_ply(out, p.meshes, true, &err)
                                 : dicom::write_obj(out, p.meshes, &err);
        if (!ok) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
    }
    std::printf("wrote %s\n", out.c_str());
    (void)g;
    return 0;
}

static std::string export_usage() {
    return std::string(
               "usage: dicomproc export <prjdir> --out FILE [--format glb|gltf|obj|stl|ply|3mf] [model options]\n"
               "       dicomproc export <prjdir> --format ply|obj|stl|glb|nii|nrrd --out path   (legacy form; stl: --out is a\n"
               "                                 directory receiving one file per tissue; nii/nrrd: the label volume)\n"
               "  The label edit layer labels_edit.nii.gz of the project is applied unless --no-edits.\n"
               "  --no-gpu / --force-gpu select the CPU or CUDA marching cubes for re-extracted meshes.\n") +
           cliproj::model_options_help() +
           "  isolated structure only: --seed X,Y,Z [--classes a,b] [--split MM] [--connectivity 6|18|26]\n"
           "                           [--islands MM3] [--fill-holes]   (see dicomproc isolate)\n";
}

static CommandRegistrar reg_mesh({"mesh", "extract tissue surface meshes from a project",
    "usage: dicomproc mesh <prjdir> [--format glb,ply,obj,stl] [--labels csf,disc_nucleus,...] [--decimate R]\n"
    "                    [--smooth N] [--downsample S] [--out dir] [--no-gpu | --force-gpu]\n\n"
    "Writes <out>/model.<fmt> (model_subset.<fmt> with --labels; STL: <out>/stl/<tissue>.stl), default out =\n"
    "the project directory. --downsample S uses every S-th voxel (previews); --no-gpu / --force-gpu select the\n"
    "CPU or CUDA marching cubes.\n"
    "Coordinates: PLY/OBJ/STL are RAS mm; GLB is glTF Y-up metres (see src/core/mesh.h).\n", run_mesh});
static CommandRegistrar reg_export({"export", "export a project's 3D model (glb/gltf/obj/stl/ply/3mf) or labels (nii/nrrd)",
    export_usage(), run_export});
