#!/bin/sh
# Build and run the charger calc host tests (Mac clang; the build container has no host C compiler).
set -e
cd "$(dirname "$0")/../.."
OUT=${TMPDIR:-/tmp}/test_calc.$$
cc -std=c11 -Wall -Wextra -Werror -I charger tests/charger/test_calc.c -o "$OUT"
"$OUT"; rc=$?; rm -f "$OUT"; exit $rc
