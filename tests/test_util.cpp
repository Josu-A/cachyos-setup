#include <doctest/doctest.h>

#include "helpers.hpp"
#include "util.hpp"

using namespace cs;

TEST_SUITE("util") {

TEST_CASE("join puts the separator only between items") {
  CHECK(join({}) == "");
  CHECK(join({"a"}) == "a");
  CHECK(join({"a", "b", "c"}) == "a b c");
  CHECK(join({"a", "b"}, ", ") == "a, b");
}

TEST_CASE("split_lines drops empty lines and handles a missing final newline") {
  CHECK(split_lines("") == Strings{});
  CHECK(split_lines("a\nb\n") == Strings{"a", "b"});
  CHECK(split_lines("a\n\n\nb") == Strings{"a", "b"});
  CHECK(split_lines("\n") == Strings{});
}

TEST_CASE("split_ws splits on any whitespace run") {
  CHECK(split_ws("  a \t b\nc  ") == Strings{"a", "b", "c"});
  CHECK(split_ws("   ") == Strings{});
}

TEST_CASE("trim removes surrounding spaces - tabs and newlines only") {
  CHECK(trim("  a b \t\r\n") == "a b");
  CHECK(trim("") == "");
  CHECK(trim(" \n\t ") == "");
  CHECK(trim("x") == "x");
}

TEST_CASE("glob_any matches shell globs") {
  const Strings pats = {"linux-firmware*", "*-ucode", "grub"};
  CHECK(glob_any(pats, "linux-firmware-amdgpu"));
  CHECK(glob_any(pats, "amd-ucode"));
  CHECK(glob_any(pats, "grub"));
  CHECK_FALSE(glob_any(pats, "grub-btrfs"));
  CHECK_FALSE(glob_any({}, "anything"));
  // `*` crosses slashes: ignore.toml uses patterns like /etc/glusterfs/*
  CHECK(glob_any({"/etc/glusterfs/*"}, "/etc/glusterfs/sub/dir/file"));
}

TEST_CASE("set helpers") {
  const StrSet a = {"a", "b", "c"}, b = {"b", "d"};
  CHECK(minus(a, b) == StrSet{"a", "c"});
  CHECK(unite(a, b) == StrSet{"a", "b", "c", "d"});
  CHECK(to_set({"b", "a", "b"}) == StrSet{"a", "b"});
  CHECK(to_vec({"b", "a"}) == Strings{"a", "b"});
}

TEST_CASE("toml_quote escapes quotes and backslashes so toml++ reads the value back") {
  CHECK(toml_quote("abc") == "\"abc\"");
  for (const std::string v : {"plain", "allow 22/tcp comment 'ssh'", R"(a "quoted" word)", R"(back\slash)", ""}) {
    CAPTURE(v);
    const auto t = test::parse_toml("k = " + toml_quote(v) + "\n");
    CHECK(t["k"].value<std::string>() == v);
  }
}

TEST_CASE("toml_quote escapes control characters, which TOML forbids raw in a string") {
  CHECK(toml_quote("a\nb") == "\"a\\nb\"");
  CHECK(toml_quote("\x01") == "\"\\u0001\"");
  for (const std::string& v : Strings{"new\nline", "cr\rlf", "tab\there", "bell\x07", "del\x7f"}) {
    CAPTURE(v);
    const auto t = test::parse_toml("k = " + toml_quote(v) + "\n");
    CHECK(t["k"].value<std::string>() == v);
  }
}

TEST_CASE("toml_array writes one item per line - or [] when empty") {
  CHECK(toml_array("k", {}) == "k = []\n");
  CHECK(toml_array("k", {"a", "b"}) == "k = [\n  \"a\",\n  \"b\",\n]\n");
  const auto t = test::parse_toml(toml_array("k", {"x\"y", "z"}));
  CHECK(test::array_of(t, "k") == Strings{"x\"y", "z"});
}

TEST_CASE("read_file / write_file") {
  test::TempDir tmp;
  CHECK_FALSE(read_file(tmp / "missing").has_value());

  const auto f = tmp / "a" / "b" / "file.txt";
  write_file(f, "hello\n");  // creates parent directories
  CHECK(read_file(f) == "hello\n");
  write_file(f, "replaced");
  CHECK(read_file(f) == "replaced");
  CHECK_FALSE(fs::exists(f.string() + ".tmp"));  // written through a temp file that is renamed away

  write_file(tmp / "empty", "");
  CHECK(read_file(tmp / "empty") == "");
}

TEST_CASE("config_dir and state_dir follow XDG - falling back to HOME") {
  test::EnvGuard home("HOME", "/home/someone");
  {
    test::EnvGuard c("XDG_CONFIG_HOME", std::nullopt);
    test::EnvGuard s("XDG_STATE_HOME", std::nullopt);
    CHECK(cs::home() == fs::path("/home/someone"));
    CHECK(config_dir() == fs::path("/home/someone/.config/cachyos-setup"));
    CHECK(state_dir() == fs::path("/home/someone/.local/state/cachyos-setup"));
  }
  {
    test::EnvGuard c("XDG_CONFIG_HOME", "/x/config");
    test::EnvGuard s("XDG_STATE_HOME", "/x/state");
    CHECK(config_dir() == fs::path("/x/config/cachyos-setup"));
    CHECK(state_dir() == fs::path("/x/state/cachyos-setup"));
  }
  {
    test::EnvGuard c("XDG_CONFIG_HOME", "");  // empty means unset
    CHECK(config_dir() == fs::path("/home/someone/.config/cachyos-setup"));
  }
}

TEST_CASE("confirm returns true with --yes without asking") {
  test::OptGuard g;
  g_opt.yes = true;
  CHECK(confirm("Remove them?", false));
}

TEST_CASE("run only prints in dry-run mode - capture runs and collects stdout") {
  test::OptGuard g;
  test::TempDir tmp;
  const auto marker = tmp / "ran";
  g_opt.dry_run = true;
  CHECK(run({"touch", marker.string()}) == 0);
  CHECK_FALSE(fs::exists(marker));
  CHECK(run_script("touch " + marker.string(), false) == 0);
  CHECK_FALSE(fs::exists(marker));

  // capture and check_script are read-only and ignore dry-run
  const auto c = capture({"sh", "-c", "echo out; echo err >&2; exit 3"});
  CHECK(c.code == 3);
  CHECK(c.out == "out\n");
  CHECK(check_script("true", false));
  CHECK_FALSE(check_script("false", false));
  CHECK(capture({"/nonexistent/program"}).code == 127);

  g_opt.dry_run = false;
  CHECK(run({"sh", "-c", "exit 4"}) == 4);
  CHECK(run_script("touch " + marker.string(), false) == 0);
  CHECK(fs::exists(marker));
}

TEST_CASE("capture runs commands in the C locale so their output can be parsed") {
  test::EnvGuard lc("LC_ALL", "de_DE.UTF-8");
  CHECK(trim(capture({"sh", "-c", "echo $LC_ALL"}).out) == "C");
}

TEST_CASE("have finds executables on PATH") {
  CHECK(have("sh"));
  CHECK_FALSE(have("definitely-not-a-command-xyz"));
  test::EnvGuard p("PATH", std::nullopt);
  CHECK_FALSE(have("sh"));
}

}  // TEST_SUITE
