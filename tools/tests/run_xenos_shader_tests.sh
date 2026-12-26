#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${XENOS_SHADER_OUT:-build/tests/xenos-shader}
mkdir -p "$out"
warnings="-std=c89 -pedantic -Wno-long-long -Wdeclaration-after-statement -Wall -Wextra -Werror -O2"
${CC:-cc} $warnings ${CFLAGS:-} -c tools/xenos_shader/xenos_shader.c -o "$out/xenos_shader.o"
${CC:-cc} $warnings ${CFLAGS:-} -c tools/xenos_shader/xenos_shader_container.c -o "$out/container.o"
${CC:-cc} $warnings ${CFLAGS:-} -c tools/xenos_shader/xenos_shader_main.c -o "$out/main.o"
${CC:-cc} $warnings ${CFLAGS:-} -c tools/tests/xenos_shader_test.c -o "$out/test.o"
# Xenia's interpreter by itself: what it needs of the rest of the core
# is in xenos_shader_stubs.
for unit in tools/tests/xenos_shader_bridge.cc src/xenia/gpu/shader_interpreter.cc \
 src/xenia/gpu/register_file.cc src/xenia/gpu/ucode.cc; do
 ${CXX:-c++} -O2 -std=c++20 -Wno-attributes -DNDEBUG -DXENIA_LIBRETRO -DRETRO_ATOMIC_FORCE_GCC_NEW ${CXXFLAGS:-} \
  -Itools/tests/xenos_shader_stubs -I. -Isrc -Ithird_party/libretro-common/include -Ithird_party/fmt/include \
  -c "$unit" -o "$out/$(basename "$unit" .cc).o"
done
${CXX:-c++} ${CXXFLAGS:-} "$out/test.o" "$out/xenos_shader.o" "$out/container.o" "$out/xenos_shader_bridge.o" "$out/shader_interpreter.o" \
 "$out/register_file.o" "$out/ucode.o" -lm -o "$out/test"
${CC:-cc} ${CFLAGS:-} "$out/main.o" "$out/xenos_shader.o" "$out/container.o" -o "$out/xenos_shader"
"$out/test"
