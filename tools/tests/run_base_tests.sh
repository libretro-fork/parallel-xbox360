#!/bin/sh
# C89 modules under the base containers and text helpers.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${BASE_TEST_OUT:-build/tests/base}
mkdir -p "$out"
san=${BASE_TEST_SANITIZE-"-fsanitize=address,undefined -fno-sanitize-recover=all"}
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_base_test.c libretro/core_arena.c -o "$out/base"
"$out/base"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ilibretro -Ithird_party/libretro-common/include \
  tools/tests/core_text_test.c third_party/libretro-common/encodings/encoding_utf.c \
  third_party/libretro-common/compat/compat_strl.c -o "$out/text"
"$out/text"
