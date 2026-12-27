// model.cpp - loaded data (project / volume / meshes), background jobs, tissue editing, exports.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "platform.h"
#include "app.h"
#include "json.h"
#include "series.h"

namespace mv {

using Clock = std::chrono::steady_clock;

void log(App& a, const std::string& s) {
    a.logLines.push_back(s);
    while (a.logLines.size() > 600) a.logLines.pop_front();
    if (a.headless || a.verbose) { std::fprintf(stderr, "[dicomview] %s\n", s.c_str()); }
}

static bool ends_with(const std::string& s, const char* e) {
    size_t n = std::strlen(e);
    return s.size() >= n && lower(s.substr(s.size() - n)) == e;
}
static bool is_dir(const std::string& p) { return dicom::plat::is_dir(p); }
static bool is_file(const std::string& p) { return dicom::plat::is_file(p); }

// ------------------------------------------------------------------ gray sources
GrayEntry* cur_gray(App& a) { return (a.grayCur >= 0 && a.grayCur < (int)a.grays.size()) ? &a.grays[(size_t)a.grayCur] : nullptr; }

int gray_index(App& a, const std::string& name) {
    std::string n = lower(name);
    if (n.compare(0, 5, "norm_") == 0) n = "n" + n.substr(5);
    for (size_t i = 0; i < a.grays.size(); i++)
        if (lower(a.grays[i].name) == n) return (int)i;
    return -1;
}

void ensure_gray_stats(GrayEntry& g) {
    if (g.statsDone || !g.vol || g.vol->empty()) return;
    const dicom::VolumeF& v = *g.vol;
    size_t n = v.size(), step = std::max<size_t>(1, n / 1000000);
    std::vector<float> s;
    s.reserve(n / step + 1);
    float vmax = 0, vmin = 0;
    for (size_t i = 0; i < n; i += step) {
        float x = v.data[i];
        if (x == x && x > -1e30f) s.push_back(x);
    }
    for (size_t i = 0; i < n; i++) {
        float x = v.data[i];
        if (x == x && x > vmax && x < 1e30f) vmax = x;
        if (x == x && x < vmin && x > -1e30f) vmin = x;
    }
    g.vmin = vmin;
    if (s.empty()) { g.lo = 0; g.hi = 1; g.vmax = 1; g.vmin = 0; g.statsDone = true; return; }
    size_t i1 = s.size() / 100, i2 = std::min(s.size() - 1, (size_t)(s.size() * 0.999));
    std::nth_element(s.begin(), s.begin() + (long)i1, s.end());
    g.lo = s[i1];
    std::nth_element(s.begin(), s.begin() + (long)i2, s.end());
    g.hi = s[i2];
    if (g.hi <= g.lo) g.hi = g.lo + 1;
    g.vmax = std::max(vmax, g.hi);
    g.statsDone = true;
    if (g.autoWL) { g.wc = 0.5f * (g.lo + g.hi); g.ww = g.hi - g.lo; }
}

void rebuild_grays(App& a) {
    std::string prev;
    if (GrayEntry* g = cur_gray(a)) prev = g->name;
    a.grays.clear();
    if (a.hasProject) {
        // Raw channels ("T2", "HU") then normalized ones ("nT2", "nHU"), named from mc.name.
        const dicom::MultiChannel& mc = a.prj.mc;
        for (int c = 0; c < dicom::kNumChannels; c++)
            if (mc.has[c] && !mc.ch[c].empty()) {
                GrayEntry e;
                e.name = mc.label(c);
                e.units = mc.isCT() ? mc.units[c] : "";
                e.vol = &mc.ch[c];
                a.grays.push_back(e);
            }
        for (int c = 0; c < dicom::kNumChannels; c++)
            if (!mc.norm[c].empty()) {
                GrayEntry e;
                e.name = "n" + mc.label(c);
                e.units = mc.units[c];
                e.vol = &mc.norm[c];
                a.grays.push_back(e);
            }
    }
    if (!a.singleVol.empty()) { GrayEntry e; e.name = "volume"; e.vol = &a.singleVol; a.grays.push_back(e); }
    a.grayCur = a.grays.empty() ? -1 : 0;
    if (!prev.empty()) { int i = gray_index(a, prev); if (i >= 0) a.grayCur = i; }
    a.pl.channel = a.grayCur >= 0 ? a.grays[(size_t)a.grayCur].name : "";
    a.grayTex.key = "!";   // force re-upload
}

void rebuild_bounds(App& a) {
    a.volCorners.clear();
    const dicom::Mat4* M = nullptr;
    int nx = 0, ny = 0, nz = 0;
    if (a.hasLabels) { M = &a.prj.labels.ijk2lps; nx = a.prj.labels.nx; ny = a.prj.labels.ny; nz = a.prj.labels.nz; }
    else if (GrayEntry* g = cur_gray(a)) { M = &g->vol->ijk2lps; nx = g->vol->nx; ny = g->vol->ny; nz = g->vol->nz; }
    Vec3 lo(1e30, 1e30, 1e30), hi(-1e30, -1e30, -1e30);
    bool any = false;
    if (M) {
        for (int i = 0; i < 8; i++) {
            Vec3 w = M->apply(Vec3((i & 1) ? nx - 0.5 : -0.5, (i & 2) ? ny - 0.5 : -0.5, (i & 4) ? nz - 0.5 : -0.5));
            a.volCorners.push_back(w);
            for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], w[k]); hi[k] = std::max(hi[k], w[k]); }
        }
        any = true;
    }
    for (auto& g : a.gm) {
        if (g.nIdx == 0) continue;
        for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], g.bmin[k]); hi[k] = std::max(hi[k], g.bmax[k]); }
        any = true;
    }
    a.haveBounds = any;
    if (!any) { a.bmin = Vec3(-100, -100, -100); a.bmax = Vec3(100, 100, 100); a.sceneCenter = Vec3(); a.sceneRadius = 100; return; }
    a.bmin = lo; a.bmax = hi;
    a.sceneCenter = M ? M->apply(Vec3((nx - 1) * 0.5, (ny - 1) * 0.5, (nz - 1) * 0.5)) : (lo + hi) * 0.5;
    Vec3 far1 = hi - a.sceneCenter, far2 = a.sceneCenter - lo;
    a.sceneRadius = std::max(std::max(far1.norm(), far2.norm()), 1.0);
}

