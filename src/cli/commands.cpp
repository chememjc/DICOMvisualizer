// commands.cpp - registry and argument parser.
#include "commands.h"

#include <algorithm>
#include <cstdio>

static std::vector<Command>& registry() {
    static std::vector<Command> r;
    return r;
}

void register_command(const Command& c) { registry().push_back(c); }

const std::vector<Command>& all_commands() {
    static bool sorted = false;
    if (!sorted) {
        std::stable_sort(registry().begin(), registry().end(),
                         [](const Command& a, const Command& b) { return a.name < b.name; });
        sorted = true;
    }
    return registry();
}

Args::Args(const std::vector<std::string>& args, const std::set<std::string>& valued) {
    for (size_t i = 0; i < args.size(); i++) {
        const std::string& a = args[i];
        if (a.size() > 1 && a[0] == '-' && !(a[1] >= '0' && a[1] <= '9')) {
            size_t eq = a.find('=');
            if (eq != std::string::npos) {
                opts_.push_back({a.substr(0, eq), a.substr(eq + 1)});
            } else if (valued.count(a) && i + 1 < args.size()) {
                opts_.push_back({a, args[++i]});
            } else {
                opts_.push_back({a, std::string()});
            }
        } else {
            pos_.push_back(a);
        }
    }
}

bool Args::flag(const std::string& name) const { return has(name); }

bool Args::has(const std::string& name) const {
    for (auto& o : opts_)
        if (o.first == name) return true;
    return false;
}

std::string Args::get(const std::string& name, const std::string& def) const {
    std::string r = def;
    for (auto& o : opts_)
        if (o.first == name) r = o.second;
    return r;
}

std::vector<std::string> Args::getAll(const std::string& name) const {
    std::vector<std::string> r;
    for (auto& o : opts_)
        if (o.first == name) r.push_back(o.second);
    return r;
}

std::vector<std::string> Args::unknown(const std::set<std::string>& known) const {
    std::vector<std::string> r;
    for (auto& o : opts_)
        if (!known.count(o.first)) r.push_back(o.first);
    return r;
}

std::string json_escape(const std::string& s) {
    std::string r;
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
    return r;
}
