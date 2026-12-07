#ifndef KOBROWSE_INDEX_FILTER_H
#define KOBROWSE_INDEX_FILTER_H

#include <atomic>
#include <cstddef>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

// Фильтр индексации библиотеки Kobo (по принципу kobo-dotfile-hack-ng).
// Перехватывает обход каталогов через libQt5Core.so.5 (readdir/readdir64/readdir_r/readdir64_r),
// скрывая выбранные категории элементов от сканера Nickel, но сохраняя прямой доступ по пути
// и полную видимость внутри самого Kobrowse (через потоковый счётчик KobrowseDirBypassScope).

struct NickelIndexFilterState {
    std::atomic<bool> hideImages;
    std::atomic<bool> hideText;
    std::atomic<bool> hideDotfiles;
    NickelIndexFilterState() : hideImages(true), hideText(true), hideDotfiles(true) {}
};

inline NickelIndexFilterState &nickelIndexFilterState() {
    static NickelIndexFilterState state;
    return state;
}

inline void setNickelIndexFilterOptions(bool hideImages, bool hideText, bool hideDotfiles) {
    NickelIndexFilterState &s = nickelIndexFilterState();
    s.hideImages.store(hideImages, std::memory_order_relaxed);
    s.hideText.store(hideText, std::memory_order_relaxed);
    s.hideDotfiles.store(hideDotfiles, std::memory_order_relaxed);
}

inline int &kobrowseReaddirBypassDepth() {
    static thread_local int depth = 0;
    return depth;
}

struct KobrowseDirBypassScope {
    KobrowseDirBypassScope() { ++kobrowseReaddirBypassDepth(); }
    ~KobrowseDirBypassScope() { --kobrowseReaddirBypassDepth(); }
    KobrowseDirBypassScope(const KobrowseDirBypassScope &) = delete;
    KobrowseDirBypassScope &operator=(const KobrowseDirBypassScope &) = delete;
};

inline char indexFilterAsciiLower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool indexFilterAsciiEqN(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (indexFilterAsciiLower(a[i]) != indexFilterAsciiLower(b[i])) return false;
    }
    return true;
}

inline bool indexFilterHasSuffix(const char *baseName, size_t baseLen, const char *suffix) {
    const size_t sufLen = std::strlen(suffix);
    if (baseLen <= sufLen) return false;
    return indexFilterAsciiEqN(baseName + (baseLen - sufLen), suffix, sufLen);
}

inline const char *indexFilterBaseName(const char *name, size_t &lenOut) {
    if (!name) { lenOut = 0; return ""; }
    const char *base = name;
    for (const char *p = name; *p; ++p) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    lenOut = std::strlen(base);
    return base;
}

inline bool indexFilterIsImageName(const char *name) {
    size_t len = 0;
    const char *base = indexFilterBaseName(name, len);
    if (len < 5) return false;
    static const char *const exts[] = {
        ".jpg", ".jpeg", ".gif", ".png", ".bmp", ".tif", ".tiff", ".webp", ".svg"
    };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
        if (indexFilterHasSuffix(base, len, exts[i])) return true;
    }
    return false;
}

inline bool indexFilterIsEditorTextName(const char *name) {
    size_t len = 0;
    const char *base = indexFilterBaseName(name, len);
    if (len < 4) return false;
    static const char *const exts[] = {
        ".txt", ".log", ".md", ".json", ".ini", ".conf"
    };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
        if (indexFilterHasSuffix(base, len, exts[i])) return true;
    }
    return false;
}

inline bool indexFilterIsProtectedSystemSegment(const char *seg, size_t segLen) {
    // Сохраняем системные каталоги Kobo (.kobo, .kobo-images и т.п.) и Adobe DRM,
    // не затрагивая пользовательские каталоги вроде .kobrowse_trash.
    if (segLen >= 5 && indexFilterAsciiEqN(seg, ".kobo", 5) && (segLen == 5 || seg[5] == '-'))
        return true;
    if (segLen == 23 && indexFilterAsciiEqN(seg, ".adobe-digital-editions", 23))
        return true;
    return false;
}

inline bool indexFilterIsProtectedDotName(const char *name) {
    size_t len = 0;
    const char *base = indexFilterBaseName(name, len);
    return indexFilterIsProtectedSystemSegment(base, len);
}

inline bool indexFilterPathInProtectedSystemDir(const char *dirPath) {
    if (!dirPath || !dirPath[0]) return false;
    const char *p = dirPath;
    while (*p) {
        while (*p == '/') ++p;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/') ++p;
        if (indexFilterIsProtectedSystemSegment(start, static_cast<size_t>(p - start)))
            return true;
    }
    return false;
}

