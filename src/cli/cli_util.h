// cli_util.h - small parsing/file helpers shared by cmd_render.cpp and cmd_measure.cpp.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "vec.h"

namespace cliutil {

inline std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> r;
    std::string cur;
    for (char c : s) {
        if (c == sep) { r.push_back(cur); cur.clear(); }
        else cur += c;
    }
    r.push_back(cur);
    return r;
}

inline bool parse_double(const std::string& s0, double& v) {
    std::string s = s0;
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t')) b++;
    s = s.substr(b);
    if (s.empty()) return false;
    char* e = nullptr;
    v = std::strtod(s.c_str(), &e);
    return e && *e == 0;
}

inline bool parse_list(const std::string& s, std::vector<double>& out, char sep = ',') {
    out.clear();
    for (auto& t : split(s, sep)) {
        double v;
        if (!parse_double(t, v)) return false;
        out.push_back(v);
    }
    return true;
}

inline bool parse_vec3(const std::string& s, dicom::Vec3& v) {
    std::vector<double> d;
    if (!parse_list(s, d) || d.size() != 3) return false;
    v = dicom::Vec3(d[0], d[1], d[2]);
    return true;
}

// "p;p;p" with p = "x,y,z"
inline bool parse_points(const std::string& s, std::vector<dicom::Vec3>& out) {
    out.clear();
    for (auto& t : split(s, ';')) {
        if (t.empty()) continue;
        dicom::Vec3 v;
        if (!parse_vec3(t, v)) return false;
        out.push_back(v);
    }
    return true;
}

inline bool read_text(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

inline bool write_text(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f << text;
    return f.good();
}

inline std::string basename_of(const std::string& p) {
    size_t i = p.find_last_of("/\\");
    return i == std::string::npos ? p : p.substr(i + 1);
}

}  // namespace cliutil
