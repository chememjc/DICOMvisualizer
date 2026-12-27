// commands.h - subcommand registry for dicomproc.
//
// To add a subcommand: create src/cli/cmd_<name>.cpp, implement
//     static int run_<name>(const std::vector<std::string>& args, const GlobalOpts& g)
// and register it at namespace scope with
//     static CommandRegistrar reg_<name>({"name", "one line summary", "usage text", run_<name>});
// The CMake glob picks the file up automatically (re-run cmake).
#pragma once
#include <set>
#include <string>
#include <vector>

#include "cpu_affinity.h"

struct GlobalOpts {
    dicom::CoreClass cores = dicom::CoreClass::Performance;
    int threads = 0;  // 0 = one per CPU of the chosen class
    bool verbose = false;
};

typedef int (*CommandFn)(const std::vector<std::string>& args, const GlobalOpts& g);

struct Command {
    std::string name;
    std::string summary;
    std::string usage;  // multi-line help text
    CommandFn run;
};

void register_command(const Command& c);
const std::vector<Command>& all_commands();

struct CommandRegistrar {
    explicit CommandRegistrar(const Command& c) { register_command(c); }
};

// Minimal option parser. valued: options that take a value ("--out"); every other
// token starting with '-' is a boolean flag. "--opt=value" is also accepted.
class Args {
public:
    Args(const std::vector<std::string>& args, const std::set<std::string>& valued);
    bool flag(const std::string& name) const;
    std::string get(const std::string& name, const std::string& def = std::string()) const;
    bool has(const std::string& name) const;
    // Every value given for a repeatable option, in order.
    std::vector<std::string> getAll(const std::string& name) const;
    const std::vector<std::string>& positional() const { return pos_; }
    // Option names seen that are not in `known` (valued + flags); for error reporting.
    std::vector<std::string> unknown(const std::set<std::string>& known) const;

private:
    std::vector<std::pair<std::string, std::string>> opts_;
    std::vector<std::string> pos_;
};

// Shared helpers.
std::string json_escape(const std::string& s);
