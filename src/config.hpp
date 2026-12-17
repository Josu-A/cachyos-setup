#pragma once

#include <map>
#include <optional>

#include "util.hpp"

namespace cs {

// One shell step from a group's `pre` or `setup` list.
struct Step {
  std::string name;
  std::string run;     // sh -ec script
  std::string unless;  // skip when this check exits 0 (runs as you; write `sudo` in it if needed)
  bool root = false;   // run `run` through sudo
};

// An AppImage kept in ~/Applications.
struct AppImage {
  std::string name;    // id, also used for the menu entry file
  std::string title;   // menu name
  std::string url;     // direct download, or
  std::string github;  // owner/repo: latest release asset matching `asset`
  std::string asset;   // glob for the release asset (default *.AppImage)
  std::string match;   // glob recognising it in ~/Applications, case-insensitive (default <name>*)
  std::string args;    // extra arguments in the menu entry
  std::string pattern() const { return match.empty() ? name + "*" : match; }
};

// When a group is pre-ticked in the installer.
struct Detect {
  std::optional<bool> fallback;        // `default`
  Strings gpu_vendor;                  // any of: amd, nvidia, intel
  std::optional<bool> discrete_gpu;
  Strings chassis;                     // any of: desktop, laptop, other
  std::string board;                   // regex on DMI board name
  bool has_conditions() const { return !gpu_vendor.empty() || discrete_gpu || !chassis.empty() || !board.empty(); }
};

struct Group {
  std::string name;
  std::string description;
  bool required = false;
  int order = 50;
  Strings packages, aur, flatpak;
  Strings services, user_services, user_groups;
  Strings ufw;  // firewall rules / default policies, in ufw syntax
  std::vector<AppImage> appimages;
  std::vector<Step> pre, setup;
  Detect detect;
  fs::path file;

  size_t package_count() const { return packages.size() + aur.size() + flatpak.size() + appimages.size(); }
};

// What a machine chose (config/hosts/<host>/host.toml). Written by the tool.
struct Host {
  Strings groups;
  Strings exclude;  // packages unticked in the installer
  Strings keep;     // extras kept on this machine only: still in extra.toml, no longer pending review
};

// What a machine has outside its groups (config/hosts/<host>/extra.toml).
// Written by `snapshot`, consumed by `review` and reinstalled by `sync`.
struct Extras {
  Strings packages, aur, flatpak;
  Strings services, user_services, modified_etc;
  Strings firewall;  // ufw rules not in any group (reapplied by `sync`)
  Strings appimage;  // files in ~/Applications no group describes
  Strings new_etc;   // files in /etc that no package owns
  bool empty() const {
    return packages.empty() && aur.empty() && flatpak.empty() && services.empty() && user_services.empty() &&
           modified_etc.empty() && firewall.empty() && appimage.empty() && new_etc.empty();
  }
};

struct Ignore {
  Strings packages, services, etc, firewall;  // shell globs (firewall: on the rule without its comment)
};

// Per-machine bookkeeping, not in git (~/.local/state/cachyos-setup/state.toml).
struct State {
  StrSet applied;     // packages the last sync wanted, for pruning
  StrSet done_steps;  // "group/step name" for steps without `unless`
  static State load();
  void save() const;
};

// Everything one machine should have.
struct Desired {
  StrSet packages, aur, flatpak, services, user_services, user_groups;
  Strings ufw;  // in group order, duplicates removed
  std::vector<AppImage> appimages;
};

class Repo {
 public:
  static Repo load(const fs::path& root);

  fs::path root;
  std::map<std::string, Group> groups;
  Ignore ignore;

  fs::path config() const { return root / "config"; }
  fs::path host_dir(const std::string& host) const { return config() / "hosts" / host; }
  fs::path files_dir(const std::string& group) const { return config() / "files" / group; }
  fs::path dotfiles() const { return root / "dotfiles"; }

  // Groups named, plus required ones, sorted by `order` then name. Unknown names warn.
  std::vector<const Group*> resolve(const Strings& names) const;

  std::optional<Host> load_host(const std::string& host) const;
  void save_host(const std::string& host, const Host& h) const;
  Extras load_extras(const std::string& host) const;
  // Returns true when the file content changed.
  bool save_extras(const std::string& host, const Extras& e) const;
};

Desired compute_desired(const std::vector<const Group*>& groups, const Host& host, const Extras* extras);

// Locate the repo: --repo flag, $CACHYOS_SETUP_REPO, ~/.config/cachyos-setup/config.toml,
// then the current directory and the executable's directory and their parents.
fs::path find_repo(const std::optional<fs::path>& flag);
void remember_repo(const fs::path& root);

// Add `value` to the top-level array `key` of a TOML file, keeping comments and layout.
// Returns false when it was already there.
bool toml_add_to_array(const fs::path& file, const std::string& key, const std::string& value);
// Append text (e.g. a [[table]]) to the end of a TOML file.
void toml_append(const fs::path& file, const std::string& text);

}  // namespace cs
