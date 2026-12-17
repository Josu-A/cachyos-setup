// Integration tests: the real binary, run against throwaway repos with HOME and the XDG directories
// pointing into a temp dir. Only commands that need no sudo, pacman, systemctl or live system state.
// Stubs for every system tool the binary may call are first on PATH: any call is recorded and fails.
#include <doctest/doctest.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <map>

#include "helpers.hpp"

extern char** environ;

namespace {

namespace fs = std::filesystem;
using cs::Strings;

struct Result {
  int code = -1;
  std::string out;  // stdout and stderr together
  bool has(std::string_view s) const { return out.find(s) != std::string::npos; }
};

const char* const kStubs[] = {"sudo",   "pacman",      "paru", "systemctl", "snapper", "flatpak", "chezmoi",
                              "notify-send", "ufw", "gh",   "curl",      "usermod", "git",     "pkexec"};

class Cli {
 public:
  test::TempDir tmp;
  fs::path home = tmp / "home";
  fs::path repo = tmp / "repo";
  fs::path stubs = tmp / "stubs";
  fs::path stub_log = tmp / "stub-calls.log";
  fs::path binary = CS_BINARY;
  std::map<std::string, std::string> extra_env;

  Cli() {
    fs::create_directories(home);
    fs::create_directories(stubs);
    for (const char* s : kStubs) {
      const fs::path p = stubs / s;
      test::write(p, "#!/bin/sh\necho \"$(basename \"$0\") $*\" >> '" + stub_log.string() + "'\nexit 97\n");
      fs::permissions(p, fs::perms::owner_all);
    }
  }

  // Runs the binary; stdin is /dev/null so it is never interactive.
  Result run(const Strings& args, const fs::path& cwd = {}) {
    Strings env = {"HOME=" + home.string(),
                   "XDG_CONFIG_HOME=" + (home / ".config").string(),
                   "XDG_STATE_HOME=" + (home / ".local/state").string(),
                   "XDG_DATA_HOME=" + (home / ".local/share").string(),
                   "XDG_CACHE_HOME=" + (home / ".cache").string(),
                   "PATH=" + stubs.string() + ":/usr/local/bin:/usr/bin:/bin",
                   "USER=tester",
                   "LANG=C",
                   "NO_COLOR=1",
                   "TMPDIR=" + tmp.path().string()};
    for (const auto& [k, v] : extra_env) env.push_back(k + "=" + v);

    Strings argv = {binary.string()};
    argv.insert(argv.end(), args.begin(), args.end());
    std::vector<char*> cargv, cenv;
    for (auto& a : argv) cargv.push_back(a.data());
    cargv.push_back(nullptr);
    for (auto& e : env) cenv.push_back(e.data());
    cenv.push_back(nullptr);

    int fds[2];
    REQUIRE(pipe(fds) == 0);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    posix_spawn_file_actions_addclose(&fa, fds[1]);
    const std::string dir = (cwd.empty() ? tmp.path() : cwd).string();
    posix_spawn_file_actions_addchdir_np(&fa, dir.c_str());
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, cargv[0], &fa, nullptr, cargv.data(), cenv.data());
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    REQUIRE(rc == 0);
    Result r;
    char buf[4096];
    for (ssize_t n; (n = read(fds[0], buf, sizeof buf)) > 0;) r.out.append(buf, static_cast<size_t>(n));
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    r.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    INFO("cachyos-setup " << cs::join(args) << "\n" << r.out);
    CHECK_MESSAGE(!fs::exists(stub_log), "a system tool was called: " << test::read(stub_log));
    return r;
  }

  // The host name the binary records machines under.
  std::string host() {
    const Result r = run({"detect"});
    REQUIRE(r.code == 0);
    for (const auto& l : cs::split_lines(r.out))
      if (l.starts_with("hostname")) return cs::trim(l.substr(8));
    FAIL("no hostname in `detect` output");
    return {};
  }
  std::string chassis() {
    for (const auto& l : cs::split_lines(run({"detect"}).out))
      if (l.starts_with("chassis")) return cs::trim(l.substr(7));
    return {};
  }

