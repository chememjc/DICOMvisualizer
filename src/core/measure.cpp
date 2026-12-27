// measure.cpp - see measure.h.
#include "measure.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <map>

namespace dicom {

static const double kPi = 3.14159265358979323846;

double Measurement::get(const std::string& key, double def) const {
    for (auto& kv : values)
        if (kv.first == key) return kv.second;
    return def;
}

Measurement Measurement::failure(const std::string& type, const std::string& msg) {
    Measurement m;
    m.type = type;
    m.ok = false;
    m.error = msg;
    m.value = std::nan("");
    return m;
}

static std::string fmt(double v, const char* unit, int prec = 1) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f %s", prec, v, unit);
    return b;
}

static Geom line(const std::string& role, const Vec3& a, const Vec3& b) {
    Geom g;
    g.kind = "line";
    g.role = role;
    g.pts = {a, b};
    return g;
}
static Geom point(const std::string& role, const Vec3& a) {
    Geom g;
    g.kind = "point";
    g.role = role;
    g.pts = {a};
    return g;
}

// ------------------------------------------------------------------ landmark based
Measurement measure_distance(const Vec3& p1, const Vec3& p2) {
    Measurement m;
    m.type = "distance";
    m.unit = "mm";
    m.value = (p2 - p1).norm();
    m.text = fmt(m.value, "mm");
    m.labelAt = (p1 + p2) * 0.5;
    m.add("dx", p2.x - p1.x);
    m.add("dy", p2.y - p1.y);
    m.add("dz", p2.z - p1.z);
    m.geom.push_back(line("caliper", p1, p2));
    return m;
}

Measurement measure_angle(const Vec3& a0, const Vec3& a1, const Vec3& b0, const Vec3& b1,
                          const Vec3& planeNormal) {
    Vec3 da = a1 - a0, db = b1 - b0;
    if (da.norm() < 1e-9 || db.norm() < 1e-9) return Measurement::failure("angle", "degenerate line (zero length)");
    Vec3 ua = da.normalized(), ub = db.normalized();
    double c = std::max(-1.0, std::min(1.0, ua.dot(ub)));
    double directed = std::acos(c) * 180.0 / kPi;
    Measurement m;
    m.type = "angle";
    m.unit = "deg";
    m.value = std::min(directed, 180.0 - directed);
    m.add("directed_deg", directed);
    if (planeNormal.norm() > 1e-9) {
        Vec3 n = planeNormal.normalized();
        double s = std::atan2(n.dot(ua.cross(ub)), ua.dot(ub)) * 180.0 / kPi;
        m.add("signed_deg", s);
    }
    m.text = fmt(m.value, "deg");
    // closest points of the two (infinite) lines -> vertex
    Vec3 w0 = a0 - b0;
    double A = ua.dot(ua), B = ua.dot(ub), C = ub.dot(ub), D = ua.dot(w0), E = ub.dot(w0);
    double den = A * C - B * B;
    Vec3 vertex = (a0 + a1 + b0 + b1) * 0.25;
    bool hasVertex = false;
    if (den > 1e-9) {
        double s = (B * E - C * D) / den, t = (A * E - B * D) / den;
        vertex = ((a0 + ua * s) + (b0 + ub * t)) * 0.5;
        hasVertex = true;
    }
    m.labelAt = vertex;
    m.add("has_intersection", hasVertex ? 1 : 0);
    m.geom.push_back(line("line1", a0, a1));
    m.geom.push_back(line("line2", b0, b1));
    if (hasVertex) m.geom.push_back(point("vertex", vertex));
    return m;
}

Measurement measure_point_line(const Vec3& p, const Vec3& a, const Vec3& b) {
    Vec3 d = b - a;
    if (d.norm() < 1e-9) return Measurement::failure("point_line", "degenerate line");
    Vec3 u = d.normalized();
    double t = (p - a).dot(u);
    Vec3 foot = a + u * t;
    Measurement m;
    m.type = "point_line";
    m.unit = "mm";
    m.value = (p - foot).norm();
    m.add("along_mm", t);
    m.text = fmt(m.value, "mm");
    m.labelAt = (p + foot) * 0.5;
    m.geom.push_back(line("reference_line", a, b));
    m.geom.push_back(line("perpendicular", p, foot));
    m.geom.push_back(point("foot", foot));
    return m;
}

Measurement measure_listhesis(const Vec3& upper_post_inf, const Vec3& lower_post_sup,
                              const Vec3& lower_post_inf, const Vec3& lower_ant_sup) {
    Vec3 d = lower_post_inf - lower_post_sup;
    double depth = (lower_ant_sup - lower_post_sup).norm();
    if (d.norm() < 1e-9 || depth < 1e-9) return Measurement::failure("listhesis", "degenerate landmarks");
    Vec3 u = d.normalized();
    double t = (upper_post_inf - lower_post_sup).dot(u);
    Vec3 foot = lower_post_sup + u * t;
    Vec3 perp = upper_post_inf - foot;
    Vec3 ant = lower_ant_sup - lower_post_sup;
    ant = ant - u * ant.dot(u);
    double sign = perp.dot(ant) >= 0 ? 1.0 : -1.0;
    double trans = sign * perp.norm();
    double pct = trans / depth * 100.0;
    double ap = std::fabs(pct);
    int grade = ap < 25 ? 1 : (ap < 50 ? 2 : (ap < 75 ? 3 : (ap <= 100 ? 4 : 5)));
    Measurement m;
    m.type = "listhesis";
    m.unit = "percent";
    m.value = pct;
    m.add("translation_mm", trans);
    m.add("depth_mm", depth);
    m.add("meyerding_grade", ap < 1e-9 ? 0 : grade);
    m.addStr("direction", std::fabs(trans) < 1e-6 ? "none" : (trans > 0 ? "anterolisthesis" : "retrolisthesis"));
    char b[96];
    std::snprintf(b, sizeof b, "%.1f mm (%.0f%%)", trans, pct);
    m.text = b;
    m.labelAt = (upper_post_inf + foot) * 0.5;
    m.geom.push_back(line("posterior_wall_line", lower_post_sup, lower_post_inf));
    m.geom.push_back(line("endplate_depth", lower_post_sup, lower_ant_sup));
    m.geom.push_back(line("translation", foot, upper_post_inf));
    m.geom.push_back(point("upper_post_inf", upper_post_inf));
    return m;
}

