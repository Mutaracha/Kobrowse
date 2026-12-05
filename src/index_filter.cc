#undef _FILE_OFFSET_BITS
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _LARGEFILE64_SOURCE
#define _LARGEFILE64_SOURCE
#endif

#include "index_filter.h"
#include "can_suspend_elf.h"

#include <cerrno>
#include <cstring>
#include <dlfcn.h>
#include <link.h>

extern "C" void *nh_dlhook(void *handle, const char *symname, void *target);

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

namespace {

typedef struct dirent *(*ReaddirFn)(DIR *);
typedef struct dirent64 *(*Readdir64Fn)(DIR *);
typedef int (*ReaddirRFn)(DIR *, struct dirent *, struct dirent **);
typedef int (*Readdir64RFn)(DIR *, struct dirent64 *, struct dirent64 **);

std::atomic<ReaddirFn> g_chainReaddir(nullptr);
std::atomic<Readdir64Fn> g_chainReaddir64(nullptr);
std::atomic<ReaddirRFn> g_chainReaddirR(nullptr);
std::atomic<Readdir64RFn> g_chainReaddir64R(nullptr);

char g_customRootBuf[PATH_MAX] = {0};
std::atomic<const char *> g_customRootPtr(nullptr);

inline const char *activeCustomRoot() {
    return g_customRootPtr.load(std::memory_order_acquire);
}

inline bool shouldHideDirEntryFromStream(DIR *dir, const char *name, unsigned char dType) {
    if (kobrowseReaddirBypassDepth() > 0) return false;
    const int fd = dir ? ::dirfd(dir) : -1;
    return shouldHideNickelIndexEntry(fd, nullptr, name, dType, activeCustomRoot());
}

struct ModuleSlotLookup {
    uintptr_t targetBase;
    const char *fallbackName;
    const char *symbol;
    bool foundModule;
    ModuleRange moduleRange;
    void **slot;
};

int findModuleSlotCallback(struct dl_phdr_info *info, size_t, void *data) {
    ModuleSlotLookup *q = static_cast<ModuleSlotLookup *>(data);
    bool match = false;
    if (q->targetBase != 0 && static_cast<uintptr_t>(info->dlpi_addr) == q->targetBase) {
        match = true;
    } else if (q->targetBase == 0 && info->dlpi_name && q->fallbackName
               && std::strstr(info->dlpi_name, q->fallbackName) != nullptr) {
        match = true;
    }
    if (!match) return 0;
    q->foundModule = true;
    q->moduleRange = objectRange(info);
    q->slot = slotOfSymbol(info, q->symbol);
    return 1;
}

ModuleSlotLookup lookupModuleSymbolSlot(void *libHandle, const char *libName, const char *symbol) {
    struct link_map *lm = nullptr;
    uintptr_t base = 0;
    if (libHandle && ::dlinfo(libHandle, RTLD_DI_LINKMAP, &lm) == 0 && lm)
        base = static_cast<uintptr_t>(lm->l_addr);
    ModuleSlotLookup query = { base, libName, symbol, false, { 0, 0 }, nullptr };
    ::dl_iterate_phdr(findModuleSlotCallback, &query);
    return query;
}

void *resolveExternalPltChain(void *rawSlotOwner, void *selfWrapper,
                              void *dlsymOriginal, void *existingChain,
                              const ModuleRange &targetLibRange) {
    if (rawSlotOwner == selfWrapper) {
        return (existingChain && existingChain != selfWrapper) ? existingChain : dlsymOriginal;
    }
    if (rawSlotOwner != nullptr) {
        const uintptr_t addr = reinterpret_cast<uintptr_t>(rawSlotOwner);
        const bool insideTargetLib = targetLibRange.end > targetLibRange.begin
                                  && addr >= targetLibRange.begin
                                  && addr < targetLibRange.end;
        // Если значение слота лежит внутри самой целевой библиотеки (libQt5Core.so.5),
        // это ещё не разрешённый ленивый PLT-трамплин: вызывать его напрямую нельзя,
        // используем реальный адрес символа из dlsymOriginal.
        if (!insideTargetLib) {
            if (existingChain && existingChain != selfWrapper && existingChain != dlsymOriginal)
                return existingChain;
            return rawSlotOwner;
        }
    }
    if (existingChain && existingChain != selfWrapper) return existingChain;
    return dlsymOriginal;
}

template <typename FnType>
bool installSingleReaddirHook(void *libHandle, const char *libName, const char *symbol,
                              FnType wrapperFn, std::atomic<FnType> &chainAtom,
                              IndexFilterDlHookFn hookFn) {
    const ModuleSlotLookup lookup = lookupModuleSymbolSlot(libHandle, libName, symbol);
    void *selfPtr = reinterpret_cast<void *>(wrapperFn);
    void *previousSlotOwner = lookup.slot ? *lookup.slot : nullptr;
    if (previousSlotOwner == selfPtr) return true;

    void *nativeSym = hookFn ? hookFn(libHandle, symbol, selfPtr) : nullptr;
    if (!nativeSym) return false;

    void *currentChain = reinterpret_cast<void *>(chainAtom.load(std::memory_order_acquire));
    void *nextChain = resolveExternalPltChain(previousSlotOwner, selfPtr, nativeSym,
                                              currentChain, lookup.moduleRange);
    chainAtom.store(reinterpret_cast<FnType>(nextChain), std::memory_order_release);
    return true;
}

} // namespace

