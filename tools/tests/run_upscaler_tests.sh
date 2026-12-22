#!/bin/sh
# The frontend temporal upscaler's C89 logic, and with GPU_TESTS=1 its
# capture shaders on the installed Vulkan driver.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${TEST_BUILD_DIR:-build/tests/upscaler}
mkdir -p "$out"
san=${SANITIZER--fsanitize=address,undefined}
inc='-I. -Ithird_party/libretro-common/include'
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san $inc \
  libretro/core_upscaler.c tools/tests/core_upscaler_test.c -lm -o "$out/upscaler"
"$out/upscaler"
shaders=src/xenia/gpu/shaders
if command -v spirv-val >/dev/null 2>&1; then
  spirv-val --target-env vulkan1.0 "$shaders/bytecode/vulkan_spirv/upscaler_capture_cs.spv"
  spirv-val --target-env vulkan1.0 "$shaders/bytecode/vulkan_spirv/upscaler_capture_ms_cs.spv"
fi
# The checked-in modules are what the source compiles to.
if command -v glslangValidator >/dev/null 2>&1 && command -v spirv-dis >/dev/null 2>&1; then
  for variant in "upscaler_capture_cs:" "upscaler_capture_ms_cs:-DXE_UPSCALER_MSAA"; do
    name=${variant%%:*}
    define=${variant#*:}
    glslangValidator -V --target-env vulkan1.0 -S comp $define \
      "$shaders/upscaler_capture.cs.glsl" -o "$out/$name.spv" >/dev/null
    spirv-dis --raw-id "$out/$name.spv" | grep -v '^; Generator' >"$out/$name.built.txt"
    spirv-dis --raw-id "$shaders/bytecode/vulkan_spirv/$name.spv" | grep -v '^; Generator' >"$out/$name.checked.txt"
    cmp "$out/$name.built.txt" "$out/$name.checked.txt"
  done
fi
if [ "${GPU_TESTS:-0}" = 1 ]; then
  libs='-ldl -lm'
  case $(uname -s) in MINGW*|MSYS*|CYGWIN*) libs=-lm ;; esac
  ${CC:-cc} -std=gnu89 -Wall -Wextra -Werror -Wdeclaration-after-statement -O2 -g \
    $inc -isystem third_party/Vulkan-Headers/include \
    tools/tests/core_upscaler_vulkan_test.c libretro/core_upscaler.c -o "$out/vulkan-test" $libs
  "$out/vulkan-test" "$shaders/bytecode/vulkan_spirv/upscaler_capture_cs.spv" \
    "$shaders/bytecode/vulkan_spirv/upscaler_capture_ms_cs.spv"
fi
