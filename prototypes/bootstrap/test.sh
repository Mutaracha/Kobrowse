#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
printf '%s\n' 'int kobrowse_start_v2(void) { return 0; }' | cc -shared -fPIC -x c - -o "$tmp/wrong.so"
printf '%s\n' 'int kobrowse_start_v1(void) { static int calls; return calls++; }' | cc -shared -fPIC -x c - -o "$tmp/good.so"
printf '%s\n' 'incomplete update' > "$tmp/bad.so"
cat > "$tmp/test.c" <<'C'
#include <assert.h>
int kobrowse_bootstrap_start(const char *);
int main(int argc, char **argv) {
    assert(argc == 5);
    for (int i = 1; i <= 3; ++i) assert(kobrowse_bootstrap_start(argv[i]) == -1);
    assert(kobrowse_bootstrap_start(argv[4]) == 0);
    assert(kobrowse_bootstrap_start(argv[4]) == 0);
}
C
cc -Wall -Wextra -Werror loader.c "$tmp/test.c" -ldl -o "$tmp/test"
"$tmp/test" "$tmp/missing.so" "$tmp/bad.so" "$tmp/wrong.so" "$tmp/good.so"
