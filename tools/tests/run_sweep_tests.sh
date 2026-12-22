#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
out=${TEST_BUILD_DIR:-build/tests/sweep}
mkdir -p "$out"
san=${SANITIZER--fsanitize=address,undefined}
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ithird_party/libretro-common/include \
  tools/tests/core_unorm10_test.c -o "$out/unorm10"
"$out/unorm10"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ithird_party/libretro-common/include \
  tools/tests/core_format_double_test.c -o "$out/format-double"
"$out/format-double"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ithird_party/libretro-common/include \
  tools/tests/core_guest_path_test.c -o "$out/guest-path"
"$out/guest-path"
${CC:-cc} -std=c89 -pedantic -Werror=pedantic -Werror=declaration-after-statement \
  -Wno-long-long -Wall -Wextra -Werror -O2 -g $san -I. -Ithird_party/libretro-common/include \
  tools/tests/core_readback_ring_test.c -o "$out/readback-ring"
"$out/readback-ring"
