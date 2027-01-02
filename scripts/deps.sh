#!/bin/sh
# Download and build the third-party software in thirdparty/. The libraries of
# the userland go in thirdparty/sysroot. What is already there is skipped:
# delete it to build it again.

set -eu
cd "$(dirname "$0")/.."

CONFIG=--config=$PWD/user/clang.cfg
export CC="clang $CONFIG" CXX="clang++ $CONFIG" CFLAGS=-O2

mkdir -p thirdparty
cd thirdparty
export DESTDIR="$PWD/sysroot"
LIB=$DESTDIR/usr/lib
JOBS=$(nproc)

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# download <file> <sha256> <url>...: keep the first copy with the right content
download()
{
  echo "$1"
  file=$WORK/$1
  sum=$2
  shift 2
  for url; do
    curl -fsSL --retry 3 -o "$file" "$url" &&
      echo "$sum  $file" | sha256sum --check --status && return
    echo "bad download: $url" >&2
  done
  return 1
}

# extract <file> <directory>
extract()
{
  mkdir "$2"
  tar xf "$WORK/$1" -C "$2" --strip-components=1
}

# Bootloader
if [ ! -x limine/limine ]; then
  git clone -q --depth=1 --branch=v9.x-binary \
    https://github.com/limine-bootloader/limine.git
  make -C limine CC=clang
fi

# Font of the console
if [ ! -d firacode ]; then
  download firacode.zip \
    0949915ba8eb24d89fd93d10a7ff623f42830d7c5ffc3ecbf960e4ecad3e3e79 \
    https://github.com/tonsky/FiraCode/releases/download/6.2/Fira_Code_v6.2.zip
  unzip -q -j "$WORK/firacode.zip" ttf/FiraCode-Regular.ttf -d firacode
fi

# C library
if [ ! -f "$LIB/libc.a" ]; then
  download musl.tar.gz \
    a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4 \
    https://musl.libc.org/releases/musl-1.2.5.tar.gz \
    https://sources.buildroot.net/musl/musl-1.2.5.tar.gz
  extract musl.tar.gz "$WORK/musl"
  cd "$WORK/musl"
  ./configure --target=x86_64-linux-musl --prefix=/usr --disable-shared \
    AR=ar RANLIB=ranlib >/dev/null
  make -j"$JOBS" install >/dev/null
  cd - >/dev/null
fi

# Linux headers: <linux/...> and <asm/...>
if [ ! -d "$DESTDIR/usr/include/linux" ]; then
  download linux-headers.tar.xz \
    dc7abf734487553644258a3822cfd429d74656749e309f2b25f09f4282e05588 \
    https://github.com/sabotage-linux/kernel-headers/releases/download/v4.19.88-2/linux-headers-4.19.88-2.tar.xz
  extract linux-headers.tar.xz "$WORK/linux-headers"
  make -C "$WORK/linux-headers" ARCH=x86_64 prefix=/usr install >/dev/null
fi

# LLVM's sources, for the C++ library and for clang.sh
if [ ! -d llvm-src ]; then
  download llvm.tar.xz \
    0b58557a6d32ceee97c8d533a59b9212d87e0fc4d2833924eb6c611247db2f2a \
    https://github.com/llvm/llvm-project/releases/download/llvmorg-18.1.8/llvm-project-18.1.8.src.tar.xz
  extract llvm.tar.xz llvm-src
fi

# C++ library. CMake cannot link a test program before it exists.
if [ ! -f "$LIB/libc++.a" ]; then
  echo libc++
  cmake -S llvm-src/runtimes -B "$WORK/libcxx" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_ASM_FLAGS="$CONFIG" \
    -DCMAKE_C_COMPILER_WORKS=ON \
    -DCMAKE_CXX_COMPILER_WORKS=ON \
    -DLLVM_ENABLE_RUNTIMES='libunwind;libcxxabi;libcxx' \
    -DLLVM_INCLUDE_TESTS=OFF \
    -DLIBUNWIND_ENABLE_SHARED=OFF \
    -DLIBUNWIND_USE_COMPILER_RT=ON \
    -DLIBCXXABI_ENABLE_SHARED=OFF \
    -DLIBCXXABI_USE_COMPILER_RT=ON \
    -DLIBCXXABI_USE_LLVM_UNWINDER=ON \
    -DLIBCXX_ENABLE_SHARED=OFF \
    -DLIBCXX_ENABLE_STATIC_ABI_LIBRARY=ON \
    -DLIBCXX_HAS_MUSL_LIBC=ON \
    -DLIBCXX_INCLUDE_BENCHMARKS=OFF \
    -DLIBCXX_USE_COMPILER_RT=ON >/dev/null
  cmake --build "$WORK/libcxx" --target install >/dev/null
fi

# Terminal library
if [ ! -f "$LIB/libncursesw.a" ]; then
  download ncurses.tar.gz \
    6931283d9ac87c5073f30b6290c4c75f21632bb4fc3603ac8100812bed248159 \
    https://invisible-mirror.net/archives/ncurses/ncurses-6.4.tar.gz \
    https://ftp.gnu.org/gnu/ncurses/ncurses-6.4.tar.gz
  extract ncurses.tar.gz "$WORK/ncurses"
  cd "$WORK/ncurses"
  ./configure --host=x86_64-linux-musl --prefix=/usr --with-build-cc=clang \
    --without-ada --without-cxx --without-cxx-binding --without-debug \
    --without-manpages --without-progs --without-tests \
    --enable-widec --enable-overwrite --with-termlib \
    --with-fallbacks=xterm-256color,vt100 \
    --with-default-terminfo-dir=/usr/share/terminfo >/dev/null
  make -j"$JOBS" >/dev/null
  make install >/dev/null
  cd - >/dev/null
fi

# Font rendering
if [ ! -f "$LIB/libfreetype.a" ]; then
  download freetype.tar.xz \
    0550350666d427c74daeb85d5ac7bb353acba5f76956395995311a9c6f063289 \
    https://download.savannah.gnu.org/releases/freetype/freetype-2.13.3.tar.xz
  extract freetype.tar.xz "$WORK/freetype"
  cd "$WORK/freetype"
  ./configure --host=x86_64-linux-musl --prefix=/usr --disable-shared \
    --without-zlib --without-bzip2 --without-png --without-brotli \
    --without-harfbuzz >/dev/null
  make -j"$JOBS" install >/dev/null
  cd - >/dev/null
fi

# Text shaping: harfbuzz.cc includes the whole library.
if [ ! -f "$LIB/libharfbuzz.a" ]; then
  download harfbuzz.tar.xz \
    109501eaeb8bde3eadb25fab4164e993fbace29c3d775bcaa1c1e58e2f15f847 \
    https://github.com/harfbuzz/harfbuzz/releases/download/8.3.0/harfbuzz-8.3.0.tar.xz
  extract harfbuzz.tar.xz "$WORK/harfbuzz"
  $CXX -O2 -DHAVE_FREETYPE=1 -DHAVE_PTHREAD=1 \
    -I"$DESTDIR/usr/include/freetype2" \
    -c "$WORK/harfbuzz/src/harfbuzz.cc" -o "$WORK/harfbuzz.o"
  mkdir -p "$DESTDIR/usr/include/harfbuzz"
  cp "$WORK"/harfbuzz/src/hb*.h "$DESTDIR/usr/include/harfbuzz"
  ar rcs "$LIB/libharfbuzz.a" "$WORK/harfbuzz.o"
fi
