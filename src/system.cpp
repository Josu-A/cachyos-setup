#include "system.hpp"

#include <fnmatch.h>
#include <unistd.h>

#include <algorithm>
#include <format>
#include <regex>

namespace cs {

namespace {

std::string sysfs(const fs::path& p) { return trim(read_file(p).value_or("")); }

StrSet capture_set(const Strings& argv) {
  StrSet out;
  for (const auto& l : split_lines(capture(argv).out)) {
    auto t = trim(l);
    if (!t.empty()) out.insert(t);
  }
  return out;
}

}  // namespace

// ---- hardware -------------------------------------------------------------
std::string Hardware::summary() const {
  return std::format("{} · board {} · GPU {}{}", chassis, board.empty() ? "?" : board,
                     gpu_vendors.empty() ? "none" : join(gpu_vendors, "+"), discrete_gpu ? " (discrete)" : "");
}

Hardware detect_hardware(const fs::path& root) {
  Hardware hw;
  const fs::path sys = root / "sys";
  hw.board = sysfs(sys / "class/dmi/id/board_name");

  bool battery = false;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(sys / "class/power_supply", ec))
    if (sysfs(e.path() / "type") == "Battery") battery = true;

  int chassis = 0;
  try {
    chassis = std::stoi(sysfs(sys / "class/dmi/id/chassis_type"));
  } catch (...) {
  }
  static const std::set<int> laptops = {8, 9, 10, 11, 14, 30, 31, 32};
  static const std::set<int> desktops = {3, 4, 5, 6, 7, 13, 15, 16, 17, 23, 24, 35, 36};
  if (battery || laptops.contains(chassis))
    hw.chassis = "laptop";
  else if (desktops.contains(chassis))
    hw.chassis = "desktop";
  else
    hw.chassis = "other";

  StrSet vendors;
  for (const auto& e : fs::directory_iterator(sys / "bus/pci/devices", ec)) {
    if (!sysfs(e.path() / "class").starts_with("0x03")) continue;  // display controller
    const std::string vendor = sysfs(e.path() / "vendor");
    const std::string device = sysfs(e.path() / "device");
    if (vendor == "0x10de") {
      vendors.insert("nvidia");
      hw.discrete_gpu = true;
    } else if (vendor == "0x1002") {
      vendors.insert("amd");
      // APUs report a small carve-out; discrete cards have gigabytes of VRAM.
      try {
        if (std::stoull(sysfs(e.path() / "mem_info_vram_total")) > (2ull << 30)) hw.discrete_gpu = true;
      } catch (...) {
      }
    } else if (vendor == "0x8086") {
      vendors.insert("intel");
      if (device.starts_with("0x56") || device.starts_with("0xe2")) hw.discrete_gpu = true;  // Arc
    } else {
      vendors.insert("other");
    }
  }
  hw.gpu_vendors = to_vec(vendors);
  return hw;
}

bool detect_matches(const Detect& d, const Hardware& hw, std::string* why) {
  if (!d.has_conditions()) {
    if (why) *why = "";
    return d.fallback.value_or(false);
  }
  Strings reasons;
  if (!d.gpu_vendor.empty()) {
    const bool hit = std::ranges::any_of(d.gpu_vendor, [&](const std::string& v) {
      return std::ranges::find(hw.gpu_vendors, v) != hw.gpu_vendors.end();
    });
    if (!hit) {
      if (why) *why = "no " + join(d.gpu_vendor, "/") + " GPU";
      return false;
    }
    reasons.push_back(join(d.gpu_vendor, "/") + " GPU");
  }
  if (d.discrete_gpu) {
    if (*d.discrete_gpu != hw.discrete_gpu) {
      if (why) *why = hw.discrete_gpu ? "has a discrete GPU" : "no discrete GPU";
      return false;
    }
    reasons.push_back(hw.discrete_gpu ? "discrete GPU" : "no discrete GPU");
  }
  if (!d.chassis.empty()) {
    if (std::ranges::find(d.chassis, hw.chassis) == d.chassis.end()) {
      if (why) *why = "not a " + join(d.chassis, "/");
      return false;
    }
    reasons.push_back(hw.chassis);
  }
  if (!d.board.empty()) {
    bool hit = false;
    try {
      hit = std::regex_search(hw.board, std::regex(d.board, std::regex::icase));
    } catch (const std::regex_error&) {
      msg::warn("invalid board regex: " + d.board);
    }
    if (!hit) {
      if (why) *why = "different motherboard";
      return false;
    }
    reasons.push_back("motherboard matches");
  }
  if (why) *why = join(reasons, ", ");
  return true;
}

