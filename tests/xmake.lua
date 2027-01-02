-- Unit tests, run on the host by "xmake test"

set_kind("binary")
set_default(false)
set_symbols("debug")
set_optimize("none")
set_targetdir("$(builddir)/tests")
set_rundir("$(projectdir)/tests")
set_policy("build.ccache", false) -- it breaks the paths of the coverage report

-- unit/test_<name>.c. Most include the source they test, these link with it.
local sources = {
    test_ext2_cache  = {"fs/ext2/cache.c"},
    test_ext2_image  = {"fs/ext2/alloc.c", "fs/ext2/blockmap.c", "fs/ext2/cache.c", "fs/ext2/dir.c",
                        "fs/ext2/dir_entry.c", "fs/ext2/file.c", "fs/ext2/inode.c", "fs/ext2/ops.c",
                        "fs/ext2/path.c", "fs/ext2/super.c", "lib/kstdlib.c"},
    test_ext2_path   = {"lib/kstdlib.c"},
    test_ext2_super  = {"lib/kstdlib.c"},
    test_fb_console_terminal = {"kernel/drivers/fb_console/ansi.c", "kernel/drivers/fb_console/api.c",
                                "kernel/drivers/fb_console/atlas.c",
                                "kernel/drivers/fb_console/csi.c", "kernel/drivers/fb_console/grid.c",
                                "kernel/drivers/fb_console/palette.c", "kernel/drivers/fb_console/render.c",
                                "kernel/drivers/fb_console/sgr.c", "lib/kstdlib.c"},
    test_file_cache  = {"fs/file_cache.c"},
    test_gdt         = {"arch/x86_64/gdt.c"},
    test_heap        = {"lib/kstdlib.c"},
    test_idt         = {"arch/x86_64/idt.c"},
    test_kstdlib     = {"lib/kstdlib.c"},
    test_ktermios    = {"kernel/ktermios.c", "lib/kstdlib.c"},
    test_proc        = {"arch/x86_64/fpu.c", "lib/kstdlib.c"},
    test_signal      = {"arch/x86_64/fpu.c", "lib/kstdlib.c"},
    test_tty         = {"kernel/ktermios.c", "lib/kstdlib.c"},
    test_vega        = {"../user/core/vega/*.c", "../user/sdk/vega/*.c"},
    test_vmm         = {"lib/kstdlib.c"}
}

for _, file in ipairs(os.files(path.join(os.scriptdir(), "unit/*.c"))) do
    local name = path.basename(file)
    target(name)
        add_files(file)
        for _, source in ipairs(sources[name] or {}) do
            add_files("../src/" .. source)
        end
        add_includedirs("support", "../include", "../src", "../user/include",
                        "../user/core/vega/include", "../user/sdk/vega/include",
                        "../user/apps/shell/include")
        add_links("cmocka")
        add_cflags("-Wno-unused-parameter", "-fprofile-instr-generate", "-fcoverage-mapping")
        add_ldflags("-fprofile-instr-generate")
        add_runenvs("LLVM_PROFILE_FILE", "$(projectdir)/$(builddir)/coverage/" .. name .. ".profraw")
        add_tests("unit")
end

-- Fleed, compiled like the userland and driven in a terminal by its tests
for _, name in ipairs({"fleed-host", "test_fleed", "test_fleed_session"}) do
    target(name)
        add_cxflags("--config=$(projectdir)/user/clang.cfg")
        add_ldflags("--config=$(projectdir)/user/clang.cfg")
        add_includedirs("../user/apps/fleed/include", "../user/include")
end

target("fleed-host")
    add_files("../user/apps/fleed/src/*.cpp", "../user/lib/grendizer.c", "../user/lib/spazer/*.c")
    add_defines("_XOPEN_SOURCE_EXTENDED")
    add_links("ncursesw", "tinfow")

target("test_fleed")
    add_files("../user/apps/fleed/tests/fleed.cpp",
              "../user/apps/fleed/src/Buffer.cpp", "../user/apps/fleed/src/Input.cpp")
    add_tests("unit", {runargs = "$(projectdir)/$(builddir)/tests/fleed.txt"})

target("test_fleed_session")
    add_deps("fleed-host")
    add_files("../user/apps/fleed/tests/session.cpp")
    add_tests("unit", {runargs = "$(projectdir)/$(builddir)/tests/fleed-host"})
