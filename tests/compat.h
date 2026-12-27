// compat.h - the few operating system calls used by the tests, on Linux, macOS and Windows.
// Commands are written for a POSIX shell; shell_command() translates them for cmd.exe.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>

#include "platform.h"

inline std::string shell_command(const std::string& posix) {
#ifdef _WIN32
    std::string r;
    for (size_t i = 0; i < posix.size(); i++) {
        if (posix.compare(i, 9, "/dev/null") == 0) { r += "NUL"; i += 8; }
        else r += posix[i] == '\'' ? '"' : posix[i];
    }
    return "\"" + r + "\"";   // cmd.exe strips one outer pair of quotes
#else
    return posix;
#endif
}

inline int run_shell(const std::string& posix) { return std::system(shell_command(posix).c_str()); }

inline std::string run_shell_capture(const std::string& posix, int* rc = nullptr) {
    std::string out;
    const std::string cmd = shell_command(posix);
#ifdef _WIN32
    FILE* p = _popen(cmd.c_str(), "rb");
#else
    FILE* p = popen(cmd.c_str(), "r");
#endif
    if (!p) { if (rc) *rc = -1; return out; }
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
#ifdef _WIN32
    int st = _pclose(p);
#else
    int st = pclose(p);
#endif
    if (rc) *rc = st;
    return out;
}

inline bool have_shell_tool(const std::string& t) {
#ifdef _WIN32
    // The Windows store installs a python3 stub that only prints a hint: run it instead of looking it up.
    if (t == "python3") return run_shell(t + " --version >/dev/null 2>&1") == 0;
    // Unlike the ImageMagick tool, convert.exe in System32 converts file systems.
    if (t == "convert") return run_shell("identify -version >/dev/null 2>&1") == 0;
    return run_shell("where " + t + " >/dev/null 2>&1") == 0;
#else
    return run_shell("command -v " + t + " >/dev/null 2>&1") == 0;
#endif
}