void model_clear(App& a) {
    for (auto& g : a.gm) { glDeleteBuffers(1, &g.vbo); glDeleteBuffers(1, &g.ebo); glDeleteVertexArrays(1, &g.vao); }
    a.gm.clear();
    for (auto& h : a.hist) { if (h.pending) h.fut.wait(); h = HistCache(); }
    a.prj = dicom::Project();
    a.singleVol = dicom::VolumeF();
    a.grays.clear();
    a.grayCur = -1;
    a.hasProject = false;
    a.hasLabels = false;
    a.stats.clear();
    a.totalFullTris = a.totalDispTris = 0;
    a.selTissue = -1;
    a.labelVersion++;
    a.grayTex.key = "!";
    a.labTex.key = "!";
    a.lutDirty = true;
    tools_clear(a);
}

void sync_slice_defaults(App& a) {
    std::string m = a.prefs.defaultSliceMode;
    a.pl.slice = m == "label" ? SL_LABEL : m == "blend" ? SL_BLEND : SL_GRAY;
    if (!a.hasLabels) a.pl.slice = SL_GRAY;
    a.pl.slabMm = a.prefs.slabMm;
    a.pl.blend = a.prefs.blendAlpha;
    a.pl.rotStep = a.prefs.rotStep;
    a.pl.transStep = a.prefs.transStep;
}

void apply_pref_colors(App& a) {
    for (auto& c : a.prj.cfg.classes) {
        auto it = a.prefs.tissueColors.find(c.name);
        if (it != a.prefs.tissueColors.end())
            for (int k = 0; k < 3; k++) c.color[k] = (uint8_t)std::max(0, std::min(255, it->second[(size_t)k]));
    }
    a.lutDirty = true;
}

static void totals(App& a) {
    a.totalFullTris = 0;
    for (auto& m : a.prj.meshes) a.totalFullTris += m.triangleCount();
}

void upload_all_meshes(App& a) {
    for (auto& g : a.gm) { glDeleteBuffers(1, &g.vbo); glDeleteBuffers(1, &g.ebo); glDeleteVertexArrays(1, &g.vao); }
    a.gm.clear();
    totals(a);
    for (auto& m : a.prj.meshes) upload_one_mesh(a, m);
    a.totalDispTris = 0;
    for (auto& g : a.gm) a.totalDispTris += g.dispTris;
}

static void finish_adopt(App& a) {
    rebuild_grays(a);
    rebuild_bounds(a);
    sync_slice_defaults(a);
    a.pl.base = BASE_SAGITTAL;
    plane_reset(a, true);
    cam_reset(a);
    a.pl.clip = CLIP_OFF;
    a.lutDirty = true;
    a.segDirty = false;
    if (!a.prj.cfg.classes.empty()) a.selTissue = 0;
    log(a, fmt("loaded %s: %d gray source(s), %zu mesh(es), %zu display tris (%zu full)", a.sourceKind.c_str(), (int)a.grays.size(),
               a.prj.meshes.size(), a.totalDispTris, a.totalFullTris));
}

void adopt_project(App& a, dicom::Project&& p, const std::string& kind) {
    model_clear(a);
    a.prj = std::move(p);
    a.hasProject = true;
    a.sourceKind = kind;
    a.hasLabels = !a.prj.labels.empty();
    a.labelVersion++;
    apply_pref_colors(a);
    a.cfgApplied = a.prj.cfg;
    upload_all_meshes(a);
    finish_adopt(a);
    tools_after_adopt(a);
}

void adopt_volume(App& a, dicom::VolumeF&& v) {
    model_clear(a);
    a.singleVol = std::move(v);
    a.sourceKind = a.sourceKind.empty() ? "volume" : a.sourceKind;
    finish_adopt(a);
}

void adopt_meshes(App& a, std::vector<dicom::Mesh>&& ms) {
    model_clear(a);
    a.sourceKind = "mesh";
    std::set<int> used;
    int idx = 1;
    for (auto& m : ms) {
        int id = m.label;
        if (id <= 0 || used.count(id)) { while (used.count(idx)) idx++; id = idx; }
        used.insert(id);
        m.label = id;
        if (m.name.empty()) m.name = "mesh" + std::to_string(id);
        dicom::TissueClass c;
        c.id = id;
        c.name = m.name;
        c.label = m.name;
        for (int k = 0; k < 3; k++) c.color[k] = m.rgba[k];
        c.opacity = m.rgba[3] / 255.f;
        a.prj.cfg.classes.push_back(c);
    }
    a.prj.meshes = std::move(ms);
    apply_pref_colors(a);
    a.cfgApplied = a.prj.cfg;
    upload_all_meshes(a);
    finish_adopt(a);
}

// ------------------------------------------------------------------ jobs
bool job_busy(App& a) { return a.job.running.load(); }

bool start_job(App& a, const std::string& name, std::function<void(Job&)> work, std::function<void()> finish) {
    if (a.job.running) return false;
    if (a.job.th.joinable()) a.job.th.join();
    a.job.name = name;
    a.job.done = false;
    a.job.failed = false;
    a.job.err.clear();
    {
        std::lock_guard<std::mutex> l(a.job.m);
        a.job.status = "starting";
        a.job.log.clear();
    }
    a.job.finish = finish;
    a.job.t0 = Clock::now();
    a.job.running = true;
    Job* jp = &a.job;
    a.job.th = std::thread([jp, work]() {
        try { work(*jp); }
        catch (const std::exception& e) { jp->failed = true; jp->err = e.what(); }
        catch (...) { jp->failed = true; jp->err = "unknown exception"; }
        jp->done = true;
    });
    log(a, "job started: " + name);
    return true;
}

