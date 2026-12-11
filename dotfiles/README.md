# Dotfiles (chezmoi source)

`cachyos-setup install` points chezmoi here (`~/.config/chezmoi/chezmoi.toml` → `sourceDir`) and runs
`chezmoi apply`. The weekly timer runs `chezmoi re-add` and commits this folder, so settings you
change in place are captured.

What's here: fish, git, environment.d, alacritty, micro, nvim, btop, broot, MangoHud, zed,
EasyEffects, Konsole profiles, KDE (theme, shortcuts, KWin, input, Dolphin, Kate, Kvantum,
autostart), default apps, and your own systemd user units (ProtonPlus, Steam backup, Syncthing).

Only on the desktop (see `.chezmoiignore`): Steam backup and the Syncthing override (they need its
`/mnt/hdd`), the panel layout, the monitor layout, and the OpenRGB/CoolerControl/headset autostarts.

Add more:

```bash
chezmoi add ~/.config/some-app/config.toml
chezmoi add --encrypt ~/.ssh/config      # secrets: needs an age key, keep it in your password manager
```

Files with per-machine differences: rename to `*.tmpl` and use
`{{ if eq .chezmoi.hostname "CachyJosu" }}`.
