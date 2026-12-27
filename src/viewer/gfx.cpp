// gfx.cpp - OpenGL 3.3 core rendering: tissue meshes, slicing plane with capping, overlays.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <unordered_map>

#include "platform.h"
#include "app.h"
#include "imgui.h"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb/stb_image_write.h"
#pragma GCC diagnostic pop

namespace mv {

// ------------------------------------------------------------------ shaders
// Shader bodies are written in the common subset of GLSL 330 core and GLSL 150 (macOS):
// no layout qualifiers (attribute and output locations are bound before linking) and the
// #version line is injected at run time (App::glslHeader).
static const char* kMeshVS = R"GLSL(
in vec3 aPos;
in vec3 aNrm;
uniform mat4 uVP;
uniform mat4 uView;
uniform vec4 uPlane;   // n.xyz, w : signed distance d = dot(n,p)+w
uniform vec4 uClipA;   // clip0 = x*d + y ; clip1 = z*d + w
out vec3 vNrmV;
out vec3 vPosV;
out vec3 vW;
out float vD;
void main() {
    vec4 p = vec4(aPos, 1.0);
    vD = dot(uPlane.xyz, aPos) + uPlane.w;
    vW = aPos;
    gl_Position = uVP * p;
    vPosV = (uView * p).xyz;
    vNrmV = mat3(uView) * aNrm;
    gl_ClipDistance[0] = uClipA.x * vD + uClipA.y;
    gl_ClipDistance[1] = uClipA.z * vD + uClipA.w;
}
)GLSL";

static const char* kMeshFS = R"GLSL(
in vec3 vNrmV;
in vec3 vPosV;
in vec3 vW;
in float vD;
out vec4 frag;
uniform vec4 uColor;
uniform vec3 uKeyDir;
uniform vec3 uFillDir;
uniform vec4 uLight;   // key, fill, ambient, shininess
uniform float uSpec;
uniform int uOrtho;
uniform int uGhostSlab;
uniform float uHalf;
uniform int uRoi;
uniform vec3 uRoiMin;
uniform vec3 uRoiMax;
void main() {
    if (uGhostSlab == 1 && abs(vD) < uHalf) discard;
#ifdef DV_ROI
    // separate program variant: a second discard costs early depth testing on software GL
    if (uRoi == 1 && (any(lessThan(vW, uRoiMin)) || any(greaterThan(vW, uRoiMax)))) discard;
#endif
    vec3 N = normalize(vNrmV);
    vec3 V = (uOrtho == 1) ? vec3(0.0, 0.0, 1.0) : normalize(-vPosV);
    if (dot(N, V) < 0.0) N = -N;
    vec3 L1 = normalize(uKeyDir);
    vec3 L2 = normalize(uFillDir);
    float d1 = max(dot(N, L1), 0.0);
    float d2 = max(dot(N, L2), 0.0);
    float s1 = d1 > 0.0 ? pow(max(dot(N, normalize(L1 + V)), 0.0), uLight.w) : 0.0;
    float s2 = d2 > 0.0 ? pow(max(dot(N, normalize(L2 + V)), 0.0), uLight.w) : 0.0;
    vec3 c = uColor.rgb * (uLight.z + uLight.x * d1 + uLight.y * d2) +
             vec3(uSpec) * (uLight.x * s1 + uLight.y * s2);
    frag = vec4(min(c, vec3(1.0)), uColor.a);
}
)GLSL";

static const char* kCapVS = R"GLSL(
in vec3 aPos;
uniform mat4 uVP;
out vec3 vWorld;
void main() {
    vWorld = aPos;
    gl_Position = uVP * vec4(aPos, 1.0);
}
)GLSL";

static const char* kCapFS = R"GLSL(
in vec3 vWorld;
out vec4 frag;
uniform sampler3D uGray;
uniform sampler3D uLab;
uniform sampler2D uLut;
uniform sampler2D uBoneSet;  // 256x1: r > 0.5 = bone class (outline overlay)
uniform mat4 uTg;
uniform mat4 uTl;
uniform int uMode;      // 0 gray, 1 label, 2 blend
uniform int uHasGray;
uniform int uHasLab;
uniform int uDark;
uniform vec2 uWL;       // center, width in intensity units
uniform float uVmax;
uniform float uVmin;    // texel value 0 maps to uVmin (signed data, e.g. CT HU)
uniform float uBlend;
uniform int uMask;      // 1: gray/blend only where label != 0
uniform int uRoi;
uniform vec3 uRoiMin;
uniform vec3 uRoiMax;
uniform int uOutline;   // bone outline overlay
uniform vec3 uOutlineColor;
uniform float uOutlineW; // pixels
uniform int uEdge;      // edge-enhanced gray (unsharp mask)
uniform float uEdgeS;   // strength 0..2
uniform vec3 uPU;       // plane in-plane unit axes (world)
uniform vec3 uPV;
uniform float uVoxMm;   // in-plane sampling distance of the unsharp mask (mm)
bool inside(vec3 t) {
    return all(greaterThanEqual(t, vec3(0.0))) && all(lessThanEqual(t, vec3(1.0)));
}
int labAt(vec3 w) {
    vec3 t = (uTl * vec4(w, 1.0)).xyz;
    if (!inside(t)) return 0;
    return int(texture(uLab, t).r * 255.0 + 0.5);
}
bool boneAt(vec3 w) {
    return texelFetch(uBoneSet, ivec2(labAt(w), 0), 0).r > 0.5;
}
float winAt(vec3 w) {
    vec3 t = (uTg * vec4(w, 1.0)).xyz;
    float val = uVmin + texture(uGray, t).r * (uVmax - uVmin);
    return (val - (uWL.x - 0.5 * uWL.y)) / max(uWL.y, 1e-6);
}
void main() {
    vec3 dx = dFdx(vWorld), dy = dFdy(vWorld);
    if (uRoi == 1 && (any(lessThan(vWorld, uRoiMin - vec3(1e-3))) || any(greaterThan(vWorld, uRoiMax + vec3(1e-3))))) discard;
    vec3 tg = (uTg * vec4(vWorld, 1.0)).xyz;
    vec3 tl = (uTl * vec4(vWorld, 1.0)).xyz;
    bool ig = (uHasGray == 1) && inside(tg);
    bool il = (uHasLab == 1) && inside(tl);
    float g = 0.0;
    if (ig) {
        g = winAt(vWorld);
        if (uEdge == 1 && uEdgeS > 0.0) {
            float b = 0.0;
            for (int k = 0; k < 8; k++) {
                float an = 0.785398 * float(k);
                b += winAt(vWorld + (uPU * cos(an) + uPV * sin(an)) * uVoxMm);
            }
            g = g + uEdgeS * (g - b / 8.0);
        }
        g = clamp(g, 0.0, 1.0);
    }
    vec4 lc = vec4(0.0);
    bool lL0 = false;
    if (il) {
        int L = int(texture(uLab, tl).r * 255.0 + 0.5);
        lL0 = (L == 0);
        lc = texelFetch(uLut, ivec2(L, 0), 0);
    }
    vec3 col = vec3(g);
    bool outline = false;
    if (uOutline == 1 && uHasLab == 1 && boneAt(vWorld)) {
        for (int k = 0; k < 8 && !outline; k++) {
            float an = 0.785398 * float(k);
            vec3 o = dx * cos(an) + dy * sin(an);
            if (!boneAt(vWorld + o * uOutlineW) || !boneAt(vWorld + o * (0.5 * uOutlineW))) outline = true;
        }
    }
    if (outline) { frag = vec4(uOutlineColor, 1.0); return; }
    if (uMode != 1 && uMask == 1 && il && lL0) discard;
    if (uMode == 0) {
        if (!ig) discard;
    } else if (uMode == 1) {
        if (!il) discard;
        if (lc.a < 0.004) {
            if (uDark == 1) col = vec3(0.04); else discard;
        } else col = lc.rgb;
    } else {
        if (!ig && !il) discard;
        if (lc.a >= 0.004) col = mix(col, lc.rgb, uBlend * lc.a);
    }
    frag = vec4(col, 1.0);
}
)GLSL";

static const char* kLineVS = R"GLSL(
in vec3 aPos;
in vec4 aCol;
uniform mat4 uVP;
out vec4 vCol;
void main() {
    vCol = aCol;
    gl_Position = uVP * vec4(aPos, 1.0);
}
)GLSL";

static const char* kLineFS = R"GLSL(
in vec4 vCol;
out vec4 frag;
void main() { frag = vCol; }
)GLSL";

// Full-screen triangle from gl_VertexID (no attributes); copies / composites a texture.
static const char* kQuadVS = R"GLSL(
out vec2 vUV;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUV = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";
static const char* kQuadFS = R"GLSL(
in vec2 vUV;
out vec4 frag;
uniform sampler2D uTex;
void main() { frag = texture(uTex, vUV); }
)GLSL";

