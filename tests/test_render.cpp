// test_render.cpp - tests for render.h / measure.h. Usage: test_render <case> [dicomproc path]
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>

#include "compat.h"
#include "measure.h"
#include "render.h"
#include "volume.h"

using namespace dicom;

static int g_fail = 0;
#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)
#define CHECK_NEAR(a, b, tol)                                                                          \
    do {                                                                                               \
        double va_ = (a), vb_ = (b);                                                                   \
        if (!(std::fabs(va_ - vb_) <= (tol))) {                                                        \
            std::printf("CHECK_NEAR FAILED %s:%d: %s=%.6g vs %s=%.6g (tol %g)\n", __FILE__, __LINE__,  \
                        #a, va_, #b, vb_, (double)(tol));                                              \
            g_fail++;                                                                                  \
        }                                                                                              \
    } while (0)

// Volume with identity-like axis-aligned affine: world = origin + (i,j,k)*spacing.
static VolumeF make_axis_volume(int n, double sp, Vec3 origin) {
    VolumeF v(n, n, n, 0.f);
    v.ijk2lps = Mat4::identity();
    for (int a = 0; a < 3; a++) v.ijk2lps.m[a][a] = sp;
    v.ijk2lps.m[0][3] = origin.x;
    v.ijk2lps.m[1][3] = origin.y;
    v.ijk2lps.m[2][3] = origin.z;
    return v;
}

static void fill_world(VolumeF& v, const std::function<double(const Vec3&)>& f) {
    for (int k = 0; k < v.nz; k++)
        for (int j = 0; j < v.ny; j++)
            for (int i = 0; i < v.nx; i++) v.at(i, j, k) = (float)f(v.indexToWorld(Vec3(i, j, k)));
}

// Oblique affine: rotation about x by 20 deg, then z by 35 deg, anisotropic spacing.
static VolumeF make_oblique_volume() {
    VolumeF v(48, 52, 40, 0.f);
    double ax = 20 * M_PI / 180, az = 35 * M_PI / 180;
    Mat4 rx, rz;
    rx.m[1][1] = std::cos(ax); rx.m[1][2] = -std::sin(ax); rx.m[2][1] = std::sin(ax); rx.m[2][2] = std::cos(ax);
    rz.m[0][0] = std::cos(az); rz.m[0][1] = -std::sin(az); rz.m[1][0] = std::sin(az); rz.m[1][1] = std::cos(az);
    Mat4 S;
    S.m[0][0] = 1.2; S.m[1][1] = 0.9; S.m[2][2] = 1.7;
    v.ijk2lps = rz * rx * S;
    v.ijk2lps.m[0][3] = -20; v.ijk2lps.m[1][3] = 15; v.ijk2lps.m[2][3] = -30;
    return v;
}

static int test_sample_plane() {
    VolumeF v = make_oblique_volume();
    auto f = [](const Vec3& p) { return 2.0 * p.x + 3.0 * p.y - 1.5 * p.z + 5.0; };
    fill_world(v, f);
    Vec3 c = v.indexToWorld(Vec3(24, 26, 20));
    Plane p = plane_oblique(c, Vec3(0.3, -0.5, 0.8), Vec3(0, 0, 1), 20, 16, 0.4);
    // orthonormal frame, right handed (u x v = n)
    CHECK_NEAR(p.u.norm(), 1, 1e-12);
    CHECK_NEAR(p.v.norm(), 1, 1e-12);
    CHECK_NEAR(p.u.dot(p.v), 0, 1e-12);
    CHECK_NEAR(plane_normal(p).dot(Vec3(0.3, -0.5, 0.8).normalized()), 1, 1e-12);
    for (Interp it : {LINEAR, CUBIC}) {
        std::vector<float> img;
        int w, h;
        CHECK(sample_plane(v, p, it, img, w, h));
        CHECK(w == 50 && h == 40);
        double maxErr = 0;
        int nan = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                float val = img[(size_t)y * w + x];
                if (std::isnan(val)) { nan++; continue; }
                Vec3 q = plane_pixel_to_world(p, w, h, x + 0.5, y + 0.5);
                maxErr = std::max(maxErr, std::fabs(val - f(q)));
            }
        CHECK(nan == 0);
        CHECK(maxErr < 5e-3);
    }
    // nearest: error bounded by half a voxel diagonal times gradient
    std::vector<float> img;
    int w, h;
    CHECK(sample_plane(v, p, NEAREST, img, w, h));
    // outside volume gives NaN
    Plane far = p;
    far.center = c + Vec3(500, 0, 0);
    CHECK(sample_plane(v, far, LINEAR, img, w, h));
    CHECK(std::isnan(img[0]));
    // MIP / MINIP / MEAN slab of a linear function along the normal
    Plane s = p;
    s.slab = 6;
    s.width = s.height = 4;
    Vec3 n = plane_normal(s);
    double g = 2.0 * n.x + 3.0 * n.y - 1.5 * n.z;  // derivative along the normal
    for (int m = 0; m < 3; m++) {
        s.slabMode = (Plane::SlabMode)m;
        CHECK(sample_plane(v, s, LINEAR, img, w, h));
        float val = img[(size_t)(h / 2) * w + w / 2];
        Vec3 q = plane_pixel_to_world(s, w, h, w / 2 + 0.5, h / 2 + 0.5);
        double base = f(q);
        double expect = m == 0 ? base : (m == 1 ? base + std::fabs(g) * 3 : base - std::fabs(g) * 3);
        CHECK_NEAR(val, expect, 1e-2);
    }
    return 0;
}