void poll_jobs(App& a) {
    if (!a.job.running || !a.job.done) return;
    if (a.job.th.joinable()) a.job.th.join();
    a.job.running = false;
    double secs = std::chrono::duration<double>(Clock::now() - a.job.t0).count();
    std::string lg;
    { std::lock_guard<std::mutex> l(a.job.m); lg = a.job.log; }
    if (a.job.failed) {
        log(a, fmt("job FAILED: %s: %s", a.job.name.c_str(), a.job.err.c_str()));
        a.pendingMsg = a.job.name + " failed: " + a.job.err;
        a.errors++;
        return;
    }
    log(a, fmt("job done: %s (%.1f s)", a.job.name.c_str(), secs));
    if (a.verbose && !lg.empty()) log(a, lg);
    auto f = a.job.finish;
    a.job.finish = nullptr;
    if (f) f();
}

// ------------------------------------------------------------------ loading
struct LoadedStats { std::vector<dicom::ClassStats> stats; };

static std::vector<dicom::ClassStats> compute_stats(const dicom::Project& p) {
    bool any = false;
    for (int c = 0; c < dicom::kNumChannels; c++) if (p.mc.has[c] && !p.mc.norm[c].empty()) any = true;
    if (!any || p.labels.empty()) {
        // voxel counts only
        std::vector<dicom::ClassStats> st;
        if (!p.labels.empty()) {
            auto h = dicom::label_histogram(p.labels);
            Vec3 sp = p.labels.spacing();
            for (size_t i = 1; i < h.size(); i++)
                if (h[i]) { dicom::ClassStats s; s.id = (int)i; s.voxels = (long long)h[i]; s.volumeMm3 = (double)h[i] * sp.x * sp.y * sp.z; st.push_back(s); }
        }
        return st;
    }
    return dicom::class_statistics(p.mc, p.labels);
}

bool start_scan(App& a, const std::string& dir, std::string* err) {
    auto res = std::make_shared<dicom::ScanResult>();
    bool ok = start_job(a, "scan " + dir, [dir, res](Job& j) {
        j.say("scanning DICOM headers");
        std::string e;
        if (!dicom::scan_directory(dir, *res, &e)) { j.failed = true; j.err = e.empty() ? "scan failed" : e; return; }
        j.say(fmt("found %zu stacks", res->stacks.size()));
    }, [&a, res, dir]() {
        a.scan = *res;
        a.scanned = true;
        if (a.scan.stacks.empty()) { a.pendingMsg = "No image stacks found in " + dir; a.errors++; return; }
        {   // modality / preset this study would get (series picker columns, HUD before the build)
            std::string mw, pw;
            if (a.popt.modality == "mr") a.scanModality = "MR";
            else if (a.popt.modality == "ct") a.scanModality = "CT";
            else a.scanModality = dicom::decide_study_modality(a.scan.stacks, &mw);
            a.scanPreset = a.popt.preset.empty() ? dicom::select_preset_for_study(a.scan.stacks, a.scanModality, &pw) : a.popt.preset;
            a.scanWhy = pw;
            a.scanChannels.clear();
            dicom::TissueConfig pc;
            if (dicom::load_preset(a.scanPreset, pc, nullptr)) {
                a.scanPreset = pc.presetName;
                for (auto& ch : pc.channels) a.scanChannels.push_back(ch.name);
            }
            log(a, "study: modality " + a.scanModality + ", preset " + a.scanPreset + (pw.empty() ? "" : " (" + pw + ")"));
        }
        if (a.stackOnly >= 0) {
            int sid = a.stackOnly;
            if (sid >= (int)a.scan.stacks.size()) { a.pendingMsg = "no such stack id"; a.errors++; return; }
            auto vol = std::make_shared<dicom::VolumeF>();
            dicom::Stack st = a.scan.stacks[(size_t)sid];
            a.sourceKind = "stack";
            start_job(a, "load stack " + std::to_string(sid), [st, vol](Job& j) {
                std::string e;
                j.say("decoding slices");
                if (!dicom::load_stack(st, *vol, &e)) { j.failed = true; j.err = e; }
            }, [&a, vol]() { adopt_volume(a, std::move(*vol)); });
            return;
        }
        if (a.autoBuild) { std::string e; if (!start_build(a, &e)) { a.pendingMsg = e; a.errors++; } }
        else { a.dlg.series = true; }
    });
    if (!ok && err) *err = "another job is running";
    return ok;
}

std::string default_cache_dir(const std::string& study) {
    std::string d = study;
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    size_t p = d.rfind('/');
    std::string parent = p == std::string::npos ? std::string(".") : (p == 0 ? std::string("") : d.substr(0, p));
    std::string name = p == std::string::npos ? d : d.substr(p + 1);
    if (name.empty() || name == "." || name == "..") name = "study";
    return parent + "/dicomview_cache/" + name;
}

