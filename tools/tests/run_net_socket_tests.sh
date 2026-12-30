#!/bin/sh
# The host sockets and WSAEventSelect's watcher, under both sanitizers.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${TEST_BUILD_DIR:-build/tests/net-socket}
mkdir -p "$out"
ext=
libs=-pthread
platform_flags=-D_GNU_SOURCE
case $(uname -s) in
  MINGW*|MSYS*|CYGWIN*)
    ext=.exe; platform_flags=-D_WIN32_WINNT=0x0601; libs="-pthread -lwinmm -lws2_32" ;;
esac
common=third_party/libretro-common
flags="$platform_flags -DHAVE_THREADS -DHAVE_THREAD_STORAGE -DRETRO_ATOMIC_FORCE_GCC_NEW -I. -I$common/include"
for san in ${SANITIZER:--fsanitize=address,undefined -fsanitize=thread}; do
  ${CC:-cc} -w -O1 -g $san $flags -c $common/rthreads/rthreads.c -o "$out/rthreads.o"
  ${CC:-cc} -w -O1 -g $san $flags -c $common/time/rtime.c -o "$out/rtime.o"
  ${CC:-cc} -std=c89 -pedantic -Werror=declaration-after-statement -Wno-long-long \
   -Wall -Wextra -Werror -O1 -g $san $flags tools/tests/core_net_socket_test.c \
   libretro/core_net_socket.c libretro/core_net_host.c "$out/rthreads.o" "$out/rtime.o" $libs \
   -o "$out/net-socket$ext"
  "$out/net-socket$ext"
done