static int test_conventions() {
    VolumeF v = make_axis_volume(41, 1.0, Vec3(-20, -20, -20));
    std::vector<float> img;
    int w, h;
    Vec3 c(0, 0, 0);
    // axial: value = x. patient left (+x) must be on the image right
    fill_world(v, [](const Vec3& p) { return p.x; });
    CHECK(sample_plane(v, plane_axial(c, 20, 20, 1), LINEAR, img, w, h));
    CHECK(img[(size_t)(h / 2) * w + w - 1] > img[(size_t)(h / 2) * w + 0]);
    // axial: value = y (posterior). anterior (-y) up -> top row smaller
    fill_world(v, [](const Vec3& p) { return p.y; });
    CHECK(sample_plane(v, plane_axial(c, 20, 20, 1), LINEAR, img, w, h));
    CHECK(img[(size_t)(h - 1) * w + w / 2] > img[w / 2]);
    // sagittal: anterior on image left -> value=y increases to the right; superior up
    CHECK(sample_plane(v, plane_sagittal(c, 20, 20, 1), LINEAR, img, w, h));
    CHECK(img[(size_t)(h / 2) * w + w - 1] > img[(size_t)(h / 2) * w]);
    fill_world(v, [](const Vec3& p) { return p.z; });
    CHECK(sample_plane(v, plane_sagittal(c, 20, 20, 1), LINEAR, img, w, h));
    CHECK(img[w / 2] > img[(size_t)(h - 1) * w + w / 2]);
    // coronal: left (+x) on the right, superior up
    fill_world(v, [](const Vec3& p) { return p.x + 100 * p.z; });
    CHECK(sample_plane(v, plane_coronal(c, 20, 20, 1), LINEAR, img, w, h));
    CHECK(img[(size_t)(h / 2) * w + w - 1] > img[(size_t)(h / 2) * w]);
    CHECK(img[w / 2] > img[(size_t)(h - 1) * w + w / 2]);
    // letters
    CHECK(direction_letters(Vec3(1, 0, 0)) == "L");
    CHECK(direction_letters(Vec3(0, -1, 0)) == "A");
    CHECK(direction_letters(Vec3(0, 0, -1)) == "I");
    // radiological canonical normal for three points in an axial plane (either winding)
    Plane p1 = plane_three_points(Vec3(0, 0, 0), Vec3(10, 0, 0), Vec3(0, 10, 0), 50, 50, 1);
    Plane p2 = plane_three_points(Vec3(0, 0, 0), Vec3(0, 10, 0), Vec3(10, 0, 0), 50, 50, 1);
    CHECK_NEAR(p1.u.x, 1, 1e-9);
    CHECK_NEAR(p1.v.y, 1, 1e-9);
    CHECK_NEAR(p2.u.x, 1, 1e-9);
    CHECK_NEAR(p2.v.y, 1, 1e-9);
    // pixel <-> world roundtrip
    Plane q = plane_oblique(Vec3(1, 2, 3), Vec3(1, 1, 1), Vec3(0, 0, 1), 30, 20, 0.5);
    int qw, qh;
    plane_dims(q, qw, qh);
    Vec3 wp = plane_pixel_to_world(q, qw, qh, 12.25, 7.5);
    double x, y;
    plane_world_to_pixel(q, qw, qh, wp, x, y);
    CHECK_NEAR(x, 12.25, 1e-9);
    CHECK_NEAR(y, 7.5, 1e-9);
    return 0;
}