Measurement measure_dhi(const Vec3& uai, const Vec3& upi, const Vec3& las, const Vec3& lps,
                        double depthMm) {
    double depth = depthMm > 0 ? depthMm : (las - lps).norm();
    if (depth < 1e-9) return Measurement::failure("dhi", "degenerate vertebral depth");
    double ha = (uai - las).norm(), hp = (upi - lps).norm();
    Vec3 mu = (uai + upi) * 0.5, ml = (las + lps) * 0.5;
    double hm = (mu - ml).norm();
    double mean = (ha + hm + hp) / 3.0;
    Measurement m;
    m.type = "dhi";
    m.unit = "ratio";
    m.value = mean / depth;
    m.add("height_ant_mm", ha);
    m.add("height_mid_mm", hm);
    m.add("height_post_mm", hp);
    m.add("height_mean_mm", mean);
    m.add("depth_mm", depth);
    char b[64];
    std::snprintf(b, sizeof b, "DHI %.2f", m.value);
    m.text = b;
    m.labelAt = (mu + ml) * 0.5;
    m.geom.push_back(line("height_ant", uai, las));
    m.geom.push_back(line("height_mid", mu, ml));
    m.geom.push_back(line("height_post", upi, lps));
    m.geom.push_back(line("upper_endplate", uai, upi));
    m.geom.push_back(line("lower_endplate", las, lps));
    return m;
}

Measurement measure_polygon_area(const std::vector<Vec3>& pts) {
    if (pts.size() < 3) return Measurement::failure("polygon_area", "need at least 3 points");
    Vec3 n;
    for (size_t i = 0; i < pts.size(); i++) {
        const Vec3& a = pts[i];
        const Vec3& b = pts[(i + 1) % pts.size()];
        n = n + a.cross(b);
    }
    Measurement m;
    m.type = "polygon_area";
    m.unit = "mm2";
    m.value = 0.5 * n.norm();
    Vec3 c;
    for (auto& p : pts) c = c + p;
    c = c / (double)pts.size();
    // planarity: max distance to the best plane through the centroid
    Vec3 un = n.normalized();
    double dev = 0;
    for (auto& p : pts) dev = std::max(dev, std::fabs((p - c).dot(un)));
    m.add("max_out_of_plane_mm", dev);
    m.text = fmt(m.value, "mm2");
    m.labelAt = c;
    Geom g;
    g.kind = "polygon";
    g.role = "polygon";
    g.pts = pts;
    g.normal = un;
    m.geom.push_back(g);
    return m;
}

// ------------------------------------------------------------------ region based
bool otsu_threshold(const std::vector<float>& v, double& thr) {
    if (v.size() < 2) return false;
    float lo = v[0], hi = v[0];
    for (float x : v) { lo = std::min(lo, x); hi = std::max(hi, x); }
    if (!(hi > lo)) return false;
    const int NB = 256;
    std::vector<double> hist(NB, 0.0);
    for (float x : v) {
        int b = (int)((x - lo) / (hi - lo) * NB);
        hist[std::max(0, std::min(NB - 1, b))] += 1;
    }
    double total = (double)v.size(), sumAll = 0;
    for (int i = 0; i < NB; i++) sumAll += i * hist[i];
    double wB = 0, sumB = 0, best = -1;
    int bestI = 0, bestJ = 0;  // first / last bin attaining the maximum (plateau in a gap)
    for (int i = 0; i < NB; i++) {
        wB += hist[i];
        if (wB == 0) continue;
        double wF = total - wB;
        if (wF == 0) break;
        sumB += i * hist[i];
        double mB = sumB / wB, mF = (sumAll - sumB) / wF;
        double between = wB * wF * (mB - mF) * (mB - mF);
        if (between > best * (1 + 1e-12)) { best = between; bestI = bestJ = i; }
        else if (between >= best * (1 - 1e-12)) bestJ = i;
    }
    thr = lo + (0.5 * (bestI + bestJ) + 1.0) / NB * (hi - lo);
    return true;
}

