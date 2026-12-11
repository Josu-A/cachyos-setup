function fastping -d "Live ping monitor with high-resolution braille graph" --argument target interval
    if contains -- $target -h --help
        echo "Usage: fastping [TARGET] [INTERVAL]"
        echo ""
        echo "Options:"
        echo "  -h, --help    Show this help message"
        echo ""
        echo "Arguments:"
        echo "  TARGET        Host or IP address to ping (default: 8.8.8.8)"
        echo "  INTERVAL      Time between pings in seconds (default: 0.2)"
        return 0
    end

    set -q target[1]; or set target 8.8.8.8
    set -q interval[1]; or set interval 0.2

    # Switch to Alt Screen Buffer, hide cursor, enable mouse tracking, and disable echo
    printf "\033[?1049h\033[?25l\033[?1000h\033[?1006h"
    stty -echo 2>/dev/null

    # Restore terminal state on exit
    function _fastping_cleanup --on-event fish_exit
        stty echo 2>/dev/null
        printf "\033[?1006l\033[?1000l\033[?25h\033[?1049l"
    end

    # Trap Ctrl+C (SIGINT) cleanly
    function _fastping_sigint --on-signal INT
        stty echo 2>/dev/null
        printf "\033[?1006l\033[?1000l\033[?25h\033[?1049l"
        functions -e _fastping_cleanup _fastping_sigint
        exit 0
    end

    ping -i $interval $target | awk -v dst="$target" -v interval="$interval" -F'time=' '
    BEGIN {
        min = 999999; max = 0
        chart_h = 7   # Chart height in terminal rows
        sub_h = chart_h * 4  # 4 vertical sub-dots per braille character cell
        hist_count = 0
    }
    /time=/ {
        split($2, a, " ")
        val = a[1] + 0
        if (val < min) min = val
        if (val > max) max = val

        "tput cols" | getline term_cols
        close("tput cols")

        chart_w = term_cols - 10
        if (chart_w < 20) chart_w = 20

        axis_line = ""
        for (i = 1; i <= chart_w; i++) axis_line = axis_line "─"

        # Manage history array with dynamic width adjustments
        if (hist_count < chart_w) {
            hist_count++
            history[hist_count] = val
        } else {
            if (hist_count > chart_w) {
                shift_by = hist_count - chart_w + 1
                for (i = 1; i <= chart_w; i++) {
                    history[i] = history[i + shift_by - 1]
                }
                hist_count = chart_w
            } else {
                for (i = 1; i < chart_w; i++) {
                    history[i] = history[i+1]
                }
            }
            history[chart_w] = val
        }

        # Clear 2D cell grid
        for (r = 1; r <= chart_h; r++) {
            for (c = 1; c <= chart_w; c++) {
                grid[r, c] = 0
            }
        }

        range = (max == min) ? 1 : (max - min)

        # Plot braille dots with vertical line interpolation between steps
        for (x = 1; x <= hist_count; x++) {
            y_sub = int(((history[x] - min) / range) * (sub_h - 1)) + 1
            
            if (x == 1) {
                y_start = y_sub
            } else {
                prev_sub = int(((history[x-1] - min) / range) * (sub_h - 1)) + 1
                y_start = prev_sub
            }

            # Fill intermediate dots for continuous line
            y_min = (y_start < y_sub) ? y_start : y_sub
            y_max = (y_start > y_sub) ? y_start : y_sub

            for (y = y_min; y <= y_max; y++) {
                cell_r = int((y - 1) / 4) + 1
                dot_y = (y - 1) % 4  # 0 to 3 (bottom to top in braille math)
                
                # Bitmask lookup for 2x4 braille dot positions
                # Left column dots: 0->0x1, 1->0x2, 2->0x4, 3->0x40
                if (dot_y == 0) bit = 64
                else if (dot_y == 1) bit = 4
                else if (dot_y == 2) bit = 2
                else bit = 1

                grid[cell_r, x] = or(grid[cell_r, x], bit)
            }
        }

        time_span = chart_w * interval

        out = "\033[H\033[J"
        out = out sprintf("Pinging      : %s\n", dst)
        out = out sprintf("Current Ping : %-15s\n", val " ms")
        out = out sprintf("Min Ping     : %-15s\n", min " ms")
        out = out sprintf("Max Ping     : %-15s\n", max " ms")
        out = out sprintf("────%s\n", axis_line)

        # Render Braille Unicode matrix
        for (r = chart_h; r >= 1; r--) {
            y_label = (r == chart_h) ? sprintf("%4.0fms", max) : ((r == 1) ? sprintf("%4.0fms", min) : "      ")
            row_str = ""
            for (c = 1; c <= chart_w; c++) {
                val_code = grid[r, c]
                if (val_code == 0) {
                    row_str = row_str " "
                } else {
                    # Braille Unicode offset starts at 0x2800
                    row_str = row_str sprintf("%c", 10240 + val_code)
                }
            }
            out = out sprintf("%s │ %s\n", y_label, row_str)
        }

        out = out sprintf("       └%s\n", axis_line)
        out = out sprintf("       <-- Past %g seconds window (%d samples) -->\n", time_span, chart_w)

        printf "%s", out
        fflush()
    }'

    _fastping_cleanup
end

# --- Tab Completions ---
complete -c fastping -f
complete -c fastping -s h -l help -d "Show help menu"
complete -c fastping -n "test (count (commandline -opc)) -eq 1" -a "(__fish_print_hostnames)" -d "Target host or IP"
complete -c fastping -n "test (count (commandline -opc)) -eq 1" -a "8.8.8.8 1.1.1.1 9.9.9.9 google.com" -d "Common target"
complete -c fastping -n "test (count (commandline -opc)) -eq 2" -a "0.1 0.2 0.5 1.0" -d "Ping interval (seconds)"
