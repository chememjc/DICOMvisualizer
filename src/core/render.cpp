// render.cpp - CPU multiplanar reformatting, windowing, label overlay, PNG output.
// See render.h for the display conventions.
#include "render.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

#include "cpu_affinity.h"

#ifdef DV_HAVE_PNG
#include <png.h>
#else
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb/stb_image_write.h"
#endif
#include <zlib.h>

namespace dicom {

static const float kNaN = std::numeric_limits<float>::quiet_NaN();

// ------------------------------------------------------------------ planes
Plane plane_axial(const Vec3& c, double w, double h, double pixel) {
    Plane p;
    p.center = c; p.u = Vec3(1, 0, 0); p.v = Vec3(0, 1, 0);
    p.width = w; p.height = h; p.pixel = pixel;
    return p;
}
Plane plane_sagittal(const Vec3& c, double w, double h, double pixel) {
    Plane p;
    p.center = c; p.u = Vec3(0, 1, 0); p.v = Vec3(0, 0, -1);
    p.width = w; p.height = h; p.pixel = pixel;
    return p;
}
Plane plane_coronal(const Vec3& c, double w, double h, double pixel) {
    Plane p;
    p.center = c; p.u = Vec3(1, 0, 0); p.v = Vec3(0, 0, -1);
    p.width = w; p.height = h; p.pixel = pixel;
    return p;
}

Plane plane_oblique(const Vec3& c, const Vec3& normal, const Vec3& upHint, double w, double h,
                    double pixel) {
    Vec3 n = normal.normalized();
    Vec3 up = upHint;
    auto proj = [&](const Vec3& hint) { return hint - n * hint.dot(n); };
    Vec3 up2 = proj(up);
    if (up2.norm() < 1e-6) {
        up2 = proj(Vec3(0, 0, 1));
        if (up2.norm() < 1e-6) up2 = proj(Vec3(0, -1, 0));  // axial: anterior up
    }
    up2 = up2.normalized();
    Plane p;
    p.center = c;
    p.v = -up2;
    p.u = p.v.cross(n).normalized();  // u x v = n
    p.width = w; p.height = h; p.pixel = pixel;
    return p;
}

Plane plane_oblique_radiological(const Vec3& c, const Vec3& normal, const Vec3& upHint, double w,
                                 double h, double pixel) {
    Vec3 n = normal.normalized();
    double ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
    double sign = 1;
    if (ax >= ay && ax >= az) sign = n.x > 0 ? -1 : 1;
    else if (ay >= az) sign = n.y >= 0 ? 1 : -1;
    else sign = n.z >= 0 ? 1 : -1;
    n = n * sign;
    Vec3 up = upHint;
    if (up.norm() < 1e-9) {
        if (az >= 0.9) up = Vec3(0, -1, 0);
        else up = Vec3(0, 0, 1);
    }
    return plane_oblique(c, n, up, w, h, pixel);
}

Plane plane_three_points(const Vec3& a, const Vec3& b, const Vec3& c, double w, double h,
                         double pixel) {
    Vec3 n = (b - a).cross(c - a);
    Vec3 ctr = (a + b + c) / 3.0;
    return plane_oblique_radiological(ctr, n, Vec3(), w, h, pixel);
}

Vec3 plane_normal(const Plane& p) { return p.u.cross(p.v).normalized(); }

void plane_dims(const Plane& p, int& w, int& h) {
    w = std::max(1, (int)std::lround(p.width / p.pixel));
    h = std::max(1, (int)std::lround(p.height / p.pixel));
}

Vec3 plane_pixel_to_world(const Plane& p, int w, int h, double x, double y) {
    return p.center + p.u * ((x - w * 0.5) * p.pixel) + p.v * ((y - h * 0.5) * p.pixel);
}

void plane_world_to_pixel(const Plane& p, int w, int h, const Vec3& q, double& x, double& y) {
    Vec3 d = q - p.center;
    x = d.dot(p.u) / p.pixel + w * 0.5;
    y = d.dot(p.v) / p.pixel + h * 0.5;
}

Plane plane_native_slice(const VolumeF& vol, int k) {
    Vec3 sp = vol.spacing();
    Plane p;
    p.center = vol.indexToWorld(Vec3(vol.nx * 0.5 - 0.5, vol.ny * 0.5 - 0.5, k));
    p.u = vol.ijk2lps.col(0).normalized();
    p.v = vol.ijk2lps.col(1).normalized();
    p.pixel = std::min(sp.x, sp.y);
    p.width = vol.nx * sp.x;
    p.height = vol.ny * sp.y;
    return p;
}

void fit_plane_to_volume(const Volume<float>& vol, Plane& p) {
    double umin = 1e30, umax = -1e30, vmin = 1e30, vmax = -1e30;
    for (int c = 0; c < 8; c++) {
        Vec3 ijk((c & 1) ? vol.nx - 0.5 : -0.5, (c & 2) ? vol.ny - 0.5 : -0.5,
                 (c & 4) ? vol.nz - 0.5 : -0.5);
        Vec3 d = vol.indexToWorld(ijk) - p.center;
        double a = d.dot(p.u), b = d.dot(p.v);
        umin = std::min(umin, a); umax = std::max(umax, a);
        vmin = std::min(vmin, b); vmax = std::max(vmax, b);
    }
    p.center = p.center + p.u * ((umin + umax) * 0.5) + p.v * ((vmin + vmax) * 0.5);
    p.width = umax - umin;
    p.height = vmax - vmin;
}

std::string direction_letters(const Vec3& d0) {
    Vec3 d = d0.normalized();
    struct C { double v; char pos, neg; };
    C comps[3] = {{d.x, 'L', 'R'}, {d.y, 'P', 'A'}, {d.z, 'S', 'I'}};
    int order[3] = {0, 1, 2};
    std::sort(order, order + 3, [&](int a, int b) { return std::fabs(comps[a].v) > std::fabs(comps[b].v); });
    std::string r;
    for (int k = 0; k < 3; k++) {
        const C& c = comps[order[k]];
        if (k == 0 || std::fabs(c.v) > 0.35) r += c.v >= 0 ? c.pos : c.neg;
    }
    return r;
}

// ------------------------------------------------------------------ sampling
namespace {

struct Sampler {
    const float* d;
    int nx, ny, nz;
    Mat4 inv;
    Interp it;

