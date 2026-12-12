#include <unistd.h>

#include <CLI/CLI.hpp>
#include <exception>
#include <optional>

#include "commands.hpp"
#include "util.hpp"

using namespace cs;

int main(int argc, char** argv) {
  CLI::App app{"Install and keep CachyOS machines in sync from a git repo of package groups.", "cachyos-setup"};
  app.set_version_flag("--version", CS_VERSION);
  app.require_subcommand(1);
  app.fallthrough();  // allow global flags after the subcommand (sync -y)

  std::string repo_flag;
  app.add_option("--repo", repo_flag, "Path to the setup repo (default: auto-detect)");
  app.add_flag("-n,--dry-run", g_opt.dry_run, "Show what would run without changing anything");
  app.add_flag("-y,--yes", g_opt.yes, "Don't ask; accept defaults (no checklists, --noconfirm)");

  InstallArgs ia;
  ia.host = hostname();
  Strings ia_groups;
  bool ia_no_upgrade = false;
  auto* install = app.add_subcommand("install", "Choose groups for this machine and install them");
  install->add_option("--host", ia.host, "Host name to record the choices under")->capture_default_str();
  install->add_option("--groups", ia_groups, "Groups to install, skipping the checklist")->delimiter(',');
  install->add_flag("--no-upgrade", ia_no_upgrade, "Don't run pacman -Syu first");

  SyncArgs sa;
  bool sa_no_pull = false, sa_no_upgrade = false;
  auto* sync = app.add_subcommand("sync", "Pull the repo and apply it to this machine");
  sync->add_flag("--no-pull", sa_no_pull, "Don't git pull first");
  sync->add_flag("--no-upgrade", sa_no_upgrade, "Don't run pacman -Syu first");
  sync->add_flag("--prune", sa.prune, "Remove packages dropped from the config without asking");

  SnapshotArgs na;
  bool na_quiet = false;
  auto* snapshot = app.add_subcommand("snapshot", "Record what this machine has outside its groups");
  snapshot->add_flag("--wait", na.wait, "Wait for a running pacman to finish first");
  snapshot->add_flag("--commit", na.commit, "Commit the host's files");
  snapshot->add_flag("--readd", na.readd, "Run `chezmoi re-add` and commit dotfiles too");
  snapshot->add_flag("--push", na.push, "Pull --rebase and push afterwards");
  snapshot->add_flag("--notify", na.notify, "Desktop notification when there is something to review");
  snapshot->add_flag("-q,--quiet", na_quiet, "Only print warnings and errors");

  bool rv_no_commit = false;
  auto* review = app.add_subcommand("review", "Sort this machine's extras into groups");
  review->add_flag("--no-commit", rv_no_commit, "Leave the changes uncommitted");

  auto* status = app.add_subcommand("status", "Show this machine's groups and drift");
  auto* groups = app.add_subcommand("groups", "List groups and whether they match this hardware");

  Strings add_names, remove_names;
  auto* add_group = app.add_subcommand("add-group", "Add groups to this machine (then run sync)");
  add_group->add_option("group", add_names)->required();
  auto* remove_group = app.add_subcommand("remove-group", "Remove groups from this machine (then run sync)");
  remove_group->add_option("group", remove_names)->required();

  auto* detect = app.add_subcommand("detect", "Print the hardware facts used for defaults");
  auto* self_install = app.add_subcommand("self-install", "Install the binary and systemd user units");

  CLI11_PARSE(app, argc, argv);

  if (geteuid() == 0) {
    msg::error("run as your normal user; it uses sudo when needed");
    return 1;
  }

  try {
    if (detect->parsed()) return cmd_detect();

    const std::optional<fs::path> flag = repo_flag.empty() ? std::nullopt : std::optional<fs::path>(repo_flag);
    const fs::path root = find_repo(flag);

    if (sync->parsed()) {
      sa.pull = !sa_no_pull;
      sa.upgrade = !sa_no_upgrade;
      return cmd_sync(root, sa);
    }
    const Repo repo = Repo::load(root);
    if (install->parsed()) {
      if (!ia_groups.empty()) ia.groups = ia_groups;
      ia.upgrade = !ia_no_upgrade;
      return cmd_install(repo, ia);
    }
    if (snapshot->parsed()) {
      g_opt.quiet = na_quiet;
      return cmd_snapshot(repo, na);
    }
    if (review->parsed()) return cmd_review(repo, !rv_no_commit);
    if (status->parsed()) return cmd_status(repo);
    if (groups->parsed()) return cmd_groups(repo);
    if (add_group->parsed()) return cmd_set_groups(repo, add_names, true);
    if (remove_group->parsed()) return cmd_set_groups(repo, remove_names, false);
    if (self_install->parsed()) return cmd_self_install(repo);
  } catch (const std::exception& e) {
    msg::error(e.what());
    return 1;
  }
  return 0;
}
