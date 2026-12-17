#include <doctest/doctest.h>

#include "config.hpp"
#include "firewall.hpp"
#include "helpers.hpp"

using namespace cs;

namespace {

std::string key(const std::string& text) {
  const auto r = parse_ufw_rule(text);
  REQUIRE_MESSAGE(r.has_value(), "not parsed: " << text);
  return r->key();
}

std::string hex(std::string_view s) {
  std::string out;
  for (unsigned char c : s) out += std::format("{:02x}", c);
  return out;
}

}  // namespace

TEST_SUITE("firewall") {

TEST_CASE("short forms: PORT - PORT/PROTO and application profiles") {
  CHECK(key("allow 22/tcp") == "allow in proto tcp from any to any port 22");
  CHECK(key("allow 67") == "allow in from any to any port 67");
  CHECK(key("deny 6000:6007/udp") == "deny in proto udp from any to any port 6000:6007");
  CHECK(key("allow 3478,4379:4380,27036/udp") == "allow in proto udp from any to any port 3478,4379:4380,27036");
  CHECK(key("allow syncthing") == "allow in from any to any app syncthing");
  CHECK(key("limit out 25/tcp") == "limit out proto tcp from any to any port 25");
  CHECK(key("reject in log 80") == "reject in log from any to any port 80");
  CHECK(key("allow log-all 443/tcp") == "allow in log-all proto tcp from any to any port 443");
}

TEST_CASE("short and long forms of the same rule have the same key") {
  CHECK(key("allow 22/tcp") == key("allow proto tcp to any port 22"));
  CHECK(key("allow 22/tcp") == key("allow in proto tcp from any to any port 22"));
  CHECK(key("allow 22/tcp") == key("allow from any to any port 22 proto tcp"));
  CHECK(key("allow 53") == key("allow to any port 53"));
  CHECK(key("allow syncthing") == key("allow to any app syncthing"));
  CHECK(key("allow syncthing") == key("allow in from any to any app syncthing"));
  CHECK(key("allow from 192.168.68.0/22 to any port 4321 proto tcp") ==
        key("allow proto tcp from 192.168.68.0/22 to any port 4321"));
  CHECK(key("allow from 0.0.0.0/0 to ::/0 port 80") == key("allow 80"));  // "anywhere" addresses are `any`
  CHECK(key("allow 22/tcp") != key("allow 22/udp"));
  CHECK(key("allow 22/tcp") != key("deny 22/tcp"));
  CHECK(key("allow 22/tcp") != key("allow out 22/tcp"));
}

TEST_CASE("comments are not part of the key but are kept for the command") {
  const auto r = parse_ufw_rule("allow 53317/tcp comment 'LocalSend'");
  REQUIRE(r);
  CHECK(r->comment == "LocalSend");
  CHECK(r->key() == key("allow 53317/tcp"));
  CHECK(r->command() == "allow in proto tcp from any to any port 53317 comment 'LocalSend'");
  CHECK(key("allow 1/tcp comment \"double quoted\"") == key("allow 1/tcp"));

  const auto q = parse_ufw_rule("allow 1/tcp comment \"it's mine\"");
  REQUIRE(q);
  CHECK(q->comment == "it's mine");
  CHECK(q->command() == "allow in proto tcp from any to any port 1 comment 'it'\\''s mine'");  // shell-safe
}

TEST_CASE("command() round-trips through the parser") {
  for (const std::string text : {"allow 53317/tcp comment 'LocalSend'", "allow syncthing comment 'Syncthing'",
                                 "allow from 192.168.68.0/22 to any port 4321 proto tcp comment 'astro'",
                                 "route allow in on virbr0 from 192.168.122.0/24 comment 'libvirt'",
                                 "route allow in on virbr0 out on wlan0", "deny out on eth0 to any port 25",
                                 "allow from 10.0.0.1 port 5000 to any port 6000 proto udp",
                                 "allow 1/tcp comment \"it's mine\"", "allow 'WWW Full' comment 'web'"}) {
    CAPTURE(text);
    const auto r = parse_ufw_rule(text);
    REQUIRE(r);
    const auto again = parse_ufw_rule(r->command());
    REQUIRE(again);
    CHECK(again->key() == r->key());
    CHECK(again->comment == r->comment);
  }
}

TEST_CASE("interfaces and route rules") {
  CHECK(key("route allow in on virbr0 from 192.168.122.0/24") ==
        "route allow in on virbr0 from 192.168.122.0/24 to any");
  CHECK(key("route allow in on virbr0 out on wlan0") == "route allow in on virbr0 out on wlan0 from any to any");
  CHECK(key("allow in on eth0 to any port 22") == "allow in on eth0 from any to any port 22");
  CHECK(key("deny out on eth0 to any port 25") == "deny out on eth0 from any to any port 25");
  CHECK(key("allow from 10.0.0.1 port 5000 to 10.0.0.2 port 6000 proto udp") ==
        "allow in proto udp from 10.0.0.1 port 5000 to 10.0.0.2 port 6000");
}

TEST_CASE("things that are not rules") {
  CHECK_FALSE(parse_ufw_rule(""));
  CHECK_FALSE(parse_ufw_rule("default deny incoming"));
  CHECK_FALSE(parse_ufw_rule("permit 22/tcp"));
  CHECK_FALSE(parse_ufw_rule("allow 22/tcp bogus"));
  CHECK_FALSE(parse_ufw_rule("route"));
}

TEST_CASE("default policies map to /etc/default/ufw keys and values") {
  using P = std::pair<std::string, std::string>;
  CHECK(ufw_default_policy("default deny incoming") == P{"DEFAULT_INPUT_POLICY", "DROP"});
  CHECK(ufw_default_policy("default allow outgoing") == P{"DEFAULT_OUTPUT_POLICY", "ACCEPT"});
  CHECK(ufw_default_policy("default allow routed") == P{"DEFAULT_FORWARD_POLICY", "ACCEPT"});
  CHECK(ufw_default_policy("default reject incoming") == P{"DEFAULT_INPUT_POLICY", "REJECT"});
  CHECK_FALSE(ufw_default_policy("default limit incoming"));
  CHECK_FALSE(ufw_default_policy("default deny sideways"));
  CHECK_FALSE(ufw_default_policy("allow 22/tcp"));
  CHECK_FALSE(ufw_default_policy("default deny incoming extra"));
}

TEST_CASE("values are read from /etc/default/ufw text") {
  const std::string text = R"(# /etc/default/ufw
IPV6=yes
DEFAULT_INPUT_POLICY="DROP"
DEFAULT_OUTPUT_POLICY="ACCEPT"
  DEFAULT_FORWARD_POLICY=REJECT
#DEFAULT_APPLICATION_POLICY="SKIP"
)";
  CHECK(ufw_default_value_in(text, "DEFAULT_INPUT_POLICY") == "DROP");
  CHECK(ufw_default_value_in(text, "DEFAULT_OUTPUT_POLICY") == "ACCEPT");
  CHECK(ufw_default_value_in(text, "DEFAULT_FORWARD_POLICY") == "REJECT");
  CHECK(ufw_default_value_in(text, "DEFAULT_APPLICATION_POLICY") == "");
  CHECK(ufw_default_value_in(text, "IPV6") == "yes");
  CHECK(ufw_default_value_in(text, "IPV") == "");  // whole keys only
}

