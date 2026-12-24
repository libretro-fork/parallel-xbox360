#!/bin/sh
# The GPU packet interpreter on the built core's objects.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
case $(uname -m) in x86_64|amd64) CXX="${CXX:-c++} -mavx"; export CXX ;; esac
TEST_SOURCE="$root/tools/tests/guest_pm4_test.cc" \
  TEST_BUILD_DIR="$root/build/tests/guest-pm4" \
  sh "$root/tools/tests/run_shader_publication_tests.sh"
