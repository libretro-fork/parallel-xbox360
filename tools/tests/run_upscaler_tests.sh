#!/bin/sh
# The frontend temporal upscaler's C89 logic and its Direct3D 12 capture
# shader's DXIL, and with GPU_TESTS=1 its Vulkan capture shaders on the
# installed driver. DXIL_VALIDATOR=/path/to/dxv also validates the DXIL.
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
# While the game waits for the upscaler's answer, Direct3D 12 is shown frames
# of the core's own: RetroArch's driver has no answer after duplicates alone.
grep -q '!xe_d3d12_video_blank(&d3d12_video' libretro/libretro.cpp || {
  echo 'FAIL: the Direct3D 12 wait for the upscaler shows duplicates only' >&2
  exit 1
}
# The Direct3D 12 capture shader is written as DXIL by C89 of the core's own.
dxil=src/xenia/gpu/dxil
${CC:-cc} -std=c89 -pedantic-errors -Wall -Wextra -Werror -I$dxil \
  -isystem $dxil/bytecode -fsyntax-only $dxil/upscaler_capture.c
${CC:-cc} -std=c89 -pedantic -Wall -Wextra -Werror -Wno-long-long -O2 -g $san -c \
  -I$dxil tools/tests/dxil_upscaler_capture_test.c -o "$out/dxil-test.o"
${CC:-cc} -w -O2 -g $san -I$dxil -I$dxil/bytecode -Ilibretro "$out/dxil-test.o" \
  $dxil/upscaler_capture.c $dxil/guest_resources.c $dxil/shader_module.c \
  $dxil/guest_alu.c $dxil/bytecode/*.c -lm -o "$out/dxil-test"
"$out/dxil-test" "$out"
if [ -n "${DXIL_VALIDATOR:-}" ]; then
  for name in capture capture_ms; do
    "$DXIL_VALIDATOR" "$out/$name.dxil" -o="$out/$name.validated.dxil"
    cmp "$out/$name.dxil" "$out/$name.validated.dxil"
  done
fi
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