    Sampler(const VolumeF& v, Interp i) : d(v.data.data()), nx(v.nx), ny(v.ny), nz(v.nz), inv(v.lps2ijk()), it(i) {}

    static void cubicW(double t, double w[4]) {
        double t2 = t * t, t3 = t2 * t;
        w[0] = -0.5 * t3 + t2 - 0.5 * t;
        w[1] = 1.5 * t3 - 2.5 * t2 + 1.0;
        w[2] = -1.5 * t3 + 2.0 * t2 + 0.5 * t;
        w[3] = 0.5 * t3 - 0.5 * t2;
    }
    inline int cl(int v, int n) const { return v < 0 ? 0 : (v >= n ? n - 1 : v); }
    inline float at(int x, int y, int z) const { return d[((size_t)cl(z, nz) * ny + cl(y, ny)) * nx + cl(x, nx)]; }

    float value(const Vec3& w) const {
        Vec3 q = inv.apply(w);
        if (!(q.x >= -0.5 && q.x <= nx - 0.5 && q.y >= -0.5 && q.y <= ny - 0.5 && q.z >= -0.5 &&
              q.z <= nz - 0.5))
            return kNaN;
        if (it == NEAREST) return at((int)std::floor(q.x + 0.5), (int)std::floor(q.y + 0.5), (int)std::floor(q.z + 0.5));
        double fx = std::floor(q.x), fy = std::floor(q.y), fz = std::floor(q.z);
        int x0 = (int)fx, y0 = (int)fy, z0 = (int)fz;
        double tx = q.x - fx, ty = q.y - fy, tz = q.z - fz;
        if (it == LINEAR) {
            double c00 = at(x0, y0, z0) * (1 - tx) + at(x0 + 1, y0, z0) * tx;
            double c10 = at(x0, y0 + 1, z0) * (1 - tx) + at(x0 + 1, y0 + 1, z0) * tx;
            double c01 = at(x0, y0, z0 + 1) * (1 - tx) + at(x0 + 1, y0, z0 + 1) * tx;
            double c11 = at(x0, y0 + 1, z0 + 1) * (1 - tx) + at(x0 + 1, y0 + 1, z0 + 1) * tx;
            double c0 = c00 * (1 - ty) + c10 * ty, c1 = c01 * (1 - ty) + c11 * ty;
            return (float)(c0 * (1 - tz) + c1 * tz);
        }
        double wx[4], wy[4], wz[4];
        cubicW(tx, wx); cubicW(ty, wy); cubicW(tz, wz);
        double s = 0;
        for (int k = 0; k < 4; k++) {
            double sk = 0;
            for (int j = 0; j < 4; j++) {
                double sj = 0;
                for (int i = 0; i < 4; i++) sj += wx[i] * at(x0 - 1 + i, y0 - 1 + j, z0 - 1 + k);
                sk += wy[j] * sj;
            }
            s += wz[k] * sk;
        }
        return (float)s;
    }
};

}  // namespace

bool sample_plane(const VolumeF& vol, const Plane& p, Interp interp, std::vector<float>& img,
                  int& w, int& h) {
    if (vol.empty() || p.pixel <= 0 || p.width <= 0 || p.height <= 0) return false;
    plane_dims(p, w, h);
    if ((int64_t)w * h > 400000000LL) return false;
    img.assign((size_t)w * h, kNaN);
    Sampler S(vol, interp);
    Vec3 n = plane_normal(p);
    Vec3 sp = vol.spacing();
    double step = 0.5 * std::min(sp.x, std::min(sp.y, sp.z));
    int ns = 1;
    if (p.slab > 0) ns = std::max(1, (int)std::ceil(p.slab / step) + 1);
    double ds = ns > 1 ? p.slab / (ns - 1) : 0;
    int W = w, H = h;
    global_pool().parallel_for(0, H, [&](int64_t r) {
        Vec3 rowc = p.center + p.v * ((r + 0.5 - H * 0.5) * p.pixel);
        for (int c = 0; c < W; c++) {
            Vec3 pt = rowc + p.u * ((c + 0.5 - W * 0.5) * p.pixel);
            float out;
            if (ns == 1) {
                out = S.value(pt);
            } else {
                double acc = 0;
                int cnt = 0;
                float best = kNaN;
                for (int s = 0; s < ns; s++) {
                    float v = S.value(pt + n * (-p.slab * 0.5 + s * ds));
                    if (std::isnan(v)) continue;
                    if (p.slabMode == Plane::MEAN) { acc += v; cnt++; }
                    else if (std::isnan(best)) best = v;
                    else if (p.slabMode == Plane::MIP) best = std::max(best, v);
                    else best = std::min(best, v);
                }
                if (p.slabMode == Plane::MEAN) out = cnt ? (float)(acc / cnt) : kNaN;
                else out = best;
            }
            img[(size_t)r * W + c] = out;
        }
    }, 2);
    return true;
}

bool sample_plane_labels(const LabelVolume& lab, const Plane& p, std::vector<uint8_t>& img,
                         int& w, int& h) {
    if (lab.empty() || p.pixel <= 0 || p.width <= 0 || p.height <= 0) return false;
    plane_dims(p, w, h);
    img.assign((size_t)w * h, 0);
    Mat4 inv = lab.lps2ijk();
    int W = w, H = h;
    global_pool().parallel_for(0, H, [&](int64_t r) {
        Vec3 rowc = p.center + p.v * ((r + 0.5 - H * 0.5) * p.pixel);
        for (int c = 0; c < W; c++) {
            Vec3 q = inv.apply(rowc + p.u * ((c + 0.5 - W * 0.5) * p.pixel));
            int i = (int)std::floor(q.x + 0.5), j = (int)std::floor(q.y + 0.5), k = (int)std::floor(q.z + 0.5);
            if (lab.inside(i, j, k)) img[(size_t)r * W + c] = lab.at(i, j, k);
        }
    }, 2);
    return true;
}

// ------------------------------------------------------------------ curved
bool curved_geometry(const std::vector<Vec3>& path, const Vec3& lateral, double halfWidthMm,
                     double pixel, CurvedGeometry& g) {
    if (path.size() < 2 || pixel <= 0 || halfWidthMm <= 0) return false;
    // dense Catmull-Rom spline through the control points (ends reflected)
    std::vector<Vec3> P;
    P.push_back(path[0] * 2.0 - path[1]);
    for (auto& q : path) P.push_back(q);
    P.push_back(path.back() * 2.0 - path[path.size() - 2]);
    std::vector<Vec3> dense;
    for (size_t i = 1; i + 2 < P.size(); i++) {
        double len = (P[i + 1] - P[i]).norm();
        int steps = std::max(8, (int)std::ceil(len / 0.25));
        for (int s = 0; s < steps; s++) {
            double t = (double)s / steps, t2 = t * t, t3 = t2 * t;
            Vec3 q = (P[i] * 2.0 + (P[i + 1] - P[i - 1]) * t +
                      (P[i - 1] * 2.0 - P[i] * 5.0 + P[i + 1] * 4.0 - P[i + 2]) * t2 +
                      (P[i] * 3.0 - P[i - 1] - P[i + 1] * 3.0 + P[i + 2]) * t3) * 0.5;
            dense.push_back(q);
        }
    }
    dense.push_back(path.back());
    std::vector<double> cum(dense.size(), 0.0);
    for (size_t i = 1; i < dense.size(); i++) cum[i] = cum[i - 1] + (dense[i] - dense[i - 1]).norm();
    double L = cum.back();
    if (L < pixel) return false;
    auto posAt = [&](double s) {
        s = std::max(0.0, std::min(L, s));
        size_t hi = std::upper_bound(cum.begin(), cum.end(), s) - cum.begin();
        if (hi == 0) return dense[0];
        if (hi >= dense.size()) return dense.back();
        double d = cum[hi] - cum[hi - 1];
        double t = d > 0 ? (s - cum[hi - 1]) / d : 0;
        return dense[hi - 1] * (1 - t) + dense[hi] * t;
    };
    g.pixel = pixel;
    g.length = L;
    g.halfWidth = halfWidthMm;
    g.w = std::max(1, (int)std::lround(L / pixel));
    g.h = std::max(1, (int)std::lround(2 * halfWidthMm / pixel));
    g.center.resize(g.w);
    g.tangent.resize(g.w);
    g.lateral.resize(g.w);
    Vec3 prevT = (dense.back() - dense[0]).normalized();
    for (int c = 0; c < g.w; c++) {
        double s = L * 0.5 + (c + 0.5 - g.w * 0.5) * pixel;
        g.center[c] = posAt(s);
        Vec3 t = (posAt(s + 2 * pixel) - posAt(s - 2 * pixel));
        if (t.norm() < 1e-9) t = prevT;
        t = t.normalized();
        prevT = t;
        g.tangent[c] = t;
        Vec3 l = lateral - t * lateral.dot(t);
        if (l.norm() < 1e-6) return false;
        g.lateral[c] = l.normalized();
    }
    return true;
}

bool sample_curved_geom(const VolumeF& vol, const CurvedGeometry& g, Interp interp,
                        std::vector<float>& img) {
    if (vol.empty() || g.w <= 0 || g.h <= 0) return false;
    img.assign((size_t)g.w * g.h, kNaN);
    Sampler S(vol, interp);
    global_pool().parallel_for(0, g.h, [&](int64_t r) {
        double off = (r + 0.5 - g.h * 0.5) * g.pixel;
        for (int c = 0; c < g.w; c++) img[(size_t)r * g.w + c] = S.value(g.center[c] + g.lateral[c] * off);
    }, 2);
    return true;
}

bool sample_curved_labels(const LabelVolume& lab, const CurvedGeometry& g, std::vector<uint8_t>& img) {
    if (lab.empty() || g.w <= 0 || g.h <= 0) return false;
    img.assign((size_t)g.w * g.h, 0);
    Mat4 inv = lab.lps2ijk();
    global_pool().parallel_for(0, g.h, [&](int64_t r) {
        double off = (r + 0.5 - g.h * 0.5) * g.pixel;
        for (int c = 0; c < g.w; c++) {
            Vec3 q = inv.apply(g.center[c] + g.lateral[c] * off);
            int i = (int)std::floor(q.x + 0.5), j = (int)std::floor(q.y + 0.5), k = (int)std::floor(q.z + 0.5);
            if (lab.inside(i, j, k)) img[(size_t)r * g.w + c] = lab.at(i, j, k);
        }
    }, 2);
    return true;
}

bool sample_curved(const VolumeF& vol, const std::vector<Vec3>& path, const Vec3& lateral,
                   double halfWidthMm, double pixel, Interp interp, std::vector<float>& img,
                   int& w, int& h) {
    CurvedGeometry g;
    if (!curved_geometry(path, lateral, halfWidthMm, pixel, g)) return false;
    w = g.w;
    h = g.h;
    return sample_curved_geom(vol, g, interp, img);
}

// ------------------------------------------------------------------ windowing
void window_to_rgb(const std::vector<float>& img, int w, int h, double center, double width,
                   RGBImage& out) {
    out.w = w;
    out.h = h;
    out.rgb.assign((size_t)w * h * 3, 0);
    double lo = center - width * 0.5;
    double inv = width > 0 ? 255.0 / width : 255.0;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        float v = img[i];
        uint8_t g = 0;
        if (!std::isnan(v)) {
            double t = (v - lo) * inv;
            g = (uint8_t)(t <= 0 ? 0 : (t >= 255 ? 255 : (int)(t + 0.5)));
        }
        out.rgb[i * 3] = out.rgb[i * 3 + 1] = out.rgb[i * 3 + 2] = g;
    }
}

