// test_isolate.cpp - isolation tools: seed component (connectivity, classes, erosion split,
// speed), ROI box, island removal, hole filling, edit layer (brush, undo/redo, save/load).
// Usage: test_isolate <case> [scratch_dir]

#include <filesystem>
#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

#include "compat.h"
#include "isolate.h"
#include "vol_morph.h"

using namespace dicom;

static int g_fail = 0;
#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                           \
        }                                                                       \
    } while (0)

static std::string g_dir = ".";

static LabelVolume vol(int nx, int ny, int nz, double sx = 1, double sy = 1, double sz = 1) {
    LabelVolume v(nx, ny, nz, 0);
    v.ijk2lps = Mat4();
    v.ijk2lps.m[0][0] = sx;
    v.ijk2lps.m[1][1] = sy;
    v.ijk2lps.m[2][2] = sz;
    return v;
}

static size_t count(const LabelVolume& v, int lab) {
    size_t c = 0;
    for (uint8_t x : v.data) c += x == lab;
    return c;
}

static void test_seed_cc() {
    LabelVolume L = vol(20, 20, 20);
    // cube A (class 1) 2..6, cube B (class 1) touching A only at an edge, cube C (class 1)
    // touching A only at a corner, cube D (class 2) sharing a face with A
    auto box = [&](int x0, int y0, int z0, int x1, int y1, int z1, int lab) {
        for (int k = z0; k <= z1; k++)
            for (int j = y0; j <= y1; j++)
                for (int i = x0; i <= x1; i++) L.at(i, j, k) = (uint8_t)lab;
    };
    box(2, 2, 2, 6, 6, 6, 1);      // A: 125
    box(7, 7, 2, 9, 9, 6, 1);      // B: shares the edge x=6/7,y=6/7 -> 18/26 neighbours, 45 voxels
    box(7, 0, 7, 8, 1, 8, 1);      // C: corner (6,2,6)-(7,1,7): 26 only, 8 voxels
    box(2, 2, 7, 6, 6, 9, 2);      // D: face with A (class 2), 75 voxels
    int seed[3] = {4, 4, 4};
    LabelVolume m;
    IsolateResult r;
    IsolateOptions o;
    o.connectivity = 6;
    CHECK(isolate_component(L, ClassSelection::of({1}), seed, o, m, &r));
    CHECK(r.voxels == 125 && count(m, 1) == 125);
    o.connectivity = 18;
    CHECK(isolate_component(L, ClassSelection::of({1}), seed, o, m, &r));
    CHECK(r.voxels == 125 + 45);
    o.connectivity = 26;
    CHECK(isolate_component(L, ClassSelection::of({1}), seed, o, m, &r));
    CHECK(r.voxels == 125 + 45 + 8);
    CHECK(std::fabs(r.volumeMm3 - 178.0) < 1e-9);
    CHECK(r.bbox[0] == 2 && r.bbox[3] == 9 && r.bbox[1] == 0 && r.bbox[5] == 8);
    o.connectivity = 6;
    CHECK(isolate_component(L, ClassSelection::of({1, 2}), seed, o, m, &r));
    CHECK(r.voxels == 125 + 75);
    // seed outside the selection or the grid
    int bad[3] = {0, 19, 19};
    CHECK(!isolate_component(L, ClassSelection::of({1}), bad, o, m, &r));
    int out[3] = {-1, 0, 0};
    CHECK(!isolate_component(L, ClassSelection::of({1}), out, o, m, &r));
}

// Two spheres joined by a thin rod.
static LabelVolume dumbbell(double sx, double sy, double sz, double R, double rod, double gap, Vec3* cA, Vec3* cB) {
    double len = 2 * R + gap + 2 * R + 6;
    int nx = (int)std::ceil(len / sx), ny = (int)std::ceil((2 * R + 6) / sy), nz = (int)std::ceil((2 * R + 6) / sz);
    LabelVolume L = vol(nx, ny, nz, sx, sy, sz);
    Vec3 a(3 + R, 0.5 * ny * sy, 0.5 * nz * sz), b(3 + 3 * R + gap, a.y, a.z);
    for (int k = 0; k < nz; k++)
        for (int j = 0; j < ny; j++)
            for (int i = 0; i < nx; i++) {
                Vec3 p(i * sx, j * sy, k * sz);
                bool in = (p - a).norm() <= R || (p - b).norm() <= R;
                double ry = p.y - a.y, rz = p.z - a.z;
                if (p.x >= a.x && p.x <= b.x && std::sqrt(ry * ry + rz * rz) <= rod) in = true;
                if (in) L.at(i, j, k) = 3;
            }
    *cA = a;
    *cB = b;
    return L;
}