  // A small repo: core is required; others have various orders and detection rules.
  void make_repo(const fs::path& root) {
    auto g = [&](const std::string& n, std::string_view text) {
      test::write(root / "config/groups" / (n + ".toml"), text);
    };
    g("core", "description = \"Base system\"\nrequired = true\norder = 0\npackages = [\"base\", \"git\"]\n");
    g("media", "description = \"Media apps\"\norder = 30\npackages = [\"vlc\"]\nflatpak = [\"org.one\"]\n"
               "[detect]\ndefault = true\n");
    g("dev", "description = \"Programming\"\norder = 30\npackages = [\"docker\"]\naur = [\"clion\"]\n"
             "[[appimage]]\nname = \"tool\"\nurl = \"https://example.com/tool.AppImage\"\n");
    g("gaming", "description = \"Games\"\norder = 40\npackages = [\"steam\"]\n"
                "[detect]\nchassis = [\"desktop\", \"laptop\", \"other\"]\n");
    g("never", "description = \"Never auto\"\norder = 90\n[detect]\ngpu_vendor = [\"no-such-vendor\"]\n");
    test::write(root / "config/ignore.toml", "packages = []\n");
  }
  void make_repo() { make_repo(repo); }

  fs::path host_toml() { return repo / "config/hosts" / host() / "host.toml"; }
  void write_host(std::string_view text) { test::write(host_toml(), text); }
  toml::table host_table() { return test::parse_toml(test::read(host_toml())); }
  Strings host_list(std::string_view key) { return test::array_of(host_table(), key); }
};

}  // namespace