namespace {

struct Grid {
    int w = 0, h = 0;
    std::vector<uint8_t> m;
    uint8_t& at(int x, int y) { return m[(size_t)y * w + x]; }
    uint8_t get(int x, int y) const { return (x < 0 || y < 0 || x >= w || y >= h) ? 0 : m[(size_t)y * w + x]; }
};

void flood4(const Grid& allowed, int sx, int sy, Grid& out) {
    out.w = allowed.w; out.h = allowed.h;
    out.m.assign(allowed.m.size(), 0);
    if (!allowed.get(sx, sy)) return;
    std::deque<std::pair<int, int>> q;
    q.push_back({sx, sy});
    out.at(sx, sy) = 1;
    while (!q.empty()) {
        auto [x, y] = q.front();
        q.pop_front();
        static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
        for (int k = 0; k < 4; k++) {
            int nx = x + dx[k], ny = y + dy[k];
            if (nx < 0 || ny < 0 || nx >= out.w || ny >= out.h) continue;
            if (!allowed.get(nx, ny) || out.get(nx, ny)) continue;
            out.at(nx, ny) = 1;
            q.push_back({nx, ny});
        }
    }
}

void fill_holes(Grid& g) {
    // flood the background from the border; whatever is not reached and not set is a hole
    Grid bg;
    bg.w = g.w; bg.h = g.h;
    bg.m.assign(g.m.size(), 0);
    std::deque<std::pair<int, int>> q;
    auto push = [&](int x, int y) {
        if (g.get(x, y) || bg.get(x, y) || x < 0 || y < 0 || x >= g.w || y >= g.h) return;
        bg.at(x, y) = 1;
        q.push_back({x, y});
    };
    for (int x = 0; x < g.w; x++) { push(x, 0); push(x, g.h - 1); }
    for (int y = 0; y < g.h; y++) { push(0, y); push(g.w - 1, y); }
    while (!q.empty()) {
        auto [x, y] = q.front();
        q.pop_front();
        push(x + 1, y); push(x - 1, y); push(x, y + 1); push(x, y - 1);
    }
    for (size_t i = 0; i < g.m.size(); i++)
        if (!bg.m[i]) g.m[i] = 1;
}

Grid morph(const Grid& g, int r, bool dilate) {
    Grid o = g;
    for (int y = 0; y < g.h; y++)
        for (int x = 0; x < g.w; x++) {
            bool any = false, all = true;
            for (int dy = -r; dy <= r && (dilate ? !any : all); dy++)
                for (int dx = -r; dx <= r; dx++) {
                    if (dx * dx + dy * dy > r * r) continue;
                    uint8_t v = g.get(x + dx, y + dy);
                    if (v) any = true; else all = false;
                    if (dilate ? any : !all) break;
                }
            o.at(x, y) = dilate ? any : all;
        }
    return o;
}

typedef std::pair<double, double> P2;

void dp_simplify(const std::vector<P2>& p, size_t a, size_t b, double tol, std::vector<char>& keep) {
    if (b <= a + 1) return;
    double ax = p[a].first, ay = p[a].second, bx = p[b].first, by = p[b].second;
    double dx = bx - ax, dy = by - ay, L = std::sqrt(dx * dx + dy * dy);
    double best = -1;
    size_t bi = a;
    for (size_t i = a + 1; i < b; i++) {
        double d = L > 0 ? std::fabs(dy * (p[i].first - ax) - dx * (p[i].second - ay)) / L
                         : std::hypot(p[i].first - ax, p[i].second - ay);
        if (d > best) { best = d; bi = i; }
    }
    if (best > tol) {
        keep[bi] = 1;
        dp_simplify(p, a, bi, tol, keep);
        dp_simplify(p, bi, b, tol, keep);
    }
}

// Outer boundary of a 4-connected mask as a closed pixel-corner polygon.
std::vector<P2> trace_contour(const Grid& g) {
    struct E { int x0, y0, x1, y1; bool used; };
    std::vector<E> edges;
    for (int y = 0; y < g.h; y++)
        for (int x = 0; x < g.w; x++) {
            if (!g.get(x, y)) continue;
            if (!g.get(x, y - 1)) edges.push_back({x, y, x + 1, y, false});
            if (!g.get(x + 1, y)) edges.push_back({x + 1, y, x + 1, y + 1, false});
            if (!g.get(x, y + 1)) edges.push_back({x + 1, y + 1, x, y + 1, false});
            if (!g.get(x - 1, y)) edges.push_back({x, y + 1, x, y, false});
        }
    std::multimap<int64_t, size_t> from;
    auto key = [&](int x, int y) { return (int64_t)y * (g.w + 2) + x; };
    for (size_t i = 0; i < edges.size(); i++) from.insert({key(edges[i].x0, edges[i].y0), i});
    std::vector<P2> best;
    double bestA = -1;
    for (size_t s = 0; s < edges.size(); s++) {
        if (edges[s].used) continue;
        std::vector<P2> loop;
        size_t cur = s;
        for (;;) {
            edges[cur].used = true;
            loop.push_back({(double)edges[cur].x0, (double)edges[cur].y0});
            int ex = edges[cur].x1, ey = edges[cur].y1;
            if (ex == edges[s].x0 && ey == edges[s].y0) break;
            int din_x = edges[cur].x1 - edges[cur].x0, din_y = edges[cur].y1 - edges[cur].y0;
            auto range = from.equal_range(key(ex, ey));
            long pick = -1;
            int bestTurn = -2;
            for (auto it = range.first; it != range.second; ++it) {
                const E& e = edges[it->second];
                if (e.used) continue;
                int dx = e.x1 - e.x0, dy = e.y1 - e.y0;
                // y-down image coords: right turn has cross(din, d) > 0
                int cr = din_x * dy - din_y * dx;
                int turn = cr > 0 ? 1 : (cr == 0 ? 0 : -1);
                if (turn > bestTurn) { bestTurn = turn; pick = (long)it->second; }
            }
            if (pick < 0) break;
            cur = (size_t)pick;
        }
        double a = 0;
        for (size_t i = 0; i < loop.size(); i++) {
            const P2& p = loop[i];
            const P2& q = loop[(i + 1) % loop.size()];
            a += p.first * q.second - q.first * p.second;
        }
        a = std::fabs(a) * 0.5;
        if (a > bestA) { bestA = a; best = loop; }
    }
    return best;
}

}  // namespace

