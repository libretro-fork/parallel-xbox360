#!/bin/sh
# Breakpoints with no debugger attached. CXX=x86_64-w64-mingw32-g++ builds the
# Windows side, which RUN (wine) then starts.
set -eu
cd "$(dirname "$0")/../.."
out="${BREAKPOINT_TEST_OUT:-build/tests/breakpoint}"
mkdir -p "$out"
cxx="${CXX:-c++}"
case "$("$cxx" -dumpmachine)" in
  *mingw*) system=win; exe=.exe; libs=-static ;;
  *) system=posix; exe=; libs=-lpthread ;;
esac
"$cxx" -std=c++20 -O2 -g -DNDEBUG -DXENIA_LIBRETRO=1 -Wno-attributes \
  -I. -Isrc -Ilibretro -Ithird_party -Ithird_party/libretro-common/include -Ithird_party/fmt/include \
  tools/tests/breakpoint_test.cc src/xenia/base/debugging_$system.cc \
  src/xenia/base/exception_handler_$system.cc src/xenia/base/exception_handler.cc \
  third_party/fmt/src/format.cc -o "$out/breakpoint$exe" $libs
${RUN:-} "$out/breakpoint$exe"
