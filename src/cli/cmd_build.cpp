// cmd_build.cpp - dicomproc build / segment
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bone_pipeline.h"
#include "proc_common.h"
#include "series.h"

static const std::set<std::string> kBuildValued = {"--out", "--config", "--t2", "--t1", "--stir", "--stack", "--modality",
                                                   "--preset", "--decimate", "--smooth", "--min-component",
                                                   "--min-channels", "--max-tris", "--min-mm3", "--min-component-voxels",
                                                   "--component-frac", "--majority", "--morph", "--ct-bone",
                                                   "--ct-bone-level", "--ct-bone-floor", "--ct-bone-ceil",
                                                   "--ct-bone-noise-floor", "--ct-bone-params", "--mr-bone-classes",
                                                   "--mr-bone-field", "--mr-bone-param", "--max-voxels"};

// on|off|1|0|true|false|yes|no -> 1/0, -1 = invalid
static int parse_onoff(const std::string& v) {
    std::string l;
    for (char c : v) l += (char)std::tolower((unsigned char)c);
    if (l == "on" || l == "1" || l == "true" || l == "yes") return 1;
    if (l == "off" || l == "0" || l == "false" || l == "no") return 0;
    return -1;
}

static bool parse_number(const std::string& flag, const std::string& v, double& out) {
    char* e = nullptr;
    out = std::strtod(v.c_str(), &e);
    if (v.empty() || !e || *e || !std::isfinite(out)) {
        std::fprintf(stderr, "error: %s expects a number, got '%s'\n", flag.c_str(), v.c_str());
        return false;
    }
    return true;
}

// Bone options (CT half-maximum field, MRI bone detection); false (message on stderr) on errors.
static bool fill_bone_options(const Args& a, dicom::ProjectOptions& o) {
    dicom::CtBoneOverrides& c = o.ctBone;
    if (a.has("--ct-bone")) c.method = a.get("--ct-bone");
    if (a.has("--ct-bone-level") && !parse_number("--ct-bone-level", a.get("--ct-bone-level"), c.levelHu)) return false;
    if (a.has("--ct-bone-floor") && !parse_number("--ct-bone-floor", a.get("--ct-bone-floor"), c.floorHu)) return false;
    if (a.has("--ct-bone-ceil") && !parse_number("--ct-bone-ceil", a.get("--ct-bone-ceil"), c.ceilHu)) return false;
    if (a.has("--ct-bone-noise-floor")) {
        c.noiseFloor = parse_onoff(a.get("--ct-bone-noise-floor"));
        if (c.noiseFloor < 0) {
            std::fprintf(stderr, "error: --ct-bone-noise-floor expects on or off\n");
            return false;
        }
    }
    if (a.has("--ct-bone-params")) {
        std::string v = a.get("--ct-bone-params");
        double x[3];
        int n = 0;
        size_t p = 0;
        while (n < 3) {
            size_t q = v.find(',', p);
            std::string t = v.substr(p, q == std::string::npos ? std::string::npos : q - p);
            if (!parse_number("--ct-bone-params", t, x[n])) return false;
            n++;
            if (q == std::string::npos) break;
            p = q + 1;
        }
        if (n != 3) {
            std::fprintf(stderr, "error: --ct-bone-params expects rpeak,rbg,sigma_t in mm (e.g. 0.8,1.0,0.4)\n");
            return false;
        }
        c.rPeakMm = x[0];
        c.rBgMm = x[1];
        c.sigmaTMm = x[2];
    }
    dicom::MrBoneOverrides& m = o.mrBone;
    for (const char* f : {"--mr-bone-classes", "--mr-bone-field"}) {
        if (!a.has(f)) continue;
        int v = parse_onoff(a.get(f));
        if (v < 0) {
            std::fprintf(stderr, "error: %s expects on or off\n", f);
            return false;
        }
        (std::strcmp(f, "--mr-bone-classes") == 0 ? m.classes : m.field) = v;
    }
    for (const auto& v : a.getAll("--mr-bone-param")) {
        size_t eq = v.find('=');
        double x;
        if (eq == std::string::npos || eq == 0) {
            std::fprintf(stderr, "error: --mr-bone-param expects NAME=VALUE (e.g. cortexMaxMm=3)\n");
            return false;
        }
        std::string val = v.substr(eq + 1);
        int b = parse_onoff(val);
        if (b >= 0 && val.find_first_of("0123456789") == std::string::npos) x = b;
        else if (!parse_number("--mr-bone-param", val, x)) return false;
        m.params.push_back({v.substr(0, eq), x});
    }
    return true;
}

