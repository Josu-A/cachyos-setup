// toml_add_to_array: the text-preserving edit `review` uses on group files and ignore.toml.
#include <doctest/doctest.h>

#include <algorithm>

#include "config.hpp"
#include "helpers.hpp"

using namespace cs;

namespace {

struct File {
  test::TempDir tmp;
  fs::path path = tmp / "g.toml";
  explicit File(std::string_view text) { test::write(path, text); }
  std::string text() const { return test::read(path); }
  bool add(const std::string& key, const std::string& value) { return toml_add_to_array(path, key, value); }
  // The file must still be valid TOML; returns the array.
  Strings array(std::string_view key) const { return test::array_of(test::parse_toml(text()), key); }
};

size_t occurrences(const std::string& hay, const std::string& needle) {
  size_t n = 0;
  for (auto p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + 1)) ++n;
  return n;
}

}  // namespace

TEST_SUITE("toml_add_to_array") {

TEST_CASE("adds to a one-per-line array in sorted position - keeping comments") {
  File f(R"(# A group
description = "x"  # trailing comment

packages = [
  # editors
  "alpha",
  "delta",  # why
]

[detect]
default = true
)");
  CHECK(f.add("packages", "charlie"));
  CHECK(f.text() == R"(# A group
description = "x"  # trailing comment

packages = [
  # editors
  "alpha",
  "charlie",
  "delta",  # why
]

[detect]
default = true
)");
  CHECK(f.add("packages", "zulu"));
  CHECK(f.array("packages") == Strings{"alpha", "charlie", "delta", "zulu"});
  CHECK(f.text().find("  \"zulu\",\n]") != std::string::npos);
}

TEST_CASE("returns false and leaves the file alone when the value is already there") {
  const std::string text = "packages = [\n  \"a\",\n  \"b\",\n]\n";
  File f(text);
  CHECK_FALSE(f.add("packages", "b"));
  CHECK(f.text() == text);
}

TEST_CASE("expands a single-line array into one sorted item per line") {
  File f("description = \"d\"\npackages = [\"zsh\", \"bash\"]\naur = []\n");
  CHECK(f.add("packages", "fish"));
  CHECK(f.text() == "description = \"d\"\npackages = [\n  \"bash\",\n  \"fish\",\n  \"zsh\",\n]\naur = []\n");
  CHECK_FALSE(f.add("packages", "zsh"));
  CHECK(f.add("aur", "paru-bin"));
  CHECK(f.array("aur") == Strings{"paru-bin"});
}

TEST_CASE("a single-line array that already has the value is not rewritten") {
  const std::string text = "packages = [\"zsh\", \"bash\"]\n";
  File f(text);
  CHECK_FALSE(f.add("packages", "bash"));
  CHECK(f.text() == text);
}

TEST_CASE("creates the key at the end of the top-level keys - before the first table") {
  File f("description = \"d\"\npackages = [\"a\"]\n\n[[setup]]\nname = \"s\"\nrun = \"true\"\n");
  CHECK(f.add("services", "foo.service"));
  CHECK(f.text() ==
        "description = \"d\"\npackages = [\"a\"]\nservices = [\n  \"foo.service\",\n]\n\n[[setup]]\nname = \"s\"\n"
        "run = \"true\"\n");
  const auto t = test::parse_toml(f.text());
  CHECK(test::array_of(t, "services") == Strings{"foo.service"});
  CHECK(t["setup"][0]["name"].value<std::string>() == "s");  // still part of the table, not of `services`
}

TEST_CASE("creates the key in a file without tables - or in an empty file") {
  File f("description = \"d\"\n");
  CHECK(f.add("ufw", "allow 22/tcp"));
  CHECK(f.array("ufw") == Strings{"allow 22/tcp"});
  CHECK(f.text().starts_with("description = \"d\"\n"));

  File empty("");
  CHECK(empty.add("packages", "x"));
  CHECK(empty.array("packages") == Strings{"x"});
}

TEST_CASE("only top-level keys are edited - never one inside a table") {
  File f("description = \"d\"\n\n[detect]\nchassis = [\"desktop\"]\n");
  CHECK(f.add("chassis", "laptop"));
  const auto t = test::parse_toml(f.text());
  CHECK(test::array_of(t, "chassis") == Strings{"laptop"});
  CHECK(test::array_of(*t["detect"].as_table(), "chassis") == Strings{"desktop"});
}

TEST_CASE("a key is not confused with a longer key that starts the same") {
  File f("user_services = [\n  \"a.service\",\n]\nservices_extra = 1\n");
  CHECK(f.add("services", "b.service"));
  const auto t = test::parse_toml(f.text());
  CHECK(test::array_of(t, "services") == Strings{"b.service"});
  CHECK(test::array_of(t, "user_services") == Strings{"a.service"});
}

TEST_CASE("values with quotes and backslashes are escaped") {
  File f("ufw = [\n  \"allow 22/tcp\",\n]\n");
  CHECK(f.add("ufw", "allow 80/tcp comment 'web \"site\"'"));
  CHECK(f.add("ufw", R"(C:\path)"));
  const Strings arr = f.array("ufw");
  CHECK(std::ranges::find(arr, "allow 80/tcp comment 'web \"site\"'") != arr.end());
  CHECK(std::ranges::find(arr, R"(C:\path)") != arr.end());
}

TEST_CASE("escaped values already in the array are found, and items after them still insert") {
  // The scanner must skip \" and \\ inside strings: otherwise the quote ends the item early.
  File f("ufw = [\n  \"allow 80/tcp comment 'web \\\"site\\\"'\", \"allow 90 comment 'a\\\\b'\",\n]\n");
  CHECK_FALSE(f.add("ufw", "allow 80/tcp comment 'web \"site\"'"));
  CHECK_FALSE(f.add("ufw", R"(allow 90 comment 'a\b')"));
  CHECK(f.add("ufw", "deny 23"));
  CHECK(f.array("ufw") == Strings{"allow 80/tcp comment 'web \"site\"'", R"(allow 90 comment 'a\b')", "deny 23"});
}

TEST_CASE("does nothing in dry-run mode") {
  test::OptGuard g;
  const std::string text = "packages = [\n  \"a\",\n]\n";
  File f(text);
  g_opt.dry_run = true;
  CHECK(f.add("packages", "b"));  // would have added it
  CHECK(f.text() == text);
}

TEST_CASE("an unterminated array is an error - not a silent corruption") {
  File f("packages = [\n  \"a\",\n");
  CHECK_THROWS_AS(f.add("packages", "b"), std::runtime_error);
}

// Layouts used by the repo's own files: several items per line (core.toml, ignore.toml).
TEST_CASE("several items per line: a value on any line counts as already there") {
  const std::string text = "packages = [\n  \"base\", \"git\", \"sudo\",\n  \"zsh\", \"vim\",\n]\n";
  File f(text);
  CHECK_FALSE(f.add("packages", "git"));
  CHECK_FALSE(f.add("packages", "vim"));
  CHECK(f.text() == text);
  CHECK(f.add("packages", "htop"));
  const Strings arr = f.array("packages");
  CHECK(std::ranges::count(arr, "htop") == 1);
  CHECK(arr.size() == 6);
}

TEST_CASE("closing bracket on the same line as the last item") {
  File f(R"(etc = ["/etc/passwd", "/etc/shadow",
       # comment
       "/etc/hosts", "/etc/scx_loader.toml"]

firewall = ["x"]
)");
  CHECK_FALSE(f.add("etc", "/etc/passwd"));  // on the key line
  CHECK_FALSE(f.add("etc", "/etc/scx_loader.toml"));
  CHECK(f.add("etc", "/etc/zzz.conf"));
  CHECK(f.add("etc", "/etc/aaa.conf"));
  const Strings arr = f.array("etc");
  CHECK(arr.size() == 6);
  CHECK(std::ranges::count(arr, "/etc/zzz.conf") == 1);
  CHECK(std::ranges::count(arr, "/etc/aaa.conf") == 1);
  CHECK(f.text().find("# comment") != std::string::npos);
  CHECK(f.array("firewall") == Strings{"x"});
}