// True when the cached project in dir was built from the study directory `study` (same directory,
// also through symlinks); projects without a recorded source are accepted.
static bool cache_matches_study(const std::string& dir, const std::string& study, std::string* recorded) {
    namespace fs = std::filesystem;
    std::ifstream f(dir + "/project.json", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    dicom::Json j;
    if (!dicom::Json::parse(ss.str(), j)) return true;
    std::string src = j.get("source_dir").asString("");
    if (recorded) *recorded = src;
    if (src.empty()) return true;
    std::error_code ec;
    if (fs::equivalent(fs::path(src), fs::path(study), ec) && !ec) return true;
    return fs::path(src).lexically_normal() == fs::path(study).lexically_normal();
}

bool start_build(App& a, std::string* err) {
    if (a.cacheDir.empty()) a.cacheDir = default_cache_dir(a.sourcePath);
    dicom::ProjectOptions opt = a.popt;
    for (auto& p : a.pick) opt.stackByName.push_back(p);
    opt.mesh.maxTriangles = a.prefs.meshMaxTris;
    if (a.noGpu) { opt.pre.useGpu = false; opt.seg.useGpu = false; opt.mesh.useGpu = false; }
    if (opt.pre.maxVoxels == 0) opt.pre.maxVoxels = dicom::suggest_max_voxels();  // RAM-based reference grid cap
    std::string src = a.sourcePath, out = a.cacheDir;
    auto prj = std::make_shared<dicom::Project>();
    auto st = std::make_shared<std::vector<dicom::ClassStats>>();
    a.dlg.series = false;
    a.sourceKind = "dicom";
    // fallback: when the pipeline cannot build a project (no usable channel), open the largest stack as a plain volume
    dicom::Stack largest;
    bool haveStack = false;
    for (auto& s : a.scan.stacks)
        if (!haveStack || (size_t)s.rows * s.cols * s.nslices > (size_t)largest.rows * largest.cols * largest.nslices) { largest = s; haveStack = true; }
    auto fbVol = std::make_shared<dicom::VolumeF>();
    auto usedFb = std::make_shared<bool>(false);
    bool ok = start_job(a, "build project", [src, out, opt, prj, st, largest, haveStack, fbVol, usedFb](Job& j) {
        j.say("build_project: preprocessing, classifying, meshing (this takes a while)");
        std::string e;
        if (!dicom::build_project(src, out, opt, *prj, &e)) {
            if (haveStack) {
                j.say("project build failed (" + e + "); opening the largest stack as a plain volume");
                std::string e2;
                if (dicom::load_stack(largest, *fbVol, &e2)) { *usedFb = true; return; }
                e += "; fallback load failed: " + e2;
            }
            j.failed = true; j.err = e.empty() ? "build failed" : e; return;
        }
        {
            std::lock_guard<std::mutex> l(j.m);
            j.log += prj->log;
        }
        j.say("computing class statistics");
        *st = compute_stats(*prj);
    }, [&a, prj, st, fbVol, usedFb]() {
        if (*usedFb) {
            a.sourceKind = "stack";
            log(a, "no usable channel for the preset: showing the largest stack as a plain volume");
            adopt_volume(a, std::move(*fbVol));
            return;
        }
        adopt_project(a, std::move(*prj), "dicom");
        a.stats = *st;
        tools_refresh_counts(a);   // counts of the effective labels (edit layer applied by adopt_project)
        if (a.prj.meshes.empty() && a.hasLabels) { std::string e; start_remesh(a, true, &e); }
    });
    if (!ok && err) *err = "another job is running";
    return ok;
}

bool open_path(App& a, const std::string& pathIn, std::string* err) {
    std::string path = pathIn;
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    if (job_busy(a)) { if (err) *err = "another job is running"; return false; }
    a.sourcePath = path;
    a.dlg.series = false;
    if (is_dir(path)) {
        if (is_file(path + "/project.json")) {
            auto prj = std::make_shared<dicom::Project>();
            auto st = std::make_shared<std::vector<dicom::ClassStats>>();
            return start_job(a, "load project", [path, prj, st](Job& j) {
                std::string e;
                j.say("reading project " + path);
                if (!dicom::load_project(path, *prj, true, &e)) { j.failed = true; j.err = e.empty() ? "load failed" : e; return; }
                j.say("class statistics");
                *st = compute_stats(*prj);
            }, [&a, prj, st]() {
                adopt_project(a, std::move(*prj), "project");
                a.stats = *st;
                tools_refresh_counts(a);   // counts of the effective labels (edit layer applied by adopt_project)
                if (a.prj.meshes.empty() && a.hasLabels) { std::string e; start_remesh(a, true, &e); }
            });
        }
        // DICOM directory: reuse the cache of this study when present. Without --cache every study
        // gets its own cache <parent>/dicomview_cache/<study name>; a cache built from another study
        // (same directory chosen with --cache, or an old shared cache) is rebuilt, never shown.
        if (!a.cacheDirExplicit) a.cacheDir = default_cache_dir(path);
        std::string recorded;
        bool cacheOk = is_file(a.cacheDir + "/project.json") && cache_matches_study(a.cacheDir, path, &recorded);
        if (is_file(a.cacheDir + "/project.json") && !cacheOk)
            log(a, "cache " + a.cacheDir + " was built from another study; building a new project");
        if (!a.forceRebuild && a.stackOnly < 0 && cacheOk) {
            log(a, "using cached project " + a.cacheDir);
            std::string cd = a.cacheDir;
            a.sourceKind = "project";
            auto prj = std::make_shared<dicom::Project>();
            auto st = std::make_shared<std::vector<dicom::ClassStats>>();
            return start_job(a, "load cached project", [cd, prj, st](Job& j) {
                std::string e;
                if (!dicom::load_project(cd, *prj, true, &e)) { j.failed = true; j.err = e.empty() ? "load failed" : e; return; }
                *st = compute_stats(*prj);
            }, [&a, prj, st]() {
                adopt_project(a, std::move(*prj), "project");
                a.stats = *st;
                tools_refresh_counts(a);   // counts of the effective labels (edit layer applied by adopt_project)
                if (a.prj.meshes.empty() && a.hasLabels) { std::string e; start_remesh(a, true, &e); }
            });
        }
        return start_scan(a, path, err);
    }
    if (!is_file(path)) { if (err) *err = "no such file or directory: " + path; return false; }
    if (ends_with(path, "project.json")) {
        size_t p = path.rfind('/');
        return open_path(a, p == std::string::npos ? "." : path.substr(0, p), err);
    }
    if (ends_with(path, ".nii") || ends_with(path, ".nii.gz") || ends_with(path, ".nrrd") || ends_with(path, ".nhdr")) {
        auto vol = std::make_shared<dicom::VolumeF>();
        a.sourceKind = "volume";
        return start_job(a, "read volume", [path, vol](Job& j) {
            std::string e;
            j.say("reading " + path);
            if (!dicom::read_volume<float>(path, *vol, &e)) { j.failed = true; j.err = e.empty() ? "read failed" : e; }
        }, [&a, vol]() { adopt_volume(a, std::move(*vol)); });
    }
    if (ends_with(path, ".glb") || ends_with(path, ".gltf") || ends_with(path, ".ply") || ends_with(path, ".obj") || ends_with(path, ".stl")) {
        auto ms = std::make_shared<std::vector<dicom::Mesh>>();
        return start_job(a, "read mesh", [path, ms](Job& j) {
            std::string e;
            j.say("reading " + path);
            if (!dicom::read_mesh_any(path, *ms, &e)) { j.failed = true; j.err = e.empty() ? "read failed" : e; }
        }, [&a, ms]() { adopt_meshes(a, std::move(*ms)); });
    }
    if (err) *err = "unrecognized file type: " + path;
    return false;
}

// ------------------------------------------------------------------ segmentation edits
static bool seg_differs(const dicom::TissueClass& x, const dicom::TissueClass& y) {
    if (x.priority != y.priority || x.enabled != y.enabled) return true;
    for (int c = 0; c < dicom::kNumChannels; c++) {
        if (x.hasRange[c] != y.hasRange[c]) return true;
        if (x.hasRange[c] && (x.lo[c] != y.lo[c] || x.hi[c] != y.hi[c])) return true;
    }
    return false;
}

void refresh_seg_dirty(App& a) {
    bool d = false;
    const auto& A = a.prj.cfg.classes;
    const auto& B = a.cfgApplied.classes;
    if (A.size() != B.size()) d = true;
    else for (size_t i = 0; i < A.size() && !d; i++) if (seg_differs(A[i], B[i])) d = true;
    a.segDirty = d;
}

void mark_seg_dirty(App& a) {
    a.lastEdit = Clock::now();
    refresh_seg_dirty(a);
}

void tick_auto_apply(App& a) {
    if (!a.ui.autoApply || !a.segDirty || job_busy(a)) return;
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - a.lastEdit).count();
    if (ms >= a.prefs.autoApplyMs) { std::string e; start_remesh(a, false, &e); }
}

