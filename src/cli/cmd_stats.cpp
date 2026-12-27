// cmd_stats.cpp - dicomproc stats / histogram
#include <algorithm>
#include <cstdio>

#include "proc_common.h"

static int run_stats(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {});
    if (a.positional().size() != 1) {
        std::fprintf(stderr, "usage: dicomproc stats <prjdir>\n");
        return 2;
    }
    dicom::Project p;
    std::string err;
    if (!dicom::load_project(a.positional()[0], p, false, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    std::vector<int> shown = shown_channels(p.mc);
    std::printf("modality %s, preset %s", p.mc.modality.c_str(), p.cfg.presetName.empty() ? "(custom)" : p.cfg.presetName.c_str());
    for (int ch : shown)
        if (!p.mc.units[ch].empty()) std::printf(", %s in %s", p.mc.label(ch).c_str(), p.mc.units[ch].c_str());
    std::printf("\n");
    std::printf("%3s %-14s %12s %11s ", "ID", "NAME", "VOXELS", "CM3");
    for (int ch : shown) std::printf("  %-15s", (p.mc.label(ch) + " mean+-sd").c_str());
    std::printf("\n");
    // HU means need more digits than normalized MR ratios.
    const char* fmt = p.mc.isCT() ? "  %7.1f+-%-6.1f" : "  %6.2f+-%-7.2f";
    for (auto& s : p.stats) {
        const dicom::TissueClass* c = p.cfg.byId(s.id);
        std::printf("%3d %-14s %12lld %11.2f ", s.id, c ? c->name.c_str() : "?", s.voxels, s.volumeMm3 / 1000.0);
        for (int ch : shown) {
            if (p.mc.has[ch]) std::printf(fmt, s.mean[ch], s.sd[ch]);
            else std::printf("  %-15s", "-");
        }
        std::printf("\n");
    }
    std::string names, nf, rr;
    for (int ch : shown) {
        if (!p.mc.has[ch]) continue;
        char b[64];
        names += (names.empty() ? "" : "/") + p.mc.label(ch);
        std::snprintf(b, sizeof b, "%s%.1f", nf.empty() ? "" : "/", p.norm.noiseFloor[ch]);
        nf += b;
        std::snprintf(b, sizeof b, "%s%.1f", rr.empty() ? "" : "/", p.norm.refRaw[ch]);
        rr += b;
    }
    if (p.mc.isCT())
        std::printf("normalization: %s (values are HU, no rescaling)\n", p.norm.method.empty() ? "ct_hu" : p.norm.method.c_str());
    else
        std::printf("normalization: %s%s%s, noise floor %s %s, %s ref %s, QC %s\n", p.norm.method.c_str(),
                    p.norm.reference.empty() ? "" : (" / " + p.norm.reference).c_str(), p.norm.fallback ? " (fallback)" : "",
                    names.c_str(), nf.c_str(), p.norm.reference.empty() ? "reference" : p.norm.reference.c_str(), rr.c_str(),
                    !p.norm.qcApplicable ? "n/a" : (p.norm.qcPass ? "pass" : "FLAGGED"));
    return 0;
}

static int run_hist(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {"--channel", "--label", "--bins", "--csv", "--lo", "--hi"});
    if (a.positional().size() != 1 || !a.has("--channel")) {
        std::fprintf(stderr, "usage: dicomproc histogram <prjdir> --channel NAME [--label name] [--bins N] [--csv out]\n");
        return 2;
    }
    dicom::Project p;
    std::string err;
    if (!dicom::load_project(a.positional()[0], p, false, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    int ch = p.mc.index(a.get("--channel"));
    if (ch < 0 || !p.mc.has[ch]) {
        std::string avail;
        for (int c = 0; c < dicom::kNumChannels; c++)
            if (p.mc.has[c]) avail += " " + p.mc.label(c);
        std::fprintf(stderr, "error: channel '%s' not available (project channels:%s)\n", a.get("--channel").c_str(),
                     avail.c_str());
        return 2;
    }
    int label = -1;
    if (a.has("--label")) {
        const dicom::TissueClass* c = p.cfg.byName(a.get("--label"));
        if (!c) {
            std::fprintf(stderr, "error: unknown label\n");
            return 2;
        }
        label = c->id;
    }
    int bins = std::atoi(a.get("--bins", "100").c_str());
    // Default axis: the channel's display range from the config (signed for CT).
    float dlo = 0, dhi = 10;
    int k = p.cfg.channelIndex(p.mc.label(ch));
    if (k >= 0) {
        dlo = p.cfg.channels[k].displayLo;
        dhi = p.cfg.channels[k].displayHi;
    }
    float lo = a.has("--lo") ? (float)std::atof(a.get("--lo").c_str()) : dlo;
    float hi = a.has("--hi") ? (float)std::atof(a.get("--hi").c_str()) : dhi;
    if (!(hi > lo) || bins <= 0) {
        std::fprintf(stderr, "error: need --hi > --lo and --bins > 0\n");
        return 2;
    }
    std::vector<double> h = dicom::channel_histogram(p.mc, ch, lo, hi, bins, &p.labels, label);
    FILE* f = a.has("--csv") ? std::fopen(a.get("--csv").c_str(), "w") : stdout;
    if (!f) {
        std::fprintf(stderr, "error: cannot open output\n");
        return 1;
    }
    std::fprintf(f, "bin_lo,bin_hi,count\n");
    for (int i = 0; i < bins; i++)
        std::fprintf(f, "%.4f,%.4f,%.0f\n", lo + (hi - lo) * i / bins, lo + (hi - lo) * (i + 1) / bins, h[i]);
    if (f != stdout) std::fclose(f);
    return 0;
}

static CommandRegistrar reg_stats({"stats", "class table of a project (voxels, volume, mean+-sd per channel)",
                                   "usage: dicomproc stats <prjdir>\n", run_stats});
static CommandRegistrar reg_hist({"histogram", "histogram of a normalized channel (optionally within one tissue)",
                                  "usage: dicomproc histogram <prjdir> --channel NAME [--label name] [--bins N]\n"
                                  "                         [--lo X --hi Y] [--csv out]\n\n"
                                  "NAME is one of the project's channels (e.g. T2, T1, STIR or HU). --lo/--hi default\n"
                                  "to the channel's display range from the preset (may be negative, e.g. HU).\n", run_hist});

// ---- probe: normalized signal statistics in a sphere around a world (LPS mm) point
static int run_probe(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {"--r"});
    if (a.positional().size() != 4) {
        std::fprintf(stderr, "usage: dicomproc roi <prjdir> X Y Z [--r mm]   (LPS mm)\n");
        return 2;
    }
    dicom::Project p;
    std::string err;
    if (!dicom::load_project(a.positional()[0], p, false, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    dicom::Vec3 c(std::atof(a.positional()[1].c_str()), std::atof(a.positional()[2].c_str()),
                std::atof(a.positional()[3].c_str()));
    double r = std::atof(a.get("--r", "3").c_str());
    dicom::Mat4 inv = p.labels.ijk2lps.inverse();
    dicom::Vec3 ci = inv.apply(c);
    dicom::Vec3 sp = p.labels.spacing();
    std::vector<float> v[dicom::kNumChannels];
    long long labs[256] = {0};
    for (int k = (int)(ci.z - r / sp.z) - 1; k <= (int)(ci.z + r / sp.z) + 1; k++)
        for (int j = (int)(ci.y - r / sp.y) - 1; j <= (int)(ci.y + r / sp.y) + 1; j++)
            for (int i = (int)(ci.x - r / sp.x) - 1; i <= (int)(ci.x + r / sp.x) + 1; i++) {
                if (!p.labels.inside(i, j, k)) continue;
                dicom::Vec3 w = p.labels.ijk2lps.apply(dicom::Vec3(i, j, k));
                if ((w - c).norm() > r) continue;
                labs[p.labels.at(i, j, k)]++;
                for (int ch = 0; ch < dicom::kNumChannels; ch++)
                    if (p.mc.has[ch]) {
                        float x = p.mc.norm[ch].at(i, j, k);
                        if (x == x) v[ch].push_back(x);
                    }
            }
    for (int ch : shown_channels(p.mc)) {
        std::string nm = p.mc.label(ch);
        if (v[ch].empty()) { std::printf("%-5s no data\n", nm.c_str()); continue; }
        std::sort(v[ch].begin(), v[ch].end());
        size_t n = v[ch].size();
        std::printf("%-5s n=%zu  p10 %.2f  median %.2f  p90 %.2f %s\n", nm.c_str(), n, v[ch][n / 10], v[ch][n / 2],
                    v[ch][n * 9 / 10], p.mc.units[ch].c_str());
    }
    std::printf("labels:");
    for (int l = 0; l < 256; l++)
        if (labs[l]) {
            const dicom::TissueClass* t = p.cfg.byId(l);
            std::printf(" %s=%lld", t ? t->name.c_str() : "?", labs[l]);
        }
    std::printf("\n");
    return 0;
}
static CommandRegistrar reg_probe({"roi", "normalized signal statistics around a world point (for calibration)",
                                   "usage: dicomproc roi <prjdir> X Y Z [--r mm]\n", run_probe});