extern "C" __attribute__((visibility("default")))
struct dirent *kobrowse_qt_readdir(DIR *dir) {
    ReaddirFn next = g_chainReaddir.load(std::memory_order_acquire);
    if (!next) next = &::readdir;
    const int callerErrno = errno;
    for (;;) {
        errno = 0;
        struct dirent *res = next(dir);
        const int stepErrno = errno;
        if (!res) {
            errno = stepErrno ? stepErrno : callerErrno;
            return nullptr;
        }
        if (!shouldHideDirEntryFromStream(dir, res->d_name, res->d_type)) {
            errno = callerErrno;
            return res;
        }
    }
}

extern "C" __attribute__((visibility("default")))
struct dirent64 *kobrowse_qt_readdir64(DIR *dir) {
    Readdir64Fn next = g_chainReaddir64.load(std::memory_order_acquire);
    if (!next) next = &::readdir64;
    const int callerErrno = errno;
    for (;;) {
        errno = 0;
        struct dirent64 *res = next(dir);
        const int stepErrno = errno;
        if (!res) {
            errno = stepErrno ? stepErrno : callerErrno;
            return nullptr;
        }
        if (!shouldHideDirEntryFromStream(dir, res->d_name, res->d_type)) {
            errno = callerErrno;
            return res;
        }
    }
}

extern "C" __attribute__((visibility("default")))
int kobrowse_qt_readdir_r(DIR *dir, struct dirent *entry, struct dirent **result) {
    ReaddirRFn next = g_chainReaddirR.load(std::memory_order_acquire);
    if (!next) next = &::readdir_r;
    const int callerErrno = errno;
    for (;;) {
        struct dirent *cur = nullptr;
        const int ret = next(dir, entry, &cur);
        if (ret != 0 || !cur) {
            if (result) *result = nullptr;
            errno = (ret != 0) ? ret : callerErrno;
            return ret;
        }
        if (!shouldHideDirEntryFromStream(dir, cur->d_name, cur->d_type)) {
            if (result) *result = cur;
            errno = callerErrno;
            return 0;
        }
    }
}

extern "C" __attribute__((visibility("default")))
int kobrowse_qt_readdir64_r(DIR *dir, struct dirent64 *entry, struct dirent64 **result) {
    Readdir64RFn next = g_chainReaddir64R.load(std::memory_order_acquire);
    if (!next) next = &::readdir64_r;
    const int callerErrno = errno;
    for (;;) {
        struct dirent64 *cur = nullptr;
        const int ret = next(dir, entry, &cur);
        if (ret != 0 || !cur) {
            if (result) *result = nullptr;
            errno = (ret != 0) ? ret : callerErrno;
            return ret;
        }
        if (!shouldHideDirEntryFromStream(dir, cur->d_name, cur->d_type)) {
            if (result) *result = cur;
            errno = callerErrno;
            return 0;
        }
    }
}

#pragma GCC diagnostic pop

void setNickelIndexFilterCustomRoot(const char *customRoot) {
    if (!customRoot || !customRoot[0]) {
        g_customRootPtr.store(nullptr, std::memory_order_release);
        g_customRootBuf[0] = '\0';
        return;
    }
    std::strncpy(g_customRootBuf, customRoot, sizeof(g_customRootBuf) - 1);
    g_customRootBuf[sizeof(g_customRootBuf) - 1] = '\0';
    g_customRootPtr.store(g_customRootBuf, std::memory_order_release);
}

int installNickelIndexFilterHooks(const char *libraryName, IndexFilterDlHookFn hookFn) {
    if (!libraryName || !libraryName[0] || !hookFn) return 0;
    void *lib = ::dlopen(libraryName, RTLD_LAZY | RTLD_NOLOAD);
    if (!lib) return 0;

    int hookedCount = 0;
    if (installSingleReaddirHook(lib, libraryName, "readdir",
                                 &kobrowse_qt_readdir, g_chainReaddir, hookFn))
        ++hookedCount;
    if (installSingleReaddirHook(lib, libraryName, "readdir64",
                                 &kobrowse_qt_readdir64, g_chainReaddir64, hookFn))
        ++hookedCount;
    if (installSingleReaddirHook(lib, libraryName, "readdir_r",
                                 &kobrowse_qt_readdir_r, g_chainReaddirR, hookFn))
        ++hookedCount;
    if (installSingleReaddirHook(lib, libraryName, "readdir64_r",
                                 &kobrowse_qt_readdir64_r, g_chainReaddir64R, hookFn))
        ++hookedCount;

    ::dlclose(lib);
    return hookedCount;
}

void ensureNickelIndexFilterHooks() {
    const char *names[] = { "libQt5Core.so.5", "libQt5Core.so.5.2.1" };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (installNickelIndexFilterHooks(names[i], &nh_dlhook) > 0)
            break;
    }
}
