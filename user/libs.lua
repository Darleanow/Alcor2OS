-- Libraries

target("crt")
    set_kind("object")
    add_files("crt/alcor2_stdio_tty.c")

target("grendizer")
    set_kind("static")
    set_targetdir("$(builddir)/user/lib")
    add_files("lib/grendizer.c")

target("vega-lang")
    set_kind("static")
    add_files("core/vega/*.c", "sdk/vega/*.c")
    add_includedirs("core/vega/include", "sdk/vega/include", {public = true})

target("spazer")
    set_kind("static")
    add_files("lib/spazer/*.c")
    add_defines("_XOPEN_SOURCE_EXTENDED", {public = true})
    add_links("ncursesw", "tinfow", {public = true})
