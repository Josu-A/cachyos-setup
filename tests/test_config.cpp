#include <doctest/doctest.h>

#include <algorithm>

#include "config.hpp"
#include "helpers.hpp"

using namespace cs;

namespace {

// A minimal repo: config/groups/*.toml plus optional ignore.toml.
struct RepoFixture {
  test::TempDir tmp;
  fs::path root = tmp.path();
  void group(const std::string& name, std::string_view text) {
    test::write(root / "config" / "groups" / (name + ".toml"), text);
  }
};

const Group& G(const Repo& r, const char* name) { return r.groups.at(name); }

Strings names(const std::vector<const Group*>& gs) {
  Strings out;
  for (const auto* g : gs) out.push_back(g->name);
  return out;
}

}  // namespace

TEST_SUITE("config") {

TEST_CASE("Repo::load reads every field of a group file") {
  RepoFixture f;
  f.group("dev", R"(
description = "Programming"
order = 30
required = false
packages = ["docker", "postgresql"]
aur = ["clion"]
flatpak = ["com.example.App"]
services = ["postgresql.service"]
user_services = ["docker.socket"]
user_groups = ["libvirt"]
ufw = ["default deny incoming", "allow 53317/tcp comment 'LocalSend'"]

[[appimage]]
name = "antra"
github = "anandprtp/Antra"
asset = "Antra-Linux.AppImage"
match = "antra*"
args = "--flag"

[[pre]]
name = "add a repo"
root = true
run = "echo pre"

[[setup]]
name = "initialise the PostgreSQL cluster"
root = true
unless = "sudo test -d /var/lib/postgres/data/base"
run = "sudo -iu postgres initdb -D /var/lib/postgres/data"

[detect]
gpu_vendor = ["amd", "nvidia"]
discrete_gpu = true
chassis = ["desktop"]
board = "B650M-A"
default = true
)");
  const Repo r = Repo::load(f.root);
  REQUIRE(r.groups.size() == 1);
  const Group& g = G(r, "dev");
  CHECK(g.name == "dev");  // from the file name
  CHECK(g.file == f.root / "config/groups/dev.toml");
  CHECK(g.description == "Programming");
  CHECK(g.order == 30);
  CHECK_FALSE(g.required);
  CHECK(g.packages == Strings{"docker", "postgresql"});
  CHECK(g.aur == Strings{"clion"});
  CHECK(g.flatpak == Strings{"com.example.App"});
  CHECK(g.services == Strings{"postgresql.service"});
  CHECK(g.user_services == Strings{"docker.socket"});
  CHECK(g.user_groups == Strings{"libvirt"});
  CHECK(g.ufw == Strings{"default deny incoming", "allow 53317/tcp comment 'LocalSend'"});
  REQUIRE(g.appimages.size() == 1);
  const AppImage& a = g.appimages[0];
  CHECK(a.name == "antra");
  CHECK(a.title == "antra");  // defaults to the name
  CHECK(a.github == "anandprtp/Antra");
  CHECK(a.asset == "Antra-Linux.AppImage");
  CHECK(a.pattern() == "antra*");
  CHECK(a.args == "--flag");
  REQUIRE(g.pre.size() == 1);
  CHECK(g.pre[0].name == "add a repo");
  CHECK(g.pre[0].root);
  CHECK(g.pre[0].unless.empty());
  REQUIRE(g.setup.size() == 1);
  CHECK(g.setup[0].unless == "sudo test -d /var/lib/postgres/data/base");
  CHECK(g.setup[0].run == "sudo -iu postgres initdb -D /var/lib/postgres/data");
  CHECK(g.detect.gpu_vendor == Strings{"amd", "nvidia"});
  CHECK(g.detect.discrete_gpu == true);
  CHECK(g.detect.chassis == Strings{"desktop"});
  CHECK(g.detect.board == "B650M-A");
  CHECK(g.detect.fallback == true);
  CHECK(g.detect.has_conditions());
  CHECK(g.package_count() == 2 + 1 + 1 + 1);  // packages + aur + flatpak + appimages
}

TEST_CASE("Repo::load applies defaults and skips non-TOML files and nameless AppImages") {
  RepoFixture f;
  f.group("bare", "");
  f.group("steps", R"(
[[appimage]]
url = "https://example.com/x.AppImage"
[[appimage]]
name = "tool"
title = "The Tool"
[[setup]]
run = "echo this is a rather long command line that will be cut short"
)");
  test::write(f.root / "config/groups/README.md", "not a group");
  test::write(f.root / "config/groups/notes.toml.bak", "garbage = [");
  const Repo r = Repo::load(f.root);
  CHECK(r.groups.size() == 2);
  const Group& b = G(r, "bare");
  CHECK(b.order == 50);
  CHECK_FALSE(b.required);
  CHECK(b.description.empty());
  CHECK_FALSE(b.detect.has_conditions());
  CHECK_FALSE(b.detect.fallback.has_value());
  const Group& s = G(r, "steps");
  REQUIRE(s.appimages.size() == 1);  // the one without a name is dropped
  CHECK(s.appimages[0].title == "The Tool");
  CHECK(s.appimages[0].pattern() == "tool*");  // default match is <name>*
  REQUIRE(s.setup.size() == 1);
  CHECK(s.setup[0].name == s.setup[0].run.substr(0, 40));  // named after the start of `run`
  CHECK_FALSE(s.setup[0].root);
}

TEST_CASE("Repo::load reads ignore.toml") {
  RepoFixture f;
  f.group("core", "required = true");
  test::write(f.root / "config/ignore.toml", R"(
packages = ["linux-firmware*", "*-ucode"]
services = ["systemd-*"]
etc = ["/etc/passwd"]
firewall = ["route allow in on virbr0 out on * from 192.168.122.0/24 to any"]
)");
  const Repo r = Repo::load(f.root);
  CHECK(r.ignore.packages == Strings{"linux-firmware*", "*-ucode"});
  CHECK(r.ignore.services == Strings{"systemd-*"});
  CHECK(r.ignore.etc == Strings{"/etc/passwd"});
  CHECK(r.ignore.firewall.size() == 1);
}

TEST_CASE("a TOML syntax error names the file - line and column") {
  RepoFixture f;
  f.group("broken", "description = \"ok\"\npackages = [\"a\" \"b\"]\n");
  try {
    (void)Repo::load(f.root);
    FAIL("expected a parse error");
  } catch (const std::runtime_error& e) {
    const std::string what = e.what();
    INFO(what);
    CHECK(what.starts_with((f.root / "config/groups/broken.toml").string() + ":2:"));
  }
}

TEST_CASE("resolve: named groups plus required ones - sorted by order then name - unknown names ignored") {
  RepoFixture f;
  f.group("core", "required = true\norder = 0");
  f.group("zeta", "order = 10");
  f.group("alpha", "order = 10");
  f.group("gaming", "");  // order 50
  f.group("unused", "order = 1");
  const Repo r = Repo::load(f.root);
  CHECK(names(r.resolve({"gaming", "zeta", "alpha", "nope"})) == Strings{"core", "alpha", "zeta", "gaming"});
  CHECK(names(r.resolve({})) == Strings{"core"});
  CHECK(names(r.resolve({"core", "core"})) == Strings{"core"});
}

TEST_CASE("host.toml: missing host - round trip - sorting and keep") {
  RepoFixture f;
  f.group("core", "required = true");
  const Repo r = Repo::load(f.root);
  CHECK_FALSE(r.load_host("pc").has_value());

  r.save_host("pc", Host{{"zeta", "core", "alpha"}, {"vlc", "gimp"}, {}});
  const std::string text = test::read(f.root / "config/hosts/pc/host.toml");
  CHECK(text.find("keep") == std::string::npos);  // no keep list unless something is kept
  auto h = r.load_host("pc");
  REQUIRE(h);
  CHECK(h->groups == Strings{"alpha", "core", "zeta"});
  CHECK(h->exclude == Strings{"gimp", "vlc"});
  CHECK(h->keep.empty());

  r.save_host("pc", Host{{"core"}, {}, {"steam", "allow in from any to any port 22", "steam"}});
  h = r.load_host("pc");
  REQUIRE(h);
  CHECK(h->exclude.empty());
  CHECK(h->keep == Strings{"allow in from any to any port 22", "steam"});  // sorted, duplicates removed
}

TEST_CASE("save_host writes nothing in dry-run mode") {
  test::OptGuard g;
  RepoFixture f;
  f.group("core", "");
  const Repo r = Repo::load(f.root);
  g_opt.dry_run = true;
  r.save_host("pc", Host{{"core"}, {}, {}});
  CHECK_FALSE(fs::exists(f.root / "config/hosts/pc/host.toml"));
}

TEST_CASE("extra.toml: round trip - and save_extras reports whether anything changed") {
  RepoFixture f;
  f.group("core", "");
  const Repo r = Repo::load(f.root);
  CHECK(r.load_extras("pc").empty());

  Extras e;
  e.packages = {"htop"};
  e.aur = {"yay-bin"};
  e.flatpak = {"org.app.One"};
  e.services = {"sshd.service"};
  e.user_services = {"foo.timer"};
  e.modified_etc = {"/etc/pacman.conf"};
  e.new_etc = {"/etc/systemd/system/x.service"};
  e.firewall = {"allow in proto tcp from any to any port 22 comment 'it''s ssh'"};
  e.appimage = {"Tool-1.0.AppImage"};
  CHECK(r.save_extras("pc", e));
  CHECK_FALSE(r.save_extras("pc", e));  // unchanged

  const Extras back = r.load_extras("pc");
  CHECK(back.packages == e.packages);
  CHECK(back.aur == e.aur);
  CHECK(back.flatpak == e.flatpak);
  CHECK(back.services == e.services);
  CHECK(back.user_services == e.user_services);
  CHECK(back.modified_etc == e.modified_etc);
  CHECK(back.new_etc == e.new_etc);
  CHECK(back.firewall == e.firewall);
  CHECK(back.appimage == e.appimage);
  CHECK_FALSE(back.empty());

  e.packages.push_back("btop");
  CHECK(r.save_extras("pc", e));
  CHECK(r.load_extras("pc").packages == Strings{"htop", "btop"});
}

TEST_CASE("save_extras in dry-run mode reports a change but writes nothing") {
  test::OptGuard g;
  RepoFixture f;
  f.group("core", "");
  const Repo r = Repo::load(f.root);
  g_opt.dry_run = true;
  Extras e;
  e.packages = {"htop"};
  CHECK(r.save_extras("pc", e));
  CHECK_FALSE(fs::exists(f.root / "config/hosts/pc/extra.toml"));
}

TEST_CASE("compute_desired combines groups - extras and exclusions") {
  RepoFixture f;
  f.group("core", R"(
required = true
order = 0
packages = ["base", "git", "vlc"]
aur = ["paru-bin", "git"]
flatpak = ["org.one"]
services = ["sshd.service"]
user_services = ["a.service"]
user_groups = ["wheel"]
ufw = ["default deny incoming", "allow 22/tcp"]
[[appimage]]
name = "tool"
url = "https://example.com/tool.AppImage"
)");
  f.group("media", R"(
order = 20
packages = ["vlc", "gimp"]
aur = ["spotify"]
flatpak = ["org.two"]
services = ["sshd.service", "cups.service"]
user_groups = ["audio"]
ufw = ["allow 22/tcp", "allow 8080/tcp"]
[[appimage]]
name = "tool"
url = "https://example.com/other.AppImage"
[[appimage]]
name = "editor"
url = "https://example.com/editor.AppImage"
)");
  const Repo r = Repo::load(f.root);
  const Host h{{"media"}, {"gimp", "spotify", "org.two", "editor", "htop"}, {}};

  SUBCASE("without extras") {
    const Desired d = compute_desired(r.resolve(h.groups), h, nullptr);
    CHECK(d.packages == StrSet{"base", "git", "vlc"});       // gimp excluded
    CHECK(d.aur == StrSet{"paru-bin"});                       // spotify excluded; git is a repo package
    CHECK(d.flatpak == StrSet{"org.one"});                    // org.two excluded
    CHECK(d.services == StrSet{"cups.service", "sshd.service"});
    CHECK(d.user_services == StrSet{"a.service"});
    CHECK(d.user_groups == StrSet{"audio", "wheel"});
    CHECK(d.ufw == Strings{"default deny incoming", "allow 22/tcp", "allow 8080/tcp"});  // group order, no dups
    REQUIRE(d.appimages.size() == 1);  // editor excluded; tool once, from the first group
    CHECK(d.appimages[0].name == "tool");
    CHECK(d.appimages[0].url == "https://example.com/tool.AppImage");
  }

  SUBCASE("with extras: packages and firewall rules are added, services are only reported") {
    Extras e;
    e.packages = {"htop", "btop"};
    e.aur = {"yay-bin", "base"};
    e.flatpak = {"org.three"};
    e.services = {"extra.service"};
    e.user_services = {"extra-user.service"};
    e.firewall = {"allow 8080/tcp", "allow 9090/tcp"};
    const Desired d = compute_desired(r.resolve(h.groups), h, &e);
    CHECK(d.packages == StrSet{"base", "btop", "git", "vlc"});  // htop is excluded
    CHECK(d.aur == StrSet{"paru-bin", "yay-bin"});              // base already a repo package
    CHECK(d.flatpak == StrSet{"org.one", "org.three"});
    CHECK_FALSE(d.services.contains("extra.service"));
    CHECK_FALSE(d.user_services.contains("extra-user.service"));
    CHECK(d.ufw == Strings{"default deny incoming", "allow 22/tcp", "allow 8080/tcp", "allow 9090/tcp"});
  }
}

TEST_CASE("State is saved to and loaded from XDG_STATE_HOME") {
  test::OptGuard g;
  test::TempDir tmp;
  test::EnvGuard s("XDG_STATE_HOME", (tmp / "state").string());
  CHECK(State::load().applied.empty());

  State st;
  st.applied = {"vlc", "git"};
  st.done_steps = {"core/enable chaotic", "dev/init db"};
  st.save();
  CHECK(fs::exists(tmp / "state/cachyos-setup/state.toml"));
  const State back = State::load();
  CHECK(back.applied == st.applied);
  CHECK(back.done_steps == st.done_steps);

  g_opt.dry_run = true;
  State other;
  other.save();  // dry run: unchanged
  CHECK(State::load().applied == st.applied);
}

TEST_CASE("find_repo: --repo - then $CACHYOS_SETUP_REPO - then config.toml - then the current directory") {
  test::OptGuard g;
  test::TempDir tmp;
  for (const auto* n : {"flag", "env", "cfg", "cwd"}) fs::create_directories(tmp / n / "config/groups");
  fs::create_directories(tmp / "cwd/sub/dir");
  fs::create_directories(tmp / "notrepo");
  test::EnvGuard xdg("XDG_CONFIG_HOME", (tmp / "xdg").string());
  test::EnvGuard env("CACHYOS_SETUP_REPO", std::nullopt);
  const fs::path old_cwd = fs::current_path();
  struct Restore {
    fs::path p;
    ~Restore() { fs::current_path(p); }
  } restore{old_cwd};
  fs::current_path(tmp / "cwd/sub/dir");

  CHECK(find_repo(std::nullopt) == tmp / "cwd");  // searched upwards from the current directory

  remember_repo(tmp / "cfg");
  CHECK(test::parse_toml(test::read(tmp / "xdg/cachyos-setup/config.toml"))["repo"].value<std::string>() ==
        (tmp / "cfg").string());
  CHECK(find_repo(std::nullopt) == tmp / "cfg");

  {
    test::EnvGuard e("CACHYOS_SETUP_REPO", (tmp / "env").string());
    CHECK(find_repo(std::nullopt) == tmp / "env");
    CHECK(find_repo(tmp / "flag") == tmp / "flag");
  }
  {
    test::EnvGuard e("CACHYOS_SETUP_REPO", (tmp / "notrepo").string());  // not a repo: skipped
    CHECK(find_repo(std::nullopt) == tmp / "cfg");
  }
  CHECK_THROWS_WITH_AS(find_repo(tmp / "notrepo"), doctest::Contains("has no config/groups directory"),
                       std::runtime_error);
}

TEST_CASE("remember_repo writes nothing in dry-run mode") {
  test::OptGuard g;
  test::TempDir tmp;
  test::EnvGuard xdg("XDG_CONFIG_HOME", (tmp / "xdg").string());
  g_opt.dry_run = true;
  remember_repo(tmp.path());
  CHECK_FALSE(fs::exists(tmp / "xdg/cachyos-setup/config.toml"));
}

TEST_CASE("toml_append adds a blank-line separated block at the end") {
  test::OptGuard g;
  test::TempDir tmp;
  const auto f = tmp / "g.toml";
  test::write(f, "packages = [\"a\"]");  // no final newline
  toml_append(f, "[[appimage]]\nname = \"x\"\n");
  CHECK(test::read(f) == "packages = [\"a\"]\n\n[[appimage]]\nname = \"x\"\n");
  const auto t = test::parse_toml(test::read(f));
  CHECK(t["appimage"][0]["name"].value<std::string>() == "x");

  g_opt.dry_run = true;
  toml_append(f, "[[appimage]]\nname = \"y\"\n");
  CHECK(test::read(f).find("\"y\"") == std::string::npos);
}

TEST_CASE("the repo's own config loads") {
  const Repo r = Repo::load(CS_SOURCE_DIR);
  CHECK_FALSE(r.groups.empty());
  CHECK(std::ranges::any_of(r.groups, [](const auto& kv) { return kv.second.required; }));
}

}  // TEST_SUITE
