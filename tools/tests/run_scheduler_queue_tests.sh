#!/bin/sh
# What the guest's scheduler is made of, under both sanitizers.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${TEST_BUILD_DIR:-build/tests/scheduler-queues}
mkdir -p "$out"
ext=
libs=-pthread
platform_flags=-D_GNU_SOURCE
case $(uname -s) in
  MINGW*|MSYS*|CYGWIN*)
    ext=.exe; platform_flags=-D_WIN32_WINNT=0x0601; libs="-pthread -lwinmm" ;;
esac
common=third_party/libretro-common
flags="$platform_flags -DHAVE_THREADS -DHAVE_THREAD_STORAGE -DRETRO_ATOMIC_FORCE_GCC_NEW -I. -I$common/include"
for san in ${SANITIZER:--fsanitize=address,undefined -fsanitize=thread}; do
  objects=
  for file in rthreads/rthreads rthreads/retro_eventcount features/features_cpu \
      compat/compat_strl compat/compat_posix_string compat/fopen_utf8 \
      string/stdstring encodings/encoding_utf streams/file_stream \
      vfs/vfs_implementation file/file_path file/file_path_io time/rtime string/rstrtod; do
    object="$out/$(basename $file).o"
    ${CC:-cc} -w -O1 -g $san $flags -c $common/$file.c -o "$object"
    objects="$objects $object"
  done
  for name in core_waitable core_host_thread core_dpc_queue core_timer_queue core_call_ring \
      core_kernel_queues core_thread_mail core_fiber_stack; do
    more=
    case $name in
      core_dpc_queue) more=libretro/$name.c ;;
      core_host_thread) more="libretro/$name.c libretro/core_waitable.c" ;;
    esac
    if [ $name = core_timer_queue ]; then
      more="libretro/core_timer_queue.c libretro/core_pause_gate.c"
    fi
    if [ $name = core_fiber_stack ]; then
      # The thread sanitizer is not told of the fibers.
      case $san in *thread*) continue ;; esac
      more="libretro/core_fiber_stack.c libretro/core_fiber_context.c"
    fi
    ${CC:-cc} -std=c89 -pedantic -Werror=declaration-after-statement -Wno-long-long \
     -Wall -Wextra -Werror -O1 -g $san $flags tools/tests/${name}_test.c $more \
     $objects $libs -o "$out/$name$ext"
    "$out/$name$ext"
  done
done