bool start_remesh(App& a, bool forceAll, std::string* err) {
    bool anyCh = false;
    for (int c = 0; c < dicom::kNumChannels; c++) if (a.prj.mc.has[c] && !a.prj.mc.norm[c].empty()) anyCh = true;
    if (!a.hasProject || !anyCh) { if (err) *err = "no multi-channel data loaded: cannot re-classify"; return false; }
    if (job_busy(a)) { a.applyAgain = true; if (err) *err = "busy"; return false; }
    for (auto& h : a.hist) if (h.pending) h.fut.wait();
    dicom::TissueConfig cfg = a.prj.cfg;
    dicom::MeshOptions mo;
    mo.preSmoothSigma = a.prefs.meshSmoothSigma;
    mo.smoothIterations = a.prefs.meshSmoothIters;
    mo.decimateRatio = a.prefs.meshDecimate;
    mo.downsample = a.prefs.meshDownsample;
    mo.maxTriangles = a.prefs.meshMaxTris;
    mo.useGpu = !a.noGpu;
    dicom::SegmentOptions so = a.popt.seg;
    so.useGpu = !a.noGpu;
    const dicom::MultiChannel* mc = &a.prj.mc;
    const dicom::LabelVolume* old = a.hasLabels ? &a.prj.labels : nullptr;
    // label edits are re-applied on top of the new classification; the ROI restricts it
    auto edits = std::make_shared<dicom::LabelEdits>(a.paint.edits);
    bool roi = a.roi.active;
    Vec3 roiLo = a.roi.lo, roiHi = a.roi.hi;
    std::set<int> skip;   // temporary classes (isolated structure, bone field) keep their meshes
    if (a.iso.id > 0) skip.insert(a.iso.id);
    if (a.field.id > 0) skip.insert(a.field.id);
    struct Res {
        dicom::LabelVolume base;
        dicom::LabelVolume lab;
        std::vector<dicom::ClassStats> stats;
        std::vector<dicom::Mesh> meshes;
        std::set<int> changed;
    };
    auto res = std::make_shared<Res>();
    bool all = forceAll || !old;
    bool ok = start_job(a, "re-classify + re-mesh", [cfg, mo, so, mc, old, res, all, edits, roi, roiLo, roiHi, skip](Job& j) {
        std::string e, lg;
        j.say("classify");
        if (!dicom::classify(*mc, cfg, res->lab, so, &lg, &e)) { j.failed = true; j.err = e.empty() ? "classify failed" : e; return; }
        if (roi) dicom::roi_apply(res->lab, dicom::roi_box_from_lps(roiLo, roiHi, res->lab.ijk2lps, res->lab.nx, res->lab.ny, res->lab.nz), 0);
        res->base = res->lab;
        if (edits->compatible(res->lab) && edits->edited_count() > 0) edits->merge_into(res->lab);
        if (!lg.empty()) { std::lock_guard<std::mutex> l(j.m); j.log += lg + "\n"; }
        bool seen[256] = {false};
        if (all || old->size() != res->lab.size()) {
            for (auto& c : cfg.classes) if (c.id > 0 && c.id < 256) seen[c.id] = true;
        } else {
            size_t n = res->lab.size();
            const uint8_t* A = old->data.data();
            const uint8_t* B = res->lab.data.data();
            for (size_t i = 0; i < n; i++) if (A[i] != B[i]) { seen[A[i]] = true; seen[B[i]] = true; }
        }
        j.say("statistics");
        dicom::Project tmp;
        tmp.labels = res->lab;
        res->stats = dicom::class_statistics(*mc, res->lab);
        for (auto& c : cfg.classes) {
            if (c.id <= 0 || c.id > 255 || !seen[c.id] || skip.count(c.id)) continue;
            j.say("meshing " + c.name);
            dicom::Mesh m;
            std::string e2;
            if (!dicom::extract_label_mesh(res->lab, c.id, m, mo, &e2)) { j.say("mesh failed for " + c.name + ": " + e2); }
            m.name = c.name;
            m.label = c.id;
            for (int k = 0; k < 3; k++) m.rgba[k] = c.color[k];
            m.rgba[3] = (uint8_t)std::lround(c.opacity * 255);
            res->changed.insert(c.id);
            res->meshes.push_back(std::move(m));
        }
    }, [&a, res, cfg]() {
        a.prj.labels = std::move(res->lab);
        a.labBase = std::move(res->base);
        a.haveBase = true;
        if (!a.paint.edits.compatible(a.labBase)) a.paint.edits.reset(a.labBase);
        a.hasLabels = true;
        a.labelVersion++;
        a.stats = res->stats;
        for (int id : res->changed) {
            auto& pm = a.prj.meshes;
            pm.erase(std::remove_if(pm.begin(), pm.end(), [id](const dicom::Mesh& m) { return m.label == id; }), pm.end());
            for (size_t i = 0; i < a.gm.size();) {
                if (a.gm[i].label == id) {
                    glDeleteBuffers(1, &a.gm[i].vbo); glDeleteBuffers(1, &a.gm[i].ebo); glDeleteVertexArrays(1, &a.gm[i].vao);
                    a.gm.erase(a.gm.begin() + (long)i);
                } else i++;
            }
        }
        for (auto& m : res->meshes) if (m.triangleCount() > 0) a.prj.meshes.push_back(m);
        totals(a);
        for (auto& m : res->meshes) if (m.triangleCount() > 0) upload_one_mesh(a, m);
        a.totalDispTris = 0;
        for (auto& g : a.gm) a.totalDispTris += g.dispTris;
        a.cfgApplied = cfg;
        refresh_seg_dirty(a);
        rebuild_bounds(a);
        a.lutDirty = true;
        log(a, fmt("re-meshed %zu tissue(s)", res->changed.size()));
        tools_after_reclassify(a);
        if (a.applyAgain) { a.applyAgain = false; if (a.segDirty) { std::string e; start_remesh(a, false, &e); } }
    });
    if (!ok && err) *err = "busy";
    return ok;
}