Measurement measure_csa(const VolumeF& vol, const Plane& plane0, const Vec3& seed, const CsaOptions& opt) {
    if (vol.empty()) return Measurement::failure("csa", "empty volume");
    if (opt.pixel <= 0 || opt.windowMm <= 0) return Measurement::failure("csa", "invalid pixel/window");
    Plane pl = plane0;
    Vec3 n = plane_normal(pl);
    double off = (seed - pl.center).dot(n);
    Vec3 seedOnPlane = seed - n * off;
    pl.center = seedOnPlane;
    pl.pixel = opt.pixel;
    pl.width = pl.height = 2 * opt.windowMm;
    pl.slab = 0;
    std::vector<float> img;
    int w = 0, h = 0;
    if (!sample_plane(vol, pl, opt.interp, img, w, h)) return Measurement::failure("csa", "cannot sample plane");
    int sx = w / 2, sy = h / 2;
    double r2 = (opt.windowMm / opt.pixel) * (opt.windowMm / opt.pixel);
    auto inWin = [&](int x, int y) {
        double dx = x + 0.5 - w * 0.5, dy = y + 0.5 - h * 0.5;
        return dx * dx + dy * dy <= r2;
    };
    // seed value: mean of the 3x3 neighbourhood
    double sv = 0;
    int sn = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int x = sx + dx, y = sy + dy;
            if (x < 0 || y < 0 || x >= w || y >= h) continue;
            float v = img[(size_t)y * w + x];
            if (std::isfinite(v)) { sv += v; sn++; }
        }
    if (!sn) return Measurement::failure("csa", "seed is outside the volume");
    sv /= sn;

    CsaOptions::Mode mode = opt.mode;
    double lo = -1e300, hi = 1e300, thr = 0;
    std::string how;
    if (opt.hasLo || opt.hasHi) {
        if (opt.hasLo) lo = opt.lo;
        if (opt.hasHi) hi = opt.hi;
        how = "range";
        thr = opt.hasLo ? opt.lo : opt.hi;
        mode = CsaOptions::AUTO;
    } else {
        if (opt.fracOfSeed > 0) {
            thr = opt.fracOfSeed * sv;
            mode = CsaOptions::ABOVE;
            how = "frac_of_seed";
        } else if (opt.hasThreshold) {
            thr = opt.threshold;
            how = "fixed";
        } else {
            std::vector<float> vals;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    float v = img[(size_t)y * w + x];
                    if (std::isfinite(v) && inWin(x, y)) vals.push_back(v);
                }
            if (!otsu_threshold(vals, thr)) return Measurement::failure("csa", "otsu failed (flat window)");
            how = "otsu";
        }
        if (mode == CsaOptions::AUTO) mode = sv >= thr ? CsaOptions::ABOVE : CsaOptions::BELOW;
        if (mode == CsaOptions::ABOVE) lo = thr; else hi = thr;
    }
    Grid allowed;
    allowed.w = w; allowed.h = h;
    allowed.m.assign((size_t)w * h, 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float v = img[(size_t)y * w + x];
            allowed.at(x, y) = std::isfinite(v) && v >= lo && v <= hi && inWin(x, y);
        }
    // snap seed
    if (!allowed.get(sx, sy)) {
        int R = (int)std::ceil(opt.snapMm / opt.pixel);
        double bestD = 1e30;
        int bx = -1, by = -1;
        for (int y = std::max(0, sy - R); y <= std::min(h - 1, sy + R); y++)
            for (int x = std::max(0, sx - R); x <= std::min(w - 1, sx + R); x++) {
                double d = std::hypot((double)x - sx, (double)y - sy);
                if (allowed.get(x, y) && d <= R && d < bestD) { bestD = d; bx = x; by = y; }
            }
        if (bx < 0) {
            char b[160];
            std::snprintf(b, sizeof b, "seed value %.4g does not satisfy the threshold (%s %.4g); no qualifying pixel within %.1f mm",
                          sv, how.c_str(), thr, opt.snapMm);
            return Measurement::failure("csa", b);
        }
        sx = bx; sy = by;
    }
    Grid reg;
    if (opt.openMm > 0) {
        int r = std::max(1, (int)std::lround(opt.openMm / opt.pixel));
        Grid opened = morph(morph(allowed, r, false), r, true);
        // opening can only remove; keep the connected part containing the seed if it survived
        if (opened.get(sx, sy)) flood4(opened, sx, sy, reg);
        else flood4(allowed, sx, sy, reg);
    } else {
        flood4(allowed, sx, sy, reg);
    }
    bool touchesWin = false;
    for (int y = 0; y < h && !touchesWin; y++)
        for (int x = 0; x < w; x++) {
            if (!reg.get(x, y)) continue;
            if (!inWin(x + 1, y) || !inWin(x - 1, y) || !inWin(x, y + 1) || !inWin(x, y - 1)) { touchesWin = true; break; }
        }
    if (opt.fillHoles) fill_holes(reg);
    size_t cnt = 0;
    double cx = 0, cy = 0;
    int minx = w, maxx = -1, miny = h, maxy = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (reg.get(x, y)) {
                cnt++;
                cx += x + 0.5; cy += y + 0.5;
                minx = std::min(minx, x); maxx = std::max(maxx, x);
                miny = std::min(miny, y); maxy = std::max(maxy, y);
            }
    if (!cnt) return Measurement::failure("csa", "empty region");
    cx /= cnt; cy /= cnt;
    double area = cnt * opt.pixel * opt.pixel;

    std::vector<P2> loop = trace_contour(reg);
    std::vector<char> keep(loop.size() + 1, 0);
    std::vector<P2> closed = loop;
    if (!closed.empty()) closed.push_back(closed[0]);
    std::vector<P2> simp;
    if (closed.size() > 3) {
        keep.assign(closed.size(), 0);
        keep[0] = keep[closed.size() - 1] = 1;
        // split at the farthest point so the closed loop simplifies robustly
        size_t far = 0;
        double fd = -1;
        for (size_t i = 1; i + 1 < closed.size(); i++) {
            double d = std::hypot(closed[i].first - closed[0].first, closed[i].second - closed[0].second);
            if (d > fd) { fd = d; far = i; }
        }
        keep[far] = 1;
        dp_simplify(closed, 0, far, 0.5, keep);
        dp_simplify(closed, far, closed.size() - 1, 0.5, keep);
        for (size_t i = 0; i + 1 < closed.size(); i++)
            if (keep[i]) simp.push_back(closed[i]);
    } else {
        simp = loop;
    }
    double perim = 0;
    for (size_t i = 0; i < simp.size(); i++) {
        const P2& a = simp[i];
        const P2& b = simp[(i + 1) % simp.size()];
        perim += std::hypot(a.first - b.first, a.second - b.second);
    }
    perim *= opt.pixel;

    Measurement m;
    m.type = "csa";
    m.unit = "mm2";
    m.value = area;
    m.add("pixels", (double)cnt);
    m.add("pixel_mm", opt.pixel);
    m.add("threshold", thr);
    m.add("range_lo", lo < -1e299 ? std::nan("") : lo);
    m.add("range_hi", hi > 1e299 ? std::nan("") : hi);
    m.add("seed_value", sv);
    m.add("equivalent_diameter_mm", 2.0 * std::sqrt(area / kPi));
    m.add("perimeter_mm", perim);
    m.add("extent_u_mm", (maxx - minx + 1) * opt.pixel);
    m.add("extent_v_mm", (maxy - miny + 1) * opt.pixel);
    m.add("seed_plane_distance_mm", off);
    m.add("touches_window", touchesWin ? 1 : 0);
    m.addStr("threshold_method", how);
    m.addStr("mode", mode == CsaOptions::ABOVE ? "above" : (mode == CsaOptions::BELOW ? "below" : "range"));
    if (touchesWin) m.addStr("warning", "region reaches the analysis window border (possible leak); lower window_mm or use open_mm");
    m.text = fmt(area, "mm2");
    Vec3 cen = plane_pixel_to_world(pl, w, h, cx, cy);
    m.labelAt = cen;
    Geom c;
    c.kind = "polygon";
    c.role = "contour";
    c.normal = n;
    for (auto& p : simp) c.pts.push_back(plane_pixel_to_world(pl, w, h, p.first, p.second));
    m.geom.push_back(c);
    m.geom.push_back(point("centroid", cen));
    m.geom.push_back(point("seed", seedOnPlane));
    return m;
}

