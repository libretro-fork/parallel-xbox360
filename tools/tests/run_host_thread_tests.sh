#!/bin/sh
# The core's host threads and wait handles under both sanitizers. MEASURE=1
# prints what a signal takes instead.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${TEST_BUILD_DIR:-build/tests/host-thread}
mkdir -p "$out"
ext=
base=src/xenia/base
host="$base/threading_posix.cc $base/clock_posix.cc"
libs=-pthread
platform_flags=-D_GNU_SOURCE
case $("${CXX:-c++}" -dumpmachine) in
  *mingw*)
    ext=.exe
    host="$base/threading_win.cc $base/thread_object_win.cc $base/clock_win.cc"
    platform_flags="-D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE"
    libs="-static -pthread -lwinmm -lws2_32 -lntdll -lsynchronization" ;;
esac
case $(uname -m) in
  x86_64|amd64)
    host="$host $base/clock_x64.cc"; platform_flags="$platform_flags -mavx" ;;
  *) host="$host $base/clock_arm64.cc" ;;
esac
common=third_party/libretro-common
flags="$platform_flags -DHAVE_THREADS -DHAVE_THREAD_STORAGE -DRETRO_ATOMIC_FORCE_GCC_NEW -I. -Isrc -Ithird_party -Ithird_party/fmt/include -I$common/include"
for san in ${SANITIZER:--fsanitize=address,undefined -fsanitize=thread}; do
  [ -z "${MEASURE:-}" ] || san=-O2
  # The class a cancelled thread unwinds with has no address to check.
  san="$san -fno-sanitize=null"
  objects=
  for file in $common/rthreads/rthreads $common/rthreads/retro_eventcount \
      $common/features/features_cpu $common/compat/compat_strl \
      $common/compat/compat_posix_string $common/compat/fopen_utf8 \
      $common/string/stdstring $common/encodings/encoding_utf \
      $common/streams/file_stream $common/vfs/vfs_implementation \
      $common/file/file_path $common/file/file_path_io $common/time/rtime \
      $common/string/rstrtod libretro/core_waitable libretro/core_timer_queue \
      libretro/core_pause_gate; do
    object="$out/$(basename $file).o"
    ${CC:-cc} -w -O1 -g $san $flags -c $file.c -o "$object"
    objects="$objects $object"
  done
  ${CXX:-c++} -std=c++20 -w -O1 -g $san $flags -DNDEBUG -DXENIA_LIBRETRO=1 \
    -DFMT_HEADER_ONLY tools/tests/host_thread_test.cc $base/threading.cc \
    $base/threading_timer_queue.cc $base/clock.cc $host $objects $libs \
    -o "$out/host-thread$ext"
  ${RUN:-} "$out/host-thread$ext" ${MEASURE:-}
  [ -z "${MEASURE:-}" ] || break
done