static GLuint compile(GLenum type, const std::string& header, const char* src, std::string* err) {
    GLuint s = glCreateShader(type);
    const char* parts[2] = {header.c_str(), src};
    glShaderSource(s, 2, parts, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[4096];
        glGetShaderInfoLog(s, sizeof buf, nullptr, buf);
        if (err) *err += std::string("shader compile: ") + buf;
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint gfx_make_program(App& app, const char* vs, const char* fs, std::string* err) {
    GLuint a = compile(GL_VERTEX_SHADER, app.glslHeader, vs, err), b = compile(GL_FRAGMENT_SHADER, app.glslHeader, fs, err);
    if (!a || !b) {
        if (a) glDeleteShader(a);
        if (b) glDeleteShader(b);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, a);
    glAttachShader(p, b);
    glBindAttribLocation(p, 0, "aPos");
    glBindAttribLocation(p, 1, "aNrm");
    glBindAttribLocation(p, 1, "aCol");
    glBindFragDataLocation(p, 0, "frag");
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    glDeleteShader(a);
    glDeleteShader(b);
    if (!ok) {
        char buf[4096];
        glGetProgramInfoLog(p, sizeof buf, nullptr, buf);
        if (err) *err += std::string("program link: ") + buf;
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

GLint gfx_uniform(GLuint p, const char* n) { return glGetUniformLocation(p, n); }
static GLint U(GLuint p, const char* n) { return glGetUniformLocation(p, n); }

void gfx_set_mat4(GLint loc, const Mat4& m) {
    float f[16];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) f[c * 4 + r] = (float)m.m[r][c];
    glUniformMatrix4fv(loc, 1, GL_FALSE, f);
}
static void setM(GLint loc, const Mat4& m) { gfx_set_mat4(loc, m); }

static GLuint g_progQuad = 0, g_quadEmptyVao = 0;

void gfx_draw_texture(App& a, GLuint tex, int blend) {
    (void)a;
    glUseProgram(g_progQuad);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(U(g_progQuad, "uTex"), 0);
    glDisable(GL_DEPTH_TEST);
    if (blend == 1) {   // premultiplied over
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    } else glDisable(GL_BLEND);
    glBindVertexArray(g_quadEmptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

// ------------------------------------------------------------------ init
bool gfx_init(App& a, std::string* err) {
    const char* r = (const char*)glGetString(GL_RENDERER);
    const char* v = (const char*)glGetString(GL_VERSION);
    a.glRenderer = r ? r : "?";
    a.glVersion = v ? v : "?";
    GLint mt = 512;
    glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &mt);
    a.maxTex3D = mt;
    if (const char* e = std::getenv("DICOMVIEW_MAX_TEX")) {
        int x = std::atoi(e);
        if (x >= 16) a.maxTex3D = std::min(a.maxTex3D, x);
    }
    GLint rb = 4096, vp[2] = {4096, 4096};
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &rb);
    glGetIntegerv(GL_MAX_VIEWPORT_DIMS, vp);
    a.maxRenderbuffer = rb;
    a.maxViewport[0] = vp[0];
    a.maxViewport[1] = vp[1];
    std::string e;
    a.progMesh = gfx_make_program(a, kMeshVS, kMeshFS, &e);
    {
        std::string roiFs = std::string("#define DV_ROI\n") + kMeshFS;
        a.progMeshRoi = gfx_make_program(a, kMeshVS, roiFs.c_str(), &e);
    }
    a.progCap = gfx_make_program(a, kCapVS, kCapFS, &e);
    a.progLine = gfx_make_program(a, kLineVS, kLineFS, &e);
    g_progQuad = gfx_make_program(a, kQuadVS, kQuadFS, &e);
    if (!a.progMesh || !a.progMeshRoi || !a.progCap || !a.progLine || !g_progQuad) {
        if (err) *err = e;
        return false;
    }
    glGenVertexArrays(1, &g_quadEmptyVao);
    glGenVertexArrays(1, &a.lineVao);
    glGenBuffers(1, &a.lineVbo);
    glBindVertexArray(a.lineVao);
    glBindBuffer(GL_ARRAY_BUFFER, a.lineVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, (void*)12);
    glGenVertexArrays(1, &a.quadVao);
    glGenBuffers(1, &a.quadVbo);
    glBindVertexArray(a.quadVao);
    glBindBuffer(GL_ARRAY_BUFFER, a.quadVbo);
    glBufferData(GL_ARRAY_BUFFER, 4 * 3 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void*)0);
    glBindVertexArray(0);

    glGenTextures(1, &a.lutTex);
    glBindTexture(GL_TEXTURE_2D, a.lutTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &a.boneSetTex);
    glBindTexture(GL_TEXTURE_2D, a.boneSetTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 256, 1, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glGenTextures(1, &a.insetTex);
    glBindTexture(GL_TEXTURE_2D, a.insetTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, a.insetRes, a.insetRes, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenRenderbuffers(1, &a.insetDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, a.insetDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, a.insetRes, a.insetRes);
    glGenFramebuffers(1, &a.insetFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, a.insetFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a.insetTex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, a.insetDepth);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    std::string ve;
    if (!volren_init(a, &ve)) {
        a.vol.gpuOk = false;
        a.vol.gpuErr = ve;
        if (a.verbose) std::fprintf(stderr, "[dicomview] GPU volume renderer unavailable (CPU fallback): %s\n", ve.c_str());
    }
    return true;
}

void gfx_shutdown(App& a) {
    for (auto& g : a.gm) {
        glDeleteBuffers(1, &g.vbo);
        glDeleteBuffers(1, &g.ebo);
        glDeleteVertexArrays(1, &g.vao);
    }
    a.gm.clear();
}

void gfx_make_target(App& a, int w, int h) {
    if (a.tgtFbo && a.fbW == w && a.fbH == h) return;
    if (a.tgtFbo) {
        glDeleteFramebuffers(1, &a.tgtFbo);
        glDeleteTextures(1, &a.tgtColor);
        glDeleteRenderbuffers(1, &a.tgtDepth);
    }
    a.fbW = w;
    a.fbH = h;
    glGenTextures(1, &a.tgtColor);
    glBindTexture(GL_TEXTURE_2D, a.tgtColor);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glGenRenderbuffers(1, &a.tgtDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, a.tgtDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glGenFramebuffers(1, &a.tgtFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, a.tgtFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, a.tgtColor, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, a.tgtDepth);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// ------------------------------------------------------------------ display decimation (vertex clustering)
static void decimate_cluster(const dicom::Mesh& m, size_t target, std::vector<float>& pos, std::vector<float>& nrm,
                             std::vector<uint32_t>& idx) {
    size_t nv = m.vertexCount();
    Vec3 lo(1e30, 1e30, 1e30), hi(-1e30, -1e30, -1e30);
    for (size_t i = 0; i < nv; i++)
        for (int k = 0; k < 3; k++) {
            lo[k] = std::min(lo[k], (double)m.pos[i * 3 + (size_t)k]);
            hi[k] = std::max(hi[k], (double)m.pos[i * 3 + (size_t)k]);
        }
    Vec3 ext = hi - lo;
    double vol = std::max(1e-9, ext.x * ext.y * ext.z);
    double surf = std::max(1e-9, std::pow(vol, 2.0 / 3.0));
    double cell = std::sqrt(surf * (double)m.triangleCount() / (double)target / (double)m.triangleCount() * 8.0);
    cell = std::max(cell, 1e-3);
    for (int iter = 0; iter < 8; iter++) {
        std::unordered_map<uint64_t, uint32_t> map;
        map.reserve(nv / 4 + 16);
        std::vector<uint32_t> remap(nv);
        std::vector<double> sp, sn;
        std::vector<uint32_t> cnt;
        for (size_t i = 0; i < nv; i++) {
            uint64_t ix = (uint64_t)((m.pos[i * 3] - lo.x) / cell), iy = (uint64_t)((m.pos[i * 3 + 1] - lo.y) / cell),
                     iz = (uint64_t)((m.pos[i * 3 + 2] - lo.z) / cell);
            uint64_t key = (ix & 0x1FFFFF) | ((iy & 0x1FFFFF) << 21) | ((iz & 0x1FFFFF) << 42);
            auto it = map.find(key);
            uint32_t id;
            if (it == map.end()) {
                id = (uint32_t)cnt.size();
                map[key] = id;
                cnt.push_back(0);
                for (int k = 0; k < 3; k++) { sp.push_back(0); sn.push_back(0); }
            } else id = it->second;
            remap[i] = id;
            cnt[id]++;
            for (size_t k = 0; k < 3; k++) {
                sp[id * 3 + k] += m.pos[i * 3 + k];
                sn[id * 3 + k] += m.nrm[i * 3 + k];
            }
        }
        std::vector<uint32_t> out;
        out.reserve(m.idx.size() / 2);
        for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
            uint32_t a = remap[m.idx[t]], b = remap[m.idx[t + 1]], c = remap[m.idx[t + 2]];
            if (a == b || b == c || a == c) continue;
            out.push_back(a); out.push_back(b); out.push_back(c);
        }
        size_t tris = out.size() / 3;
        bool last = iter == 7 || (tris <= target * 1.25 && tris >= target * 0.5);
        if (last || tris == 0) {
            if (tris == 0 && iter < 7) { cell *= 0.7; continue; }
            pos.resize(cnt.size() * 3);
            nrm.resize(cnt.size() * 3);
            for (size_t i = 0; i < cnt.size(); i++) {
                for (size_t k = 0; k < 3; k++) pos[i * 3 + k] = (float)(sp[i * 3 + k] / cnt[i]);
                double nx = sn[i * 3], ny = sn[i * 3 + 1], nz = sn[i * 3 + 2];
                double l = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (l < 1e-12) { nx = 0; ny = 0; nz = 1; l = 1; }
                nrm[i * 3] = (float)(nx / l); nrm[i * 3 + 1] = (float)(ny / l); nrm[i * 3 + 2] = (float)(nz / l);
            }
            idx.swap(out);
            return;
        }
        cell *= std::pow((double)tris / (double)target, 1.0 / 2.0);
    }
}

void upload_one_mesh(App& a, const dicom::Mesh& m) {
    GpuMesh g;
    g.label = m.label;
    g.name = m.name;
    g.fullTris = m.triangleCount();
    size_t nv = m.vertexCount();
    Vec3 lo(1e30, 1e30, 1e30), hi(-1e30, -1e30, -1e30), cen;
    for (size_t i = 0; i < nv; i++) {
        for (size_t k = 0; k < 3; k++) {
            lo[(int)k] = std::min(lo[(int)k], (double)m.pos[i * 3 + k]);
            hi[(int)k] = std::max(hi[(int)k], (double)m.pos[i * 3 + k]);
        }
        cen = cen + Vec3(m.pos[i * 3], m.pos[i * 3 + 1], m.pos[i * 3 + 2]);
    }
    if (nv) cen = cen / (double)nv; else { lo = hi = Vec3(); }
    g.bmin = lo; g.bmax = hi; g.centroid = cen;
    const std::vector<float>* P = &m.pos;
    const std::vector<float>* N = &m.nrm;
    const std::vector<uint32_t>* I = &m.idx;
    std::vector<float> dp, dn;
    std::vector<uint32_t> di;
    size_t totalNow = 0;
    for (auto& e : a.prj.meshes) totalNow += e.triangleCount();
    if (a.totalFullTris == 0) a.totalFullTris = totalNow;
    size_t maxT = (size_t)a.prefs.maxDisplayTris;
    if (a.totalFullTris > maxT && g.fullTris > 20000) {
        size_t target = (size_t)((double)g.fullTris * (double)maxT / (double)a.totalFullTris);
        target = std::max<size_t>(target, 10000);
        decimate_cluster(m, target, dp, dn, di);
        if (!di.empty()) { P = &dp; N = &dn; I = &di; }
    }
    g.dispTris = I->size() / 3;
    g.nIdx = (int)I->size();
    std::vector<float> inter(P->size() * 2);
    size_t n = P->size() / 3;
    bool haveN = N->size() == P->size();
    for (size_t i = 0; i < n; i++) {
        for (size_t k = 0; k < 3; k++) {
            inter[i * 6 + k] = (*P)[i * 3 + k];
            inter[i * 6 + 3 + k] = haveN ? (*N)[i * 3 + k] : (k == 2 ? 1.f : 0.f);
        }
    }
    glGenVertexArrays(1, &g.vao);
    glGenBuffers(1, &g.vbo);
    glGenBuffers(1, &g.ebo);
    glBindVertexArray(g.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(inter.size() * sizeof(float)), inter.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(I->size() * sizeof(uint32_t)), I->data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void*)12);
    glBindVertexArray(0);
    // replace existing mesh with the same label
    for (auto& e : a.gm)
        if (e.label == g.label && e.name == g.name) {
            glDeleteBuffers(1, &e.vbo);
            glDeleteBuffers(1, &e.ebo);
            glDeleteVertexArrays(1, &e.vao);
            e = g;
            return;
        }
    a.gm.push_back(g);
}

// ------------------------------------------------------------------ volume textures
static Mat4 make_w2t(const dicom::Mat4& ijk2lps, int nx, int ny, int nz) {
    Mat4 inv = ijk2lps.inverse();
    Mat4 T;
    T.m[0][0] = 1.0 / nx; T.m[1][1] = 1.0 / ny; T.m[2][2] = 1.0 / nz;
    T.m[0][3] = 0.5 / nx; T.m[1][3] = 0.5 / ny; T.m[2][3] = 0.5 / nz;
    return T * inv;
}

static int stride_for(const App& a, int nx, int ny, int nz) {
    int mx = std::max(nx, std::max(ny, nz));
    return std::max(1, (mx + a.maxTex3D - 1) / a.maxTex3D);
}

void gfx_update_textures(App& a) {
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // gray
    GrayEntry* g = cur_gray(a);
    std::string key = g ? (g->name + ":" + std::to_string((size_t)g->vol) + ":" + std::to_string(g->vol->size())) : "";
    if (key != a.grayTex.key) {
        a.grayTex.key = key;
        if (a.grayTex.id) { glDeleteTextures(1, &a.grayTex.id); a.grayTex.id = 0; }
        if (g && g->vol && !g->vol->empty()) {
            const dicom::VolumeF& v = *g->vol;
            ensure_gray_stats(*g);
            int s = stride_for(a, v.nx, v.ny, v.nz);
            int nx = (v.nx + s - 1) / s, ny = (v.ny + s - 1) / s, nz = (v.nz + s - 1) / s;
            std::vector<uint16_t> buf((size_t)nx * ny * nz);
            // R16 with offset: texel = (x - vmin) / (vmax - vmin). vmin = 0 for non-negative
            // data (MR), so MR textures are unchanged; NaN (no data) maps to vmin.
            float vmin = std::min(0.f, g->vmin);
            float vmax = std::max(g->vmax, vmin + 1e-6f);
            float span = vmax - vmin;
            for (int k = 0; k < nz; k++)
                for (int j = 0; j < ny; j++)
                    for (int i = 0; i < nx; i++) {
                        float x = v.at(std::min(i * s, v.nx - 1), std::min(j * s, v.ny - 1), std::min(k * s, v.nz - 1));
                        if (!(x > vmin)) x = vmin;
                        buf[((size_t)k * ny + j) * nx + i] =
                            (uint16_t)std::lround(std::min(1.0f, (x - vmin) / span) * 65535.0f);
                    }
            glGenTextures(1, &a.grayTex.id);
            glBindTexture(GL_TEXTURE_3D, a.grayTex.id);
            glTexImage3D(GL_TEXTURE_3D, 0, GL_R16, nx, ny, nz, 0, GL_RED, GL_UNSIGNED_SHORT, buf.data());
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            a.grayTex.w2t = make_w2t(v.ijk2lps, v.nx, v.ny, v.nz);
            a.grayTex.vmax = vmax;
            a.grayTex.vmin = vmin;
            a.grayTex.dims[0] = nx; a.grayTex.dims[1] = ny; a.grayTex.dims[2] = nz;
        }
    }
    // labels
    std::string lkey = a.hasLabels ? ("L" + std::to_string(a.labelVersion) + ":" + std::to_string(a.prj.labels.size())) : "";
    if (lkey == a.labTex.key && a.labSub.pending && a.labTex.id) {
        // partial upload of the voxel box changed by brush dabs
        a.labSub.pending = false;
        const dicom::LabelVolume& v = a.prj.labels;
        int s = stride_for(a, v.nx, v.ny, v.nz);
        int lo[3], hi[3];
        for (int q = 0; q < 3; q++) { lo[q] = a.labSub.lo[q] / s; hi[q] = a.labSub.hi[q] / s; }
        int dx = hi[0] - lo[0] + 1, dy = hi[1] - lo[1] + 1, dz = hi[2] - lo[2] + 1;
        if (dx > 0 && dy > 0 && dz > 0) {
            std::vector<uint8_t> buf((size_t)dx * dy * dz);
            for (int k = 0; k < dz; k++)
                for (int j = 0; j < dy; j++)
                    for (int i = 0; i < dx; i++)
                        buf[((size_t)k * dy + j) * dx + i] = v.at(std::min((lo[0] + i) * s, v.nx - 1), std::min((lo[1] + j) * s, v.ny - 1),
                                                                  std::min((lo[2] + k) * s, v.nz - 1));
            glBindTexture(GL_TEXTURE_3D, a.labTex.id);
            glTexSubImage3D(GL_TEXTURE_3D, 0, lo[0], lo[1], lo[2], dx, dy, dz, GL_RED, GL_UNSIGNED_BYTE, buf.data());
        }
    }
    if (lkey != a.labTex.key) {
        a.labSub.pending = false;
        a.labTex.key = lkey;
        if (a.labTex.id) { glDeleteTextures(1, &a.labTex.id); a.labTex.id = 0; }
        if (a.hasLabels) {
            const dicom::LabelVolume& v = a.prj.labels;
            int s = stride_for(a, v.nx, v.ny, v.nz);
            int nx = (v.nx + s - 1) / s, ny = (v.ny + s - 1) / s, nz = (v.nz + s - 1) / s;
            const uint8_t* src = v.data.data();
            std::vector<uint8_t> buf;
            if (s > 1) {
                buf.resize((size_t)nx * ny * nz);
                for (int k = 0; k < nz; k++)
                    for (int j = 0; j < ny; j++)
                        for (int i = 0; i < nx; i++)
                            buf[((size_t)k * ny + j) * nx + i] = v.at(std::min(i * s, v.nx - 1), std::min(j * s, v.ny - 1), std::min(k * s, v.nz - 1));
                src = buf.data();
            }
            glGenTextures(1, &a.labTex.id);
            glBindTexture(GL_TEXTURE_3D, a.labTex.id);
            glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, nx, ny, nz, 0, GL_RED, GL_UNSIGNED_BYTE, src);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            a.labTex.w2t = make_w2t(v.ijk2lps, v.nx, v.ny, v.nz);
            a.labTex.dims[0] = nx; a.labTex.dims[1] = ny; a.labTex.dims[2] = nz;
        }
    }
    if (a.lutDirty) {
        a.lutDirty = false;
        uint8_t lut[256 * 4];
        std::memset(lut, 0, sizeof lut);
        for (auto& c : a.prj.cfg.classes) {
            if (c.id <= 0 || c.id > 255) continue;
            lut[c.id * 4 + 0] = c.color[0];
            lut[c.id * 4 + 1] = c.color[1];
            lut[c.id * 4 + 2] = c.color[2];
            lut[c.id * 4 + 3] = c.visible ? (uint8_t)std::lround(std::max(0.f, std::min(1.f, c.opacity)) * 255.f) : 0;
            if (c.visible && lut[c.id * 4 + 3] == 0) lut[c.id * 4 + 3] = 0;
        }
        glBindTexture(GL_TEXTURE_2D, a.lutTex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, lut);
    }
    {   // bone class set of the outline overlay
        std::vector<int> ids = bone_class_ids(a);
        std::string key = a.prefs.boneOutlineClasses + "|";
        for (int id : ids) key += std::to_string(id) + ",";
        if (key != a.boneSetKey) {
            a.boneSetKey = key;
            uint8_t set[256];
            std::memset(set, 0, sizeof set);
            for (int id : ids)
                if (id > 0 && id < 256) set[id] = 255;
            glBindTexture(GL_TEXTURE_2D, a.boneSetTex);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RED, GL_UNSIGNED_BYTE, set);
        }
    }
}

bool gray_available(const App& a) { return a.grayTex.id != 0; }

// ------------------------------------------------------------------ plane helpers
static double scene_half(const App& a) { return 1.05 * (a.sceneRadius + (a.pl.c - a.sceneCenter).norm()); }

double inset_extent(const App& a) {
    if (a.prefs.insetMm > 0) return a.prefs.insetMm;
    return 2.0 * a.sceneRadius * 1.02;
}

Vec3 inset_to_world(const App& a, double nx, double ny) {
    double L = inset_extent(a);
    return a.pl.c + a.pl.u * ((nx - 0.5) * L) + a.pl.v * ((0.5 - ny) * L);
}

static void cap_quad(const App& a, const Vec3& c, double half, float q[12]) {
    Vec3 p[4] = {c - a.pl.u * half - a.pl.v * half, c + a.pl.u * half - a.pl.v * half,
                 c + a.pl.u * half + a.pl.v * half, c - a.pl.u * half + a.pl.v * half};
    for (int i = 0; i < 4; i++) { q[i * 3] = (float)p[i].x; q[i * 3 + 1] = (float)p[i].y; q[i * 3 + 2] = (float)p[i].z; }
}

bool body_mask_active(App& a) {
    if (!a.prefs.maskBody || !a.hasLabels) return false;
    if (a.maskVersion != a.labelVersion) {   // a label volume that is (almost) empty is not a usable body mask
        size_t nz = 0;
        for (uint8_t v : a.prj.labels.data) nz += v != 0;
        a.maskUsable = a.prj.labels.size() > 0 && (double)nz / (double)a.prj.labels.size() >= 0.02;
        a.maskVersion = a.labelVersion;
    }
    return a.maskUsable;
}

bool meshes_shown(const App& a) { return a.ui.meshes && a.vol.display != DISP_VOLUME; }

static bool cap_visible(const App& a) {
    if (!gray_available(a) && !a.labTex.id) return false;
    if (a.pl.capMode == 0) return false;
    if (a.pl.capMode == 2) return true;
    if (!a.ui.meshes) return true;
    if (a.vol.display == DISP_VOLUME) return a.pl.clip != CLIP_OFF;
    if (a.gm.empty()) return true;       // volume only: always show the image
    return a.pl.clip != CLIP_OFF;
}

static void set_roi_uniforms(App& a, GLuint p) {
    glUniform1i(U(p, "uRoi"), a.roi.active ? 1 : 0);
    glUniform3f(U(p, "uRoiMin"), (float)a.roi.lo.x, (float)a.roi.lo.y, (float)a.roi.lo.z);
    glUniform3f(U(p, "uRoiMax"), (float)a.roi.hi.x, (float)a.roi.hi.y, (float)a.roi.hi.z);
}

static double gray_inplane_mm(App& a) {
    GrayEntry* g = cur_gray(a);
    if (!g || !g->vol) return 1.0;
    Vec3 sp = g->vol->spacing();
    double s = std::min(sp.x, std::min(sp.y, sp.z));
    int st = std::max(1, a.grayTex.dims[0] > 0 ? (g->vol->nx + a.grayTex.dims[0] - 1) / a.grayTex.dims[0] : 1);
    return 1.5 * s * st;
}

static void draw_cap(App& a, const Mat4& vp, const Vec3& center, double half) {
    glUseProgram(a.progCap);
    setM(U(a.progCap, "uVP"), vp);
    setM(U(a.progCap, "uTg"), a.grayTex.w2t);
    setM(U(a.progCap, "uTl"), a.labTex.w2t);
    SliceMode sm = a.pl.slice;
    int hasG = a.grayTex.id ? 1 : 0, hasL = a.labTex.id ? 1 : 0;
    if (sm == SL_GRAY && !hasG && hasL) sm = SL_LABEL;
    glUniform1i(U(a.progCap, "uMode"), (int)sm);
    glUniform1i(U(a.progCap, "uHasGray"), hasG);
    glUniform1i(U(a.progCap, "uHasLab"), hasL);
    glUniform1i(U(a.progCap, "uDark"), a.prefs.hiddenDark ? 1 : 0);
    GrayEntry* g = cur_gray(a);
    float wc = 0.5f, ww = 1.f;
    if (g) { ensure_gray_stats(*g); wc = g->wc; ww = g->ww; }
    glUniform2f(U(a.progCap, "uWL"), wc, ww);
    glUniform1f(U(a.progCap, "uVmax"), a.grayTex.vmax);
    glUniform1f(U(a.progCap, "uVmin"), a.grayTex.vmin);
    glUniform1f(U(a.progCap, "uBlend"), a.pl.blend);
    glUniform1i(U(a.progCap, "uMask"), body_mask_active(a) ? 1 : 0);
    set_roi_uniforms(a, a.progCap);
    glUniform1i(U(a.progCap, "uOutline"), a.prefs.boneOutline && hasL ? 1 : 0);
    glUniform3f(U(a.progCap, "uOutlineColor"), a.prefs.boneOutlineColor[0], a.prefs.boneOutlineColor[1], a.prefs.boneOutlineColor[2]);
    glUniform1f(U(a.progCap, "uOutlineW"), std::max(0.5f, a.prefs.boneOutlineWidth));
    glUniform1i(U(a.progCap, "uEdge"), a.prefs.boneEdge && hasG ? 1 : 0);
    glUniform1f(U(a.progCap, "uEdgeS"), std::max(0.f, std::min(2.f, a.prefs.boneEdgeStrength)));
    glUniform3f(U(a.progCap, "uPU"), (float)a.pl.u.x, (float)a.pl.u.y, (float)a.pl.u.z);
    glUniform3f(U(a.progCap, "uPV"), (float)a.pl.v.x, (float)a.pl.v.y, (float)a.pl.v.z);
    glUniform1f(U(a.progCap, "uVoxMm"), (float)gray_inplane_mm(a));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, a.grayTex.id);
    glUniform1i(U(a.progCap, "uGray"), 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_3D, a.labTex.id);
    glUniform1i(U(a.progCap, "uLab"), 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, a.lutTex);
    glUniform1i(U(a.progCap, "uLut"), 2);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, a.boneSetTex);
    glUniform1i(U(a.progCap, "uBoneSet"), 3);
    glActiveTexture(GL_TEXTURE0);
    float q[12];
    cap_quad(a, center, half, q);
    glBindVertexArray(a.quadVao);
    glBindBuffer(GL_ARRAY_BUFFER, a.quadVbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof q, q);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindVertexArray(0);
}