// Tuples as ufw 0.36 writes them to /etc/ufw/user.rules and user6.rules.
TEST_CASE("stored tuples parse to the same key as the config rule that created them") {
  const std::string v4 = std::format(R"(*filter
:ufw-user-input - [0:0]
### RULES ###

### tuple ### allow tcp 22 0.0.0.0/0 any 0.0.0.0/0 in
-A ufw-user-input -p tcp --dport 22 -j ACCEPT

### tuple ### allow tcp 53317 0.0.0.0/0 any 0.0.0.0/0 in comment={}
-A ufw-user-input -p tcp --dport 53317 -j ACCEPT

### tuple ### allow any 22000 0.0.0.0/0 any 0.0.0.0/0 syncthing - in comment={}
### tuple ### allow udp 21027 0.0.0.0/0 any 0.0.0.0/0 syncthing - in comment={}
### tuple ### allow tcp 4321 0.0.0.0/0 any 192.168.68.0/22 in
### tuple ### route:allow any any 0.0.0.0/0 any 192.168.122.0/24 in_virbr0
### tuple ### route:allow any any 0.0.0.0/0 any 0.0.0.0/0 in_virbr0!out_wlan0
### tuple ### deny_log tcp 25 0.0.0.0/0 any 0.0.0.0/0 out_eth0
### tuple ### allow tcp 80,443 0.0.0.0/0 any 0.0.0.0/0 WWW%20Full - in
### tuple ### allow any 67 0.0.0.0/0 any 0.0.0.0/0 in
### END RULES ###
)",
                                     hex("LocalSend"), hex("Syncthing"), hex("Syncthing"));
  const std::string v6 = R"(### tuple ### allow tcp 22 ::/0 any ::/0 in
