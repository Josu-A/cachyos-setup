#pragma once

#include "config.hpp"

namespace cs {

struct Hardware {
  Strings gpu_vendors;  // amd, nvidia, intel, other
  bool discrete_gpu = false;
  std::string chassis;  // desktop, laptop, other
  std::string board;
  std::string summary() const;
};

// Reads DMI, power-supply and PCI facts under `root` (normally /).
Hardware detect_hardware(const fs::path& root = "/");
// True when the group should be pre-ticked; `why` gets a short reason.
bool detect_matches(const Detect& d, const Hardware& hw, std::string* why);

namespace pac {
StrSet installed();
StrSet explicit_installed();
StrSet foreign();                       // not from any sync repo (AUR / local)
StrSet repo_available();                // packages and package groups in sync repos
StrSet aur_existing(const StrSet& names);  // which of `names` exist in the AUR
bool locked();
}  // namespace pac

StrSet flatpak_installed();
// Enabled units; with skip_preset, units that are enabled by their vendor preset are left out.
StrSet enabled_units(bool user, bool skip_preset);
StrSet my_unix_groups();
fs::path appimage_dir();               // ~/Applications
Strings appimage_files();              // *.AppImage file names there
bool appimage_matches(const std::string& pattern, const std::string& file);  // case-insensitive glob
Strings unowned_etc_files();           // readable files in /etc that no package owns
Strings modified_backup_files();  // pacman -Qii "MODIFIED" entries
Strings parse_modified_backup_files(std::string_view pacman_qii);  // the same, from pacman -Qii output

// Snapper pre/post pair around a change. No-op without snapper's root config.
class SnapperGuard {
 public:
  explicit SnapperGuard(const std::string& description);
  ~SnapperGuard();
  SnapperGuard(const SnapperGuard&) = delete;
  SnapperGuard& operator=(const SnapperGuard&) = delete;

 private:
  std::string pre_;
  std::string description_;
};

// git helpers on the setup repo
bool git_has_changes(const fs::path& repo, const Strings& paths);
bool git_commit(const fs::path& repo, const Strings& paths, const std::string& message);
bool git_sync_push(const fs::path& repo);
bool git_pull(const fs::path& repo);

}  // namespace cs