static int test_curved() {
    VolumeF v = make_oblique_volume();
    fill_world(v, [](const Vec3& p) { return 2.0 * p.x + 3.0 * p.y - 1.5 * p.z + 5.0 + 0.01 * p.x * p.y; });
    Vec3 c = v.indexToWorld(Vec3(24, 26, 20));
    Vec3 dir = Vec3(0.2, 0.3, 0.93).normalized();
    Vec3 lat = Vec3(1, 0, 0);
    lat = (lat - dir * lat.dot(dir)).normalized();
    double L = 24, pix = 0.5, half = 8;
    // straight path with unevenly spaced collinear control points
    std::vector<Vec3> path = {c - dir * (L / 2), c - dir * (L / 2 - 5), c + dir * (L / 2 - 2), c + dir * (L / 2)};
    std::vector<float> a, b;
    int aw, ah, bw, bh;
    CHECK(sample_curved(v, path, lat, half, pix, LINEAR, a, aw, ah));
    Plane p;
    p.center = c;
    p.u = dir;
    p.v = lat;
    p.width = L;
    p.height = 2 * half;
    p.pixel = pix;
    CHECK(sample_plane(v, p, LINEAR, b, bw, bh));
    CHECK(aw == bw && ah == bh);
    double maxd = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); i++) {
        if (std::isnan(a[i]) || std::isnan(b[i])) { CHECK(std::isnan(a[i]) == std::isnan(b[i])); continue; }
        maxd = std::max(maxd, (double)std::fabs(a[i] - b[i]));
    }
    CHECK(maxd < 1e-2);
    // a bent path keeps unit tangents and an orthonormal lateral
    std::vector<Vec3> bent = {c + Vec3(-10, 0, -10), c + Vec3(0, 3, 0), c + Vec3(8, 0, 10)};
    CurvedGeometry g;
    CHECK(curved_geometry(bent, Vec3(0, 1, 0), 6, 0.5, g));
    for (int i = 0; i < g.w; i++) {
        CHECK_NEAR(g.tangent[i].norm(), 1, 1e-9);
        CHECK_NEAR(g.tangent[i].dot(g.lateral[i]), 0, 1e-9);
    }
    return 0;
}

// cylinder with partial-volume edges: 1 inside, 0 outside (3x3x3 supersampling)
static VolumeF make_cylinder(const Vec3& axisDir, const Vec3& axisPt, double r, double sp, int n) {
    VolumeF v = make_axis_volume(n, sp, Vec3(-n * sp / 2, -n * sp / 2, -n * sp / 2));
    Vec3 d = axisDir.normalized();
    auto inside = [&](const Vec3& p) {
        Vec3 q = p - axisPt;
        Vec3 perp = q - d * q.dot(d);
        return perp.norm() <= r;
    };
    const int S = 4;
    for (int k = 0; k < n; k++)
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                int cnt = 0;
                for (int c = 0; c < S; c++)
                    for (int b = 0; b < S; b++)
                        for (int a = 0; a < S; a++) {
                            Vec3 ijk(i - 0.5 + (a + 0.5) / S, j - 0.5 + (b + 0.5) / S, k - 0.5 + (c + 0.5) / S);
                            if (inside(v.indexToWorld(ijk))) cnt++;
                        }
                v.at(i, j, k) = 100.f + 900.f * cnt / (S * S * S);
            }
    return v;
}

