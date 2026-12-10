#ifndef KOBROWSE_SCREENSHOT_PATH_H
#define KOBROWSE_SCREENSHOT_PATH_H

#include "atomic_file_ops.h"

// The settings/restore path may prepare the folder; the screenshot hook never creates it.
inline bool screenshotFolderReady(const QString &root, bool create) {
    static const char folder[] = ".kobrowse_scr";
    const int rootFd = openLocalDirectoryFd(root, root);
    if (rootFd < 0) return false;
    const int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    int folderFd = ::openat(rootFd, folder, flags);
    if (create && folderFd < 0 && errno == ENOENT && (::mkdirat(rootFd, folder, 0755) == 0 || errno == EEXIST))
        folderFd = ::openat(rootFd, folder, flags);
    ::close(rootFd);
    if (folderFd < 0) return false;
    const bool writable = ::faccessat(folderFd, ".", W_OK | X_OK, 0) == 0;
    ::close(folderFd);
    return writable;
}
// Preserve the name supplied by Nickel, including its own sequence number.
inline QString screenshotPathInFolder(const QString &original, const QString &root, bool enabled) {
    if (!enabled || QFileInfo(original).absolutePath() != root || !QDir::isAbsolutePath(original)) return original;
    const QString name = QFileInfo(original).fileName();
    if (name.size() < 12 || !name.startsWith(QLatin1String("screen_")) || !name.endsWith(QLatin1String(".png")))
        return original;
    for (int i = 7; i < name.size() - 4; ++i)
        if (name.at(i) < QLatin1Char('0') || name.at(i) > QLatin1Char('9')) return original;
    return screenshotFolderReady(root, false) ? root + QLatin1String("/.kobrowse_scr/") + name : original;
}

#endif
