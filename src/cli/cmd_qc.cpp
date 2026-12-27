// cmd_qc.cpp - dicomproc qc: minimal QC figures (mid-sagittal, parasagittal, axial) with label overlay.
// (The full figure renderer lives in `dicomproc render`; this is a small self-contained helper.)
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../third_party/stb/stb_image_write.h"
#pragma GCC diagnostic pop

#include "platform.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "proc_common.h"
#include "proc_util.h"
#include "spatial.h"

using namespace dicom;

namespace {
struct Img {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;
    Img(int w_, int h_) : w(w_), h(h_), rgb((size_t)w_ * h_ * 3, 0) {}
};

struct Sampler {
    const VolumeF* v;
    Mat4 inv;
    explicit Sampler(const VolumeF* vol) : v(vol), inv(vol->ijk2lps.inverse()) {}
    float at(const Vec3& w) const {
        Vec3 q = inv.apply(w);
        int i = (int)std::lround(q.x), j = (int)std::lround(q.y), k = (int)std::lround(q.z);
        if (!v->inside(i, j, k)) return NAN;
        return v->at(i, j, k);
    }
};

void window_of(const VolumeF& v, float& lo, float& hi) {
    std::vector<float> s = pu::sample_finite(v, 300000);
    std::vector<float> c = s;
    lo = pu::quantile(c, 0.005);
    hi = pu::quantile(s, 0.995);
    if (hi <= lo) hi = lo + 1;
}

bool save_row(const std::string& path, const std::vector<Img>& panels) {
    int w = 0, h = 0;
    for (auto& p : panels) { w += p.w + 2; h = std::max(h, p.h); }
    Img out(w, h);
    int x0 = 0;
    for (auto& p : panels) {
        for (int y = 0; y < p.h; y++)
            std::copy(&p.rgb[(size_t)y * p.w * 3], &p.rgb[(size_t)(y + 1) * p.w * 3], &out.rgb[((size_t)y * w + x0) * 3]);
        x0 += p.w + 2;
    }
    return stbi_write_png(path.c_str(), w, h, 3, out.rgb.data(), w * 3) != 0;
}
}  // namespace

