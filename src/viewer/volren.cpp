// volren.cpp - volume rendering in the viewer: GLSL ray marcher (label / intensity / MIP)
// with depth-correct compositing against opaque meshes, plus the CPU fallback that runs
// the core ray caster (volume_render.h) into a texture. Commands view.display, volume.*.
//
// Equations follow volume_render.h: front-to-back premultiplied compositing, opacity per
// opacityUnitMm corrected for the true segment length, early termination at 0.995, label
// colours interpolated as opacity-weighted RGBA (8-tap trilinear in the shader), Blinn-Phong
// head light from the scalar gradient. Clip modes: above / below / slab restrict the ray
// interval, ghost scales the opacity of the removed side by the ghost alpha; the ROI box
// is an interval intersection; hidden tissues have zero opacity (label mode) or mask the
// scalar samples (intensity / MIP, volume.maskhidden).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "app.h"

namespace mv {

#define ERR(...) return CmdResult{false, fmt(__VA_ARGS__)}
#define OKMSG(...) return CmdResult{true, fmt(__VA_ARGS__)}
typedef const std::vector<std::string>& Args;

const char* display_name(DisplayMode m) {
    static const char* n[] = {"mesh", "volume", "hybrid"};
    return n[(int)m];
}

static const char* kVolVS = R"GLSL(
out vec2 vUV;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUV = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

static const char* kVolFS = R"GLSL(
in vec2 vUV;
out vec4 frag;
uniform mat4 uInvVP;
uniform mat4 uTs;          // world -> scalar texture coordinates
uniform mat4 uTl;          // world -> label texture coordinates
uniform vec3 uSDims;       // scalar texture size (texels)
uniform vec3 uLDims;       // label texture size (texels)
uniform int uHasS;
uniform int uHasL;
uniform sampler3D uScalar;
uniform sampler3D uLab;
uniform sampler2D uLut;    // label RGBA (alpha = opacity, 0 = hidden)
uniform sampler2D uTf;     // intensity TF table over uTfRange
uniform sampler2D uDepth;  // depth of the opaque geometry
uniform float uVmin;
uniform float uVmax;
uniform vec2 uTfRange;
uniform int uMode;         // 0 label, 1 intensity, 2 MIP
uniform float uStepVox;
uniform float uOpUnit;
uniform float uOpScale;
uniform vec4 uPlane;
uniform int uClip;         // 0 off, 1 above, 2 below, 3 slab, 4 ghost
uniform float uHalf;
uniform float uGhost;
uniform int uGhostAbove;
uniform int uRoi;
uniform vec3 uRoiMin;
uniform vec3 uRoiMax;
uniform int uMaskHidden;
uniform int uUseDepth;
uniform int uJitter;
uniform float uSeed;
uniform int uShade;
uniform vec4 uShadeP;      // ambient, diffuse, specular, shininess
uniform mat3 uGradM;       // transpose of d(texture)/d(world): texture gradient -> world gradient
uniform int uMaxSteps;

vec3 unproj(vec3 ndc) {
    vec4 p = uInvVP * vec4(ndc, 1.0);
    return p.xyz / p.w;
}
float hash12(vec2 p) {
    return fract(sin(dot(p, vec2(12.9898, 78.233)) + uSeed) * 43758.5453);
}
bool clipBox(vec3 o, vec3 d, vec3 lo, vec3 hi, inout float t0, inout float t1) {
    for (int k = 0; k < 3; k++) {
        if (abs(d[k]) < 1e-12) {
            if (o[k] < lo[k] || o[k] > hi[k]) return false;
        } else {
            float ta = (lo[k] - o[k]) / d[k], tb = (hi[k] - o[k]) / d[k];
            t0 = max(t0, min(ta, tb));
            t1 = min(t1, max(ta, tb));
        }
    }
    return t0 < t1;
}
bool halfSpace(float d0, float dd, float sgn, float off, inout float t0, inout float t1) {
    // keep sgn * (d0 + dd t) + off >= 0
    float a0 = sgn * d0 + off, ad = sgn * dd;
    if (abs(ad) < 1e-12) return a0 >= 0.0;
    float tc = -a0 / ad;
    if (ad > 0.0) t0 = max(t0, tc); else t1 = min(t1, tc);
    return t0 < t1;
}
float scalarTex(vec3 t) {
    return uVmin + texture(uScalar, t).r * (uVmax - uVmin);
}
int labelNearest(vec3 p) {
    vec3 v = (uTl * vec4(p, 1.0)).xyz * uLDims;
    ivec3 q = clamp(ivec3(floor(v)), ivec3(0), ivec3(uLDims) - 1);
    return int(texelFetch(uLab, q, 0).r * 255.0 + 0.5);
}
vec4 labelAt(vec3 p) {
    vec3 v = (uTl * vec4(p, 1.0)).xyz * uLDims - 0.5;
    vec3 f = floor(v);
    vec3 w = v - f;
    ivec3 i0 = ivec3(f);
    ivec3 mx = ivec3(uLDims) - 1;
    vec4 acc = vec4(0.0);
    for (int k = 0; k < 8; k++) {
        ivec3 o = ivec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        int L = int(texelFetch(uLab, clamp(i0 + o, ivec3(0), mx), 0).r * 255.0 + 0.5);
        vec4 c = texelFetch(uLut, ivec2(L, 0), 0);
        float wt = (o.x == 1 ? w.x : 1.0 - w.x) * (o.y == 1 ? w.y : 1.0 - w.y) * (o.z == 1 ? w.z : 1.0 - w.z);
        acc += wt * vec4(c.rgb * c.a, c.a);
    }
    return acc;
}
bool hiddenAt(vec3 p) {
    if (uMaskHidden == 0 || uHasL == 0) return false;
    int L = labelNearest(p);
    return L != 0 && texelFetch(uLut, ivec2(L, 0), 0).a < 0.004;
}
void main() {
    vec2 ndc = vUV * 2.0 - 1.0;
    vec3 pN = unproj(vec3(ndc, -1.0)), pF = unproj(vec3(ndc, 1.0));
    vec3 dir = pF - pN;
    float t0 = 0.0, t1 = 1.0;
    if (uUseDepth == 1) {
        float d = texture(uDepth, vUV).r;
        if (d < 1.0) {
            vec3 pd = unproj(vec3(ndc, 2.0 * d - 1.0));
            t1 = min(t1, dot(pd - pN, dir) / dot(dir, dir));
        }
    }
    mat4 TP = uHasL == 1 ? uTl : uTs;
    vec3 dims = uHasL == 1 ? uLDims : uSDims;
    vec3 ot = (TP * vec4(pN, 1.0)).xyz, dtv = (TP * vec4(dir, 0.0)).xyz;
    if (!clipBox(ot, dtv, vec3(0.0), vec3(1.0), t0, t1)) discard;
    // Calls with inout arguments are never placed behind && / ||: some drivers (macOS) evaluate
    // both operands, and the side effects on t0 / t1 then leak into the ray interval.
    if (uRoi == 1) {
        if (!clipBox(pN, dir, uRoiMin, uRoiMax, t0, t1)) discard;
    }
    float d0 = dot(uPlane.xyz, pN) + uPlane.w, dd = dot(uPlane.xyz, dir);
    if (uClip == 1 || uClip == 3) {
        if (!halfSpace(d0, dd, 1.0, uClip == 3 ? uHalf : 0.0, t0, t1)) discard;
    }
    if (uClip == 2 || uClip == 3) {
        if (!halfSpace(d0, dd, -1.0, uClip == 3 ? uHalf : 0.0, t0, t1)) discard;
    }
    if (t0 >= t1) discard;
    float lenVox = length(dtv * dims) * (t1 - t0);
    int n = int(ceil(lenVox / uStepVox));
    n = clamp(n, 1, uMaxSteps);
    float dt = (t1 - t0) / float(n);
    float segMm = length(dir) * dt;
    float j = uJitter == 1 ? hash12(gl_FragCoord.xy) : 0.5;
    vec3 C = vec3(0.0);
    float A = 0.0;
    float mipV = -1e30;
    bool any = false;
    vec3 L = normalize(-dir);
    for (int i = 0; i < uMaxSteps; i++) {
        if (i >= n) break;
        float t = t0 + (float(i) + j) * dt;
        if (t > t1) break;
        vec3 p = pN + dir * t;
        float gf = 1.0;
        if (uClip == 4) {
            float ds = d0 + dd * t;
            if ((uGhostAbove == 1 && ds < 0.0) || (uGhostAbove == 0 && ds > 0.0)) gf = uGhost;
        }
        if (uMode == 2) {
            if (hiddenAt(p)) continue;
            mipV = max(mipV, scalarTex((uTs * vec4(p, 1.0)).xyz));
            any = true;
            continue;
        }
        vec4 s;
        if (uMode == 0) {
            vec4 acc = labelAt(p);
            if (acc.a < 1e-4) continue;
            s = vec4(acc.rgb / acc.a, acc.a);
        } else {
            if (hiddenAt(p)) continue;
            float v = scalarTex((uTs * vec4(p, 1.0)).xyz);
            s = texture(uTf, vec2((v - uTfRange.x) / max(uTfRange.y - uTfRange.x, 1e-6), 0.5));
            if (s.a <= 0.0) continue;
        }
        float ao = clamp(s.a * uOpScale * gf, 0.0, 1.0);
        float a = 1.0 - pow(1.0 - min(ao, 0.9999), segMm / uOpUnit);
        if (a <= 0.0) continue;
        vec3 c = s.rgb;
        if (uShade == 1 && uHasS == 1) {
            vec3 ts = (uTs * vec4(p, 1.0)).xyz;
            vec3 h = 1.0 / uSDims;
            vec3 g = vec3(scalarTex(ts + vec3(h.x, 0.0, 0.0)) - scalarTex(ts - vec3(h.x, 0.0, 0.0)),
                          scalarTex(ts + vec3(0.0, h.y, 0.0)) - scalarTex(ts - vec3(0.0, h.y, 0.0)),
                          scalarTex(ts + vec3(0.0, 0.0, h.z)) - scalarTex(ts - vec3(0.0, 0.0, h.z))) * 0.5 * uSDims;
            vec3 nw = uGradM * g;
            float ln = length(nw);
            if (ln > 1e-6) {
                float ndl = abs(dot(nw / ln, L));
                c = c * (uShadeP.x + uShadeP.y * ndl) + vec3(uShadeP.z * pow(ndl, uShadeP.w));
            }
        }
        C += (1.0 - A) * a * min(c, vec3(1.0));
        A += (1.0 - A) * a;
        if (A >= 0.995) break;
    }
    if (uMode == 2) {
        if (!any) discard;
        vec3 c = texture(uTf, vec2((mipV - uTfRange.x) / max(uTfRange.y - uTfRange.x, 1e-6), 0.5)).rgb;
        frag = vec4(c, 1.0);
        return;
    }
    if (A <= 0.0) discard;
    frag = vec4(C, A);
}
)GLSL";

