// analyze.cpp - tissue composition report of a project (dicomproc analyze).
#include "analyze.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "proc_util.h"

namespace dicom {

using namespace pu;

namespace {

double pct(std::vector<float>& v, double q) {
    if (v.empty()) return 0;
    size_t k = (size_t)std::min<double>((double)v.size() - 1, std::max(0.0, q * (double)(v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + (long)k, v.end());
    return v[k];
}

std::string fmt(const char* f, double a) {
    char b[64];
    std::snprintf(b, sizeof b, f, a);
    return b;
}

}  // namespace

CompositionReport analyze_project(const Project& prj, size_t maxSamples) {
    CompositionReport r;
    const MultiChannel& mc = prj.mc;
    const LabelVolume& lab = prj.labels;
    r.modality = mc.modality;
    r.preset = prj.cfg.presetName;
    r.ct = mc.isCT();
    r.norm = prj.norm;
    r.voxelMm3 = std::fabs(lab.ijk2lps.det3());
    r.dims[0] = lab.nx;
    r.dims[1] = lab.ny;
    r.dims[2] = lab.nz;
    const size_t N = lab.size();
    const bool haveBody = mc.body.size() == N;
    std::vector<long long> count(256, 0), inBody(256, 0);
    long long bodyN = 0;
    for (size_t p = 0; p < N; p++) {
        uint8_t l = lab.data[p];
        count[l]++;
        if (haveBody && mc.body.data[p]) {
            inBody[l]++;
            bodyN++;
        }
    }
    r.bodyCm3 = (double)bodyN * r.voxelMm3 / 1000.0;
    r.unclassifiedBodyCm3 = (double)inBody[0] * r.voxelMm3 / 1000.0;
    // sampled values per class and channel (stride per class so every class gets <= maxSamples)
    std::vector<size_t> stride(256, 1);
    for (int l = 0; l < 256; l++)
        stride[(size_t)l] = std::max<size_t>(1, (size_t)count[(size_t)l] / std::max<size_t>(1, maxSamples));
    std::vector<int> chans;
    for (int c = 0; c < kNumChannels; c++)
        if (mc.has[c] && mc.norm[c].size() == N) chans.push_back(c);
    std::vector<std::vector<std::vector<float>>> samp(256, std::vector<std::vector<float>>(chans.size()));
    std::vector<size_t> seen(256, 0);
    for (size_t p = 0; p < N; p++) {
        uint8_t l = lab.data[p];
        if ((seen[l]++ % stride[l]) != 0) continue;
        for (size_t q = 0; q < chans.size(); q++) {
            float v = mc.norm[chans[q]].data[p];
            if (fin(v)) samp[l][q].push_back(v);
        }
    }
    for (const auto& s : prj.stats) {
        if (!s.voxels) continue;
        ClassComposition cc;
        cc.id = s.id;
        const TissueClass* t = prj.cfg.byId(s.id);
        cc.name = t ? t->name : "unknown";
        cc.label = t ? t->label : cc.name;
        cc.voxels = s.voxels;
        cc.volumeCm3 = s.volumeMm3 / 1000.0;
        cc.insideBodyVoxels = inBody[(size_t)s.id];
        cc.pctBody = bodyN ? 100.0 * (double)inBody[(size_t)s.id] / (double)bodyN : 0.0;
        for (size_t q = 0; q < chans.size(); q++) {
            int c = chans[q];
            ChannelSummary cs;
            cs.channel = mc.label(c);
            std::vector<float>& v = samp[(size_t)s.id][q];
            cs.n = (long long)v.size();
            cs.mean = s.mean[c];
            cs.sd = s.sd[c];
            cs.p5 = pct(v, 0.05);
            cs.p25 = pct(v, 0.25);
            cs.p50 = pct(v, 0.50);
            cs.p75 = pct(v, 0.75);
            cs.p95 = pct(v, 0.95);
            cc.channels.push_back(cs);
        }
        r.classes.push_back(cc);
    }
    if (!chans.empty()) r.noiseSigma = estimate_noise_sigma(mc.norm[chans[0]]);
    if (r.ct) {
        int hu = mc.index("HU");
        if (hu < 0 && !chans.empty()) hu = chans[0];
        if (hu >= 0 && mc.has[hu] && mc.norm[hu].size() == N) {
            long long cort = 0, canc = 0;
            const float* v = mc.norm[hu].data.data();
            for (size_t p = 0; p < N; p++) {
                if (haveBody && !mc.body.data[p]) continue;
                float x = v[p];
                if (!fin(x)) continue;
                if (x > 700.f) cort++;
                else if (x >= 150.f) canc++;
            }
            r.ctCorticalLikeCm3 = (double)cort * r.voxelMm3 / 1000.0;
            r.ctCancellousLikeCm3 = (double)canc * r.voxelMm3 / 1000.0;
            r.ctCorticalLikePctBody = bodyN ? 100.0 * (double)cort / (double)bodyN : 0.0;
            r.ctCancellousLikePctBody = bodyN ? 100.0 * (double)canc / (double)bodyN : 0.0;
            r.ctCorticalFractionOfBone = (cort + canc) ? (double)cort / (double)(cort + canc) : 0.0;
            if (const TissueClass* fat = prj.cfg.byName("fat"))
                for (const auto& s : prj.stats)
                    if (s.id == fat->id && s.voxels > 100) r.noiseSdFat = s.sd[hu];
        }
    }
    if (!r.ct && r.norm.reference == "muscle") {
        int t1 = mc.index("T1");
        if (t1 >= 0 && mc.has[t1] && mc.norm[t1].size() == N) {
            for (const char* fsName : {"STIR", "PDFS", "T2FS"}) {
                int c = mc.index(fsName);
                if (c < 0 || c == t1 || !mc.has[c] || mc.norm[c].size() != N) continue;
                std::vector<float> v;
                const size_t step = std::max<size_t>(1, N / 4000000);
                for (size_t p = 0; p < N; p += step) {
                    if (haveBody && !mc.body.data[p]) continue;
                    float a = mc.norm[t1].data[p], b = mc.norm[c].data[p];
                    if (fin(a) && fin(b) && a >= 2.f) v.push_back(b);
                }
                if (v.size() < 1000) continue;
                std::nth_element(v.begin(), v.begin() + (long)(v.size() / 2), v.end());
                double med = v[v.size() / 2];
                r.fatSuppressedFatMedian.push_back({mc.label(c), med});
                if (med > 1.5) {
                    char b[300];
                    std::snprintf(b, sizeof b, "fat suppression incomplete on %s: fat-like voxels (T1 >= 2 x muscle) "
                                  "have median %.2f x muscle (expected < 1.5); fat may stay unlabelled",
                                  mc.label(c).c_str(), med);
                    r.warnings.push_back(b);
                }
            }
        }
    }
    return r;
}

Json composition_json(const CompositionReport& r) {
    Json j = Json::object();
    j.set("modality", r.modality);
    j.set("preset", r.preset);
    Json d = Json::array();
    for (int i = 0; i < 3; i++) d.push(r.dims[i]);
    j.set("dims", d);
    j.set("voxel_mm3", r.voxelMm3);
    j.set("body_cm3", r.bodyCm3);
    j.set("unclassified_body_cm3", r.unclassifiedBodyCm3);
    Json cl = Json::array();
    for (const auto& c : r.classes) {
        Json k = Json::object();
        k.set("id", c.id);
        k.set("name", c.name);
        k.set("label", c.label);
        k.set("voxels", (double)c.voxels);
        k.set("volume_cm3", c.volumeCm3);
        k.set("inside_body_voxels", (double)c.insideBodyVoxels);
        k.set("pct_body", c.pctBody);
        Json ch = Json::object();
        for (const auto& s : c.channels) {
            Json x = Json::object();
            x.set("n_sampled", (double)s.n);
            x.set("mean", s.mean);
            x.set("sd", s.sd);
            x.set("p5", s.p5);
            x.set("p25", s.p25);
            x.set("p50", s.p50);
            x.set("p75", s.p75);
            x.set("p95", s.p95);
            ch.set(s.channel, x);
        }
        k.set("channels", ch);
        cl.push(k);
    }
    j.set("classes", cl);
    j.set("noise_sigma", r.noiseSigma);
    if (r.ct) {
        Json b = Json::object();
        b.set("cortical_like_cm3", r.ctCorticalLikeCm3);
        b.set("cancellous_like_cm3", r.ctCancellousLikeCm3);
        b.set("cortical_like_pct_body", r.ctCorticalLikePctBody);
        b.set("cancellous_like_pct_body", r.ctCancellousLikePctBody);
        b.set("cortical_fraction_of_bone", r.ctCorticalFractionOfBone);
        b.set("definition", "inside the body mask: cortical-like HU > 700, cancellous-like 150..700 HU");
        j.set("ct_bone", b);
        j.set("noise_sd_fat_hu", r.noiseSdFat);
    } else {
        Json n = Json::object();
        n.set("method", r.norm.method);
        n.set("reference", r.norm.reference);
        n.set("ref_channel", r.norm.refChannel);
        n.set("fallback", r.norm.fallback);
        n.set("qc_applicable", r.norm.qcApplicable);
        n.set("qc_pass", r.norm.qcPass);
        n.set("fat_over_muscle_ref", (double)r.norm.fatOverMuscleT1);
        n.set("csf_p99_over_muscle_T2", (double)r.norm.csfP99OverMuscleT2);
        Json w = Json::array();
        for (const auto& s : r.norm.qcWarnings) w.push(s);
        n.set("warnings", w);
        Json fs = Json::object();
        for (const auto& kv : r.fatSuppressedFatMedian) fs.set(kv.first, kv.second);
        n.set("fat_suppressed_fat_median", fs);
        Json aw = Json::array();
        for (const auto& x : r.warnings) aw.push(x);
        n.set("analysis_warnings", aw);
        j.set("normalization", n);
    }
    return j;
}

std::string composition_text(const CompositionReport& r) {
    std::string o;
    char b[512];
    std::snprintf(b, sizeof b, "tissue composition: modality %s, preset %s, grid %dx%dx%d, voxel %.4f mm3\n", r.modality.c_str(),
                  r.preset.empty() ? "(custom)" : r.preset.c_str(), r.dims[0], r.dims[1], r.dims[2], r.voxelMm3);
    o += b;
    std::snprintf(b, sizeof b, "body mask %.1f cm3; unclassified inside the body %.1f cm3 (%.1f %%)\n", r.bodyCm3,
                  r.unclassifiedBodyCm3, r.bodyCm3 > 0 ? 100.0 * r.unclassifiedBodyCm3 / r.bodyCm3 : 0.0);
    o += b;
    const bool ct = r.ct;
    const char* vf = ct ? "%.0f" : "%.2f";
    std::snprintf(b, sizeof b, "\n%3s %-20s %11s %7s  %-8s %17s %s\n", "ID", "CLASS", "CM3", "%BODY", "CHANNEL", "MEAN+-SD",
                  "P5 / P25 / P50 / P75 / P95");
    o += b;
    for (const auto& c : r.classes) {
        bool first = true;
        if (c.channels.empty()) {
            std::snprintf(b, sizeof b, "%3d %-20s %11.2f %7.2f\n", c.id, c.name.c_str(), c.volumeCm3, c.pctBody);
            o += b;
        }
        for (const auto& s : c.channels) {
            std::string ms = fmt(vf, s.mean) + "+-" + fmt(vf, s.sd);
            std::string ps = fmt(vf, s.p5) + " / " + fmt(vf, s.p25) + " / " + fmt(vf, s.p50) + " / " + fmt(vf, s.p75) + " / " +
                             fmt(vf, s.p95);
            if (first)
                std::snprintf(b, sizeof b, "%3d %-20s %11.2f %7.2f  %-8s %17s %s\n", c.id, c.name.c_str(), c.volumeCm3,
                              c.pctBody, s.channel.c_str(), ms.c_str(), ps.c_str());
            else
                std::snprintf(b, sizeof b, "%3s %-20s %11s %7s  %-8s %17s %s\n", "", "", "", "", s.channel.c_str(), ms.c_str(),
                              ps.c_str());
            o += b;
            first = false;
        }
    }
    o += "\n";
    if (ct) {
        std::snprintf(b, sizeof b,
                      "CT bone (inside the body): cortical-like (> 700 HU) %.2f cm3 (%.2f %% of body), cancellous-like "
                      "(150..700 HU) %.2f cm3 (%.2f %%); cortical fraction of bone %.3f\n",
                      r.ctCorticalLikeCm3, r.ctCorticalLikePctBody, r.ctCancellousLikeCm3, r.ctCancellousLikePctBody,
                      r.ctCorticalFractionOfBone);
        o += b;
        std::snprintf(b, sizeof b, "noise: robust sigma %.1f HU (6-neighbour residual MAD); HU SD in fat %.1f HU\n", r.noiseSigma,
                      r.noiseSdFat);
        o += b;
    } else {
        const NormalizationReport& n = r.norm;
        std::snprintf(b, sizeof b, "normalization: %s, reference tissue %s on %s%s\n", n.method.c_str(),
                      n.reference.empty() ? "-" : n.reference.c_str(), n.refChannel.empty() ? "-" : n.refChannel.c_str(),
                      n.fallback ? " (FALLBACK to the body percentile reference)" : "");
        o += b;
        if (!n.qcApplicable) o += "QC: not applicable (single channel, unknown contrast or percentile reference)\n";
        else {
            std::snprintf(b, sizeof b, "QC: %s", n.qcPass ? "pass" : "FLAGGED");
            o += b;
            if (n.fatOverMuscleT1 > 0) o += fmt("; fat / reference %.2f", n.fatOverMuscleT1);
            if (n.csfP99OverMuscleT2 > 0) o += fmt("; T2 P99 / reference %.2f", n.csfP99OverMuscleT2);
            o += "\n";
        }
        for (const auto& w : n.qcWarnings) o += "  QC warning: " + w + "\n";
        for (const auto& kv : r.fatSuppressedFatMedian) {
            std::snprintf(b, sizeof b, "fat suppression: %s median in fat-like voxels %.2f x muscle\n", kv.first.c_str(),
                          kv.second);
            o += b;
        }
        for (const auto& w : r.warnings) o += "  WARNING: " + w + "\n";
        std::snprintf(b, sizeof b, "noise: robust sigma %.3f (normalized units, first channel)\n", r.noiseSigma);
        o += b;
    }
    return o;
}

}  // namespace dicom
