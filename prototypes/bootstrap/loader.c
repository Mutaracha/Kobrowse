/* Host spike: the payload is resident for the lifetime of Nickel's hooks.
 * The versioned entry point is checked before calling application code;
 * payloads using this contract must not initialize hooks in constructors. */
#include <dlfcn.h>
#include <stdio.h>

typedef int (*start_v1)(void);

int kobrowse_bootstrap_start(const char *path) {
    static void *active;
    static int status;
    if (active) return status;
    void *candidate = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!candidate) {
        fprintf(stderr, "kobrowse bootstrap: %s\n", dlerror());
        return -1;
    }
    dlerror();
    start_v1 start = (start_v1)dlsym(candidate, "kobrowse_start_v1");
    const char *error = dlerror();
    if (error || !start) {
        fprintf(stderr, "kobrowse bootstrap: no compatible entry point\n");
        dlclose(candidate);
        return -1;
    }
    /* Once called, keep it mapped even on error: hooks may be installed. */
    active = candidate;
    status = start();
    return status;
}
