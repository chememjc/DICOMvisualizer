// json.cpp - JSON parser / writer (see json.h).
#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace dicom {

static const Json& null_json() {
    static Json j;
    return j;
}

const Json& Json::at(size_t i) const { return i < arr_.size() ? arr_[i] : null_json(); }
Json& Json::push(const Json& v) {
    if (type_ != Array) { type_ = Array; arr_.clear(); }
    arr_.push_back(v);
    return arr_.back();
}
bool Json::has(const std::string& key) const {
    for (auto& m : obj_)
        if (m.first == key) return true;
    return false;
}
const Json& Json::get(const std::string& key) const {
    for (auto& m : obj_)
        if (m.first == key) return m.second;
    return null_json();
}
Json& Json::set(const std::string& key, const Json& v) {
    if (type_ != Object) { type_ = Object; obj_.clear(); }
    for (auto& m : obj_)
        if (m.first == key) { m.second = v; return m.second; }
    obj_.push_back({key, v});
    return obj_.back().second;
}

std::string json_quote(const std::string& s) {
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
    r += "\"";
    return r;
}

static void put_number(std::string& o, double d) {
    if (!std::isfinite(d)) { o += "null"; return; }
    char b[40];
    if (d == std::floor(d) && std::fabs(d) < 1e15) {
        std::snprintf(b, sizeof b, "%.0f", d);
    } else {
        std::snprintf(b, sizeof b, "%.9g", d);
        // prefer shortest representation that round trips as double when float-like
        double back = std::strtod(b, nullptr);
        if (back != d) std::snprintf(b, sizeof b, "%.17g", d);
    }
    o += b;
}

void Json::dumpTo(std::string& o, int indent, int level) const {
    auto nl = [&](int lv) {
        if (indent < 0) return;
        o += '\n';
        o.append((size_t)(indent * lv), ' ');
    };
    switch (type_) {
        case Null: o += "null"; break;
        case Bool: o += b_ ? "true" : "false"; break;
        case Number: put_number(o, n_); break;
        case String: o += json_quote(s_); break;
        case Array: {
            if (arr_.empty()) { o += "[]"; break; }
            // short numeric arrays stay on one line
            bool flat = true;
            for (auto& v : arr_)
                if (v.isArray() || v.isObject()) flat = false;
            if (flat && arr_.size() <= 16) {
                o += '[';
                for (size_t i = 0; i < arr_.size(); i++) {
                    if (i) o += indent < 0 ? "," : ", ";
                    arr_[i].dumpTo(o, indent, level + 1);
                }
                o += ']';
                break;
            }
            o += '[';
            for (size_t i = 0; i < arr_.size(); i++) {
                if (i) o += ',';
                nl(level + 1);
                arr_[i].dumpTo(o, indent, level + 1);
            }
            nl(level);
            o += ']';
            break;
        }
        case Object: {
            if (obj_.empty()) { o += "{}"; break; }
            o += '{';
            for (size_t i = 0; i < obj_.size(); i++) {
                if (i) o += ',';
                nl(level + 1);
                o += json_quote(obj_[i].first);
                o += indent < 0 ? ":" : ": ";
                obj_[i].second.dumpTo(o, indent, level + 1);
            }
            nl(level);
            o += '}';
            break;
        }
    }
}

std::string Json::dump(int indent) const {
    std::string o;
    dumpTo(o, indent, 0);
    return o;
}

namespace {
struct Parser {
    const std::string& t;
    size_t p = 0;
    std::string err;
    explicit Parser(const std::string& s) : t(s) {}
    int line() const {
        int l = 1;
        for (size_t i = 0; i < p && i < t.size(); i++)
            if (t[i] == '\n') l++;
        return l;
    }
    bool fail(const char* m) {
        if (err.empty()) {
            char b[64];
            std::snprintf(b, sizeof b, " (line %d)", line());
            err = std::string(m) + b;
        }
        return false;
    }
    void ws() {
        while (p < t.size()) {
            char c = t[p];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p++;
            else break;
        }
    }
    static void utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 63)); }
        else if (cp < 0x10000) {
            o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63));
        } else {
            o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 63));
            o += (char)(0x80 | ((cp >> 6) & 63)); o += (char)(0x80 | (cp & 63));
        }
    }
    bool hex4(unsigned& v) {
        if (p + 4 > t.size()) return false;
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = t[p++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    bool str(std::string& o) {
        if (p >= t.size() || t[p] != '"') return fail("expected string");
        p++;
        while (p < t.size()) {
            char c = t[p++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= t.size()) break;
                char e = t[p++];
                switch (e) {
                    case '"': o += '"'; break;
                    case '\\': o += '\\'; break;
                    case '/': o += '/'; break;
                    case 'b': o += '\b'; break;
                    case 'f': o += '\f'; break;
                    case 'n': o += '\n'; break;
                    case 'r': o += '\r'; break;
                    case 't': o += '\t'; break;
                    case 'u': {
                        unsigned cp;
                        if (!hex4(cp)) return fail("bad \\u escape");
                        if (cp >= 0xD800 && cp < 0xDC00 && p + 1 < t.size() && t[p] == '\\' && t[p + 1] == 'u') {
                            p += 2;
                            unsigned lo;
                            if (!hex4(lo)) return fail("bad \\u escape");
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                        utf8(o, cp);
                        break;
                    }
                    default: return fail("bad escape");
                }
            } else {
                o += c;
            }
        }
        return fail("unterminated string");
    }
    bool value(Json& out, int depth) {
        if (depth > 200) return fail("nesting too deep");
        ws();
        if (p >= t.size()) return fail("unexpected end of input");
        char c = t[p];
        if (c == '{') {
            p++;
            out = Json::object();
            ws();
            if (p < t.size() && t[p] == '}') { p++; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!str(k)) return false;
                ws();
                if (p >= t.size() || t[p] != ':') return fail("expected ':'");
                p++;
                Json v;
                if (!value(v, depth + 1)) return false;
                out.set(k, v);
                ws();
                if (p < t.size() && t[p] == ',') { p++; continue; }
                if (p < t.size() && t[p] == '}') { p++; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            p++;
            out = Json::array();
            ws();
            if (p < t.size() && t[p] == ']') { p++; return true; }
            for (;;) {
                Json v;
                if (!value(v, depth + 1)) return false;
                out.push(v);
                ws();
                if (p < t.size() && t[p] == ',') { p++; continue; }
                if (p < t.size() && t[p] == ']') { p++; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            std::string s;
            if (!str(s)) return false;
            out = Json(s);
            return true;
        }
        if (t.compare(p, 4, "true") == 0) { p += 4; out = Json(true); return true; }
        if (t.compare(p, 5, "false") == 0) { p += 5; out = Json(false); return true; }
        if (t.compare(p, 4, "null") == 0) { p += 4; out = Json(); return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char* s = t.c_str() + p;
            char* e = nullptr;
            double d = std::strtod(s, &e);
            if (e == s) return fail("bad number");
            p += (size_t)(e - s);
            out = Json(d);
            return true;
        }
        return fail("unexpected character");
    }
};
}  // namespace

bool Json::parse(const std::string& text, Json& out, std::string* err) {
    Parser ps(text);
    Json v;
    if (!ps.value(v, 0)) {
        if (err) *err = ps.err;
        return false;
    }
    ps.ws();
    if (ps.p != text.size()) {
        ps.fail("trailing characters after JSON value");
        if (err) *err = ps.err;
        return false;
    }
    out = v;
    return true;
}

}  // namespace dicom
