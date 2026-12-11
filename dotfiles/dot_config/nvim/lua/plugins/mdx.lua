return {
    "neovim/nvim-lspconfig",
    opts = {
        servers = {
            mdx_analyzer = {
                init_options = {
                    typescript = { enabled = true },
                },
            },
        },
    },
}
