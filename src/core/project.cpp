// project.cpp - build / load / save a processed study directory.
#include "project.h"


#include <cstdio>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <cmath>
#include <ctime>
#include <fstream>
#include <functional>
#include <sstream>
#include <thread>

#include "compute_policy.h"
#include "json.h"
#include "modality.h"
#include "platform.h"
#include "proc_util.h"
#include "series.h"

namespace dicom {

using namespace pu;

static bool mkdirs(const std::string& d) { return plat::make_dirs(d); }
static bool exists(const std::string& p) { return plat::exists(p); }

// Run tasks concurrently on the E-cores (background I/O, gzip).
static void run_background(std::vector<std::function<void()>>& tasks) {
    std::vector<std::thread> th;
    std::vector<int> ecpu = cpus_for(CoreClass::Efficiency);
    for (auto& t : tasks)
        th.emplace_back([&t, ecpu]() {
            pin_current_thread(ecpu);
            t();
        });
    for (auto& t : th) t.join();
}

bool write_label_lut(const std::string& path, const TissueConfig& cfg, std::string* err) {
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        if (err) *err = "cannot write " + path;
        return false;
    }
    f << "################################################\n# ITK-SnAP Label Description File\n# File format:\n"
         "# IDX   -R-  -G-  -B-  -A--  VIS MSH  LABEL\n# Fields:\n#    IDX:   Zero-based index\n"
         "#    -R-:   Red color component (0..255)\n#    -G-:   Green color component (0..255)\n"
         "#    -B-:   Blue color component (0..255)\n#    -A-:   Label transparency (0.00 .. 1.00)\n"
         "#    VIS:   Label visibility (0 or 1)\n#    IDX:   Label mesh visibility (0 or 1)\n"
         "#  LABEL:   Label description\n################################################\n";
    bool have0 = false;
    for (auto& c : cfg.classes) if (c.id == 0) have0 = true;
    if (!have0) f << "    0     0    0    0        0  0  0    \"Clear Label\"\n";
    for (auto& c : cfg.classes) {
        char b[256];
        std::snprintf(b, sizeof b, "%5d %5d %4d %4d %9.2f  %d  %d    \"%s\"\n", c.id, c.color[0], c.color[1], c.color[2],
                      c.id == 0 ? 0.0 : (double)c.opacity, c.visible ? 1 : 0, c.visible ? 1 : 0, c.label.c_str());
        f << b;
    }
    return (bool)f;
}

bool write_project_models(Project& prj, bool writeExports, std::string* err) {
    std::string d = prj.dir;
    std::vector<std::string> errs(8);
    std::vector<std::function<void()>> tasks;
    tasks.push_back([&] { write_glb(d + "/model.glb", prj.meshes, &errs[0]); });
    if (writeExports) {
        mkdirs(d + "/stl");
        mkdirs(d + "/ply");
        tasks.push_back([&] { write_ply(d + "/model.ply", prj.meshes, true, &errs[1]); });
        tasks.push_back([&] { write_obj(d + "/model.obj", prj.meshes, &errs[2]); });
        tasks.push_back([&] {
            for (auto& m : prj.meshes) {
                if (!m.triangleCount()) continue;
                write_stl(d + "/stl/" + m.name + ".stl", m, &errs[3]);
                std::vector<Mesh> one(1, m);
                write_ply(d + "/ply/" + m.name + ".ply", one, true, &errs[4]);
            }
        });
    }
    run_background(tasks);
    for (auto& e : errs)
        if (!e.empty()) {
            if (err) *err = e;
            return false;
        }
    return true;
}

static std::string findvol(const std::string& dir, const std::string& base) {
    for (const char* e : {".nii.gz", ".nii"})
        if (exists(dir + "/" + base + e)) return dir + "/" + base + e;
    return std::string();
}

static Json vec_json(const double* v, int n) {
    Json a = Json::array();
    for (int i = 0; i < n; i++) a.push(v[i]);
    return a;
}

static std::vector<std::string> channel_files(const Project& prj) {
    std::vector<std::string> f;
    for (int c = 0; c < kNumChannels; c++)
        if (!prj.mc.name[c].empty()) {
            f.push_back("ch_" + prj.mc.name[c] + ".nii.gz");
            f.push_back("norm_" + prj.mc.name[c] + ".nii.gz");
        }
    return f;
}

std::vector<MeshField> project_mesh_fields(const Project& prj) {
    std::vector<std::pair<std::string, const VolumeF*>> fv;
    for (const auto& f : prj.fields) fv.push_back({f.name, &f.vol});
    std::vector<MeshField> out;
    mesh_fields_for(prj.mc, fv, out);
    for (auto& m : out)
        for (const auto& f : prj.fields)
            if (m.field == &f.vol) m.defaultIso = f.iso;
    return out;
}

