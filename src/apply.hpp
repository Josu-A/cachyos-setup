#pragma once

#include "config.hpp"

namespace cs {

struct ApplyOptions {
  bool upgrade = true;  // pacman -Syu first
  bool prune = false;   // remove packages dropped from the config without asking
  bool ask_prune = true;
  std::string label = "cachyos-setup";
};

// Bring this machine in line with its host config. Returns false if any step failed.
bool apply(const Repo& repo, const std::string& host, const Host& h, const ApplyOptions& opts);

// Point chezmoi at <repo>/dotfiles and apply it, if there are dotfiles.
bool apply_dotfiles(const Repo& repo);

}  // namespace cs
