// dicomproc.cpp - command line dispatcher.
#include <cstdio>
#include <cstdlib>
#include <iostream>

#include "commands.h"
#include "platform.h"

static void print_usage() {
    std::printf("dicomproc - MRI and CT processing toolkit\n\n");
    std::printf("usage: dicomproc [global options] <command> [args]\n\n");
    std::printf("global options:\n");
    std::printf("  --cores p|e|all   CPU class for worker threads (default p; env DV_CORES)\n");
    std::printf("  --threads N       number of worker threads (default: one per CPU of the class)\n");
    std::printf("  -v, --verbose     verbose output\n");
    std::printf("  --version         print the version and exit\n\n");
    std::printf("commands:\n");
    for (const auto& c : all_commands()) std::printf("  %-10s %s\n", c.name.c_str(), c.summary.c_str());
    std::printf("\nUse 'dicomproc help <command>' for details.\n");
}

static int run_help(const std::vector<std::string>& args, const GlobalOpts&) {
    if (args.empty()) {
        print_usage();
        return 0;
    }
    for (const auto& c : all_commands())
        if (c.name == args[0]) {
            std::printf("dicomproc %s - %s\n\n%s\n", c.name.c_str(), c.summary.c_str(), c.usage.c_str());
            return 0;
        }
    std::fprintf(stderr, "unknown command '%s'\n", args[0].c_str());
    return 2;
}

static CommandRegistrar reg_help({"help", "show help for a command", "usage: dicomproc help [command]\n", run_help});

int main(int argc, char** argv) {
    dicom::plat::init_program();
    GlobalOpts g;
    bool coresSet = false;
    std::vector<std::string> rest;
    for (int i = 1; i < argc; i++) {
        std::string a = dicom::plat::native_path_to_generic(argv[i]);
        std::string val;
        auto takeVal = [&](const char* name) -> bool {
            std::string n = name;
            if (a == n && i + 1 < argc) { val = dicom::plat::native_path_to_generic(argv[++i]); return true; }
            if (a.compare(0, n.size() + 1, n + "=") == 0) { val = a.substr(n.size() + 1); return true; }
            return false;
        };
        if (takeVal("--cores")) {
            bool ok;
            g.cores = dicom::parse_core_class(val, &ok);
            if (!ok) {
                std::fprintf(stderr, "invalid --cores value '%s' (use p, e or all)\n", val.c_str());
                return 2;
            }
            coresSet = true;
        } else if (takeVal("--threads")) {
            g.threads = std::atoi(val.c_str());
        } else if (a == "-v" || a == "--verbose") {
            g.verbose = true;
        } else {
            rest.push_back(a);
        }
    }
    if (!rest.empty() && rest[0] == "--version") {
        std::printf("dicomproc %s\n", DV_VERSION);
        return 0;
    }
    if (coresSet) dicom::set_default_core_class(g.cores);
    else g.cores = dicom::default_core_class();
    if (rest.empty() || rest[0] == "-h" || rest[0] == "--help") {
        print_usage();
        return rest.empty() ? 2 : 0;
    }
    std::string cmd = rest[0];
    std::vector<std::string> args(rest.begin() + 1, rest.end());
    if (g.threads > 0 || coresSet) dicom::configure_global_pool(g.cores, g.threads);
    for (const auto& c : all_commands()) {
        if (c.name != cmd) continue;
        for (const auto& a : args)
            if (a == "-h" || a == "--help") {
                std::printf("dicomproc %s - %s\n\n%s\n", c.name.c_str(), c.summary.c_str(), c.usage.c_str());
                return 0;
            }
        if (g.verbose)
            std::fprintf(stderr, "[dicomproc] cores=%s threads=%d\n", dicom::core_class_name(g.cores),
                         dicom::global_pool().size());
        try {
            return c.run(args, g);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "error: %s\n", e.what());
            return 1;
        }
    }
    std::fprintf(stderr, "unknown command '%s'\n\n", cmd.c_str());
    print_usage();
    return 2;
}