static Json ct_bone_json(const Project& prj) {
    const CtBoneRun& r = prj.ctBone;
    CtBoneSettings s;
    ct_bone_settings(prj.cfg, s, nullptr);
    Json c = Json::object();
    c.set("method", s.method);
    c.set("channel", s.channel);
    c.set("units", "HU above the local threshold (> 0 = bone, surface at 0)");
    const CtBoneParams& p = r.ran ? r.params : s.params;
    Json pj = Json::object();
    pj.set("r_peak_mm", p.rPeakMm);
    pj.set("r_bg_mm", p.rBgMm);
    pj.set("sigma_peak_mm", p.sigmaPeakMm);
    pj.set("bg_sigma_mm", p.bgSigmaMm);
    pj.set("sigma_t_mm", p.sigmaTMm);
    pj.set("bg_lo_hu", p.bgLoHu);
    pj.set("bg_hi_hu", p.bgHiHu);
    pj.set("floor_hu", p.tFloorHu);
    pj.set("ceil_hu", p.tCeilHu);
    pj.set("level_hu", p.globalLevelHu);
    pj.set("noise_floor", p.noiseAdaptiveFloor);
    pj.set("noise_target_hu", p.noiseTargetHu);
    pj.set("floor_k_sd", p.floorKSd);
    pj.set("noise_box_mm", p.noiseBoxMm);
    c.set("params", pj);
    c.set("computed", r.ran);
    if (r.ran) {
        const CtBoneReport& R = r.report;
        c.set("floor_used_hu", R.tFloorHu);
        Json nz = Json::object();
        nz.set("noise_sd_hu", std::isfinite(R.noise.noiseSdHu) ? Json(R.noise.noiseSdHu) : Json());
        nz.set("soft_mean_hu", std::isfinite(R.noise.softMeanHu) ? Json(R.noise.softMeanHu) : Json());
        nz.set("samples", R.noise.samples);
        nz.set("box_mm", R.noise.boxMm);
        nz.set("raised", R.noise.raised);
        c.set("noise", nz);
        c.set("gpu", R.usedGpu);
        c.set("slabs", R.slabs);
        c.set("halo_slices", R.haloSlices);
        double rp[3] = {(double)R.rPeakVox[0], (double)R.rPeakVox[1], (double)R.rPeakVox[2]};
        double rb[3] = {(double)R.rBgVox[0], (double)R.rBgVox[1], (double)R.rBgVox[2]};
        c.set("r_peak_vox", vec_json(rp, 3));
        c.set("r_bg_vox", vec_json(rb, 3));
        c.set("seconds", r.seconds);
        c.set("bone_volume_cm3", r.boneMm3 / 1000.0);
    }
    return c;
}

static Json mr_bone_json(const Project& prj) {
    const MrBoneRun& r = prj.mrBone;
    MrBoneSettings s;
    mr_bone_settings(prj.cfg, s, nullptr);
    Json m = Json::object();
    m.set("classes", s.classes);
    m.set("field", s.field);
    m.set("refine", s.refine);
    m.set("marrow_class", s.marrowClass);
    m.set("cortex_class", s.cortexClass);
    m.set("computed", r.ran);
    if (!r.skipped.empty()) m.set("skipped", r.skipped);
    if (r.ran) {
        const MrBoneResult& R = r.res;
        m.set("mode", R.mode);
        m.set("marrow_cm3", R.marrowMm3 / 1000.0);
        m.set("marrow_space_cm3", r.marrowSpaceMm3 / 1000.0);
        m.set("cortex_rim_cm3", R.cortexMm3 / 1000.0);
        m.set("cortex_cm3", r.cortexMm3 / 1000.0);
        m.set("envelope_cm3", r.envelopeMm3 / 1000.0);
        m.set("marrow_components", R.marrowComponents);
        m.set("edge_components_dropped", R.edgeDropped);
        Json sf = Json::object();
        sf.set("overlap", s.spineOverlap);
        sf.set("kept", r.spineKept);
        sf.set("dropped", r.spineDropped);
        sf.set("dropped_cm3", r.spineDroppedMm3 / 1000.0);
        m.set("spine_filter", sf);
        m.set("fill_added_cm3", R.fillAddedMm3 / 1000.0);
        m.set("min_shell_cm3", R.shellMm3 / 1000.0);
        double th[4] = {R.rimThr[0], R.rimThr[1], R.rimThr[2], R.rimThr[3]};
        m.set("cortex_dark_threshold_t1_t2_fs_pd", vec_json(th, 4));
        m.set("fs_fat_threshold", R.fsFatHiUsed);
        m.set("seconds", R.seconds);
    }
    // the parameters actually used
    Json pj = Json::object();
    for (const auto& kv : mr_bone_param_values(s.params)) pj.set(kv.first, kv.second);
    m.set("params", pj);
    return m;
}

