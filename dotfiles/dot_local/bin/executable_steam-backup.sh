#!/bin/bash
set -eo pipefail

export LC_ALL=C

HDD_MOUNT="/mnt/hdd"
BACKUP_ROOT="$HDD_MOUNT/backups/steam-settings"
KEEP=3

LOCK_FILE="/tmp/steam-backup.lock"
exec 9>"$LOCK_FILE"
if ! flock -n 9; then
    echo "$(date): Another backup instance is already running, skipping." >>/tmp/steam-backup-error.log
    exit 0
fi

notify() {
    local urgency="$1" title="$2" message="$3" logfile="$4"

    (
        action=$(notify-send \
            -a "Steam Backup" \
            -i steam \
            -n steam \
            -u "$urgency" \
            -A "view=View Log" \
            "$title" "$message")
        if [ "$action" = "view" ] && [ -n "$logfile" ]; then
            xdg-open "$logfile" 2>/dev/null
        fi
    ) &
    disown
}

if ! [[ "$KEEP" =~ ^[0-9]+$ ]] || [ "$KEEP" -lt 1 ]; then
    KEEP=1
fi

# Abort if HDD not mounted
if ! mountpoint -q "$HDD_MOUNT"; then
    echo "$(date): ERROR - $HDD_MOUNT not mounted, backup skipped" >>/tmp/steam-backup-error.log
    notify critical "Steam Backup Failed" "$HDD_MOUNT not mounted." /tmp/steam-backup-error.log
    exit 1
fi

# Auto-detect Steam root
if [ -d "$HOME/.local/share/Steam" ]; then
    STEAM_DIR="$HOME/.local/share/Steam"
elif [ -d "$HOME/.steam/steam" ]; then
    STEAM_DIR="$HOME/.steam/steam"
else
    echo "$(date): ERROR - Steam dir not found, abort."
    notify critical "Steam Backup Failed" "Steam directory not found." /tmp/steam-backup-error.log
    exit 1
fi

TIMESTAMP=$(date +%Y%m%d-%H%M%S)
DEST="$BACKUP_ROOT/$TIMESTAMP"
mkdir -p "$DEST"

core_files=()
[ -f "$STEAM_DIR/config/config.vdf" ] && core_files+=("$STEAM_DIR/./config/config.vdf")
[ -f "$STEAM_DIR/config/loginusers.vdf" ] && core_files+=("$STEAM_DIR/./config/loginusers.vdf")

if [ ${#core_files[@]} -gt 0 ]; then
    rsync -avh --relative "${core_files[@]}" "$DEST/"
else
    echo "$(date): ERROR - Neither config.vdf nor loginusers.vdf found" >>/tmp/steam-backup-error.log
    notify critical "Steam Backup Failed" "Core configuration files are missing." /tmp/steam-backup-error.log
    exit 1
fi

# Grab localconfig.vdf for ALL userdata IDs found (covers multi-account)
found_count=0
# Prevent loop running on literal glob string if folder is empty
shopt -s nullglob
for uid_dir in "$STEAM_DIR"/userdata/*/; do
    uid=$(basename "$uid_dir")
    if [ -f "$uid_dir/config/localconfig.vdf" ]; then
        rsync -avh --relative "$STEAM_DIR/./userdata/$uid/config/localconfig.vdf" "$DEST/"
        found_count=$((found_count + 1))
    fi
done
shopt -u nullglob

if [ "$found_count" -eq 0 ]; then
    echo "$(date): WARNING - no localconfig.vdf found in any userdata folder" >>"$DEST/backup.log"
    notify normal "Steam Backup Warning" "No localconfig.vdf found." "$DEST/backup.log"
    exit 1
else
    echo "$(date): Steam backup done ($found_count localconfig.vdf saved)" >>"$DEST/backup.log"
fi

# --- Verify the new backup actually has content before trusting it enough
#     to prune old ones. Without this, a silently-incomplete backup could
#     rotate out the last good copy. ---
if [ ! -s "$DEST/config/config.vdf" ]; then
    echo "$(date): ERROR - new backup missing/empty config.vdf, refusing to prune old backups" >>/tmp/steam-backup-error.log
    notify critical "Steam Backup Failed" "New backup looks incomplete, old backups kept untouched." /tmp/steam-backup-error.log
    exit 1
fi

# --- Prune old backups, keep last $KEEP ---
# Safety: refuse suspicious roots
case "$BACKUP_ROOT" in
"" | "/" | "/root" | "/home" | "/etc" | "/var" | "/usr" | "/bin" | "/boot")
    echo "$(date): ERROR - refusing to prune suspicious BACKUP_ROOT '$BACKUP_ROOT'" >>/tmp/steam-backup-error.log
    exit 1
    ;;
esac

cd -- "$BACKUP_ROOT"

find . -mindepth 1 -maxdepth 1 -type d \
    -name '[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]-[0-9][0-9][0-9][0-9][0-9][0-9]' \
    -printf '%f\n' |
    sort -r |
    tail -n +"$((KEEP + 1))" |
    xargs -r rm -rf --one-file-system --

notify normal "Steam Backup Succeeded" "Saved $found_count localconfig.vdf + core settings to $TIMESTAMP" "$DEST/backup.log"
