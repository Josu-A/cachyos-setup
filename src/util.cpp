#include "util.hpp"

#include <fcntl.h>
#include <fnmatch.h>
#include <pwd.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iostream>
#include <print>
#include <sstream>

extern char** environ;

namespace cs {

// ---- output ---------------------------------------------------------------
namespace {
bool color() {
  static const bool c = isatty(STDOUT_FILENO) && std::getenv("NO_COLOR") == nullptr;
  return c;
}
void line(std::string_view prefix, std::string_view code, std::string_view text, bool always = false) {
  if (g_opt.quiet && !always) return;
  if (color())
    std::println("\033[{}m{}\033[0m {}", code, prefix, text);
  else
    std::println("{} {}", prefix, text);
  std::fflush(stdout);
}
}  // namespace

namespace msg {
void step(std::string_view t) { line("==>", "1;34", t); }
void info(std::string_view t) { line("   ", "0", t); }
void ok(std::string_view t) { line(" ✓ ", "1;32", t); }
void warn(std::string_view t) { line(" ! ", "1;33", t, true); }
void error(std::string_view t) { line(" ✗ ", "1;31", t, true); }
}  // namespace msg

// ---- processes ------------------------------------------------------------
namespace {
int spawn_wait(const Strings& argv, std::string* out, bool null_stderr) {
  if (argv.empty()) return 127;
  std::vector<char*> args;
  args.reserve(argv.size() + 1);
  for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);

  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  int pipefd[2] = {-1, -1};
  if (out) {
    if (pipe2(pipefd, O_CLOEXEC) != 0) {
      posix_spawn_file_actions_destroy(&fa);
      return 127;
    }
    posix_spawn_file_actions_adddup2(&fa, pipefd[1], STDOUT_FILENO);
  }
  if (null_stderr) posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

  // Output we parse must not be translated.
  std::vector<char*> env;
  static std::string c_locale = "LC_ALL=C";
  if (out) {
    for (char** e = environ; *e; ++e)
      if (std::string_view(*e).substr(0, 7) != "LC_ALL=" && std::string_view(*e).substr(0, 9) != "LANGUAGE=")
        env.push_back(*e);
    env.push_back(c_locale.data());
    env.push_back(nullptr);
  }

