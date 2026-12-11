#pragma once

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace cs {

namespace fs = std::filesystem;
using Strings = std::vector<std::string>;
using StrSet = std::set<std::string>;

struct Options {
  bool dry_run = false;
  bool yes = false;
  bool quiet = false;
};
inline Options g_opt;

// ---- output ---------------------------------------------------------------
namespace msg {
void step(std::string_view text);   // "==> text"
void info(std::string_view text);   // "    text"
void ok(std::string_view text);
void warn(std::string_view text);
void error(std::string_view text);
}  // namespace msg

// ---- processes ------------------------------------------------------------
// Run a command with inherited stdio. In dry-run mode it is only printed.
int run(const Strings& argv);
// Run a read-only command and capture stdout (stderr discarded). Ignores dry-run.
struct Captured {
  int code = 0;
  std::string out;
};
Captured capture(const Strings& argv);
// `sh -ec script`, optionally through sudo. Honours dry-run.
int run_script(const std::string& script, bool root);
// `sh -c script` used as a check; true when it exits 0. Ignores dry-run.
bool check_script(const std::string& script, bool root);
bool have(const std::string& command);

// ---- strings & sets -------------------------------------------------------
std::string join(const Strings& items, std::string_view sep = " ");
Strings split_lines(std::string_view text);
Strings split_ws(std::string_view text);
std::string trim(std::string_view text);
bool glob_any(const Strings& patterns, const std::string& value);
StrSet minus(const StrSet& a, const StrSet& b);
StrSet unite(const StrSet& a, const StrSet& b);
StrSet to_set(const Strings& items);
Strings to_vec(const StrSet& items);

// ---- files & environment --------------------------------------------------
std::optional<std::string> read_file(const fs::path& path);
void write_file(const fs::path& path, std::string_view content);
std::string hostname();
std::string username();
fs::path home();
fs::path config_dir();  // ~/.config/cachyos-setup
fs::path state_dir();   // ~/.local/state/cachyos-setup
bool interactive();     // stdin and stdout are terminals
// Ask y/n. With --yes returns true; without a terminal returns `def`.
bool confirm(std::string_view question, bool def);

// ---- TOML text helpers ----------------------------------------------------
std::string toml_quote(std::string_view value);
// key = [ one item per line ]
std::string toml_array(std::string_view key, const Strings& items);

}  // namespace cs
