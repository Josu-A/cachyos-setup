return {
    {
        "folke/snacks.nvim",
        opts = {
            picker = {
                sources = {
                    projects = {
                        -- This just adds top-level directories to search for projects
                        -- Essentially it searches sub-directories for the corresponding default patterns
                        dev = { "~/Projects", "~/Projects/CallOfDuty" },
                        -- this explicitly sets a specific directory that is a project without the
                        -- need to search for a pattern to recognize it
                        projects = {},
                        -- this disables including project directories of recent files
                        recent = false,

                        -- this sets patterns to search for and recognize projects
                        -- Or use the `config` function for a Snacks module to extend directly the default
                        -- values like so
                        config = function(opts, _)
                            vim.list_extend(opts.patterns, { ".jj", "PKGBUILD" })
                        end,
                    },
                },
            },
        },
    },
}
