// cmd_analyze.cpp - dicomproc analyze: tissue composition report of a project.
#include <cstdio>

#include "analyze.h"
#include "proc_common.h"

static int run_analyze(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {"--out"});
    if (a.positional().size() != 1) {
        std::fprintf(stderr, "usage: dicomproc analyze <prjdir> [--json] [--out FILE]\n");
        return 2;
    }
    dicom::Project p;
    std::string err;
    if (!dicom::load_project(a.positional()[0], p, false, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    dicom::CompositionReport r = dicom::analyze_project(p);
    std::string text = a.flag("--json") ? dicom::composition_json(r).dump(2) + "\n" : dicom::composition_text(r);
    if (a.has("--out")) {
        FILE* f = std::fopen(a.get("--out").c_str(), "wb");
        if (!f || std::fwrite(text.data(), 1, text.size(), f) != text.size()) {
            if (f) std::fclose(f);
            std::fprintf(stderr, "error: cannot write %s\n", a.get("--out").c_str());
            return 1;
        }
        std::fclose(f);
    } else {
        std::fputs(text.c_str(), stdout);
    }
    return 0;
}

static CommandRegistrar reg_analyze({"analyze", "tissue composition report of a project (text or JSON)",
    "usage: dicomproc analyze <prjdir> [--json] [--out FILE]\n\n"
    "Per class: volume (cm3), percentage of the body-mask volume, and per channel the mean +- SD (all\n"
    "voxels) and the P5/P25/P50/P75/P95 percentiles (up to 400k sampled voxels per class). Also the\n"
    "body volume and the unclassified volume inside the body.\n"
    "CT: cortical-like (> 700 HU) and cancellous-like (150..700 HU) volumes inside the body, their\n"
    "share of the body and the cortical fraction of bone, and the noise (robust sigma of the 6-neighbour\n"
    "residual, HU SD inside fat).\n"
    "MR: normalization method, reference tissue (muscle / white matter / percentile fallback), the\n"
    "reference channel, QC result, QC ratios and warnings, and the robust noise sigma.\n"
    "--json prints the same report as JSON; --out writes it to a file.\n", run_analyze});