static Json bone_section(const Project& prj) {
    if (!prj.ctBone.ran && !prj.mrBone.ran && prj.ctBone.method.empty() && prj.mrBone.skipped.empty() &&
        !prj.boneJson.empty()) {
        Json j;
        if (Json::parse(prj.boneJson, j)) return j;
    }
    Json b = Json::object();
    if (prj.mc.isCT()) b.set("ct", ct_bone_json(prj));
    else b.set("mr", mr_bone_json(prj));
    return b;
}

static bool write_manifest(Project& prj, const ProjectOptions& opt, std::string* err) {
    Json j = Json::object();
    j.set("format", "dicomproc-project");
    j.set("version", 2);
    char tb[64];
    std::time_t now = std::time(nullptr);
    std::strftime(tb, sizeof tb, "%Y-%m-%dT%H:%M:%S", std::localtime(&now));
    j.set("created", tb);
    j.set("source_dir", prj.sourceDir);
    j.set("modality", prj.mc.modality);
    if (!prj.modalityReason.empty()) j.set("modality_reason", prj.modalityReason);
    j.set("preset", prj.cfg.presetName);
    if (!prj.presetReason.empty()) j.set("preset_reason", prj.presetReason);
    Json order = Json::array(), units = Json::array();
    int last = -1;
    for (int c = 0; c < kNumChannels; c++)
        if (!prj.mc.name[c].empty()) last = c;
    for (int c = 0; c <= last; c++) {
        order.push(prj.mc.name[c]);
        units.push(prj.mc.units[c]);
    }
    j.set("channel_order", order);
    j.set("channel_units", units);
    Json st = Json::object();
    for (int c = 0; c < kNumChannels; c++)
        if (prj.mc.has[c]) st.set(prj.mc.label(c), prj.mc.source[c]);
    j.set("channels", st);
    Json grid = Json::object();
    const VolumeF* r = nullptr;
    for (int c = 0; c < kNumChannels; c++)
        if (prj.mc.has[c] && !prj.mc.ch[c].empty()) { r = &prj.mc.ch[c]; break; }
    int nx = r ? r->nx : prj.labels.nx, ny = r ? r->ny : prj.labels.ny, nz = r ? r->nz : prj.labels.nz;
    Mat4 M = r ? r->ijk2lps : prj.labels.ijk2lps;
    double dims[3] = {(double)nx, (double)ny, (double)nz};
    grid.set("dims", vec_json(dims, 3));
    Vec3 sp(M.col(0).norm(), M.col(1).norm(), M.col(2).norm());
    double spd[3] = {sp.x, sp.y, sp.z};
    grid.set("spacing_mm", vec_json(spd, 3));
    Json aff = Json::array();
    for (int a = 0; a < 4; a++) aff.push(vec_json(M.m[a], 4));
    grid.set("ijk2lps", aff);
    j.set("grid", grid);
    Json files = Json::array();
    std::vector<std::string> names = channel_files(prj);
    for (const char* n : {"labels.nii.gz", "labels_lut.txt", "tissues.json", "model.glb", "model.ply", "model.obj",
                          "model.mtl", "bone_mask.nii.gz"})
        names.push_back(n);
    for (const auto& f : prj.fields) names.push_back("field_" + f.name + ".nii.gz");
    for (const std::string& n : names) {
        if (exists(prj.dir + "/" + n)) files.push(n);
        else if (n.size() > 3 && n.substr(n.size() - 3) == ".gz" && exists(prj.dir + "/" + n.substr(0, n.size() - 3)))
            files.push(n.substr(0, n.size() - 3));
    }
    j.set("files", files);
    Json tm = Json::object();
    for (auto& t : prj.timings) tm.set(t.first, t.second);
    j.set("timings_sec", tm);
    Json qc = Json::object();
    double nf[kNumChannels], mr[kNumChannels];
    for (int c = 0; c < kNumChannels; c++) { nf[c] = prj.norm.noiseFloor[c]; mr[c] = prj.norm.refRaw[c]; }
    qc.set("method", prj.norm.method);
    qc.set("reference", prj.norm.reference);
    qc.set("ref_channel", prj.norm.refChannel);
    qc.set("fallback", prj.norm.fallback);
    qc.set("noise_floor", vec_json(nf, kNumChannels));
    qc.set("ref_raw", vec_json(mr, kNumChannels));
    qc.set("csf_p99_over_muscle_T2", (double)prj.norm.csfP99OverMuscleT2);
    qc.set("fat_over_muscle_T1", (double)prj.norm.fatOverMuscleT1);
    qc.set("qc_applicable", prj.norm.qcApplicable);
    qc.set("qc_pass", prj.norm.qcPass);
    Json wa = Json::array();
    for (auto& w : prj.norm.qcWarnings) wa.push(w);
    qc.set("warnings", wa);
    qc.set("log", prj.norm.log);
    j.set("qc", qc);
    Json cl = Json::array();
    for (auto& s : prj.stats) {
        Json c = Json::object();
        c.set("id", s.id);
        const TissueClass* t = prj.cfg.byId(s.id);
        c.set("name", t ? t->name : "unknown");
        c.set("voxels", (double)s.voxels);
        c.set("volume_mm3", s.volumeMm3);
        cl.push(c);
    }
    j.set("class_stats", cl);
    j.set("bone", bone_section(prj));
    // scalar fields usable for meshing (classes with mesh_field): field volumes and derived channels
    Json fl = Json::array();
    for (const auto& f : prj.fields) {
        Json x = Json::object();
        x.set("name", f.name);
        x.set("file", "field_" + f.name + ".nii.gz");
        x.set("iso", (double)f.iso);
        fl.push(x);
    }
    if (prj.mc.isCT()) {
        CtBoneSettings cs;
        ct_bone_settings(prj.cfg, cs, nullptr);
        int c = prj.mc.index(cs.channel);
        if (c >= 0 && prj.mc.has[c]) {
            Json x = Json::object();
            x.set("name", cs.channel);
            x.set("file", "ch_" + cs.channel + ".nii.gz");
            x.set("iso", 0.0);
            fl.push(x);
        }
    }
    j.set("fields", fl);
    Json ms = Json::array();
    for (auto& m : prj.meshes) {
        Json c = Json::object();
        c.set("name", m.name);
        c.set("label", m.label);
        c.set("vertices", m.vertexCount());
        c.set("triangles", m.triangleCount());
        ms.push(c);
    }
    j.set("meshes", ms);
    Json o = Json::object();
    o.set("bias_correct", opt.pre.biasCorrect && !prj.mc.isCT());
    o.set("denoise", prj.mc.isCT() ? opt.pre.ctDenoise : opt.pre.denoise);
    o.set("decimate_ratio", (double)opt.mesh.decimateRatio);
    o.set("smooth_iterations", opt.mesh.smoothIterations);
    o.set("use_gpu", opt.pre.useGpu);
    o.set("max_voxels", (double)opt.pre.maxVoxels);
    {
        SegmentOptions so = resolve_segment_options(opt.seg, prj.cfg);
        Json sg = Json::object();
        sg.set("morphOpenRadius", so.morphOpenRadius);
        sg.set("majorityRadius", so.majorityRadius);
        sg.set("minComponentMm3", so.minComponentMm3);
        sg.set("componentFrac", so.componentFrac);
        sg.set("minComponentVoxels", so.minComponentVoxels);
        sg.set("minPresentChannels", so.minPresentChannels);
        sg.set("connectivity", so.applyConnectivity);
        sg.set("spatial_hints", so.applySpatialHints);
        o.set("segment", sg);
    }
    j.set("options", o);
    j.set("log", prj.log);
    std::ofstream f(prj.dir + "/project.json", std::ios::binary);
    if (!f) {
        if (err) *err = "cannot write project.json";
        return false;
    }
    f << j.dump(2) << "\n";
    return true;
}