static void test_erosion_split() {
    const double sx = 0.5, sy = 0.5, sz = 0.7, R = 6.0, rod = 1.0, gap = 8.0;
    Vec3 a, b;
    LabelVolume L = dumbbell(sx, sy, sz, R, rod, gap, &a, &b);
    int seed[3] = {(int)std::lround(a.x / sx), (int)std::lround(a.y / sy), (int)std::lround(a.z / sz)};
    LabelVolume m;
    IsolateResult r;
    IsolateOptions o;
    o.connectivity = 26;
    CHECK(isolate_component(L, ClassSelection::of({3}), seed, o, m, &r));
    size_t total = count(L, 3);
    CHECK(r.voxels == total);
    o.erodeMm = 2.0;
    CHECK(isolate_component(L, ClassSelection::of({3}), seed, o, m, &r));
    std::printf("  dumbbell: plain %zu voxels, split %zu voxels, %d eroded components (%s), %.3f s\n", r.plainVoxels,
                r.voxels, r.erodedComponents, r.message.c_str(), r.seconds);
    CHECK(r.splitApplied && r.erodedComponents == 2);
    size_t inA = 0, inAtot = 0, inB = 0, rodKept = 0, rodTot = 0;
    for (int k = 0; k < L.nz; k++)
        for (int j = 0; j < L.ny; j++)
            for (int i = 0; i < L.nx; i++) {
                if (L.at(i, j, k) != 3) continue;
                Vec3 p(i * sx, j * sy, k * sz);
                bool A = (p - a).norm() <= R, B = (p - b).norm() <= R;
                if (A) inAtot++, inA += m.at(i, j, k);
                if (B) inB += m.at(i, j, k);
                if (!A && !B) rodTot++, rodKept += m.at(i, j, k);
            }
    std::printf("  sphere A kept %zu/%zu, sphere B voxels %zu, rod kept %zu/%zu\n", inA, inAtot, inB, rodKept, rodTot);
    CHECK(inA == inAtot);
    CHECK(inB == 0);
    // the rod is split near its middle (fronts meet halfway)
    CHECK(rodKept > rodTot * 0.35 && rodKept < rodTot * 0.65);
    // seed on the surface of A (eroded away): nearest surviving voxel is used
    int s2[3] = {(int)std::lround((a.x - R + 0.5) / sx), seed[1], seed[2]};
    CHECK(L.at(s2[0], s2[1], s2[2]) == 3);
    LabelVolume m2;
    CHECK(isolate_component(L, ClassSelection::of({3}), s2, o, m2, &r));
    CHECK(r.seedMoved && r.voxels == inA + rodKept);
    // seed in the middle of the rod: no surviving voxel within r -> plain component
    int s3[3] = {(int)std::lround(0.5 * (a.x + b.x) / sx), seed[1], seed[2]};
    CHECK(isolate_component(L, ClassSelection::of({3}), s3, o, m2, &r));
    CHECK(!r.splitApplied && r.voxels == total);
    // a radius smaller than the rod does not split
    o.erodeMm = 0.6;
    CHECK(isolate_component(L, ClassSelection::of({3}), seed, o, m2, &r));
    CHECK(!r.splitApplied && r.voxels == total);
}

