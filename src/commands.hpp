#pragma once

#include <optional>

#include "config.hpp"

namespace cs {

struct InstallArgs {
  std::string host;
  std::optional<Strings> groups;  // skip the group checklist
  bool upgrade = true;
};
struct SyncArgs {
  bool pull = true;
  bool upgrade = true;
  bool prune = false;
};
struct SnapshotArgs {
  bool wait = false;
  bool commit = false;
  bool readd = false;
  bool push = false;
  bool notify = false;
};

int cmd_install(const Repo& repo, const InstallArgs& a);
int cmd_sync(const fs::path& root, const SyncArgs& a);
int cmd_snapshot(const Repo& repo, const SnapshotArgs& a);
int cmd_review(const Repo& repo, bool commit);
int cmd_status(const Repo& repo);
int cmd_groups(const Repo& repo);
int cmd_set_groups(const Repo& repo, const Strings& names, bool add);
int cmd_detect();
int cmd_self_install(const Repo& repo);

}  // namespace cs