static int test_csa() {
    double r = 6.3, area = M_PI * r * r;
    // straight cylinder along z, a dark "root" island of 1 mm radius inside it
    {
        VolumeF v = make_cylinder(Vec3(0, 0, 1), Vec3(1, -2, 0), r, 0.5, 100);
        for (int k = 0; k < v.nz; k++)
            for (int j = 0; j < v.ny; j++)
                for (int i = 0; i < v.nx; i++) {
                    Vec3 w = v.indexToWorld(Vec3(i, j, k));
                    if (std::hypot(w.x - 2.0, w.y + 2.0) < 1.0) v.at(i, j, k) = 120.f;
                }
        CsaOptions o;
        Plane pl = plane_axial(Vec3(0, 0, 0), 60, 60, 0.25);
        Measurement m = measure_csa(v, pl, Vec3(0, -2, 1), o);  // Otsu
        CHECK(m.ok);
        std::printf("csa otsu: %.2f (expected %.2f)\n", m.value, area);
        CHECK_NEAR(m.value / area, 1.0, 0.02);
        CHECK(!m.geom.empty() && m.geom[0].role == "contour" && m.geom[0].pts.size() > 8);
        o.hasThreshold = true;
        o.threshold = 500;
        m = measure_csa(v, pl, Vec3(0, -2, 0), o);
        CHECK(m.ok);
        CHECK_NEAR(m.value / area, 1.0, 0.02);
        o.fillHoles = false;
        Measurement m2 = measure_csa(v, pl, Vec3(0, -2, 0), o);
        CHECK(m2.ok && m2.value < m.value - 1.5);  // island (~2-3 mm2) excluded
    }
    // oblique cylinder: the plane normal to the axis gives pi r^2; axial gives pi r^2 / cos
    {
        Vec3 axis = Vec3(0.25, 0.1, 1).normalized();
        VolumeF v = make_cylinder(axis, Vec3(0, 0, 0), r, 0.5, 100);
        CsaOptions o;
        o.hasThreshold = true;
        o.threshold = 550;
        Plane pn = plane_oblique(Vec3(0, 0, 0), axis, Vec3(0, 0, 0), 60, 60, 0.25);
        Measurement m = measure_csa(v, pn, Vec3(0, 0, 0), o);
        CHECK(m.ok);
        CHECK_NEAR(m.value / area, 1.0, 0.02);
        Measurement ma = measure_csa(v, plane_axial(Vec3(0, 0, 0), 60, 60, 0.25), Vec3(0, 0, 0), o);
        CHECK(ma.ok);
        CHECK_NEAR(ma.value / (area / axis.z), 1.0, 0.02);
        // seed outside the cylinder fails (above-threshold mode) unless snapping reaches it
        o.mode = CsaOptions::ABOVE;
        o.snapMm = 0.5;
        Measurement mf = measure_csa(v, pn, Vec3(12, 0, 0), o);
        CHECK(!mf.ok);
    }
    // Otsu on a bimodal vector
    std::vector<float> bi;
    for (int i = 0; i < 100; i++) { bi.push_back(10.f + i % 5); bi.push_back(200.f + i % 7); }
    double t;
    CHECK(otsu_threshold(bi, t));
    CHECK(t > 20 && t < 200);
    return 0;
}

