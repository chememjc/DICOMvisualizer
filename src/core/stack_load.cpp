// stack_load.cpp - stack decoding: rescale, padding, irregular spacing resampling,
// block averaging for large volumes, memory budget.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "codec.h"
#include "platform.h"
#include "series.h"

namespace dicom {

void choose_block_factors(int cols, int rows, int nslices, double inPlaneMm, double sliceMm, size_t maxVoxels,
                          int& fi, int& fk) {
    fi = fk = 1;
    if (maxVoxels == 0 || cols <= 0 || rows <= 0 || nslices <= 0) return;
    auto cnt = [&]() {
        return (size_t)((cols + fi - 1) / fi) * (size_t)((rows + fi - 1) / fi) * (size_t)((nslices + fk - 1) / fk);
    };
    if (inPlaneMm <= 0) inPlaneMm = 1;
    if (sliceMm <= 0) sliceMm = 1;
    while (cnt() > maxVoxels) {
        bool canI = fi < std::max(cols, rows), canK = fk < nslices;
        if (!canI && !canK) break;
        double di = inPlaneMm * fi, dk = sliceMm * fk;
        if ((di <= dk && canI) || !canK) fi++;
        else fk++;
    }
}

size_t suggest_max_voxels() {
    const size_t fallback = (size_t)512 << 20;
    unsigned long long bytes = plat::available_memory();
    if (bytes == 0) return fallback;
    unsigned long long v = bytes / (4ULL * 8ULL);
    v = std::max<unsigned long long>(v, 32ULL << 20);
    v = std::min<unsigned long long>(v, 2048ULL << 20);
    return (size_t)v;
}

namespace {

// Shared state for multi-frame files: one parsed file per path, and for syntaxes decoded
// through GDCM the whole decoded file (GDCM decodes all frames at once).
struct MfEntry {
    std::mutex m;
    bool loaded = false, ok = false;
    std::string err;
    DicomFile f;
    bool needAll = false, allDone = false;
    std::vector<float> all;
    int frames = 0;
};

struct Decoder {
    const Stack& s;
    std::mutex mapMutex;
    std::map<std::string, std::shared_ptr<MfEntry>> mf;
    std::mutex warnMutex;
    std::set<std::string> warns;
    std::atomic<size_t> padCount{0};
    bool applyPadding;
    bool ct;
    explicit Decoder(const Stack& st, bool pad) : s(st), applyPadding(pad), ct(st.is_ct()) {}

    void warn(const std::string& w) {
        if (w.empty()) return;
        std::lock_guard<std::mutex> l(warnMutex);
        warns.insert(w);
    }

    std::shared_ptr<MfEntry> entry(const std::string& path) {
        std::lock_guard<std::mutex> l(mapMutex);
        auto& e = mf[path];
        if (!e) e = std::make_shared<MfEntry>();
        return e;
    }

    // Stored values of source slice k (full resolution).
    bool stored(int k, std::vector<float>& plane, std::string& err) {
        const SliceRef& r = s.slices[(size_t)k];
        std::string w;
        if (r.frame < 0) {
            DicomFile f;
            if (!f.load(r.path, false)) {
                err = "cannot parse slice file: " + f.error();
                return false;
            }
            bool ok = decode_frame_stored(f, 0, plane, &err, &w);
            warn(w);
            return ok;
        }
        std::shared_ptr<MfEntry> e = entry(r.path);
        {
            std::lock_guard<std::mutex> l(e->m);
            if (!e->loaded) {
                e->loaded = true;
                e->ok = e->f.load(r.path, false);
                if (!e->ok) e->err = "cannot parse multi-frame file: " + e->f.error();
                e->needAll = e->ok && !codec_is_builtin_syntax(e->f.transferSyntax());
            }
            if (!e->ok) {
                err = e->err;
                return false;
            }
            if (e->needAll && !e->allDone) {
                e->allDone = true;
                if (!decode_all_stored(e->f, e->all, e->frames, &e->err, &w)) {
                    e->ok = false;
                    err = e->err;
                    return false;
                }
                warn(w);
            }
        }
        if (e->needAll) {
            size_t np = (size_t)s.rows * s.cols;
            if (r.frame >= e->frames) {
                err = "frame index out of range";
                return false;
            }
            plane.assign(e->all.begin() + (size_t)r.frame * np, e->all.begin() + (size_t)(r.frame + 1) * np);
            return true;
        }
        bool ok = decode_frame_stored(e->f, r.frame, plane, &err, &w);
        warn(w);
        return ok;
    }

