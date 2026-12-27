// proc_common.h - helpers shared by the processing subcommands.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>

#include "commands.h"
#include "compute_policy.h"
#include "project.h"

inline void apply_gpu_flags(const Args& a) {
    if (a.flag("--no-gpu")) dicom::ComputePolicy::instance().setMode(dicom::GpuMode::ForceCpu);
    if (a.flag("--force-gpu")) dicom::ComputePolicy::instance().setMode(dicom::GpuMode::ForceGpu);
}

inline void print_log(const std::string& log, bool verbose) {
    if (verbose) std::fputs(log.c_str(), stderr);
}

// Parse "NAME=ID" (--stack); false on syntax errors.
inline bool parse_stack_option(const std::string& v, std::string& name, int& id) {
    size_t eq = v.find('=');
    if (eq == std::string::npos || eq == 0 || eq + 1 >= v.size()) return false;
    name = v.substr(0, eq);
    char* e = nullptr;
    long x = std::strtol(v.c_str() + eq + 1, &e, 10);
    if (!e || *e) return false;
    id = (int)x;
    return true;
}

// Returns false (message on stderr) for malformed options.
inline bool fill_common_options(const Args& a, dicom::ProjectOptions& o) {
    if (a.flag("--no-gpu")) {
        o.pre.useGpu = false;
        o.seg.useGpu = false;
        o.mesh.useGpu = false;
    }
    if (a.flag("--no-bias")) o.pre.biasCorrect = false;
    if (a.flag("--no-denoise")) o.pre.denoise = false;
    // --t2/--t1/--stir are aliases of --stack T2=ID etc.
    if (a.has("--t2")) o.stackByName.push_back({"T2", std::atoi(a.get("--t2").c_str())});
    if (a.has("--t1")) o.stackByName.push_back({"T1", std::atoi(a.get("--t1").c_str())});
    if (a.has("--stir")) o.stackByName.push_back({"STIR", std::atoi(a.get("--stir").c_str())});
    for (const auto& v : a.getAll("--stack")) {
        std::string n;
        int id;
        if (!parse_stack_option(v, n, id)) {
            std::fprintf(stderr, "error: --stack expects NAME=ID (e.g. --stack HU=2), got '%s'\n", v.c_str());
            return false;
        }
        o.stackByName.push_back({n, id});
    }
    if (a.has("--modality")) o.modality = a.get("--modality");
    if (a.has("--preset")) o.preset = a.get("--preset");
    if (a.flag("--ct-denoise")) o.pre.ctDenoise = true;
    if (a.has("--decimate")) o.mesh.decimateRatio = (float)std::atof(a.get("--decimate").c_str());
    if (a.has("--max-tris")) o.mesh.maxTriangles = std::atoi(a.get("--max-tris").c_str());
    if (a.has("--smooth")) o.mesh.smoothIterations = std::atoi(a.get("--smooth").c_str());
    if (a.has("--config")) o.tissueConfigPath = a.get("--config");
    if (a.flag("--no-exports")) o.writeExports = false;
    if (a.flag("--no-compress")) o.compress = false;
    if (a.flag("--no-meshes")) o.writeMeshes = false;
    // Post-classification overrides (the preset's "segment" block supplies the defaults).
    auto num = [&](const char* flag, double lo, double hi, double& v) {
        if (!a.has(flag)) return true;
        char* e = nullptr;
        v = std::strtod(a.get(flag).c_str(), &e);
        if (!e || *e || !(v >= lo && v <= hi)) {
            std::fprintf(stderr, "error: %s expects a number in [%g, %g], got '%s'\n", flag, lo, hi, a.get(flag).c_str());
            return false;
        }
        return true;
    };
    double v = -1;
    if (!num("--min-component", 0, 1e9, v)) return false;
    if (v >= 0) o.seg.minComponentMm3 = v;
    v = -1;
    if (!num("--min-mm3", 0, 1e9, v)) return false;   // alias of --min-component
    if (v >= 0) o.seg.minComponentMm3 = v;
    v = -1;
    if (!num("--min-component-voxels", 0, 1e9, v)) return false;
    if (v >= 0) o.seg.minComponentVoxels = (int)v;
    v = -1;
    if (!num("--component-frac", 0, 1, v)) return false;
    if (v >= 0) o.seg.componentFrac = v;
    v = -1;
    if (!num("--majority", 0, 3, v)) return false;
    if (v >= 0) o.seg.majorityRadius = (int)v;
    if (a.flag("--no-majority")) o.seg.majorityRadius = 0;
    v = -1;
    if (!num("--morph", 0, 8, v)) return false;
    if (v >= 0) o.seg.morphOpenRadius = (int)v;
    v = -1;
    if (!num("--min-channels", 1, 4, v)) return false;
    if (v >= 0) o.seg.minPresentChannels = (int)v;
    if (a.flag("--no-connectivity")) o.seg.applyConnectivity = false;
    return true;
}

// Slots shown in tables: named slots and slots with data.
inline std::vector<int> shown_channels(const dicom::MultiChannel& mc) {
    std::vector<int> r;
    for (int c = 0; c < dicom::kNumChannels; c++)
        if (mc.has[c] || !mc.name[c].empty()) r.push_back(c);
    return r;
}

// "T2 (x muscle)" style channel heading.
inline std::string channel_heading(const dicom::MultiChannel& mc, int c) {
    std::string s = mc.label(c);
    if (!mc.units[c].empty()) s += " (" + mc.units[c] + ")";
    return s;
}