static const char* kCompFS = R"GLSL(
in vec2 vUV;
out vec4 frag;
uniform sampler2D uTex;
uniform vec4 uRect;   // uv offset (xy) and scale (zw)
void main() { frag = texture(uTex, uRect.xy + vUV * uRect.zw); }
)GLSL";

static GLuint g_emptyVao = 0;

bool volren_init(App& a, std::string* err) {
    std::string e;
    a.vol.prog = gfx_make_program(a, kVolVS, kVolFS, &e);
    a.vol.compProg = gfx_make_program(a, kVolVS, kCompFS, &e);
    glGenVertexArrays(1, &g_emptyVao);
    glGenTextures(1, &a.vol.tfTex);
    glBindTexture(GL_TEXTURE_2D, a.vol.tfTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 256, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenTextures(1, &a.vol.cpuTex);
    glBindTexture(GL_TEXTURE_2D, a.vol.cpuTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (!a.vol.compProg) {
        if (err) *err = e;
        return false;
    }
    a.vol.gpuOk = a.vol.prog != 0;
    if (!a.vol.gpuOk) {
        if (err) *err = e;
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ data availability
static bool have_labels(const App& a) { return a.hasLabels && a.labTex.id; }
static bool have_scalar(const App& a) { return a.grayTex.id != 0; }

bool volume_visible(const App& a) {
    if (a.vol.display == DISP_MESH) return false;
    if (a.vol.mode == "label") return a.hasLabels;
    return !a.grays.empty();
}

static double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ------------------------------------------------------------------ transfer function
static bool resolve_tf(App& a, std::string* err) {
    GrayEntry* g = cur_gray(a);
    std::string key = a.vol.mode + "|" + a.vol.tf + "|" + (g ? g->name + fmt(":%g:%g", g->wc, g->ww) : std::string());
    if (key == a.vol.tfKey) return a.vol.tfErr.empty();
    a.vol.tfKey = key;
    a.vol.tfErr.clear();
    dicom::TransferFunction tf;
    const std::string& n = a.vol.tf;
    if (n == "window" || n.empty()) {
        tf.name = "window";
        tf.mode = a.vol.mode == "mip" ? dicom::VRMode::MIP : dicom::VRMode::Intensity;
        double c = g ? g->wc : 0.5, w = g ? std::max(1e-6f, g->ww) : 1.0;
        tf.intensity.windowCenter = c;
        tf.intensity.windowWidth = w;
        tf.intensity.opacityLo = c - 0.5 * w;
        tf.intensity.opacityHi = c + 0.5 * w;
        tf.intensity.opacityMax = 0.6f;
    } else if (n.size() > 5 && lower(n.substr(n.size() - 5)) == ".json") {
        std::ifstream f(n, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        dicom::Json j;
        std::string e;
        if (!f || !dicom::Json::parse(ss.str(), j, &e) || !dicom::tf_from_json(j, tf, &e)) {
            a.vol.tfErr = "cannot read transfer function " + n + (e.empty() ? "" : ": " + e);
            if (err) *err = a.vol.tfErr;
            return false;
        }
    } else if (!dicom::tf_preset(n, tf)) {
        std::string l;
        for (auto& p : dicom::tf_preset_names()) l += (l.empty() ? "" : ", ") + p;
        a.vol.tfErr = "unknown transfer function " + n + " (window, " + l + " or a .json file)";
        if (err) *err = a.vol.tfErr;
        return false;
    }
    if (tf.intensity.relative && g && g->vol) tf = dicom::tf_resolve_relative(tf, *g->vol);
    a.vol.tfCur = tf;
    // GPU table over the window and opacity ramps
    double lo = std::min(tf.intensity.windowCenter - 0.5 * tf.intensity.windowWidth, tf.intensity.opacityLo);
    double hi = std::max(tf.intensity.windowCenter + 0.5 * tf.intensity.windowWidth, tf.intensity.opacityHi);
    if (!(hi > lo)) hi = lo + 1;
    double pad = 0.02 * (hi - lo);
    lo -= pad;
    hi += pad;
    std::vector<float> lut;
    dicom::tf_intensity_lut(tf, lo, hi, 256, lut);
    if (tf.mode == dicom::VRMode::MIP) {   // MIP colour = window ramp only
        for (int i = 0; i < 256; i++) {
            float rgb[3];
            tf.evalColor(lo + (hi - lo) * i / 255.0, rgb);
            for (int k = 0; k < 3; k++) lut[(size_t)i * 4 + k] = rgb[k];
            lut[(size_t)i * 4 + 3] = 1.f;
        }
    }
    glBindTexture(GL_TEXTURE_2D, a.vol.tfTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_FLOAT, lut.data());
    if (!(a.vol.tfCur.opacityUnitMm > 0)) a.vol.tfCur.opacityUnitMm = 1.f;
    a.vol.tfRangeLo = lo;
    a.vol.tfRangeHi = hi;
    return true;
}

// ------------------------------------------------------------------ GPU path
static void clip_uniform(const App& a, int& mode, float& half, int& ghostAbove) {
    half = a.pl.slabMm * 0.5f;
    ghostAbove = a.pl.ghostKeepAbove ? 1 : 0;
    switch (a.pl.clip) {
        case CLIP_ABOVE: mode = 1; break;
        case CLIP_BELOW: mode = 2; break;
        case CLIP_SLAB: mode = 3; break;
        case CLIP_GHOST: mode = 4; break;
        default: mode = 0;
    }
}

static std::string camera_key(const App& a, const Mat4& view, const Mat4& proj) {
    std::string k;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) k += fmt("%.4g,%.4g;", view.m[r][c], proj.m[r][c]);
    k += fmt("%.3f %.3f %.3f %.3f %d", a.pl.c.x, a.pl.c.y, a.pl.c.z, a.pl.n.dot(Vec3(1, 2, 3)), (int)a.pl.clip);
    return k;
}

static void ensure_vol_fbo(App& a, int w, int h) {
    VolumeView& v = a.vol;
    if (v.volFbo && v.volW == w && v.volH == h) return;
    if (v.volFbo) {
        glDeleteFramebuffers(1, &v.volFbo);
        glDeleteTextures(1, &v.volColor);
    }
    v.volW = w;
    v.volH = h;
    glGenTextures(1, &v.volColor);
    glBindTexture(GL_TEXTURE_2D, v.volColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &v.volFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, v.volFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, v.volColor, 0);
}

static void composite(App& a, GLuint tex, const float rect[4]) {
    glUseProgram(a.vol.compProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(gfx_uniform(a.vol.compProg, "uTex"), 0);
    glUniform4f(gfx_uniform(a.vol.compProg, "uRect"), rect[0], rect[1], rect[2], rect[3]);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(g_emptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glUseProgram(0);
}

static float step_voxels(const App& a) { return 0.5f / std::max(0.05f, a.vol.quality); }

static void draw_gpu(App& a, const Mat4& view, const Mat4& proj, int W, int H, bool interacting) {
    VolumeView& v = a.vol;
    GLint sceneFbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &sceneFbo);
    float rs = std::max(0.1f, std::min(1.f, v.resScale));
    if (interacting) rs *= 0.5f;
    int rw = std::max(1, (int)std::lround(W * rs)), rh = std::max(1, (int)std::lround(H * rs));
    ensure_vol_fbo(a, rw, rh);
    glBindFramebuffer(GL_FRAMEBUFFER, v.volFbo);
    glViewport(0, 0, rw, rh);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    GLuint p = v.prog;
    glUseProgram(p);
    auto Ul = [&](const char* n) { return gfx_uniform(p, n); };
    Mat4 vp = proj * view;
    gfx_set_mat4(Ul("uInvVP"), vp.inverse());
    gfx_set_mat4(Ul("uTs"), a.grayTex.w2t);
    gfx_set_mat4(Ul("uTl"), a.labTex.w2t);
    glUniform3f(Ul("uSDims"), (float)std::max(1, a.grayTex.dims[0]), (float)std::max(1, a.grayTex.dims[1]), (float)std::max(1, a.grayTex.dims[2]));
    glUniform3f(Ul("uLDims"), (float)std::max(1, a.labTex.dims[0]), (float)std::max(1, a.labTex.dims[1]), (float)std::max(1, a.labTex.dims[2]));
    bool hs = have_scalar(a), hl = have_labels(a);
    if (v.mode == "label" && !hl) return;
    if (v.mode != "label" && !hs) return;
    glUniform1i(Ul("uHasS"), hs ? 1 : 0);
    glUniform1i(Ul("uHasL"), (hl && (v.mode == "label" || v.maskHidden)) ? 1 : 0);
    if (v.mode == "label") glUniform1i(Ul("uHasL"), 1);
    glUniform1f(Ul("uVmin"), a.grayTex.vmin);
    glUniform1f(Ul("uVmax"), a.grayTex.vmax);
    glUniform2f(Ul("uTfRange"), (float)v.tfRangeLo, (float)v.tfRangeHi);
    glUniform1i(Ul("uMode"), v.mode == "label" ? 0 : v.mode == "mip" ? 2 : 1);
    glUniform1f(Ul("uStepVox"), step_voxels(a) * (interacting ? 2.f : 1.f));
    glUniform1f(Ul("uOpUnit"), v.mode == "label" ? 1.f : v.tfCur.opacityUnitMm);
    glUniform1f(Ul("uOpScale"), v.opacity * (v.mode == "label" ? 1.f : 1.f));
    glUniform4f(Ul("uPlane"), (float)a.pl.n.x, (float)a.pl.n.y, (float)a.pl.n.z, (float)(-a.pl.n.dot(a.pl.c)));
    int cm, ga;
    float half;
    clip_uniform(a, cm, half, ga);
    glUniform1i(Ul("uClip"), cm);
    glUniform1f(Ul("uHalf"), half);
    glUniform1f(Ul("uGhost"), a.prefs.ghostAlpha);
    glUniform1i(Ul("uGhostAbove"), ga);
    glUniform1i(Ul("uRoi"), a.roi.active ? 1 : 0);
    glUniform3f(Ul("uRoiMin"), (float)a.roi.lo.x, (float)a.roi.lo.y, (float)a.roi.lo.z);
    glUniform3f(Ul("uRoiMax"), (float)a.roi.hi.x, (float)a.roi.hi.y, (float)a.roi.hi.z);
    glUniform1i(Ul("uMaskHidden"), v.maskHidden ? 1 : 0);
    glUniform1i(Ul("uUseDepth"), 1);
    glUniform1i(Ul("uJitter"), v.jitter ? 1 : 0);
    glUniform1f(Ul("uSeed"), 0.f);
    bool shade = v.shading && (v.mode == "label" ? true : v.tfCur.shading) && v.mode != "mip";
    glUniform1i(Ul("uShade"), shade ? 1 : 0);
    const dicom::TransferFunction& tf = v.tfCur;
    glUniform4f(Ul("uShadeP"), tf.ambient, tf.diffuse, tf.specular, tf.shininess);
    float gm[9];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) gm[c * 3 + r] = (float)a.grayTex.w2t.m[c][r];   // column-major of J^T
    glUniformMatrix3fv(Ul("uGradM"), 1, GL_FALSE, gm);
    glUniform1i(Ul("uMaxSteps"), interacting ? 1024 : 4096);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, a.grayTex.id);
    glUniform1i(Ul("uScalar"), 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_3D, a.labTex.id);
    glUniform1i(Ul("uLab"), 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, a.lutTex);
    glUniform1i(Ul("uLut"), 2);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, v.tfTex);
    glUniform1i(Ul("uTf"), 3);
    glActiveTexture(GL_TEXTURE4);
    glBindTexture(GL_TEXTURE_2D, v.depthCopy);
    glUniform1i(Ul("uDepth"), 4);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(g_emptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)sceneFbo);
    glViewport(0, 0, W, H);
    float rect[4] = {0, 0, 1, 1};
    composite(a, v.volColor, rect);
    v.path = "gpu";
    v.renders++;
}

// ------------------------------------------------------------------ CPU fallback
static void cpu_tf(App& a, dicom::TransferFunction& tf) {
    if (a.vol.mode == "label") {
        dicom::tf_preset("label", tf);
        tf.labels.clear();
        for (auto& c : a.prj.cfg.classes) {
            if (c.id <= 0 || c.id > 255) continue;
            dicom::LabelTF l;
            l.label = c.id;
            l.rgba[0] = c.color[0];
            l.rgba[1] = c.color[1];
            l.rgba[2] = c.color[2];
            l.rgba[3] = (uint8_t)std::lround(std::max(0.f, std::min(1.f, c.opacity)) * 255.f);
            l.visible = c.visible;
            tf.labels.push_back(l);
        }
        tf.labelOpacityScale = a.vol.opacity;
        tf.shading = a.vol.shading;
        tf.gradient = dicom::VRGradient::Scalar;
    } else {
        tf = a.vol.tfCur;
        tf.intensity.opacityMax *= a.vol.opacity;
        if (!a.vol.shading) tf.shading = false;
    }
}

// Downsampled copies (max dimension D) of the scalar / labels for the CPU caster; hidden
// tissues are masked in the scalar copy (intensity / MIP).
static void cpu_data(App& a, int D) {
    GrayEntry* g = cur_gray(a);
    std::string lutKey;
    for (auto& c : a.prj.cfg.classes) lutKey += c.visible ? '1' : '0';
    std::string key = fmt("%d|%d|%s|%s|%d|%d", D, a.labelVersion, g ? (g->name + ":" + std::to_string((size_t)g->vol)).c_str() : "-",
                          a.vol.mode.c_str(), a.vol.maskHidden ? 1 : 0, (int)a.hasLabels) + lutKey;
    if (key == a.vol.cpuDataKey) return;
    a.vol.cpuDataKey = key;
    a.vol.cpuScalar.reset();
    a.vol.cpuLabels.reset();
    const dicom::LabelVolume* L = a.hasLabels ? &a.prj.labels : nullptr;
    const dicom::VolumeF* S = g ? g->vol : nullptr;
    if (S && L && (S->nx != L->nx || S->ny != L->ny || S->nz != L->nz)) {
        if (a.vol.mode == "label") S = nullptr; else L = nullptr;
    }
    const dicom::Mat4* M = L ? &L->ijk2lps : S ? &S->ijk2lps : nullptr;
    if (!M) return;
    int nx = L ? L->nx : S->nx, ny = L ? L->ny : S->ny, nz = L ? L->nz : S->nz;
    int s = std::max(1, (std::max(nx, std::max(ny, nz)) + D - 1) / D);
    int ox = (nx + s - 1) / s, oy = (ny + s - 1) / s, oz = (nz + s - 1) / s;
    dicom::Mat4 aff = *M;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) aff.m[r][c] *= s;
    std::vector<bool> hidden(256, false);
    for (auto& c : a.prj.cfg.classes)
        if (c.id > 0 && c.id < 256) hidden[(size_t)c.id] = !c.visible || c.opacity <= 0.001f;
    float vmin = g ? g->vmin : 0.f;
    if (L) {
        auto lv = std::make_shared<dicom::LabelVolume>(ox, oy, oz, 0);
        lv->ijk2lps = aff;
        for (int k = 0; k < oz; k++)
            for (int j = 0; j < oy; j++)
                for (int i = 0; i < ox; i++) lv->at(i, j, k) = L->at(std::min(i * s, nx - 1), std::min(j * s, ny - 1), std::min(k * s, nz - 1));
        a.vol.cpuLabels = lv;
    }
    if (S) {
        auto sv = std::make_shared<dicom::VolumeF>(ox, oy, oz, 0.f);
        sv->ijk2lps = aff;
        bool mask = L && a.vol.maskHidden && a.vol.mode != "label";
        for (int k = 0; k < oz; k++)
            for (int j = 0; j < oy; j++)
                for (int i = 0; i < ox; i++) {
                    int si = std::min(i * s, nx - 1), sj = std::min(j * s, ny - 1), sk = std::min(k * s, nz - 1);
                    float x = S->at(si, sj, sk);
                    if (!(x == x)) x = vmin;
                    if (mask) {
                        uint8_t lb = L->at(si, sj, sk);
                        if (lb != 0 && hidden[lb]) x = vmin;
                    }
                    sv->at(i, j, k) = x;
                }
        a.vol.cpuScalar = sv;
    }
}

