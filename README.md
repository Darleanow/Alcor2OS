# Alcor2

[![CI](https://github.com/Darleanow/Alcor2OS/actions/workflows/ci.yml/badge.svg)](https://github.com/Darleanow/Alcor2OS/actions/workflows/ci.yml)
[![Release](https://github.com/Darleanow/Alcor2OS/actions/workflows/release.yml/badge.svg)](https://github.com/Darleanow/Alcor2OS/actions/workflows/release.yml)

An x86_64 operating system written from scratch in C. It has its own kernel,
shell and text editor, compiles C and C++ programs by itself, and runs Doom.

![Compiling and running a C program in Alcor2](docs/images/shell.png)

| Fleed, the text editor | Doom |
|---|---|
| ![Fleed](docs/images/fleed.png) | ![Doom](docs/images/doom.png) |

[Website](https://alcor.darleanow.com/) ·
[Code documentation](https://darleanow.github.io/Alcor2OS/docs/) ·
[Test coverage](https://darleanow.github.io/Alcor2OS/coverage/)

## Try it

Download `alcor2.iso` and `disk.img` from the
[latest release](https://github.com/Darleanow/Alcor2OS/releases/latest), then:

```sh
qemu-system-x86_64 -m 2048M -enable-kvm -cpu host -boot order=d \
  -cdrom alcor2.iso -drive file=disk.img,format=raw,if=ide
```

Once in the shell:

```sh
kbd us                                 # keyboard layout: us or fr
cc /home/hi.c -o /tmp/hi && /tmp/hi    # compile and run a program
fleed /home/hi.c                       # edit it
cd /games/doom && ./doom               # with the Freedoom levels
```

## What's inside

**Kernel**
- Processes and threads, with `fork`, `execve`, signals, futexes and pipes
- Virtual memory with one address space per process
- A VFS with ext2, a ramfs and device files
- Linux system call numbers, so that musl runs without a port
- Drivers for ATA disks, PS/2 keyboard and mouse, PCI and the framebuffer,
  with an ANSI terminal

**Userland**
- [Vega](user/sdk/vega/README.md), the shell and its language
- Fleed, a text editor
- `cat`, `cp`, `ls`, `mkdir`, `rm`, `wc` and the other usual commands
- [Grendizer](user/docs/grendizer.md), a library that parses command lines
- `clang` and `lld`, with musl, libc++, ncurses, FreeType and HarfBuzz

Vega looks like bash, with braces instead of `then` and `fi`:

```sh
let name alcor2
fn greet(who) { echo "hi, {who}" }

greet "{name}"
if cd /games { ls } else { echo "no games" }
for f in a b c { echo "{f}" > "/tmp/{f}" }
```

## Build

Alcor2 is built on Linux with clang, lld, nasm and [xmake](https://xmake.io) 3.
On Debian or Ubuntu:

```sh
sudo apt install clang lld llvm libclang-rt-dev nasm make cmake ninja-build \
  git curl unzip xz-utils ncurses-bin xorriso e2fsprogs \
  qemu-system-x86 qemu-system-gui qemu-utils
curl -fsSL https://xmake.io/shget.text | bash
```

Then:

```sh
git clone --recursive https://github.com/Darleanow/Alcor2OS.git
cd Alcor2OS
xmake deps     # download and build the third-party software, once
xmake clang    # optional: the compiler that runs inside Alcor2, 30 to 90 min
xmake run      # build everything and boot in QEMU
```

The first `xmake run` creates `disk.img`. The next ones only update the apps on
it, so the files you made in Alcor2 stay. `xmake disk` starts again from a new
disk, which you need after `xmake clang`.

## Develop

`xmake ci` and the commands below need a few more tools:

```sh
sudo apt install clang-tidy cppcheck libcmocka-dev doxygen graphviz fuse2fs pipx
pipx install --suffix=-21 'clang-format==21.*'
```

| Command | |
|---|---|
| `xmake` | Build `out/alcor2.iso` |
| `xmake run iso -s -S` | Boot and wait for GDB on port 1234 |
| `xmake f --trace=y` | Log every system call, `--trace=n` to stop |
| `xmake mount` | Open `disk.img` in `mnt/`, `xmake umount` to close it |
| `xmake test` | Run the tests, `xmake test test_pmm/*` for one suite |
| `xmake coverage` | Run the tests and write `out/coverage/html` |
| `xmake boot` | Check that the ISO boots, without a window |
| `xmake lint` | Run clang-tidy and cppcheck |
| `xmake fmt` | Format the sources |
| `xmake ci` | Run everything the CI runs, before you push |

Each build updates `compile_commands.json` for clangd. A `v*` tag publishes a
release with the ISO and the disk.

```
src/        kernel: arch, drivers, fs, kernel (processes, system calls), lib, mm
include/    kernel headers
user/
  apps/     shell, fleed and the demos
  bin/      the small commands
  core/     Vega: lexer and parser
  sdk/      Vega: expansion and execution
  lib/      Grendizer, and Spazer for ncurses interfaces
  games/    Doom
  rootfs/   files copied to the disk
tests/      unit tests, run on the host
xmake/      the commands above
scripts/    third-party software, clang and disk image
```
