#!/bin/sh
# XAM's exports and the kernel's thread and wait exports on the built core's
# objects.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
case $(uname -m) in x86_64|amd64) CXX="${CXX:-c++} -mavx"; export CXX ;; esac
TEST_SOURCE="$root/tools/tests/guest_xam_test.cc" \
  TEST_BUILD_DIR="$root/build/tests/guest-xam" \
  sh "$root/tools/tests/run_shader_publication_tests.sh"