static void draw_cpu(App& a, const Mat4& view, const Mat4& proj, int W, int H, bool interacting) {
    VolumeView& v = a.vol;
    int D = std::max(64, std::min(512, (int)std::lround(192 * v.quality)));
    cpu_data(a, D);
    if (v.mode == "label" && !v.cpuLabels) return;
    if (v.mode != "label" && !v.cpuScalar) return;
    // full image size (exports render tiles of a larger image)
    int FW = W, FH = H;
    float rect[4] = {0, 0, 1, 1};
    if (a.useProjOverride) {
        FW = a.viewW;
        FH = a.viewH;
        const Mat4& T = a.projOverride;
        double xl = (-1 - T.m[0][3]) / T.m[0][0], xr = (1 - T.m[0][3]) / T.m[0][0];
        double yb = (-1 - T.m[1][3]) / T.m[1][1], yt = (1 - T.m[1][3]) / T.m[1][1];
        rect[0] = (float)((xl + 1) * 0.5);
        rect[1] = (float)((yb + 1) * 0.5);
        rect[2] = (float)((xr - xl) * 0.5);
        rect[3] = (float)((yt - yb) * 0.5);
    }
    float sc = std::max(0.1f, std::min(1.f, v.resScale));
    if (interacting) sc *= 0.33f;
    int rw = std::max(8, (int)std::lround(FW * sc)), rh = std::max(8, (int)std::lround(FH * sc));
    dicom::TransferFunction tf;
    cpu_tf(a, tf);
    std::string key = camera_key(a, view_matrix(a.cam), Mat4()) + fmt("|%d|%d|%s|%s|%g|%g|%d|%d|%d|%g", rw, rh, v.cpuDataKey.c_str(), v.tfKey.c_str(),
                                                                 v.quality, v.opacity, (int)v.jitter, (int)v.shading, (int)a.roi.active,
                                                                 a.roi.lo.x + a.roi.hi.y * 3 + a.roi.hi.z * 7);
    for (auto& c : a.prj.cfg.classes) key += fmt("%d%d%d%d%.2f", c.color[0], c.color[1], c.color[2], (int)c.visible, c.opacity);
    key += fmt("|%d|%d|%.3f", a.cam.ortho ? 1 : 0, (int)a.prefs.fovDeg, a.cam.dist);
    if (key != v.cpuKey) {
        auto t0 = std::chrono::steady_clock::now();
        dicom::VRCamera cam;
        cam.perspective = !a.cam.ortho;
        cam.eye = a.cam.target + a.cam.back * a.cam.dist;
        cam.target = a.cam.target;
        cam.up = a.cam.up;
        cam.fovYDeg = a.prefs.fovDeg;
        cam.orthoHeightMm = 2.0 * a.cam.dist * std::tan(a.prefs.fovDeg * 3.14159265358979323846 / 360.0);
        dicom::VROptions o;
        o.width = rw;
        o.height = rh;
        o.stepVoxels = step_voxels(a) * (interacting ? 2.0 : 1.0);
        o.jitter = v.jitter;
        o.background[0] = o.background[1] = o.background[2] = o.background[3] = 0;
        if (a.roi.active) {
            o.clipBox = true;
            o.clipMin = a.roi.lo;
            o.clipMax = a.roi.hi;
        }
        double h = a.pl.slabMm * 0.5;
        switch (a.pl.clip) {
            case CLIP_ABOVE: o.clipPlanes.push_back({a.pl.c, a.pl.n}); break;
            case CLIP_BELOW: o.clipPlanes.push_back({a.pl.c, -a.pl.n}); break;
            case CLIP_SLAB:
                o.clipPlanes.push_back({a.pl.c - a.pl.n * h, a.pl.n});
                o.clipPlanes.push_back({a.pl.c + a.pl.n * h, -a.pl.n});
                break;
            case CLIP_GHOST: o.clipPlanes.push_back({a.pl.c, a.pl.ghostKeepAbove ? a.pl.n : -a.pl.n}); break;
            default: break;
        }
        dicom::Image img;
        std::string e;
        const dicom::VolumeF* S = v.cpuScalar.get();
        const dicom::LabelVolume* L = v.mode == "label" ? v.cpuLabels.get() : nullptr;
        if (!dicom::render_volume(S, L, tf, cam, o, img, &e)) {
            log(a, "volume (CPU): " + e);
            v.cpuKey = key;
            return;
        }
        // straight -> premultiplied for compositing
        for (size_t i = 0; i < (size_t)img.w * img.h; i++) {
            uint8_t* px = &img.data8[i * 4];
            for (int k = 0; k < 3; k++) px[k] = (uint8_t)((px[k] * px[3] + 127) / 255);
        }
        // the image rows are top-down; GL textures are bottom-up
        std::vector<uint8_t> flip(img.data8.size());
        for (int y = 0; y < img.h; y++) std::memcpy(&flip[(size_t)y * img.w * 4], &img.data8[(size_t)(img.h - 1 - y) * img.w * 4], (size_t)img.w * 4);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glBindTexture(GL_TEXTURE_2D, v.cpuTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img.w, img.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, flip.data());
        v.cpuW = img.w;
        v.cpuH = img.h;
        v.cpuKey = key;
        v.cpuLow = interacting;
        v.lastMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        v.renders++;
    }
    composite(a, v.cpuTex, rect);
    v.path = "cpu";
}