// ---- pacman ---------------------------------------------------------------
namespace pac {
StrSet installed() { return capture_set({"pacman", "-Qq"}); }
StrSet explicit_installed() { return capture_set({"pacman", "-Qqe"}); }
StrSet foreign() { return capture_set({"pacman", "-Qqm"}); }

StrSet repo_available() {
  StrSet out = capture_set({"pacman", "-Slq"});
  for (const auto& l : split_lines(capture({"pacman", "-Sg"}).out)) {
    auto w = split_ws(l);
    if (!w.empty()) out.insert(w[0]);
  }
  return out;
}

StrSet aur_existing(const StrSet& names) {
  StrSet found;
  if (names.empty() || !have("paru")) return found;
  Strings argv = {"paru", "-Si", "--aur"};
  argv.insert(argv.end(), names.begin(), names.end());
  for (const auto& l : split_lines(capture(argv).out)) {
    if (!l.starts_with("Name")) continue;
    const auto colon = l.find(':');
    if (colon == std::string::npos) continue;
    const auto n = trim(std::string_view(l).substr(colon + 1));
    if (names.contains(n)) found.insert(n);
  }
  return found;
}

bool locked() { return fs::exists("/var/lib/pacman/db.lck"); }
}  // namespace pac

StrSet flatpak_installed() {
  if (!have("flatpak")) return {};
  return capture_set({"flatpak", "list", "--app", "--columns=application"});
}

StrSet enabled_units(bool user, bool skip_preset) {
  Strings argv = {"systemctl"};
  if (user) argv.push_back("--user");
  argv.insert(argv.end(), {"list-unit-files", "--state=enabled", "--no-legend", "--no-pager"});
  StrSet out;
  for (const auto& l : split_lines(capture(argv).out)) {
    const auto w = split_ws(l);
    if (w.empty() || w[0].find('@') != std::string::npos) continue;
    // Vendor-preset units are noise, but your own user units (which systemd also
    // marks preset-enabled) are exactly what should be tracked.
    const bool own = user && fs::exists(home() / ".config" / "systemd" / "user" / w[0]);
    if (skip_preset && w.size() >= 3 && w[2] == "enabled" && !own) continue;
    out.insert(w[0]);
  }
  return out;
}

StrSet my_unix_groups() { return to_set(split_ws(capture({"id", "-nG"}).out)); }

fs::path appimage_dir() { return home() / "Applications"; }

Strings appimage_files() {
  Strings out;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(appimage_dir(), ec)) {
    const std::string n = e.path().filename().string();
    if (e.is_regular_file() && fnmatch("*.appimage", n.c_str(), FNM_CASEFOLD) == 0) out.push_back(n);
  }
  std::ranges::sort(out);
  return out;
}

bool appimage_matches(const std::string& pattern, const std::string& file) {
  return fnmatch(pattern.c_str(), file.c_str(), FNM_CASEFOLD) == 0;
}

