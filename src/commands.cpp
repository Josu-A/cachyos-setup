#include "commands.hpp"

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <print>
#include <thread>

#include "apply.hpp"
#include "firewall.hpp"
#include "system.hpp"
#include "ui.hpp"

namespace cs {

namespace {

constexpr std::string_view kBinName = "cachyos-setup";

Host require_host(const Repo& repo, const std::string& host) {
  auto h = repo.load_host(host);
  if (!h)
    throw std::runtime_error(std::format("no config for host '{}' yet: run `{} install` first", host, kBinName));
  return *h;
}

StrSet managed_files(const Repo& repo) {
  StrSet out;
  std::error_code ec;
  for (const auto& g : fs::directory_iterator(repo.config() / "files", ec)) {
    if (!g.is_directory()) continue;
    for (const auto& f : fs::recursive_directory_iterator(g.path()))
      if (f.is_regular_file()) out.insert((fs::path("/") / fs::relative(f.path(), g.path())).string());
  }
  return out;
}

// What this machine has that its groups don't describe.
Extras compute_extras(const Repo& repo, const Host& h) {
  const Desired cov = compute_desired(repo.resolve(h.groups), h, nullptr);
  const StrSet covered = unite(cov.packages, cov.aur);
  const StrSet foreign = pac::foreign();
  Extras e;
  for (const auto& p : pac::explicit_installed()) {
    if (covered.contains(p) || glob_any(repo.ignore.packages, p)) continue;
    (foreign.contains(p) ? e.aur : e.packages).push_back(p);
  }
  for (const auto& f : minus(flatpak_installed(), cov.flatpak))
    if (!glob_any(repo.ignore.packages, f)) e.flatpak.push_back(f);
  for (const auto& u : minus(enabled_units(false, true), cov.services))
    if (!glob_any(repo.ignore.services, u)) e.services.push_back(u);
  for (const auto& u : minus(enabled_units(true, true), cov.user_services))
    if (!glob_any(repo.ignore.services, u)) e.user_services.push_back(u);
  StrSet rule_keys;
  for (const auto& text : cov.ufw)
    if (const auto r = parse_ufw_rule(text)) rule_keys.insert(r->key());
  for (const auto& r : machine_ufw_rules())
    if (!rule_keys.contains(r.key()) && !glob_any(repo.ignore.firewall, r.key())) e.firewall.push_back(r.command());
  const StrSet managed = managed_files(repo);
  for (const auto& f : modified_backup_files())
    if (!managed.contains(f) && !glob_any(repo.ignore.etc, f)) e.modified_etc.push_back(f);
  for (const auto& f : unowned_etc_files())
    if (!managed.contains(f) && !glob_any(repo.ignore.etc, f)) e.new_etc.push_back(f);
  for (const auto& f : appimage_files()) {
    const bool known = std::ranges::any_of(cov.appimages, [&](const AppImage& a) { return appimage_matches(a.pattern(), f); });
    if (!known && !glob_any(repo.ignore.packages, f)) e.appimage.push_back(f);
  }
  return e;
}

void print_extras(const Extras& e) {
  auto show = [](std::string_view label, const Strings& v) {
    if (v.empty()) return;
    std::println("  {} ({}):", label, v.size());
    for (const auto& i : v) std::println("    {}", i);
  };
  show("repo packages", e.packages);
  show("AUR packages", e.aur);
  show("Flatpaks", e.flatpak);
  show("system services", e.services);
  show("user services", e.user_services);
  show("changed /etc files", e.modified_etc);
  show("new /etc files (no package owns them)", e.new_etc);
  show("firewall rules", e.firewall);
  show("AppImages", e.appimage);
}

std::vector<ui::GroupChoice> group_choices(const Repo& repo, const Hardware& hw, StrSet* detected) {
  std::vector<ui::GroupChoice> out;
  std::vector<const Group*> sorted;
  for (const auto& [_, g] : repo.groups) sorted.push_back(&g);
  std::ranges::stable_sort(sorted, [](const Group* a, const Group* b) {
    return a->order != b->order ? a->order < b->order : a->name < b->name;
  });
  for (const Group* g : sorted) {
    std::string why;
    const bool hit = detect_matches(g->detect, hw, &why);
    if ((hit || g->required) && detected) detected->insert(g->name);
    out.push_back({g->name, g->description, why, g->required, g->package_count()});
  }
  return out;
}

}  // namespace

// ---- extras pending review -----------------------------------------------
// How an extra is written in host.toml's `keep` (firewall rules by their key, as in ignore.toml).
std::string keep_key(std::string_view kind, const std::string& name) {
  if (kind == "firewall")
    if (const auto r = parse_ufw_rule(name)) return r->key();
  return name;
}

// Extras minus what this machine chose to keep: what still needs `review`.
Extras pending(const Extras& e, const Host& h) {
  const StrSet keep = to_set(h.keep);
  auto drop = [&](Strings v, std::string_view kind) {
    std::erase_if(v, [&](const std::string& n) { return keep.contains(keep_key(kind, n)); });
    return v;
  };
  Extras p;
  p.packages = drop(e.packages, "packages");
  p.aur = drop(e.aur, "aur");
  p.flatpak = drop(e.flatpak, "flatpak");
  p.services = drop(e.services, "services");
  p.user_services = drop(e.user_services, "user_services");
  p.modified_etc = drop(e.modified_etc, "etc");
  p.new_etc = drop(e.new_etc, "new_etc");
  p.firewall = drop(e.firewall, "firewall");
  p.appimage = drop(e.appimage, "appimage");
  return p;
}

size_t count(const Extras& e) {
  return e.packages.size() + e.aur.size() + e.flatpak.size() + e.services.size() + e.user_services.size() +
         e.modified_etc.size() + e.new_etc.size() + e.firewall.size() + e.appimage.size();
}

// ---- install --------------------------------------------------------------
int cmd_install(const Repo& repo, const InstallArgs& a) {
  const Hardware hw = detect_hardware();
  msg::step(std::format("Host '{}': {}", a.host, hw.summary()));

  const auto previous = repo.load_host(a.host);
  StrSet detected;
  const auto choices = group_choices(repo, hw, &detected);
  const StrSet pre = previous ? to_set(previous->groups) : detected;
  if (previous) msg::info("this host was set up before; its previous choices are pre-selected");

  Host h;
  h.exclude = previous ? previous->exclude : Strings{};
  h.keep = previous ? previous->keep : Strings{};
  const bool use_ui = interactive() && !a.groups && !g_opt.yes;

  StrSet chosen;
  if (a.groups) {
    chosen = to_set(*a.groups);
  } else if (use_ui) {
    auto r = ui::choose_groups(choices, pre, hw.summary());
    if (!r) {
      msg::warn("aborted");
      return 1;
    }
    chosen = *r;
  } else {
    chosen = pre;
  }
  for (const auto& [name, g] : repo.groups)
    if (g.required) chosen.insert(name);
  h.groups = to_vec(chosen);

  if (use_ui) {
    std::vector<ui::Section> sections;
    for (const Group* g : repo.resolve(h.groups)) {
      ui::Section s{g->name + " — " + g->description, {}};
      for (const auto* list : {&g->packages, &g->aur, &g->flatpak}) s.packages.insert(s.packages.end(), list->begin(), list->end());
      for (const auto& a : g->appimages) s.packages.push_back(a.name);
      if (!s.packages.empty()) sections.push_back(std::move(s));
    }
    const Extras ex = repo.load_extras(a.host);
    ui::Section extra{"recorded extras of this host", {}};
    for (const auto* list : {&ex.packages, &ex.aur, &ex.flatpak}) extra.packages.insert(extra.packages.end(), list->begin(), list->end());
    if (!extra.packages.empty()) sections.push_back(std::move(extra));

    auto r = ui::choose_excludes(sections, to_set(h.exclude));
    if (!r) {
      msg::warn("aborted");
      return 1;
    }
    h.exclude = to_vec(*r);
  }

  msg::step("Groups: " + join(h.groups, ", "));
  if (!h.exclude.empty()) msg::info("Skipping: " + join(h.exclude, ", "));
  repo.save_host(a.host, h);
  remember_repo(repo.root);

  ApplyOptions opts;
  opts.upgrade = a.upgrade;
  opts.label = "cachyos-setup install";
  const bool ok = apply(repo, a.host, h, opts);
  cmd_self_install(repo);

  if (!g_opt.dry_run) {
    cmd_snapshot(repo, {.wait = false, .commit = true, .readd = false, .push = false, .notify = false});
    git_commit(repo.root, {"config/hosts/" + a.host}, "chore(hosts): add " + a.host);
  }
  msg::step(ok ? "Done. Log out and back in to finish." : "Finished with problems (see above). Re-run to retry.");
  return ok ? 0 : 1;
}

// ---- sync -----------------------------------------------------------------
int cmd_sync(const fs::path& root, const SyncArgs& a) {
  if (a.pull) {
    msg::step("Pulling the setup repo");
    if (!git_pull(root)) msg::warn("git pull failed; using the local copy");
  }
  const Repo repo = Repo::load(root);
  const std::string host = hostname();
  const Host h = require_host(repo, host);
  ApplyOptions opts;
  opts.upgrade = a.upgrade;
  opts.prune = a.prune;
  opts.label = "cachyos-setup sync";
  return apply(repo, host, h, opts) ? 0 : 1;
}

// ---- snapshot -------------------------------------------------------------
int cmd_snapshot(const Repo& repo, const SnapshotArgs& a) {
  const std::string host = hostname();
  const auto h = repo.load_host(host);
  if (!h) {
    msg::warn(std::format("host '{}' has no config yet; nothing recorded", host));
    return 0;
  }
  if (a.wait) {
    using namespace std::chrono_literals;
    for (int i = 0; i < 1800 && pac::locked(); ++i) std::this_thread::sleep_for(1s);
    std::this_thread::sleep_for(2s);
  }

  const Extras e = compute_extras(repo, *h);
  repo.save_extras(host, e);
  const Extras todo = pending(e, *h);
  if (!g_opt.quiet) {
    const size_t kept = count(e) - count(todo);
    const std::string kept_note = kept ? std::format(" ({} kept on this machine)", kept) : "";
    if (todo.empty())
      msg::ok("everything on this machine is covered by its groups" + kept_note);
    else {
      msg::step(std::format("{} item(s) outside this host's groups{}:", count(todo), kept_note));
      print_extras(todo);
    }
  }

  Strings paths = {"config/hosts/" + host};
  if (a.readd && have("chezmoi") && fs::is_directory(repo.dotfiles())) {
    run({"chezmoi", "--source", repo.dotfiles().string(), "re-add"});
    paths.push_back("dotfiles");
  }
  if (a.commit) git_commit(repo.root, paths, "chore(snapshot): " + host);
  if (a.push) git_sync_push(repo.root);
  // Remind every week while anything is pending: the pacman-triggered snapshot records changes
  // silently first, so "changed since last save" would almost never be true here.
  if (a.notify && !todo.empty() && have("notify-send"))
    run({"notify-send", "-a", "cachyos-setup", "-i", "system-software-install", "cachyos-setup",
         std::format("{} item(s) on {} aren't in any group yet. Run `cachyos-setup review`.", count(todo), host)});
  return 0;
}

// ---- review ---------------------------------------------------------------
int cmd_review(const Repo& repo, bool commit) {
  const std::string host = hostname();
  Host h = require_host(repo, host);
  const Extras all = compute_extras(repo, h);
  const Extras e = pending(all, h);
  if (e.empty()) {
    msg::ok("nothing to review");
    repo.save_extras(host, all);
    return 0;
  }
  if (!interactive()) {
    print_extras(e);
    return 0;
  }

  struct Item {
    std::string kind, name;
  };
  std::vector<Item> items;
  auto add = [&](std::string kind, const Strings& v) {
    for (const auto& n : v) items.push_back({kind, n});
  };
  add("packages", e.packages);
  add("aur", e.aur);
  add("flatpak", e.flatpak);
  add("services", e.services);
  add("user_services", e.user_services);
  add("etc", e.modified_etc);
  add("new_etc", e.new_etc);
  add("firewall", e.firewall);
  add("appimage", e.appimage);

  static const std::map<std::string, std::string> label = {
      {"packages", "repo package"}, {"aur", "AUR package"},       {"flatpak", "Flatpak"},
      {"services", "system service"}, {"user_services", "user service"}, {"etc", "changed config file"},
      {"new_etc", "new config file"}, {"firewall", "firewall rule"}, {"appimage", "AppImage"}};
  static const std::map<std::string, std::string> ignore_key = {
      {"packages", "packages"}, {"aur", "packages"},           {"flatpak", "packages"},
      {"services", "services"}, {"user_services", "services"}, {"etc", "etc"},
      {"new_etc", "etc"},       {"firewall", "firewall"},        {"appimage", "packages"}};

  const auto groups = repo.resolve(h.groups);
  StrSet uninstall;
  size_t sorted_count = 0, kept_count = 0;
  for (size_t i = 0; i < items.size(); ++i) {
    const auto& it = items[i];
    Strings opts;
    for (const Group* g : groups) opts.push_back(std::format("Add to {:<14} {}", g->name, g->description));
    opts.push_back("Keep on this machine only");
    opts.push_back("Ignore everywhere");
    const bool is_pkg = it.kind == "packages" || it.kind == "aur";
    if (is_pkg) opts.push_back("Uninstall it");

    const auto pick = ui::choose_one(std::format("{}  ({})", it.name, label.at(it.kind)),
                                     std::format("item {} of {} · where does it belong?", i + 1, items.size()), opts);
    if (!pick) break;
    const size_t p = *pick;
    if (p < groups.size()) {
      const Group* g = groups[p];
      if (it.kind == "etc" || it.kind == "new_etc") {
        auto content = read_file(it.name);
        if (!content) {
          const auto c = capture({"sudo", "cat", it.name});
          if (c.code == 0) content = c.out;
        }
        if (!content) {
          msg::error("could not read " + it.name);
          continue;
        }
        const fs::path dst = repo.files_dir(g->name) / fs::path(it.name).relative_path();
        if (!g_opt.dry_run) write_file(dst, *content);
        msg::ok(std::format("{} → config/files/{}/", it.name, g->name));
      } else if (it.kind == "appimage") {
        std::string id = fs::path(it.name).stem().string();
        std::ranges::transform(id, id.begin(), [](unsigned char c) { return std::tolower(c); });
        id = id.substr(0, id.find_first_of("-_. "));
        toml_append(g->file, std::format("[[appimage]]\nname = {}\nmatch = {}\n"
                                         "url = \"\"  # TODO: download URL, or replace with github = \"owner/repo\"\n",
                                         toml_quote(id), toml_quote(id + "*")));
        msg::ok(std::format("{} → {} (fill in its download source in {})", it.name, g->name,
                            g->file.filename().string()));
      } else {
        toml_add_to_array(g->file, it.kind == "firewall" ? "ufw" : it.kind, it.name);
        msg::ok(std::format("{} → {}", it.name, g->name));
      }
      ++sorted_count;
    } else if (p == groups.size()) {
      // Stays in extra.toml (so `sync` still reinstalls it); `keep` stops it being reported as pending.
      h.keep.push_back(keep_key(it.kind, it.name));
      msg::ok(it.name + " kept on this machine");
      ++kept_count;
    } else if (p == groups.size() + 1) {
      std::string value = it.name;
      if (it.kind == "firewall")
        if (const auto r = parse_ufw_rule(it.name)) value = r->key();
      toml_add_to_array(repo.config() / "ignore.toml", ignore_key.at(it.kind), value);
      msg::ok(it.name + " ignored");
      ++sorted_count;
    } else if (is_pkg) {
      uninstall.insert(it.name);
    }
  }

  if (!uninstall.empty() && confirm("Uninstall " + join(to_vec(uninstall)) + "?", false)) {
    Strings argv = {"sudo", "pacman", "-Rns"};
    argv.insert(argv.end(), uninstall.begin(), uninstall.end());
    run(argv);
  }

  if (kept_count) repo.save_host(host, h);
  const Repo fresh = Repo::load(repo.root);
  fresh.save_extras(host, compute_extras(fresh, h));
  if (commit && sorted_count + kept_count + uninstall.size() > 0)
    git_commit(repo.root, {"config"},
               std::format("chore(review): sort {} item(s) from {}", sorted_count + kept_count, host));
  msg::step("Review saved. Other machines pick group changes up with `cachyos-setup sync`.");
  return 0;
}

// ---- status / groups / detect ---------------------------------------------
int cmd_status(const Repo& repo) {
  const std::string host = hostname();
  const Hardware hw = detect_hardware();
  std::println("host      {}", host);
  std::println("hardware  {}", hw.summary());
  std::println("repo      {}", repo.root.string());
  const auto h = repo.load_host(host);
  if (!h) {
    std::println("\nNot set up yet: run `{} install`.", kBinName);
    return 0;
  }
  std::println("groups    {}", join(h->groups, ", "));
  if (!h->exclude.empty()) std::println("excluded  {}", join(h->exclude, ", "));

  const Desired want = compute_desired(repo.resolve(h->groups), *h, nullptr);
  const StrSet installed = pac::installed();
  const StrSet missing = minus(unite(want.packages, want.aur), installed);
  StrSet fp_missing = minus(want.flatpak, flatpak_installed());
  const Strings files = appimage_files();
  for (const auto& a : want.appimages)
    if (std::ranges::none_of(files, [&](const std::string& f) { return appimage_matches(a.pattern(), f); }))
      fp_missing.insert(a.name + " (AppImage)");
  std::println("");
  if (missing.empty() && fp_missing.empty())
    msg::ok("all group packages are installed");
  else
    msg::warn(std::format("{} package(s) not installed: {}", missing.size() + fp_missing.size(),
                          join(to_vec(unite(missing, fp_missing)))));
  StrSet present;
  for (const auto& r : machine_ufw_rules()) present.insert(r.key());
  Strings rules_missing;
  for (const auto& text : want.ufw) {
    if (const auto pol = ufw_default_policy(text)) {
      if (ufw_default_value(pol->first) != pol->second) rules_missing.push_back(text);
    } else if (const auto r = parse_ufw_rule(text); !r || !present.contains(r->key())) {
      rules_missing.push_back(text);
    }
  }
  if (rules_missing.empty())
    msg::ok(std::format("all {} firewall rules are in place", want.ufw.size()));
  else
    msg::warn(std::format("{} firewall rule(s) not applied: {}", rules_missing.size(), join(rules_missing, "; ")));
  const Extras all = compute_extras(repo, *h);
  const Extras e = pending(all, *h);
  const size_t kept = count(all) - count(e);
  const std::string kept_note = kept ? std::format(" ({} kept on this machine)", kept) : "";
  if (e.empty())
    msg::ok("nothing outside the groups" + kept_note);
  else
    msg::warn(std::format("{} item(s) outside the groups (run `{} review`){}", count(e), kBinName, kept_note));
  return 0;
}

int cmd_groups(const Repo& repo) {
  const Hardware hw = detect_hardware();
  const auto h = repo.load_host(hostname());
  const StrSet mine = h ? to_set(h->groups) : StrSet{};
  StrSet detected;
  for (const auto& c : group_choices(repo, hw, &detected)) {
    const std::string mark = c.required ? "required" : mine.contains(c.name) ? "selected" : "";
    std::println("{:<14} {:>4} pkgs  {:<9} {}{}", c.name, c.packages, mark, c.description,
                 c.note.empty() ? "" : "  [" + c.note + "]");
  }
  return 0;
}

int cmd_set_groups(const Repo& repo, const Strings& names, bool add) {
  const std::string host = hostname();
  Host h = require_host(repo, host);
  StrSet groups = to_set(h.groups);
  for (const auto& n : names) {
    if (!repo.groups.contains(n)) throw std::runtime_error("unknown group: " + n);
    if (!add && repo.groups.at(n).required) throw std::runtime_error(n + " is required");
    if (add)
      groups.insert(n);
    else
      groups.erase(n);
  }
  h.groups = to_vec(groups);
  repo.save_host(host, h);
  msg::ok("groups: " + join(h.groups, ", "));
  msg::info(std::format("run `{} sync` to apply{}", kBinName, add ? "" : " (it offers to remove the packages)"));
  return 0;
}

int cmd_detect() {
  const Hardware hw = detect_hardware();
  std::println("chassis       {}", hw.chassis);
  std::println("board         {}", hw.board);
  std::println("gpu vendors   {}", join(hw.gpu_vendors, ", "));
  std::println("discrete gpu  {}", hw.discrete_gpu ? "yes" : "no");
  std::println("hostname      {}", hostname());
  return 0;
}

// ---- self-install ---------------------------------------------------------
int cmd_self_install(const Repo& repo) {
  msg::step("Installing the binary and background units");
  const fs::path bin = home() / ".local" / "bin" / std::string(kBinName);
  std::error_code ec;
  const fs::path self = fs::read_symlink("/proc/self/exe", ec);
  if (!ec && !g_opt.dry_run && fs::weakly_canonical(self) != fs::weakly_canonical(bin, ec)) {
    fs::create_directories(bin.parent_path());
    const fs::path tmp = bin.string() + ".new";
    fs::copy_file(self, tmp, fs::copy_options::overwrite_existing);
    fs::permissions(tmp, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec |
                             fs::perms::others_read | fs::perms::others_exec);
    fs::rename(tmp, bin);  // replaces a running binary safely
  }

  const fs::path units = home() / ".config" / "systemd" / "user";
  const std::string exe = "%h/.local/bin/" + std::string(kBinName);
  const std::map<std::string, std::string> files = {
      {"cachyos-setup-snapshot.path",
       "[Unit]\nDescription=Watch for package changes (cachyos-setup)\n\n"
       "[Path]\nPathChanged=/var/lib/pacman/local\nUnit=cachyos-setup-snapshot.service\n\n"
       "[Install]\nWantedBy=default.target\n"},
      {"cachyos-setup-snapshot.service",
       "[Unit]\nDescription=Record this machine's packages (cachyos-setup)\n\n"
       "[Service]\nType=oneshot\nExecStart=" + exe + " snapshot --wait --commit --quiet\n"},
      {"cachyos-setup-weekly.timer",
       "[Unit]\nDescription=Weekly cachyos-setup snapshot and push\n\n"
       "[Timer]\nOnCalendar=weekly\nPersistent=true\nRandomizedDelaySec=1h\n\n"
       "[Install]\nWantedBy=timers.target\n"},
      {"cachyos-setup-weekly.service",
       "[Unit]\nDescription=Weekly cachyos-setup snapshot and push\nWants=network-online.target\n\n"
       "[Service]\nType=oneshot\nExecStart=" + exe + " snapshot --wait --commit --readd --push --notify --quiet\n"},
  };
  for (const auto& [name, text] : files)
    if (!g_opt.dry_run) write_file(units / name, text);
  run({"systemctl", "--user", "daemon-reload"});
  run({"systemctl", "--user", "enable", "--now", "cachyos-setup-snapshot.path", "cachyos-setup-weekly.timer"});
  remember_repo(repo.root);
  msg::ok(std::format("{} installed; package changes are recorded automatically", bin.string()));
  return 0;
}

}  // namespace cs
