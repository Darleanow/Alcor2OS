-- Programs

set_kind("binary")
set_extension(".elf")
set_targetdir("$(builddir)/user/apps")
add_deps("crt", "grendizer")

target("shell")
    add_files("apps/shell/main.c", "apps/shell/platform/*.c")
    add_includedirs("apps/shell/include")
    add_sysincludedirs("../thirdparty/sysroot/usr/include/freetype2")
    add_defines("_XOPEN_SOURCE_EXTENDED")
    add_links("freetype", "ncursesw", "tinfow")
    add_deps("vega-lang")
    add_defines('ALCOR2_VERSION="$(shell git describe --tags --match v* --always --dirty)"')

target("init")
    set_targetdir("$(builddir)/user/bin")
    add_files("init/main.c")

target("vega")
    add_files("apps/vega/*.c")
    add_deps("vega-lang")

target("hello-cpp")
    add_files("apps/hello-cpp/main.cpp")

target("fleed")
    add_files("apps/fleed/src/*.cpp")
    add_includedirs("apps/fleed/include")
    add_deps("spazer")

target("font-demo")
    add_files("apps/font-demo/main.cpp")
    add_sysincludedirs("../thirdparty/sysroot/usr/include/freetype2",
                       "../thirdparty/sysroot/usr/include/harfbuzz")
    add_links("harfbuzz", "freetype")

target("doom")
    set_targetdir("$(builddir)/user/games")
    add_files("games/doom/src/*.c")
    -- The engine, without the platform backends that src/ replaces
    add_files("games/doom/doomgeneric/doomgeneric/*.c|doomgeneric_*.c|gusconf.c|i_allegro*.c|i_sdl*.c|i_sound.c|icon.c",
              {warnings = "none"})
    add_includedirs("games/doom/src")
    add_sysincludedirs("games/doom/doomgeneric/doomgeneric")
    add_defines("DOOMGENERIC_RESX=320", "DOOMGENERIC_RESY=200")

-- user/bin: one program per file
local tools = {"cat", "cc", "cp", "echo", "kbd", "ls", "mkdir", "pwd", "rm", "rmdir", "touch", "wc"}
for _, name in ipairs(tools) do
    target(name)
        set_targetdir("$(builddir)/user/bin")
        add_files("bin/" .. name .. ".c")
end

target("userland")
    set_kind("phony")
    add_deps("shell", "init", "vega", "hello-cpp", "fleed", "font-demo", "doom", tools)
