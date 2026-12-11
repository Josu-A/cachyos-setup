#include "apply.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <thread>

#include "firewall.hpp"
#include "system.hpp"

namespace cs {

namespace {

class Failures {
 public:
  void add(std::string what) {
    msg::error(what);
    items_.push_back(std::move(what));
  }
  bool any() const { return !items_.empty(); }
  void report() const {
    if (items_.empty()) return;
    msg::step(std::format("{} problem(s):", items_.size()));
    for (const auto& i : items_) msg::error(i);
  }

 private:
  Strings items_;
};

Strings with(Strings base, const StrSet& tail) {
  base.insert(base.end(), tail.begin(), tail.end());
  return base;
}

void noconfirm(Strings& argv) {
  if (g_opt.yes) argv.push_back("--noconfirm");
}

void run_steps(const Group& g, const std::vector<Step>& steps, State& st, Failures& fail) {
  for (const auto& s : steps) {
    const std::string id = g.name + "/" + s.name;
    if (!s.unless.empty()) {
      if (check_script(s.unless, false)) continue;
    } else if (st.done_steps.contains(id)) {
      continue;
    }
    msg::step(std::format("[{}] {}", g.name, s.name));
    if (run_script(s.run, s.root) == 0) {
      if (s.unless.empty()) st.done_steps.insert(id);
    } else {
      fail.add(std::format("step '{}' failed", id));
    }
  }
}

std::string octal_mode(const fs::path& p) {
  struct stat sb {};
  if (stat(p.c_str(), &sb) != 0) return "644";
  return std::format("{:o}", sb.st_mode & 07777);
}

// Returns true if it installed anything.
bool install_files(const Repo& repo, const Group& g, Failures& fail) {
  const fs::path dir = repo.files_dir(g.name);
  bool changed = false;
  if (!fs::is_directory(dir)) return changed;
  for (const auto& e : fs::recursive_directory_iterator(dir)) {
    if (!e.is_regular_file()) continue;
    const fs::path dst = fs::path("/") / fs::relative(e.path(), dir);
    if (read_file(dst) == read_file(e.path())) continue;
    msg::info(std::format("[{}] {}", g.name, dst.string()));
    const fs::path backup = dst.string() + ".cachyos-setup.orig";
    if (fs::exists(dst) && !fs::exists(backup)) run({"sudo", "cp", "-a", dst.string(), backup.string()});
    if (run({"sudo", "install", "-D", "-m", octal_mode(e.path()), e.path().string(), dst.string()}) != 0)
      fail.add("could not install " + dst.string());
    changed = true;
  }
  return changed;
}

// Keeps the sudo timestamp fresh so long installs (texlive, DaVinci) don't stall on a password prompt.
class SudoKeepAlive {
 public:
  SudoKeepAlive() {
    if (g_opt.dry_run) return;
    thread_ = std::jthread([](std::stop_token stop) {
      using namespace std::chrono_literals;
      while (!stop.stop_requested()) {
        for (int i = 0; i < 60 && !stop.stop_requested(); ++i) std::this_thread::sleep_for(1s);
        if (!stop.stop_requested()) capture({"sudo", "-n", "-v"});
      }
    });
  }

