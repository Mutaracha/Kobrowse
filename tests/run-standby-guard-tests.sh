#!/bin/bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$root/build"
build=$(mktemp -d "$root/build/standby-guard.XXXXXX")
trap 'rm -rf "$build"' EXIT
c++ -std=gnu++11 -fPIC -Wall -Wextra "$root/src/standby_guard.cc" "$root/tests/standby_guard_test.cc" \
    -o "$build/standby-guard-test"
"$build/standby-guard-test"
