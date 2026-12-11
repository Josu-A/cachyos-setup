function extract
    # Define the accepted options (-h and --help)
    argparse h/help -- $argv
    or return 1


    # If -h or --help was passed, print help text and exit the function
    if set -q _flag_help
        echo "Usage: extract <archive_file>"
        echo "Extracts common archive types into a dedicated folder."
        echo ""
        echo "Options:"
        echo "  -h, --help    Show this help message"
        return 0
    end

    # Ensure a file argument was actually provided
    if test (count $argv) -eq 0
        echo "Error: Please specify a file to extract."
        echo "Run 'extract --help' for more information."
        return 1
    end


    if test -f "$argv[1]"
        set -l filename (basename "$argv[1]")
	set -l foldername (string replace -r '\.(tar\.(bz2|gz|xz|Z)|taz|tb2|tbz2?|tgz|txz|zip)$' '' -- "$filename")
	set -l fullpath (realpath "$argv[1]")
        set -l didfolderexist false

        if test -d "$foldername"
            set didfolderexist true
            read -n 1 -P "$foldername already exists, do you want to overwrite it? (y/n) " REPLY
            echo
            if string match -qr '^[Nn]$' -- "$REPLY"
                return
            end
        end

        mkdir -p "$foldername" && cd "$foldername"

        switch "$filename"
            case '*.tar.bz2' '*.tb2' '*.tbz' '*.tbz2'
                tar xjf "$fullpath"
            case '*.tar.gz' '*.tar.Z' '*.taz' '*.tgz'
                tar xzf "$fullpath"
            case '*.tar.xz' '*.txz'
                tar Jxvf "$fullpath"
            case '*.tar'
                tar xf "$fullpath"
            case '*.zip'
                unzip "$fullpath"
            case '*'
                echo "'$argv[1]' cannot be extracted via extract()"
                cd ..
                if test "$didfolderexist" = false
                    rm -r "$foldername"
                end
        end
    else
        echo "'$filename' is not a valid file"
    end
end
