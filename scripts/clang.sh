#!/bin/sh
# Build the static clang and lld that run inside Alcor2: 30 to 90 minutes.
# Optional, needs scripts/deps.sh first.

set -eu
cd "$(dirname "$0")/../thirdparty"

export CC="clang --config=$PWD/../user/clang.cfg"
export CXX="clang++ --config=$PWD/../user/clang.cfg"

cmake -S llvm-src/llvm -B llvm-build -G Ninja \
  -DCMAKE_BUILD_TYPE=MinSizeRel \
  -DCMAKE_INSTALL_PREFIX=/usr \
  -DLLVM_HOST_TRIPLE=x86_64-linux-musl \
  -DLLVM_TARGETS_TO_BUILD=X86 \
  -DLLVM_ENABLE_PROJECTS='clang;lld' \
  -DLLVM_BUILD_STATIC=ON \
  -DLLVM_ENABLE_ZLIB=OFF \
  -DLLVM_ENABLE_ZSTD=OFF \
  -DLLVM_ENABLE_LIBXML2=OFF \
  -DLLVM_ENABLE_TERMINFO=OFF \
  -DLLVM_ENABLE_LIBEDIT=OFF \
  -DLLVM_INCLUDE_TESTS=OFF \
  -DLLVM_INCLUDE_EXAMPLES=OFF \
  -DLLVM_INCLUDE_BENCHMARKS=OFF \
  -DCLANG_ENABLE_ARCMT=OFF \
  -DCLANG_ENABLE_STATIC_ANALYZER=OFF
cmake --build llvm-build --target clang lld
export DESTDIR="$PWD/clang-install"
for component in clang clang-resource-headers lld; do
  cmake --install llvm-build --component $component
done
