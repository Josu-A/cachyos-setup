# cachyos-setup

Install my CachyOS setup on a new computer, choosing which groups of apps it gets, and keep every
machine's package list recorded in this repo.

- **Groups** (`config/groups/*.toml`) hold packages, AUR packages, Flatpaks, services, unix groups,
  config files and setup steps.
- **Hosts** (`config/hosts/<hostname>/`) record which groups each machine chose (`host.toml`) and what
  it has outside them (`extra.toml`, written automatically).
- **Dotfiles** (`dotfiles/`) are managed by chezmoi.
- **`cachyos-setup`** is the C++ tool that applies all of it.

## New computer

1. Install CachyOS from the ISO (KDE Plasma, btrfs, GRUB). Pick the hostname you want recorded.
2. Run, as your user:

   ```bash
   sudo pacman -S --needed github-cli git && gh auth login && gh repo clone <you>/cachyos-setup ~/Projects/cachyos-setup && cd ~/Projects/cachyos-setup && gh release download --pattern cachyos-setup && chmod +x cachyos-setup && ./cachyos-setup install
   ```

3. Tick the groups you want (they're pre-ticked from the detected hardware), untick single packages
   if needed, and confirm. Log out and back in at the end.

`install` takes a snapper snapshot first, runs `pacman -Syu`, sets up chaotic-aur, installs
everything, copies config files, applies dotfiles, runs setup steps, enables services, installs itself
to `~/.local/bin`, and turns on the background units below.

## Day to day

| Command | What it does |
|---|---|
| `cachyos-setup status` | groups, missing packages, things outside the groups |
| `cachyos-setup review` | sort this machine's extras into groups, ignore them, keep them, or uninstall them |
| `cachyos-setup sync` | `git pull`, then install what the config adds and offer to remove what it dropped |
| `cachyos-setup add-group gaming` | add a group to this machine (then `sync`) |
| `cachyos-setup remove-group gaming` | remove one (then `sync`, which offers to uninstall its packages) |
| `cachyos-setup groups` | list groups and whether they match this hardware |
| `cachyos-setup snapshot` | record extras now (normally automatic) |

Global flags: `-n/--dry-run` prints every command instead of running it; `-y/--yes` skips the
checklists and confirmations.

### What runs by itself

- `cachyos-setup-snapshot.path` watches pacman's database. After each install or removal it
  rewrites `config/hosts/<host>/extra.toml` and commits it locally.
- `cachyos-setup-weekly.timer` also runs `chezmoi re-add`, pushes, and sends a desktop notification
  every week while something needs `review`.

Nothing is installed on other machines until you run `sync` there.

## Group file

```toml
description = "Programming: IDEs, languages, Docker, PostgreSQL"
order = 30                 # install order, lower first
required = false           # true = always installed (core)
packages = ["docker", "postgresql"]
aur = ["clion"]
flatpak = ["com.example.App"]
services = ["postgresql.service"]       # systemctl enable --now
user_services = ["docker.socket"]       # systemctl --user enable --now
user_groups = ["libvirt"]               # usermod -aG
ufw = [                                 # anything `ufw` accepts after its name
  "default deny incoming",
  "allow 53317/tcp comment 'LocalSend'",
  "allow syncthing",                    # app profile
  "allow from 192.168.68.0/22 to any port 4321 proto tcp comment 'astro'",
]

[[appimage]]               # kept in ~/Applications, with a menu entry
name = "antra"
github = "anandprtp/Antra" # latest release asset, or url = "https://..."
asset = "Antra-Linux.AppImage"
match = "antra*"           # how an existing file is recognised (default: <name>*)
args = ""                  # extra arguments for the menu entry

[[pre]]                    # before any package (repos, keys)
[[setup]]                  # after packages, before services start
name = "initialise the PostgreSQL cluster"
root = true                # run through sudo
unless = "sudo test -d /var/lib/postgres/data/base"   # skip when this succeeds (runs as you)
run = "sudo -iu postgres initdb -D /var/lib/postgres/data"

[detect]                   # pre-tick in the installer when all of these match
gpu_vendor = ["amd"]       # amd / nvidia / intel
discrete_gpu = true
chassis = ["desktop"]      # desktop / laptop / other
board = "B650M-A"          # regex on the motherboard name
default = true             # used when there are no conditions
```

Steps without `unless` run once per machine (tracked in `~/.local/state/cachyos-setup/state.toml`).

Files under `config/files/<group>/` are copied to `/` (e.g. `config/files/core/etc/foo.conf` →
`/etc/foo.conf`); the original is kept as `*.cachyos-setup.orig`.

Firewall rules are added by `sync` when missing and never removed. Short and long ufw forms are
treated as the same rule, and comments don't count, so `snapshot` reports only rules that no group
mentions (read from `/etc/ufw/user.rules`); `review` can add those to a group.

`snapshot` also reports AppImages in `~/Applications` that no group describes, and files in `/etc`
that no package owns (your own units, drop-in configs). `review` adds them to a group.

Choosing **Keep on this machine only** in `review` adds the item to `keep` in `host.toml`: it stays in
`extra.toml` (so `sync` still reinstalls it) but is no longer reported as pending. Delete it from `keep`
to have it reviewed again.

`config/ignore.toml` lists packages, AppImages, services, `/etc` files and firewall rules that are never reported (installer and
hardware-specific ones such as GPU drivers, microcode and the bootloader).

## Building

```bash
cmake -S . -B build -G Ninja && cmake --build build
```

C++23, toml++, CLI11 and FTXUI (fetched automatically). `ctest --test-dir build` runs the unit tests
(`tests/test_*.cpp`, doctest) and the integration tests, which run the binary against throwaway repos and
a throwaway `HOME`; run them as your user, not root. CI runs them before uploading the binary.

Pushing a `v*` tag makes GitHub Actions publish the binary as a release asset.