inline bool indexFilterPathUnderTargetMount(const char *dirPath, const char *customRoot = nullptr) {
    if (!dirPath || !dirPath[0]) return false;
    if (customRoot && customRoot[0]) {
        size_t rootLen = std::strlen(customRoot);
        while (rootLen > 1 && customRoot[rootLen - 1] == '/') --rootLen;
        if (std::strncmp(dirPath, customRoot, rootLen) != 0) return false;
        return dirPath[rootLen] == '\0' || dirPath[rootLen] == '/';
    }
    return indexFilterAsciiEqN(dirPath, "/mnt/", 5) && dirPath[5] != '\0';
}

inline bool indexFilterResolveFdPath(int dirFd, char *buf, size_t bufSize) {
    if (dirFd < 0 || !buf || bufSize < 2) return false;
    char procLink[48];
    const char prefix[] = "/proc/self/fd/";
    std::memcpy(procLink, prefix, sizeof(prefix) - 1);
    char digits[16];
    int dCount = 0;
    unsigned int val = static_cast<unsigned int>(dirFd);
    do {
        digits[dCount++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    } while (val > 0 && dCount < static_cast<int>(sizeof(digits)));
    size_t pos = sizeof(prefix) - 1;
    while (dCount > 0 && pos + 1 < sizeof(procLink))
        procLink[pos++] = digits[--dCount];
    procLink[pos] = '\0';

    const ssize_t n = ::readlink(procLink, buf, bufSize - 1);
    if (n <= 0) {
        buf[0] = '\0';
        return false;
    }
    size_t len = static_cast<size_t>(n);
    if (len > 10 && std::memcmp(buf + len - 10, " (deleted)", 10) == 0)
        len -= 10;
    buf[len] = '\0';
    return true;
}

inline bool shouldHideNickelIndexEntry(int dirFd, const char *resolvedDirPath,
                                       const char *entryName, unsigned char dType,
                                       const char *customRoot = nullptr) {
    if (kobrowseReaddirBypassDepth() > 0) return false;
    if (!entryName || !entryName[0]) return false;
    if (entryName[0] == '.' && (entryName[1] == '\0' || (entryName[1] == '.' && entryName[2] == '\0')))
        return false;

    const NickelIndexFilterState &state = nickelIndexFilterState();
    const bool hideImg = state.hideImages.load(std::memory_order_relaxed);
    const bool hideTxt = state.hideText.load(std::memory_order_relaxed);
    const bool hideDot = state.hideDotfiles.load(std::memory_order_relaxed);
    if (!hideImg && !hideTxt && !hideDot) return false;

    if (indexFilterIsProtectedDotName(entryName)) return false;

    const bool matchDot = hideDot && (entryName[0] == '.');
    const bool matchExt = (hideImg && indexFilterIsImageName(entryName))
                       || (hideTxt && indexFilterIsEditorTextName(entryName));
    if (!matchDot && !matchExt) return false;

    if (!matchDot && matchExt) {
        // Правила для изображений и текстовых файлов относятся только к файлам, а не к папкам.
        if (dType == DT_DIR) return false;
        if (dType == DT_UNKNOWN && dirFd >= 0) {
            struct stat st;
            if (::fstatat(dirFd, entryName, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode))
                return false;
        }
    }

    char fdPathBuf[PATH_MAX];
    const char *dirPath = resolvedDirPath;
    if (!dirPath || !dirPath[0]) {
        if (!indexFilterResolveFdPath(dirFd, fdPathBuf, sizeof(fdPathBuf)))
            return false;
        dirPath = fdPathBuf;
    }

    if (!indexFilterPathUnderTargetMount(dirPath, customRoot)) return false;
    if (indexFilterPathInProtectedSystemDir(dirPath)) return false;
    return true;
}

typedef void *(*IndexFilterDlHookFn)(void *handle, const char *symbol, void *target);

// Устанавливает перехват readdir/readdir64/readdir_r/readdir64_r в указанной библиотеке
// (по умолчанию libQt5Core.so.5) с сохранением предыдущего владельца GOT-слота (например, libdfh.so).
int installNickelIndexFilterHooks(const char *libraryName, IndexFilterDlHookFn hookFn);
void ensureNickelIndexFilterHooks();
void setNickelIndexFilterCustomRoot(const char *customRoot);

#endif