### tuple ### allow any 67 ::/0 any ::/0 in
### tuple ### allow tcp 9999 ::/0 any ::/0 in
)";
  const auto rules = parse_ufw_user_rules({v4, v6});
  StrSet keys;
  for (const auto& r : rules) keys.insert(r.key());
  CHECK(keys.size() == rules.size());  // IPv4/IPv6 and multi-tuple app rules merged

  for (const std::string text :
       {"allow 22/tcp", "allow 53317/tcp comment 'LocalSend'", "allow syncthing comment 'Syncthing'",
        "allow from 192.168.68.0/22 to any port 4321 proto tcp comment 'astro'",
        "route allow in on virbr0 from 192.168.122.0/24 comment 'libvirt/KVM'",
        "route allow in on virbr0 out on wlan0", "deny out on eth0 log to any port 25 proto tcp",
        "allow 'WWW Full'", "allow 67 comment 'Waydroid'", "allow 9999/tcp"}) {
    CAPTURE(text);
    CHECK(keys.contains(key(text)));
  }
  CHECK(rules.size() == 10);

  // Comments are hex-decoded.
  bool found = false;
  for (const auto& r : rules)
    if (r.key() == key("allow 53317/tcp")) {
      found = true;
      CHECK(r.comment == "LocalSend");
      CHECK(r.command() == "allow in proto tcp from any to any port 53317 comment 'LocalSend'");
    }
  CHECK(found);
}

TEST_CASE("a rule with an application name containing spaces gives a command ufw accepts") {
  const auto r = parse_ufw_rule("allow 'WWW Full'");
  REQUIRE(r);
  CHECK(r->dapp == "WWW Full");
  // The command is passed to `sh -c "ufw ..."`, so the name must stay one word.
  const auto again = parse_ufw_rule(r->command());
  REQUIRE(again);
  CHECK(again->dapp == "WWW Full");
  CHECK(again->key() == r->key());
}

TEST_CASE("malformed tuples and other lines are skipped") {
  const auto rules = parse_ufw_user_rules({R"(### tuple ### allow tcp 22
### tuple ### allow tcp 22 0.0.0.0/0 any 0.0.0.0/0 in extra junk here
-A ufw-user-input -p tcp --dport 80 -j ACCEPT
# ### tuple ### allow tcp 80 0.0.0.0/0 any 0.0.0.0/0 in
)"});
  CHECK(rules.empty());
}

TEST_CASE("every rule in the repo's own groups parses") {
  const Repo r = Repo::load(CS_SOURCE_DIR);
  for (const auto& [name, g] : r.groups)
    for (const auto& text : g.ufw) {
      CAPTURE(name);
      CAPTURE(text);
      CHECK((ufw_default_policy(text).has_value() || parse_ufw_rule(text).has_value()));
    }
}

}  // TEST_SUITE