// ------------------------------------------------------------------ tissue helpers
const dicom::TissueClass* tissue_find(App& a, const std::string& name) {
    std::string n = lower(name);
    for (auto& c : a.prj.cfg.classes) if (lower(c.name) == n || lower(c.label) == n) return &c;
    char* e = nullptr;
    long id = std::strtol(name.c_str(), &e, 10);
    if (e != name.c_str() && *e == 0) return a.prj.cfg.byId((int)id);
    return nullptr;
}
dicom::TissueClass* tissue_find_mut(App& a, const std::string& name) { return const_cast<dicom::TissueClass*>(tissue_find(a, name)); }

void tissue_defaults(App& a) {
    // Defaults of the loaded project's preset (mr_spine for legacy projects / no project).
    dicom::TissueConfig def;
    std::string e;
    bool ok = false;
    if (!a.prj.cfg.presetName.empty()) ok = dicom::load_preset(a.prj.cfg.presetName, def, &e);
    if (!ok && !dicom::load_default_tissue_config(def, &e)) { log(a, "default tissue config: " + e); return; }
    // keep ids that have meshes; replace everything for a full project
    a.prj.cfg = def;
    apply_pref_colors(a);
    a.lutDirty = true;
    mark_seg_dirty(a);
}

std::string logical_cwd() {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path real = fs::current_path(ec);
    if (const char* pwd = std::getenv("PWD")) {
        fs::path p(pwd);
        std::error_code e2;
        if (p.is_absolute() && fs::equivalent(p, real, e2) && !e2) return p.lexically_normal().generic_string();
    }
    return real.generic_string();
}

const dicom::TissueConfig* preset_defaults(App& a) {
    const std::string& name = a.prj.cfg.presetName;
    if (!a.presetDefaultsLoaded || a.presetDefaultsName != name) {
        a.presetDefaultsLoaded = true;
        a.presetDefaultsName = name;
        a.presetDefaults = dicom::TissueConfig();
        std::string e;
        a.presetDefaultsOk = !name.empty() ? dicom::load_preset(name, a.presetDefaults, &e) : false;
        if (!a.presetDefaultsOk && name.empty()) a.presetDefaultsOk = dicom::load_default_tissue_config(a.presetDefaults, &e);
    }
    return a.presetDefaultsOk ? &a.presetDefaults : nullptr;
}

bool tissue_reset_class(App& a, const std::string& name, std::string* err) {
    dicom::TissueClass* c = tissue_find_mut(a, name);
    if (!c) { if (err) *err = "unknown tissue " + name; return false; }
    const dicom::TissueConfig* def = preset_defaults(a);
    const dicom::TissueClass* d = def ? def->byName(c->name) : nullptr;
    if (!d) {
        if (err) *err = "class " + c->name + " is not part of preset " + (a.prj.cfg.presetName.empty() ? std::string("(none)") : a.prj.cfg.presetName);
        return false;
    }
    dicom::TissueClass keep = *c;
    *c = *d;
    // ranges are stored per configuration slot: map the default's slots onto the current channels by name
    for (int k = 0; k < dicom::kNumChannels; k++) { c->hasRange[k] = false; c->lo[k] = c->hi[k] = 0; }
    for (int k = 0; k < def->numChannels(); k++) {
        int slot = a.prj.cfg.channelIndex(def->channelName(k));
        if (slot < 0 || slot >= dicom::kNumChannels) continue;
        c->hasRange[slot] = d->hasRange[k];
        c->lo[slot] = d->lo[k];
        c->hi[slot] = d->hi[k];
    }
    c->visible = keep.visible;
    c->opacity = keep.opacity;
    std::memcpy(c->color, keep.color, sizeof c->color);
    a.lutDirty = true;
    mark_seg_dirty(a);
    return true;
}

bool tissue_is_default(App& a, const dicom::TissueClass& c) {
    const dicom::TissueConfig* def = preset_defaults(a);
    const dicom::TissueClass* d = def ? def->byName(c.name) : nullptr;
    if (!d) return false;
    if (c.priority != d->priority || c.enabled != d->enabled) return false;
    for (int k = 0; k < a.prj.cfg.numChannels(); k++) {
        int dk = def->channelIndex(a.prj.cfg.channelName(k));
        bool dh = dk >= 0 && d->hasRange[dk];
        if (c.hasRange[k] != dh) return false;
        if (dh && (c.lo[k] != d->lo[dk] || c.hi[k] != d->hi[dk])) return false;
    }
    return true;
}

