#!/bin/sh
# Runs the package's tests with coverage: ./test.sh [binx test arguments]
#
# Every line must run (100%). Without `--seed`: it gives a virtual clock, and the
# dates of real files don't follow that one. Two minutes for a test, on a slow machine.
set -eu
cd "$(dirname "$0")"

binx test tests --coverage --min 100 --timeout 120 "$@"
