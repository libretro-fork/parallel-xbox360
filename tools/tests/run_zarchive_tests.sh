#!/bin/sh
# The .zar reader's format, cache and concurrent readers, under both sanitizers.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
c=third_party/libretro-common
out=${TEST_BUILD_DIR:-build/tests/zarchive}
mkdir -p "$out"
flags="-std=c89 -O1 -g -D_GNU_SOURCE -DHAVE_THREADS -DHAVE_THREAD_STORAGE -DRETRO_ATOMIC_FORCE_GCC_NEW -DXE_ZAR_TEST -I$c/include -I. -Ilibretro"
libs="-pthread -lm"
ext=
case $(uname -s) in MINGW*|MSYS*|CYGWIN*) libs="$libs -lwinmm"; ext=.exe ;; *) flags="$flags -DHAVE_MMAP" ;; esac
for san in ${SANITIZER:--fsanitize=address,undefined -fsanitize=thread}; do
 objects=
 for f in streams/file_stream vfs/vfs_implementation file/file_path file/file_path_io string/stdstring string/rstrtod encodings/encoding_utf encodings/encoding_rzstd encodings/encoding_xxh64 compat/compat_strcasestr compat/compat_posix_string compat/fopen_utf8 compat/compat_strl time/rtime rthreads/rthreads rthreads/retro_eventcount features/features_cpu hash/lrc_hash; do
  ${CC:-cc} $flags $san -w -c "$c/$f.c" -o "$out/$(basename "$f").o"
  objects="$objects $out/$(basename "$f").o"
 done
 # As it is, and with two places and one decoder, which threads wait for.
 for places in "" -DXE_ZAR_TEST_PLACES=2U; do
  own=
  for f in libretro/core_file.c libretro/core_zarchive.c tools/tests/core_zarchive_format_test.c; do
   ${CC:-cc} $flags $san $places -Wall -Wextra -Werror -pedantic -Wno-long-long -Werror=declaration-after-statement -c "$f" -o "$out/$(basename "$f" .c).o"
   own="$own $out/$(basename "$f" .c).o"
  done
  ${CC:-cc} $san $objects $own $libs -o "$out/test$ext"
  "$out/test$ext" "$out/test.zar"
 done
done