TEST_SUITE("cli") {

TEST_CASE("--version prints the project version") {
  Cli c;
  const Result r = c.run({"--version"});
  CHECK(r.code == 0);
  CHECK(cs::trim(r.out) == CS_VERSION);
}

TEST_CASE("--help lists every subcommand") {
  Cli c;
  const Result r = c.run({"--help"});
  CHECK(r.code == 0);
  for (const char* s : {"install", "sync", "snapshot", "review", "status", "groups", "add-group", "remove-group",
                        "detect", "self-install", "--dry-run", "--yes", "--repo"})
    CHECK_MESSAGE(r.has(s), s);
}

TEST_CASE("a subcommand is required - and unknown ones are rejected") {
  Cli c;
  CHECK(c.run({}).code != 0);
  CHECK(c.run({"frobnicate"}).code != 0);
  CHECK(c.run({"add-group"}).code != 0);  // needs a group name
}

TEST_CASE("detect prints the hardware facts without needing a repo") {
  Cli c;
  const Result r = c.run({"detect"});
  CHECK(r.code == 0);
  for (const char* k : {"chassis ", "board ", "gpu vendors ", "discrete gpu ", "hostname "}) CHECK_MESSAGE(r.has(k), k);
  const std::string ch = c.chassis();
  CHECK((ch == "desktop" || ch == "laptop" || ch == "other"));
  CHECK_FALSE(c.host().empty());
}

TEST_CASE("groups lists every group in install order with counts - marks and detection notes") {
  Cli c;
  c.make_repo();
  Result r = c.run({"--repo", c.repo.string(), "groups"});
  REQUIRE(r.code == 0);
  const Strings lines = cs::split_lines(r.out);
  REQUIRE(lines.size() == 5);
  // order: core (0), dev and media (30, by name), gaming (40), never (90)
  CHECK(lines[0].starts_with("core "));
  CHECK(lines[1].starts_with("dev "));
  CHECK(lines[2].starts_with("media "));
  CHECK(lines[3].starts_with("gaming "));
  CHECK(lines[4].starts_with("never "));
  CHECK(lines[0].find("   2 pkgs  required  Base system") != std::string::npos);
  CHECK(lines[1].find("   3 pkgs") != std::string::npos);  // package + AUR + AppImage
  CHECK(lines[2].find("   2 pkgs") != std::string::npos);  // package + Flatpak
  CHECK(lines[3].ends_with("Games  [" + c.chassis() + "]"));
  CHECK(lines[4].ends_with("[no no-such-vendor GPU]"));
  CHECK_FALSE(r.has("selected"));  // this host has no config yet

  c.write_host("groups = [\"core\", \"gaming\"]\nexclude = []\n");
  r = c.run({"--repo", c.repo.string(), "groups"});
  REQUIRE(r.code == 0);
  const Strings again = cs::split_lines(r.out);
  REQUIRE(again.size() == 5);
  CHECK(again[3].find("selected") != std::string::npos);
  CHECK(again[2].find("selected") == std::string::npos);
  CHECK(again[0].find("required") != std::string::npos);
}

TEST_CASE("add-group adds groups to this host's host.toml - keeping exclude and keep") {
  Cli c;
  c.make_repo();
  c.write_host("groups = [\"core\"]\nexclude = [\"vlc\"]\nkeep = [\"htop\"]\n");
  const Result r = c.run({"--repo", c.repo.string(), "add-group", "media", "dev"});
  CHECK(r.code == 0);
  CHECK(r.has("groups: core, dev, media"));
  CHECK(r.has("sync"));
  CHECK(c.host_list("groups") == Strings{"core", "dev", "media"});
  CHECK(c.host_list("exclude") == Strings{"vlc"});
  CHECK(c.host_list("keep") == Strings{"htop"});

  // adding again changes nothing
  const std::string before = test::read(c.host_toml());
  CHECK(c.run({"--repo", c.repo.string(), "add-group", "dev"}).code == 0);
  CHECK(test::read(c.host_toml()) == before);

  // nothing was written to HOME
  CHECK_FALSE(fs::exists(c.home / ".config/cachyos-setup"));
  CHECK_FALSE(fs::exists(c.home / ".local"));
}

TEST_CASE("remove-group removes a group and mentions that sync offers to uninstall") {
  Cli c;
  c.make_repo();
  c.write_host("groups = [\"core\", \"dev\", \"gaming\"]\nexclude = []\n");
  const Result r = c.run({"--repo", c.repo.string(), "remove-group", "dev"});
  CHECK(r.code == 0);
  CHECK(r.has("offers to remove"));
  CHECK(c.host_list("groups") == Strings{"core", "gaming"});
}

TEST_CASE("required and unknown groups are refused without touching host.toml") {
  Cli c;
  c.make_repo();
  c.write_host("groups = [\"core\", \"dev\"]\nexclude = []\n");
  const std::string before = test::read(c.host_toml());

  Result r = c.run({"--repo", c.repo.string(), "remove-group", "core"});
  CHECK(r.code == 1);
  CHECK(r.has("core is required"));

  r = c.run({"--repo", c.repo.string(), "add-group", "media", "nope"});
  CHECK(r.code == 1);
  CHECK(r.has("unknown group: nope"));

  r = c.run({"--repo", c.repo.string(), "remove-group", "nope"});
  CHECK(r.code == 1);
  CHECK(test::read(c.host_toml()) == before);
}

TEST_CASE("add-group needs this host to be set up first") {
  Cli c;
  c.make_repo();
  const Result r = c.run({"--repo", c.repo.string(), "add-group", "dev"});
  CHECK(r.code == 1);
  CHECK(r.has("no config for host '" + c.host() + "'"));
  CHECK(r.has("install"));
  CHECK_FALSE(fs::exists(c.repo / "config/hosts"));
}

TEST_CASE("--dry-run changes nothing - before or after the subcommand") {
  Cli c;
  c.make_repo();
  c.write_host("groups = [\"core\"]\nexclude = []\n");
  const std::string before = test::read(c.host_toml());
  for (const Strings& args : {Strings{"--repo", c.repo.string(), "-n", "add-group", "dev"},
                             Strings{"--repo", c.repo.string(), "add-group", "dev", "--dry-run"},
                             Strings{"--repo", c.repo.string(), "add-group", "dev", "-n", "-y"},
                             Strings{"--dry-run", "--repo", c.repo.string(), "remove-group", "core"}}) {
    CAPTURE(cs::join(args));
    c.run(args);
    CHECK(test::read(c.host_toml()) == before);
  }
  CHECK(c.run({"--repo", c.repo.string(), "add-group", "dev", "-n"}).code == 0);
}

TEST_CASE("--repo must point at a setup repo") {
  Cli c;
  fs::create_directories(c.tmp / "empty");
  const Result r = c.run({"--repo", (c.tmp / "empty").string(), "groups"});
  CHECK(r.code == 1);
  CHECK(r.has("has no config/groups directory"));
}

TEST_CASE("repo discovery: $CACHYOS_SETUP_REPO - config.toml - the current directory - --repo wins") {
  Cli c;
  const fs::path a = c.tmp / "a", b = c.tmp / "b", d = c.tmp / "d";
  c.make_repo(a);
  c.make_repo(b);
  c.make_repo(d);
  // tell the repos apart by a group only each one has
  test::write(a / "config/groups/only-a.toml", "");
  test::write(b / "config/groups/only-b.toml", "");
  test::write(d / "config/groups/only-d.toml", "");
  fs::create_directories(d / "config/hosts/deep");

  // from inside a repo (any subdirectory)
  Result r = c.run({"groups"}, d / "config/hosts/deep");
  CHECK(r.code == 0);
  CHECK(r.has("only-d"));

  // config.toml beats the current directory
  test::write(c.home / ".config/cachyos-setup/config.toml", "repo = " + cs::toml_quote(b.string()) + "\n");
  r = c.run({"groups"}, d);
  CHECK(r.has("only-b"));

  // the environment beats config.toml
  c.extra_env["CACHYOS_SETUP_REPO"] = a.string();
  r = c.run({"groups"}, d);
  CHECK(r.has("only-a"));

  // --repo beats everything
  r = c.run({"--repo", d.string(), "groups"}, c.tmp.path());
  CHECK(r.has("only-d"));
  CHECK_FALSE(r.has("only-a"));
}

TEST_CASE("without any repo to find - it says how to point at one") {
  Cli c;
  // A copy of the binary outside the source tree, so it can't find the repo next to itself either.
  fs::create_directories(c.tmp / "bin");
  fs::copy_file(c.binary, c.tmp / "bin/cachyos-setup");
  fs::permissions(c.tmp / "bin/cachyos-setup", fs::perms::owner_all);
  c.binary = c.tmp / "bin/cachyos-setup";
  fs::create_directories(c.tmp / "elsewhere");
  const Result r = c.run({"groups"}, c.tmp / "elsewhere");
  CHECK(r.code == 1);
  CHECK(r.has("cannot find the setup repo"));
  CHECK(r.has("--repo"));
}

TEST_CASE("a broken group file is reported with its path and position") {
  Cli c;
  c.make_repo();
  test::write(c.repo / "config/groups/broken.toml", "description = \"x\"\npackages = [\"a\" \"b\"]\n");
  const Result r = c.run({"--repo", c.repo.string(), "groups"});
  CHECK(r.code == 1);
  CHECK(r.has((c.repo / "config/groups/broken.toml").string() + ":2:"));
}

TEST_CASE("self-install --dry-run only prints what it would do") {
  Cli c;
  c.make_repo();
  const Result r = c.run({"--repo", c.repo.string(), "--dry-run", "self-install"});
  CHECK(r.code == 0);
  CHECK(r.has("$ systemctl --user daemon-reload"));
  CHECK(r.has("$ systemctl --user enable --now cachyos-setup-snapshot.path cachyos-setup-weekly.timer"));
  CHECK_FALSE(fs::exists(c.home / ".local/bin"));
  CHECK_FALSE(fs::exists(c.home / ".config/systemd"));
  CHECK_FALSE(fs::exists(c.home / ".config/cachyos-setup/config.toml"));
}

}  // TEST_SUITE
