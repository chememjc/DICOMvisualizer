// volume_render.cpp - CPU volume ray caster and transfer functions (see volume_render.h).
#include "volume_render.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <limits>
#include <cmath>
#include <cstring>
#include <thread>

namespace dicom {

const char* vr_mode_name(VRMode m) {
    switch (m) {
    case VRMode::Intensity: return "intensity";
    case VRMode::Label: return "label";
    case VRMode::MIP: return "mip";
    }
    return "?";
}

// ------------------------------------------------------------------ TF evaluation
void TransferFunction::evalColor(double v, float rgb[3]) const {
    const IntensityTF& t = intensity;
    double w = std::max(1e-12, t.windowWidth);
    double x = (v - (t.windowCenter - 0.5 * w)) / w;
    x = std::max(0.0, std::min(1.0, x));
    if (t.colors.empty()) {
        rgb[0] = rgb[1] = rgb[2] = (float)x;
        return;
    }
    const auto& C = t.colors;
    if (x <= C.front().pos) {
        for (int k = 0; k < 3; k++) rgb[k] = C.front().rgb[k] / 255.f;
        return;
    }
    if (x >= C.back().pos) {
        for (int k = 0; k < 3; k++) rgb[k] = C.back().rgb[k] / 255.f;
        return;
    }
    for (size_t i = 1; i < C.size(); i++) {
        if (x <= C[i].pos) {
            double span = C[i].pos - C[i - 1].pos;
            double f = span > 0 ? (x - C[i - 1].pos) / span : 1.0;
            for (int k = 0; k < 3; k++) rgb[k] = (float)((C[i - 1].rgb[k] * (1 - f) + C[i].rgb[k] * f) / 255.0);
            return;
        }
    }
    for (int k = 0; k < 3; k++) rgb[k] = C.back().rgb[k] / 255.f;
}

void TransferFunction::evalIntensity(double v, float rgba[4]) const {
    evalColor(v, rgba);
    const IntensityTF& t = intensity;
    double a;
    if (t.opacityHi <= t.opacityLo) a = v >= t.opacityLo ? 1.0 : 0.0;
    else a = (v - t.opacityLo) / (t.opacityHi - t.opacityLo);
    a = std::max(0.0, std::min(1.0, a)) * t.opacityMax;
    rgba[3] = (float)std::max(0.0, std::min(1.0, a));
}

// ------------------------------------------------------------------ JSON
static Json color_json(const uint8_t* c, int n) {
    Json a = Json::array();
    for (int k = 0; k < n; k++) a.push((int)c[k]);
    return a;
}

Json tf_to_json(const TransferFunction& tf) {
    Json j = Json::object();
    j.set("name", tf.name);
    j.set("mode", vr_mode_name(tf.mode));
    Json it = Json::object();
    it.set("windowCenter", tf.intensity.windowCenter);
    it.set("windowWidth", tf.intensity.windowWidth);
    it.set("relative", tf.intensity.relative);
    it.set("opacityLo", tf.intensity.opacityLo);
    it.set("opacityHi", tf.intensity.opacityHi);
    it.set("opacityMax", (double)tf.intensity.opacityMax);
    Json cs = Json::array();
    for (auto& c : tf.intensity.colors) {
        Json s = Json::array();
        s.push((double)c.pos);
        for (int k = 0; k < 3; k++) s.push((int)c.rgb[k]);
        cs.push(s);
    }
    it.set("colors", cs);
    j.set("intensity", it);
    Json ls = Json::array();
    for (auto& l : tf.labels) {
        Json e = Json::object();
        e.set("label", l.label);
        e.set("color", color_json(l.rgba, 4));
        e.set("visible", l.visible);
        ls.push(e);
    }
    j.set("labels", ls);
    j.set("labelOpacityScale", (double)tf.labelOpacityScale);
    j.set("opacityUnitMm", (double)tf.opacityUnitMm);
    Json sh = Json::object();
    sh.set("enabled", tf.shading);
    sh.set("ambient", (double)tf.ambient);
    sh.set("diffuse", (double)tf.diffuse);
    sh.set("specular", (double)tf.specular);
    sh.set("shininess", (double)tf.shininess);
    sh.set("gradient", tf.gradient == VRGradient::Scalar ? "scalar" : "label");
    j.set("shading", sh);
    return j;
}

static bool jfail(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
}

static bool read_color(const Json& a, uint8_t* out, int n) {
    if (!a.isArray() || (int)a.size() < n) return false;
    for (int k = 0; k < n; k++) out[k] = (uint8_t)std::max(0, std::min(255, a.at(k).asInt(0)));
    return true;
}

bool tf_from_json(const Json& j, TransferFunction& tf, std::string* err) {
    if (!j.isObject()) return jfail(err, "transfer function: not a JSON object");
    TransferFunction t;
    t.name = j.get("name").asString(t.name);
    std::string mode = j.get("mode").asString("intensity");
    if (mode == "intensity") t.mode = VRMode::Intensity;
    else if (mode == "label") t.mode = VRMode::Label;
    else if (mode == "mip") t.mode = VRMode::MIP;
    else return jfail(err, "transfer function: unknown mode '" + mode + "'");
    const Json& it = j.get("intensity");
    if (it.isObject()) {
        t.intensity.windowCenter = it.get("windowCenter").asNumber(t.intensity.windowCenter);
        t.intensity.windowWidth = it.get("windowWidth").asNumber(t.intensity.windowWidth);
        t.intensity.relative = it.get("relative").asBool(t.intensity.relative);
        t.intensity.opacityLo = it.get("opacityLo").asNumber(t.intensity.opacityLo);
        t.intensity.opacityHi = it.get("opacityHi").asNumber(t.intensity.opacityHi);
        t.intensity.opacityMax = (float)it.get("opacityMax").asNumber(t.intensity.opacityMax);
        const Json& cs = it.get("colors");
        if (cs.isArray()) {
            for (size_t i = 0; i < cs.size(); i++) {
                const Json& s = cs.at(i);
                if (!s.isArray() || s.size() < 4) return jfail(err, "transfer function: colour stop needs [pos, r, g, b]");
                ColorStop c;
                c.pos = (float)s.at(0).asNumber(0);
                for (int k = 0; k < 3; k++) c.rgb[k] = (uint8_t)std::max(0, std::min(255, s.at(k + 1).asInt(0)));
                t.intensity.colors.push_back(c);
            }
            std::stable_sort(t.intensity.colors.begin(), t.intensity.colors.end(),
                             [](const ColorStop& a, const ColorStop& b) { return a.pos < b.pos; });
        }
    }
    const Json& ls = j.get("labels");
    if (ls.isArray()) {
        for (size_t i = 0; i < ls.size(); i++) {
            const Json& e = ls.at(i);
            LabelTF l;
            l.label = e.get("label").asInt(0);
            if (l.label < 0 || l.label > 255) return jfail(err, "transfer function: label out of range 0..255");
            if (e.has("color") && !read_color(e.get("color"), l.rgba, 4)) return jfail(err, "transfer function: label colour needs 4 values");
            l.visible = e.get("visible").asBool(true);
            t.labels.push_back(l);
        }
    }
    t.labelOpacityScale = (float)j.get("labelOpacityScale").asNumber(t.labelOpacityScale);
    t.opacityUnitMm = (float)j.get("opacityUnitMm").asNumber(t.opacityUnitMm);
    if (!(t.opacityUnitMm > 0)) return jfail(err, "transfer function: opacityUnitMm must be > 0");
    const Json& sh = j.get("shading");
    if (sh.isObject()) {
        t.shading = sh.get("enabled").asBool(t.shading);
        t.ambient = (float)sh.get("ambient").asNumber(t.ambient);
        t.diffuse = (float)sh.get("diffuse").asNumber(t.diffuse);
        t.specular = (float)sh.get("specular").asNumber(t.specular);
        t.shininess = (float)sh.get("shininess").asNumber(t.shininess);
        std::string g = sh.get("gradient").asString("scalar");
        if (g == "scalar") t.gradient = VRGradient::Scalar;
        else if (g == "label") t.gradient = VRGradient::LabelOpacity;
        else return jfail(err, "transfer function: unknown gradient source '" + g + "'");
    } else if (sh.isBool()) {
        t.shading = sh.asBool(true);
    }
    tf = t;
    return true;
}

// ------------------------------------------------------------------ presets
std::vector<std::string> tf_preset_names() {
    return {"ct_bone", "ct_soft_tissue", "ct_skin", "ct_mip", "mr_generic", "mr_mip", "label"};
}

static ColorStop stop(float p, int r, int g, int b) {
    ColorStop c;
    c.pos = p;
    c.rgb[0] = (uint8_t)r;
    c.rgb[1] = (uint8_t)g;
    c.rgb[2] = (uint8_t)b;
    return c;
}

bool tf_preset(const std::string& name, TransferFunction& tf) {
    TransferFunction t;
    t.name = name;
    if (name == "ct_bone") {
        // bone surface: opacity ramp 150..700 HU, ivory colour ramp over 0..1400 HU
        t.mode = VRMode::Intensity;
        t.intensity.windowCenter = 700;
        t.intensity.windowWidth = 1400;
        t.intensity.colors = {stop(0.f, 150, 70, 50), stop(0.25f, 215, 170, 130), stop(0.55f, 240, 225, 200), stop(1.f, 255, 255, 250)};
        t.intensity.opacityLo = 150;
        t.intensity.opacityHi = 700;
        t.intensity.opacityMax = 0.85f;
    } else if (name == "ct_soft_tissue") {
        // translucent soft tissue (fat/muscle), denser structures more opaque
        t.mode = VRMode::Intensity;
        t.intensity.windowCenter = 40;
        t.intensity.windowWidth = 400;
        t.intensity.colors = {stop(0.f, 70, 25, 20), stop(0.4f, 190, 90, 70), stop(0.7f, 230, 170, 140), stop(1.f, 250, 240, 230)};
        t.intensity.opacityLo = -60;
        t.intensity.opacityHi = 250;
        t.intensity.opacityMax = 0.12f;
    } else if (name == "ct_skin") {
        // air/skin boundary (-400 HU) as an opaque surface
        t.mode = VRMode::Intensity;
        t.intensity.windowCenter = -200;
        t.intensity.windowWidth = 600;
        t.intensity.colors = {stop(0.f, 120, 70, 50), stop(0.5f, 225, 175, 145), stop(1.f, 245, 220, 200)};
        t.intensity.opacityLo = -500;
        t.intensity.opacityHi = -300;
        t.intensity.opacityMax = 0.9f;
    } else if (name == "ct_mip") {
        t.mode = VRMode::MIP;
        t.intensity.windowCenter = 400;
        t.intensity.windowWidth = 2000;
        t.shading = false;
    } else if (name == "mr_generic") {
        // MR has no absolute scale: fractions of the robust range [p1, p99]
        t.mode = VRMode::Intensity;
        t.intensity.relative = true;
        t.intensity.windowCenter = 0.5;
        t.intensity.windowWidth = 1.0;
        t.intensity.opacityLo = 0.3;
        t.intensity.opacityHi = 0.8;
        t.intensity.opacityMax = 0.15f;
    } else if (name == "mr_mip") {
        t.mode = VRMode::MIP;
        t.intensity.relative = true;
        t.intensity.windowCenter = 0.5;
        t.intensity.windowWidth = 1.0;
        t.shading = false;
    } else if (name == "label") {
        t.mode = VRMode::Label;
        t.gradient = VRGradient::LabelOpacity;
        t.labelOpacityScale = 1.0f;
    } else {
        return false;
    }
    tf = t;
    return true;
}

void volume_robust_range(const VolumeF& v, double& p1, double& p99) {
    p1 = 0;
    p99 = 1;
    size_t n = v.data.size();
    if (!n) return;
    size_t stride = std::max<size_t>(1, n / 2000000);
    std::vector<float> s;
    s.reserve(n / stride + 1);
    for (size_t i = 0; i < n; i += stride)
        if (std::isfinite(v.data[i])) s.push_back(v.data[i]);
    if (s.empty()) return;
    size_t a = (size_t)(0.01 * (s.size() - 1)), b = (size_t)(0.99 * (s.size() - 1));
    std::nth_element(s.begin(), s.begin() + a, s.end());
    p1 = s[a];
    std::nth_element(s.begin(), s.begin() + b, s.end());
    p99 = s[b];
    if (p99 <= p1) p99 = p1 + 1;
}

TransferFunction tf_resolve_relative(const TransferFunction& tf, const VolumeF& v) {
    TransferFunction t = tf;
    if (!t.intensity.relative) return t;
    double p1, p99;
    volume_robust_range(v, p1, p99);
    double r = p99 - p1;
    t.intensity.windowCenter = p1 + tf.intensity.windowCenter * r;
    t.intensity.windowWidth = tf.intensity.windowWidth * r;
    t.intensity.opacityLo = p1 + tf.intensity.opacityLo * r;
    t.intensity.opacityHi = p1 + tf.intensity.opacityHi * r;
    t.intensity.relative = false;
    return t;
}

void tf_intensity_lut(const TransferFunction& tf, double lo, double hi, int n, std::vector<float>& rgba) {
    n = std::max(2, n);
    rgba.assign((size_t)n * 4, 0.f);
    for (int i = 0; i < n; i++) tf.evalIntensity(lo + (hi - lo) * i / (n - 1), &rgba[(size_t)i * 4]);
}

void tf_label_lut(const TransferFunction& tf, std::vector<float>& rgba) {
    rgba.assign(256 * 4, 0.f);
    for (const LabelTF& l : tf.labels) {
        if (l.label < 0 || l.label > 255) continue;
        float* d = &rgba[(size_t)l.label * 4];
        for (int k = 0; k < 3; k++) d[k] = l.rgba[k] / 255.f;
        d[3] = l.visible ? std::max(0.f, std::min(1.f, l.rgba[3] / 255.f * tf.labelOpacityScale)) : 0.f;
    }
}

// ------------------------------------------------------------------ camera
void vr_camera_basis(const VRCamera& c, Vec3& right, Vec3& up, Vec3& fwd) {
    fwd = (c.target - c.eye).normalized();
    if (fwd.norm() == 0) fwd = Vec3(0, 1, 0);
    right = fwd.cross(c.up).normalized();
    if (right.norm() < 1e-9) {  // up parallel to the view direction: pick any perpendicular
        Vec3 alt = std::fabs(fwd.z) < 0.9 ? Vec3(0, 0, 1) : Vec3(0, -1, 0);
        right = fwd.cross(alt).normalized();
    }
    up = right.cross(fwd).normalized();
}

VRCamera vr_camera_fit(const Mat4& M, int nx, int ny, int nz, const Vec3& viewDir, const Vec3& up, bool perspective,
                       double aspect, double margin) {
    Vec3 center = M.apply(Vec3((nx - 1) / 2.0, (ny - 1) / 2.0, (nz - 1) / 2.0));
    double r = 0;
    for (int c = 0; c < 8; c++) {
        Vec3 p = M.apply(Vec3(c & 1 ? nx - 0.5 : -0.5, c & 2 ? ny - 0.5 : -0.5, c & 4 ? nz - 0.5 : -0.5));
        r = std::max(r, (p - center).norm());
    }
    VRCamera cam;
    cam.perspective = perspective;
    cam.up = up;
    cam.target = center;
    Vec3 d = viewDir.normalized();
    double sz = 2 * r * margin / std::min(1.0, std::max(1e-6, aspect));
    cam.orthoHeightMm = sz;
    double half = cam.fovYDeg * M_PI / 360.0;
    double dist = perspective ? (r * margin) / std::sin(half) / std::min(1.0, std::max(1e-6, aspect)) : 3 * r;
    cam.eye = center - d * dist;
    return cam;
}

// ------------------------------------------------------------------ ray caster
namespace {

struct Grid {
    int nx = 0, ny = 0, nz = 0;
    size_t sy = 0, sz = 0;
    // clamp-to-edge trilinear weights / indices for a continuous index position
    inline void setup(float x, float y, float z, size_t idx[8], float w[8]) const {
        x = std::min(std::max(x, 0.f), (float)(nx - 1));
        y = std::min(std::max(y, 0.f), (float)(ny - 1));
        z = std::min(std::max(z, 0.f), (float)(nz - 1));
        int i0 = (int)x, j0 = (int)y, k0 = (int)z;
        int i1 = std::min(i0 + 1, nx - 1), j1 = std::min(j0 + 1, ny - 1), k1 = std::min(k0 + 1, nz - 1);
        float tx = x - i0, ty = y - j0, tz = z - k0;
        size_t a00 = k0 * sz + j0 * sy, a01 = k0 * sz + j1 * sy, a10 = k1 * sz + j0 * sy, a11 = k1 * sz + j1 * sy;
        idx[0] = a00 + i0; idx[1] = a00 + i1; idx[2] = a01 + i0; idx[3] = a01 + i1;
        idx[4] = a10 + i0; idx[5] = a10 + i1; idx[6] = a11 + i0; idx[7] = a11 + i1;
        float ux = 1 - tx, uy = 1 - ty, uz = 1 - tz;
        w[0] = ux * uy * uz; w[1] = tx * uy * uz; w[2] = ux * ty * uz; w[3] = tx * ty * uz;
        w[4] = ux * uy * tz; w[5] = tx * uy * tz; w[6] = ux * ty * tz; w[7] = tx * ty * tz;
    }
    inline float scalar(const float* f, float x, float y, float z) const {
        size_t idx[8];
        float w[8];
        setup(x, y, z, idx, w);
        float s = 0;
        for (int q = 0; q < 8; q++) s += w[q] * f[idx[q]];
        return s;
    }
    // pre-classified label sample: premultiplied rgb + alpha
    inline void label(const uint8_t* l, const float* lut, float x, float y, float z, float out[4]) const {
        size_t idx[8];
        float w[8];
        setup(x, y, z, idx, w);
        out[0] = out[1] = out[2] = out[3] = 0;
        for (int q = 0; q < 8; q++) {
            const float* c = &lut[(size_t)l[idx[q]] * 4];
            float a = c[3] * w[q];
            out[0] += c[0] * a; out[1] += c[1] * a; out[2] += c[2] * a; out[3] += a;
        }
    }
    inline float labelAlpha(const uint8_t* l, const float* lut, float x, float y, float z) const {
        size_t idx[8];
        float w[8];
        setup(x, y, z, idx, w);
        float a = 0;
        for (int q = 0; q < 8; q++) a += lut[(size_t)l[idx[q]] * 4 + 3] * w[q];
        return a;
    }
};

inline float hash01(uint32_t x, uint32_t y, uint32_t seed) {
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return (h >> 8) * (1.0f / 16777216.0f);
}

bool clip_interval(double o, double d, double lo, double hi, double& t0, double& t1) {
    if (std::fabs(d) < 1e-15) return o >= lo && o <= hi;
    double a = (lo - o) / d, b = (hi - o) / d;
    if (a > b) std::swap(a, b);
    t0 = std::max(t0, a);
    t1 = std::min(t1, b);
    return t1 > t0;
}

}  // namespace

bool render_volume(const VolumeF* scalar, const LabelVolume* labels, const TransferFunction& tf0, const VRCamera& cam,
                   const VROptions& opt, Image& out, std::string* err, VRStats* stats) {
    auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
    auto tStart = std::chrono::steady_clock::now();
    if (opt.width <= 0 || opt.height <= 0) return fail("render_volume: bad image size");
    if (!(opt.stepVoxels > 0)) return fail("render_volume: step must be > 0");
    bool needScalar = tf0.mode != VRMode::Label || (tf0.shading && tf0.gradient == VRGradient::Scalar && !labels);
    if (needScalar && (!scalar || scalar->empty())) return fail("render_volume: scalar volume required for this mode");
    if (tf0.mode == VRMode::Label && (!labels || labels->empty())) return fail("render_volume: label volume required for label mode");
    if (scalar && labels && !scalar->empty() && !labels->empty() &&
        (scalar->nx != labels->nx || scalar->ny != labels->ny || scalar->nz != labels->nz))
        return fail("render_volume: scalar and label volumes differ in size");
    if (!(tf0.opacityUnitMm > 0)) return fail("render_volume: opacityUnitMm must be > 0");
    TransferFunction tf = (scalar && !scalar->empty()) ? tf_resolve_relative(tf0, *scalar) : tf0;
    bool useScalar = scalar && !scalar->empty();
    bool useLabels = tf.mode == VRMode::Label;
    const Mat4& M = useLabels ? labels->ijk2lps : scalar->ijk2lps;
    Grid g;
    g.nx = useLabels ? labels->nx : scalar->nx;
    g.ny = useLabels ? labels->ny : scalar->ny;
    g.nz = useLabels ? labels->nz : scalar->nz;
    g.sy = (size_t)g.nx;
    g.sz = (size_t)g.nx * g.ny;
    Mat4 Mi;
    if (!M.inverse(Mi)) return fail("render_volume: singular volume affine");
    std::vector<float> lut;
    if (useLabels) tf_label_lut(tf, lut);
    bool shadeScalar = tf.shading && useScalar && (tf.gradient == VRGradient::Scalar || !useLabels);
    bool shadeLabel = tf.shading && useLabels && !shadeScalar;
    const float* F = useScalar ? scalar->data.data() : nullptr;
    const uint8_t* Lb = useLabels ? labels->data.data() : nullptr;

    Vec3 R, U, Fw;
    vr_camera_basis(cam, R, U, Fw);
    int W = opt.width, H = opt.height;
    double aspect = (double)W / H;
    double tanH = std::tan(cam.fovYDeg * M_PI / 360.0);
    double bgA = opt.background[3] / 255.0;
    double bg[3] = {opt.background[0] / 255.0 * bgA, opt.background[1] / 255.0 * bgA, opt.background[2] / 255.0 * bgA};
    int nPlanes = (int)std::min<size_t>(2, opt.clipPlanes.size());
    double invUnit = 1.0 / tf.opacityUnitMm;

    out.allocate(W, H, PixelFormat::RGBA8);
    int tile = std::max(8, opt.tileSize);
    int tilesX = (W + tile - 1) / tile, tilesY = (H + tile - 1) / tile, nTiles = tilesX * tilesY;
    std::atomic<int> next{0};
    std::atomic<uint64_t> totalSamples{0};

    auto shade = [&](float c[3], float gx, float gy, float gz, const Vec3& d) {
        // index-space gradient -> world (inverse transpose of the linear part)
        double nx = Mi.m[0][0] * gx + Mi.m[1][0] * gy + Mi.m[2][0] * gz;
        double ny = Mi.m[0][1] * gx + Mi.m[1][1] * gy + Mi.m[2][1] * gz;
        double nz = Mi.m[0][2] * gx + Mi.m[1][2] * gy + Mi.m[2][2] * gz;
        double len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len < 1e-12) return;
        double ndl = std::fabs((nx * d.x + ny * d.y + nz * d.z) / len);  // head light, two-sided
        double k = tf.ambient + tf.diffuse * ndl;
        double sp = tf.specular * std::pow(ndl, (double)tf.shininess);
        for (int q = 0; q < 3; q++) c[q] = (float)std::min(1.0, c[q] * k + sp);
    };

