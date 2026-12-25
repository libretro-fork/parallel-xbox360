#!/bin/sh
# The guest memory heaps, their save state and the GPU's copy of them, on the built core's objects.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
for name in guest_heap memory_state compared_memory; do
  TEST_SOURCE="$root/tools/tests/${name}_test.cc" \
    TEST_BUILD_DIR="$root/build/tests/$name" \
    sh "$root/tools/tests/run_shader_publication_tests.sh"
done