const std::vector<std::array<std::string, 3>>& preset_list(App& a) {
    if (a.presetList.empty()) {
        for (const auto& id : dicom::list_presets()) {
            dicom::TissueConfig cfg;
            if (dicom::load_preset(id, cfg, nullptr)) a.presetList.push_back({id, cfg.label, cfg.modality});
        }
    }
    return a.presetList;
}

void tissue_set_visible_all(App& a, bool v) {
    for (auto& c : a.prj.cfg.classes) if (c.id > 0) c.visible = v;
    a.lutDirty = true;
}

void request_hist(App& a, int slot, int ch, int cls) {
    HistCache& h = a.hist[slot];
    if (h.pending) {
        if (h.fut.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            h.data = h.fut.get();
            h.pending = false;
        }
        return;
    }
    if (h.ch == ch && h.cls == cls && h.version == a.labelVersion && !h.data.empty()) return;
    if (ch < 0 || ch >= dicom::kNumChannels || a.prj.mc.norm[ch].empty()) return;
    if (job_busy(a)) return;
    // value axis = the channel's display range from the config (signed, e.g. HU)
    float lo = 0.f, hi = 8.f;
    int k = a.prj.cfg.channelIndex(a.prj.mc.label(ch));
    if (k >= 0) cfg_display_range(a, k, lo, hi);
    h.ch = ch;
    h.cls = cls;
    h.version = a.labelVersion;
    h.lo = lo;
    h.hi = hi;
    h.pending = true;
    const dicom::MultiChannel* mc = &a.prj.mc;
    const dicom::LabelVolume* lab = a.hasLabels ? &a.prj.labels : nullptr;
    if (cls >= 0 && !lab) { h.pending = false; return; }
    h.fut = std::async(std::launch::async, [mc, lab, ch, cls, lo, hi]() {
        return dicom::channel_histogram(*mc, ch, lo, hi, 120, cls >= 0 ? lab : nullptr, cls);
    });
}

int mc_slot_of_cfg(const App& a, int k) {
    if (k < 0 || k >= a.prj.cfg.numChannels()) return -1;
    int map[dicom::kNumChannels];
    dicom::class_slot_map(a.prj.cfg, a.prj.mc, map);
    return map[k];
}

void cfg_display_range(const App& a, int k, float& lo, float& hi) {
    lo = 0.f;
    hi = 8.f;
    if (k < 0 || k >= a.prj.cfg.numChannels()) return;
    lo = a.prj.cfg.channels[(size_t)k].displayLo;
    hi = a.prj.cfg.channels[(size_t)k].displayHi;
    if (!(hi > lo)) hi = lo + 1.f;
}

void set_pick(App& a, const std::string& name, int id) {
    for (size_t i = 0; i < a.pick.size(); i++)
        if (lower(a.pick[i].first) == lower(name)) {
            if (id < 0) a.pick.erase(a.pick.begin() + (long)i);
            else a.pick[i].second = id;
            return;
        }
    if (id >= 0) a.pick.push_back({name, id});
}

int get_pick(const App& a, const std::string& name) {
    for (auto& p : a.pick)
        if (lower(p.first) == lower(name)) return p.second;
    return -1;
}

bool known_channel_name(const App& a, const std::string& name, std::string* canonical) {
    std::string n = lower(name);
    auto hit = [&](const std::string& c) {
        if (lower(c) != n) return false;
        if (canonical) *canonical = c;
        return true;
    };
    for (auto& c : a.prj.cfg.channels) if (hit(c.name)) return true;
    for (auto& c : a.scanChannels) if (hit(c)) return true;
    for (const auto& id : dicom::list_presets()) {
        dicom::TissueConfig pc;
        if (!dicom::load_preset(id, pc, nullptr)) continue;
        for (auto& c : pc.channels) if (hit(c.name)) return true;
    }
    return false;
}

// ------------------------------------------------------------------ probe / readout
void probe_world(App& a, const Vec3& w) {
    Probe& p = a.probe;
    p = Probe();
    p.valid = true;
    p.world = w;
    GrayEntry* g = cur_gray(a);
    std::string t = fmt("LPS (%.1f, %.1f, %.1f) mm", w.x, w.y, w.z);
    if (g && g->vol && !g->vol->empty()) {
        Vec3 ijk = g->vol->worldToIndex(w);
        p.ijk = ijk;
        p.inVol = g->vol->inside((int)std::lround(ijk.x), (int)std::lround(ijk.y), (int)std::lround(ijk.z));
        p.channel = g->name;
        p.units = g->units;
        p.value = p.inVol ? g->vol->sampleLinear(ijk) : 0;
        t += fmt("  ijk (%d, %d, %d)", (int)std::lround(ijk.x), (int)std::lround(ijk.y), (int)std::lround(ijk.z));
        t += p.inVol ? fmt("  %s = %.4g%s%s", g->name.c_str(), p.value, g->units.empty() ? "" : " ", g->units.c_str())
                     : "  (outside volume)";
    }
    if (a.hasLabels) {
        Vec3 ijk = a.prj.labels.worldToIndex(w);
        int i = (int)std::lround(ijk.x), j = (int)std::lround(ijk.y), k = (int)std::lround(ijk.z);
        if (a.prj.labels.inside(i, j, k)) {
            p.label = a.prj.labels.at(i, j, k);
            if (const dicom::TissueClass* c = a.prj.cfg.byId(p.label)) p.labelName = c->name;
            else p.labelName = p.label == 0 ? "background" : "?";
            t += "  label " + std::to_string(p.label) + " " + p.labelName;
        }
    }
    p.text = t;
}

// ------------------------------------------------------------------ save / export
bool project_save(App& a, std::string* err) { return tools_save_project(a, err); }

