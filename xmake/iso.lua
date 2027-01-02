-- "xmake" builds out/alcor2.iso, "xmake run" boots it with disk.img.
-- Arguments go to QEMU: "xmake run iso -s -S" waits for GDB.

target("iso")
    set_kind("phony")
    add_deps("kernel", "userland")

    on_build(function ()
        os.tryrm("out/iso")
        os.cp("out/alcor2.elf", "out/iso/boot/")
        os.cp("out/user/bin/*.elf", "out/iso/boot/bin/")
        os.cp("out/user/apps/shell.elf", "out/iso/boot/bin/")
        os.cp("thirdparty/limine/limine-bios.sys", "out/iso/boot/limine/")
        os.cp("thirdparty/limine/limine-*-cd.bin", "out/iso/boot/limine/")
        os.cp("thirdparty/limine/BOOT*.EFI", "out/iso/EFI/BOOT/")

        -- The kernel mounts the programs listed in limine.conf on /init.
        local config = io.readfile("scripts/limine.conf")
        for _, program in ipairs(os.files("out/iso/boot/bin/*.elf")) do
            config = config .. "\n    module_path: boot():/boot/bin/" .. path.filename(program)
        end
        io.writefile("out/iso/boot/limine/limine.conf", config .. "\n")

        os.run([[xorriso -as mkisofs -o out/alcor2.iso
            -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table
            --efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image
            --protective-msdos-label out/iso]])
        os.run("thirdparty/limine/limine bios-install out/alcor2.iso")
    end)

    -- Put the latest apps and Grendizer on the disk, keep the files made inside Alcor2.
    before_run(function ()
        if not os.isfile("disk.img") then
            os.exec("scripts/disk.sh")
        end
        os.run("qemu-io -f raw -c quit disk.img") -- fails when another QEMU uses the disk

        local files = {
            ["/usr/include/grendizer.h"] = "user/include/grendizer.h",
            ["/usr/lib/libgrendizer.a"] = "out/user/lib/libgrendizer.a"
        }
        for _, app in ipairs(os.files("out/user/apps/*.elf")) do
            files["/bin/" .. path.basename(app)] = app
        end
        local commands = ""
        for target, source in pairs(files) do
            commands = commands .. format("rm %s\nwrite %s %s\n", target, source, target)
        end
        io.writefile("out/disk-update", commands)
        os.run("/usr/sbin/debugfs -w -f out/disk-update disk.img")
    end)

    on_run(function ()
        import("core.base.option")

        local qemu = os.argv([[-m 2048M -cpu max -accel kvm -accel tcg
            -cdrom out/alcor2.iso -boot order=d
            -drive file=disk.img,format=raw,if=ide,cache=writeback
            -display gtk,grab-on-hover=on,zoom-to-fit=off -debugcon stdio]])

        -- XWayland keeps the pointer inside the window, native Wayland does not.
        os.execv("qemu-system-x86_64", table.join(qemu, option.get("arguments") or {}),
                 {envs = {GDK_BACKEND = "x11", WAYLAND_DISPLAY = ""}})
    end)
