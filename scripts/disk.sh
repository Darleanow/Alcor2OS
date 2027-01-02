#!/bin/sh
# Build disk.img: the apps, and a C/C++ compiler to use inside Alcor2.

set -eu
cd "$(dirname "$0")/.."

CLANG=thirdparty/clang-install/usr
DISK=out/disk

rm -rf $DISK
mkdir -p $DISK/bin $DISK/tmp $DISK/games/doom

# Apps
cp -r user/rootfs/. $DISK
cp thirdparty/firacode/FiraCode-Regular.ttf $DISK/bin
for app in out/user/apps/*.elf; do
  cp "$app" "$DISK/bin/$(basename "$app" .elf)"
done
cp out/user/games/doom.elf $DISK/games/doom/doom
cp user/games/doom/src/default.cfg $DISK/games/doom
for wad in user/games/doom/wads/*; do
  cp "$wad" "$DISK/games/doom/$(basename "$wad" | tr '[:upper:]' '[:lower:]')"
done

# Headers and libraries
cp -r thirdparty/sysroot/usr $DISK
cp user/include/grendizer.h $DISK/usr/include
cp out/user/lib/libgrendizer.a $DISK/usr/lib
ln -s libncursesw.a $DISK/usr/lib/libncurses.a
ln -s libtinfow.a $DISK/usr/lib/libtinfo.a
nasm -f elf64 user/crt/crt0.asm -o $DISK/usr/lib/crt1.o

# Compiler: cc (user/bin/cc.c) runs clang.real with the right options.
if [ -d $CLANG ]; then
  strip $CLANG/bin/clang -o $DISK/bin/clang.real
  strip $CLANG/bin/lld -o $DISK/bin/lld
  cp -r $CLANG/lib/clang $DISK/usr/lib
  mkdir -p $DISK/usr/lib/clang/18/lib/linux
  RT=$(clang --print-resource-dir)/lib/linux
  cp "$RT"/libclang_rt.builtins-x86_64.a "$RT"/clang_rt.crt*-x86_64.o $DISK/usr/lib/clang/18/lib/linux
  cp out/user/bin/cc.elf $DISK/bin/cc
  for name in clang clang++ c++ cxx; do ln -s cc $DISK/bin/$name; done
  for name in ld ld.lld; do ln -s lld $DISK/bin/$name; done
fi

rm -f disk.img
/usr/sbin/mke2fs -q -t ext2 -L ALCOR2 -E root_owner="$(id -u):$(id -g)" -d $DISK disk.img 1G