bool export_meshes(App& a, const std::string& path, const std::vector<std::string>& names, std::string* err, bool full) {
    full = full || a.prefs.exportFull;
    std::vector<dicom::Mesh> ms;
    std::set<int> want;
    for (auto& n : names) {
        const dicom::TissueClass* c = tissue_find(a, n);
        if (!c) { if (err) *err = "unknown tissue " + n; return false; }
        want.insert(c->id);
    }
    for (auto& m : a.prj.meshes) {
        if (m.triangleCount() == 0) continue;
        const dicom::TissueClass* c = a.prj.cfg.byId(m.label);
        if (!names.empty()) { if (!want.count(m.label)) continue; }
        else if (c && !c->visible) continue;
        dicom::Mesh mm = m;
        if (c) {
            for (int k = 0; k < 3; k++) mm.rgba[k] = c->color[k];
            mm.rgba[3] = (uint8_t)std::lround(c->opacity * 255);
        }
        ms.push_back(std::move(mm));
    }
    if (full && a.hasLabels) {
        if (job_busy(a)) { if (err) *err = "a job is running"; return false; }
        dicom::MeshOptions mo;
        mo.preSmoothSigma = a.prefs.meshSmoothSigma;
        mo.smoothIterations = a.prefs.meshSmoothIters;
        mo.useGpu = !a.noGpu;     // decimateRatio 1, downsample 1, maxTriangles 0: full resolution
        for (auto& m : ms) {
            dicom::Mesh fm;
            std::string e2;
            if (!dicom::extract_label_mesh(a.prj.labels, m.label, fm, mo, &e2)) { if (err) *err = "full-resolution extraction failed: " + e2; return false; }
            fm.name = m.name; fm.label = m.label;
            for (int k = 0; k < 4; k++) fm.rgba[k] = m.rgba[k];
            if (fm.triangleCount() > 0) m = std::move(fm);
        }
        log(a, "exported full-resolution meshes");
    }
    if (ms.empty()) { if (err) *err = "no meshes to export"; return false; }
    dicom::plat::make_parent_dirs(path);
    if (ends_with(path, ".glb")) return dicom::write_glb(path, ms, err);
    if (ends_with(path, ".ply")) return dicom::write_ply(path, ms, true, err);
    if (ends_with(path, ".obj")) return dicom::write_obj(path, ms, err);
    if (ends_with(path, ".stl")) {
        if (ms.size() == 1) return dicom::write_stl(path, ms[0], err);
        std::string base = path.substr(0, path.size() - 4);
        for (auto& m : ms) if (!dicom::write_stl(base + "_" + m.name + ".stl", m, err)) return false;
        return true;
    }
    if (err) *err = "unknown mesh extension (use .glb .ply .obj .stl)";
    return false;
}

bool export_slice(App& a, const std::string& path, std::string* err) {
    GrayEntry* g = cur_gray(a);
    if (!g && !a.hasLabels) { if (err) *err = "no volume loaded"; return false; }
    if (g) ensure_gray_stats(*g);
    int N = a.insetRes;
    std::vector<uint8_t> px((size_t)N * N * 4, 0);
    dicom::Mat4 gi, li;
    if (g) gi = g->vol->lps2ijk();
    if (a.hasLabels) li = a.prj.labels.lps2ijk();
    uint8_t lut[256][4];
    std::memset(lut, 0, sizeof lut);
    for (auto& c : a.prj.cfg.classes)
        if (c.id > 0 && c.id < 256) {
            lut[c.id][0] = c.color[0]; lut[c.id][1] = c.color[1]; lut[c.id][2] = c.color[2];
            lut[c.id][3] = c.visible ? (uint8_t)std::lround(c.opacity * 255) : 0;
        }
    SliceMode sm = a.pl.slice;
    if (sm != SL_LABEL && !g) sm = SL_LABEL;
    if (sm != SL_GRAY && !a.hasLabels) sm = SL_GRAY;
    bool any = false;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            Vec3 w = inset_to_world(a, (x + 0.5) / N, (y + 0.5) / N);
            float gv = 0;
            bool ig = false, il = false;
            if (g && sm != SL_LABEL) {
                Vec3 ijk = gi.apply(w);
                if (ijk.x >= -0.5 && ijk.y >= -0.5 && ijk.z >= -0.5 && ijk.x <= g->vol->nx - 0.5 && ijk.y <= g->vol->ny - 0.5 && ijk.z <= g->vol->nz - 0.5) {
                    ig = true;
                    double val = g->vol->sampleLinear(ijk);
                    gv = (float)std::max(0.0, std::min(1.0, (val - (g->wc - 0.5 * g->ww)) / std::max(1e-6f, g->ww)));
                }
            }
            int L = 0;
            if (a.hasLabels && (sm != SL_GRAY || body_mask_active(a))) {
                Vec3 ijk = li.apply(w);
                int i = (int)std::floor(ijk.x + 0.5), j = (int)std::floor(ijk.y + 0.5), k = (int)std::floor(ijk.z + 0.5);
                if (a.prj.labels.inside(i, j, k)) { il = true; L = a.prj.labels.at(i, j, k); }
            }
            float r = gv, gr = gv, b = gv;
            bool draw = true;
            bool airMask = body_mask_active(a) && sm != SL_LABEL && il && L == 0;
            if (sm == SL_GRAY) draw = ig && !airMask;
            else if (sm == SL_LABEL) {
                draw = il;
                if (il) {
                    if (lut[L][3] == 0) { if (a.prefs.hiddenDark) { r = gr = b = 0.04f; } else draw = false; }
                    else { r = lut[L][0] / 255.f; gr = lut[L][1] / 255.f; b = lut[L][2] / 255.f; }
                }
            } else {
                draw = (ig || il) && !airMask;
                if (il && lut[L][3] > 0) {
                    float t = a.pl.blend * lut[L][3] / 255.f;
                    r = r * (1 - t) + lut[L][0] / 255.f * t;
                    gr = gr * (1 - t) + lut[L][1] / 255.f * t;
                    b = b * (1 - t) + lut[L][2] / 255.f * t;
                }
            }
            uint8_t* o = &px[((size_t)y * N + x) * 4];
            if (draw) { o[0] = (uint8_t)std::lround(r * 255); o[1] = (uint8_t)std::lround(gr * 255); o[2] = (uint8_t)std::lround(b * 255); any = true; }
            o[3] = 255;
        }
    if (!any) { if (err) *err = "plane does not intersect the volume"; return false; }
    dicom::plat::make_parent_dirs(path);
    return gfx_save_png(path, N, N, px, err);
}

}  // namespace mv
