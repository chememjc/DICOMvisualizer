// nav.cpp - camera and slicing-plane math (no GL).
#include <algorithm>
#include <cmath>

#include "app.h"

namespace mv {

static const double kPi = 3.14159265358979323846;

static Vec3 rot_axis(const Vec3& v, const Vec3& ax, double th) {
    double c = std::cos(th), s = std::sin(th);
    return v * c + ax.cross(v) * s + ax * (ax.dot(v) * (1 - c));
}

const char* clip_name(ClipMode m) {
    static const char* n[] = {"off", "above", "below", "slab", "ghost"};
    return n[(int)m];
}
const char* slice_name(SliceMode m) {
    static const char* n[] = {"gray", "label", "blend"};
    return n[(int)m];
}
const char* base_name(BaseOri b) {
    static const char* n[] = {"axial", "coronal", "sagittal"};
    return n[(int)b];
}

// Radiological display conventions; the viewer of the image sits on the +n side
// (u = image right, v = image up, n = u x v).
void base_frame(BaseOri b, Vec3& u, Vec3& v, Vec3& n) {
    switch (b) {
        case BASE_AXIAL: u = Vec3(1, 0, 0); v = Vec3(0, -1, 0); break;      // seen from the feet, anterior up
        case BASE_CORONAL: u = Vec3(1, 0, 0); v = Vec3(0, 0, 1); break;     // seen from the front
        case BASE_SAGITTAL: u = Vec3(0, 1, 0); v = Vec3(0, 0, 1); break;    // seen from patient left
    }
    n = u.cross(v);
}

Mat4 view_matrix(const Camera& c) {
    Vec3 eye = c.target + c.back * c.dist;
    Mat4 m;
    m.m[0][0] = c.right.x; m.m[0][1] = c.right.y; m.m[0][2] = c.right.z; m.m[0][3] = -c.right.dot(eye);
    m.m[1][0] = c.up.x;    m.m[1][1] = c.up.y;    m.m[1][2] = c.up.z;    m.m[1][3] = -c.up.dot(eye);
    m.m[2][0] = c.back.x;  m.m[2][1] = c.back.y;  m.m[2][2] = c.back.z;  m.m[2][3] = -c.back.dot(eye);
    return m;
}

Mat4 proj_matrix(const App& a, double aspect, double& nearP, double& farP) {
    double reff = a.sceneRadius + (a.cam.target - a.sceneCenter).norm();
    double t = std::tan(a.prefs.fovDeg * kPi / 360.0);
    Mat4 m = Mat4::zero();
    if (!a.cam.ortho) {
        nearP = std::max(0.05 * a.cam.dist, a.cam.dist - 1.6 * reff);
        nearP = std::max(nearP, 0.1);
        farP = a.cam.dist + 1.6 * reff;
        double f = 1.0 / t;
        m.m[0][0] = f / aspect;
        m.m[1][1] = f;
        m.m[2][2] = (farP + nearP) / (nearP - farP);
        m.m[2][3] = 2 * farP * nearP / (nearP - farP);
        m.m[3][2] = -1;
    } else {
        double h = a.cam.dist * t;
        nearP = a.cam.dist - 2.2 * reff;
        farP = a.cam.dist + 2.2 * reff;
        m.m[0][0] = 1.0 / (h * aspect);
        m.m[1][1] = 1.0 / h;
        m.m[2][2] = -2.0 / (farP - nearP);
        m.m[2][3] = -(farP + nearP) / (farP - nearP);
        m.m[3][3] = 1;
    }
    return m;
}

bool cam_view_ok(const std::string& n) {
    return n == "anterior" || n == "posterior" || n == "left" || n == "right" || n == "superior" || n == "inferior";
}

void cam_view(App& a, const std::string& name) {
    Camera& c = a.cam;
    Vec3 up(0, 0, 1), back;
    if (name == "anterior") back = Vec3(0, -1, 0);
    else if (name == "posterior") back = Vec3(0, 1, 0);
    else if (name == "left") back = Vec3(1, 0, 0);
    else if (name == "right") back = Vec3(-1, 0, 0);
    else if (name == "superior") { back = Vec3(0, 0, 1); up = Vec3(0, -1, 0); }
    else { back = Vec3(0, 0, -1); up = Vec3(0, -1, 0); }
    c.back = back;
    c.up = up;
    c.right = up.cross(back);
    c.viewName = name;
}

// choose the dolly distance so that the whole model box fills the window
static bool focus_box(const App& a, Vec3& lo, Vec3& hi) {
    bool any = false;
    lo = Vec3(1e30, 1e30, 1e30);
    hi = Vec3(-1e30, -1e30, -1e30);
    for (auto& g : a.gm) {
        if (g.nIdx == 0) continue;
        const dicom::TissueClass* c = a.prj.cfg.byId(g.label);
        if (c && (!c->visible || c->opacity <= 0.001f)) continue;
        for (int k = 0; k < 3; k++) { lo[k] = std::min(lo[k], g.bmin[k]); hi[k] = std::max(hi[k], g.bmax[k]); }
        any = true;
    }
    return any;
}

void cam_fit(App& a) {
    std::vector<Vec3> pts;
    Vec3 lo, hi;
    if (focus_box(a, lo, hi)) {
        for (int i = 0; i < 8; i++) pts.push_back(Vec3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
    } else {
        pts = a.volCorners;
        if (pts.size() != 8)
            for (int i = 0; i < 8; i++) pts.push_back(Vec3(i & 1 ? a.bmax.x : a.bmin.x, i & 2 ? a.bmax.y : a.bmin.y, i & 4 ? a.bmax.z : a.bmin.z));
    }
    double tv = std::tan(a.prefs.fovDeg * kPi / 360.0);
    double asp = a.viewH > 8 ? (double)a.viewW / a.viewH : 1.6;
    double th = tv * asp;
    double d = 1.0;
    for (auto& p : pts) {
        Vec3 r = p - a.cam.target;
        double x = std::fabs(r.dot(a.cam.right)), y = std::fabs(r.dot(a.cam.up)), z = r.dot(a.cam.back);
        d = std::max(d, z + x / th);
        d = std::max(d, z + y / tv);
    }
    a.cam.dist = std::max(1.0, d * 1.08);
}

// default: anterior-left oblique, slightly from above
void cam_reset(App& a) {
    cam_view(a, "anterior");
    Vec3 back = Vec3(0.50, -0.80, 0.33).normalized();
    Vec3 up(0, 0, 1);
    a.cam.back = back;
    a.cam.right = up.cross(back).normalized();
    a.cam.up = back.cross(a.cam.right).normalized();
    a.cam.viewName = "default";
    a.cam.target = a.sceneCenter;
    { Vec3 lo, hi; if (focus_box(a, lo, hi)) a.cam.target = (lo + hi) * 0.5; }
    a.cam.ortho = false;
    cam_fit(a);
}

static Vec3 ab_point(double x, double y) {
    double d2 = x * x + y * y;
    double z = d2 <= 0.5 ? std::sqrt(1.0 - d2) : 0.5 / std::sqrt(d2);
    return Vec3(x, y, z).normalized();
}

static void arcball_axis_angle(double x0, double y0, double x1, double y1, Vec3& axisView, double& ang) {
    Vec3 p0 = ab_point(x0, y0), p1 = ab_point(x1, y1);
    axisView = p0.cross(p1);
    double s = axisView.norm();
    double c = std::max(-1.0, std::min(1.0, p0.dot(p1)));
    ang = std::atan2(s, c);
    axisView = s > 1e-12 ? axisView / s : Vec3(0, 1, 0);
}

static void reortho_cam(Camera& c) {
    c.back = c.back.normalized();
    c.right = c.up.cross(c.back).normalized();
    c.up = c.back.cross(c.right).normalized();
    c.viewName = "custom";
}

void cam_arcball(App& a, double x0, double y0, double x1, double y1) {
    Vec3 axv;
    double ang;
    arcball_axis_angle(x0, y0, x1, y1, axv, ang);
    ang *= a.prefs.mouseRotSens * (a.prefs.invertRotate ? -1 : 1);
    Camera& c = a.cam;
    Vec3 axw = c.right * axv.x + c.up * axv.y + c.back * axv.z;
    c.right = rot_axis(c.right, axw, -ang);
    c.up = rot_axis(c.up, axw, -ang);
    c.back = rot_axis(c.back, axw, -ang);
    reortho_cam(c);
}

void cam_rotate(App& a, const std::string& what, double deg) {
    Camera& c = a.cam;
    Vec3 ax = what == "yaw" ? c.up : (what == "pitch" ? c.right : c.back);
    double th = -deg * kPi / 180.0;
    c.right = rot_axis(c.right, ax, th);
    c.up = rot_axis(c.up, ax, th);
    c.back = rot_axis(c.back, ax, th);
    reortho_cam(c);
}

void cam_pan_px(App& a, double dx, double dy) {
    double t = std::tan(a.prefs.fovDeg * kPi / 360.0);
    double wpp = 2.0 * a.cam.dist * t / std::max(1, a.viewH);
    double s = a.prefs.mousePanSens * (a.prefs.invertPan ? -1 : 1);
    a.cam.target = a.cam.target - a.cam.right * (dx * wpp * s) + a.cam.up * (dy * wpp * s);
}

void cam_zoom(App& a, double f) {
    if (f <= 0) return;
    a.cam.dist = std::min(std::max(a.cam.dist / f, 0.02 * a.sceneRadius), 40.0 * a.sceneRadius);
}

static void reortho_plane(PlaneState& p) {
    p.u = p.u.normalized();
    p.v = (p.v - p.u * p.u.dot(p.v)).normalized();
    p.n = p.u.cross(p.v).normalized();
}

void plane_reset(App& a, bool recenter) {
    PlaneState& p = a.pl;
    base_frame(p.base, p.u, p.v, p.n);
    if (recenter) p.c = a.sceneCenter;
}

void plane_rotate(App& a, int axis, double deg) {
    PlaneState& p = a.pl;
    double th = deg * kPi / 180.0;
    Vec3 ax = axis == 0 ? p.u : (axis == 1 ? p.v : p.n);
    p.u = rot_axis(p.u, ax, th);
    p.v = rot_axis(p.v, ax, th);
    p.n = rot_axis(p.n, ax, th);
    reortho_plane(p);
}

void plane_arcball(App& a, double x0, double y0, double x1, double y1) {
    Vec3 axv;
    double ang;
    arcball_axis_angle(x0, y0, x1, y1, axv, ang);
    ang *= a.prefs.mouseRotSens * (a.prefs.invertRotate ? -1 : 1);
    const Camera& c = a.cam;
    Vec3 axw = c.right * axv.x + c.up * axv.y + c.back * axv.z;
    PlaneState& p = a.pl;
    p.u = rot_axis(p.u, axw, ang);
    p.v = rot_axis(p.v, axw, ang);
    p.n = rot_axis(p.n, axw, ang);
    reortho_plane(p);
}

void plane_translate(App& a, int axis, double mm) {
    PlaneState& p = a.pl;
    Vec3 ax = axis == 0 ? p.u : (axis == 1 ? p.v : p.n);
    p.c = p.c + ax * mm;
}

void plane_angles(const App& a, double& tiltU, double& tiltV, double& roll) {
    Vec3 u0, v0, n0;
    base_frame(a.pl.base, u0, v0, n0);
    Vec3 b[3] = {u0, v0, n0}, p[3] = {a.pl.u, a.pl.v, a.pl.n};
    double R[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) R[i][j] = b[i].dot(p[j]);
    double sb = std::max(-1.0, std::min(1.0, -R[2][0]));
    double bb = std::asin(sb);
    double cc = std::atan2(R[2][1], R[2][2]);
    double aa = std::atan2(R[1][0], R[0][0]);
    tiltU = cc * 180.0 / kPi;
    tiltV = bb * 180.0 / kPi;
    roll = aa * 180.0 / kPi;
}

double plane_dist(const App& a, const Vec3& p) { return a.pl.n.dot(p - a.pl.c); }

}  // namespace mv
