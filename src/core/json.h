// json.h - small dependency-free JSON value, parser and writer.
// Supports objects (insertion ordered), arrays, numbers, strings, true/false/null.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace dicom {

class Json {
public:
    enum Type { Null, Bool, Number, String, Array, Object };
    Json() {}
    Json(bool b) : type_(Bool), b_(b) {}
    Json(double d) : type_(Number), n_(d) {}
    Json(int d) : type_(Number), n_(d) {}
    Json(long long d) : type_(Number), n_((double)d) {}
    Json(size_t d) : type_(Number), n_((double)d) {}
    Json(const char* s) : type_(String), s_(s) {}
    Json(const std::string& s) : type_(String), s_(s) {}
    static Json array() { Json j; j.type_ = Array; return j; }
    static Json object() { Json j; j.type_ = Object; return j; }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Null; }
    bool isBool() const { return type_ == Bool; }
    bool isNumber() const { return type_ == Number; }
    bool isString() const { return type_ == String; }
    bool isArray() const { return type_ == Array; }
    bool isObject() const { return type_ == Object; }

    bool asBool(bool def = false) const { return type_ == Bool ? b_ : def; }
    double asNumber(double def = 0) const { return type_ == Number ? n_ : def; }
    int asInt(int def = 0) const { return type_ == Number ? (int)n_ : def; }
    const std::string& asString() const { return s_; }
    std::string asString(const std::string& def) const { return type_ == String ? s_ : def; }

    // Arrays.
    size_t size() const { return type_ == Array ? arr_.size() : (type_ == Object ? obj_.size() : 0); }
    const Json& at(size_t i) const;
    Json& push(const Json& v);
    const std::vector<Json>& items() const { return arr_; }
    // Objects. get() returns a shared null value if missing.
    bool has(const std::string& key) const;
    const Json& get(const std::string& key) const;
    const Json& operator[](const std::string& key) const { return get(key); }
    Json& set(const std::string& key, const Json& v);
    const std::vector<std::pair<std::string, Json>>& members() const { return obj_; }

    // Serialize. indent < 0: compact; otherwise pretty with that many spaces per level.
    std::string dump(int indent = 2) const;
    // Parse. Returns false and fills err (with line number) on malformed input.
    static bool parse(const std::string& text, Json& out, std::string* err = nullptr);

private:
    void dumpTo(std::string& o, int indent, int level) const;
    Type type_ = Null;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    std::vector<Json> arr_;
    std::vector<std::pair<std::string, Json>> obj_;
};

// Escape for inclusion inside a JSON string (non-ASCII bytes become \u00XX).
std::string json_quote(const std::string& s);

}  // namespace dicom
