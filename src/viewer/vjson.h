// vjson.h - tiny JSON value, parser and writer used by the viewer (prefs, state dump).
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace mv {

struct JV {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<JV> a;
    std::vector<std::pair<std::string, JV>> o;

    JV() {}
    static JV null() { return JV(); }
    static JV boolean(bool v) { JV j; j.t = Bool; j.b = v; return j; }
    static JV num(double v) { JV j; j.t = Num; j.n = v; return j; }
    static JV str(const std::string& v) { JV j; j.t = Str; j.s = v; return j; }
    static JV arr() { JV j; j.t = Arr; return j; }
    static JV obj() { JV j; j.t = Obj; return j; }
    static JV vec3(double x, double y, double z) {
        JV j = arr(); j.push(num(x)); j.push(num(y)); j.push(num(z)); return j;
    }
    JV& push(const JV& v) { a.push_back(v); return *this; }
    JV& set(const std::string& k, const JV& v) {
        for (auto& kv : o) if (kv.first == k) { kv.second = v; return *this; }
        o.push_back(std::make_pair(k, v));
        return *this;
    }
    const JV* get(const std::string& k) const {
        for (auto& kv : o) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    double numOr(double d) const { return t == Num ? n : (t == Bool ? (b ? 1 : 0) : d); }
};

inline void json_escape(const std::string& s, std::string& out) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c >= 0x7f) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else out += (char)c;
        }
    }
    out += '"';
}

inline void json_dump(const JV& v, std::string& out, int ind = 0) {
    std::string pad((size_t)ind * 2, ' '), pad2((size_t)(ind + 1) * 2, ' ');
    switch (v.t) {
        case JV::Null: out += "null"; break;
        case JV::Bool: out += v.b ? "true" : "false"; break;
        case JV::Num: {
            if (!std::isfinite(v.n)) { out += "null"; break; }
            char buf[40];
            if (v.n == std::floor(v.n) && std::fabs(v.n) < 1e15) std::snprintf(buf, sizeof buf, "%.0f", v.n);
            else std::snprintf(buf, sizeof buf, "%.9g", v.n);
            out += buf;
            break;
        }
        case JV::Str: json_escape(v.s, out); break;
        case JV::Arr: {
            bool simple = true;
            for (auto& e : v.a) if (e.t == JV::Arr || e.t == JV::Obj) simple = false;
            if (v.a.empty()) { out += "[]"; break; }
            if (simple) {
                out += "[";
                for (size_t i = 0; i < v.a.size(); i++) { if (i) out += ", "; json_dump(v.a[i], out, ind + 1); }
                out += "]";
            } else {
                out += "[\n";
                for (size_t i = 0; i < v.a.size(); i++) {
                    out += pad2; json_dump(v.a[i], out, ind + 1);
                    out += (i + 1 < v.a.size()) ? ",\n" : "\n";
                }
                out += pad + "]";
            }
            break;
        }
        case JV::Obj: {
            if (v.o.empty()) { out += "{}"; break; }
            out += "{\n";
            for (size_t i = 0; i < v.o.size(); i++) {
                out += pad2; json_escape(v.o[i].first, out); out += ": ";
                json_dump(v.o[i].second, out, ind + 1);
                out += (i + 1 < v.o.size()) ? ",\n" : "\n";
            }
            out += pad + "}";
            break;
        }
    }
}

struct JParser {
    const std::string& s;
    size_t p = 0;
    std::string err;
    explicit JParser(const std::string& str) : s(str) {}
    void ws() { while (p < s.size() && (s[p] == ' ' || s[p] == '\n' || s[p] == '\t' || s[p] == '\r')) p++; }
    bool fail(const char* m) { if (err.empty()) err = std::string(m) + " at offset " + std::to_string(p); return false; }
    bool lit(const char* w) {
        size_t n = std::string(w).size();
        if (s.compare(p, n, w) == 0) { p += n; return true; }
        return false;
    }
    bool str(std::string& out) {
        if (p >= s.size() || s[p] != '"') return fail("expected string");
        p++;
        while (p < s.size() && s[p] != '"') {
            char c = s[p++];
            if (c == '\\' && p < s.size()) {
                char e = s[p++];
                switch (e) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case 'u': {
                        unsigned v = (unsigned)std::strtoul(s.substr(p, 4).c_str(), nullptr, 16);
                        p += 4;
                        out += (v < 128) ? (char)v : '?';
                        break;
                    }
                    default: out += e;
                }
            } else out += c;
        }
        if (p >= s.size()) return fail("unterminated string");
        p++;
        return true;
    }
    bool val(JV& v, int depth = 0) {
        if (depth > 64) return fail("too deep");
        ws();
        if (p >= s.size()) return fail("unexpected end");
        char c = s[p];
        if (c == '{') {
            p++; v = JV::obj(); ws();
            if (p < s.size() && s[p] == '}') { p++; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!str(k)) return false;
                ws();
                if (p >= s.size() || s[p] != ':') return fail("expected ':'");
                p++;
                JV e;
                if (!val(e, depth + 1)) return false;
                v.o.push_back(std::make_pair(k, e));
                ws();
                if (p < s.size() && s[p] == ',') { p++; continue; }
                if (p < s.size() && s[p] == '}') { p++; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            p++; v = JV::arr(); ws();
            if (p < s.size() && s[p] == ']') { p++; return true; }
            for (;;) {
                JV e;
                if (!val(e, depth + 1)) return false;
                v.a.push_back(e);
                ws();
                if (p < s.size() && s[p] == ',') { p++; continue; }
                if (p < s.size() && s[p] == ']') { p++; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') { v = JV::str(""); return str(v.s); }
        if (lit("true")) { v = JV::boolean(true); return true; }
        if (lit("false")) { v = JV::boolean(false); return true; }
        if (lit("null")) { v = JV(); return true; }
        char* end = nullptr;
        double d = std::strtod(s.c_str() + p, &end);
        if (end == s.c_str() + p) return fail("bad value");
        p = (size_t)(end - s.c_str());
        v = JV::num(d);
        return true;
    }
};

inline bool json_parse(const std::string& text, JV& out, std::string* err = nullptr) {
    JParser ps(text);
    bool ok = ps.val(out);
    if (ok) { ps.ws(); if (ps.p != text.size()) { ok = false; ps.err = "trailing data"; } }
    if (!ok && err) *err = ps.err;
    return ok;
}

}  // namespace mv