    // Rescaled, padding-handled values of source slice k; padMask (optional) set per pixel.
    bool values(int k, std::vector<float>& plane, std::vector<uint8_t>* padMask, std::string& err) {
        if (!stored(k, plane, err)) return false;
        size_t np = (size_t)s.rows * s.cols;
        if (plane.size() != np) {
            err = "decoded slice size differs from the stack";
            return false;
        }
        const SliceRef& r = s.slices[(size_t)k];
        double slope = r.slope, inter = r.intercept;
        bool doPad = applyPadding && s.hasPixelPadding;
        double lo = s.pixelPaddingValue, hi = s.pixelPaddingValue;
        if (s.hasPixelPaddingRange) {
            lo = std::min(s.pixelPaddingValue, s.pixelPaddingRangeLimit);
            hi = std::max(s.pixelPaddingValue, s.pixelPaddingRangeLimit);
        }
        if (padMask) padMask->assign(np, 0);
        size_t pads = 0;
        bool rescale = slope != 1.0 || inter != 0.0;
        for (size_t i = 0; i < np; i++) {
            float st = plane[i];
            bool pad = doPad && st >= lo && st <= hi;
            float v = rescale ? (float)((double)st * slope + inter) : st;
            if (applyPadding && ct && v <= -2000.0f) pad = true;
            if (pad) {
                v = ct ? -1024.0f : 0.0f;
                pads++;
                if (padMask) (*padMask)[i] = 1;
            }
            plane[i] = v;
        }
        padCount += pads;
        return true;
    }
};

}  // namespace

bool load_stack(const Stack& s, Volume<float>& vol, std::string* err, ThreadPool* pool) {
    return load_stack(s, vol, LoadOptions(), nullptr, err, pool);
}

bool load_stack(const Stack& s, Volume<float>& vol, const LoadOptions& opt, LoadReport* rep, std::string* err,
                ThreadPool* pool) {
    if (!pool) pool = &global_pool();
    LoadReport localRep;
    LoadReport& R = rep ? *rep : localRep;
    R = LoadReport();
    if (s.slices.empty() || s.rows <= 0 || s.cols <= 0 || s.nslices <= 0) {
        if (err) *err = "empty stack";
        return false;
    }
    if (!s.decodable) {
        if (err) *err = s.decodeError.empty() ? "stack cannot be decoded by this build" : s.decodeError;
        return false;
    }
    const int nsrc = (int)s.slices.size();
    const int nreg = s.nslices;
    // regular-grid slice r = (1-w)*src[i0] + w*src[i1]
    std::vector<int> i0(nreg), i1(nreg);
    std::vector<double> wt(nreg, 0.0);
    bool irregular = s.irregular && nsrc >= 2 && s.sourcePositions.size() == (size_t)nsrc;
    if (irregular) {
        const std::vector<double>& p = s.sourcePositions;
        for (int r = 0; r < nreg; r++) {
            double t = p[0] + r * s.sliceSpacing;
            size_t hiIdx = (size_t)(std::upper_bound(p.begin(), p.end(), t) - p.begin());
            if (hiIdx == 0) { i0[r] = i1[r] = 0; continue; }
            if (hiIdx >= p.size()) { i0[r] = i1[r] = nsrc - 1; continue; }
            int a = (int)hiIdx - 1, b = (int)hiIdx;
            double d = p[b] - p[a];
            double w = d > 0 ? (t - p[a]) / d : 0.0;
            if (w < 1e-9) { i0[r] = i1[r] = a; }
            else if (w > 1 - 1e-9) { i0[r] = i1[r] = b; }
            else { i0[r] = a; i1[r] = b; wt[r] = w; }
        }
        R.resampled = true;
    } else {
        if (nreg != nsrc) {
            if (err) *err = "stack slice count mismatch";
            return false;
        }
        for (int r = 0; r < nreg; r++) i0[r] = i1[r] = r;
    }
    int fi = 1, fk = 1;
    if (opt.maxVoxels > 0 && (size_t)s.cols * s.rows * nreg > opt.maxVoxels)
        choose_block_factors(s.cols, s.rows, nreg, std::min(s.pixelSpacingCol, s.pixelSpacingRow), s.sliceSpacing,
                             opt.maxVoxels, fi, fk);
    R.blockInPlane = fi;
    R.blockSlice = fk;
    const int nx = (s.cols + fi - 1) / fi, ny = (s.rows + fi - 1) / fi, nz = (nreg + fk - 1) / fk;
    vol.resize(nx, ny, nz, 0.f);
    Mat4 A = s.ijk2lps;
    if (fi > 1 || fk > 1) {
        Vec3 c0 = A.col(0), c1 = A.col(1), c2 = A.col(2);
        Vec3 o = A.apply(Vec3(0.5 * (fi - 1), 0.5 * (fi - 1), 0.5 * (fk - 1)));
        A.setCol(0, c0 * (double)fi);
        A.setCol(1, c1 * (double)fi);
        A.setCol(2, c2 * (double)fk);
        A.setCol(3, o);
        char b[160];
        std::snprintf(b, sizeof b, "volume block-averaged %dx%dx%d (from %dx%dx%d) to stay below %zu voxels", fi, fi, fk,
                      s.cols, s.rows, nreg, opt.maxVoxels);
        R.warnings.push_back(b);
    }
    vol.ijk2lps = A;
    if (opt.wantPadMask) {
        R.padMask.resize(nx, ny, nz, 0);
        R.padMask.ijk2lps = A;
    }
    Decoder D(s, opt.applyPadding);
    std::mutex em;
    std::string firstErr;
    const size_t plane = (size_t)s.rows * s.cols, oplane = (size_t)nx * ny;
    pool->parallel_for(
        0, nz,
        [&](int64_t kz) {
            {
                std::lock_guard<std::mutex> l(em);
                if (!firstErr.empty()) return;
            }
            int r0 = (int)kz * fk, r1 = std::min(nreg, r0 + fk);
            std::set<int> need;
            for (int r = r0; r < r1; r++) {
                need.insert(i0[r]);
                if (wt[r] > 0) need.insert(i1[r]);
            }
            std::map<int, std::vector<float>> small;  // downsampled source planes
            std::map<int, std::vector<float>> smallPad;
            std::string e;
            std::vector<float> full;
            std::vector<uint8_t> pm;
            for (int k : need) {
                if (!D.values(k, full, opt.wantPadMask ? &pm : nullptr, e)) {
                    std::lock_guard<std::mutex> l(em);
                    if (firstErr.empty()) firstErr = e.empty() ? "decode failed" : e;
                    return;
                }
                if (fi == 1) {
                    small[k] = full;
                    if (opt.wantPadMask) smallPad[k].assign(pm.begin(), pm.end());
                    continue;
                }
                std::vector<float>& sp = small[k];
                sp.assign(oplane, 0.f);
                std::vector<float>* pp = nullptr;
                if (opt.wantPadMask) { pp = &smallPad[k]; pp->assign(oplane, 0.f); }
                for (int y = 0; y < ny; y++)
                    for (int x = 0; x < nx; x++) {
                        double acc = 0, pacc = 0;
                        int cnt = 0;
                        for (int yy = y * fi; yy < std::min(s.rows, y * fi + fi); yy++)
                            for (int xx = x * fi; xx < std::min(s.cols, x * fi + fi); xx++) {
                                size_t q = (size_t)yy * s.cols + xx;
                                acc += full[q];
                                if (pp) pacc += pm[q];
                                cnt++;
                            }
                        sp[(size_t)y * nx + x] = (float)(acc / cnt);
                        if (pp) (*pp)[(size_t)y * nx + x] = (float)(pacc / cnt);
                    }
            }
            (void)plane;
            float* out = vol.data.data() + (size_t)kz * oplane;
            int nr = r1 - r0;
            if (nr == 1 && wt[r0] == 0) {
                const std::vector<float>& a = small[i0[r0]];
                std::copy(a.begin(), a.end(), out);
            } else {
                std::vector<double> acc(oplane, 0.0);
                for (int r = r0; r < r1; r++) {
                    const std::vector<float>& a = small[i0[r]];
                    if (wt[r] > 0) {
                        const std::vector<float>& b = small[i1[r]];
                        double w = wt[r];
                        for (size_t q = 0; q < oplane; q++) acc[q] += (1 - w) * a[q] + w * b[q];
                    } else {
                        for (size_t q = 0; q < oplane; q++) acc[q] += a[q];
                    }
                }
                for (size_t q = 0; q < oplane; q++) out[q] = (float)(acc[q] / nr);
            }
            if (opt.wantPadMask) {
                uint8_t* mo = R.padMask.data.data() + (size_t)kz * oplane;
                for (size_t q = 0; q < oplane; q++) {
                    double f = 0;
                    for (int r = r0; r < r1; r++) {
                        auto conv = [&](int k) -> double { return smallPad[k][q]; };
                        f += wt[r] > 0 ? (1 - wt[r]) * conv(i0[r]) + wt[r] * conv(i1[r]) : conv(i0[r]);
                    }
                    mo[q] = (f / nr) > 0.5 ? 1 : 0;
                }
            }
        },
        1);
    if (!firstErr.empty()) {
        if (err) *err = firstErr;
        return false;
    }
    R.padVoxels = D.padCount.load();
    for (const auto& w : D.warns) R.warnings.push_back(w);
    if (R.resampled) {
        char b[160];
        std::snprintf(b, sizeof b, "irregular spacing: %d source slices resampled to %d slices at %.3f mm", nsrc, nreg,
                      s.sliceSpacing);
        R.warnings.push_back(b);
    }
    return true;
}

}  // namespace dicom