Measurement measure_roi(const VolumeF& vol, const RoiSpec& roi) {
    if (vol.empty()) return Measurement::failure("roi", "empty volume");
    Vec3 sp = vol.spacing();
    double pixel = roi.pixel > 0 ? roi.pixel : 0.5 * std::min(sp.x, std::min(sp.y, sp.z));
    Plane pl = roi.plane;
    Vec3 n = plane_normal(pl);
    // in-plane (u,v) coordinates relative to the anchor
    Vec3 anchor = roi.circle ? roi.center : (roi.polygon.empty() ? roi.center : roi.polygon[0]);
    if (!roi.circle && roi.polygon.size() < 3) return Measurement::failure("roi", "polygon needs >= 3 points");
    double off = (anchor - pl.center).dot(n);
    Vec3 base = anchor - n * off;  // anchor on the plane
    auto uv = [&](const Vec3& p) { return std::make_pair((p - base).dot(pl.u), (p - base).dot(pl.v)); };
    double umin, umax, vmin, vmax;
    std::vector<P2> poly;
    double ccx = 0, ccy = 0;
    if (roi.circle) {
        if (roi.radius <= 0) return Measurement::failure("roi", "radius must be > 0");
        auto c = uv(roi.center);
        ccx = c.first; ccy = c.second;
        umin = ccx - roi.radius; umax = ccx + roi.radius;
        vmin = ccy - roi.radius; vmax = ccy + roi.radius;
    } else {
        umin = vmin = 1e30; umax = vmax = -1e30;
        for (auto& p : roi.polygon) {
            auto c = uv(p);
            poly.push_back(c);
            umin = std::min(umin, c.first); umax = std::max(umax, c.first);
            vmin = std::min(vmin, c.second); vmax = std::max(vmax, c.second);
        }
    }
    Plane s = pl;
    s.slab = 0;
    s.pixel = pixel;
    s.center = base + pl.u * (0.5 * (umin + umax)) + pl.v * (0.5 * (vmin + vmax));
    s.width = (umax - umin) + 2 * pixel;
    s.height = (vmax - vmin) + 2 * pixel;
    std::vector<float> img;
    int w, h;
    if (!sample_plane(vol, s, roi.interp, img, w, h)) return Measurement::failure("roi", "cannot sample plane");
    std::vector<double> vals;
    double u0 = 0.5 * (umin + umax), v0 = 0.5 * (vmin + vmax);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double pu = u0 + (x + 0.5 - w * 0.5) * pixel, pv = v0 + (y + 0.5 - h * 0.5) * pixel;
            bool in;
            if (roi.circle) {
                in = std::hypot(pu - ccx, pv - ccy) <= roi.radius;
            } else {
                in = false;
                for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
                    if (((poly[i].second > pv) != (poly[j].second > pv)) &&
                        (pu < (poly[j].first - poly[i].first) * (pv - poly[i].second) /
                                          (poly[j].second - poly[i].second) + poly[i].first))
                        in = !in;
                }
            }
            float v = img[(size_t)y * w + x];
            if (in && std::isfinite(v)) vals.push_back(v);
        }
    if (vals.empty()) return Measurement::failure("roi", "ROI contains no valid pixels (outside volume?)");
    double mean = 0;
    for (double v : vals) mean += v;
    mean /= vals.size();
    double var = 0;
    for (double v : vals) var += (v - mean) * (v - mean);
    double sd = vals.size() > 1 ? std::sqrt(var / (vals.size() - 1)) : 0;
    std::vector<double> sorted = vals;
    std::sort(sorted.begin(), sorted.end());
    size_t N = sorted.size();
    double med = N % 2 ? sorted[N / 2] : 0.5 * (sorted[N / 2 - 1] + sorted[N / 2]);
    Measurement m;
    m.type = "roi";
    m.unit = "intensity";
    m.value = mean;
    m.add("sd", sd);
    m.add("median", med);
    m.add("min", sorted.front());
    m.add("max", sorted.back());
    m.add("n", (double)N);
    m.add("area_mm2", N * pixel * pixel);
    m.add("pixel_mm", pixel);
    char b[96];
    std::snprintf(b, sizeof b, "%.0f +/- %.0f", mean, sd);
    m.text = b;
    if (roi.circle) {
        m.labelAt = base + pl.u * ccx + pl.v * ccy;
        Geom g;
        g.kind = "circle";
        g.role = "roi";
        g.pts = {m.labelAt};
        g.radius = roi.radius;
        g.normal = n;
        m.geom.push_back(g);
    } else {
        Geom g;
        g.kind = "polygon";
        g.role = "roi";
        g.normal = n;
        Vec3 c;
        for (auto& p : poly) {
            Vec3 q = base + pl.u * p.first + pl.v * p.second;
            g.pts.push_back(q);
            c = c + q;
        }
        m.labelAt = c / (double)poly.size();
        m.geom.push_back(g);
    }
    return m;
}

