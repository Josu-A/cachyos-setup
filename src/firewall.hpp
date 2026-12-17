#pragma once

#include <optional>

#include "util.hpp"

namespace cs {

// One ufw rule, normalised so that the config syntax and ufw's stored tuples compare equal.
struct UfwRule {
  bool route = false;
  std::string action = "allow";  // allow, deny, reject, limit
  std::string log;               // "", log, log-all
  std::string direction = "in";
  std::string in_if, out_if;
  std::string proto = "any";
  std::string src = "any", sport = "any", sapp;
  std::string dst = "any", dport = "any", dapp;
  std::string comment;

  // Full ufw syntax without the comment: identical for equivalent rules.
  std::string key() const;
  // Full ufw syntax with the comment, ready for `ufw <command>`.
  std::string command() const;
};

// Parse a rule as written in a group's `ufw` list (anything `ufw` accepts after the program name,
// e.g. "allow 22/tcp", "allow syncthing", "allow from 10.0.0.0/8 to any port 80 proto tcp comment 'x'").
std::optional<UfwRule> parse_ufw_rule(const std::string& text);

// `default deny incoming` and friends. Returns {key in /etc/default/ufw, value} or nullopt.
std::optional<std::pair<std::string, std::string>> ufw_default_policy(const std::string& text);
// Current value of a key in /etc/default/ufw.
std::string ufw_default_value(const std::string& key);
// Value of a key in the text of an /etc/default/ufw style file ("" when absent).
std::string ufw_default_value_in(std::string_view text, const std::string& key);

// Rules ufw has stored (/etc/ufw/user.rules + user6.rules), IPv4/IPv6 duplicates merged.
std::vector<UfwRule> machine_ufw_rules();
// The same, from the texts of those files.
std::vector<UfwRule> parse_ufw_user_rules(const Strings& texts);

}  // namespace cs
