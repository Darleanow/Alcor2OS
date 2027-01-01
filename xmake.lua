set_project("alcor2")
set_xmakever("3.0.0")
set_config("builddir", "out")

add_rules("mode.debug") -- "xmake f -m debug" adds the debug symbols
add_rules("plugin.compile_commands.autoupdate", {outputdir = ".", lsp = "clangd"}) -- for clangd
set_toolchains("clang", "nasm")
set_languages("gnu11", "gnuxx17")
set_warnings("all", "extra", "error")
set_optimize("faster")
set_policy("run.autobuild", true)            -- "xmake run" builds first
set_policy("check.auto_ignore_flags", false) -- an unknown flag is an error

includes("src", "user", "tests")
includes("xmake/*.lua")