Measurement measure_profile_width(const VolumeF& vol, const Vec3& p1, const Vec3& p2, bool dark,
                                  double fraction) {
    double L = (p2 - p1).norm();
    if (vol.empty() || L < 1e-6) return Measurement::failure("profile_width", "empty volume or zero-length line");
    Vec3 sp = vol.spacing();
    double step = 0.5 * std::min(sp.x, std::min(sp.y, sp.z));
    int n = (int)std::floor(L / step) + 1;
    if (n < 10) return Measurement::failure("profile_width", "line too short");
    Mat4 inv = vol.lps2ijk();
    Vec3 dir = (p2 - p1) / L;
    std::vector<double> prof(n);
    for (int i = 0; i < n; i++) prof[i] = vol.sampleLinear(inv.apply(p1 + dir * (i * step)));
    std::vector<double> sm(n);
    for (int i = 0; i < n; i++) {
        int a = std::max(0, i - 1), b = std::min(n - 1, i + 1);
        double acc = 0;
        for (int k = a; k <= b; k++) acc += prof[k];
        sm[i] = acc / (b - a + 1);
    }
    int m = std::max(2, n / 5);
    std::vector<double> ref(sm.begin(), sm.begin() + m);
    ref.insert(ref.end(), sm.end() - m, sm.end());
    std::sort(ref.begin(), ref.end());
    double surround = ref[ref.size() / 2];
    int ext = 0;
    for (int i = 0; i < n; i++)
        if (dark ? sm[i] < sm[ext] : sm[i] > sm[ext]) ext = i;
    double extv = sm[ext];
    if (std::fabs(surround - extv) < 1e-9) return Measurement::failure("profile_width", "flat profile");
    double level = extv + fraction * (surround - extv);
    auto inside = [&](double v) { return dark ? v < level : v > level; };
    int lo = ext, hi = ext;
    while (lo > 0 && inside(sm[lo - 1])) lo--;
    while (hi < n - 1 && inside(sm[hi + 1])) hi++;
    if (lo == 0 || hi == n - 1) return Measurement::failure("profile_width", "structure touches the line ends; extend the line");
    auto cross = [&](int a, int b) {  // crossing between sample a (inside) and b (outside)
        double va = sm[a], vb = sm[b];
        double t = (level - va) / (vb - va);
        return (a + t * (b - a)) * step;
    };
    double s0 = cross(lo, lo - 1), s1 = cross(hi, hi + 1);
    Measurement r;
    r.type = "profile_width";
    r.unit = "mm";
    r.value = s1 - s0;
    r.add("level", level);
    r.add("extremum", extv);
    r.add("surround", surround);
    r.add("edge1_s_mm", s0);
    r.add("edge2_s_mm", s1);
    Vec3 e0 = p1 + dir * s0, e1 = p1 + dir * s1;
    r.geom.push_back(line("caliper", e0, e1));
    r.geom.push_back(line("profile_line", p1, p2));
    r.labelAt = (e0 + e1) * 0.5;
    r.text = fmt(r.value, "mm");
    return r;
}