static int run_qc(const std::vector<std::string>& args, const GlobalOpts&) {
    Args a(args, {"--out"});
    if (a.positional().size() != 1) {
        std::fprintf(stderr, "usage: dicomproc qc <prjdir> [--out dir]\n");
        return 2;
    }
    Project p;
    std::string err;
    if (!load_project(a.positional()[0], p, false, &err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    std::string out = a.get("--out", a.positional()[0] + "/../qc");
    dicom::plat::make_dir(out);
    std::vector<Sampler> sm;
    static VolumeF dummy;
    dummy.ijk2lps = Mat4::identity();
    // Panels: primary channel | primary + labels | the other channels (config order).
    std::vector<int> chs;
    float win[kNumChannels][2];
    for (int c = 0; c < kNumChannels; c++) {
        sm.emplace_back(p.mc.has[c] ? &p.mc.ch[c] : &dummy);
        win[c][0] = 0;
        win[c][1] = 1;
        if (!p.mc.has[c]) continue;
        chs.push_back(c);
        int k = p.cfg.channelIndex(p.mc.label(c));
        if (p.mc.isCT() && k >= 0) {
            // CT: fixed HU window from the preset display range (raw = HU)
            win[c][0] = p.cfg.channels[k].displayLo;
            win[c][1] = p.cfg.channels[k].displayHi;
        } else {
            window_of(p.mc.ch[c], win[c][0], win[c][1]);
        }
    }
    if (chs.empty()) {
        std::fprintf(stderr, "error: project has no channel data\n");
        return 1;
    }
    const int prim = chs[0];
    const int nPanels = (int)chs.size() + 1;
    std::string legend = p.mc.label(prim) + " | " + p.mc.label(prim) + "+labels";
    for (size_t i = 1; i < chs.size(); i++) legend += " | " + p.mc.label(chs[i]);
    // Lumbar-specific checks (canal centre, disc levels, L3-S1 axial levels) only for mr_spine.
    const bool lumbar = p.cfg.presetName == "mr_spine";
    std::printf("modality %s, preset %s; panels: %s\n", p.mc.modality.c_str(),
                p.cfg.presetName.empty() ? "(custom)" : p.cfg.presetName.c_str(), legend.c_str());
    if (!lumbar)
        std::printf("lumbar checks (canal centre, disc levels, L3-L4/L4-L5/L5-S1 axials) not applicable for this preset;\n"
                    "writing mid/para-sagittal planes through the volume centre and axials at 30/50/70%% of the z range\n");
    // label sampler (separate type: uint8 volume)
    Mat4 linv = p.labels.ijk2lps.inverse();
    auto labAt = [&](const Vec3& w) -> float {
        Vec3 q = linv.apply(w);
        int i = (int)std::lround(q.x), j = (int)std::lround(q.y), k = (int)std::lround(q.z);
        if (!p.labels.inside(i, j, k)) return 0.f;
        return p.labels.at(i, j, k);
    };
    auto gray = [&](int c, const Vec3& world) -> uint8_t {
        float g = sm[c].at(world);
        if (!(g == g)) return 0;
        return (uint8_t)(255.f * std::min(1.f, std::max(0.f, (g - win[c][0]) / (win[c][1] - win[c][0]))));
    };
    // One output pixel of every panel.
    auto shade = [&](std::vector<Img>& panels, size_t o, const Vec3& world, float alpha) {
        uint8_t g0 = gray(prim, world);
        int Lb = (int)labAt(world);
        const TissueClass* tc = Lb > 0 ? p.cfg.byId(Lb) : nullptr;
        for (int k = 0; k < 3; k++) {
            panels[0].rgb[o + k] = g0;
            panels[1].rgb[o + k] = tc ? (uint8_t)((1.f - alpha) * g0 + alpha * tc->color[k]) : g0;
        }
        for (size_t i = 1; i < chs.size(); i++) {
            uint8_t gi = gray(chs[i], world);
            for (int k = 0; k < 3; k++) panels[i + 1].rgb[o + k] = gi;
        }
    };
    // world bounds and canal centre
    std::shared_ptr<SpatialMasks> spm = lumbar ? get_spatial_masks(p.mc, p.cfg, nullptr) : nullptr;
    Vec3 cc(0, 0, 0);
    size_t cn = 0;
    const LabelVolume& L = p.labels;
    std::vector<double> discZ;
    if (spm && spm->canalFound) {
        for (int k = 0; k < L.nz; k += 3)
            for (int j = 0; j < L.ny; j += 3)
                for (int i = 0; i < L.nx; i += 3) {
                    uint16_t b = spm->bits[((size_t)k * L.ny + j) * L.nx + i];
                    if (b & HB_CANAL) {
                        cc = cc + L.ijk2lps.apply(Vec3(i, j, k));
                        cn++;
                    }
                }
    }
    Vec3 c0 = L.ijk2lps.apply(Vec3(L.nx / 2.0, L.ny / 2.0, L.nz / 2.0));
    if (cn) cc = cc / (double)cn;
    else cc = c0;
    double xmn = 1e30, xmx = -1e30, ymin = 1e30, ymax = -1e30, zmin = 1e30, zmax = -1e30;
    for (int c = 0; c < 8; c++) {
        Vec3 w = L.ijk2lps.apply(Vec3((c & 1) ? L.nx - 1 : 0, (c & 2) ? L.ny - 1 : 0, (c & 4) ? L.nz - 1 : 0));
        xmn = std::min(xmn, w.x);
        xmx = std::max(xmx, w.x);
        ymin = std::min(ymin, w.y);
        ymax = std::max(ymax, w.y);
        zmin = std::min(zmin, w.z);
        zmax = std::max(zmax, w.z);
    }
    if (spm) discZ = spm->discLevelZ;
    std::sort(discZ.begin(), discZ.end());
    if (lumbar)
        std::printf("canal centre (LPS) %.1f %.1f %.1f; %zu disc levels\n", cc.x, cc.y, cc.z, discZ.size());
    else
        std::printf("volume centre (LPS) %.1f %.1f %.1f\n", cc.x, cc.y, cc.z);
    // Keep panels below ~700 px on the long side for large fields of view.
    double pix = std::max(0.6, std::max(ymax - ymin, zmax - zmin) / 700.0);
    // sagittal planes at x = cc.x + off (world x axis); u -> +y (posterior) so anterior is left
    std::printf("sagittal panel mapping: world y = %.2f + px*%.2f, world z = %.2f - py*%.2f (x = %s %.1f)\n", ymin, pix, zmax,
                pix, lumbar ? "canal centre" : "volume centre", cc.x);
    struct SagJob { std::string name; double off; };
    std::vector<SagJob> sag = {{"qc_midsagittal.png", 0}, {"qc_parasagittal_left20.png", 20}, {"qc_parasagittal_right20.png", -20}};
    if (lumbar) {
        sag.push_back({"qc_sag_x-20.png", -20 - cc.x});
        sag.push_back({"qc_sag_x-7.png", -7 - cc.x});
        sag.push_back({"qc_sag_x+6.png", 6 - cc.x});
    }
    for (const SagJob& sj : sag) {
        int w = (int)((ymax - ymin) / pix), h = (int)((zmax - zmin) / pix);
        std::vector<Img> panels;
        Vec3 origin(cc.x + sj.off, ymin, zmax);
        for (int k = 0; k < nPanels; k++) panels.emplace_back(w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                Vec3 world(origin.x, origin.y + x * pix, origin.z - y * pix);
                shade(panels, ((size_t)y * w + x) * 3, world, 0.6f);
            }
        save_row(out + "/" + sj.name, panels);
        std::printf("wrote %s/%s\n", out.c_str(), sj.name.c_str());
    }
    {   // montage of 4 sagittal slices of the primary channel across the x range (finding the midline)
        double mp = 2 * pix;
        int w = (int)((ymax - ymin) / mp), h = (int)((zmax - zmin) / mp);
        std::vector<Img> panels;
        for (int m = 0; m < 4; m++) {
            Img im(w, h);
            double x = xmn + (xmx - xmn) * (m + 0.5) / 4.0;
            for (int y = 0; y < h; y++)
                for (int xx = 0; xx < w; xx++) {
                    Vec3 world(x, ymin + xx * mp, zmax - y * mp);
                    uint8_t g0 = gray(prim, world);
                    int Lb = (int)labAt(world);
                    const TissueClass* tc = Lb > 0 ? p.cfg.byId(Lb) : nullptr;
                    for (int k = 0; k < 3; k++) im.rgb[((size_t)y * w + xx) * 3 + k] = tc ? (uint8_t)(0.5f * g0 + 0.5f * tc->color[k]) : g0;
                }
            panels.push_back(im);
        }
        save_row(out + "/qc_sagittal_montage.png", panels);
        std::printf("x range %.1f .. %.1f; montage at x = %.1f %.1f %.1f %.1f\n", xmn, xmx, xmn + (xmx - xmn) * 0.125,
                    xmn + (xmx - xmn) * 0.375, xmn + (xmx - xmn) * 0.625, xmn + (xmx - xmn) * 0.875);
    }
    // axial levels
    std::vector<std::pair<std::string, double>> levels;
    double span = zmax - zmin;
    if (lumbar && discZ.size() >= 3) {
        levels = {{"qc_axial_L3L4.png", discZ[2]}, {"qc_axial_L4L5.png", discZ[1]}, {"qc_axial_L5S1.png", discZ[0]}};
    } else if (lumbar) {
        levels = {{"qc_axial_L3L4.png", zmin + 0.55 * span}, {"qc_axial_L4L5.png", zmin + 0.42 * span}, {"qc_axial_L5S1.png", zmin + 0.30 * span}};
    } else {
        levels = {{"qc_axial_z30.png", zmin + 0.30 * span}, {"qc_axial_z50.png", zmin + 0.50 * span}, {"qc_axial_z70.png", zmin + 0.70 * span}};
    }
    for (auto& lv : levels) {
        // lumbar: 130 x 100 mm box around the canal; otherwise the whole in-plane extent
        double px = lumbar ? 0.5 : std::max(0.5, std::max(xmx - xmn, ymax - ymin) / 400.0);
        int w = lumbar ? 260 : (int)((xmx - xmn) / px), h = lumbar ? 200 : (int)((ymax - ymin) / px);
        double x0 = lumbar ? cc.x - (w / 2) * px : xmn, y0 = lumbar ? cc.y - 60 : ymin;
        std::vector<Img> panels;
        for (int k = 0; k < nPanels; k++) panels.emplace_back(w, h);
        // axial: u -> world +x (patient left on image right)
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                Vec3 world(x0 + x * px, y0 + y * px, lv.second);
                shade(panels, ((size_t)y * w + x) * 3, world, 0.6f);
            }
        // upscale 2x for visibility
        std::vector<Img> big;
        for (auto& im : panels) {
            Img b(im.w * 2, im.h * 2);
            for (int y = 0; y < b.h; y++)
                for (int x = 0; x < b.w; x++)
                    for (int k = 0; k < 3; k++) b.rgb[((size_t)y * b.w + x) * 3 + k] = im.rgb[((size_t)(y / 2) * im.w + x / 2) * 3 + k];
            big.push_back(b);
        }
        save_row(out + "/" + lv.first, big);
        std::printf("wrote %s/%s (z = %.1f mm)\n", out.c_str(), lv.first.c_str(), lv.second);
    }
    return 0;
}

static CommandRegistrar reg_qc({"qc", "write QC PNGs (mid/para-sagittal, axial levels) with label overlay",
    "usage: dicomproc qc <prjdir> [--out dir]\n"
    "Panels: first channel | first channel + labels | the other channels (e.g. T2 | T2+labels | T1 | STIR,\n"
    "or HU | HU+labels for CT). Lumbar checks (canal centre, disc levels, L3-L4/L4-L5/L5-S1 axials) run\n"
    "only for the mr_spine preset; other presets get planes through the volume centre and axials at\n"
    "30/50/70% of the z range.\n", run_qc});
