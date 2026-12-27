// minijson.h - tiny self-contained JSON reader/number formatter used by the render and
// measure tools (header only, namespace dicom::mj). Not a general purpose library.
#pragma once
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "vec.h"

namespace dicom {
namespace mj {

struct Value {
    enum Type { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Value> a;
    std::vector<std::pair<std::string, Value>> o;

    bool isNull() const { return t == Null; }
    bool isNum() const { return t == Num; }
    bool isStr() const { return t == Str; }
    bool isArr() const { return t == Arr; }
    bool isObj() const { return t == Obj; }
    bool isBool() const { return t == Bool; }
    const Value* get(const std::string& k) const {
        if (t != Obj) return nullptr;
        for (auto& kv : o)
            if (kv.first == k) return &kv.second;
        return nullptr;
    }
    bool has(const std::string& k) const { return get(k) != nullptr; }
    double num(double def = 0) const { return t == Num ? n : (t == Bool ? (b ? 1.0 : 0.0) : def); }
    std::string str(const std::string& def = std::string()) const { return t == Str ? s : def; }
    double getNum(const std::string& k, double def) const {
        const Value* v = get(k);
        return v && (v->t == Num || v->t == Bool) ? v->num(def) : def;
    }
    std::string getStr(const std::string& k, const std::string& def = std::string()) const {
        const Value* v = get(k);
        return v && v->t == Str ? v->s : def;
    }
    bool getBool(const std::string& k, bool def) const {
        const Value* v = get(k);
        if (!v) return def;
        if (v->t == Bool) return v->b;
        if (v->t == Num) return v->n != 0;
        return def;
    }
    // [x,y,z] (or longer) -> Vec3
    bool asVec3(Vec3& out) const {
        if (t != Arr || a.size() < 3) return false;
        for (int i = 0; i < 3; i++)
            if (a[i].t != Num) return false;
        out = Vec3(a[0].n, a[1].n, a[2].n);
        return true;
    }
    bool getVec3(const std::string& k, Vec3& out) const {
        const Value* v = get(k);
        return v && v->asVec3(out);
    }
};

class Parser {
public:
    Parser(const std::string& s) : s_(s) {}
    bool parse(Value& v, std::string* err) {
        ws();
        if (!value(v)) return fail(err);
        ws();
        if (p_ != s_.size()) {
            msg_ = "trailing characters";
            return fail(err);
        }
        return true;
    }

private:
    const std::string& s_;
    size_t p_ = 0;
    std::string msg_;
    bool fail(std::string* err) {
        if (err) {
            int line = 1;
            for (size_t i = 0; i < p_ && i < s_.size(); i++)
                if (s_[i] == '\n') line++;
            *err = "JSON parse error (line " + std::to_string(line) + "): " + msg_;
        }
        return false;
    }
    void ws() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\n' || s_[p_] == '\r')) p_++;
    }
    bool lit(const char* w) {
        size_t n = std::char_traits<char>::length(w);
        if (s_.compare(p_, n, w) == 0) {
            p_ += n;
            return true;
        }
        return false;
    }
    bool value(Value& v) {
        if (p_ >= s_.size()) {
            msg_ = "unexpected end";
            return false;
        }
        char c = s_[p_];
        if (c == '{') return object(v);
        if (c == '[') return array(v);
        if (c == '"') {
            v.t = Value::Str;
            return string(v.s);
        }
        if (lit("true")) { v.t = Value::Bool; v.b = true; return true; }
        if (lit("false")) { v.t = Value::Bool; v.b = false; return true; }
        if (lit("null")) { v.t = Value::Null; return true; }
        if (lit("NaN")) { v.t = Value::Num; v.n = std::nan(""); return true; }
        const char* b = s_.c_str() + p_;
        char* e = nullptr;
        double d = std::strtod(b, &e);
        if (e == b) {
            msg_ = std::string("unexpected character '") + c + "'";
            return false;
        }
        p_ += (size_t)(e - b);
        v.t = Value::Num;
        v.n = d;
        return true;
    }
    bool string(std::string& out) {
        p_++;  // opening quote
        out.clear();
        while (p_ < s_.size()) {
            char c = s_[p_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p_ >= s_.size()) break;
                char e = s_[p_++];
                switch (e) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'u': {
                        if (p_ + 4 > s_.size()) { msg_ = "bad \\u escape"; return false; }
                        unsigned cp = (unsigned)std::strtoul(s_.substr(p_, 4).c_str(), nullptr, 16);
                        p_ += 4;
                        out += cp < 128 ? (char)cp : '?';
                        break;
                    }
                    default: out += e; break;
                }
            } else {
                out += c;
            }
        }
        msg_ = "unterminated string";
        return false;
    }
    bool array(Value& v) {
        v.t = Value::Arr;
        p_++;
        ws();
        if (p_ < s_.size() && s_[p_] == ']') { p_++; return true; }
        for (;;) {
            Value e;
            ws();
            if (!value(e)) return false;
            v.a.push_back(std::move(e));
            ws();
            if (p_ < s_.size() && s_[p_] == ',') { p_++; continue; }
            if (p_ < s_.size() && s_[p_] == ']') { p_++; return true; }
            msg_ = "expected , or ] in array";
            return false;
        }
    }
    bool object(Value& v) {
        v.t = Value::Obj;
        p_++;
        ws();
        if (p_ < s_.size() && s_[p_] == '}') { p_++; return true; }
        for (;;) {
            ws();
            if (p_ >= s_.size() || s_[p_] != '"') { msg_ = "expected object key"; return false; }
            std::string k;
            if (!string(k)) return false;
            ws();
            if (p_ >= s_.size() || s_[p_] != ':') { msg_ = "expected :"; return false; }
            p_++;
            ws();
            Value e;
            if (!value(e)) return false;
            v.o.push_back({k, std::move(e)});
            ws();
            if (p_ < s_.size() && s_[p_] == ',') { p_++; continue; }
            if (p_ < s_.size() && s_[p_] == '}') { p_++; return true; }
            msg_ = "expected , or } in object";
            return false;
        }
    }
};

inline bool parse(const std::string& text, Value& v, std::string* err = nullptr) {
    Parser p(text);
    return p.parse(v, err);
}

// ---- writing helpers
inline std::string num(double d) {
    if (!std::isfinite(d)) return "null";
    char b[40];
    std::snprintf(b, sizeof b, "%.9g", d);
    return b;
}
inline std::string str(const std::string& s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': r += "\\\""; break;
            case '\\': r += "\\\\"; break;
            case '\n': r += "\\n"; break;
            case '\r': r += "\\r"; break;
            case '\t': r += "\\t"; break;
            default:
                if (c < 32 || c > 126) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    r += b;
                } else {
                    r += (char)c;
                }
        }
    }
    return r + "\"";
}
inline std::string vec(const Vec3& v) { return "[" + num(v.x) + ", " + num(v.y) + ", " + num(v.z) + "]"; }
inline std::string vecs(const std::vector<Vec3>& p) {
    std::string r = "[";
    for (size_t i = 0; i < p.size(); i++) r += (i ? ", " : "") + vec(p[i]);
    return r + "]";
}

}  // namespace mj
}  // namespace dicom