Measurement measure_peak(const VolumeF& vol, const Vec3& c, double radiusMm, bool findMax,
                         const Vec3& normal, double slabMm) {
    Vec3 nn = normal.normalized();
    if (vol.empty() || radiusMm <= 0) return Measurement::failure("peak", "empty volume or bad radius");
    Mat4 inv = vol.lps2ijk();
    Vec3 q = inv.apply(c);
    Vec3 sp = vol.spacing();
    int rx = (int)std::ceil(radiusMm / sp.x) + 1, ry = (int)std::ceil(radiusMm / sp.y) + 1,
        rz = (int)std::ceil(radiusMm / sp.z) + 1;
    int ci = (int)std::lround(q.x), cj = (int)std::lround(q.y), ck = (int)std::lround(q.z);
    double best = findMax ? -1e300 : 1e300;
    int bi = -1, bj = -1, bk = -1;
    for (int k = ck - rz; k <= ck + rz; k++)
        for (int j = cj - ry; j <= cj + ry; j++)
            for (int i = ci - rx; i <= ci + rx; i++) {
                if (i < 1 || j < 1 || k < 1 || i >= vol.nx - 1 || j >= vol.ny - 1 || k >= vol.nz - 1) continue;
                Vec3 d = vol.indexToWorld(Vec3(i, j, k)) - c;
                if (d.norm() > radiusMm) continue;
                if (slabMm > 0 && std::fabs(d.dot(nn)) > 0.5 * slabMm) continue;
                double acc = 0;
                for (int dk = -1; dk <= 1; dk++)
                    for (int dj = -1; dj <= 1; dj++)
                        for (int di = -1; di <= 1; di++) acc += vol.at(i + di, j + dj, k + dk);
                acc /= 27.0;
                if (findMax ? acc > best : acc < best) { best = acc; bi = i; bj = j; bk = k; }
            }
    if (bi < 0) return Measurement::failure("peak", "no voxels inside the search sphere");
    Measurement r;
    r.type = "peak";
    r.unit = "intensity";
    r.value = best;
    Vec3 w = vol.indexToWorld(Vec3(bi, bj, bk));
    r.add("x", w.x);
    r.add("y", w.y);
    r.add("z", w.z);
    r.add("raw_value", vol.at(bi, bj, bk));
    r.labelAt = w;
    r.text = fmt(best, "");
    r.geom.push_back(point("peak", w));
    return r;
}

