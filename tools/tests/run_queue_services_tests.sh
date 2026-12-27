#!/bin/sh
set -eu
export FORWARD_FLOW_OUT=${QUEUE_SERVICES_OUT:-build/tests/queue-services}
export FORWARD_FLOW_SOURCE=tools/tests/core_queue_services_test.c
export FORWARD_FLOW_BRIDGE=tools/tests/queue_services_bridge.cc
sh "$(dirname -- "$0")/run_forward_flow_tests.sh"
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
case $(uname -m) in x86_64|amd64) CXX="${CXX:-c++} -mavx"; export CXX ;; esac
TEST_SOURCE="$root/tools/tests/timer_state_test.cc" \
  TEST_BUILD_DIR="$root/build/tests/timer-state" \
  sh "$root/tools/tests/run_shader_publication_tests.sh"
