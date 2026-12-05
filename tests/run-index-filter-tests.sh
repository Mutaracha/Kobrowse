#!/bin/bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$root/build"
build=$(mktemp -d "$root/build/index-filter.XXXXXX")
trap 'rm -rf "$build"' EXIT

cat > "$build/fake_qtcore.cc" <<'EOF'
#undef _FILE_OFFSET_BITS
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _LARGEFILE64_SOURCE
#define _LARGEFILE64_SOURCE
#endif
#include <cstring>
#include <dirent.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

extern "C" int qt_enum_readdir(const char *path, char outNames[][256], int maxNames) {
    DIR *d = ::opendir(path);
    if (!d) return -1;
    int n = 0;
    while (n < maxNames) {
        struct dirent *e = ::readdir(d);
        if (!e) break;
        std::strncpy(outNames[n], e->d_name, 255);
        outNames[n][255] = '\0';
        ++n;
    }
    ::closedir(d);
    return n;
}

extern "C" int qt_enum_readdir64(const char *path, char outNames[][256], int maxNames) {
    DIR *d = ::opendir(path);
    if (!d) return -1;
    int n = 0;
    while (n < maxNames) {
        struct dirent64 *e = ::readdir64(d);
        if (!e) break;
        std::strncpy(outNames[n], e->d_name, 255);
        outNames[n][255] = '\0';
        ++n;
    }
    ::closedir(d);
    return n;
}

extern "C" int qt_enum_readdir_r(const char *path, char outNames[][256], int maxNames) {
    DIR *d = ::opendir(path);
    if (!d) return -1;
    int n = 0;
    struct dirent buf;
    while (n < maxNames) {
        struct dirent *res = nullptr;
        if (::readdir_r(d, &buf, &res) != 0 || !res) break;
        std::strncpy(outNames[n], res->d_name, 255);
        outNames[n][255] = '\0';
        ++n;
    }
    ::closedir(d);
    return n;
}

extern "C" int qt_enum_readdir64_r(const char *path, char outNames[][256], int maxNames) {
    DIR *d = ::opendir(path);
    if (!d) return -1;
    int n = 0;
    struct dirent64 buf;
    while (n < maxNames) {
        struct dirent64 *res = nullptr;
        if (::readdir64_r(d, &buf, &res) != 0 || !res) break;
        std::strncpy(outNames[n], res->d_name, 255);
        outNames[n][255] = '\0';
        ++n;
    }
    ::closedir(d);
    return n;
}

#pragma GCC diagnostic pop
EOF

cat > "$build/fake_dfh.cc" <<'EOF'
#undef _FILE_OFFSET_BITS
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <atomic>
#include <dirent.h>

typedef void *(*HookFn)(void *, const char *, void *);
typedef struct dirent *(*ReaddirFn)(DIR *);

static ReaddirFn g_origReaddir = nullptr;
static std::atomic<int> g_calls(0);

extern "C" struct dirent *fake_dfh_readdir(DIR *dir) {
    g_calls.fetch_add(1, std::memory_order_relaxed);
    return g_origReaddir ? g_origReaddir(dir) : ::readdir(dir);
}

extern "C" void fake_dfh_install(void *qtHandle, HookFn hookFn) {
    g_origReaddir = reinterpret_cast<ReaddirFn>(
        hookFn(qtHandle, "readdir", reinterpret_cast<void *>(&fake_dfh_readdir)));
}

extern "C" int fake_dfh_calls() {
    return g_calls.load(std::memory_order_relaxed);
}
EOF

c++ -std=gnu++11 -shared -fPIC -fplt -Wl,-z,lazy -Wl,-soname,libQt5Core.so.5 \
    -Wall -Wextra "$build/fake_qtcore.cc" -o "$build/libQt5Core.so.5"
c++ -std=gnu++11 -shared -fPIC -fplt -Wl,-z,lazy -Wl,-soname,libdfh.so \
    -Wall -Wextra "$build/fake_dfh.cc" -o "$build/libdfh.so"
c++ -std=gnu++11 -pthread -fPIC -Wall -Wextra \
    "$root/src/index_filter.cc" "$root/tests/index_filter_test.cc" \
    -ldl -o "$build/index-filter-test"

mkdir -p "$build/mnt_onboard"
"$build/index-filter-test" "$build/mnt_onboard" "$build/libQt5Core.so.5" "$build/libdfh.so"
