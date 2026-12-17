#include "firewall.hpp"

#include <cctype>
#include <format>
#include <map>

namespace cs {

namespace {

std::string any_addr(const std::string& a) { return (a == "0.0.0.0/0" || a == "::/0" || a.empty()) ? "any" : a; }

// Split on whitespace, honouring '...' and "..." quotes and, outside quotes, backslash escapes
// (as in the 'it'\''s' that single_quote() writes).
Strings tokenize(const std::string& s) {
  Strings out;
  std::string cur;
  bool have = false;
  bool escaped = false;
  char quote = 0;
  for (char c : s) {
    if (escaped) {
      cur += c;
      escaped = false;
    } else if (!quote && c == '\\') {
      escaped = true;
      have = true;
    } else if (quote) {
      if (c == quote)
        quote = 0;
      else
        cur += c;
    } else if (c == '\'' || c == '"') {
      quote = c;
      have = true;
    } else if (std::isspace(static_cast<unsigned char>(c))) {
      if (have || !cur.empty()) out.push_back(cur);
      cur.clear();
      have = false;
    } else {
      cur += c;
    }
  }
  if (have || !cur.empty()) out.push_back(cur);
  return out;
}

std::string hex_decode(const std::string& h) {
  std::string out;
  for (size_t i = 0; i + 1 < h.size(); i += 2) {
    try {
      out += static_cast<char>(std::stoi(h.substr(i, 2), nullptr, 16));
    } catch (...) {
      return {};
    }
  }
  return out;
}

std::string single_quote(const std::string& s) {
  std::string q = "'";
  for (char c : s) q += (c == '\'') ? std::string("'\\''") : std::string(1, c);
  return q + "'";
}

// Application profile names may contain spaces ("WWW Full"); keep them one shell word.
std::string app_word(const std::string& s) {
  return s.find_first_of(" \t'\"") == std::string::npos ? s : single_quote(s);
}

bool is_action(const std::string& t) { return t == "allow" || t == "deny" || t == "reject" || t == "limit"; }

// "from"/"to" endpoint: ADDRESS [port P | app NAME]
void endpoint(const Strings& t, size_t& i, std::string& addr, std::string& port, std::string& app) {
  if (i < t.size()) addr = any_addr(t[i++]);
  if (i + 1 < t.size() && t[i] == "port") {
    port = t[i + 1];
    i += 2;
  } else if (i + 1 < t.size() && t[i] == "app") {
    app = t[i + 1];
    i += 2;
  }
}

}  // namespace

std::string UfwRule::key() const {
  Strings p;
  if (route) p.push_back("route");
  p.push_back(action);
  if (!in_if.empty() || !out_if.empty()) {
    if (!in_if.empty()) p.insert(p.end(), {"in", "on", in_if});
    if (!out_if.empty()) p.insert(p.end(), {"out", "on", out_if});
  } else {
    p.push_back(direction);
  }
  if (!log.empty()) p.push_back(log);
  const bool app = !sapp.empty() || !dapp.empty();
  if (proto != "any" && !app) p.insert(p.end(), {"proto", proto});
  p.insert(p.end(), {"from", src});
  if (!sapp.empty())
    p.insert(p.end(), {"app", app_word(sapp)});
  else if (sport != "any")
    p.insert(p.end(), {"port", sport});
  p.insert(p.end(), {"to", dst});
  if (!dapp.empty())
    p.insert(p.end(), {"app", app_word(dapp)});
  else if (dport != "any")
    p.insert(p.end(), {"port", dport});
  return join(p);
}

std::string UfwRule::command() const {
  return comment.empty() ? key() : key() + " comment " + single_quote(comment);
}

std::optional<UfwRule> parse_ufw_rule(const std::string& text) {
  const Strings t = tokenize(text);
  UfwRule r;
  size_t i = 0;
  if (i < t.size() && t[i] == "route") {
    r.route = true;
    ++i;
  }
  if (i >= t.size() || !is_action(t[i])) return std::nullopt;
  r.action = t[i++];

  // [in|out [on IFACE]] (route rules may have both)
  while (i < t.size() && (t[i] == "in" || t[i] == "out")) {
    const std::string dir = t[i++];
    r.direction = dir;
    if (i + 1 < t.size() && t[i] == "on") {
      (dir == "in" ? r.in_if : r.out_if) = t[i + 1];
      i += 2;
    }
  }
  if (i < t.size() && (t[i] == "log" || t[i] == "log-all")) r.log = t[i++];

  static const StrSet keywords = {"proto", "from", "to", "comment"};
  if (i < t.size() && !keywords.contains(t[i])) {
    // Short form: PORT[/PROTO] or APP
    const std::string spec = t[i++];
    const auto slash = spec.find('/');
    const std::string port = spec.substr(0, slash);
    if (slash != std::string::npos) r.proto = spec.substr(slash + 1);
    if (!port.empty() && std::isdigit(static_cast<unsigned char>(port[0])))
      r.dport = port;
    else
      r.dapp = port;
  }
  while (i < t.size()) {
    const std::string& k = t[i++];
    if (k == "proto" && i < t.size()) {
      r.proto = t[i++];
    } else if (k == "from") {
      endpoint(t, i, r.src, r.sport, r.sapp);
    } else if (k == "to") {
      endpoint(t, i, r.dst, r.dport, r.dapp);
    } else if (k == "comment" && i < t.size()) {
      r.comment = t[i++];
    } else {
      return std::nullopt;
    }
  }
  return r;
}

std::optional<std::pair<std::string, std::string>> ufw_default_policy(const std::string& text) {
  const Strings t = tokenize(text);
  if (t.size() != 3 || t[0] != "default") return std::nullopt;
  static const std::map<std::string, std::string> keys = {{"incoming", "DEFAULT_INPUT_POLICY"},
                                                          {"outgoing", "DEFAULT_OUTPUT_POLICY"},
                                                          {"routed", "DEFAULT_FORWARD_POLICY"}};
  static const std::map<std::string, std::string> values = {
      {"allow", "ACCEPT"}, {"deny", "DROP"}, {"reject", "REJECT"}};
  if (!keys.contains(t[2]) || !values.contains(t[1])) return std::nullopt;
  return std::pair{keys.at(t[2]), values.at(t[1])};
}

std::string ufw_default_value(const std::string& key) {
  return ufw_default_value_in(read_file("/etc/default/ufw").value_or(""), key);
}

std::string ufw_default_value_in(std::string_view text, const std::string& key) {
  for (const auto& l : split_lines(text)) {
    const std::string s = trim(l);
    if (!s.starts_with(key + "=")) continue;
    std::string v = s.substr(key.size() + 1);
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
    return v;
  }
  return {};
}

std::vector<UfwRule> machine_ufw_rules() {
  Strings texts;
  for (const char* file : {"/etc/ufw/user.rules", "/etc/ufw/user6.rules"}) texts.push_back(read_file(file).value_or(""));
  return parse_ufw_user_rules(texts);
}

std::vector<UfwRule> parse_ufw_user_rules(const Strings& texts) {
  std::vector<UfwRule> out;
  StrSet seen;
  for (const auto& text : texts) {
    for (const auto& line : split_lines(text)) {
      static constexpr std::string_view tag = "### tuple ### ";
      if (!line.starts_with(tag)) continue;
      Strings f = split_ws(std::string_view(line).substr(tag.size()));
      UfwRule r;
      if (!f.empty() && f.back().starts_with("comment=")) {
        r.comment = hex_decode(f.back().substr(8));
        f.pop_back();
      }
      // action proto dport dst sport src [dapp sapp] direction
      if (f.size() != 7 && f.size() != 9) continue;
      std::string action = f[0];
      if (action.starts_with("route:")) {
        r.route = true;
        action = action.substr(6);
      }
      if (const auto u = action.find('_'); u != std::string::npos) {
        r.log = action.substr(u + 1);
        action = action.substr(0, u);
      }
      r.action = action;
      r.proto = f[1];
      r.dport = f[2];
      r.dst = any_addr(f[3]);
      r.sport = f[4];
      r.src = any_addr(f[5]);
      if (f.size() == 9) {
        // ufw writes spaces in application names as %20
        auto unescape = [](std::string v) {
          for (size_t p; (p = v.find("%20")) != std::string::npos;) v.replace(p, 3, " ");
          return v;
        };
        if (f[6] != "-") r.dapp = unescape(f[6]);
        if (f[7] != "-") r.sapp = unescape(f[7]);
      }
      // "in", "in_eth0", "in_virbr0!out_wlan0"
      const std::string dir = f.back();
      size_t start = 0;
      while (start <= dir.size()) {
        const auto bang = dir.find('!', start);
        const std::string piece = dir.substr(start, bang == std::string::npos ? std::string::npos : bang - start);
        const auto us = piece.find('_');
        const std::string d = piece.substr(0, us);
        if (d == "in" || d == "out") {
          r.direction = d;
          if (us != std::string::npos) (d == "in" ? r.in_if : r.out_if) = piece.substr(us + 1);
        }
        if (bang == std::string::npos) break;
        start = bang + 1;
      }
      if (seen.insert(r.key()).second) out.push_back(std::move(r));
    }
  }
  return out;
}

}  // namespace cs
