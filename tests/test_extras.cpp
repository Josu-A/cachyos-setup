// What `status`, `snapshot` and `review` report as pending, given host.toml's `keep`.
#include <doctest/doctest.h>

#include "commands.hpp"
#include "firewall.hpp"
#include "helpers.hpp"

using namespace cs;

namespace {

Extras sample() {
  Extras e;
  e.packages = {"htop", "btop"};
  e.aur = {"yay-bin"};
  e.flatpak = {"org.app.One"};
  e.services = {"sshd.service"};
  e.user_services = {"foo.timer"};
  e.modified_etc = {"/etc/pacman.conf"};
  e.new_etc = {"/etc/systemd/system/x.service"};
  e.firewall = {"allow in proto tcp from any to any port 22 comment 'ssh'"};
  e.appimage = {"Tool-1.0.AppImage"};
  return e;
}

}  // namespace

TEST_SUITE("extras") {

TEST_CASE("count adds up every list") {
  CHECK(count(Extras{}) == 0);
  CHECK(count(sample()) == 10);
}

TEST_CASE("with nothing kept - everything is pending") {
  const Extras e = sample();
  const Extras p = pending(e, Host{});
  CHECK(count(p) == count(e));
  CHECK(p.packages == e.packages);
  CHECK(p.firewall == e.firewall);
}

TEST_CASE("kept items are not pending - whatever list they are in") {
  const Extras e = sample();
  Host h;
  h.keep = {"btop", "yay-bin", "org.app.One", "sshd.service", "foo.timer", "/etc/pacman.conf",
            "/etc/systemd/system/x.service", "Tool-1.0.AppImage"};
  const Extras p = pending(e, h);
  CHECK(p.packages == Strings{"htop"});
  CHECK(p.aur.empty());
  CHECK(p.flatpak.empty());
  CHECK(p.services.empty());
  CHECK(p.user_services.empty());
  CHECK(p.modified_etc.empty());
  CHECK(p.new_etc.empty());
  CHECK(p.appimage.empty());
  CHECK(p.firewall == e.firewall);
  CHECK(count(p) == 2);
}

TEST_CASE("firewall rules are kept by their key: comment and short/long form don't matter") {
  const Extras e = sample();
  CHECK(keep_key("firewall", e.firewall[0]) == "allow in proto tcp from any to any port 22");
  CHECK(keep_key("firewall", "allow 22/tcp comment 'other'") == keep_key("firewall", e.firewall[0]));
  CHECK(keep_key("packages", "htop") == "htop");
  CHECK(keep_key("firewall", "not a rule") == "not a rule");

  Host h;
  h.keep = {keep_key("firewall", "allow 22/tcp")};
  CHECK(pending(e, h).firewall.empty());
}

TEST_CASE("a kept firewall rule whose comment has an apostrophe stays kept") {
  // snapshot records rules with UfwRule::command(); review keeps them by keep_key().
  const auto r = parse_ufw_rule("allow 2222/tcp comment \"Bob's ssh\"");
  REQUIRE(r);
  Extras e;
  e.firewall = {r->command()};
  Host h;
  h.keep = {keep_key("firewall", e.firewall[0])};
  CHECK(h.keep[0] == r->key());
  CHECK(pending(e, h).firewall.empty());
}

TEST_CASE("pending keeps the order of the original lists") {
  Extras e;
  e.packages = {"zz", "aa", "mm"};
  Host h;
  h.keep = {"aa"};
  CHECK(pending(e, h).packages == Strings{"zz", "mm"});
}

}  // TEST_SUITE
