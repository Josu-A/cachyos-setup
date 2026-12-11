#!/usr/bin/env fish
#
# wine-create-shortcut.fish
#
# Extracts the icon(s) embedded in a Windows .exe, installs each resolution
# into the user's hicolor icon theme, prompts (via zenity) for the exe file
# itself, an application category, and a display name, then writes a
# .desktop launcher under ~/.local/share/applications/wine/Programs/.
#
# Usage:
#   wine-create-shortcut.fish                 # opens a file picker for the exe
#   wine-create-shortcut.fish "/path/to/App.exe"  # skips the picker
#
# Requires: icoutils (wrestool, icotool), zenity

function slugify -a input
    # lowercase, spaces/underscores -> dashes, strip anything not a-z0-9-
    echo $input \
        | string lower \
        | string replace -ra '[\s_]+' - \
        | string replace -ra '[^a-z0-9-]' '' \
        | string replace -ra -- '-+' - \
        | string trim -c -
end

function wine-create-shortcut
    if test (count $argv) -gt 1
        echo "Usage: wine-create-shortcut.fish [path-to-exe]" >&2
        echo "  If no path is given, a file picker will open." >&2
        return 1
    end

    for tool in wrestool icotool zenity convert
        if not type -q $tool
            echo "Error: '$tool' not found. Install icoutils, imagemagick and zenity first." >&2
            return 1
        end
    end

    set -l exe_path

    if test (count $argv) -eq 1
        set exe_path $argv[1]
    else
        # --- Prompt for the exe via a GUI file picker -------------------------
        set exe_path (zenity --file-selection \
            --title="Select a Windows executable" \
            --file-filter="Executables | *.exe *.EXE" \
            --file-filter="All files | *")

        if test -z "$exe_path"
            echo "No file selected, aborting." >&2
            return 1
        end
    end

    if not test -f "$exe_path"
        echo "Error: exe not found: $exe_path" >&2
        return 1
    end

    # --- Prompt for category -------------------------------------------------
    set -l categories AudioVideo Audio Video Development Education Game \
        Graphics Network Office Settings System Utility

    set -l radiolist_args
    for c in $categories
        if test "$c" = Utility
            set -a radiolist_args TRUE $c
        else
            set -a radiolist_args FALSE $c
        end
    end

    set -l category (zenity --list --radiolist \
        --title="wine-create-shortcut" \
        --text="Select a Category:" \
        --width=420 --height=480 \
        --column="Pick" --column="Categories" \
        $radiolist_args)

    if test -z "$category"
        echo "No category selected, aborting." >&2
        return 1
    end

    # --- Prompt for display name ---------------------------------------------
    set -l default_name (string replace -r '\.[Ee][Xx][Ee]$' '' (basename "$exe_path"))

    set -l display_name (zenity --entry \
        --title="wine-create-shortcut" \
        --text="Enter a name for your shortcut" \
        --entry-text="$default_name")

    if test -z "$display_name"
        echo "No name entered, aborting." >&2
        return 1
    end

    set -l icon_name (slugify "$display_name")

    if test -z "$icon_name"
        echo "Error: couldn't derive a valid icon name from '$display_name'." >&2
        return 1
    end

    # --- Extract and install icon into the hicolor theme ---------------------
    set -l icon_theme_root "$HOME/.local/share/icons/hicolor"
    set -l work_dir (mktemp -d)

    if test -z "$work_dir"
        echo "Error: could not create temp directory" >&2
        return 1
    end

    set -l ico_file "$work_dir/$icon_name.ico"

    echo "Extracting icon resources from '$exe_path'..."
    wrestool -x -t14 -o "$ico_file" "$exe_path"

    if not test -f "$ico_file"
        echo "Error: wrestool failed to extract any icon group from the exe." >&2
        rm -rf "$work_dir"
        return 1
    end

    echo "Decoding icon sizes..."
    pushd "$work_dir" >/dev/null
    icotool -x -o . "$ico_file"
    popd >/dev/null

    set -l pngs "$work_dir"/*.png

    if test (count $pngs) -eq 0
        echo "Error: no PNGs were produced from the ico file." >&2
        rm -rf "$work_dir"
        return 1
    end

    # A single WxH size (e.g. 16x16) can appear multiple times at different
    # color depths (4-bit, 8-bit, 32-bit...). Keep only the highest-depth
    # PNG for each size.
    set -l best_dims
    set -l best_depths

    for png in $pngs
        set -l base (basename "$png")
        set -l match (echo "$base" | string match -r '_(\d+x\d+)x(\d+)\.png$')

        if test -z "$match"
            continue
        end

        set -l dims $match[2]
        set -l depth $match[3]

        set -l idx (contains -i -- "$dims" $best_dims)

        if test -z "$idx"
            set -a best_dims "$dims"
            set -a best_depths "$depth"
        else if test "$depth" -gt "$best_depths[$idx]"
            set best_depths[$idx] "$depth"
        end
    end

    set -l installed_count 0
    set -l largest_src
    set -l largest_px 0

    for i in (seq (count $best_dims))
        set -l dims $best_dims[$i]
        set -l depth $best_depths[$i]

        set -l pattern "*_"$dims"x"$depth".png"
        set -l src (string match -- "$pattern" $pngs)

        if test -z "$src"
            continue
        end

        set -l dest_dir "$icon_theme_root/$dims/apps"
        mkdir -p "$dest_dir"
        cp "$src[1]" "$dest_dir/$icon_name.png"
        echo "Installed $dims ($depth-bit, best available) -> $dest_dir/$icon_name.png"
        set installed_count (math $installed_count + 1)

        # Track the largest icon extracted, so we can downscale it to fill
        # in any "standard" sizes the exe didn't already provide.
        set -l w (string split x "$dims")[1]
        if test "$w" -gt "$largest_px"
            set largest_px $w
            set largest_src "$src[1]"
        end
    end

    if test $installed_count -eq 0
        echo "Error: no icons were installed." >&2
        rm -rf "$work_dir"
        return 1
    end

    # Some exes only embed one or two unusual sizes (e.g. just 512x512).
    # Not every hicolor theme package declares every size in its
    # index.theme, so icon lookups can silently fail if we only install
    # what the exe happened to include. Fill in the "standard" sizes that
    # are reliably present on every desktop by downscaling from the
    # largest icon we extracted.
    set -l standard_sizes 16 22 24 32 48 64 128 256

    for size in $standard_sizes
        set -l dims "$size"x"$size"

        if contains -- "$dims" $best_dims
            continue
        end

        if test "$size" -gt "$largest_px"
            continue
        end

        set -l dest_dir "$icon_theme_root/$dims/apps"
        mkdir -p "$dest_dir"
        convert "$largest_src" -resize "$dims" "$dest_dir/$icon_name.png"
        echo "Generated $dims from largest available icon ($largest_px""x$largest_px) -> $dest_dir/$icon_name.png"
    end

    rm -rf "$work_dir"

    # --- Write the .desktop file ----------------------------------------------
    set -l desktop_dir "$HOME/.local/share/applications/wine/Programs"
    mkdir -p "$desktop_dir"

    set -l desktop_file "$desktop_dir/$icon_name.desktop"
    set -l abs_exe_path (realpath "$exe_path")

    printf '%s\n' \
        "[Desktop Entry]" \
        "Name=$display_name" \
        "Comment=Launch $display_name via Wine" \
        "Exec=wine \"$abs_exe_path\"" \
        "Icon=$icon_name" \
        "Terminal=false" \
        "Type=Application" \
        "Categories=$category;" >"$desktop_file"

    chmod +x "$desktop_file"
    echo "Created desktop entry -> $desktop_file"

    # --- Refresh caches ---------------------------------------------------------
    echo "Refreshing icon and desktop caches..."
    if type -q gtk-update-icon-cache
        gtk-update-icon-cache "$icon_theme_root" ^/dev/null
    end

    if type -q update-desktop-database
        update-desktop-database "$HOME/.local/share/applications" ^/dev/null
    end

    if type -q kbuildsycoca6
        kbuildsycoca6 --noincremental
    else if type -q kbuildsycoca5
        kbuildsycoca5 --noincremental
    end

    echo "Done. '$display_name' installed as icon/shortcut '$icon_name' in category '$category'."

    zenity --info \
        --title="wine-create-shortcut" \
        --text="'$display_name' was created successfully.\n\nYou should now find it in your application menu under '$category'." \
        --width=320
end

wine-create-shortcut $argv
