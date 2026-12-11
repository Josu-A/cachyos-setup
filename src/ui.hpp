#pragma once

#include <optional>

#include "util.hpp"

namespace cs::ui {

struct GroupChoice {
  std::string name;
  std::string description;
  std::string note;  // detection reason
  bool required = false;
  size_t packages = 0;
};

// Checklist of groups. Returns the ticked names, or nullopt when aborted.
std::optional<StrSet> choose_groups(const std::vector<GroupChoice>& groups, const StrSet& preselected,
                                    const std::string& hardware);

struct Section {
  std::string title;
  Strings packages;
};

// Checklist of every package, by section. Returns the unticked packages, or nullopt when aborted.
std::optional<StrSet> choose_excludes(const std::vector<Section>& sections, const StrSet& excluded);

// Pick one option. Returns its index, or nullopt when the user quits.
std::optional<size_t> choose_one(const std::string& title, const std::string& subtitle, const Strings& options);

}  // namespace cs::ui