static void print_norm_summary(const dicom::Project& p) {
    const dicom::NormalizationReport& n = p.norm;
    std::printf("normalization: %s%s%s%s\n", n.method.c_str(), n.reference.empty() ? "" : (" / " + n.reference).c_str(),
                n.refChannel.empty() ? "" : (" on " + n.refChannel).c_str(), n.fallback ? " (FALLBACK: percentile)" : "");
    if (!n.qcApplicable) {
        std::printf("normalization QC: not applicable (%s)\n",
                    p.mc.isCT() ? "CT: values are HU" : "single channel / unknown contrast / percentile reference");
    } else if (n.reference == "muscle") {
        std::printf("normalization QC: %s (csf P99/muscle T2 %.2f, fat/muscle %s %.2f)\n", n.qcPass ? "pass" : "FLAGGED",
                    n.csfP99OverMuscleT2, n.refChannel.c_str(), n.fatOverMuscleT1);
    } else {
        std::printf("normalization QC: %s\n", n.qcPass ? "pass" : "FLAGGED");
    }
    for (auto& w : n.qcWarnings) std::printf("  QC warning: %s\n", w.c_str());
}

static void print_summary(const dicom::Project& p) {
    std::printf("study: modality %s, preset %s%s%s\n", p.mc.modality.c_str(),
                p.cfg.presetName.empty() ? "(custom)" : p.cfg.presetName.c_str(), p.presetReason.empty() ? "" : " -- ",
                p.presetReason.c_str());
    std::printf("channels:");
    for (int c = 0; c < dicom::kNumChannels; c++)
        if (p.mc.has[c]) std::printf(" %s", channel_heading(p.mc, c).c_str());
    std::printf("\n");
    std::printf("timings:\n");
    for (auto& t : p.timings) std::printf("  %-20s %8.2f s\n", t.first.c_str(), t.second);
    std::printf("classes:\n");
    for (auto& s : p.stats) {
        const dicom::TissueClass* c = p.cfg.byId(s.id);
        std::printf("  %2d %-14s %11lld voxels %10.2f cm3\n", s.id, c ? c->name.c_str() : "?", s.voxels, s.volumeMm3 / 1000.0);
    }
    print_norm_summary(p);
    if (p.ctBone.ran) {
        const dicom::CtBoneReport& r = p.ctBone.report;
        std::printf("ct bone: %s, T_floor %.1f HU%s", p.ctBone.method.c_str(), r.tFloorHu,
                    r.noise.raised ? " (raised by the noise floor)" : "");
        if (r.noise.samples) std::printf(", noise sd %.1f HU", r.noise.noiseSdHu);
        std::printf(", %s, %.2f s, bone %.1f cm3\n", r.usedGpu ? "GPU" : "CPU", p.ctBone.seconds, p.ctBone.boneMm3 / 1000.0);
    } else if (p.ctBone.method == "off") {
        std::printf("ct bone: off\n");
    }
    if (p.mrBone.ran)
        std::printf("mr bone: marrow space %.1f cm3, cortex %.1f cm3, envelope %.1f cm3 (%.2f s)\n",
                    p.mrBone.marrowSpaceMm3 / 1000.0, p.mrBone.cortexMm3 / 1000.0, p.mrBone.envelopeMm3 / 1000.0,
                    p.mrBone.res.seconds);
    else if (!p.mrBone.skipped.empty())
        std::printf("mr bone: not run (%s)\n", p.mrBone.skipped.c_str());
    if (!p.meshes.empty()) {
        std::printf("meshes:\n");
        for (auto& m : p.meshes)
            std::printf("  %-14s %9zu vertices %9zu triangles\n", m.name.c_str(), m.vertexCount(), m.triangleCount());
    }
}

