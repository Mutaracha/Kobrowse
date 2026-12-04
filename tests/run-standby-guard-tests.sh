#!/bin/bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$root/build"
build=$(mktemp -d "$root/build/standby-guard.XXXXXX")
trap 'rm -rf "$build"' EXIT

cat > "$build/fake_nickel.cc" <<'EOF'
extern "C" bool _ZN12PowerManager10canSuspendEv(void *manager);
extern "C" bool _ZN12PowerManager10canSuspendEv(void *manager) {
    return manager != nullptr;
}
extern "C" bool fake_nickel_poll_suspend(void *manager) {
    return _ZN12PowerManager10canSuspendEv(manager);
}
EOF

cat > "$build/fake_kobalt.cc" <<'EOF'
static bool (*g_kobaltNext)(void *) = nullptr;
static bool g_kobaltAllow = true;
extern "C" void fake_kobalt_configure(bool (*next)(void *), bool allow) {
    g_kobaltNext = next;
    g_kobaltAllow = allow;
}
extern "C" bool kobalt_can_suspend(void *manager) {
    const bool prev = g_kobaltNext ? g_kobaltNext(manager) : true;
    return prev && g_kobaltAllow;
}
EOF

c++ -std=gnu++11 -shared -fPIC -fplt -Wl,-z,lazy -Wl,-soname,libnickel.so.1 \
    -Wall -Wextra "$build/fake_nickel.cc" -o "$build/libnickel.so.1"
c++ -std=gnu++11 -shared -fPIC -fplt -Wl,-z,lazy -Wl,-soname,libkobalt.so \
    -Wall -Wextra "$build/fake_kobalt.cc" -o "$build/libkobalt.so"
c++ -std=gnu++11 -fPIC -Wall -Wextra \
    "$root/src/standby_guard.cc" "$root/tests/standby_guard_test.cc" \
    -ldl -o "$build/standby-guard-test"
"$build/standby-guard-test" "$build/libnickel.so.1" "$build/libkobalt.so"
