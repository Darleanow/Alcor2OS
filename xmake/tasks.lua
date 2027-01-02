-- The commands besides "xmake", "xmake run" and "xmake test"

task("deps")
    set_menu {usage = "xmake deps", description = "Build the third-party software"}
    on_run(function () os.exec("scripts/deps.sh") end)

task("clang")
    set_menu {usage = "xmake clang", description = "Build the compiler that runs inside Alcor2"}
    on_run(function () os.exec("scripts/clang.sh") end)

task("disk")
    set_menu {usage = "xmake disk", description = "Rebuild disk.img from scratch"}
    on_run(function ()
        os.exec("xmake build userland")
        os.exec("scripts/disk.sh")
    end)

task("mount")
    set_menu {usage = "xmake mount", description = "Mount disk.img on mnt/"}
    on_run(function ()
        os.mkdir("mnt")
        os.exec("fuse2fs disk.img mnt")
    end)

task("umount")
    set_menu {usage = "xmake umount", description = "Unmount mnt/"}
    on_run(function ()
        os.exec("fusermount -u mnt")
        os.rmdir("mnt")
    end)

task("fmt")
    set_menu {
        usage = "xmake fmt [--check]",
        description = "Format the sources",
        options = {{nil, "check", "k", nil, "Fail on a badly formatted file, change nothing"}}
    }
    on_run(function ()
        import("core.base.option")
        local files = os.iorun("git ls-files -co --exclude-standard src/*.[ch] include/*.h user/*.[ch] user/*.[ch]pp")
        os.exec("clang-format-21 " .. (option.get("check") and "--dry-run --Werror " or "-i ") .. files)
    end)

task("lint")
    set_menu {usage = "xmake lint", description = "Run clang-tidy and cppcheck"}
    on_run(function ()
        os.exec("xmake project -k compile_commands --lsp=clangd")
        os.run([[run-clang-tidy -quiet "/(src|user)/(?!games/doom/doomgeneric/).*[.](c|cpp)$"]])
        os.exec([[cppcheck -j%d --quiet --error-exitcode=1 --enable=all --inconclusive --inline-suppr
            --suppress=missingIncludeSystem --suppress=unusedFunction --suppress=checkersReport
            -Iinclude -Iuser/include -Iuser/core/vega/include -Iuser/sdk/vega/include
            -Iuser/apps/shell/include -Iuser/games/doom/doomgeneric/doomgeneric
            -iuser/games/doom/doomgeneric src user]], os.cpuinfo("ncpu"))
    end)

task("boot")
    set_menu {usage = "xmake boot", description = "Check that the ISO boots, without a window"}
    on_run(function ()
        import("core.base.process")
        local log = "out/boot.log"
        io.writefile(log, "")
        local qemu = process.open("qemu-system-x86_64 -m 512M -cpu max -accel kvm -accel tcg "
            .. "-cdrom out/alcor2.iso -display none -debugcon file:" .. log)

        local seconds = 0
        repeat
            seconds = seconds + 1
            local exited = qemu:wait(1000) ~= 0
            local output = io.readfile(log)
        until exited or seconds == 60 or output:find("Starting /init") or output:find("PANIC")
        qemu:wait(2000) -- the shell may still crash

        qemu:kill()
        qemu:close()
        local output = io.readfile(log)
        if output:find("PANIC") or not output:find("Starting /init") then
            raise("Alcor2 did not boot, see " .. log)
        end
        print("Alcor2 boots")
    end)

task("coverage")
    set_menu {usage = "xmake coverage", description = "Run the tests, write out/coverage/html"}
    on_run(function ()
        os.tryrm("out/coverage")
        os.exec("xmake test")

        -- The LLVM tools have to match the clang that built the tests.
        local llvm = path.directory((os.iorun("clang --print-prog-name=llvm-cov")))
        local cov = path.join(llvm, "llvm-cov")
        local profiles = os.files("out/coverage/*.profraw")
        os.execv(path.join(llvm, "llvm-profdata"),
                 table.join("merge", "-o", "out/coverage/all.profdata", profiles))

        local args = {"-instr-profile=out/coverage/all.profdata"}
        for _, profile in ipairs(profiles) do
            table.join2(args, "-object", "out/tests/" .. path.basename(profile))
        end
        table.join2(args, "-sources", os.files("src/**.c"), os.files("user/**.c|games/**"))

        os.runv(cov, table.join("show", "-format=html", "-output-dir=out/coverage/html",
                                "-show-branches=count", "-project-title=Alcor2OS", args))
        os.execv(cov, table.join("export", "-format=lcov", args), {stdout = "out/coverage/lcov.info"})
        os.execv(cov, table.join("report", args), {stdout = "out/coverage/coverage.txt"})
        print(io.readfile("out/coverage/coverage.txt"):match("TOTAL.*"))
    end)

task("ci")
    set_menu {usage = "xmake ci", description = "Run everything the CI runs"}
    on_run(function ()
        os.exec("xmake fmt --check")
        os.exec("xmake lint")
        os.exec("xmake")
        os.exec("xmake boot")
        os.exec("xmake coverage")
        os.execv("doxygen", {"-q", "docs/Doxyfile"}, {stderr = "out/doxygen.log"})
    end)