static std::string vpath(const std::string& dir, const std::string& base, bool compress) {
    return dir + "/" + base + (compress ? ".nii.gz" : ".nii");
}

static bool write_volumes(Project& prj, bool channels, bool compress, std::string* err) {
    std::vector<std::string> errs(2 * kNumChannels + 1);
    std::vector<std::function<void()>> tasks;
    std::vector<std::string> bases = {"labels"};
    for (int c = 0; c < kNumChannels; c++)
        if (!prj.mc.name[c].empty()) {
            bases.push_back("ch_" + prj.mc.name[c]);
            bases.push_back("norm_" + prj.mc.name[c]);
        }
    for (const auto& b : bases) std::remove(vpath(prj.dir, b, !compress).c_str());   // avoid a stale copy with the other extension
    if (channels) {
        // bone outputs of an earlier build into the same directory that this build does not produce
        // (e.g. --mr-bone-field off) would be loaded with the project: remove them
        std::error_code ec;
        for (const auto& de : std::filesystem::directory_iterator(prj.dir, ec)) {
            const std::string fn = de.path().filename().string();
            std::string base = fn;
            for (const char* ext : {".nii.gz", ".nii"})
                if (base.size() > std::strlen(ext) && base.compare(base.size() - std::strlen(ext), std::string::npos, ext) == 0) {
                    base.resize(base.size() - std::strlen(ext));
                    break;
                }
            if (base == fn) continue;
            bool stale = false;
            if (base == "bone_mask") stale = prj.mc.bone.empty() || fn != base + (compress ? ".nii.gz" : ".nii");
            else if (base.compare(0, 6, "field_") == 0) {
                stale = fn != base + (compress ? ".nii.gz" : ".nii");
                bool listed = false;
                for (const auto& f : prj.fields) listed = listed || base == "field_" + f.name;
                stale = stale || !listed;
            }
            if (stale) std::remove(de.path().string().c_str());
        }
    }
    if (channels)
        for (int c = 0; c < kNumChannels; c++) {
            if (!prj.mc.has[c]) continue;
            const std::string n = prj.mc.label(c);
            tasks.push_back([&, c, n] {
                write_nifti(vpath(prj.dir, "ch_" + n, compress), prj.mc.ch[c], &errs[(size_t)c]);
                write_nifti(vpath(prj.dir, "norm_" + n, compress), prj.mc.norm[c], &errs[(size_t)(kNumChannels + c)]);
            });
        }
    tasks.push_back([&] { write_nifti(vpath(prj.dir, "labels", compress), prj.labels, &errs[2 * kNumChannels]); });
    std::vector<std::string> ferr(prj.fields.size() + 1);
    if (channels) {
        for (size_t i = 0; i < prj.fields.size(); i++)
            tasks.push_back([&, i] {
                write_nifti(vpath(prj.dir, "field_" + prj.fields[i].name, compress), prj.fields[i].vol, &ferr[i]);
            });
        if (!prj.mc.bone.empty())
            tasks.push_back([&] { write_nifti(vpath(prj.dir, "bone_mask", compress), prj.mc.bone, &ferr.back()); });
    }
    run_background(tasks);
    for (auto& e : ferr) errs.push_back(e);
    for (auto& e : errs)
        if (!e.empty()) {
            if (err) *err = e;
            return false;
        }
    return true;
}

