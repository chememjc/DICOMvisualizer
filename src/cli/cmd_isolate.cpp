// cmd_isolate.cpp - dicomproc isolate: isolate one structure of a project from a seed point
// (connected component of the seed's classes, optional erosion split, ROI box, island
// removal and hole filling) and write it as a label volume and/or a 3D model.
#include <cstdio>
#include <set>

#include "cli_project.h"
#include "proc_common.h"

static int run_isolate(const std::vector<std::string>& args, const GlobalOpts& g) {
    (void)g;
    std::set<std::string> valued = {"--seed", "--classes", "--split", "--connectivity", "--roi", "--islands", "--out-labels", "--export",
                                    "--value"};
    for (auto& o : cliproj::model_valued_options()) valued.insert(o);
    Args a(args, valued);
    if (a.positional().size() != 1 || !a.has("--seed") || (!a.has("--out-labels") && !a.has("--export"))) {
        std::fprintf(stderr, "usage: dicomproc isolate <prjdir> --seed X,Y,Z [options] --out-labels FILE | --export FILE\n");
        return 2;
    }
    std::set<std::string> known = valued;
    for (auto& o : cliproj::model_flag_options()) known.insert(o);
    for (const char* f : {"--no-gpu", "--force-gpu", "--no-edits", "--fill-holes", "--mask"}) known.insert(f);
    auto unk = a.unknown(known);
    if (!unk.empty()) {
        std::fprintf(stderr, "error: unknown option %s\n", unk[0].c_str());
        return 2;
    }
    if (a.has("--tissues")) {
        std::fprintf(stderr, "error: --tissues is not used by isolate (use --classes)\n");
        return 2;
    }
    apply_gpu_flags(a);
    std::string err;
    dicom::Project p;
    if (!cliproj::load(a.positional()[0], p, false, a.flag("--no-edits"), &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    dicom::IsolationRequest rq;
    if (!cliproj::parse_isolation(a, p.cfg, rq, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 2;
    }
    dicom::IsolationOutput io;
    dicom::Mesh mesh;
    bool wantMesh = a.has("--export");
    if (wantMesh) {
        if (!cliproj::isolate_mesh(p.labels, rq, 250, io, mesh, &err)) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
    } else if (!dicom::run_isolation(p.labels, rq, io, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    const dicom::TissueClass* sc = p.cfg.byId(io.seedLabel);
    std::string cls;
    for (int id : io.classes) {
        const dicom::TissueClass* c = p.cfg.byId(id);
        cls += (cls.empty() ? "" : ",") + (c ? c->name : std::to_string(id));
    }
    std::printf("seed label %d (%s), classes %s\n", io.seedLabel, sc ? sc->name.c_str() : "?", cls.c_str());
    std::printf("isolated %zu voxel(s), %.1f mm3%s%s\n", io.res.voxels, io.res.volumeMm3, io.res.splitApplied ? ", split applied" : "",
                io.res.seedMoved ? ", seed moved" : "");
    if (rq.roi) std::printf("ROI: %zu voxel(s) outside the box removed\n", io.roiVoxels);
    if (rq.islandsMm3 > 0) std::printf("islands: %zu voxel(s) removed\n", io.islandVoxels);
    if (rq.fillHoles) std::printf("holes: %zu voxel(s) filled\n", io.holeVoxels);
    if (a.has("--out-labels")) {
        // Default: the isolated voxels keep their class id (hole voxels get the seed class),
        // everything else 0, so the file works with the project's tissues.json.
        // --mask: 0/1 (or --value V).
        dicom::LabelVolume outLab = io.mask;
        int value = -1;
        if (a.flag("--mask")) value = 1;
        if (a.has("--value")) {
            value = std::atoi(a.get("--value").c_str());
            if (value < 1 || value > 255) {
                std::fprintf(stderr, "error: --value 1..255\n");
                return 2;
            }
        }
        for (size_t i = 0; i < outLab.size(); i++) {
            if (!io.mask.data[i]) continue;
            int l = p.labels.data[i];
            outLab.data[i] = (uint8_t)(value > 0 ? value : (l > 0 ? l : io.seedLabel));
        }
        if (!dicom::write_volume(a.get("--out-labels"), outLab, &err)) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
        std::printf("wrote %s\n", a.get("--out-labels").c_str());
    }
    if (wantMesh) {
        std::vector<dicom::Mesh> extra;
        extra.push_back(std::move(mesh));
        int rc = cliproj::export_model(a, p, a.get("--export"), extra, true);
        if (rc) return rc;
    }
    return 0;
}

static std::string isolate_usage() {
    return std::string(
               "usage: dicomproc isolate <prjdir> --seed X,Y,Z [--classes a,b] [--split MM] [--connectivity 6|18|26]\n"
               "                         [--roi x0,y0,z0,x1,y1,z1] [--islands MM3] [--fill-holes] [--no-edits]\n"
               "                         --out-labels FILE [--mask | --value V]  and/or  --export FILE [model options]\n"
               "  --seed      seed point, LPS mm (e.g. from the viewer's probe)\n"
               "  --classes   classes that may belong to the structure (default: the class at the seed)\n"
               "  --split     erosion radius in mm that separates touching structures (0 = off)\n"
               "  --roi       restrict to an LPS mm box\n"
               "  --islands   remove parts of the result smaller than MM3 mm3\n"
               "  --fill-holes  fill enclosed cavities of the result\n"
               "  --out-labels  label volume (.nii.gz / .nrrd): isolated voxels keep their class id, others 0;\n"
               "                --mask writes 0/1, --value V writes V\n"
               "  --connectivity  voxel connectivity of the structure (default 26)\n"
               "  --no-edits  ignore the project's label edit layer labels_edit.nii.gz\n"
               "  --no-gpu / --force-gpu  CPU or CUDA marching cubes for --export\n"
               "  --export    3D model of the isolated structure (format from the extension or --format)\n") +
           cliproj::model_options_help();
}

static CommandRegistrar reg_isolate({"isolate", "isolate one structure from a seed point (labels and/or 3D model)", isolate_usage(),
                                     run_isolate});