Strings unowned_etc_files() {
  StrSet owned;
  for (const auto& l : split_lines(capture({"pacman", "-Qlq"}).out))
    if (l.starts_with("/etc/")) owned.insert(l);
  // Generated, secret or backup files that are never worth tracking.
  static const Strings noise = {
      "*.pacnew", "*.pacsave", "*.pacorig", "*-backup", "*-", "*~", "*.cache", "*.lock", "*.cachyos-setup.orig",
      "/etc/ssl/*", "/etc/ca-certificates/*", "/etc/pacman.d/gnupg/*", "/etc/ld.so.cache", "/etc/.updated",
      "/etc/.pwd.lock", "/etc/machine-id", "/etc/adjtime", "/etc/mtab", "/etc/udev/hwdb.bin", "/etc/xml/catalog",
      "/etc/texmf/ls-R", "/etc/fonts/conf.d/*", "/etc/pkcs11/*", "/etc/ssh/ssh_host_*",
      "/etc/NetworkManager/system-connections/*", "/etc/systemd/system/*.wants/*", "/etc/systemd/user/*.wants/*"};
  Strings out;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator("/etc", fs::directory_options::skip_permission_denied, ec);
       it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (ec) break;
    const auto st = it->symlink_status(ec);
    if (ec || !fs::is_regular_file(st)) continue;
    const std::string p = it->path().string();
    if (owned.contains(p) || glob_any(noise, p) || access(p.c_str(), R_OK) != 0) continue;
    out.push_back(p);
  }
  std::ranges::sort(out);
  return out;
}

Strings modified_backup_files() { return parse_modified_backup_files(capture({"pacman", "-Qii"}).out); }

Strings parse_modified_backup_files(std::string_view pacman_qii) {
  Strings out;
  // pacman 7: "Backup Files    : /etc/pacman.conf [modified]" plus indented continuation lines.
  for (const auto& l : split_lines(pacman_qii)) {
    const std::string t = trim(l);
    if (!t.ends_with("[modified]")) continue;
    const auto words = split_ws(t);
    if (words.size() >= 2 && words[words.size() - 2].starts_with("/")) out.push_back(words[words.size() - 2]);
  }
  std::ranges::sort(out);
  out.erase(std::ranges::unique(out).begin(), out.end());
  return out;
}

// ---- snapper --------------------------------------------------------------
SnapperGuard::SnapperGuard(const std::string& description) : description_(description) {
  if (g_opt.dry_run || !have("snapper") || !fs::exists("/etc/snapper/configs/root")) return;
  const auto c = capture({"sudo", "snapper", "-c", "root", "create", "--type", "pre", "--cleanup-algorithm",
                          "number", "--print-number", "--description", description});
  pre_ = trim(c.out);
  if (c.code == 0 && !pre_.empty())
    msg::info("snapper snapshot #" + pre_ + " taken (roll back from the GRUB menu if needed)");
  else
    pre_.clear();
}

SnapperGuard::~SnapperGuard() {
  if (pre_.empty()) return;
  capture({"sudo", "snapper", "-c", "root", "create", "--type", "post", "--pre-number", pre_, "--cleanup-algorithm",
           "number", "--description", description_});
}

// ---- git ------------------------------------------------------------------
bool git_has_changes(const fs::path& repo, const Strings& paths) {
  Strings argv = {"git", "-C", repo.string(), "status", "--porcelain", "--"};
  argv.insert(argv.end(), paths.begin(), paths.end());
  return !trim(capture(argv).out).empty();
}

bool git_commit(const fs::path& repo, const Strings& paths, const std::string& message) {
  if (!fs::exists(repo / ".git") || !git_has_changes(repo, paths)) return false;
  Strings add = {"git", "-C", repo.string(), "add", "-A", "--"};
  add.insert(add.end(), paths.begin(), paths.end());
  Strings commit = {"git", "-C", repo.string(), "commit", "-q", "-m", message, "--"};
  commit.insert(commit.end(), paths.begin(), paths.end());
  return run(add) == 0 && run(commit) == 0;
}

bool git_pull(const fs::path& repo) {
  if (!fs::exists(repo / ".git")) return true;
  if (trim(capture({"git", "-C", repo.string(), "remote"}).out).empty()) return true;
  return run({"git", "-C", repo.string(), "pull", "-q", "--rebase", "--autostash"}) == 0;
}

bool git_sync_push(const fs::path& repo) {
  if (!fs::exists(repo / ".git")) return false;
  if (trim(capture({"git", "-C", repo.string(), "remote"}).out).empty()) {
    msg::warn("repo has no git remote; nothing pushed");
    return false;
  }
  return git_pull(repo) && run({"git", "-C", repo.string(), "push", "-q"}) == 0;
}

}  // namespace cs