TEST_CASE("last item without a trailing comma") {
  File f("packages = [\n  \"a\",\n  \"c\"\n]\n");
  CHECK(f.add("packages", "d"));
  CHECK(f.array("packages") == Strings{"a", "c", "d"});
  CHECK(f.add("packages", "b"));
  CHECK(f.array("packages") == Strings{"a", "b", "c", "d"});
}

TEST_CASE("a single-line array keeps its trailing comment") {
  File f("packages = [\"b\"]  # keep me\n");
  CHECK(f.add("packages", "a"));
  CHECK(f.array("packages") == Strings{"a", "b"});
  CHECK(f.text().find("# keep me") != std::string::npos);
}

TEST_CASE("brackets and quotes inside strings and comments don't confuse the edit") {
  File f("ufw = [\n  # see [docs] \"here\"\n  \"allow 1/tcp comment '[x]'\",\n]\n");
  CHECK(f.add("ufw", "allow 2/tcp"));
  CHECK(f.array("ufw") == Strings{"allow 1/tcp comment '[x]'", "allow 2/tcp"});
  CHECK(occurrences(f.text(), "# see [docs] \"here\"") == 1);
}

// Every array `review` may edit, in every file of this repo, stays valid TOML and gains exactly the value.
TEST_CASE("the repo's own group files and ignore.toml accept new values") {
  const fs::path config = fs::path(CS_SOURCE_DIR) / "config";
  std::vector<std::pair<fs::path, Strings>> files = {
      {config / "ignore.toml", {"packages", "services", "etc", "firewall"}}};
  for (const auto& e : fs::directory_iterator(config / "groups"))
    if (e.path().extension() == ".toml")
      files.push_back({e.path(), {"packages", "aur", "flatpak", "services", "user_services", "ufw"}});
  REQUIRE(files.size() > 1);

  for (const auto& [src, keys] : files) {
    for (const auto& key : keys) {
      CAPTURE(src);
      CAPTURE(key);
      File f(test::read(src));
      const auto before = test::array_of(test::parse_toml(f.text()), key);
      const std::string value = "zz-test-value-" + key;
      CHECK(f.add(key, value));
      Strings after;
      REQUIRE_NOTHROW(after = f.array(key));
      CHECK(after.size() == before.size() + 1);
      CHECK(std::ranges::count(after, value) == 1);
      // Adding something already there changes nothing.
      if (!before.empty()) {
        const std::string text = f.text();
        CHECK_FALSE(f.add(key, before.back()));
        CHECK(f.text() == text);
      }
      // Other top-level keys and tables are untouched.
      auto a = test::parse_toml(test::read(src));
      auto b = test::parse_toml(f.text());
      a.erase(key);
      b.erase(key);
      CHECK(a == b);
    }
  }
}

}  // TEST_SUITE