static int test_measure() {
    Measurement d = measure_distance(Vec3(0, 0, 0), Vec3(3, 4, 12));
    CHECK_NEAR(d.value, 13, 1e-12);
    CHECK(d.unit == "mm");
    Measurement an = measure_angle(Vec3(0, 0, 0), Vec3(10, 0, 0), Vec3(0, 0, 0), Vec3(5, 5, 0), Vec3(0, 0, 1));
    CHECK_NEAR(an.value, 45, 1e-9);
    CHECK_NEAR(an.get("signed_deg"), 45, 1e-9);
    Measurement an2 = measure_angle(Vec3(0, 0, 0), Vec3(10, 0, 0), Vec3(0, 0, 0), Vec3(-5, 5, 0));
    CHECK_NEAR(an2.value, 45, 1e-9);        // acute angle between undirected lines
    CHECK_NEAR(an2.get("directed_deg"), 135, 1e-9);
    // Cobb-like: lines tilted +20 and -15 degrees from the x axis in the x-z plane
    double a1 = 20 * M_PI / 180, a2 = -15 * M_PI / 180;
    Measurement cobb = measure_angle(Vec3(0, 0, 0), Vec3(std::cos(a1), 0, std::sin(a1)), Vec3(0, 30, 0),
                                     Vec3(std::cos(a2), 30, std::sin(a2)));
    CHECK_NEAR(cobb.value, 35, 1e-9);
    Measurement pl = measure_point_line(Vec3(2, 5, 0), Vec3(0, 0, 0), Vec3(10, 0, 0));
    CHECK_NEAR(pl.value, 5, 1e-12);
    // listhesis: posterior wall of the lower body along z (z down = inferior), anterior = -y
    Measurement ls = measure_listhesis(Vec3(0, -6, 3), Vec3(0, 0, 0), Vec3(0, 0, -30), Vec3(0, -30, 0));
    CHECK_NEAR(ls.get("translation_mm"), 6, 1e-9);
    CHECK_NEAR(ls.value, 20, 1e-9);
    CHECK_NEAR(ls.get("meyerding_grade"), 1, 1e-9);
    Measurement rs = measure_listhesis(Vec3(0, 3, 3), Vec3(0, 0, 0), Vec3(0, 0, -30), Vec3(0, -30, 0));
    CHECK_NEAR(rs.value, -10, 1e-9);
    Measurement g2 = measure_listhesis(Vec3(0, -18, 3), Vec3(0, 0, 0), Vec3(0, 0, -30), Vec3(0, -30, 0));
    CHECK_NEAR(g2.get("meyerding_grade"), 3, 1e-9);
    // dhi
    Measurement dh = measure_dhi(Vec3(0, -30, 10), Vec3(0, 0, 6), Vec3(0, -30, 0), Vec3(0, 0, 0));
    CHECK_NEAR(dh.get("height_ant_mm"), 10, 1e-9);
    CHECK_NEAR(dh.get("height_post_mm"), 6, 1e-9);
    CHECK_NEAR(dh.get("height_mid_mm"), 8, 1e-9);
    CHECK_NEAR(dh.value, 8.0 / 30.0, 1e-9);
    // polygon area: tilted rectangle 10 x 5
    Vec3 e1 = Vec3(1, 1, 0).normalized(), e2 = Vec3(0, 0, 1);
    Measurement pa = measure_polygon_area({Vec3(1, 2, 3), Vec3(1, 2, 3) + e1 * 10, Vec3(1, 2, 3) + e1 * 10 + e2 * 5, Vec3(1, 2, 3) + e2 * 5});
    CHECK_NEAR(pa.value, 50, 1e-9);
    // ROI: f = x over a disc of radius 5 at x=10: mean 10, sd 2.5
    VolumeF v = make_axis_volume(60, 0.5, Vec3(-5, -15, -15));
    fill_world(v, [](const Vec3& p) { return p.x; });
    RoiSpec r;
    r.plane = plane_axial(Vec3(10, 0, 0), 30, 30, 0.25);
    r.center = Vec3(10, 0, 0);
    r.radius = 5;
    r.pixel = 0.1;
    Measurement rm = measure_roi(v, r);
    CHECK(rm.ok);
    CHECK_NEAR(rm.value, 10, 0.02);
    CHECK_NEAR(rm.get("sd"), 2.5, 0.03);
    CHECK_NEAR(rm.get("median"), 10, 0.05);
    CHECK_NEAR(rm.get("area_mm2") / (M_PI * 25), 1.0, 0.01);
    RoiSpec r2 = r;
    r2.center = Vec3(5, 0, 0);
    Measurement rm2 = measure_roi(v, r2);
    Measurement ra = measure_ratio(rm, rm2);
    CHECK(ra.ok);
    CHECK_NEAR(ra.value, 2.0, 0.01);
    RoiSpec r3 = r;
    r3.circle = false;
    r3.polygon = {Vec3(8, -2, 0), Vec3(12, -2, 0), Vec3(12, 2, 0), Vec3(8, 2, 0)};
    Measurement rp = measure_roi(v, r3);
    CHECK(rp.ok);
    CHECK_NEAR(rp.value, 10, 0.05);
    CHECK_NEAR(rp.get("area_mm2"), 16, 0.5);
    return 0;
}

