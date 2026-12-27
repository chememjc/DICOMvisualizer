// platform.cpp - see platform.h.
#include "platform.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#else
#include <unistd.h>
#endif

namespace dicom {
namespace plat {

namespace fs = std::filesystem;

std::string native_path_to_generic(const std::string& p) {
#ifdef _WIN32
    std::string r = p;
    for (char& c : r)
        if (c == '\\') c = '/';
    return r;
#else
    return p;
#endif
}

static std::string env(const char* name) {
    const char* e = std::getenv(name);
    return e ? std::string(e) : std::string();
}

bool is_dir(const std::string& p) {
    std::error_code ec;
    return fs::is_directory(fs::path(p), ec);
}
bool is_file(const std::string& p) {
    std::error_code ec;
    return fs::is_regular_file(fs::path(p), ec);
}
bool exists(const std::string& p) {
    std::error_code ec;
    return fs::exists(fs::path(p), ec);
}

bool make_dir(const std::string& d) {
    std::error_code ec;
    fs::create_directory(fs::path(d), ec);
    return is_dir(d);
}
bool make_dirs(const std::string& d) {
    if (d.empty()) return true;
    std::error_code ec;
    fs::create_directories(fs::path(d), ec);
    return is_dir(d);
}
bool make_parent_dirs(const std::string& filePath) {
    size_t p = native_path_to_generic(filePath).rfind('/');
    if (p == std::string::npos || p == 0) return true;
    return make_dirs(filePath.substr(0, p));
}

bool remove_file(const std::string& p) {
    std::error_code ec;
    return fs::remove(fs::path(p), ec);
}
bool replace_file(const std::string& from, const std::string& to) {
    std::error_code ec;
    fs::rename(fs::path(from), fs::path(to), ec);   // replaces the target on Windows as well
    return !ec;
}

std::vector<std::string> list_dir(const std::string& d) {
    std::vector<std::string> r;
    std::error_code ec;
    fs::directory_iterator it(fs::path(d), ec), end;
    while (!ec && it != end) {
        r.push_back(it->path().filename().string());
        it.increment(ec);
    }
    return r;
}

std::string exe_dir() {
    std::string s;
#if defined(_WIN32)
    char buf[4096];
    DWORD n = GetModuleFileNameA(nullptr, buf, (DWORD)sizeof buf);
    if (n > 0 && n < sizeof buf) s = native_path_to_generic(std::string(buf, n));
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t sz = sizeof buf;
    if (_NSGetExecutablePath(buf, &sz) == 0) s = buf;
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n > 0) s = std::string(buf, (size_t)n);
#endif
    size_t p = s.find_last_of('/');
    return p == std::string::npos ? std::string() : s.substr(0, p);
}

std::string home_dir() {
    std::string h = env("HOME");
#ifdef _WIN32
    if (h.empty()) h = env("USERPROFILE");
#endif
    return h.empty() ? std::string(".") : native_path_to_generic(h);
}

std::string config_dir() {
    std::string x = env("XDG_CONFIG_HOME");
    if (!x.empty()) return native_path_to_generic(x);
#ifdef _WIN32
    x = env("APPDATA");
    if (!x.empty()) return native_path_to_generic(x);
#endif
    return home_dir() + "/.config";
}

std::string temp_dir() {
#ifdef _WIN32
    std::error_code ec;
    std::string t = native_path_to_generic(fs::temp_directory_path(ec).string());
    while (t.size() > 1 && t.back() == '/') t.pop_back();
    return ec || t.empty() ? std::string(".") : t;
#else
    return "/tmp";
#endif
}

unsigned long long available_memory() {
#if defined(_WIN32)
    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? (unsigned long long)m.ullAvailPhys : 0ULL;
#elif defined(__APPLE__)
    uint64_t mem = 0;
    size_t len = sizeof mem;
    return sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0 ? (unsigned long long)mem / 2 : 0ULL;
#else
    std::ifstream f("/proc/meminfo");
    std::string key, unit;
    unsigned long long kb = 0;
    while (f >> key >> kb) {
        std::getline(f, unit);
        if (key == "MemAvailable:") return kb * 1024ULL;
    }
    return 0;
#endif
}

void init_program() {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
}

void init_desktop_program() {
    init_program();
    std::error_code ec;
    fs::path cwd = fs::current_path(ec);
    bool noDir = !ec && cwd == cwd.root_path();
#ifdef _WIN32
    char sys[MAX_PATH];
    UINT n = GetSystemDirectoryA(sys, MAX_PATH);
    if (n > 0 && n < MAX_PATH && fs::equivalent(cwd, fs::path(sys), ec)) noDir = true;
    DWORD ids[2];
    if (GetConsoleProcessList(ids, 2) == 1) FreeConsole();   // no shell shares this console
#endif
    if (noDir) fs::current_path(fs::path(home_dir()), ec);
}

}  // namespace plat
}  // namespace dicom
