#!/bin/sh
# The kernel's file exports on the built core's objects, in a folder of the
# build directory.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
case $(uname -m) in x86_64|amd64) CXX="${CXX:-c++} -mavx"; export CXX ;; esac
TEST_SOURCE="$root/tools/tests/guest_file_test.cc" \
  TEST_BUILD_DIR="$root/build/tests/guest-file" \
  sh "$root/tools/tests/run_shader_publication_tests.sh"