static int test_png() {
    RGBImage img;
    img.w = 17;
    img.h = 9;
    img.rgb.assign(17 * 9 * 3, 0);
    for (size_t i = 0; i < img.rgb.size(); i++) img.rgb[i] = (uint8_t)(i * 7);
    static const uint8_t white[3] = {255, 255, 255};
    draw_text(img, 1, 1, "A1", 1, white);
    const char* path = "test_render_tmp.png";
    std::string err;
    CHECK(write_png(path, img, &err));
    int w = 0, h = 0, bd = 0, ct = -1;
    CHECK(read_png_header(path, w, h, bd, ct));
    CHECK(w == 17 && h == 9 && bd == 8 && ct == 2);
    std::vector<uint16_t> g(20 * 10, 1234);
    CHECK(write_png_gray16("test_render_tmp16.png", g, 20, 10, &err));
    CHECK(read_png_header("test_render_tmp16.png", w, h, bd, ct));
    CHECK(w == 20 && h == 10 && bd == 16 && ct == 0);
    // window/level + auto window
    std::vector<float> f = {0, 50, 100, 150, std::nanf("")};
    RGBImage o;
    window_to_rgb(f, 5, 1, 75, 150, o);
    CHECK(o.rgb[0] == 0 && o.rgb[3 * 2] == 170 && o.rgb[3 * 3] == 255 && o.rgb[3 * 4] == 0);
    double c, wd;
    auto_window(f, 0, 100, c, wd);
    CHECK_NEAR(c, 75, 1e-9);
    CHECK_NEAR(wd, 150, 1e-9);
    // text rendering touches pixels; scaled image has requested size
    RGBImage blank;
    blank.w = 40; blank.h = 12; blank.rgb.assign(40 * 12 * 3, 0);
    draw_text(blank, 1, 1, "L 12.5", 1, white, false);
    int lit = 0;
    for (size_t i = 0; i < blank.rgb.size(); i += 3) lit += blank.rgb[i] == 255;
    CHECK(lit > 20);
    RGBImage big = rescale_rgb(blank, 80, 24, false);
    CHECK(big.w == 80 && big.h == 24);
    std::remove(path);
    std::remove("test_render_tmp16.png");
    return 0;
}

static int test_overlay() {
    TissueConfig cfg;
    TissueClass c;
    c.id = 3;
    c.color[0] = 255; c.color[1] = 0; c.color[2] = 0;
    c.opacity = 1.0f;
    cfg.classes.push_back(c);
    RGBImage img;
    img.w = img.h = 5;
    img.rgb.assign(75, 100);
    std::vector<uint8_t> lab(25, 0);
    for (int y = 1; y < 4; y++)
        for (int x = 1; x < 4; x++) lab[y * 5 + x] = 3;
    RGBImage a = img;
    overlay_labels(a, lab, cfg, 0.5f, false);
    CHECK(a.rgb[(2 * 5 + 2) * 3] == 178 && a.rgb[(2 * 5 + 2) * 3 + 1] == 50);
    RGBImage b = img;
    overlay_labels(b, lab, cfg, 0.5f, true);
    CHECK(b.rgb[(2 * 5 + 2) * 3] == 100);                  // interior untouched
    CHECK(b.rgb[(1 * 5 + 1) * 3] > 150);                   // edge painted
    return 0;
}