void volren_draw(App& a, const Mat4& view, const Mat4& proj, int W, int H) {
    VolumeView& v = a.vol;
    v.frame++;
    if (v.mode != "label") {
        std::string e;
        if (!resolve_tf(a, &e)) { v.path.clear(); return; }
    }
    std::string ck = camera_key(a, view, proj);
    double t = now_s();
    if (ck != v.camKey) {
        v.camKey = ck;
        v.lastChange = t;
    }
    bool interacting = !a.headless && !a.renderingExport && (t - v.lastChange) < 0.25;
    if (v.gpuOk && !v.forceCpu) draw_gpu(a, view, proj, W, H, interacting);
    else draw_cpu(a, view, proj, W, H, interacting);
}

// First visible volume sample along the pick ray (labels: visible class; scalar: TF opacity).
bool volren_pick(App& a, const Mat4& vp, int px, int py, int W, int H, Vec3& out) {
    Mat4 inv = vp.inverse();
    auto unp = [&](double nx, double ny, double nz) {
        double v[4] = {nx, ny, nz, 1.0}, o[4];
        for (int r = 0; r < 4; r++) o[r] = inv.m[r][0] * v[0] + inv.m[r][1] * v[1] + inv.m[r][2] * v[2] + inv.m[r][3] * v[3];
        return Vec3(o[0] / o[3], o[1] / o[3], o[2] / o[3]);
    };
    double nx = 2.0 * (px + 0.5) / W - 1.0, ny = 1.0 - 2.0 * (py + 0.5) / H;
    Vec3 p0 = unp(nx, ny, -1), p1 = unp(nx, ny, 1);
    double len = (p1 - p0).norm();
    if (len <= 0) return false;
    Vec3 d = (p1 - p0) / len;
    double step = 0.5;
    if (a.hasLabels) {
        Vec3 sp = a.prj.labels.spacing();
        step = 0.5 * std::min(sp.x, std::min(sp.y, sp.z));
    }
    dicom::Mat4 li = a.hasLabels ? a.prj.labels.lps2ijk() : dicom::Mat4();
    GrayEntry* g = cur_gray(a);
    dicom::Mat4 gi = g ? g->vol->lps2ijk() : dicom::Mat4();
    long n = std::min<long>((long)(len / step), 200000);
    for (long i = 0; i < n; i++) {
        Vec3 p = p0 + d * (i * step);
        if (a.roi.active && (p.x < a.roi.lo.x || p.y < a.roi.lo.y || p.z < a.roi.lo.z || p.x > a.roi.hi.x || p.y > a.roi.hi.y || p.z > a.roi.hi.z)) continue;
        double dd = plane_dist(a, p);
        if ((a.pl.clip == CLIP_ABOVE && dd < 0) || (a.pl.clip == CLIP_BELOW && dd > 0) || (a.pl.clip == CLIP_SLAB && std::fabs(dd) > a.pl.slabMm * 0.5)) continue;
        if (a.vol.mode == "label" && a.hasLabels) {
            Vec3 q = li.apply(p);
            int x = (int)std::lround(q.x), y = (int)std::lround(q.y), z = (int)std::lround(q.z);
            if (!a.prj.labels.inside(x, y, z)) continue;
            const dicom::TissueClass* c = a.prj.cfg.byId(a.prj.labels.at(x, y, z));
            if (c && c->id > 0 && c->visible && c->opacity > 0.001f) { out = p; return true; }
        } else if (g) {
            Vec3 q = gi.apply(p);
            if (!g->vol->inside((int)std::lround(q.x), (int)std::lround(q.y), (int)std::lround(q.z))) continue;
            float rgba[4];
            a.vol.tfCur.evalIntensity(g->vol->sampleLinear(q), rgba);
            if (rgba[3] > 0.05f) { out = p; return true; }
        }
    }
    return false;
}