struct LineBatch {
    std::vector<float> v;
    void add(const Vec3& p, const Vec3& q, const float c[4]) {
        const Vec3* pp[2] = {&p, &q};
        for (auto* x : pp) {
            v.push_back((float)x->x); v.push_back((float)x->y); v.push_back((float)x->z);
            for (int i = 0; i < 4; i++) v.push_back(c[i]);
        }
    }
};

static void draw_lines(App& a, const Mat4& vp, const LineBatch& lb) {
    if (lb.v.empty()) return;
    glUseProgram(a.progLine);
    setM(U(a.progLine, "uVP"), vp);
    glBindVertexArray(a.lineVao);
    glBindBuffer(GL_ARRAY_BUFFER, a.lineVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(lb.v.size() * sizeof(float)), lb.v.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_LINES, 0, (GLsizei)(lb.v.size() / 7));
    glBindVertexArray(0);
}

// intersection polygon of plane with the reference volume box (world mm); empty if no volume
static std::vector<Vec3> plane_polygon(const App& a) {
    std::vector<Vec3> pts;
    if (a.volCorners.size() != 8) return pts;
    static const int E[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (auto& e : E) {
        Vec3 p = a.volCorners[(size_t)e[0]], q = a.volCorners[(size_t)e[1]];
        double dp = plane_dist(a, p), dq = plane_dist(a, q);
        if ((dp > 0) == (dq > 0)) continue;
        double t = dp / (dp - dq);
        pts.push_back(p + (q - p) * t);
    }
    if (pts.size() < 3) return std::vector<Vec3>();
    Vec3 cen;
    for (auto& p : pts) cen = cen + p;
    cen = cen / (double)pts.size();
    std::sort(pts.begin(), pts.end(), [&](const Vec3& x, const Vec3& y) {
        return std::atan2((x - cen).dot(a.pl.v), (x - cen).dot(a.pl.u)) < std::atan2((y - cen).dot(a.pl.v), (y - cen).dot(a.pl.u));
    });
    return pts;
}

// ------------------------------------------------------------------ scene
static void set_clip_uniforms(App& a, GLuint prog, double sa, double ba, double sb, double bb) {
    glUniform4f(U(prog, "uPlane"), (float)a.pl.n.x, (float)a.pl.n.y, (float)a.pl.n.z, (float)(-a.pl.n.dot(a.pl.c)));
    glUniform4f(U(prog, "uClipA"), (float)sa, (float)ba, (float)sb, (float)bb);
}

static void clip_params(const App& a, bool ghostPass, double out[4], int& ghostSlab) {
    // out = sa, ba, sb, bb
    ghostSlab = 0;
    double h = a.pl.slabMm * 0.5;
    double sa = 0, ba = 1, sb = 0, bb = 1;
    switch (a.pl.clip) {
        case CLIP_OFF: if (ghostPass) { sa = -1; ba = -1; } break;   // nothing to ghost
        case CLIP_ABOVE: sa = ghostPass ? -1 : 1; ba = 0; break;
        case CLIP_BELOW: sa = ghostPass ? 1 : -1; ba = 0; break;
        case CLIP_GHOST: {
            bool above = a.pl.ghostKeepAbove;
            bool kept = !ghostPass;
            sa = (above == kept) ? 1 : -1;
            ba = 0;
            break;
        }
        case CLIP_SLAB:
            if (!ghostPass) { sa = 1; ba = h; sb = -1; bb = h; }
            else { ghostSlab = 1; }
            break;
    }
    out[0] = sa; out[1] = ba; out[2] = sb; out[3] = bb;
}

static bool g_pickPass = false;

// part: 0 everything, 1 opaque meshes + cap, 2 transparent meshes only
static void draw_meshes(App& a, const Mat4& view, const Mat4& vp, bool ghostPass, int part = 0) {
    GLuint p = a.roi.active ? a.progMeshRoi : a.progMesh;
    glUseProgram(p);
    setM(U(p, "uVP"), vp);
    setM(U(p, "uView"), view);
    double cp[4];
    int ghostSlab;
    clip_params(a, ghostPass, cp, ghostSlab);
    set_clip_uniforms(a, p, cp[0], cp[1], cp[2], cp[3]);
    set_roi_uniforms(a, p);
    glUniform1i(U(p, "uGhostSlab"), ghostSlab);
    glUniform1f(U(p, "uHalf"), a.pl.slabMm * 0.5f);
    Vec3 kd(a.prefs.keyDir[0], a.prefs.keyDir[1], a.prefs.keyDir[2]), fd(a.prefs.fillDir[0], a.prefs.fillDir[1], a.prefs.fillDir[2]);
    if (kd.norm() < 1e-6) kd = Vec3(0, 0, 1);
    if (fd.norm() < 1e-6) fd = Vec3(0, 0, 1);
    kd = kd.normalized(); fd = fd.normalized();
    glUniform3f(U(p, "uKeyDir"), (float)kd.x, (float)kd.y, (float)kd.z);
    glUniform3f(U(p, "uFillDir"), (float)fd.x, (float)fd.y, (float)fd.z);
    glUniform4f(U(p, "uLight"), a.prefs.lightKey, a.prefs.lightFill, a.prefs.ambient, a.prefs.shininess);
    glUniform1f(U(p, "uSpec"), a.prefs.specular);
    glUniform1i(U(p, "uOrtho"), a.cam.ortho ? 1 : 0);

    struct Item { const GpuMesh* g; float rgb[3]; float alpha; double depth; };
    std::vector<Item> opaque, trans;
    Vec3 eye = a.cam.target + a.cam.back * a.cam.dist;
    for (auto& g : a.gm) {
        if (g.nIdx == 0) continue;
        const dicom::TissueClass* c = a.prj.cfg.byId(g.label);
        if (!c) c = a.prj.cfg.byName(g.name);
        Item it;
        it.g = &g;
        if (c) {
            if (!c->visible) continue;
            for (int k = 0; k < 3; k++) it.rgb[k] = c->color[k] / 255.f;
            it.alpha = c->opacity;
        } else {
            for (int k = 0; k < 3; k++) it.rgb[k] = 0.8f;
            it.alpha = 1.f;
        }
        if (g_pickPass) it.alpha = 1.f;
        if (it.alpha <= 0.001f) continue;
        it.depth = (g.centroid - eye).dot(-a.cam.back);
        if (ghostPass) { it.alpha *= a.prefs.ghostAlpha; trans.push_back(it); }
        else if (it.alpha >= 0.999f) opaque.push_back(it);
        else trans.push_back(it);
    }
    std::sort(trans.begin(), trans.end(), [](const Item& x, const Item& y) { return x.depth > y.depth; });
    auto draw = [&](const Item& it) {
        glUniform4f(U(p, "uColor"), it.rgb[0], it.rgb[1], it.rgb[2], it.alpha);
        glBindVertexArray(it.g->vao);
        glDrawElements(GL_TRIANGLES, it.g->nIdx, GL_UNSIGNED_INT, nullptr);
    };
    glEnable(GL_CLIP_DISTANCE0);
    glEnable(GL_CLIP_DISTANCE1);
    if (!ghostPass && part != 2) {
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDepthMask(GL_TRUE);
        for (auto& it : opaque) draw(it);
        glBindVertexArray(0);
        if (g_pickPass) { glDisable(GL_CLIP_DISTANCE0); glDisable(GL_CLIP_DISTANCE1); return; }
        // the capped cross-section is drawn between opaque and transparent passes
        glDisable(GL_CLIP_DISTANCE0);
        glDisable(GL_CLIP_DISTANCE1);
        if (cap_visible(a)) {
            glEnable(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset(1.f, 1.f);
            double half = scene_half(a);
            if (a.pl.clip == CLIP_SLAB) {
                double h = a.pl.slabMm * 0.5;
                draw_cap(a, vp, a.pl.c + a.pl.n * h, half);
                draw_cap(a, vp, a.pl.c - a.pl.n * h, half);
            } else draw_cap(a, vp, a.pl.c, half);
            glDisable(GL_POLYGON_OFFSET_FILL);
        }
        glUseProgram(p);
        glEnable(GL_CLIP_DISTANCE0);
        glEnable(GL_CLIP_DISTANCE1);
    }
    if (part == 1 && !ghostPass) {
        glDisable(GL_CLIP_DISTANCE0);
        glDisable(GL_CLIP_DISTANCE1);
        return;
    }
    glEnable(GL_BLEND);
    // colour: "over"; alpha: accumulated coverage (correct alpha for transparent exports)
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glEnable(GL_CULL_FACE);
    for (auto& it : trans) {
        glCullFace(GL_FRONT);   // back faces first
        draw(it);
        glCullFace(GL_BACK);    // then front faces
        draw(it);
    }
    glBindVertexArray(0);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CLIP_DISTANCE0);
    glDisable(GL_CLIP_DISTANCE1);
}

static void ensure_scene_fbo(App& a, int W, int H) {
    VolumeView& v = a.vol;
    if (v.sceneFbo && v.sceneW == W && v.sceneH == H) return;
    if (v.sceneFbo) {
        glDeleteFramebuffers(1, &v.sceneFbo);
        glDeleteFramebuffers(1, &v.copyFbo);
        glDeleteTextures(1, &v.sceneColor);
        glDeleteTextures(1, &v.sceneDepth);
        glDeleteTextures(1, &v.depthCopy);
    }
    v.sceneW = W;
    v.sceneH = H;
    auto tex = [&](GLuint& t, GLint ifmt, GLenum fmt, GLenum type) {
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexImage2D(GL_TEXTURE_2D, 0, ifmt, W, H, 0, fmt, type, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    };
    tex(v.sceneColor, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE);
    tex(v.sceneDepth, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT);
    tex(v.depthCopy, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT);
    glGenFramebuffers(1, &v.sceneFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, v.sceneFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, v.sceneColor, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, v.sceneDepth, 0);
    glGenFramebuffers(1, &v.copyFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, v.copyFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, v.depthCopy, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void handle_pick(App& a, const Mat4& view, const Mat4& vp, int W, int H) {
    a.pickReq = false;
    float d = 1.f;
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(a.pickX, H - 1 - a.pickY, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &d);
    if (d >= 0.99999f && meshes_shown(a)) {   // only transparent surfaces here: depth-only pass of all tissues
        g_pickPass = true;
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        draw_meshes(a, view, vp, false);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        g_pickPass = false;
        glReadPixels(a.pickX, H - 1 - a.pickY, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &d);
    }
    Vec3 w;
    bool hit = false;
    if (d < 0.99999f) {
        double nx = 2.0 * (a.pickX + 0.5) / W - 1.0, ny = 1.0 - 2.0 * (a.pickY + 0.5) / H, nz = 2.0 * d - 1.0;
        Mat4 inv = vp.inverse();
        double v[4] = {nx, ny, nz, 1.0}, o[4];
        for (int r = 0; r < 4; r++) o[r] = inv.m[r][0] * v[0] + inv.m[r][1] * v[1] + inv.m[r][2] * v[2] + inv.m[r][3] * v[3];
        if (std::fabs(o[3]) > 1e-12) { w = Vec3(o[0] / o[3], o[1] / o[3], o[2] / o[3]); hit = true; }
    } else if (volume_visible(a)) {
        hit = volren_pick(a, vp, a.pickX, a.pickY, W, H, w);   // first visible volume sample along the ray
    }
    int purpose = a.pickPurpose;
    a.pickPurpose = 0;
    if (!hit) { log(a, "pick: no geometry under cursor"); return; }
    if (purpose == 1) {
        // The surface lies between voxel centres: move the seed along the view ray to the
        // first labelled voxel (up to 4 mm behind the surface).
        if (a.hasLabels && !a.prj.labels.empty()) {
            Mat4 inv = vp.inverse();
            double nx = 2.0 * (a.pickX + 0.5) / W - 1.0, ny = 1.0 - 2.0 * (a.pickY + 0.5) / H;
            auto unproj = [&](double nz) {
                double v[4] = {nx, ny, nz, 1.0}, o[4];
                for (int r = 0; r < 4; r++) o[r] = inv.m[r][0] * v[0] + inv.m[r][1] * v[1] + inv.m[r][2] * v[2] + inv.m[r][3] * v[3];
                return std::fabs(o[3]) > 1e-12 ? Vec3(o[0] / o[3], o[1] / o[3], o[2] / o[3]) : Vec3();
            };
            Vec3 dir = unproj(1.0) - unproj(-1.0);
            if (dir.norm() > 1e-9) {
                dir = dir * (1.0 / dir.norm());
                const dicom::LabelVolume& L = a.prj.labels;
                for (double t = -1.0; t <= 4.0; t += 0.25) {
                    Vec3 q = L.worldToIndex(w + dir * t);
                    int i = (int)std::lround(q.x), j = (int)std::lround(q.y), k = (int)std::lround(q.z);
                    if (!L.inside(i, j, k)) continue;
                    int lab = L.at(i, j, k);
                    if (lab == 0) continue;
                    const dicom::TissueClass* c = a.prj.cfg.byId(lab);
                    if (c && !c->visible) continue;
                    w = w + dir * t;
                    break;
                }
            }
        }
        std::string e;
        if (!isolate_start(a, w, &e)) { a.errors++; log(a, "ERROR: isolate: " + e); }
        return;
    }
    a.cam.target = w;
    log(a, fmt("picked point LPS (%.1f, %.1f, %.1f)", w.x, w.y, w.z));
    probe_world(a, w);
}

Mat4 gfx_view_proj(App& a, int W, int H, Mat4& view, Mat4& proj) {
    view = view_matrix(a.cam);
    double nearP, farP;
    proj = proj_matrix(a, (double)W / std::max(1, H), nearP, farP);
    if (a.useProjOverride) proj = a.projOverride * proj;
    return proj * view;
}

// Renders the 3D scene into the currently bound draw framebuffer (viewport W x H).
// transparentBg: clear to alpha 0 (exports).
void gfx_render_scene_into(App& a, int W, int H, bool transparentBg) {
    gfx_update_textures(a);
    GLint target = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    bool vis = volume_visible(a);
    if (vis) {
        ensure_scene_fbo(a, W, H);
        glBindFramebuffer(GL_FRAMEBUFFER, a.vol.sceneFbo);
    }
    glViewport(0, 0, W, H);
    glClearColor(a.prefs.bg[0], a.prefs.bg[1], a.prefs.bg[2], transparentBg ? 0.f : 1.f);
    if (transparentBg) glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    Mat4 view, proj;
    Mat4 vp = gfx_view_proj(a, W, H, view, proj);

    bool mshow = meshes_shown(a);
    if (mshow) draw_meshes(a, view, vp, false, vis ? 1 : 0);
    else if (cap_visible(a)) {
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.f, 1.f);
        if (a.pl.clip == CLIP_SLAB && a.ui.meshes) {
            double h = a.pl.slabMm * 0.5;
            draw_cap(a, vp, a.pl.c + a.pl.n * h, scene_half(a));
            draw_cap(a, vp, a.pl.c - a.pl.n * h, scene_half(a));
        } else draw_cap(a, vp, a.pl.c, scene_half(a));
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
    if (vis) {
        // copy the depth of the opaque geometry, then ray-march the volume up to it
        glBindFramebuffer(GL_READ_FRAMEBUFFER, a.vol.sceneFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, a.vol.copyFbo);
        glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, a.vol.sceneFbo);
        volren_draw(a, view, proj, W, H);
        glBindFramebuffer(GL_FRAMEBUFFER, a.vol.sceneFbo);
        glViewport(0, 0, W, H);
        glEnable(GL_DEPTH_TEST);
        if (mshow) draw_meshes(a, view, vp, false, 2);
    } else a.vol.path.clear();
    if (mshow && a.pl.clip == CLIP_GHOST) draw_meshes(a, view, vp, true);

    // picking (depth readback before lines/overlays)
    if (a.pickReq && !a.renderingExport) handle_pick(a, view, vp, W, H);

    // lines: bbox, plane outline, normal arrow, ROI box
    LineBatch lb;
    static const int BE[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    if (a.ui.bbox && a.haveBounds) {
        float c[4] = {0.75f, 0.75f, 0.3f, 1.f};
        if (a.volCorners.size() == 8) {
            for (auto& e : BE) lb.add(a.volCorners[(size_t)e[0]], a.volCorners[(size_t)e[1]], c);
        } else {
            Vec3 p[8];
            for (int i = 0; i < 8; i++) p[i] = Vec3(i & 1 ? a.bmax.x : a.bmin.x, i & 2 ? a.bmax.y : a.bmin.y, i & 4 ? a.bmax.z : a.bmin.z);
            for (auto& e : BE) lb.add(p[e[0]], p[e[1]], c);
        }
    }
    if (a.roi.active) {
        float c[4] = {0.3f, 0.95f, 1.f, 1.f};
        Vec3 p[8];
        for (int i = 0; i < 8; i++) p[i] = Vec3(i & 1 ? a.roi.hi.x : a.roi.lo.x, i & 2 ? a.roi.hi.y : a.roi.lo.y, i & 4 ? a.roi.hi.z : a.roi.lo.z);
        for (auto& e : BE) lb.add(p[e[0]], p[e[1]], c);
    }
    if (a.haveBounds) {
        float col[4] = {1.f, 0.85f, 0.2f, 1.f};
        std::vector<Vec3> poly = plane_polygon(a);
        if (poly.size() < 3) {
            double h = a.sceneRadius * 0.8;
            poly = {a.pl.c - a.pl.u * h - a.pl.v * h, a.pl.c + a.pl.u * h - a.pl.v * h, a.pl.c + a.pl.u * h + a.pl.v * h,
                    a.pl.c - a.pl.u * h + a.pl.v * h};
        }
        for (size_t i = 0; i < poly.size(); i++) lb.add(poly[i], poly[(i + 1) % poly.size()], col);
        float ac[4] = {1.f, 0.3f, 0.3f, 1.f};
        double len = a.sceneRadius * 0.25;
        Vec3 tip = a.pl.c + a.pl.n * len;
        lb.add(a.pl.c, tip, ac);
        Vec3 s1 = a.pl.u * (len * 0.12), s2 = a.pl.v * (len * 0.12), back = a.pl.n * (len * 0.2);
        lb.add(tip, tip - back + s1, ac);
        lb.add(tip, tip - back - s1, ac);
        lb.add(tip, tip - back + s2, ac);
        lb.add(tip, tip - back - s2, ac);
        // in-plane axes ticks (U green, V blue)
        float cu[4] = {0.3f, 1.f, 0.3f, 1.f}, cv[4] = {0.4f, 0.6f, 1.f, 1.f};
        lb.add(a.pl.c, a.pl.c + a.pl.u * (len * 0.6), cu);
        lb.add(a.pl.c, a.pl.c + a.pl.v * (len * 0.6), cv);
    }
    glEnable(GL_DEPTH_TEST);
    draw_lines(a, vp, lb);
    glUseProgram(0);
    if (vis) {   // the scene texture (premultiplied) replaces the target's content
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)target);
        glViewport(0, 0, W, H);
        gfx_draw_texture(a, a.vol.sceneColor, 0);
    }
}

// Depth read-back from a multisampled window is up to the driver (some return 0): a frame with a pending
// pick is first drawn into a single-sample framebuffer of the same size, where handle_pick reads it.
static void pick_offscreen(App& a, int W, int H) {
    static GLuint fbo = 0, color = 0, depth = 0;
    static int fw = 0, fh = 0;
    GLint target = 0, samples = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
    if (!samples) return;
    if (!fbo) {
        glGenFramebuffers(1, &fbo);
        glGenRenderbuffers(1, &color);
        glGenRenderbuffers(1, &depth);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    if (W != fw || H != fh) {
        glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, W, H);
        glBindRenderbuffer(GL_RENDERBUFFER, depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
        fw = W;
        fh = H;
    }
    gfx_render_scene_into(a, W, H, false);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)target);
}

void gfx_render_scene(App& a) {
    if (a.pickReq) pick_offscreen(a, std::max(1, a.viewW), std::max(1, a.viewH));
    gfx_render_scene_into(a, std::max(1, a.viewW), std::max(1, a.viewH), false);
}

// Orthographic matrix of a plane image: x = u.(p-c) / (h*aspect/2), y = v.(p-c) / (h/2).
static Mat4 plane_matrix(const Vec3& c, const Vec3& u0, const Vec3& v0, double heightMm, double aspect) {
    Mat4 m = Mat4::zero();
    Vec3 u = u0 * (2.0 / (heightMm * aspect)), v = v0 * (2.0 / heightMm);
    m.m[0][0] = u.x; m.m[0][1] = u.y; m.m[0][2] = u.z; m.m[0][3] = -u.dot(c);
    m.m[1][0] = v.x; m.m[1][1] = v.y; m.m[1][2] = v.z; m.m[1][3] = -v.dot(c);
    m.m[3][3] = 1;
    return m;
}

// 2D inset: the current plane image, same shader, orthographic projection in plane coordinates
void gfx_render_inset(App& a) {
    if (!a.insetFbo) return;
    gfx_update_textures(a);
    glBindFramebuffer(GL_FRAMEBUFFER, a.insetFbo);
    glViewport(0, 0, a.insetRes, a.insetRes);
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    double L = inset_extent(a);
    draw_cap(a, plane_matrix(a.pl.c, a.pl.u, a.pl.v, L, 1.0), a.pl.c, L);   // quad covers the whole inset
    glUseProgram(0);
    glEnable(GL_DEPTH_TEST);
}

// ------------------------------------------------------------------ offscreen / tiled rendering (exports)
// Renders W x H pixels in tiles no larger than the renderbuffer / viewport limits (or
// exportMaxTile). drawTile(tileMatrix, tw, th) renders one tile into the bound framebuffer;
// tileMatrix maps the full image's NDC to the tile's NDC and is applied after the projection.
static bool render_tiled(App& a, int W, int H, bool transparent, const std::function<void(const Mat4&, int, int)>& drawTile,
                         dicom::Image& out, int* tilesUsed, std::string* err) {
    int lim = std::min(a.maxRenderbuffer, std::min(a.maxViewport[0], a.maxViewport[1]));
    lim = std::min(lim, 4096);
    if (a.exportMaxTile > 0) lim = std::min(lim, a.exportMaxTile);
    lim = std::max(lim, 16);
    int tw = std::min(W, lim), th = std::min(H, lim);
    GLuint fbo = 0, col = 0, dep = 0;
    glGenRenderbuffers(1, &col);
    glBindRenderbuffer(GL_RENDERBUFFER, col);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, tw, th);
    glGenRenderbuffers(1, &dep);
    glBindRenderbuffer(GL_RENDERBUFFER, dep);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, tw, th);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, col);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, dep);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!ok) {
        if (err) *err = fmt("cannot create a %dx%d offscreen framebuffer", tw, th);
    } else {
        out.allocate(W, H, dicom::PixelFormat::RGBA8);
        std::vector<uint8_t> px((size_t)tw * th * 4);
        int n = 0;
        for (int y0 = 0; y0 < H; y0 += th) {
            for (int x0 = 0; x0 < W; x0 += tw) {
                int cw = std::min(tw, W - x0), ch = std::min(th, H - y0);
                // tile in NDC of the full image (y up): x [-1 + 2 x0/W, -1 + 2 (x0+tw)/W], image rows top-down
                double xl = -1.0 + 2.0 * x0 / W, xr = -1.0 + 2.0 * (x0 + tw) / W;
                double yt = 1.0 - 2.0 * y0 / H, yb = 1.0 - 2.0 * (y0 + th) / H;
                Mat4 T = Mat4::identity();
                T.m[0][0] = 2.0 / (xr - xl); T.m[0][3] = -(xr + xl) / (xr - xl);
                T.m[1][1] = 2.0 / (yt - yb); T.m[1][3] = -(yt + yb) / (yt - yb);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glViewport(0, 0, tw, th);
                drawTile(T, tw, th);
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glPixelStorei(GL_PACK_ALIGNMENT, 1);
                glReadPixels(0, 0, tw, th, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
                for (int y = 0; y < ch; y++) {
                    const uint8_t* src = &px[(size_t)(th - 1 - y) * tw * 4];
                    std::memcpy(out.px(x0, y0 + y), src, (size_t)cw * 4);
                }
                n++;
            }
        }
        if (tilesUsed) *tilesUsed = n;
        // premultiplied -> straight alpha (transparent); opaque otherwise
        for (size_t i = 0; i < (size_t)W * H; i++) {
            uint8_t* p = &out.data8[i * 4];
            if (!transparent) { p[3] = 255; continue; }
            if (p[3] == 0) { p[0] = p[1] = p[2] = 0; continue; }
            if (p[3] < 255)
                for (int k = 0; k < 3; k++) p[k] = (uint8_t)std::min(255, (int)std::lround(p[k] * 255.0 / p[3]));
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    glDeleteRenderbuffers(1, &col);
    glDeleteRenderbuffers(1, &dep);
    return ok;
}

bool gfx_render_offscreen(App& a, int W, int H, bool transparent, dicom::Image& out, int* tiles, std::string* err) {
    int sw = a.viewW, sh = a.viewH;
    bool sr = a.renderingExport;
    a.renderingExport = true;
    a.viewW = W;   // the camera aspect and pan/zoom scale follow the full image
    a.viewH = H;
    bool ok = render_tiled(a, W, H, transparent, [&](const Mat4& T, int tw, int th) {
        a.projOverride = T;
        a.useProjOverride = true;
        gfx_render_scene_into(a, tw, th, transparent);
        a.useProjOverride = false;
    }, out, tiles, err);
    a.viewW = sw;
    a.viewH = sh;
    a.renderingExport = sr;
    return ok;
}

bool gfx_render_plane(App& a, int W, int H, const Vec3& c, const Vec3& u, const Vec3& v, double heightMm, bool transparent,
                      dicom::Image& out, int* tiles, std::string* err) {
    gfx_update_textures(a);
    PlaneState saved = a.pl;
    a.pl.c = c;
    a.pl.u = u.normalized();
    a.pl.v = v.normalized();
    a.pl.n = a.pl.u.cross(a.pl.v).normalized();
    double aspect = (double)W / std::max(1, H);
    Mat4 P = plane_matrix(a.pl.c, a.pl.u, a.pl.v, heightMm, aspect);
    double half = 0.5 * heightMm * std::max(1.0, aspect) * 1.5;
    bool ok = render_tiled(a, W, H, transparent, [&](const Mat4& T, int, int) {
        glClearColor(0.f, 0.f, 0.f, transparent ? 0.f : 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        draw_cap(a, T * P, a.pl.c, half);
        glUseProgram(0);
        glEnable(GL_DEPTH_TEST);
    }, out, tiles, err);
    a.pl = saved;
    return ok;
}

// ------------------------------------------------------------------ overlays (ImGui draw lists)
std::vector<const dicom::TissueClass*> legend_classes(const App& a) {
    std::vector<const dicom::TissueClass*> vis;
    for (auto& c : a.prj.cfg.classes) {
        if (c.id <= 0 || !c.visible || c.opacity <= 0.001f) continue;
        bool has = false;
        for (auto& g : a.gm) if (g.label == c.id && g.nIdx > 0) has = true;
        bool labelCap = a.hasLabels && a.pl.slice != SL_GRAY && (a.pl.capMode == 2 || a.pl.clip != CLIP_OFF || !a.ui.meshes);
        if (!has && !labelCap) continue;
        if (!a.stats.empty()) {   // labels loaded: hide classes without any voxel
            long long vox = 0;
            for (auto& s : a.stats) if (s.id == c.id) vox = s.voxels;
            if (vox == 0) continue;
        }
        vis.push_back(&c);
    }
    return vis;
}

void gfx_draw_overlays(App& a) {
    // background list: above the 3-D scene, below every ImGui window (help, dialogs, panels)
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    float menuH = ImGui::GetFrameHeight();
    // ---- orientation axes widget
    if (a.ui.axes) {
        ImVec2 o(60.f, ds.y - 62.f);
        float len = 38.f;
        struct Ax { Vec3 d; const char* pos; const char* neg; ImU32 col; };
        Ax axes[3] = {{Vec3(1, 0, 0), "L", "R", IM_COL32(255, 90, 90, 255)},
                      {Vec3(0, 1, 0), "P", "A", IM_COL32(110, 255, 110, 255)},
                      {Vec3(0, 0, 1), "S", "I", IM_COL32(110, 150, 255, 255)}};
        struct Seg { ImVec2 e; float depth; const char* lab; ImU32 col; bool pos; };
        std::vector<Seg> segs;
        for (auto& ax : axes) {
            double sx = a.cam.right.dot(ax.d), sy = a.cam.up.dot(ax.d), sz = a.cam.back.dot(ax.d);
            segs.push_back({ImVec2(o.x + (float)sx * len, o.y - (float)sy * len), (float)sz, ax.pos, ax.col, true});
            segs.push_back({ImVec2(o.x - (float)sx * len, o.y + (float)sy * len), (float)-sz, ax.neg, ax.col, false});
        }
        std::sort(segs.begin(), segs.end(), [](const Seg& x, const Seg& y) { return x.depth < y.depth; });
        dl->AddCircleFilled(o, len + 14.f, IM_COL32(0, 0, 0, 70), 32);
        for (auto& s : segs) {
            ImU32 c = s.pos ? s.col : (s.col & 0x00FFFFFF) | 0x90000000;
            dl->AddLine(o, s.e, c, s.pos ? 3.f : 1.5f);
            ImVec2 ts = ImGui::CalcTextSize(s.lab);
            dl->AddText(ImVec2(s.e.x - ts.x * 0.5f, s.e.y - ts.y * 0.5f), IM_COL32(255, 255, 255, s.pos ? 255 : 170), s.lab);
        }
    }
    // ---- legend
    if (a.ui.legend) {
        std::vector<const dicom::TissueClass*> vis = legend_classes(a);
        if (!vis.empty()) {
            float lh = ImGui::GetTextLineHeightWithSpacing();
            float w = 0;
            for (auto* c : vis) w = std::max(w, ImGui::CalcTextSize(c->label.empty() ? c->name.c_str() : c->label.c_str()).x);
            w += 40.f;
            ImVec2 p0(ds.x - w - 10.f, menuH + 10.f);
            dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + lh * (float)vis.size() + 10.f), IM_COL32(0, 0, 0, 140), 4.f);
            float y = p0.y + 6.f;
            for (auto* c : vis) {
                dl->AddRectFilled(ImVec2(p0.x + 6.f, y + 2.f), ImVec2(p0.x + 22.f, y + lh - 3.f), IM_COL32(c->color[0], c->color[1], c->color[2], 255));
                dl->AddRect(ImVec2(p0.x + 6.f, y + 2.f), ImVec2(p0.x + 22.f, y + lh - 3.f), IM_COL32(255, 255, 255, 120));
                dl->AddText(ImVec2(p0.x + 28.f, y), IM_COL32(235, 235, 235, 255), c->label.empty() ? c->name.c_str() : c->label.c_str());
                y += lh;
            }
        }
    }
    // ---- HUD
    if (a.ui.hud) {
        dl = ImGui::GetBackgroundDrawList();
        double tu, tv, rl;
        plane_angles(a, tu, tv, rl);
        const char* kept = a.pl.clip == CLIP_ABOVE ? "above (+n)" : a.pl.clip == CLIP_BELOW ? "below (-n)"
                         : a.pl.clip == CLIP_SLAB ? "slab" : a.pl.clip == CLIP_GHOST ? (a.pl.ghostKeepAbove ? "above, ghost below" : "below, ghost above") : "all";
        GrayEntry* g = cur_gray(a);
        std::vector<std::string> l;
        // modality badge (MR/CT + preset id) for projects, or what the scanned study will get
        std::string badge;
        if (a.hasProject) badge = a.prj.mc.modality + "  preset " + (a.prj.cfg.presetName.empty() ? "(custom)" : a.prj.cfg.presetName);
        else if (a.scanned && !a.scanModality.empty()) badge = a.scanModality + "  preset " + a.scanPreset + " (not built)";
        if (a.hasProject && g && !g->preset.empty()) badge += "  window " + g->preset;
        if (!badge.empty()) l.push_back("[" + badge + "]");
        if (g) l.push_back(fmt("W/L %s: center %.4g width %.4g%s%s", g->name.c_str(), g->wc, g->ww, g->units.empty() ? "" : " ", g->units.c_str()));
        if (a.vol.display != DISP_MESH)
            l.push_back(fmt("display %s: %s, tf %s, %s renderer", display_name(a.vol.display), a.vol.mode.c_str(), a.vol.tf.c_str(),
                            a.vol.path.empty() ? "no" : a.vol.path.c_str()));
        if (a.roi.active) l.push_back(fmt("ROI (%.0f, %.0f, %.0f) - (%.0f, %.0f, %.0f) mm", a.roi.lo.x, a.roi.lo.y, a.roi.lo.z, a.roi.hi.x, a.roi.hi.y, a.roi.hi.z));
        if (a.iso.pickMode) l.push_back("isolation pick mode: click a structure");
        if (a.paint.mode) l.push_back(fmt("brush %s %.1f mm %s%s", a.paint.mode == 1 ? "paint" : a.paint.mode == 2 ? "erase" : "restore", a.paint.radiusMm,
                                         a.paint.disc ? "disc" : "sphere", a.paint.mode == 1 ? (" " + a.paint.cls).c_str() : ""));
        if (a.prefs.boneOutline || a.prefs.boneEdge) l.push_back(fmt("bone: outline %s, edge %s", a.prefs.boneOutline ? "on" : "off", a.prefs.boneEdge ? "on" : "off"));
        l.push_back(fmt("Plane %s  n=(%.2f, %.2f, %.2f)", base_name(a.pl.base), a.pl.n.x, a.pl.n.y, a.pl.n.z));
        l.push_back(fmt("center LPS (%.1f, %.1f, %.1f) mm", a.pl.c.x, a.pl.c.y, a.pl.c.z));
        l.push_back(fmt("angles vs base: U %.1f  V %.1f  roll %.1f deg", tu, tv, rl));
        l.push_back(fmt("step: rot %.2f deg  trans %.2f mm", a.pl.rotStep, a.pl.transStep));
        std::string c = fmt("clip: %s  kept: %s", clip_name(a.pl.clip), kept);
        if (a.pl.clip == CLIP_SLAB) c += fmt("  thickness %.1f mm", a.pl.slabMm);
        l.push_back(c);
        l.push_back(fmt("slice: %s  channel: %s%s%s%s  view: %s%s", slice_name(a.pl.slice), g ? g->name.c_str() : "-",
                        g && !g->units.empty() ? " (" : "", g ? g->units.c_str() : "", g && !g->units.empty() ? ")" : "",
                        a.cam.viewName.c_str(), a.cam.ortho ? " (ortho)" : ""));
        if (job_busy(a)) {
            std::lock_guard<std::mutex> lk(a.job.m);
            l.push_back("job: " + a.job.name + " - " + a.job.status);
        }
        float lh = ImGui::GetTextLineHeightWithSpacing();
        float w = 0;
        for (auto& s : l) w = std::max(w, ImGui::CalcTextSize(s.c_str()).x);
        ImVec2 p0(8.f, menuH + 6.f);
        dl->AddRectFilled(p0, ImVec2(p0.x + w + 12.f, p0.y + lh * (float)l.size() + 8.f), IM_COL32(0, 0, 0, 120), 4.f);
        float y = p0.y + 4.f;
        for (auto& s : l) {
            dl->AddText(ImVec2(p0.x + 6.f, y), IM_COL32(230, 235, 240, 255), s.c_str());
            y += lh;
        }
    }
}

// ------------------------------------------------------------------ capture / png
std::string screenshot_path(App& a, const std::string& p) {
    std::string path = p;
    std::string dir = a.prefs.screenshotDir;
    if (dir.empty()) {
        dir = dicom::plat::home_dir() + "/dicomview_screenshots";
    }
    if (path.empty()) {
        char buf[64];
        std::time_t t = std::time(nullptr);
        std::strftime(buf, sizeof buf, "dicomview_%Y%m%d_%H%M%S.png", std::localtime(&t));
        path = dir + "/" + buf;
    } else if (dicom::plat::native_path_to_generic(path).find('/') == std::string::npos) {
        path = dir + "/" + path;
    }
    dicom::plat::make_parent_dirs(path);
    return path;
}

bool gfx_save_png(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba, std::string* err) {
    if (!stbi_write_png(path.c_str(), w, h, 4, rgba.data(), w * 4)) {
        if (err) *err = "cannot write " + path;
        return false;
    }
    return true;
}

bool gfx_capture(App& a, const std::string& path, std::string* err) {
    int w = a.headless ? a.fbW : a.viewW, h = a.headless ? a.fbH : a.viewH;
    std::vector<uint8_t> px((size_t)w * h * 4), flip((size_t)w * h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if (!a.headless) glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    for (int y = 0; y < h; y++) {
        std::memcpy(&flip[(size_t)y * w * 4], &px[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4);
        for (int x = 0; x < w; x++) flip[((size_t)y * w + x) * 4 + 3] = 255;
    }
    return gfx_save_png(path, w, h, flip, err);
}

}  // namespace mv