  pid_t pid = 0;
  const int rc = posix_spawnp(&pid, args[0], &fa, nullptr, args.data(), out ? env.data() : environ);
  posix_spawn_file_actions_destroy(&fa);
  if (out) close(pipefd[1]);
  if (rc != 0) {
    if (out) close(pipefd[0]);
    return 127;
  }
  if (out) {
    char buf[65536];
    for (;;) {
      const ssize_t n = read(pipefd[0], buf, sizeof buf);
      if (n > 0) {
        out->append(buf, static_cast<size_t>(n));
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else {
        break;
      }
    }
    close(pipefd[0]);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return 128 + WTERMSIG(status);
}

std::string shell_quote(const std::string& s) {
  if (!s.empty() && s.find_first_not_of(
                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_./:=+@,%") ==
                        std::string::npos)
    return s;
  std::string q = "'";
  for (char c : s) q += (c == '\'') ? std::string("'\\''") : std::string(1, c);
  return q + "'";
}

std::string display(const Strings& argv) {
  std::string s;
  for (const auto& a : argv) {
    if (!s.empty()) s += ' ';
    s += shell_quote(a);
  }
  return s;
}
}  // namespace

int run(const Strings& argv) {
  if (g_opt.dry_run) {
    if (color())
      std::println("\033[2m   $ {}\033[0m", display(argv));
    else
      std::println("   $ {}", display(argv));
    return 0;
  }
  return spawn_wait(argv, nullptr, false);
}

Captured capture(const Strings& argv) {
  Captured c;
  c.code = spawn_wait(argv, &c.out, true);
  return c;
}

int run_script(const std::string& script, bool root) {
  Strings argv;
  if (root) argv.push_back("sudo");
  argv.insert(argv.end(), {"sh", "-ec", script});
  return run(argv);
}

bool check_script(const std::string& script, bool root) {
  Strings argv;
  if (root) argv.push_back("sudo");
  argv.insert(argv.end(), {"sh", "-c", script});
  std::string sink;
  return spawn_wait(argv, &sink, true) == 0;
}

bool have(const std::string& command) {
  const char* path = std::getenv("PATH");
  if (!path) return false;
  std::stringstream ss(path);
  std::string dir;
  while (std::getline(ss, dir, ':')) {
    if (dir.empty()) continue;
    if (access((fs::path(dir) / command).c_str(), X_OK) == 0) return true;
  }
  return false;
}

// ---- strings & sets -------------------------------------------------------
std::string join(const Strings& items, std::string_view sep) {
  std::string s;
  for (const auto& i : items) {
    if (!s.empty()) s += sep;
    s += i;
  }
  return s;
}

Strings split_lines(std::string_view text) {
  Strings out;
  size_t start = 0;
  while (start <= text.size()) {
    const size_t nl = text.find('\n', start);
    const auto piece = text.substr(start, nl == std::string_view::npos ? std::string_view::npos : nl - start);
    if (!piece.empty()) out.emplace_back(piece);
    if (nl == std::string_view::npos) break;
    start = nl + 1;
  }
  return out;
}

Strings split_ws(std::string_view text) {
  Strings out;
  std::istringstream ss{std::string(text)};
  std::string w;
  while (ss >> w) out.push_back(w);
  return out;
}

std::string trim(std::string_view t) {
  const auto b = t.find_first_not_of(" \t\r\n");
  if (b == std::string_view::npos) return {};
  const auto e = t.find_last_not_of(" \t\r\n");
  return std::string(t.substr(b, e - b + 1));
}

bool glob_any(const Strings& patterns, const std::string& value) {
  return std::ranges::any_of(patterns, [&](const std::string& p) { return fnmatch(p.c_str(), value.c_str(), 0) == 0; });
}

StrSet minus(const StrSet& a, const StrSet& b) {
  StrSet r;
  std::ranges::set_difference(a, b, std::inserter(r, r.end()));
  return r;
}

StrSet unite(const StrSet& a, const StrSet& b) {
  StrSet r = a;
  r.insert(b.begin(), b.end());
  return r;
}

StrSet to_set(const Strings& items) { return {items.begin(), items.end()}; }
Strings to_vec(const StrSet& items) { return {items.begin(), items.end()}; }

// ---- files & environment --------------------------------------------------
std::optional<std::string> read_file(const fs::path& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return std::nullopt;
  std::ostringstream ss;
  ss << f.rdbuf();
  if (f.bad()) return std::nullopt;
  return ss.str();
}

void write_file(const fs::path& path, std::string_view content) {
  if (path.has_parent_path()) fs::create_directories(path.parent_path());
  const fs::path tmp = path.string() + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) throw std::runtime_error("cannot write " + tmp.string());
    f << content;
  }
  fs::rename(tmp, path);
}

std::string hostname() {
  if (auto h = read_file("/etc/hostname")) {
    auto t = trim(*h);
    if (!t.empty()) return t;
  }
  char buf[256] = {};
  gethostname(buf, sizeof buf - 1);
  return buf;
}

std::string username() {
  if (const char* u = std::getenv("USER"); u && *u) return u;
  if (const passwd* pw = getpwuid(getuid())) return pw->pw_name;
  return "user";
}

fs::path home() {
  if (const char* h = std::getenv("HOME"); h && *h) return h;
  if (const passwd* pw = getpwuid(getuid())) return pw->pw_dir;
  return "/";
}

fs::path config_dir() {
  const char* x = std::getenv("XDG_CONFIG_HOME");
  return (x && *x ? fs::path(x) : home() / ".config") / "cachyos-setup";
}

fs::path state_dir() {
  const char* x = std::getenv("XDG_STATE_HOME");
  return (x && *x ? fs::path(x) : home() / ".local" / "state") / "cachyos-setup";
}

bool interactive() { return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO); }

bool confirm(std::string_view question, bool def) {
  if (g_opt.yes) return true;
  if (!interactive()) return def;
  std::print("{} [{}] ", question, def ? "Y/n" : "y/N");
  std::fflush(stdout);
  std::string answer;
  if (!std::getline(std::cin, answer)) return def;
  answer = trim(answer);
  if (answer.empty()) return def;
  return answer[0] == 'y' || answer[0] == 'Y';
}

// ---- TOML text helpers ----------------------------------------------------
std::string toml_quote(std::string_view v) {
  std::string s = "\"";
  for (char c : v) {
    switch (c) {
      case '"': s += "\\\""; break;
      case '\\': s += "\\\\"; break;
      case '\n': s += "\\n"; break;
      case '\r': s += "\\r"; break;
      case '\t': s += "\\t"; break;
      default:
        // Other control characters aren't allowed raw in a TOML string.
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
          s += std::format("\\u{:04X}", static_cast<unsigned char>(c));
        else
          s += c;
    }
  }
  return s + "\"";
}

std::string toml_array(std::string_view key, const Strings& items) {
  if (items.empty()) return std::string(key) + " = []\n";
  std::string s = std::string(key) + " = [\n";
  for (const auto& i : items) s += "  " + toml_quote(i) + ",\n";
  return s + "]\n";
}

}  // namespace cs
