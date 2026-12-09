#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${LRELEASE:-lrelease}" -nounfinished translations/kobrowse_en.ts -qm "$work/kobrowse_en.qm"
${CXX:-c++} -std=c++11 -fPIC tests/localization_test.cc -o "$work/localization-test" $(pkg-config --cflags --libs Qt5Core)
"$work/localization-test" "$work/kobrowse_en.qm"
