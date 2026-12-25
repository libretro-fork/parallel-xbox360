#!/bin/sh
# The core's per-thread objects over the end of a thread and of the process.
# CXX=x86_64-w64-mingw32-g++ RUN=wine tests MinGW from elsewhere.
set -eu
cd "$(dirname "$0")/../.."
out="${THREAD_OBJECT_TEST_OUT:-build/tests/thread-object}"
mkdir -p "$out"
cxx="${CXX:-c++}"
case "$("$cxx" -dumpmachine)" in
  *mingw*) exe=.exe; lib=.dll; static=-static; pic=; libs=; extra=src/xenia/base/thread_object_win.cc ;;
  *) exe=; lib=.so; static=; pic=-fPIC; libs="-ldl -lpthread"; extra= ;;
esac
# shellcheck disable=SC2086
"$cxx" -std=c++20 -O2 -Wall -Wextra -Werror $pic -shared $static ${DEFS:-} \
  -DTEST_LIBRARY -Isrc tools/tests/thread_object_test.cc $extra -o "$out/object$lib"
# shellcheck disable=SC2086
"$cxx" -std=c++20 -O2 -Wall -Wextra $static tools/tests/thread_object_test.cc \
  -o "$out/thread-object$exe" $libs
${RUN:-} "$out/thread-object$exe" "$out/object$lib"
${RUN:-} "$out/thread-object$exe" "$out/object$lib" unload
# Such objects are not to come back as plain thread_local ones.
if grep -rnE 'thread_local( static)? +(std::|StringBuffer|NodePool)' src libretro \
    --include='*.cc' --include='*.h' | grep -v '_posix\|_mac\|std::atomic'; then
  echo "FAIL: use xe::ThreadObject (src/xenia/base/thread_object.h)"
  exit 1
fi