    auto worker = [&]() {
        uint64_t samples = 0;
        while (true) {
            int ti = next.fetch_add(1);
            if (ti >= nTiles) break;
            int tx0 = (ti % tilesX) * tile, ty0 = (ti / tilesX) * tile;
            for (int py = ty0; py < std::min(H, ty0 + tile); py++)
                for (int px = tx0; px < std::min(W, tx0 + tile); px++) {
                    double xn = (2.0 * (px + 0.5) / W - 1.0), yn = (1.0 - 2.0 * (py + 0.5) / H);
                    Vec3 o, d;
                    if (cam.perspective) {
                        o = cam.eye;
                        d = (Fw + R * (xn * tanH * aspect) + U * (yn * tanH)).normalized();
                    } else {
                        double hh = cam.orthoHeightMm / 2;
                        o = cam.eye + R * (xn * hh * aspect) + U * (yn * hh);
                        d = Fw;
                    }
                    double t0 = cam.perspective ? 0.0 : -1e30, t1 = 1e30;
                    Vec3 oi = Mi.apply(o), di = Mi.applyDir(d);
                    bool hit = clip_interval(oi.x, di.x, -0.5, g.nx - 0.5, t0, t1) &&
                               clip_interval(oi.y, di.y, -0.5, g.ny - 0.5, t0, t1) &&
                               clip_interval(oi.z, di.z, -0.5, g.nz - 0.5, t0, t1);
                    if (hit && opt.clipBox)
                        hit = clip_interval(o.x, d.x, opt.clipMin.x, opt.clipMax.x, t0, t1) &&
                              clip_interval(o.y, d.y, opt.clipMin.y, opt.clipMax.y, t0, t1) &&
                              clip_interval(o.z, d.z, opt.clipMin.z, opt.clipMax.z, t0, t1);
                    for (int p = 0; hit && p < nPlanes; p++) {
                        const VRClipPlane& cp = opt.clipPlanes[p];
                        double dn = d.dot(cp.normal), s = (o - cp.point).dot(cp.normal);
                        if (std::fabs(dn) < 1e-15) { if (s < 0) hit = false; }
                        else if (dn > 0) t0 = std::max(t0, -s / dn);
                        else t1 = std::min(t1, -s / dn);
                        if (t1 <= t0) hit = false;
                    }
                    double C[3] = {0, 0, 0}, A = 0;
                    if (hit && t1 > t0) {
                        double dlen = di.norm();
                        double dt = opt.stepVoxels / std::max(1e-12, dlen);
                        double j = opt.jitter ? hash01((uint32_t)px, (uint32_t)py, opt.jitterSeed) : 0.0;
                        double s = t0, len = j > 0 ? j * dt : dt;
                        if (tf.mode == VRMode::MIP) {
                            float mx = -std::numeric_limits<float>::infinity();
                            while (s < t1 - 1e-12) {
                                double e = std::min(t1, s + len), tm = 0.5 * (s + e);
                                float v = g.scalar(F, (float)(oi.x + di.x * tm), (float)(oi.y + di.y * tm), (float)(oi.z + di.z * tm));
                                mx = std::max(mx, v);
                                samples++;
                                s = e;
                                len = dt;
                            }
                            float c[3];
                            tf.evalColor(mx, c);
                            for (int q = 0; q < 3; q++) C[q] = c[q];
                            A = 1;
                        } else {
                            while (s < t1 - 1e-12) {
                                double e = std::min(t1, s + len), tm = 0.5 * (s + e), seg = e - s;
                                float x = (float)(oi.x + di.x * tm), y = (float)(oi.y + di.y * tm), z = (float)(oi.z + di.z * tm);
                                samples++;
                                float c[4];
                                if (useLabels) {
                                    float pm[4];
                                    g.label(Lb, lut.data(), x, y, z, pm);
                                    if (pm[3] > 1e-6f) {
                                        for (int q = 0; q < 3; q++) c[q] = pm[q] / pm[3];
                                        c[3] = std::min(1.f, pm[3]);
                                    } else {
                                        c[3] = 0;
                                    }
                                } else {
                                    tf.evalIntensity(g.scalar(F, x, y, z), c);
                                }
                                if (c[3] > 0) {
                                    double a = c[3] >= 1.f ? 1.0 : 1.0 - std::pow(1.0 - c[3], seg * invUnit);
                                    if (shadeScalar) {
                                        float gx = g.scalar(F, x + 1, y, z) - g.scalar(F, x - 1, y, z);
                                        float gy = g.scalar(F, x, y + 1, z) - g.scalar(F, x, y - 1, z);
                                        float gz = g.scalar(F, x, y, z + 1) - g.scalar(F, x, y, z - 1);
                                        shade(c, gx, gy, gz, d);
                                    } else if (shadeLabel) {
                                        const float* l = lut.data();
                                        float gx = g.labelAlpha(Lb, l, x + 1, y, z) - g.labelAlpha(Lb, l, x - 1, y, z);
                                        float gy = g.labelAlpha(Lb, l, x, y + 1, z) - g.labelAlpha(Lb, l, x, y - 1, z);
                                        float gz = g.labelAlpha(Lb, l, x, y, z + 1) - g.labelAlpha(Lb, l, x, y, z - 1);
                                        shade(c, gx, gy, gz, d);
                                    }
                                    double w = (1 - A) * a;
                                    for (int q = 0; q < 3; q++) C[q] += w * c[q];
                                    A += w;
                                    if (opt.earlyTermination && A >= opt.terminationAlpha) break;
                                }
                                s = e;
                                len = dt;
                            }
                        }
                    }
                    double oa = A + (1 - A) * bgA;
                    uint8_t* o8 = out.px(px, py);
                    for (int q = 0; q < 3; q++) {
                        double v = oa > 0 ? (C[q] + (1 - A) * bg[q]) / oa : 0.0;
                        o8[q] = (uint8_t)std::lround(std::max(0.0, std::min(1.0, v)) * 255.0);
                    }
                    o8[3] = (uint8_t)std::lround(std::max(0.0, std::min(1.0, oa)) * 255.0);
                }
        }
        totalSamples += samples;
    };
    int nt = opt.threads > 0 ? opt.threads : (int)std::max(1u, std::thread::hardware_concurrency());
    nt = std::max(1, std::min(nt, nTiles));
    std::vector<std::thread> th;
    for (int i = 1; i < nt; i++) th.emplace_back(worker);
    worker();
    for (auto& t : th) t.join();
    if (stats) {
        stats->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count();
        stats->samples = totalSamples.load();
        stats->threads = nt;
    }
    return true;
}

}  // namespace dicom