Measurement measure_radial_edges(const VolumeF& vol, const Vec3& center, const Vec3& normal,
                                 double radiusMm, int nAngles, bool dark, double fraction,
                                 double minRunMm) {
    if (vol.empty() || radiusMm <= 1 || nAngles < 8) return Measurement::failure("radial_edges", "bad arguments");
    Vec3 n = normal.norm() > 1e-9 ? normal : Vec3(0, 0, 1);
    Plane pl = plane_oblique_radiological(center, n, Vec3(), 10, 10, 0.1);
    Vec3 sp = vol.spacing();
    double step = 0.4 * std::min(sp.x, std::min(sp.y, sp.z));
    int ns = (int)(radiusMm / step) + 1;
    Mat4 inv = vol.lps2ijk();
    int run = std::max(1, (int)std::lround(minRunMm / step));
    std::vector<P2> pts;  // (u,v) mm
    std::vector<Vec3> world;
    for (int a = 0; a < nAngles; a++) {
        double ang = 2 * kPi * a / nAngles;
        Vec3 dir = pl.u * std::cos(ang) + pl.v * std::sin(ang);
        std::vector<double> pr(ns);
        for (int i = 0; i < ns; i++) pr[i] = vol.sampleLinear(inv.apply(center + dir * (i * step)));
        std::vector<double> core(pr.begin(), pr.begin() + std::max(2, (int)(3.0 / step)));
        std::vector<double> sur(pr.begin() + (ns * 3) / 4, pr.end());
        std::sort(core.begin(), core.end());
        std::sort(sur.begin(), sur.end());
        double c = core[core.size() / 2], su = sur[sur.size() / 2];
        double contrast = dark ? su - c : c - su;
        if (contrast < 0.5 * std::fabs(su) || contrast <= 0) continue;
        double level = c + fraction * (su - c);
        int edge = -1;
        for (int i = 0; i + run < ns; i++) {
            bool ok = true;
            for (int k = 0; k <= run && ok; k++) ok = dark ? pr[i + k] >= level : pr[i + k] <= level;
            if (ok) { edge = i; break; }
        }
        if (edge <= 0) continue;
        double v0 = pr[edge - 1], v1 = pr[edge];
        double t = (v1 != v0) ? (level - v0) / (v1 - v0) : 0.5;
        double sEdge = (edge - 1 + std::max(0.0, std::min(1.0, t))) * step;
        Vec3 w = center + dir * sEdge;
        world.push_back(w);
        pts.push_back({sEdge * std::cos(ang), sEdge * std::sin(ang)});
    }
    if (pts.size() < 6) return Measurement::failure("radial_edges", "fewer than 6 valid edge directions");
    // Kasa circle fit: x^2+y^2 + D x + E y + F = 0
    double Sx = 0, Sy = 0, Sxx = 0, Syy = 0, Sxy = 0, Sxz = 0, Syz = 0, Sz = 0;
    for (auto& p : pts) {
        double z = p.first * p.first + p.second * p.second;
        Sx += p.first; Sy += p.second; Sxx += p.first * p.first; Syy += p.second * p.second;
        Sxy += p.first * p.second; Sxz += p.first * z; Syz += p.second * z; Sz += z;
    }
    double N = (double)pts.size();
    double A[3][4] = {{Sxx, Sxy, Sx, -Sxz}, {Sxy, Syy, Sy, -Syz}, {Sx, Sy, N, -Sz}};
    for (int c = 0; c < 3; c++) {
        int piv = c;
        for (int r = c + 1; r < 3; r++)
            if (std::fabs(A[r][c]) > std::fabs(A[piv][c])) piv = r;
        for (int j = 0; j < 4; j++) std::swap(A[c][j], A[piv][j]);
        if (std::fabs(A[c][c]) < 1e-12) return Measurement::failure("radial_edges", "degenerate circle fit");
        for (int r = 0; r < 3; r++) {
            if (r == c) continue;
            double f = A[r][c] / A[c][c];
            for (int j = c; j < 4; j++) A[r][j] -= f * A[c][j];
        }
    }
    double D = A[0][3] / A[0][0], E = A[1][3] / A[1][1], F = A[2][3] / A[2][2];
    double cu = -D / 2, cv = -E / 2, R2 = cu * cu + cv * cv - F;
    if (R2 <= 0) return Measurement::failure("radial_edges", "degenerate circle fit");
    double R = std::sqrt(R2), rms = 0;
    for (auto& p : pts) {
        double d = std::hypot(p.first - cu, p.second - cv) - R;
        rms += d * d;
    }
    rms = std::sqrt(rms / N);
    Measurement m;
    m.type = "radial_edges";
    m.unit = "mm";
    m.value = 2 * R;
    m.add("n_valid", N);
    m.add("n_angles", nAngles);
    m.add("rms_residual_mm", rms);
    m.add("max_extent_u_mm", [&] { double lo = 1e9, hi = -1e9; for (auto& p : pts) { lo = std::min(lo, p.first); hi = std::max(hi, p.first); } return hi - lo; }());
    m.add("max_extent_v_mm", [&] { double lo = 1e9, hi = -1e9; for (auto& p : pts) { lo = std::min(lo, p.second); hi = std::max(hi, p.second); } return hi - lo; }());
    Vec3 fc = center + pl.u * cu + pl.v * cv;
    m.add("fit_center_x", fc.x);
    m.add("fit_center_y", fc.y);
    m.add("fit_center_z", fc.z);
    m.labelAt = fc;
    m.text = fmt(m.value, "mm");
    Geom e;
    e.kind = "polyline";
    e.role = "edge_points";
    e.pts = world;
    m.geom.push_back(e);
    Geom c;
    c.kind = "circle";
    c.role = "fit_circle";
    c.pts = {fc};
    c.radius = R;
    c.normal = plane_normal(pl);
    m.geom.push_back(c);
    return m;
}

Measurement measure_ratio(const Measurement& a, const Measurement& b, const std::string& stat) {
    if (!a.ok || !b.ok) return Measurement::failure("ratio", "ROI measurement failed");
    double na = stat == "median" ? a.get("median") : a.value;
    double nb = stat == "median" ? b.get("median") : b.value;
    if (std::fabs(nb) < 1e-12) return Measurement::failure("ratio", "denominator ROI is zero");
    Measurement m;
    m.type = "ratio";
    m.unit = "ratio";
    m.value = na / nb;
    m.addStr("statistic", stat);
    m.add("numerator", na);
    m.add("denominator", nb);
    double ra = a.get("sd") / (std::fabs(na) > 1e-12 ? std::fabs(na) : 1), rb = b.get("sd") / std::fabs(nb);
    m.add("cv_propagated", std::sqrt(ra * ra + rb * rb));
    char buf[48];
    std::snprintf(buf, sizeof buf, "SIR %.2f", m.value);
    m.text = buf;
    m.labelAt = (a.labelAt + b.labelAt) * 0.5;
    for (auto& g : a.geom) m.geom.push_back(g);
    for (auto& g : b.geom) m.geom.push_back(g);
    if (!m.geom.empty()) m.geom[0].role = "roi1";
    if (m.geom.size() > a.geom.size()) m.geom[a.geom.size()].role = "roi2";
    return m;
}

}  // namespace dicom