void auto_window(const std::vector<float>& img, double pLo, double pHi, double& center,
                 double& width) {
    std::vector<float> v;
    size_t stride = std::max<size_t>(1, img.size() / 4000000);
    v.reserve(img.size() / stride + 1);
    for (size_t i = 0; i < img.size(); i += stride)
        if (std::isfinite(img[i])) v.push_back(img[i]);
    if (v.empty()) { center = 0; width = 1; return; }
    auto pct = [&](double p) {
        p = std::max(0.0, std::min(100.0, p));
        size_t k = (size_t)std::llround(p / 100.0 * (v.size() - 1));
        std::nth_element(v.begin(), v.begin() + k, v.end());
        return (double)v[k];
    };
    double lo = pct(pLo), hi = pct(pHi);
    if (hi <= lo) hi = lo + 1;
    center = 0.5 * (lo + hi);
    width = hi - lo;
}

// ------------------------------------------------------------------ overlay
void overlay_labels(RGBImage& img, const std::vector<uint8_t>& lab, const TissueConfig& cfg,
                    float alpha, bool outlinesOnly) {
    const TissueClass* tab[256];
    for (int i = 0; i < 256; i++) tab[i] = nullptr;
    for (auto& c : cfg.classes)
        if (c.id >= 0 && c.id < 256 && c.visible) tab[c.id] = &c;
    int w = img.w, h = img.h;
    if (lab.size() < (size_t)w * h) return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t l = lab[(size_t)y * w + x];
            const TissueClass* c = tab[l];
            if (l == 0 || !c) continue;
            float a;
            if (outlinesOnly) {
                bool edge = x == 0 || y == 0 || x == w - 1 || y == h - 1 || lab[(size_t)y * w + x - 1] != l ||
                            lab[(size_t)y * w + x + 1] != l || lab[(size_t)(y - 1) * w + x] != l ||
                            lab[(size_t)(y + 1) * w + x] != l;
                if (!edge) continue;
                a = c->opacity * std::min(1.0f, alpha + 0.5f);
            } else {
                a = c->opacity * alpha;
            }
            a = std::max(0.0f, std::min(1.0f, a));
            uint8_t* px = &img.rgb[((size_t)y * w + x) * 3];
            for (int k = 0; k < 3; k++) px[k] = (uint8_t)std::lround(px[k] * (1 - a) + c->color[k] * a);
        }
}

