// volume.cpp - NIfTI-1 and NRRD I/O.
#include "cpu_affinity.h"
#include "volume.h"

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>
#include <type_traits>

namespace dicom {

Mat4 lps_to_ras(const Mat4& m) {
    Mat4 r = m;
    for (int j = 0; j < 4; j++) {
        r.m[0][j] = -m.m[0][j];
        r.m[1][j] = -m.m[1][j];
    }
    return r;
}

std::vector<size_t> label_histogram(const LabelVolume& l) {
    std::vector<size_t> h(256, 0);
    for (uint8_t v : l.data) h[v]++;
    return h;
}

double label_volume_mm3(const LabelVolume& l, int label) {
    size_t n = 0;
    for (uint8_t v : l.data)
        if (v == label) n++;
    Vec3 s = l.spacing();
    return (double)n * s.x * s.y * s.z;
}

namespace {

// Datatype codes (NIfTI numbering, reused internally for NRRD).
enum { DT_U8 = 2, DT_I16 = 4, DT_I32 = 8, DT_F32 = 16, DT_F64 = 64, DT_I8 = 256, DT_U16 = 512, DT_U32 = 768 };

template <class T> struct DtCode;
template <> struct DtCode<float> { static const int code = DT_F32; };
template <> struct DtCode<int16_t> { static const int code = DT_I16; };
template <> struct DtCode<uint8_t> { static const int code = DT_U8; };
template <> struct DtCode<uint16_t> { static const int code = DT_U16; };
template <> struct DtCode<int32_t> { static const int code = DT_I32; };

int dt_bytes(int code) {
    switch (code) {
        case DT_U8: case DT_I8: return 1;
        case DT_I16: case DT_U16: return 2;
        case DT_I32: case DT_U32: case DT_F32: return 4;
        case DT_F64: return 8;
        default: return 0;
    }
}

bool fail(std::string* err, const std::string& m) {
    if (err) *err = m;
    return false;
}

bool host_is_big() {
    uint16_t x = 1;
    uint8_t b;
    std::memcpy(&b, &x, 1);
    return b == 0;
}

void swap_bytes(uint8_t* p, size_t n, int sz) {
    if (sz <= 1) return;
    for (size_t i = 0; i < n; i++, p += sz) std::reverse(p, p + sz);
}

struct RawVol {
    int nx = 0, ny = 0, nz = 0;
    Mat4 ijk2lps;
    int code = 0;
    double slope = 1.0, inter = 0.0;
    std::vector<uint8_t> bytes;  // host byte order
};

template <class T>
bool raw_to_volume(const RawVol& r, Volume<T>& v, std::string* err) {
    size_t n = (size_t)r.nx * r.ny * r.nz;
    int bs = dt_bytes(r.code);
    if (!bs) return fail(err, "unsupported data type " + std::to_string(r.code));
    if (r.bytes.size() < n * bs) return fail(err, "data section shorter than expected");
    v.resize(r.nx, r.ny, r.nz);
    v.ijk2lps = r.ijk2lps;
    bool scale = (r.slope != 0.0 && (r.slope != 1.0 || r.inter != 0.0));
    const uint8_t* p = r.bytes.data();
    bool integral = !(std::is_same<T, float>::value);
    for (size_t i = 0; i < n; i++) {
        double d = 0;
        switch (r.code) {
            case DT_U8: d = p[i]; break;
            case DT_I8: d = (int8_t)p[i]; break;
            case DT_I16: { int16_t t; std::memcpy(&t, p + 2 * i, 2); d = t; break; }
            case DT_U16: { uint16_t t; std::memcpy(&t, p + 2 * i, 2); d = t; break; }
            case DT_I32: { int32_t t; std::memcpy(&t, p + 4 * i, 4); d = t; break; }
            case DT_U32: { uint32_t t; std::memcpy(&t, p + 4 * i, 4); d = t; break; }
            case DT_F32: { float t; std::memcpy(&t, p + 4 * i, 4); d = t; break; }
            default: { double t; std::memcpy(&t, p + 8 * i, 8); d = t; break; }
        }
        if (scale) d = d * r.slope + r.inter;
        if (integral) {
            d = std::floor(d + 0.5);
            double lo = (double)std::numeric_limits<T>::lowest(), hi = (double)std::numeric_limits<T>::max();
            if (d < lo) d = lo;
            if (d > hi) d = hi;
        }
        v.data[i] = (T)d;
    }
    return true;
}

bool ends_with(const std::string& s, const char* suf) {
    size_t n = std::strlen(suf);
    if (s.size() < n) return false;
    std::string t = s.substr(s.size() - n);
    for (auto& c : t) c = (char)std::tolower((unsigned char)c);
    return t == suf;
}

bool read_all(const std::string& path, std::vector<uint8_t>& out, bool gz, std::string* err) {
    if (gz) {
        gzFile f = gzopen(path.c_str(), "rb");
        if (!f) return fail(err, "cannot open " + path);
        gzbuffer(f, 1 << 20);
        out.clear();
        size_t cap = 1 << 22, used = 0;
        out.resize(cap);
        for (;;) {
            if (used == out.size()) out.resize(out.size() * 2);
            int got = gzread(f, out.data() + used, (unsigned)std::min<size_t>(out.size() - used, 1u << 30));
            if (got < 0) {
                gzclose(f);
                return fail(err, "gzip read error in " + path);
            }
            if (got == 0) break;
            used += got;
        }
        gzclose(f);
        out.resize(used);
        return true;
    }
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return fail(err, "cannot open " + path);
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out.resize(sz > 0 ? (size_t)sz : 0);
    size_t got = out.empty() ? 0 : std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (got != out.size()) return fail(err, "short read on " + path);
    return true;
}

bool is_gzip_file(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    unsigned char h[2] = {0, 0};
    size_t g = std::fread(h, 1, 2, f);
    std::fclose(f);
    return g == 2 && h[0] == 0x1f && h[1] == 0x8b;
}

bool gzip_compress(const uint8_t* in, size_t n, int level, std::vector<uint8_t>& out) {
    z_stream zs;
    std::memset(&zs, 0, sizeof zs);
    if (deflateInit2(&zs, level, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) return false;
    out.resize(deflateBound(&zs, (uLong)n) + 64);
    zs.next_in = const_cast<uint8_t*>(in);
    zs.avail_in = (uInt)n;
    zs.next_out = out.data();
    zs.avail_out = (uInt)out.size();
    int rc = deflate(&zs, Z_FINISH);
    out.resize(out.size() - zs.avail_out);
    deflateEnd(&zs);
    return rc == Z_STREAM_END;
}

bool gunzip_buffer(const uint8_t* in, size_t n, uint8_t* out, size_t outSize) {
    z_stream zs;
    std::memset(&zs, 0, sizeof zs);
    if (inflateInit2(&zs, 15 + 32) != Z_OK) return false;
    zs.next_in = const_cast<uint8_t*>(in);
    zs.avail_in = (uInt)n;
    zs.next_out = out;
    zs.avail_out = (uInt)outSize;
    int rc = inflate(&zs, Z_FINISH);
    size_t produced = outSize - zs.avail_out;
    inflateEnd(&zs);
    return (rc == Z_STREAM_END || rc == Z_OK || rc == Z_BUF_ERROR) && produced == outSize;
}

// ---------------------------------------------------------------- NIfTI
template <class V>
void put(uint8_t* h, size_t off, V v) {
    std::memcpy(h + off, &v, sizeof(V));
}
template <class V>
V get(const uint8_t* h, size_t off, bool swap) {
    uint8_t b[sizeof(V)];
    std::memcpy(b, h + off, sizeof(V));
    if (swap) std::reverse(b, b + sizeof(V));
    V v;
    std::memcpy(&v, b, sizeof(V));
    return v;
}

void mat_to_quatern(const Mat4& ras, double& qb, double& qc, double& qd, double& qx, double& qy,
                    double& qz, double& dx, double& dy, double& dz, double& qfac) {
    Vec3 c0 = ras.col(0), c1 = ras.col(1), c2 = ras.col(2);
    dx = c0.norm();
    dy = c1.norm();
    dz = c2.norm();
    qx = ras.m[0][3];
    qy = ras.m[1][3];
    qz = ras.m[2][3];
    // Orthonormalise (Gram-Schmidt) so the quaternion is exact for rotations.
    Vec3 e0 = c0.normalized();
    Vec3 e1 = (c1 - e0 * e0.dot(c1)).normalized();
    Vec3 e2 = e0.cross(e1);
    // Keep handedness of the original third column.
    qfac = 1.0;
    if (e2.dot(c2) < 0) qfac = -1.0;  // right-handed R requires flipping third column
    double r11 = e0.x, r21 = e0.y, r31 = e0.z;
    double r12 = e1.x, r22 = e1.y, r32 = e1.z;
    double r13 = e2.x, r23 = e2.y, r33 = e2.z;
    // R = [e0 e1 e2] is a proper rotation by construction (e2 = e0 x e1).
    double a = r11 + r22 + r33 + 1.0, b, c, d;
    if (a > 0.5) {
        a = 0.5 * std::sqrt(a);
        b = 0.25 * (r32 - r23) / a;
        c = 0.25 * (r13 - r31) / a;
        d = 0.25 * (r21 - r12) / a;
    } else {
        double xd = 1.0 + r11 - (r22 + r33);
        double yd = 1.0 + r22 - (r11 + r33);
        double zd = 1.0 + r33 - (r11 + r22);
        if (xd > 1.0) {
            b = 0.5 * std::sqrt(xd);
            c = 0.25 * (r12 + r21) / b;
            d = 0.25 * (r13 + r31) / b;
            a = 0.25 * (r32 - r23) / b;
        } else if (yd > 1.0) {
            c = 0.5 * std::sqrt(yd);
            b = 0.25 * (r12 + r21) / c;
            d = 0.25 * (r23 + r32) / c;
            a = 0.25 * (r13 - r31) / c;
        } else {
            d = 0.5 * std::sqrt(zd);
            b = 0.25 * (r13 + r31) / d;
            c = 0.25 * (r23 + r32) / d;
            a = 0.25 * (r21 - r12) / d;
        }
        if (a < 0.0) { a = -a; b = -b; c = -c; d = -d; }
    }
    qb = b;
    qc = c;
    qd = d;
}

Mat4 quatern_to_mat(double b, double c, double d, double qx, double qy, double qz, double dx,
                    double dy, double dz, double qfac) {
    double a = 1.0 - (b * b + c * c + d * d);
    if (a < 1e-7) {
        double s = 1.0 / std::sqrt(b * b + c * c + d * d);
        b *= s; c *= s; d *= s;
        a = 0.0;
    } else {
        a = std::sqrt(a);
    }
    if (dx <= 0) dx = 1;
    if (dy <= 0) dy = 1;
    if (dz <= 0) dz = 1;
    if (qfac < 0) dz = -dz;
    Mat4 m;
    m.m[0][0] = (a * a + b * b - c * c - d * d) * dx;
    m.m[0][1] = 2.0 * (b * c - a * d) * dy;
    m.m[0][2] = 2.0 * (b * d + a * c) * dz;
    m.m[1][0] = 2.0 * (b * c + a * d) * dx;
    m.m[1][1] = (a * a + c * c - b * b - d * d) * dy;
    m.m[1][2] = 2.0 * (c * d - a * b) * dz;
    m.m[2][0] = 2.0 * (b * d - a * c) * dx;
    m.m[2][1] = 2.0 * (c * d + a * b) * dy;
    m.m[2][2] = (a * a + d * d - c * c - b * b) * dz;
    m.m[0][3] = qx;
    m.m[1][3] = qy;
    m.m[2][3] = qz;
    return m;
}

bool write_nifti_raw(const std::string& path, int nx, int ny, int nz, const Mat4& lps, int code,
                     const void* data, size_t nbytes, std::string* err) {
    uint8_t h[352];
    std::memset(h, 0, sizeof h);
    put<int32_t>(h, 0, 348);
    h[38] = 'r';
    put<int16_t>(h, 40, 3);
    put<int16_t>(h, 42, (int16_t)nx);
    put<int16_t>(h, 44, (int16_t)ny);
    put<int16_t>(h, 46, (int16_t)nz);
    for (int i = 4; i < 8; i++) put<int16_t>(h, 40 + 2 * i, 1);
    put<int16_t>(h, 70, (int16_t)code);
    put<int16_t>(h, 72, (int16_t)(dt_bytes(code) * 8));
    Mat4 ras = lps_to_ras(lps);
    double qb, qc, qd, qx, qy, qz, dx, dy, dz, qfac;
    mat_to_quatern(ras, qb, qc, qd, qx, qy, qz, dx, dy, dz, qfac);
    put<float>(h, 76, (float)qfac);
    put<float>(h, 80, (float)dx);
    put<float>(h, 84, (float)dy);
    put<float>(h, 88, (float)dz);
    for (int i = 4; i < 8; i++) put<float>(h, 76 + 4 * i, 0.f);
    put<float>(h, 108, 352.f);
    put<float>(h, 112, 1.f);
    put<float>(h, 116, 0.f);
    h[123] = 2;  // NIFTI_UNITS_MM
    std::memcpy(h + 148, "dicomvw", 8);
    put<int16_t>(h, 252, 1);  // qform_code SCANNER_ANAT
    put<int16_t>(h, 254, 1);  // sform_code SCANNER_ANAT
    put<float>(h, 256, (float)qb);
    put<float>(h, 260, (float)qc);
    put<float>(h, 264, (float)qd);
    put<float>(h, 268, (float)qx);
    put<float>(h, 272, (float)qy);
    put<float>(h, 276, (float)qz);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) put<float>(h, 280 + 16 * r + 4 * c, (float)ras.m[r][c]);
    std::memcpy(h + 344, "n+1\0", 4);
    bool gz = ends_with(path, ".gz");
    if (gz) {
        // Parallel gzip: the header and 4 MiB slices of the data are deflated independently
        // (level 1 by default, DV_GZIP_LEVEL overrides) and concatenated as gzip members,
        // which every gzip reader accepts.
        int level = 1;
        if (const char* e = std::getenv("DV_GZIP_LEVEL")) level = std::max(1, std::min(9, std::atoi(e)));
        const size_t slice = (size_t)4 << 20;
        size_t nslices = (nbytes + slice - 1) / slice;
        std::vector<std::vector<uint8_t>> parts(nslices + 1);
        bool okAll = gzip_compress(h, 352, level, parts[0]);
        std::atomic<bool> bad(false);
        global_pool().parallel_for(0, (int64_t)nslices, [&](int64_t i) {
            size_t off = (size_t)i * slice, n = std::min(slice, nbytes - off);
            if (!gzip_compress((const uint8_t*)data + off, n, level, parts[i + 1])) bad = true;
        });
        if (!okAll || bad) return fail(err, "gzip compression failed");
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return fail(err, "cannot create " + path);
        bool ok = true;
        for (auto& pt : parts) ok = ok && std::fwrite(pt.data(), 1, pt.size(), f) == pt.size();
        if (std::fclose(f) != 0) ok = false;
        if (!ok) return fail(err, "write error on " + path);
    } else {
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return fail(err, "cannot create " + path);
        bool ok = std::fwrite(h, 1, 352, f) == 352 && std::fwrite(data, 1, nbytes, f) == nbytes;
        if (std::fclose(f) != 0) ok = false;
        if (!ok) return fail(err, "write error on " + path);
    }
    return true;
}

bool read_nifti_raw(const std::string& path, RawVol& r, std::string* err) {
    std::vector<uint8_t> buf;
    if (!read_all(path, buf, is_gzip_file(path), err)) return false;
    if (buf.size() < 348) return fail(err, "file too small for NIfTI header");
    const uint8_t* h = buf.data();
    bool swap = false;
    int32_t shdr = get<int32_t>(h, 0, false);
    if (shdr != 348) {
        if (get<int32_t>(h, 0, true) == 348) swap = true;
        else return fail(err, "not a NIfTI-1 file (sizeof_hdr)");
    }
    if (std::memcmp(h + 344, "n+1", 3) != 0 && std::memcmp(h + 344, "ni1", 3) != 0)
        return fail(err, "bad NIfTI magic");
    int ndim = get<int16_t>(h, 40, swap);
    if (ndim < 3) return fail(err, "NIfTI has fewer than 3 dimensions");
    r.nx = get<int16_t>(h, 42, swap);
    r.ny = get<int16_t>(h, 44, swap);
    r.nz = get<int16_t>(h, 46, swap);
    r.code = get<int16_t>(h, 70, swap);
    int bs = dt_bytes(r.code);
    if (!bs) return fail(err, "unsupported NIfTI datatype");
    float voff = get<float>(h, 108, swap);
    size_t off = (size_t)(voff < 352 ? 352 : voff);
    r.slope = get<float>(h, 112, swap);
    r.inter = get<float>(h, 116, swap);
    if (r.slope == 0.0) { r.slope = 1.0; r.inter = 0.0; }
    int qcode = get<int16_t>(h, 252, swap), scode = get<int16_t>(h, 254, swap);
    Mat4 ras;
    if (scode > 0) {
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 4; j++) ras.m[i][j] = get<float>(h, 280 + 16 * i + 4 * j, swap);
    } else if (qcode > 0) {
        double qfac = get<float>(h, 76, swap);
        ras = quatern_to_mat(get<float>(h, 256, swap), get<float>(h, 260, swap), get<float>(h, 264, swap),
                             get<float>(h, 268, swap), get<float>(h, 272, swap), get<float>(h, 276, swap),
                             get<float>(h, 80, swap), get<float>(h, 84, swap), get<float>(h, 88, swap),
                             qfac < 0 ? -1.0 : 1.0);
    } else {
        ras = Mat4();
        ras.m[0][0] = get<float>(h, 80, swap);
        ras.m[1][1] = get<float>(h, 84, swap);
        ras.m[2][2] = get<float>(h, 88, swap);
    }
    r.ijk2lps = ras_to_lps(ras);
    size_t n = (size_t)r.nx * r.ny * r.nz;
    if (off + n * bs > buf.size()) return fail(err, "NIfTI data section truncated");
    r.bytes.assign(buf.begin() + off, buf.begin() + off + n * bs);
    if (swap) swap_bytes(r.bytes.data(), n, bs);
    return true;
}

// ---------------------------------------------------------------- NRRD
const char* nrrd_type_name(int code) {
    switch (code) {
        case DT_U8: return "uint8";
        case DT_I8: return "int8";
        case DT_I16: return "int16";
        case DT_U16: return "uint16";
        case DT_I32: return "int32";
        case DT_U32: return "uint32";
        case DT_F32: return "float";
        default: return "double";
    }
}

int nrrd_type_code(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    if (s == "uchar" || s == "unsigned char" || s == "uint8" || s == "uint8_t") return DT_U8;
    if (s == "signed char" || s == "int8" || s == "int8_t") return DT_I8;
    if (s == "short" || s == "short int" || s == "signed short" || s == "signed short int" ||
        s == "int16" || s == "int16_t") return DT_I16;
    if (s == "ushort" || s == "unsigned short" || s == "unsigned short int" || s == "uint16" ||
        s == "uint16_t") return DT_U16;
    if (s == "int" || s == "signed int" || s == "int32" || s == "int32_t") return DT_I32;
    if (s == "uint" || s == "unsigned int" || s == "uint32" || s == "uint32_t") return DT_U32;
    if (s == "float") return DT_F32;
    if (s == "double") return DT_F64;
    return 0;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return std::string();
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

// Sign factors turning space coordinates into LPS.
bool nrrd_space_signs(std::string s, double sg[3]) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    std::string letters;
    if (s == "left-posterior-superior" || s == "lps") letters = "lps";
    else if (s == "right-anterior-superior" || s == "ras") letters = "ras";
    else if (s == "left-anterior-superior" || s == "las") letters = "las";
    else if (s == "right-posterior-superior" || s == "rps") letters = "rps";
    else if (s == "left-posterior-inferior" || s == "lpi") letters = "lpi";
    else if (s == "right-anterior-inferior" || s == "rai") letters = "rai";
    else if (s == "left-anterior-inferior" || s == "lai") letters = "lai";
    else if (s == "right-posterior-inferior" || s == "rpi") letters = "rpi";
    else if (s == "3d-right-handed" || s == "scanner-xyz") letters = "ras";
    else return false;
    sg[0] = letters[0] == 'l' ? 1 : -1;
    sg[1] = letters[1] == 'p' ? 1 : -1;
    sg[2] = letters[2] == 's' ? 1 : -1;
    return true;
}

bool parse_vec3(const std::string& s, size_t& pos, double v[3]) {
    size_t a = s.find('(', pos);
    if (a == std::string::npos) return false;
    size_t b = s.find(')', a);
    if (b == std::string::npos) return false;
    std::string in = s.substr(a + 1, b - a - 1);
    for (auto& c : in)
        if (c == ',') c = ' ';
    std::istringstream is(in);
    if (!(is >> v[0] >> v[1] >> v[2])) return false;
    pos = b + 1;
    return true;
}

bool write_nrrd_raw(const std::string& path, int nx, int ny, int nz, const Mat4& lps, int code,
                    const void* data, size_t nbytes, bool gzip, std::string* err) {
    char line[512];
    std::string hdr = "NRRD0004\n# written by dicomviewer\n";
    hdr += std::string("type: ") + nrrd_type_name(code) + "\n";
    hdr += "dimension: 3\nspace: left-posterior-superior\n";
    std::snprintf(line, sizeof line, "sizes: %d %d %d\n", nx, ny, nz);
    hdr += line;
    std::snprintf(line, sizeof line,
                  "space directions: (%.17g,%.17g,%.17g) (%.17g,%.17g,%.17g) (%.17g,%.17g,%.17g)\n",
                  lps.m[0][0], lps.m[1][0], lps.m[2][0], lps.m[0][1], lps.m[1][1], lps.m[2][1],
                  lps.m[0][2], lps.m[1][2], lps.m[2][2]);
    hdr += line;
    hdr += "kinds: domain domain domain\n";
    if (dt_bytes(code) > 1) hdr += host_is_big() ? "endian: big\n" : "endian: little\n";
    hdr += gzip ? "encoding: gzip\n" : "encoding: raw\n";
    std::snprintf(line, sizeof line, "space origin: (%.17g,%.17g,%.17g)\n\n", lps.m[0][3], lps.m[1][3],
                  lps.m[2][3]);
    hdr += line;
    std::vector<uint8_t> comp;
    const uint8_t* body = (const uint8_t*)data;
    size_t blen = nbytes;
    if (gzip) {
        if (!gzip_compress(body, nbytes, 4, comp)) return fail(err, "gzip compression failed");
        body = comp.data();
        blen = comp.size();
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return fail(err, "cannot create " + path);
    bool ok = std::fwrite(hdr.data(), 1, hdr.size(), f) == hdr.size() &&
              std::fwrite(body, 1, blen, f) == blen;
    if (std::fclose(f) != 0) ok = false;
    return ok ? true : fail(err, "write error on " + path);
}

bool read_nrrd_raw(const std::string& path, RawVol& r, std::string* err) {
    std::vector<uint8_t> buf;
    if (!read_all(path, buf, false, err)) return false;
    if (buf.size() < 8 || std::memcmp(buf.data(), "NRRD000", 7) != 0) return fail(err, "not a NRRD file");
    // header: lines until an empty line
    size_t pos = 0;
    std::string type, encoding = "raw", endian = "little", space, dirs, origin, sizes, dimension, datafile;
    bool firstLine = true;
    bool found = false;
    while (pos < buf.size()) {
        size_t e = pos;
        while (e < buf.size() && buf[e] != '\n') e++;
        std::string ln((const char*)buf.data() + pos, e - pos);
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        pos = e < buf.size() ? e + 1 : e;
        if (firstLine) { firstLine = false; continue; }
        if (ln.empty()) { found = true; break; }
        if (ln[0] == '#') continue;
        size_t c = ln.find(':');
        if (c == std::string::npos) continue;
        std::string key = trim(ln.substr(0, c));
        std::string val = trim(ln.substr(c + 1));
        if (!val.empty() && val[0] == '=') continue;  // key=value pairs
        if (key == "type") type = val;
        else if (key == "encoding") encoding = val;
        else if (key == "endian") endian = val;
        else if (key == "space") space = val;
        else if (key == "space directions") dirs = val;
        else if (key == "space origin") origin = val;
        else if (key == "sizes") sizes = val;
        else if (key == "dimension") dimension = val;
        else if (key == "data file" || key == "datafile") datafile = val;
    }
    if (!found && datafile.empty()) return fail(err, "NRRD header not terminated");
    if (std::atoi(dimension.c_str()) != 3) return fail(err, "only 3-D NRRD is supported");
    r.code = nrrd_type_code(type);
    if (!r.code) return fail(err, "unsupported NRRD type '" + type + "'");
    {
        std::istringstream is(sizes);
        if (!(is >> r.nx >> r.ny >> r.nz)) return fail(err, "bad NRRD sizes");
    }
    double sg[3] = {1, 1, 1};
    if (!space.empty() && !nrrd_space_signs(space, sg)) return fail(err, "unsupported NRRD space '" + space + "'");
    Mat4 m;
    if (!dirs.empty()) {
        size_t p = 0;
        for (int j = 0; j < 3; j++) {
            double v[3];
            if (!parse_vec3(dirs, p, v)) return fail(err, "bad NRRD space directions");
            for (int i = 0; i < 3; i++) m.m[i][j] = v[i] * sg[i];
        }
    }
    if (!origin.empty()) {
        size_t p = 0;
        double v[3];
        if (!parse_vec3(origin, p, v)) return fail(err, "bad NRRD space origin");
        for (int i = 0; i < 3; i++) m.m[i][3] = v[i] * sg[i];
    }
    r.ijk2lps = m;
    size_t n = (size_t)r.nx * r.ny * r.nz;
    int bs = dt_bytes(r.code);
    size_t want = n * bs;
    std::vector<uint8_t> fileData;
    const uint8_t* body = buf.data() + pos;
    size_t blen = buf.size() - pos;
    if (!datafile.empty()) {
        std::string dir = path;
        size_t sl = dir.find_last_of("/\\");
        dir = sl == std::string::npos ? std::string() : dir.substr(0, sl + 1);
        if (!read_all(dir + datafile, fileData, false, err)) return false;
        body = fileData.data();
        blen = fileData.size();
    }
    r.bytes.resize(want);
    if (encoding == "raw") {
        if (blen < want) return fail(err, "NRRD data section truncated");
        std::memcpy(r.bytes.data(), body, want);
    } else if (encoding == "gzip" || encoding == "gz") {
        if (!gunzip_buffer(body, blen, r.bytes.data(), want)) return fail(err, "NRRD gzip data invalid or short");
    } else {
        return fail(err, "unsupported NRRD encoding '" + encoding + "'");
    }
    bool fileBig = (endian == "big");
    if (bs > 1 && fileBig != host_is_big()) swap_bytes(r.bytes.data(), n, bs);
    return true;
}

}  // namespace

// ---------------------------------------------------------------- templates
template <class T>
bool write_nifti(const std::string& path, const Volume<T>& v, std::string* err) {
    return write_nifti_raw(path, v.nx, v.ny, v.nz, v.ijk2lps, DtCode<T>::code, v.data.data(),
                           v.data.size() * sizeof(T), err);
}
template <class T>
bool read_nifti(const std::string& path, Volume<T>& v, std::string* err) {
    RawVol r;
    if (!read_nifti_raw(path, r, err)) return false;
    return raw_to_volume(r, v, err);
}
template <class T>
bool write_nrrd(const std::string& path, const Volume<T>& v, std::string* err, bool gzip) {
    return write_nrrd_raw(path, v.nx, v.ny, v.nz, v.ijk2lps, DtCode<T>::code, v.data.data(),
                          v.data.size() * sizeof(T), gzip, err);
}
template <class T>
bool read_nrrd(const std::string& path, Volume<T>& v, std::string* err) {
    RawVol r;
    if (!read_nrrd_raw(path, r, err)) return false;
    return raw_to_volume(r, v, err);
}
template <class T>
bool write_volume(const std::string& path, const Volume<T>& v, std::string* err) {
    if (ends_with(path, ".nii") || ends_with(path, ".nii.gz")) return write_nifti(path, v, err);
    if (ends_with(path, ".nrrd")) return write_nrrd(path, v, err, true);
    return fail(err, "unknown volume extension: " + path);
}
template <class T>
bool read_volume(const std::string& path, Volume<T>& v, std::string* err) {
    if (ends_with(path, ".nii") || ends_with(path, ".nii.gz")) return read_nifti(path, v, err);
    if (ends_with(path, ".nrrd") || ends_with(path, ".nhdr")) return read_nrrd(path, v, err);
    return fail(err, "unknown volume extension: " + path);
}

#define DV_INST(T)                                                                         \
    template bool write_nifti<T>(const std::string&, const Volume<T>&, std::string*);       \
    template bool read_nifti<T>(const std::string&, Volume<T>&, std::string*);              \
    template bool write_nrrd<T>(const std::string&, const Volume<T>&, std::string*, bool);  \
    template bool read_nrrd<T>(const std::string&, Volume<T>&, std::string*);               \
    template bool write_volume<T>(const std::string&, const Volume<T>&, std::string*);      \
    template bool read_volume<T>(const std::string&, Volume<T>&, std::string*);
DV_INST(float)
DV_INST(int16_t)
DV_INST(uint8_t)
DV_INST(uint16_t)
DV_INST(int32_t)
#undef DV_INST

}  // namespace dicom
