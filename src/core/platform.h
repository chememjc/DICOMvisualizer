// platform.h - the operating system differences used by the library and the programs.
// Paths are UTF-8 and use '/' on every system (Windows accepts '/' in all file functions;
// native_path_to_generic() converts user input). The Windows programs carry a manifest that
// selects the UTF-8 code page, so the standard file functions take UTF-8 names there too.
#pragma once
#include <string>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#define DV_PRINTF_FORMAT(fmtIndex, firstArg) __attribute__((format(printf, fmtIndex, firstArg)))
#else
#define DV_PRINTF_FORMAT(fmtIndex, firstArg)
#endif

namespace dicom {
namespace plat {

// '\' -> '/' on Windows; unchanged elsewhere (a backslash is a legal file name character there).
std::string native_path_to_generic(const std::string& p);

bool is_dir(const std::string& p);
bool is_file(const std::string& p);   // regular file (links followed)
bool exists(const std::string& p);

// Create one directory / a directory with its parents / the parents of a file path.
// Existing directories are not an error. The return value tells whether the directory exists afterwards.
bool make_dir(const std::string& d);
bool make_dirs(const std::string& d);
bool make_parent_dirs(const std::string& filePath);

bool remove_file(const std::string& p);
// Rename that replaces an existing target on every system.
bool replace_file(const std::string& from, const std::string& to);

std::vector<std::string> list_dir(const std::string& d);   // entry names, unsorted, without . and ..

std::string exe_dir();       // directory of the running program, "" if unknown
std::string home_dir();      // $HOME; Windows: %USERPROFILE%; "." if unset
// Per-user configuration directory: $XDG_CONFIG_HOME or ~/.config; Windows: %APPDATA%.
std::string config_dir();
std::string temp_dir();      // without a trailing slash

unsigned long long available_memory();   // bytes usable for a volume, 0 if unknown

// Set-up at the start of main(): console output in UTF-8 on Windows.
void init_program();
// For the viewer: when started by a double click (working directory is the file system root or the
// Windows system directory) continue in the home directory; on Windows also hide the console window
// that was opened only for this program.
void init_desktop_program();

}  // namespace plat
}  // namespace dicom