static int run_build(const std::vector<std::string>& args, const GlobalOpts& g) {
    Args a(args, kBuildValued);
    if (a.positional().size() != 1 || !a.has("--out")) {
        std::fprintf(stderr, "usage: dicomproc build <dicomdir> --out <prjdir> [options]\n");
        return 2;
    }
    apply_gpu_flags(a);
    dicom::ProjectOptions o;
    o.mesh.maxTriangles = 400000;   // CLI default: cap every tissue mesh at 400k triangles (--max-tris 0 = off)
    if (!fill_common_options(a, o) || !fill_bone_options(a, o)) return 2;
    {
        // --max-voxels N|NM|auto|0 (default auto: from available RAM, dicom::suggest_max_voxels)
        std::string mv = a.has("--max-voxels") ? a.get("--max-voxels") : "auto";
        if (mv == "auto") o.pre.maxVoxels = dicom::suggest_max_voxels();
        else {
            char* end = nullptr;
            double v = std::strtod(mv.c_str(), &end);
            if (end && (*end == 'M' || *end == 'm')) { v *= 1048576.0; end++; }
            if (!end || *end || v < 0) {
                std::fprintf(stderr, "error: --max-voxels expects a count, a count with M (2^20), auto or 0\n");
                return 2;
            }
            o.pre.maxVoxels = (size_t)v;
        }
    }
    dicom::Project p;
    std::string err;
    if (!dicom::build_project(a.positional()[0], a.get("--out"), o, p, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        print_log(p.log, true);
        return 1;
    }
    print_log(p.log, g.verbose);
    print_summary(p);
    std::printf("project written to %s\n", a.get("--out").c_str());
    return 0;
}

static int run_segment(const std::vector<std::string>& args, const GlobalOpts& g) {
    Args a(args, kBuildValued);
    if (a.positional().size() != 1) {
        std::fprintf(stderr, "usage: dicomproc segment <prjdir> [--config f] [--decimate R] [--no-meshes]\n");
        return 2;
    }
    apply_gpu_flags(a);
    dicom::ProjectOptions o;
    o.mesh.maxTriangles = 400000;
    if (!fill_common_options(a, o)) return 2;
    dicom::Project p;
    std::string err;
    if (!dicom::load_project(a.positional()[0], p, false, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (a.has("--config") && !p.cfg.load(a.get("--config"), &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (a.has("--preset") && !a.has("--config") && !dicom::load_preset(a.get("--preset"), p.cfg, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    if (p.cfg.modality != p.mc.modality) {
        std::fprintf(stderr, "error: config %s is for %s but the project is %s\n",
                     p.cfg.presetName.empty() ? "(custom)" : p.cfg.presetName.c_str(), p.cfg.modality.c_str(),
                     p.mc.modality.c_str());
        return 1;
    }
    dicom::SegmentOptions so = o.seg;
    so.timing = &p.segTiming;
    std::string log;
    if (a.flag("--renormalize")) {
        if (!dicom::normalize_channels(p.mc, p.cfg, p.norm, &err)) {
            std::fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
        log += p.norm.log;
    }
    if (!dicom::classify(p.mc, p.cfg, p.labels, so, &log, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    p.meshes.clear();
    p.timings.clear();
    p.timings.push_back({"classify", p.segTiming.totalSec});
    std::vector<dicom::MeshField> mf = dicom::project_mesh_fields(p);
    if (o.writeMeshes && !dicom::extract_all_meshes(p.labels, p.cfg, p.meshes, o.mesh, &mf, &log, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    p.log += log;
    print_log(log, g.verbose);
    if (!dicom::save_project(p, o, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    print_summary(p);
    return 0;
}

static CommandRegistrar reg_build({"build", "DICOM study -> processed project (channels, labels, meshes)",
    "usage: dicomproc build <dicomdir> --out <prjdir> [--modality auto|mr|ct] [--preset NAME|PATH] [--config f]\n"
    "                     [--stack NAME=ID ...] [--t2 ID --t1 ID --stir ID] [--no-gpu] [--no-bias] [--no-denoise]\n"
    "                     [--ct-denoise] [--decimate R] [--smooth N] [--no-exports] [--no-meshes]\n"
    "                     [--majority R] [--morph R] [--min-component MM3] [--component-frac F]\n"
    "                     [--min-component-voxels N] [--min-channels N] [--no-majority] [--no-connectivity]\n"
    "                     [--ct-bone local_halfmax|global|off] [--ct-bone-level HU] [--ct-bone-floor HU]\n"
    "                     [--ct-bone-ceil HU] [--ct-bone-noise-floor on|off] [--ct-bone-params rpeak,rbg,sigma_t]\n"
    "                     [--mr-bone-classes on|off] [--mr-bone-field on|off] [--mr-bone-param NAME=VALUE ...]\n"
    "                     [--max-tris N] [--max-voxels N|NM|auto|0] [--no-compress] [--force-gpu]\n\n"
    "Runs the full pipeline: scan, modality decision (CT if CT image stacks dominate by voxel count),\n"
    "preset auto-selection (BodyPartExamined / series descriptions / field of view, see `dicomproc presets`),\n"
    "channel assembly by stack role (MR: T1/T2/PD/FLAIR/STIR/fat-sat/post-contrast; CT: best CT stack, no\n"
    "localizers, secondary captures or dose reports), world-space resampling onto the reference grid,\n"
    "MR denoise + bias correction, normalization (MR reference tissue, CT identity HU), tissue\n"
    "classification, mesh extraction and export.\n"
    "--stack NAME=ID forces stack ID for the preset channel NAME (repeatable); --t2/--t1/--stir are aliases.\n"
    "Post-classification: the preset's \"segment\" block sets the defaults (CT: no majority filter, no\n"
    "opening, small speckle removal only; MR: majority radius 1, opening radius 1, 150 mm3 components);\n"
    "--majority R (3-D mode filter radius, 0 = off), --morph R (label opening passes), --min-component MM3\n"
    "(smallest kept component per class; --min-mm3 is an alias), --component-frac F (minimum component as a\n"
    "fraction of the class volume), --min-component-voxels N and --min-channels N override them.\n"
    "--no-connectivity disables the class connectivity rules (e.g. CT lung = large air regions only).\n"
    "CT bone (preset block \"ct_bone\", docs/ct_method.md): the BONE channel is the local half-maximum\n"
    "field (HU above the local threshold); bone classes require BONE >= 0 and are meshed on its zero level.\n"
    "--ct-bone selects local_halfmax (default), global (field = HU - --ct-bone-level, default 226) or off;\n"
    "--ct-bone-floor/--ct-bone-ceil clip the local threshold (default 200/900 HU); --ct-bone-noise-floor\n"
    "raises the floor to soft-tissue mean + 4 x noise sd on noisy scans (default on); --ct-bone-params sets\n"
    "the peak and background half-widths and the threshold smoothing in mm (default 0.8,1.0,0.4).\n"
    "MRI bone (preset block \"mr_bone\", docs/mri_bone.md): --mr-bone-classes on|off lets the detected marrow\n"
    "and cortex override the marrow / cortex classes; --mr-bone-field on|off writes field_BONE.nii.gz (smooth\n"
    "bone envelope, surface 0.5) and meshes the bone classes from it; --mr-bone-param NAME=VALUE sets a\n"
    "detection parameter (e.g. cortexMaxMm=3, rimAdaptFrac=0.6, fillSlices=off).\n"
    "Meshes and files: --decimate R keeps a fraction of the triangles, --smooth N Taubin iterations (default 10),\n"
    "--max-tris N caps every tissue mesh (default 400000, 0 = off), --no-meshes skips meshing, --no-exports\n"
    "writes only model.glb (no PLY/OBJ/STL), --no-compress writes .nii instead of .nii.gz.\n"
    "Compute: --no-gpu forces the CPU paths, --force-gpu the CUDA paths (tests, benchmarks); --no-bias and\n"
    "--no-denoise skip the MR preprocessing steps, --ct-denoise denoises CT as well.\n"
    "Memory: --max-voxels caps the reference grid; larger stacks are block-averaged (finer axis first) to\n"
    "stay below it. Default auto = available RAM / 32 bytes (32 M .. 2048 M voxels); 0 = full resolution;\n"
    "a suffix M counts 2^20 voxels (e.g. 256M).\n"
    "Use -v for the detailed log.\n", run_build});
static CommandRegistrar reg_segment({"segment", "re-classify an existing project (optionally with a new tissue config)",
    "usage: dicomproc segment <prjdir> [--config f | --preset NAME|PATH] [--renormalize] [--decimate R] [--smooth N]\n"
    "                       [--no-meshes] [--no-exports] [--no-gpu] [--majority R] [--morph R]\n"
    "                       [--min-component MM3] [--component-frac F] [--min-channels N] [--no-connectivity]\n"
    "                       [--min-component-voxels N] [--no-majority] [--max-tris N] [--no-compress] [--force-gpu]\n\n"
    "Post-classification defaults come from the preset's \"segment\" block; the flags override them\n"
    "(see dicomproc help build; --min-mm3 is an alias of --min-component). --renormalize re-runs the\n"
    "normalization from the stored raw channels before classifying.\n"
    "A config/preset with different channel names is mapped by name onto the project's channels;\n"
    "its modality must match the project's.\n", run_segment});
