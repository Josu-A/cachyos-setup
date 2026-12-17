#include "config.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <toml++/toml.hpp>

namespace cs {

namespace {

Strings arr(const toml::table& t, std::string_view key) {
  Strings out;
  if (const auto* a = t[key].as_array())
    for (const auto& n : *a)
      if (auto s = n.value<std::string>()) out.push_back(*s);
  return out;
}

std::vector<Step> steps(const toml::table& t, std::string_view key) {
  std::vector<Step> out;
  if (const auto* a = t[key].as_array())
    for (const auto& n : *a)
      if (const auto* st = n.as_table()) {
        Step s;
        s.name = (*st)["name"].value_or(std::string{});
        s.run = (*st)["run"].value_or(std::string{});
        s.unless = (*st)["unless"].value_or(std::string{});
        s.root = (*st)["root"].value_or(false);
        if (s.name.empty()) s.name = s.run.substr(0, 40);
        out.push_back(std::move(s));
      }
  return out;
}

toml::table parse(const fs::path& file) {
  try {
    return toml::parse_file(file.string());
  } catch (const toml::parse_error& e) {
    throw std::runtime_error(std::format("{}:{}:{}: {}", file.string(), e.source().begin.line,
                                         e.source().begin.column, e.description()));
  }
}

std::vector<AppImage> appimages(const toml::table& t) {
  std::vector<AppImage> out;
  if (const auto* a = t["appimage"].as_array())
    for (const auto& n : *a)
      if (const auto* st = n.as_table()) {
        AppImage ai;
        auto get = [&](std::string_view k) { return (*st)[k].value_or(std::string{}); };
        ai.name = get("name");
        ai.title = get("title");
        ai.url = get("url");
        ai.github = get("github");
        ai.asset = get("asset");
        ai.match = get("match");
        ai.args = get("args");
        if (ai.title.empty()) ai.title = ai.name;
        if (!ai.name.empty()) out.push_back(std::move(ai));
      }
  return out;
}

Group parse_group(const fs::path& file) {
  const auto t = parse(file);
  Group g;
  g.file = file;
  g.name = file.stem().string();
  g.description = t["description"].value_or(std::string{});
  g.required = t["required"].value_or(false);
  g.order = static_cast<int>(t["order"].value_or(int64_t{50}));
  g.packages = arr(t, "packages");
  g.aur = arr(t, "aur");
  g.flatpak = arr(t, "flatpak");
  g.services = arr(t, "services");
  g.user_services = arr(t, "user_services");
  g.user_groups = arr(t, "user_groups");
  g.ufw = arr(t, "ufw");
  g.appimages = appimages(t);
  g.pre = steps(t, "pre");
  g.setup = steps(t, "setup");
  if (const auto* d = t["detect"].as_table()) {
    if (auto v = (*d)["default"].value<bool>()) g.detect.fallback = *v;
    if (auto v = (*d)["discrete_gpu"].value<bool>()) g.detect.discrete_gpu = *v;
    g.detect.gpu_vendor = arr(*d, "gpu_vendor");
    g.detect.chassis = arr(*d, "chassis");
    g.detect.board = (*d)["board"].value_or(std::string{});
  }
  return g;
}

fs::path state_file() { return state_dir() / "state.toml"; }

bool is_repo(const fs::path& p) { return fs::is_directory(p / "config" / "groups"); }

std::optional<fs::path> search_up(fs::path p) {
  std::error_code ec;
  p = fs::weakly_canonical(p, ec);
  while (!p.empty()) {
    if (is_repo(p)) return p;
    if (p == p.root_path()) break;
    p = p.parent_path();
  }
  return std::nullopt;
}

}  // namespace

// ---- State ----------------------------------------------------------------
State State::load() {
  State s;
  if (!fs::exists(state_file())) return s;
  const auto t = parse(state_file());
  s.applied = to_set(arr(t, "applied"));
  s.done_steps = to_set(arr(t, "done_steps"));
  return s;
}

void State::save() const {
  if (g_opt.dry_run) return;
  write_file(state_file(), "# Managed by cachyos-setup. Safe to delete.\n" + toml_array("applied", to_vec(applied)) +
                               toml_array("done_steps", to_vec(done_steps)));
}

// ---- Repo -----------------------------------------------------------------
Repo Repo::load(const fs::path& root) {
  Repo r;
  r.root = root;
  for (const auto& e : fs::directory_iterator(r.config() / "groups")) {
    if (e.path().extension() != ".toml") continue;
    auto g = parse_group(e.path());
    r.groups.emplace(g.name, std::move(g));
  }
  const fs::path ign = r.config() / "ignore.toml";
  if (fs::exists(ign)) {
    const auto t = parse(ign);
    r.ignore.packages = arr(t, "packages");
    r.ignore.services = arr(t, "services");
    r.ignore.etc = arr(t, "etc");
    r.ignore.firewall = arr(t, "firewall");
  }
  return r;
}

std::vector<const Group*> Repo::resolve(const Strings& names) const {
  StrSet wanted = to_set(names);
  std::vector<const Group*> out;
  for (const auto& [name, g] : groups)
    if (g.required || wanted.contains(name)) out.push_back(&g);
  for (const auto& n : wanted)
    if (!groups.contains(n)) msg::warn(std::format("unknown group '{}' (ignored)", n));
  std::ranges::stable_sort(out, [](const Group* a, const Group* b) {
    return a->order != b->order ? a->order < b->order : a->name < b->name;
  });
  return out;
}

std::optional<Host> Repo::load_host(const std::string& host) const {
  const fs::path f = host_dir(host) / "host.toml";
  if (!fs::exists(f)) return std::nullopt;
  const auto t = parse(f);
  return Host{arr(t, "groups"), arr(t, "exclude"), arr(t, "keep")};
}

void Repo::save_host(const std::string& host, const Host& h) const {
  if (g_opt.dry_run) return;
  Strings groups = h.groups, exclude = h.exclude, keep = h.keep;
  std::ranges::sort(groups);
  std::ranges::sort(exclude);
  std::ranges::sort(keep);
  keep.erase(std::ranges::unique(keep).begin(), keep.end());
  std::string text = "# Groups chosen for this machine. Edit with `cachyos-setup add-group/remove-group`.\n" +
                     toml_array("groups", groups) + "\n# Packages unticked in the installer.\n" +
                     toml_array("exclude", exclude);
  if (!keep.empty())
    text += "\n# Extras kept on this machine only (`review` → Keep): no longer reported as pending.\n" +
            toml_array("keep", keep);
  write_file(host_dir(host) / "host.toml", text);
}

Extras Repo::load_extras(const std::string& host) const {
  const fs::path f = host_dir(host) / "extra.toml";
  Extras e;
  if (!fs::exists(f)) return e;
  const auto t = parse(f);
  e.packages = arr(t, "packages");
  e.aur = arr(t, "aur");
  e.flatpak = arr(t, "flatpak");
  e.services = arr(t, "services");
  e.user_services = arr(t, "user_services");
  e.modified_etc = arr(t, "modified_etc");
  e.firewall = arr(t, "firewall");
  e.appimage = arr(t, "appimage");
  e.new_etc = arr(t, "new_etc");
  return e;
}

bool Repo::save_extras(const std::string& host, const Extras& e) const {
  const fs::path f = host_dir(host) / "extra.toml";
  const std::string text =
      "# Written by `cachyos-setup snapshot`: what this machine has outside its groups.\n"
      "# Sort these into groups with `cachyos-setup review`. Packages listed here are\n"
      "# reinstalled and firewall rules re-added by `sync`; services and /etc files are only reported.\n\n" +
      toml_array("packages", e.packages) + toml_array("aur", e.aur) + toml_array("flatpak", e.flatpak) + "\n" +
      toml_array("services", e.services) + toml_array("user_services", e.user_services) + "\n" +
      toml_array("modified_etc", e.modified_etc) + toml_array("new_etc", e.new_etc) + "\n" +
      toml_array("firewall", e.firewall) + toml_array("appimage", e.appimage);
  if (read_file(f) == text) return false;
  if (!g_opt.dry_run) write_file(f, text);
  return true;
}

Desired compute_desired(const std::vector<const Group*>& groups, const Host& host, const Extras* extras) {
  Desired d;
  for (const Group* g : groups) {
    d.packages.insert(g->packages.begin(), g->packages.end());
    d.aur.insert(g->aur.begin(), g->aur.end());
    d.flatpak.insert(g->flatpak.begin(), g->flatpak.end());
    d.services.insert(g->services.begin(), g->services.end());
    d.user_services.insert(g->user_services.begin(), g->user_services.end());
    d.user_groups.insert(g->user_groups.begin(), g->user_groups.end());
    for (const auto& r : g->ufw)
      if (std::ranges::find(d.ufw, r) == d.ufw.end()) d.ufw.push_back(r);
    for (const auto& a : g->appimages)
      if (std::ranges::none_of(d.appimages, [&](const AppImage& x) { return x.name == a.name; }))
        d.appimages.push_back(a);
  }
  if (extras) {
    d.packages.insert(extras->packages.begin(), extras->packages.end());
    d.aur.insert(extras->aur.begin(), extras->aur.end());
    d.flatpak.insert(extras->flatpak.begin(), extras->flatpak.end());
    for (const auto& r : extras->firewall)
      if (std::ranges::find(d.ufw, r) == d.ufw.end()) d.ufw.push_back(r);
  }
  const StrSet ex = to_set(host.exclude);
  std::erase_if(d.appimages, [&](const AppImage& a) { return ex.contains(a.name); });
  d.packages = minus(d.packages, ex);
  d.aur = minus(minus(d.aur, ex), d.packages);
  d.flatpak = minus(d.flatpak, ex);
  return d;
}

// ---- repo discovery -------------------------------------------------------
fs::path find_repo(const std::optional<fs::path>& flag) {
  if (flag) {
    if (!is_repo(*flag)) throw std::runtime_error(flag->string() + " has no config/groups directory");
    return fs::weakly_canonical(*flag);
  }
  if (const char* env = std::getenv("CACHYOS_SETUP_REPO"); env && *env && is_repo(env)) return env;
  const fs::path cfg = config_dir() / "config.toml";
  if (fs::exists(cfg)) {
    const auto t = parse(cfg);
    if (auto r = t["repo"].value<std::string>(); r && is_repo(*r)) return *r;
  }
  if (auto p = search_up(fs::current_path())) return *p;
  std::error_code ec;
  if (auto exe = fs::read_symlink("/proc/self/exe", ec); !ec)
    if (auto p = search_up(exe.parent_path())) return *p;
  throw std::runtime_error(
      "cannot find the setup repo: run from inside it, pass --repo, or set CACHYOS_SETUP_REPO");
}

void remember_repo(const fs::path& root) {
  if (g_opt.dry_run) return;
  write_file(config_dir() / "config.toml", "repo = " + toml_quote(root.string()) + "\n");
}

void toml_append(const fs::path& file, const std::string& text) {
  std::string s = read_file(file).value_or("");
  if (!s.empty() && !s.ends_with("\n")) s += "\n";
  if (!g_opt.dry_run) write_file(file, s + "\n" + text);
}

// ---- text-preserving TOML array edit ---------------------------------------
bool toml_add_to_array(const fs::path& file, const std::string& key, const std::string& value) {
  std::string text = read_file(file).value_or("");
  std::vector<std::string> lines;
  {
    size_t start = 0;
    while (start < text.size()) {
      size_t nl = text.find('\n', start);
      if (nl == std::string::npos) nl = text.size();
      lines.push_back(text.substr(start, nl - start));
      start = nl + 1;
    }
  }
  auto first_quoted = [](const std::string& l) -> std::string {
    const auto a = l.find('"');
    if (a == std::string::npos) return {};
    const auto b = l.find('"', a + 1);
    return b == std::string::npos ? std::string{} : l.substr(a + 1, b - a - 1);
  };
  auto is_key_line = [&](const std::string& l) {
    const std::string t = trim(l);
    if (!t.starts_with(key)) return false;
    const std::string rest = trim(std::string_view(t).substr(key.size()));
    return rest.starts_with("=");
  };

  // Top-level region ends at the first table header.
  size_t region_end = lines.size();
  for (size_t i = 0; i < lines.size(); ++i)
    if (trim(lines[i]).starts_with("[")) {
      region_end = i;
      break;
    }

  const std::string item = "  " + toml_quote(value) + ",";
  size_t key_line = lines.size();
  for (size_t i = 0; i < region_end; ++i)
    if (is_key_line(lines[i])) {
      key_line = i;
      break;
    }

  if (key_line == lines.size()) {
    // No such key: add a new multi-line array at the end of the top-level region.
    std::vector<std::string> block = {key + " = [", item, "]"};
    size_t at = region_end;
    while (at > 0 && trim(lines[at - 1]).empty()) --at;
    if (at < region_end) {
      lines.insert(lines.begin() + static_cast<long>(at), block.begin(), block.end());
    } else {
      block.push_back("");
      lines.insert(lines.begin() + static_cast<long>(at), block.begin(), block.end());
    }
  } else {
    const std::string& kl = lines[key_line];
    const auto open = kl.find('[');
    const auto close = kl.find(']', open == std::string::npos ? 0 : open);
    if (open != std::string::npos && close != std::string::npos) {
      // Single-line array: expand into one item per line.
      std::vector<std::string> items;
      const std::string inner = kl.substr(open + 1, close - open - 1);
      size_t pos = 0;
      while ((pos = inner.find('"', pos)) != std::string::npos) {
        const auto end = inner.find('"', pos + 1);
        if (end == std::string::npos) break;
        items.push_back(inner.substr(pos + 1, end - pos - 1));
        pos = end + 1;
      }
      if (std::ranges::find(items, value) != items.end()) return false;
      items.push_back(value);
      std::ranges::sort(items);
      std::vector<std::string> block = {key + " = ["};
      for (const auto& i : items) block.push_back("  " + toml_quote(i) + ",");
      block.push_back("]");
      lines.erase(lines.begin() + static_cast<long>(key_line));
      lines.insert(lines.begin() + static_cast<long>(key_line), block.begin(), block.end());
    } else {
      size_t end = key_line + 1;
      while (end < lines.size() && !trim(lines[end]).starts_with("]")) ++end;
      if (end == lines.size()) throw std::runtime_error("unterminated array '" + key + "' in " + file.string());
      size_t insert_at = end;
      for (size_t i = key_line + 1; i < end; ++i) {
        if (!trim(lines[i]).starts_with("\"")) continue;
        const std::string existing = first_quoted(lines[i]);
        if (existing == value) return false;
        if (insert_at == end && existing > value) insert_at = i;
      }
      lines.insert(lines.begin() + static_cast<long>(insert_at), item);
    }
  }

  std::string out;
  for (const auto& l : lines) out += l + "\n";
  if (!g_opt.dry_run) write_file(file, out);
  return true;
}

}  // namespace cs
