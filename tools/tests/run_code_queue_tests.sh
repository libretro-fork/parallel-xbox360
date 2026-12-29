#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${TEST_BUILD_DIR:-build/tests/code-queue}
mkdir -p "$out"
ext=
libs=-pthread
case $(uname -s) in MINGW*|MSYS*|CYGWIN*) ext=.exe; libs="-pthread -lwinmm" ;; esac
for san in ${SANITIZER:--fsanitize=address,undefined -fsanitize=thread}; do
  ${CC:-cc} -std=c89 -pedantic -Werror=declaration-after-statement -Wno-long-long \
   -Wall -Wextra -Werror -O1 -g $san \
   -D_GNU_SOURCE -DHAVE_THREADS -DHAVE_THREAD_STORAGE -DRETRO_ATOMIC_FORCE_GCC_NEW \
   -I. -Ithird_party/libretro-common/include tools/tests/core_code_queue_test.c \
   third_party/libretro-common/rthreads/rthreads.c third_party/libretro-common/rthreads/retro_eventcount.c \
   $libs -o "$out/test$ext"
  "$out/test$ext"
done