 private:
  std::jthread thread_;
};

std::string sh_quote(const std::string& s) {
  std::string q = "'";
  for (char c : s) q += (c == '\'') ? std::string("'\\''") : std::string(1, c);
  return q + "'";
}

// Menu entry with the icon taken from inside the AppImage (best effort).
void write_desktop_entry(const AppImage& a, const fs::path& file) {
  const fs::path share = home() / ".local" / "share";
  std::string icon = "application-x-executable";
  const fs::path tmp = fs::temp_directory_path() / ("cachyos-setup-" + a.name);
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);
  capture({"sh", "-c", "cd " + sh_quote(tmp.string()) + " && " + sh_quote(file.string()) +
                           " --appimage-extract '*.png' >/dev/null 2>&1"});
  for (const auto& e : fs::directory_iterator(tmp / "squashfs-root", ec)) {
    if (e.path().extension() != ".png" || !fs::is_regular_file(e.path())) continue;
    const fs::path dst = share / "icons" / "cachyos-setup" / (a.name + ".png");
    fs::create_directories(dst.parent_path(), ec);
    fs::copy_file(e.path(), dst, fs::copy_options::overwrite_existing, ec);
    if (!ec) icon = dst.string();
    break;
  }
  fs::remove_all(tmp, ec);
  write_file(share / "applications" / ("cachyos-setup-" + a.name + ".desktop"),
             std::format("[Desktop Entry]\nType=Application\nName={}\nExec={}{} %U\nIcon={}\nTerminal=false\n"
                         "Categories=Utility;\n",
                         a.title, file.string(), a.args.empty() ? "" : " " + a.args, icon));
}

void install_appimages(const std::vector<AppImage>& apps, Failures& fail) {
  const fs::path dir = appimage_dir();
  for (const auto& a : apps) {
    const Strings before = appimage_files();
    if (std::ranges::any_of(before, [&](const std::string& f) { return appimage_matches(a.pattern(), f); }))
      continue;
    msg::step("Installing AppImage " + a.title);
    if (!g_opt.dry_run) fs::create_directories(dir);
    int rc = 0;
    if (!a.github.empty()) {
      rc = run({"gh", "release", "download", "-R", a.github, "--pattern", a.asset.empty() ? "*.AppImage" : a.asset,
                "--dir", dir.string(), "--skip-existing"});
    } else if (!a.url.empty()) {
      const std::string name = a.url.substr(a.url.find_last_of('/') + 1);
      rc = run({"curl", "-fL", "--progress-bar", "-o", (dir / name).string(), a.url});
    } else {
      fail.add("AppImage " + a.name + " has no url or github source");
      continue;
    }
    if (rc != 0) {
      fail.add("could not download AppImage " + a.name);
      continue;
    }
    if (g_opt.dry_run) continue;
    const StrSet added = minus(to_set(appimage_files()), to_set(before));
    if (added.empty()) {
      fail.add("AppImage " + a.name + " downloaded nothing");
      continue;
    }
    for (const auto& f : added) {
      const fs::path p = dir / f;
      fs::permissions(p, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                      fs::perm_options::add);
      if (appimage_matches(a.pattern(), f)) write_desktop_entry(a, p);
    }
  }
}

void apply_firewall(const Strings& rules, Failures& fail) {
  if (rules.empty()) return;
  if (!have("ufw")) {
    fail.add("firewall rules configured but ufw is not installed");
    return;
  }
  StrSet present;
  for (const auto& r : machine_ufw_rules()) present.insert(r.key());
  size_t added = 0;
  for (const auto& text : rules) {
    if (const auto pol = ufw_default_policy(text)) {
      if (ufw_default_value(pol->first) == pol->second) continue;
    } else if (const auto r = parse_ufw_rule(text)) {
      if (present.contains(r->key())) continue;
    } else {
      fail.add("not a ufw rule: " + text);
      continue;
    }
    if (added++ == 0) msg::step("Firewall");
    msg::info("ufw " + text);
    if (run_script("ufw " + text + " >/dev/null", true) != 0) fail.add("ufw rejected: " + text);
  }
}

}  // namespace

bool apply_dotfiles(const Repo& repo) {
  const fs::path src = repo.dotfiles();
  bool any = false;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(src, ec))
    if (const auto n = e.path().filename(); n != "README.md" && n != ".keep" && n != ".chezmoiignore") any = true;
  if (!any) return true;
  if (!have("chezmoi")) {
    if (g_opt.dry_run) {  // it would have been installed by the package step
      msg::step("Applying dotfiles (chezmoi)");
      run({"chezmoi", "--source", src.string(), "apply"});
      return true;
    }
    msg::warn("dotfiles present but chezmoi is not installed (add it to the core group)");
    return false;
  }
  const fs::path cfg = home() / ".config" / "chezmoi" / "chezmoi.toml";
  if (!fs::exists(cfg) && !g_opt.dry_run)
    write_file(cfg, "# Written by cachyos-setup\nsourceDir = " + toml_quote(src.string()) + "\n");
  msg::step("Applying dotfiles (chezmoi)");
  Strings argv = {"chezmoi", "--source", src.string(), "apply"};
  if (g_opt.yes) argv.push_back("--force");
  return run(argv) == 0;
}