static void test_speed() {
    // 512 x 512 x 400 volume, one large class-1 component (~40 % of the volume, random
    // class-2 inclusions) plus noise components
    LabelVolume L = vol(512, 512, 400, 0.4, 0.4, 0.5);
    std::mt19937 rng(1);
    std::uniform_int_distribution<int> u(0, 99);
    for (int k = 0; k < L.nz; k++)
        for (int j = 0; j < L.ny; j++)
            for (int i = 0; i < L.nx; i++) {
                double x = i - 256, y = j - 256, z = (k - 200) * 1.25;
                double r = std::sqrt(x * x + y * y + z * z);
                uint8_t v = 0;
                if (r < 230) v = u(rng) < 5 ? 2 : 1;
                else if (u(rng) < 3) v = 1;
                L.at(i, j, k) = v;
            }
    int seed[3] = {256, 256, 200};
    if (L.at(256, 256, 200) != 1) L.at(256, 256, 200) = 1;
    LabelVolume m;
    IsolateResult r;
    IsolateOptions o;
    for (int conn : {6, 26}) {
        o.connectivity = conn;
        // best of 3 runs: the requirement is about the algorithm, not about a busy machine
        double t = 1e30;
        for (int rep = 0; rep < 3; rep++) {
            auto t0 = std::chrono::steady_clock::now();
            CHECK(isolate_component(L, ClassSelection::of({1}), seed, o, m, &r));
            t = std::min(t, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
            if (t < 1.0) break;
        }
        std::printf("  512x512x400, %d-connectivity: component %zu voxels in %.3f s\n", conn, r.voxels, t);
        CHECK(r.voxels > 30000000);
#ifdef NDEBUG
        // 1 s on an idle host; scaled up when the 1-minute load exceeds a quarter of the cores (shared
        // machines, parallel ctest), so the check measures the algorithm, not the neighbours.
        double limit = 1.0;
        double la[1] = {0};
        unsigned nc = std::max(1u, std::thread::hardware_concurrency());
#ifndef _WIN32
        if (getloadavg(la, 1) == 1 && la[0] > 0.25 * nc) limit *= la[0] / (0.25 * nc);
#endif
        std::printf("  limit %.2f s (load %.1f, %u cores)\n", limit, la[0], nc);
        CHECK(t < limit);
#endif
    }
}

static void test_roi() {
    LabelVolume L = vol(40, 30, 20, 0.5, 0.5, 2.0);
    for (auto& x : L.data) x = 1;
    VoxelBox b = roi_box_from_voxels(Vec3(10.2, 25, 3), Vec3(4.5, 5.5, 7.0), L.nx, L.ny, L.nz);
    CHECK(b.lo[0] == 5 && b.hi[0] == 11 && b.lo[1] == 6 && b.hi[1] == 26 && b.lo[2] == 3 && b.hi[2] == 8);
    LabelVolume m = roi_mask(L, b);
    CHECK(count(m, 1) == b.voxels() && b.voxels() == 6u * 20u * 5u);
    // LPS box with a rotated + shifted affine
    LabelVolume R = L;
    double c = std::cos(0.4), s = std::sin(0.4);
    R.ijk2lps = Mat4();
    R.ijk2lps.setCol(0, Vec3(c, s, 0) * 0.5);
    R.ijk2lps.setCol(1, Vec3(-s, c, 0) * 0.5);
    R.ijk2lps.setCol(2, Vec3(0, 0, 2.0));
    R.ijk2lps.m[0][3] = -10;
    R.ijk2lps.m[1][3] = 5;
    R.ijk2lps.m[2][3] = 100;
    Vec3 pa = R.ijk2lps.apply(Vec3(5, 6, 3)), pb = R.ijk2lps.apply(Vec3(10, 25, 7));
    VoxelBox bl = roi_box_from_lps(pa, pb, R.ijk2lps, R.nx, R.ny, R.nz);
    // the LPS box of the two corners covers at least the voxel box between them
    CHECK(bl.lo[0] <= 5 && bl.hi[0] >= 11 && bl.lo[1] <= 6 && bl.hi[1] >= 26 && bl.lo[2] == 3 && bl.hi[2] == 8);
    // axis-aligned affine: LPS box == voxel box
    Vec3 qa = L.ijk2lps.apply(Vec3(5, 6, 3)), qb = L.ijk2lps.apply(Vec3(10, 25, 7));
    VoxelBox b2 = roi_box_from_lps(qb, qa, L.ijk2lps, L.nx, L.ny, L.nz);
    for (int a = 0; a < 3; a++) CHECK(b2.lo[a] == b.lo[a] && b2.hi[a] == b.hi[a]);
    // clipping
    VoxelBox bc = roi_box_from_voxels(Vec3(-5, -5, -5), Vec3(100, 100, 100), L.nx, L.ny, L.nz);
    CHECK(bc.voxels() == L.size());
    LabelVolume A = L;
    size_t ch = roi_apply(A, b, 0);
    CHECK(ch == L.size() - b.voxels() && count(A, 1) == b.voxels());
    // crop keeps world positions
    L.at(7, 10, 4) = 9;
    LabelVolume C = roi_crop(L, b);
    CHECK(C.nx == 6 && C.ny == 20 && C.nz == 5);
    CHECK(C.at(2, 4, 1) == 9);
    Vec3 w1 = L.ijk2lps.apply(Vec3(7, 10, 4)), w2 = C.ijk2lps.apply(Vec3(2, 4, 1));
    CHECK((w1 - w2).norm() < 1e-9);
}

static void test_islands() {
    LabelVolume L = vol(30, 30, 30, 1, 1, 2);  // voxel 2 mm3
    for (int k = 0; k < 30; k++)
        for (int j = 0; j < 30; j++)
            for (int i = 0; i < 30; i++) L.at(i, j, k) = i < 15 ? 1 : 2;
    L.at(25, 15, 15) = 1;                               // 1 voxel island of 1 in 2 (2 mm3)
    L.at(5, 5, 5) = 2; L.at(6, 5, 5) = 2;               // 2 voxel island of 2 in 1 (4 mm3)
    for (int k = 20; k < 23; k++)                       // 27-voxel island of 1 (54 mm3) in 2
        for (int j = 20; j < 23; j++)
            for (int i = 20; i < 23; i++) L.at(i, j, k) = 1;
    LabelVolume Z = L;
    IslandOptions o;
    o.minMm3 = 10;
    IslandReport r = remove_islands(L, ClassSelection::of({1, 2}), o);
    std::printf("  islands removed %zu, voxels changed %zu\n", r.componentsRemoved, r.voxelsChanged);
    CHECK(r.componentsRemoved == 2 && r.voxelsChanged == 3);
    CHECK(L.at(25, 15, 15) == 2 && L.at(5, 5, 5) == 1 && L.at(6, 5, 5) == 1 && L.at(21, 21, 21) == 1);
    // reassign to background
    LabelVolume B = Z;
    o.reassignToNeighbour = false;
    r = remove_islands(B, ClassSelection::of({1}), o);
    CHECK(r.componentsRemoved == 1 && B.at(25, 15, 15) == 0 && B.at(5, 5, 5) == 2);
    // larger threshold removes the 54 mm3 island too (class 1 only)
    LabelVolume C = Z;
    o.reassignToNeighbour = true;
    o.minMm3 = 60;
    r = remove_islands(C, ClassSelection::of({1}), o);
    CHECK(r.componentsRemoved == 2 && C.at(21, 21, 21) == 2);
}

static void test_holes() {
    LabelVolume L = vol(30, 30, 30);
    for (int k = 0; k < 30; k++)
        for (int j = 0; j < 30; j++)
            for (int i = 0; i < 30; i++) {
                double r = std::sqrt((i - 15.) * (i - 15.) + (j - 15.) * (j - 15.) + (k - 15.) * (k - 15.));
                if (r <= 10 && r > 7) L.at(i, j, k) = 1;  // hollow shell
            }
    L.at(15, 15, 15) = 2;  // other class inside the cavity
    size_t cavity = 0;
    for (int k = 0; k < 30; k++)
        for (int j = 0; j < 30; j++)
            for (int i = 0; i < 30; i++) {
                double r = std::sqrt((i - 15.) * (i - 15.) + (j - 15.) * (j - 15.) + (k - 15.) * (k - 15.));
                cavity += r <= 7;
            }
    LabelVolume A = L;
    size_t f = fill_holes_per_class(A, ClassSelection::of({1}));
    CHECK(f == cavity - 1 && A.at(15, 15, 15) == 2 && A.at(14, 15, 15) == 1);
    HoleFillOptions o;
    o.overwriteOtherClasses = true;
    LabelVolume B = L;
    f = fill_holes_per_class(B, ClassSelection::of({1}), o);
    CHECK(f == cavity && B.at(15, 15, 15) == 1);
    // open tube along z: no 3-D hole, but per-slice 2-D holes
    LabelVolume T = vol(20, 20, 10);
    size_t inner = 0;
    for (int k = 0; k < 10; k++)
        for (int j = 0; j < 20; j++)
            for (int i = 0; i < 20; i++) {
                double r = std::sqrt((i - 10.) * (i - 10.) + (j - 10.) * (j - 10.));
                if (r <= 8 && r > 5) T.at(i, j, k) = 4;
                inner += r <= 5;
            }
    LabelVolume T3 = T;
    CHECK(fill_holes_per_class(T3, ClassSelection::of({4})) == 0);
    HoleFillOptions o2;
    o2.fill3d = false;
    o2.perSlice2d = true;
    o2.sliceAxis = 2;
    LabelVolume T2 = T;
    CHECK(fill_holes_per_class(T2, ClassSelection::of({4}), o2) == inner);
    // slices along x do not see a closed ring
    o2.sliceAxis = 0;
    LabelVolume Tx = T;
    CHECK(fill_holes_per_class(Tx, ClassSelection::of({4}), o2) == 0);
    o2.sliceAxis = -1;
    LabelVolume Ta = T;
    CHECK(fill_holes_per_class(Ta, ClassSelection::of({4}), o2) == inner);
}

static bool file_exists(const std::string& p) {
    return dicom::plat::exists(p);
}

static void test_edits() {
    LabelVolume base = vol(40, 40, 30, 0.5, 0.5, 1.0);
    for (int k = 0; k < 30; k++)
        for (int j = 0; j < 40; j++)
            for (int i = 0; i < 40; i++) base.at(i, j, k) = i < 20 ? 1 : 2;
    LabelEdits E(base);
    Brush b;
    b.center = Vec3(20, 20, 15);
    b.radiusMm = 3.0;
    b.mode = BrushMode::Paint;
    b.label = 5;
    size_t expect = 0;
    for (int k = 0; k < 30; k++)
        for (int j = 0; j < 40; j++)
            for (int i = 0; i < 40; i++) {
                double x = (i - 20) * 0.5, y = (j - 20) * 0.5, z = (k - 15) * 1.0;
                expect += x * x + y * y + z * z <= 9.0 + 1e-9;
            }
    size_t n1 = E.apply_brush(base, b);
    CHECK(n1 == expect && E.edited_count() == expect && E.undo_depth() == 1);
    LabelVolume m1 = E.merged(base);
    CHECK(count(m1, 5) == expect);
    // disc in the axial plane: one slice
    Brush d = b;
    d.shape = BrushShape::Disc;
    d.planeNormal = Vec3(0, 0, 1);
    d.center = Vec3(10, 10, 5);
    d.label = 6;
    size_t n2 = E.apply_brush(base, d);
    size_t disc = 0;
    for (int j = 0; j < 40; j++)
        for (int i = 0; i < 40; i++) {
            double x = (i - 10) * 0.5, y = (j - 10) * 0.5;
            disc += x * x + y * y <= 9.0 + 1e-9;
        }
    CHECK(n2 == disc);
    LabelVolume m2 = E.merged(base);
    for (int k = 0; k < 30; k++) {
        size_t c = 0;
        for (int j = 0; j < 40; j++)
            for (int i = 0; i < 40; i++) c += m2.at(i, j, k) == 6;
        CHECK(c == (k == 5 ? disc : 0));
    }
    // disc with a half-integer centre still paints exactly one layer
    Brush dh = d;
    dh.center = Vec3(30, 30, 20.5);
    dh.label = 8;
    E.apply_brush(base, dh);
    LabelVolume mh = E.merged(base);
    size_t l20 = 0, l21 = 0;
    for (int j = 0; j < 40; j++)
        for (int i = 0; i < 40; i++) l20 += mh.at(i, j, 20) == 8, l21 += mh.at(i, j, 21) == 8;
    CHECK(l20 + l21 > 0 && (l20 == 0 || l21 == 0));
    E.undo();
    // restricted erase to background: only class 2 voxels inside the sphere
    Brush e = b;
    e.mode = BrushMode::EraseToBackground;
    e.radiusMm = 5.0;
    e.restrict = true;
    e.restrictTo = ClassSelection::of({2});
    E.apply_brush(base, e);
    LabelVolume m3 = E.merged(base);
    CHECK(m3.at(27, 20, 15) == 0);   // class 2 -> 0 (3.5 mm from the centre)
    CHECK(m3.at(13, 20, 15) == 1);   // class 1 untouched
    CHECK(m3.at(20, 20, 15) == 5);   // painted 5 is not class 2: untouched
    // erase to previous inside the painted sphere restores the base
    Brush p = b;
    p.mode = BrushMode::EraseToPrevious;
    p.restrict = false;
    E.apply_brush(base, p);
    LabelVolume m4 = E.merged(base);
    CHECK(m4.at(20, 20, 15) == base.at(20, 20, 15) && count(m4, 5) == 0);
    CHECK(E.undo_depth() == 4);
    // undo / redo
    CHECK(E.undo());
    LabelVolume u1 = E.merged(base);
    CHECK(u1.data == m3.data);
    CHECK(E.undo());
    LabelVolume u2 = E.merged(base);
    CHECK(u2.data == m2.data);
    CHECK(E.redo());
    CHECK(E.merged(base).data == m3.data);
    CHECK(E.redo());
    CHECK(E.merged(base).data == m4.data);
    CHECK(!E.redo());
    CHECK(E.undo() && E.undo() && E.undo() && E.undo());
    CHECK(E.edited_count() == 0 && !E.undo());
    CHECK(E.merged(base).data == base.data);
    CHECK(E.redo());
    // a new edit clears the redo stack
    Brush q = b;
    q.center = Vec3(5, 35, 25);
    q.label = 7;
    E.apply_brush(base, q);
    CHECK(E.redo_depth() == 0 && !E.redo());
    // stroke grouping: three dabs, one undo step
    size_t depth = E.undo_depth();
    E.begin_stroke();
    for (int t = 0; t < 3; t++) {
        Brush s = b;
        s.label = 9;
        s.radiusMm = 1.5;
        s.center = Vec3(10 + 2 * t, 30, 10);
        E.apply_brush(base, s);
    }
    E.end_stroke();
    CHECK(E.undo_depth() == depth + 1);
    LabelVolume ms = E.merged(base);
    CHECK(count(ms, 9) > 0);
    E.undo();
    CHECK(count(E.merged(base), 9) == 0);
    E.redo();
    CHECK(E.merged(base).data == ms.data);
    // painting the base label creates no overlay entry
    LabelEdits F(base);
    Brush same = b;
    same.label = 1;
    same.center = Vec3(5, 5, 5);
    CHECK(F.apply_brush(base, same) == 0 && F.edited_count() == 0 && F.undo_depth() == 0);
    // label 255 and label 0 paint survive the NIfTI encoding (value + 1)
    Brush b255 = b;
    b255.center = Vec3(35, 5, 3);
    b255.label = 255;
    E.apply_brush(base, b255);
    Brush b0 = b;
    b0.center = Vec3(35, 35, 3);
    b0.label = 0;
    E.apply_brush(base, b0);
    LabelVolume ref = E.merged(base);
    // save / load roundtrip (binary and NIfTI)
    for (std::string ext : {std::string(".dvedits"), std::string(".nii.gz")}) {
        std::string path = g_dir + "/test_isolate_edits" + ext;
        std::string err;
        CHECK(E.save(path, &err));
        CHECK(file_exists(path) && file_exists(path + ".json"));
        LabelEdits G;
        CHECK(G.load(path, &err));
        if (!err.empty()) std::printf("  %s\n", err.c_str());
        CHECK(G.nx() == base.nx && G.ny() == base.ny && G.nz() == base.nz);
        CHECK(G.edited_count() == E.edited_count());
        CHECK(G.merged(base).data == ref.data);
        CHECK(G.undo_depth() == 0);
        std::error_code ec;
        const auto bytes = std::filesystem::file_size(path, ec);
        std::printf("  %s: %zu edited voxels, %lld bytes\n", ext.c_str(), E.edited_count(), (long long)bytes);
    }
    LabelEdits H;
    std::string err;
    CHECK(!H.load(g_dir + "/does_not_exist.dvedits", &err) && !err.empty());
    // merge_into
    LabelVolume mm = base;
    E.merge_into(mm);
    CHECK(mm.data == ref.data);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: test_isolate <case> [scratch_dir]\n");
        return 2;
    }
    std::string c = argv[1];
    if (argc > 2) g_dir = argv[2];
    if (c == "seed_cc") test_seed_cc();
    else if (c == "erosion_split") test_erosion_split();
    else if (c == "speed") test_speed();
    else if (c == "roi") test_roi();
    else if (c == "islands") test_islands();
    else if (c == "holes") test_holes();
    else if (c == "edits") test_edits();
    else {
        std::printf("unknown case %s\n", c.c_str());
        return 2;
    }
    std::printf("%s: %s\n", c.c_str(), g_fail ? "FAIL" : "ok");
    return g_fail ? 1 : 0;
}