bool save_project(Project& prj, const ProjectOptions& opt, std::string* err) {
    if (prj.dir.empty() || !mkdirs(prj.dir)) {
        if (err) *err = "cannot create project directory " + prj.dir;
        return false;
    }
    Timer t;
    if (!write_volumes(prj, false, opt.compress, err)) return false;
    if (!prj.cfg.save(prj.dir + "/tissues.json", err)) return false;
    if (!write_label_lut(prj.dir + "/labels_lut.txt", prj.cfg, err)) return false;
    if (opt.writeMeshes && !prj.meshes.empty())
        if (!write_project_models(prj, opt.writeExports, err)) return false;
    if (prj.labels.size()) prj.stats = class_statistics(prj.mc, prj.labels);
    prj.timings.push_back({"save", t.sec()});
    return write_manifest(prj, opt, err);
}

static std::string upper_s(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

bool resolve_study_config(const std::vector<Stack>& stacks, const ProjectOptions& opt, TissueConfig& cfg,
                          std::string& modality, std::string* modalityWhy, std::string* presetWhy, std::string* err) {
    std::string m = upper_s(opt.modality.empty() ? "auto" : opt.modality);
    std::string mwhy;
    if (m == "AUTO") modality = decide_study_modality(stacks, &mwhy);
    else if (m == "MR" || m == "CT") {
        modality = m;
        mwhy = "forced by --modality " + opt.modality;
    } else {
        if (err) *err = "--modality must be auto, mr or ct (got '" + opt.modality + "')";
        return false;
    }
    std::string e, pwhy;
    if (!opt.tissueConfigPath.empty()) {
        if (!cfg.load(opt.tissueConfigPath, &e)) { if (err) *err = e; return false; }
        pwhy = "tissue config " + opt.tissueConfigPath;
    } else if (!opt.preset.empty()) {
        if (!load_preset(opt.preset, cfg, &e)) { if (err) *err = e; return false; }
        pwhy = "forced by --preset " + opt.preset;
    } else {
        std::string id = select_preset_for_study(stacks, modality, &pwhy);
        if (!load_preset(id, cfg, &e)) { if (err) *err = e; return false; }
        pwhy = "auto: " + pwhy;
    }
    if (cfg.modality != modality) {
        if (m == "AUTO" && !opt.preset.empty()) {
            // an explicit preset decides the modality when the modality is automatic
            mwhy += "; overridden by the " + cfg.modality + " preset";
            modality = cfg.modality;
        } else if (m == "AUTO" && !opt.tissueConfigPath.empty()) {
            mwhy += "; overridden by the " + cfg.modality + " tissue config";
            modality = cfg.modality;
        } else {
            if (err)
                *err = "preset/config " + (cfg.presetName.empty() ? std::string("(custom)") : cfg.presetName) + " is for " +
                       cfg.modality + " but the study modality is " + modality + " (use --modality or --preset)";
            return false;
        }
    }
    if (modalityWhy) *modalityWhy = mwhy;
    if (presetWhy) *presetWhy = pwhy;
    return true;
}

bool forced_stack_ids(const TissueConfig& cfg, const ProjectOptions& opt, int ids[kNumChannels], std::string* err) {
    for (int c = 0; c < kNumChannels; c++) ids[c] = -1;
    for (const auto& f : opt.stackByName) {
        int c = cfg.channelIndex(f.first);
        if (c < 0) {
            std::string names;
            for (auto& ch : cfg.channels) names += (names.empty() ? "" : ", ") + ch.name;
            if (err) *err = "--stack " + f.first + "=" + std::to_string(f.second) + ": preset " + cfg.presetName +
                            " has no channel " + f.first + " (channels: " + names + ")";
            return false;
        }
        ids[c] = f.second;
    }
    return true;
}

bool build_project(const std::string& dicomDir, const std::string& outDir, const ProjectOptions& opt, Project& prj,
                   std::string* err) {
    Timer total, t;
    prj = Project();
    prj.dir = outDir;
    prj.sourceDir = dicomDir;
    if (!mkdirs(outDir)) {
        if (err) *err = "cannot create " + outDir;
        return false;
    }
    std::string e;
    auto stage = [&](const char* name) {
        prj.timings.push_back({name, t.sec()});
        logf(&prj.log, "[%s] %.2f s\n", name, t.sec());
        t.reset();
    };
    ScanResult scan;
    if (!scan_directory(dicomDir, scan, &e)) { if (err) *err = e; return false; }
    logf(&prj.log, "scan: %zu stacks, %zu DICOM files\n", scan.stacks.size(), scan.dicomFiles);
    for (const auto& s : scan.stacks) {
        RoleInfo ri = stack_role(s);
        logf(&prj.log, "  stack %2d ser %4d %-3s %-28s %4dx%-4dx%-4d role %-11s%s %s\n", s.id, s.seriesNumber,
             s.modality.c_str(), s.seriesDescription.substr(0, 28).c_str(), s.cols, s.rows, s.nslices, role_name(ri.role),
             ri.excluded ? " (excluded)" : "", ri.reason.c_str());
    }
    stage("scan");
    // modality and tissue config (preset)
    if (!resolve_study_config(scan.stacks, opt, prj.cfg, prj.modality, &prj.modalityReason, &prj.presetReason, &e)) {
        if (err) *err = e;
        return false;
    }
    logf(&prj.log, "study: modality %s (%s); preset %s (%s)\n", prj.modality.c_str(), prj.modalityReason.c_str(),
         prj.cfg.presetName.empty() ? "(custom)" : prj.cfg.presetName.c_str(), prj.presetReason.c_str());
    // bone settings: preset blocks + command-line overrides (stored in the config, i.e. tissues.json)
    {
        CtBoneSettings cs;
        if (!ct_bone_settings(prj.cfg, cs, &e)) { if (err) *err = e; return false; }
        if (opt.ctBone.any()) {
            if (!apply_ct_bone_overrides(opt.ctBone, cs, &e)) { if (err) *err = e; return false; }
            store_ct_bone_settings(prj.cfg, cs);
        }
        MrBoneSettings ms;
        if (!mr_bone_settings(prj.cfg, ms, &e)) { if (err) *err = e; return false; }
        if (opt.mrBone.any()) {
            if (!apply_mr_bone_overrides(opt.mrBone, ms, &e)) { if (err) *err = e; return false; }
            store_mr_bone_settings(prj.cfg, ms);
        }
    }
    int ids[kNumChannels];
    if (!forced_stack_ids(prj.cfg, opt, ids, &e)) { if (err) *err = e; return false; }
    if (prj.modality == "CT") {
        std::string cl;
        int b = choose_ct_stack(scan.stacks, &cl);
        prj.log += cl;
        if (b >= 0) logf(&prj.log, "  best CT stack: %d\n", scan.stacks[(size_t)b].id);
        int ctSlot = -1;
        for (int c = 0; c < prj.cfg.numChannels() && ctSlot < 0; c++)
            for (const auto& r : prj.cfg.channels[(size_t)c].accept)
                if (r == "CT") { ctSlot = c; break; }
        if (b < 0 && ctSlot >= 0 && ids[ctSlot] < 0) {
            std::string sl;
            int s = choose_small_ct_stack(scan.stacks, &sl);
            prj.log += sl;
            if (s >= 0) {
                ids[ctSlot] = scan.stacks[(size_t)s].id;
                logf(&prj.log, "  best CT stack: %d (small-stack fallback)\n", ids[ctSlot]);
            }
        }
    }
    if (!assemble_channels(scan.stacks, prj.cfg, prj.mc, ids, opt.pre, &prj.log, &e)) { if (err) *err = e; return false; }
    stage("assemble_resample");
    logf(&prj.log, "preprocess:\n");
    if (!preprocess_channels(prj.mc, opt.pre, &prj.log, &e)) { if (err) *err = e; return false; }
    stage("preprocess");
    if (!normalize_channels(prj.mc, prj.cfg, prj.norm, &e)) { if (err) *err = e; return false; }
    prj.log += prj.norm.log;
    stage("normalize");
    if (prj.mc.isCT()) {
        if (!compute_ct_bone_channel(prj.mc, prj.cfg, prj.ctBone, &prj.log, &e)) { if (err) *err = e; return false; }
        if (prj.ctBone.ran) stage("ct_bone");
    } else {
        MrBoneSettings ms;
        mr_bone_settings(prj.cfg, ms, nullptr);
        if (mr_bone_needed(prj.cfg, ms)) {
            VolumeF field;
            if (!run_mr_bone(prj.mc, prj.cfg, ms, prj.mrBone, ms.field ? &field : nullptr, &prj.log, &e)) {
                if (err) *err = e;
                return false;
            }
            if (ms.field && !field.empty()) {
                ProjectField f;
                f.name = ms.fieldName;
                f.vol = std::move(field);
                f.iso = (float)ms.fieldIso;
                prj.fields.push_back(std::move(f));
            }
            logf(&prj.log, "mr bone: classes %s, field %s\n", ms.classes ? "on" : "off", ms.field ? "on" : "off");
            stage("mr_bone");
        } else {
            logf(&prj.log, "mr bone: off (preset/options)\n");
        }
    }
    SegmentOptions so = opt.seg;
    so.timing = &prj.segTiming;
    if (!classify(prj.mc, prj.cfg, prj.labels, so, &prj.log, &e)) { if (err) *err = e; return false; }
    stage("classify");
    prj.stats = class_statistics(prj.mc, prj.labels);
    for (auto& s : prj.stats) {
        const TissueClass* c = prj.cfg.byId(s.id);
        logf(&prj.log, "  class %2d %-14s %10lld voxels %10.1f cm3\n", s.id, c ? c->name.c_str() : "?", s.voxels,
             s.volumeMm3 / 1000.0);
    }
    if (opt.writeMeshes) {
        logf(&prj.log, "meshes:\n");
        std::vector<MeshField> mf = project_mesh_fields(prj);
        if (!extract_all_meshes(prj.labels, prj.cfg, prj.meshes, opt.mesh, &mf, &prj.log, &e)) { if (err) *err = e; return false; }
        stage("meshes");
    }
    // write volumes and models
    if (!write_volumes(prj, true, opt.compress, err)) return false;
    if (!prj.cfg.save(outDir + "/tissues.json", err)) return false;
    if (!write_label_lut(outDir + "/labels_lut.txt", prj.cfg, err)) return false;
    stage("write_volumes");
    if (opt.writeMeshes && !prj.meshes.empty()) {
        if (!write_project_models(prj, opt.writeExports, err)) return false;
        stage("write_models");
    }
    prj.timings.push_back({"total", total.sec()});
    return write_manifest(prj, opt, err);
}

bool load_project(const std::string& dir, Project& prj, bool loadMeshes, std::string* err) {
    prj = Project();
    prj.dir = dir;
    std::string e;
    if (!exists(dir + "/project.json")) {
        if (err) *err = dir + " is not a project directory (no project.json)";
        return false;
    }
    if (exists(dir + "/tissues.json")) {
        if (!prj.cfg.load(dir + "/tissues.json", &e)) { if (err) *err = e; return false; }
    } else if (!load_default_tissue_config(prj.cfg, &e)) {
        if (err) *err = e;
        return false;
    }
    // channel names: project.json channel_order (v2) or the config channels (old projects)
    for (int c = 0; c < kNumChannels && c < prj.cfg.numChannels(); c++) {
        prj.mc.name[c] = prj.cfg.channels[(size_t)c].name;
        prj.mc.units[c] = prj.cfg.channels[(size_t)c].units;
    }
    prj.mc.modality = prj.cfg.modality;
    {
        std::ifstream f(dir + "/project.json", std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        Json j;
        if (Json::parse(ss.str(), j)) {
            prj.sourceDir = j.get("source_dir").asString("");
            for (auto& m : j.get("timings_sec").members()) prj.timings.push_back({m.first, m.second.asNumber()});
            const Json& order = j.get("channel_order");
            if (order.isArray() && order.size() > 0) {
                const Json& units = j.get("channel_units");
                for (int c = 0; c < kNumChannels; c++) {
                    prj.mc.name[c] = c < (int)order.size() ? order.at((size_t)c).asString("") : std::string();
                    std::string u = units.at((size_t)c).asString("");
                    if (u.empty()) {
                        int k = prj.cfg.channelIndex(prj.mc.name[c]);
                        u = k >= 0 ? prj.cfg.channels[(size_t)k].units : std::string();
                    }
                    prj.mc.units[c] = prj.mc.name[c].empty() ? std::string() : u;
                }
            }
            std::string mod = upper_s(j.get("modality").asString(""));
            if (mod == "MR" || mod == "CT") prj.mc.modality = mod;
            prj.modality = prj.mc.modality;
            prj.modalityReason = j.get("modality_reason").asString("");
            prj.presetReason = j.get("preset_reason").asString("");
            const Json& q = j.get("qc");
            const Json& rr = q.has("ref_raw") ? q.get("ref_raw") : q.get("muscle_ref_raw");
            for (int c = 0; c < kNumChannels; c++) {
                prj.norm.noiseFloor[c] = (float)q.get("noise_floor").at((size_t)c).asNumber();
                prj.norm.refRaw[c] = (float)rr.at((size_t)c).asNumber();
            }
            prj.norm.method = q.get("method").asString(prj.cfg.normMethod);
            prj.norm.reference = q.get("reference").asString(prj.norm.method == "muscle_ratio" ? "muscle" : "");
            prj.norm.refChannel = q.get("ref_channel").asString("");
            prj.norm.fallback = q.get("fallback").asBool(false);
            for (const Json& w : q.get("warnings").items()) prj.norm.qcWarnings.push_back(w.asString(""));
            prj.norm.csfP99OverMuscleT2 = (float)q.get("csf_p99_over_muscle_T2").asNumber();
            prj.norm.fatOverMuscleT1 = (float)q.get("fat_over_muscle_T1").asNumber();
            prj.norm.qcPass = q.get("qc_pass").asBool(true);
            prj.norm.qcApplicable = q.get("qc_applicable").asBool(true);
            prj.norm.log = q.get("log").asString("");
            prj.log = j.get("log").asString("");
            for (int c = 0; c < kNumChannels; c++)
                if (!prj.mc.name[c].empty()) prj.mc.source[c] = j.get("channels").get(prj.mc.name[c]).asString("");
            if (j.has("bone")) prj.boneJson = j.get("bone").dump(2);
            for (const Json& f : j.get("fields").items()) {
                std::string nm = f.get("name").asString(""), file = f.get("file").asString("");
                if (nm.empty() || file.compare(0, 6, "field_") != 0) continue;   // channels load as channels
                ProjectField pf;
                pf.name = nm;
                pf.iso = (float)f.get("iso").asNumber(0.5);
                prj.fields.push_back(std::move(pf));
            }
        }
    }
    std::vector<std::string> errs(2 * kNumChannels + 1);
    std::vector<std::function<void()>> tasks;
    for (int c = 0; c < kNumChannels; c++) {
        if (prj.mc.name[c].empty()) continue;
        std::string a = findvol(dir, "ch_" + prj.mc.name[c]), b = findvol(dir, "norm_" + prj.mc.name[c]);
        if (a.empty() || b.empty()) continue;
        prj.mc.has[c] = true;
        tasks.push_back([&, c, a, b] {
            read_nifti(a, prj.mc.ch[c], &errs[(size_t)c]);
            read_nifti(b, prj.mc.norm[c], &errs[(size_t)(kNumChannels + c)]);
        });
    }
    if (!findvol(dir, "labels").empty()) tasks.push_back([&] { read_nifti(findvol(dir, "labels"), prj.labels, &errs[2 * kNumChannels]); });
    std::vector<std::string> ferr(prj.fields.size() + 1);
    for (size_t i = 0; i < prj.fields.size(); i++) {
        std::string fp = findvol(dir, "field_" + prj.fields[i].name);
        if (fp.empty()) continue;
        tasks.push_back([&, i, fp] { read_nifti(fp, prj.fields[i].vol, &ferr[i]); });
    }
    std::string bp = findvol(dir, "bone_mask");
    if (!bp.empty()) tasks.push_back([&, bp] { read_nifti(bp, prj.mc.bone, &ferr.back()); });
    run_background(tasks);
    for (auto& fe : ferr) errs.push_back(fe);
    prj.fields.erase(std::remove_if(prj.fields.begin(), prj.fields.end(), [](const ProjectField& f) { return f.vol.empty(); }),
                     prj.fields.end());
    if (!prj.mc.bone.empty()) prj.mc.boneVersion++;
    for (auto& s : errs)
        if (!s.empty()) { if (err) *err = s; return false; }
    if (prj.labels.empty()) {
        if (err) *err = "project has no labels.nii.gz";
        return false;
    }
    compute_body_mask(prj.mc, prj.mc.body, nullptr, nullptr, ct_body_threshold(prj.cfg));
    prj.stats = class_statistics(prj.mc, prj.labels);
    if (loadMeshes && exists(dir + "/model.glb")) {
        read_mesh_any(dir + "/model.glb", prj.meshes, nullptr);
        for (auto& m : prj.meshes) {
            const TissueClass* c = prj.cfg.byName(m.name);
            if (c) m.label = c->id;
        }
    }
    return true;
}

}  // namespace dicom