bool apply(const Repo& repo, const std::string& host, const Host& h, const ApplyOptions& opts) {
  const auto groups = repo.resolve(h.groups);
  const Extras extras = repo.load_extras(host);
  const Desired want = compute_desired(groups, h, &extras);
  State st = State::load();
  Failures fail;

  // Authenticate once up front (also in dry runs, so `sudo` checks in `unless` work).
  if (capture({"sudo", "-v"}).code != 0 && !g_opt.dry_run) {
    msg::error("sudo is required");
    return false;
  }
  SudoKeepAlive keep_sudo;
  SnapperGuard snap(opts.label);

  // 1. Steps that must run before packages (extra repositories, keys).
  for (const Group* g : groups) run_steps(*g, g->pre, st, fail);

  // 2. Full upgrade first, so installing never causes a partial upgrade.
  if (opts.upgrade) {
    msg::step("Upgrading the system");
    Strings argv = {"sudo", "pacman", "-Syu"};
    noconfirm(argv);
    if (run(argv) != 0) {
      fail.add("system upgrade failed; stopping");
      fail.report();
      return false;
    }
  }

  // 3. Repo packages.
  StrSet installed = pac::installed();
  const StrSet available = pac::repo_available();
  StrSet repo_missing, not_in_repo;
  for (const auto& p : minus(want.packages, installed)) (available.contains(p) ? repo_missing : not_in_repo).insert(p);
  if (!repo_missing.empty()) {
    msg::step(std::format("Installing {} repo package(s)", repo_missing.size()));
    Strings argv = {"sudo", "pacman", "-S", "--needed"};
    noconfirm(argv);
    if (run(with(argv, repo_missing)) != 0) fail.add("pacman could not install: " + join(to_vec(repo_missing)));
    installed = pac::installed();
  }

  // 4. AUR packages (plus repo-listed ones the repos no longer have).
  StrSet aur_missing = minus(unite(want.aur, not_in_repo), installed);
  if (!aur_missing.empty()) {
    if (!have("paru")) {
      Strings argv = {"sudo", "pacman", "-S", "--needed", "paru"};
      noconfirm(argv);
      run(argv);
    }
    StrSet from_repo, need_aur;
    for (const auto& p : aur_missing) (available.contains(p) ? from_repo : need_aur).insert(p);
    const StrSet found = pac::aur_existing(need_aur);
    const StrSet gone = minus(need_aur, found);
    if (!gone.empty()) fail.add("not found in repos or AUR (remove from config?): " + join(to_vec(gone)));
    const StrSet todo = unite(from_repo, found);
    if (!todo.empty()) {
      msg::step(std::format("Installing {} AUR package(s)", todo.size()));
      Strings argv = {"paru", "-S", "--needed"};
      noconfirm(argv);
      if (run(with(argv, todo)) != 0) fail.add("paru could not install: " + join(to_vec(todo)));
    }
  }

  // 5. Flatpaks.
  const StrSet fp_missing = minus(want.flatpak, flatpak_installed());
  if (!fp_missing.empty()) {
    msg::step(std::format("Installing {} Flatpak(s)", fp_missing.size()));
    run({"sudo", "flatpak", "remote-add", "--if-not-exists", "flathub",
         "https://dl.flathub.org/repo/flathub.flatpakrepo"});
    if (run(with({"sudo", "flatpak", "install", "--system", "--noninteractive", "flathub"}, fp_missing)) != 0)
      fail.add("flatpak could not install: " + join(to_vec(fp_missing)));
  }

  // 6. AppImages.
  install_appimages(want.appimages, fail);

  // 7. Files under config/files/<group>/ copied to /.
  bool files_changed = false;
  for (const Group* g : groups) files_changed |= install_files(repo, *g, fail);
  if (files_changed) run({"sudo", "systemctl", "daemon-reload"});

  // 8. Dotfiles (user units such as custom timers live here).
  if (!apply_dotfiles(repo)) fail.add("dotfiles were not applied");

  // 9. Unix groups.
  const StrSet add_groups = minus(want.user_groups, my_unix_groups());
  if (!add_groups.empty()) {
    msg::step("Adding you to: " + join(to_vec(add_groups), ", ") + " (log out and back in afterwards)");
    for (const auto& grp : add_groups)
      if (run({"sudo", "usermod", "-aG", grp, username()}) != 0) fail.add("could not add you to group " + grp);
  }

  // 10. Firewall rules and default policies (before setup steps, which may enable ufw).
  apply_firewall(want.ufw, fail);

  // 11. Setup steps (before services start, so e.g. databases get initialised first).
  for (const Group* g : groups) run_steps(*g, g->setup, st, fail);

  // 12. Services.
  const StrSet sys_todo = minus(want.services, enabled_units(false, false));
  for (const auto& u : sys_todo) {
    msg::info("enabling " + u);
    if (run({"sudo", "systemctl", "enable", "--now", u}) != 0) fail.add("could not enable " + u);
  }
  const StrSet user_todo = minus(want.user_services, enabled_units(true, false));
  if (!user_todo.empty()) run({"systemctl", "--user", "daemon-reload"});
  for (const auto& u : user_todo) {
    msg::info("enabling " + u + " (user)");
    if (run({"systemctl", "--user", "enable", "--now", u}) != 0) fail.add("could not enable user unit " + u);
  }

  // 13. Packages that were wanted last time but not any more.
  const StrSet wanted_now = unite(want.packages, want.aur);
  const StrSet explicit_now = pac::explicit_installed();
  StrSet removable;
  for (const auto& p : minus(st.applied, wanted_now))
    if (explicit_now.contains(p)) removable.insert(p);
  if (!removable.empty()) {
    msg::step("No longer in your config: " + join(to_vec(removable)));
    const bool go = opts.prune || (opts.ask_prune && !g_opt.yes && confirm("Remove them?", false));
    if (go) {
      Strings argv = {"sudo", "pacman", "-Rns"};
      noconfirm(argv);
      if (run(with(argv, removable)) != 0) fail.add("could not remove: " + join(to_vec(removable)));
    } else {
      msg::info("kept (they will show up as host extras on the next snapshot)");
    }
  }

  st.applied = wanted_now;
  st.save();
  fail.report();
  if (g_opt.dry_run)
    msg::ok("dry run: nothing was changed");
  else if (!fail.any())
    msg::ok("system matches the config");
  return !fail.any();
}

}  // namespace cs
