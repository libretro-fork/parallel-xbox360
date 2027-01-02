#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${TEST_BUILD_DIR:-"$root/build/tests/edram-pipelines-$(uname -s)"}
mkdir -p "$out"
ext=
libs=-pthread
case $(uname -s) in MINGW*|MSYS*|CYGWIN*) ext=.exe; libs="-pthread -lwinmm" ;; esac
san=${SANITIZER--fsanitize=address,undefined}
common=third_party/libretro-common
inc="-I. -Isrc -Ilibretro -I$common/include -Ithird_party/fmt/include"
flags="-g $san -DHAVE_THREADS -DHAVE_THREAD_STORAGE -DRETRO_ATOMIC_FORCE_GCC_NEW $inc"
${CC:-cc} -std=c89 -pedantic -Wno-long-long -Wall -Wextra -Werror -fsyntax-only -Ilibretro -I$common/include -x c libretro/core_edram_shapes.h
for f in libretro/core_job_pool.c $common/rthreads/rthreads.c $common/rthreads/retro_eventcount.c; do
  ${CC:-cc} -std=gnu89 -O2 $flags -c "$f" -o "$out/$(basename "$f" .c).o"
done
${CXX:-c++} -std=c++20 -O2 $flags \
  tools/tests/edram_pipelines_test.cc "$out/core_job_pool.o" \
  "$out/rthreads.o" "$out/retro_eventcount.o" $libs -o "$out/test$ext"
"$out/test$ext"