// ------------------------------------------------------------------ commands
static bool flag_arg(Args v, size_t i, bool cur, bool& out) {
    if (v.size() <= i) { out = !cur; return true; }
    bool ok;
    out = parse_bool(v[i], cur, &ok);
    return ok;
}

static CmdResult c_view_display(App& a, Args v) {
    if (v.empty()) ERR("usage: view.display mesh|volume|hybrid|next");
    std::string s = lower(v[0]);
    if (s == "next") a.vol.display = (DisplayMode)(((int)a.vol.display + 1) % 3);
    else if (s == "mesh") a.vol.display = DISP_MESH;
    else if (s == "volume") a.vol.display = DISP_VOLUME;
    else if (s == "hybrid") a.vol.display = DISP_HYBRID;
    else ERR("usage: view.display mesh|volume|hybrid|next");
    if (a.vol.display != DISP_MESH && a.vol.mode == "label" && !a.hasLabels && !a.grays.empty()) a.vol.mode = "intensity";
    OKMSG("display %s%s", display_name(a.vol.display), a.vol.display != DISP_MESH && !volume_visible(a) ? " (no volume data for this mode)" : "");
}
static CmdResult c_volume_mode(App& a, Args v) {
    if (v.empty()) ERR("usage: volume.mode label|intensity|mip");
    std::string s = lower(v[0]);
    if (s != "label" && s != "intensity" && s != "mip") ERR("usage: volume.mode label|intensity|mip");
    if (s == "label" && !a.hasLabels) ERR("no label volume loaded: label volume rendering unavailable");
    if (s != "label" && a.grays.empty()) ERR("no intensity volume loaded");
    a.vol.mode = s;
    a.vol.tfKey.clear();
    if (s == "mip") {
        dicom::TransferFunction t;
        if (dicom::tf_preset(a.vol.tf, t) && t.mode != dicom::VRMode::MIP) a.vol.tf = "window";
    }
    OKMSG("volume mode %s", s.c_str());
}
static CmdResult c_volume_tf(App& a, Args v) {
    if (v.empty()) ERR("usage: volume.tf window|NAME|FILE.json (presets: %s)", [] {
        std::string l;
        for (auto& p : dicom::tf_preset_names()) l += (l.empty() ? "" : ",") + p;
        return l;
    }().c_str());
    std::string old = a.vol.tf;
    a.vol.tf = v[0];
    a.vol.tfKey.clear();
    dicom::TransferFunction t;
    bool preset = dicom::tf_preset(v[0], t);
    if (v[0] != "window" && !preset && !(v[0].size() > 5 && lower(v[0].substr(v[0].size() - 5)) == ".json")) {
        a.vol.tf = old;
        ERR("unknown transfer function %s", v[0].c_str());
    }
    if (preset) {
        if (t.mode == dicom::VRMode::Label) { a.vol.tf = old; if (!a.hasLabels) ERR("no labels loaded"); a.vol.mode = "label"; OKMSG("volume mode label"); }
        a.vol.mode = t.mode == dicom::VRMode::MIP ? "mip" : "intensity";
    }
    if (v[0].size() > 5 && lower(v[0].substr(v[0].size() - 5)) == ".json") {
        std::string e;
        if (!resolve_tf(a, &e)) { a.vol.tf = old; a.vol.tfKey.clear(); ERR("%s", e.c_str()); }
        a.vol.mode = a.vol.tfCur.mode == dicom::VRMode::MIP ? "mip" : a.vol.tfCur.mode == dicom::VRMode::Label ? "label" : "intensity";
    }
    OKMSG("transfer function %s (mode %s)", a.vol.tf.c_str(), a.vol.mode.c_str());
}
static CmdResult c_volume_quality(App& a, Args v) {
    if (v.empty()) ERR("usage: volume.quality low|medium|high|ultra|Q [RES_SCALE]  (step = 0.5/Q voxels)");
    std::string s = lower(v[0]);
    double q = 1, r = a.vol.resScale;
    if (s == "low") { q = 0.5; r = 0.5; }
    else if (s == "medium") { q = 1; r = 0.75; }
    else if (s == "high") { q = 2; r = 1; }
    else if (s == "ultra") { q = 4; r = 1; }
    else if (!parse_double(v[0], q) || q <= 0) ERR("usage: volume.quality low|medium|high|ultra|Q [RES_SCALE]");
    if (v.size() > 1 && (!parse_double(v[1], r) || r <= 0)) ERR("bad resolution scale %s", v[1].c_str());
    a.vol.quality = (float)std::max(0.1, std::min(8.0, q));
    a.vol.resScale = (float)std::max(0.1, std::min(1.0, r));
    a.prefs.volQuality = a.vol.quality;
    OKMSG("volume quality %g (step %.3g voxels), resolution %g", a.vol.quality, step_voxels(a), a.vol.resScale);
}
static CmdResult c_volume_opacity(App& a, Args v) {
    double d;
    if (v.empty() || !parse_double(v[0], d) || d < 0) ERR("usage: volume.opacity SCALE (0..4)");
    a.vol.opacity = (float)std::min(4.0, d);
    a.prefs.volOpacity = a.vol.opacity;
    OKMSG("volume opacity scale %g", a.vol.opacity);
}
static CmdResult c_volume_cpu(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.vol.forceCpu, nv)) ERR("usage: volume.cpu [0|1]");
    a.vol.forceCpu = nv;
    a.vol.cpuKey.clear();
    OKMSG("volume renderer %s", (nv || !a.vol.gpuOk) ? "CPU" : "GPU");
}
static CmdResult c_volume_jitter(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.vol.jitter, nv)) ERR("usage: volume.jitter [0|1]");
    a.vol.jitter = nv;
    OKMSG("volume jitter %d", nv ? 1 : 0);
}
static CmdResult c_volume_shading(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.vol.shading, nv)) ERR("usage: volume.shading [0|1]");
    a.vol.shading = nv;
    OKMSG("volume shading %d", nv ? 1 : 0);
}
static CmdResult c_volume_maskhidden(App& a, Args v) {
    bool nv;
    if (!flag_arg(v, 0, a.vol.maskHidden, nv)) ERR("usage: volume.maskhidden [0|1]");
    a.vol.maskHidden = nv;
    OKMSG("hidden tissues masked in intensity/MIP rendering: %d", nv ? 1 : 0);
}