// ------------------------------------------------------------------ bitmap font
namespace {
struct Glyph { char ch; uint8_t r[7]; };
const Glyph kFont[] = {
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}}, {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}}, {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}}, {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}}, {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}}, {',', {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}},
    {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}}, {';', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}}, {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
    {'_', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F}}, {'/', {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}},
    {'\\', {0x10, 0x10, 0x08, 0x04, 0x02, 0x01, 0x01}}, {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
    {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}}, {'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
    {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}}, {'*', {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00}},
    {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}}, {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
    {'<', {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02}}, {'>', {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08}},
    {'[', {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}}, {']', {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}},
    {'\'', {0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}}, {'"', {0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {'#', {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}}, {'^', {0x04, 0x0A, 0x11, 0x00, 0x00, 0x00, 0x00}},
    {'@', {0x0E, 0x11, 0x17, 0x15, 0x17, 0x10, 0x0E}}, {'&', {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}},
    {'$', {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04}}, {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'~', {0x00, 0x00, 0x08, 0x15, 0x02, 0x00, 0x00}}, {'`', {0x08, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {'{', {0x02, 0x04, 0x04, 0x08, 0x04, 0x04, 0x02}}, {'}', {0x08, 0x04, 0x04, 0x02, 0x04, 0x04, 0x08}},
};
const Glyph* find_glyph(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    for (const Glyph& g : kFont)
        if (g.ch == c) return &g;
    return nullptr;
}
}  // namespace

int text_width(const std::string& s, int scale) { return s.empty() ? 0 : (int)s.size() * 6 * scale - scale; }
int text_height(int scale) { return 7 * scale; }

static void put_px(RGBImage& img, int x, int y, const uint8_t c[3]) {
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return;
    uint8_t* p = &img.rgb[((size_t)y * img.w + x) * 3];
    p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
}

void draw_text(RGBImage& img, int x, int y, const std::string& s, int scale, const uint8_t color[3],
               bool outline) {
    if (scale < 1) scale = 1;
    static const uint8_t black[3] = {0, 0, 0};
    static const uint8_t box[7] = {0x1F, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1F};
    for (int pass = outline ? 0 : 1; pass < 2; pass++) {
        int cx = x;
        for (char ch : s) {
            const Glyph* g = find_glyph(ch);
            const uint8_t* rows = g ? g->r : (ch == ' ' ? nullptr : box);
            if (rows) {
                for (int r = 0; r < 7; r++)
                    for (int c = 0; c < 5; c++) {
                        if (!((rows[r] >> (4 - c)) & 1)) continue;
                        for (int dy = 0; dy < scale; dy++)
                            for (int dx = 0; dx < scale; dx++) {
                                int px = cx + c * scale + dx, py = y + r * scale + dy;
                                if (pass == 0) {
                                    for (int oy = -1; oy <= 1; oy++)
                                        for (int ox = -1; ox <= 1; ox++) put_px(img, px + ox, py + oy, black);
                                } else {
                                    put_px(img, px, py, color);
                                }
                            }
                    }
            }
            cx += 6 * scale;
        }
    }
}

void fill_rect(RGBImage& img, int x0, int y0, int x1, int y1, const uint8_t color[3], float alpha) {
    for (int y = std::max(0, y0); y < std::min(img.h, y1); y++)
        for (int x = std::max(0, x0); x < std::min(img.w, x1); x++) {
            uint8_t* p = &img.rgb[((size_t)y * img.w + x) * 3];
            for (int k = 0; k < 3; k++) p[k] = (uint8_t)std::lround(p[k] * (1 - alpha) + color[k] * alpha);
        }
}

void blit(RGBImage& dst, const RGBImage& src, int x0, int y0) {
    for (int y = 0; y < src.h; y++) {
        int dy = y0 + y;
        if (dy < 0 || dy >= dst.h) continue;
        for (int x = 0; x < src.w; x++) {
            int dx = x0 + x;
            if (dx < 0 || dx >= dst.w) continue;
            std::memcpy(&dst.rgb[((size_t)dy * dst.w + dx) * 3], &src.rgb[((size_t)y * src.w + x) * 3], 3);
        }
    }
}

RGBImage rescale_rgb(const RGBImage& in, int outW, int outH, bool nearest) {
    RGBImage out;
    out.w = std::max(1, outW);
    out.h = std::max(1, outH);
    out.rgb.assign((size_t)out.w * out.h * 3, 0);
    if (in.w == 0 || in.h == 0) return out;
    double sx = (double)in.w / out.w, sy = (double)in.h / out.h;
    bool down = sx > 1.0 || sy > 1.0;
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++) {
            uint8_t* o = &out.rgb[((size_t)y * out.w + x) * 3];
            if (nearest && !down) {
                int ix = std::min(in.w - 1, (int)((x + 0.5) * sx)), iy = std::min(in.h - 1, (int)((y + 0.5) * sy));
                std::memcpy(o, &in.rgb[((size_t)iy * in.w + ix) * 3], 3);
            } else if (down) {
                double x0 = x * sx, x1 = (x + 1) * sx, y0 = y * sy, y1 = (y + 1) * sy;
                double acc[3] = {0, 0, 0}, wsum = 0;
                for (int iy = (int)y0; iy < std::min(in.h, (int)std::ceil(y1)); iy++) {
                    double wy = std::min<double>(y1, iy + 1) - std::max<double>(y0, iy);
                    for (int ix = (int)x0; ix < std::min(in.w, (int)std::ceil(x1)); ix++) {
                        double wgt = wy * (std::min<double>(x1, ix + 1) - std::max<double>(x0, ix));
                        const uint8_t* p = &in.rgb[((size_t)iy * in.w + ix) * 3];
                        for (int k = 0; k < 3; k++) acc[k] += wgt * p[k];
                        wsum += wgt;
                    }
                }
                for (int k = 0; k < 3; k++) o[k] = (uint8_t)std::lround(wsum > 0 ? acc[k] / wsum : 0);
            } else {
                double fx = (x + 0.5) * sx - 0.5, fy = (y + 0.5) * sy - 0.5;
                int ix = (int)std::floor(fx), iy = (int)std::floor(fy);
                double tx = fx - ix, ty = fy - iy;
                auto px = [&](int a, int b, int k) {
                    a = std::max(0, std::min(in.w - 1, a));
                    b = std::max(0, std::min(in.h - 1, b));
                    return (double)in.rgb[((size_t)b * in.w + a) * 3 + k];
                };
                for (int k = 0; k < 3; k++) {
                    double v = (px(ix, iy, k) * (1 - tx) + px(ix + 1, iy, k) * tx) * (1 - ty) +
                               (px(ix, iy + 1, k) * (1 - tx) + px(ix + 1, iy + 1, k) * tx) * ty;
                    o[k] = (uint8_t)std::lround(v);
                }
            }
        }
    return out;
}

// ------------------------------------------------------------------ PNG
static bool png_err(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
}

#ifndef DV_HAVE_PNG
// Minimal zlib based PNG writer (16-bit gray when libpng is not available).
static void put_be32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(v >> 24); b.push_back((v >> 16) & 255); b.push_back((v >> 8) & 255); b.push_back(v & 255);
}
static void png_chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    put_be32(out, (uint32_t)data.size());
    std::vector<uint8_t> td(type, type + 4);
    td.insert(td.end(), data.begin(), data.end());
    out.insert(out.end(), td.begin(), td.end());
    uLong crc = crc32(0L, Z_NULL, 0);
    crc = crc32(crc, td.data(), (uInt)td.size());
    put_be32(out, (uint32_t)crc);
}
static bool write_png_zlib(const std::string& path, const std::vector<uint8_t>& raw, int w, int h,
                           int bitDepth, int colorType, int bpp, std::string* err) {
    std::vector<uint8_t> filt;
    size_t rb = (size_t)w * bpp;
    filt.reserve((rb + 1) * h);
    for (int y = 0; y < h; y++) {
        filt.push_back(0);
        filt.insert(filt.end(), raw.begin() + y * rb, raw.begin() + (y + 1) * rb);
    }
    uLongf cl = compressBound((uLong)filt.size());
    std::vector<uint8_t> comp(cl);
    if (compress2(comp.data(), &cl, filt.data(), (uLong)filt.size(), 6) != Z_OK) return png_err(err, "zlib compress failed");
    comp.resize(cl);
    std::vector<uint8_t> out = {137, 80, 78, 71, 13, 10, 26, 10};
    std::vector<uint8_t> ihdr;
    put_be32(ihdr, (uint32_t)w);
    put_be32(ihdr, (uint32_t)h);
    ihdr.push_back((uint8_t)bitDepth); ihdr.push_back((uint8_t)colorType);
    ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    png_chunk(out, "IHDR", ihdr);
    png_chunk(out, "IDAT", comp);
    png_chunk(out, "IEND", {});
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return png_err(err, "cannot open " + path);
    bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok || png_err(err, "short write " + path);
}
#endif

