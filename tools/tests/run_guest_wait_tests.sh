#!/bin/sh
# What ends a guest thread's wait, on the built core's objects.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
case $(uname -m) in x86_64|amd64) CXX="${CXX:-c++} -mavx"; export CXX ;; esac
TEST_SOURCE="$root/tools/tests/guest_wait_test.cc" \
  TEST_BUILD_DIR="$root/build/tests/guest-wait" \
  sh "$root/tools/tests/run_shader_publication_tests.sh"