const std::vector<CmdDef>& volume_commands() {
    static const std::vector<CmdDef> t = {
        {"view.display", "mesh|volume|hybrid|next", "display mode: surface meshes, volume rendering, or both (depth-correct)", c_view_display},
        {"volume.mode", "label|intensity|mip", "volume rendering mode: tissue colours, 1-D intensity TF, or maximum intensity projection", c_volume_mode},
        {"volume.tf", "window|NAME|FILE.json", "intensity transfer function: ramp over the current window, a preset (ct_bone, ...) or a TF JSON file", c_volume_tf},
        {"volume.quality", "low|medium|high|ultra|Q [RES]", "ray step 0.5/Q voxels and resolution scale RES (0.1..1)", c_volume_quality},
        {"volume.opacity", "SCALE", "global opacity factor of the volume rendering (0..4)", c_volume_opacity},
        {"volume.cpu", "[0|1]", "force the CPU ray caster (also --cpu-volume; automatic when the GL path is unavailable)", c_volume_cpu},
        {"volume.jitter", "[0|1]", "per-pixel ray start jitter (removes wood-grain artefacts)", c_volume_jitter},
        {"volume.shading", "[0|1]", "gradient (Blinn-Phong head light) shading", c_volume_shading},
        {"volume.maskhidden", "[0|1]", "hide samples of hidden tissues in intensity / MIP rendering", c_volume_maskhidden},
    };
    return t;
}

