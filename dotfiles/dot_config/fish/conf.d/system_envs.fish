# Point ssh to the agent socket managed by the user's systemd
# instead of the default.
set -gx SSH_AUTH_SOCK $XDG_RUNTIME_DIR/ssh-agent.socket

# Use the rootless Docker socket in XDG_RUNTIME_DIR instead of the default
# /var/run/docker.sock.
set -gx DOCKER_HOST unix://$XDG_RUNTIME_DIR/docker.sock

# Point the Lazbuild options to the correct Lazarus directory and specify the
# Qt6 widgetset.
set -gx LAZBUILDOPTS '--lazarusdir=/usr/lib/lazarus --ws=qt6'

# Set default editor to nvim for git and other tools
set -gx EDITOR nvim

# Force Proton and SDL games to stick to DP-2
#set -gx SDL_VIDEO_FULLSCREEN_DISPLAY 0
#set -gx DISPLAY_PRIMARY 1
