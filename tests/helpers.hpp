#pragma once

#include <cstdlib>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <toml++/toml.hpp>

#include "util.hpp"

namespace test {

namespace fs = std::filesystem;

// A fresh directory under $TMPDIR (or /tmp), removed on destruction.
class TempDir {
 public:
  TempDir() {
    const char* base = std::getenv("TMPDIR");
    std::string tmpl = std::string(base && *base ? base : "/tmp") + "/cachyos-setup-test-XXXXXX";
    if (!mkdtemp(tmpl.data())) throw std::runtime_error("mkdtemp failed");
    path_ = fs::canonical(tmpl);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  const fs::path& path() const { return path_; }
  fs::path operator/(const fs::path& p) const { return path_ / p; }

 private:
  fs::path path_;
};

// Sets (or unsets, with nullopt) an environment variable for the current scope.
class EnvGuard {
 public:
  EnvGuard(std::string name, const std::optional<std::string>& value) : name_(std::move(name)) {
    if (const char* old = std::getenv(name_.c_str())) old_ = old;
    if (value)
      setenv(name_.c_str(), value->c_str(), 1);
    else
      unsetenv(name_.c_str());
  }
  ~EnvGuard() {
    if (old_)
      setenv(name_.c_str(), old_->c_str(), 1);
    else
      unsetenv(name_.c_str());
  }
  EnvGuard(const EnvGuard&) = delete;
  EnvGuard& operator=(const EnvGuard&) = delete;

 private:
  std::string name_;
  std::optional<std::string> old_;
};

// Restores cs::g_opt at scope exit.
struct OptGuard {
  cs::Options saved = cs::g_opt;
  ~OptGuard() { cs::g_opt = saved; }
};

inline void write(const fs::path& p, std::string_view text) {
  fs::create_directories(p.parent_path());
  std::FILE* f = std::fopen(p.c_str(), "wb");
  if (!f) throw std::runtime_error("cannot write " + p.string());
  std::fwrite(text.data(), 1, text.size(), f);
  std::fclose(f);
}

inline std::string read(const fs::path& p) { return cs::read_file(p).value_or("<missing>"); }

// Parse TOML text; throws (failing the test) when it is not valid TOML.
inline toml::table parse_toml(const std::string& text) { return toml::parse(text); }

inline cs::Strings array_of(const toml::table& t, std::string_view key) {
  cs::Strings out;
  if (const auto* a = t[key].as_array())
    for (const auto& n : *a)
      if (auto s = n.value<std::string>()) out.push_back(*s);
  return out;
}

}  // namespace test