bool write_png(const std::string& path, const RGBImage& img, std::string* err) {
    if (img.w <= 0 || img.h <= 0 || img.rgb.size() < (size_t)img.w * img.h * 3) return png_err(err, "empty image");
#ifdef DV_HAVE_PNG
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return png_err(err, "cannot open " + path);
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    if (!png || !info) { std::fclose(f); return png_err(err, "libpng init failed"); }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        std::fclose(f);
        return png_err(err, "libpng error writing " + path);
    }
    png_init_io(png, f);
    png_set_IHDR(png, info, (png_uint_32)img.w, (png_uint_32)img.h, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    for (int y = 0; y < img.h; y++) png_write_row(png, (png_const_bytep)&img.rgb[(size_t)y * img.w * 3]);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    std::fclose(f);
    return true;
#else
    if (!stbi_write_png(path.c_str(), img.w, img.h, 3, img.rgb.data(), img.w * 3)) return png_err(err, "stb png write failed: " + path);
    return true;
#endif
}

bool write_png_gray16(const std::string& path, const std::vector<uint16_t>& px, int w, int h,
                      std::string* err) {
    if (w <= 0 || h <= 0 || px.size() < (size_t)w * h) return png_err(err, "empty image");
    std::vector<uint8_t> raw((size_t)w * h * 2);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        raw[2 * i] = (uint8_t)(px[i] >> 8);
        raw[2 * i + 1] = (uint8_t)(px[i] & 255);
    }
#ifdef DV_HAVE_PNG
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return png_err(err, "cannot open " + path);
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    if (!png || !info) { std::fclose(f); return png_err(err, "libpng init failed"); }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        std::fclose(f);
        return png_err(err, "libpng error writing " + path);
    }
    png_init_io(png, f);
    png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 16, PNG_COLOR_TYPE_GRAY, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    for (int y = 0; y < h; y++) png_write_row(png, (png_const_bytep)&raw[(size_t)y * w * 2]);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    std::fclose(f);
    return true;
#else
    return write_png_zlib(path, raw, w, h, 16, 0, 2, err);
#endif
}

bool read_png_header(const std::string& path, int& w, int& h, int& bitDepth, int& colorType) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t b[33];
    size_t n = std::fread(b, 1, 33, f);
    std::fclose(f);
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (n < 29 || std::memcmp(b, sig, 8) != 0 || std::memcmp(b + 12, "IHDR", 4) != 0) return false;
    w = (int)((b[16] << 24) | (b[17] << 16) | (b[18] << 8) | b[19]);
    h = (int)((b[20] << 24) | (b[21] << 16) | (b[22] << 8) | b[23]);
    bitDepth = b[24];
    colorType = b[25];
    return true;
}

}  // namespace dicom