void volume_state_json(App& a, JV& j) {
    JV v = JV::obj();
    v.set("display", JV::str(display_name(a.vol.display)));
    v.set("mode", JV::str(a.vol.mode));
    v.set("tf", JV::str(a.vol.tf));
    v.set("tf_error", JV::str(a.vol.tfErr));
    v.set("quality", JV::num(a.vol.quality));
    v.set("step_voxels", JV::num(step_voxels(a)));
    v.set("res_scale", JV::num(a.vol.resScale));
    v.set("opacity", JV::num(a.vol.opacity));
    v.set("jitter", JV::boolean(a.vol.jitter));
    v.set("shading", JV::boolean(a.vol.shading));
    v.set("mask_hidden", JV::boolean(a.vol.maskHidden));
    v.set("cpu_forced", JV::boolean(a.vol.forceCpu));
    v.set("gpu_available", JV::boolean(a.vol.gpuOk));
    v.set("gpu_error", JV::str(a.vol.gpuErr));
    v.set("visible", JV::boolean(volume_visible(a)));
    v.set("path", JV::str(a.vol.path));
    v.set("renders", JV::num((double)a.vol.renders));
    v.set("cpu_last_ms", JV::num(a.vol.lastMs));
    v.set("cpu_size", JV::vec3(a.vol.cpuW, a.vol.cpuH, 0));
    JV r = JV::arr();
    r.push(JV::num(a.vol.tfRangeLo));
    r.push(JV::num(a.vol.tfRangeHi));
    v.set("tf_range", r);
    j.set("volume", v);
}

}  // namespace mv