static int test_cli(const char* exe) {
    if (!exe) { std::printf("no dicomproc path given, skipping\n"); return 77; }
    VolumeF v = make_axis_volume(32, 1.0, Vec3(-16, -16, -16));
    fill_world(v, [](const Vec3& p) { return 100 + p.x + 2 * p.z; });
    std::string err;
    CHECK(write_volume("test_render_cli.nii.gz", v, &err));
    std::string cmd = "'" + std::string(exe) + "' render --vol test_render_cli.nii.gz --plane axial --at 0,0,0 --fov 20x20 --pixel 0.5 --annot --scale 2 --out test_render_cli.png > /dev/null";
    CHECK(run_shell(cmd) == 0);
    int w, h, bd, ct;
    CHECK(read_png_header("test_render_cli.png", w, h, bd, ct));
    CHECK(w == 80 && h == 80);
    std::ifstream f("test_render_cli.png.json");
    std::stringstream ss;
    ss << f.rdbuf();
    std::string js = ss.str();
    CHECK(js.find("\"pixel_to_world\"") != std::string::npos);
    CHECK(js.find("\"source_volume\"") != std::string::npos);
    cmd = "'" + std::string(exe) + "' render --vol test_render_cli.nii.gz --montage --cols 4 --every 4 --out test_render_cli_m.png > /dev/null";
    CHECK(run_shell(cmd) == 0);
    cmd = "'" + std::string(exe) + "' render --vol test_render_cli.nii.gz --curved \"-10,0,0;0,0,0;10,0,5\" --halfwidth 8 --out test_render_cli_c.png > /dev/null";
    CHECK(run_shell(cmd) == 0);
    {
        std::ofstream b("test_render_cli_batch.json");
        b << "{\"defaults\": {\"vol\": \"test_render_cli.nii.gz\", \"annot\": true},"
             " \"jobs\": [{\"plane\": \"coronal\", \"at\": [0,0,0], \"out\": \"test_render_cli_b1.png\"},"
             " {\"oblique\": true, \"center\": [0,0,0], \"normal\": [1,0,1], \"fov\": [30,30], \"out\": \"test_render_cli_b2.png\"}]}";
    }
    cmd = "'" + std::string(exe) + "' render --batch test_render_cli_batch.json > /dev/null";
    CHECK(run_shell(cmd) == 0);
    CHECK(read_png_header("test_render_cli_b2.png", w, h, bd, ct));
    {
        std::ofstream b("test_render_cli_lm.json");
        b << "[{\"name\": \"d\", \"type\": \"distance\", \"p1\": [0,0,0], \"p2\": [3,4,12]},"
             " {\"name\": \"roi1\", \"type\": \"roi\", \"plane\": {\"type\": \"axial\"}, \"center\": [0,0,0], \"radius_mm\": 4},"
             " {\"name\": \"roi2\", \"type\": \"roi\", \"plane\": {\"type\": \"axial\"}, \"center\": [5,0,0], \"radius_mm\": 4},"
             " {\"name\": \"sir\", \"type\": \"ratio\", \"roi1\": \"roi2\", \"roi2\": \"roi1\"}]";
    }
    cmd = "'" + std::string(exe) + "' measure --vol test_render_cli.nii.gz --landmarks test_render_cli_lm.json --out test_render_cli_res.json --csv > /dev/null";
    CHECK(run_shell(cmd) == 0);
    std::ifstream r("test_render_cli_res.json");
    std::stringstream rs;
    rs << r.rdbuf();
    CHECK(rs.str().find("\"value\": 13") != std::string::npos);
    CHECK(rs.str().find("\"value\": 1.0") != std::string::npos);
    cmd = "'" + std::string(exe) + "' probe --vol test_render_cli.nii.gz --at 0,0,0 > /dev/null";
    CHECK(run_shell(cmd) == 0);
    cmd = "'" + std::string(exe) + "' world --vol test_render_cli.nii.gz --ijk 0,0,0 > /dev/null";
    CHECK(run_shell(cmd) == 0);
    for (const char* f2 : {"test_render_cli.nii.gz", "test_render_cli.png", "test_render_cli.png.json", "test_render_cli_m.png",
                           "test_render_cli_m.png.json", "test_render_cli_c.png", "test_render_cli_c.png.json",
                           "test_render_cli_batch.json", "test_render_cli_b1.png", "test_render_cli_b1.png.json",
                           "test_render_cli_b2.png", "test_render_cli_b2.png.json", "test_render_cli_lm.json",
                           "test_render_cli_res.json", "test_render_cli_res.csv"})
        std::remove(f2);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_render <case> [dicomproc]\n");
        return 2;
    }
    std::string c = argv[1];
    int rc = 0;
    if (c == "sample_plane") rc = test_sample_plane();
    else if (c == "conventions") rc = test_conventions();
    else if (c == "curved") rc = test_curved();
    else if (c == "csa") rc = test_csa();
    else if (c == "measure") rc = test_measure();
    else if (c == "png") rc = test_png();
    else if (c == "overlay") rc = test_overlay();
    else if (c == "cli") rc = test_cli(argc > 2 ? argv[2] : nullptr);
    else {
        std::fprintf(stderr, "unknown case %s\n", c.c_str());
        return 2;
    }
    if (rc == 77) return 77;
    if (g_fail) {
        std::printf("%d check(s) failed\n", g_fail);
        return 1;
    }
    std::printf("%s: OK\n", c.c_str());
    return rc;
}
