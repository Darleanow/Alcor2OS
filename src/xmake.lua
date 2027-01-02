option("trace", {default = false, description = "Log every syscall", defines = "SYS_TRACE=1"})

target("kernel")
    set_kind("binary")
    set_default(false)
    set_filename("alcor2.elf")
    set_targetdir("$(builddir)")
    set_toolchains("nasm", "clang")
    set_options("trace")
    add_files("**.c", "**.asm", "../scripts/linker.ld")
    add_includedirs(".", "../include")
    add_defines('ALCOR2_VERSION="$(shell git describe --tags --match v* --always --dirty)"')
    add_cflags("-ffreestanding", "-fno-stack-protector", "-fno-stack-check",
               "-fPIE", "-mno-80387", "-mno-mmx", "-mno-sse", "-mno-sse2", "-mno-red-zone")
    add_ldflags("-fuse-ld=lld", "-nostdlib", "-static-pie",
                "-Wl,-z,max-page-size=0x1000", "-Wl,--build-id=none")
