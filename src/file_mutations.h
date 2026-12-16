#ifndef KOBROWSE_FILE_MUTATIONS_H
#define KOBROWSE_FILE_MUTATIONS_H
#include <QCoreApplication>
#include "file_policy.h"
#include "firmware_version.h"
#include "atomic_file_ops.h"
#include "trash_metadata.h"
#include <QTemporaryDir>
#include <QDateTime>
#include <cerrno>
#include <cstring>

// Walk and delete through directory descriptors, never following symlinks.
// Concurrent leaf replacement can still race unlinkat; deletion is not atomic.
inline bool removeTreeAt(int parentFd, const QByteArray &name) {
    struct stat before;
    if (::fstatat(parentFd, name.constData(), &before, AT_SYMLINK_NOFOLLOW) != 0) return false;
    if (S_ISLNK(before.st_mode) || S_ISREG(before.st_mode))
        return ::unlinkat(parentFd, name.constData(), 0) == 0;
    if (!S_ISDIR(before.st_mode)) return false;
    const int fd = ::openat(parentFd, name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat opened;
    if (::fstat(fd, &opened) != 0 || opened.st_dev != before.st_dev || opened.st_ino != before.st_ino) {
        ::close(fd); return false;
    }
    const int scanFd = ::dup(fd);
    if (scanFd < 0) { ::close(fd); return false; }
    DIR *dir = ::fdopendir(scanFd);
    if (!dir) { ::close(scanFd); ::close(fd); return false; }
    QList<QByteArray> names;
    bool ok = true;
    for (;;) {
        errno = 0; struct dirent *entry = ::readdir(dir);
        if (!entry) { if (errno) ok = false; break; }
        const QByteArray raw(entry->d_name);
        if (raw == "." || raw == "..") continue;
        if (QFile::encodeName(QFile::decodeName(raw)) != raw) { ok = false; break; }
        names << raw;
    }
    if (::closedir(dir) != 0) ok = false;
    if (ok) for (const QByteArray &child : names) if (!removeTreeAt(fd, child)) ok = false;
    ::close(fd);
    struct stat current;
    if (!ok || ::fstatat(parentFd, name.constData(), &current, AT_SYMLINK_NOFOLLOW) != 0
        || current.st_dev != before.st_dev || current.st_ino != before.st_ino || !S_ISDIR(current.st_mode)) return false;
    return ::unlinkat(parentFd, name.constData(), AT_REMOVEDIR) == 0;
}
inline bool removeTreeNoFollow(const QString &root, const QString &path) {
    const QFileInfo item(path);
    const QByteArray name = QFile::encodeName(item.fileName());
    if (name.isEmpty() || QFile::decodeName(name) != item.fileName()) return false;
    const int fd = openLocalDirectoryFd(root, item.absolutePath());
    if (fd < 0) return false;
    const bool ok = removeTreeAt(fd, name);
    ::close(fd); return ok;
}

// Remove orphaned .kobrowse-meta-v1 records left behind when trash entries were
// deleted externally (e.g. over USB), and remove .kobrowse-meta-v1 itself once
// no top-level trash entries remain.
inline bool purgeOrphanedTrashMetadata(const QString &root, const QString &trash) {
    const QString base = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString bin = QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    if (bin != base + QLatin1String("/.kobrowse_trash")) { errno = EPERM; return false; }
    const int trashFd = openLocalDirectoryFd(base, bin);
    if (trashFd < 0) return errno == ENOENT;
    const QByteArray metaDirRaw = QFile::encodeName(trashMetadataDirectoryName());
    struct stat metaStat;
    if (::fstatat(trashFd, metaDirRaw.constData(), &metaStat, AT_SYMLINK_NOFOLLOW) != 0) {
        const int saved = errno;
        ::close(trashFd);
        return saved == ENOENT;
    }
    const int scanFd = ::dup(trashFd);
    if (scanFd < 0) { ::close(trashFd); return false; }
    DIR *trashDir = ::fdopendir(scanFd);
    if (!trashDir) { ::close(scanFd); ::close(trashFd); return false; }
    QSet<QString> validMetadataFiles;
    bool scanOk = true;
    for (;;) {
        errno = 0;
        struct dirent *entry = ::readdir(trashDir);
        if (!entry) { if (errno) scanOk = false; break; }
        const QByteArray raw(entry->d_name);
        if (raw == "." || raw == ".." || raw == metaDirRaw) continue;
        const QString decoded = QFile::decodeName(raw);
        if (QFile::encodeName(decoded) != raw) { scanOk = false; break; }
        const QString metaFile = trashMetadataFileName(decoded);
        if (!metaFile.isEmpty()) validMetadataFiles.insert(metaFile);
    }
    if (::closedir(trashDir) != 0) scanOk = false;
    if (!scanOk) { ::close(trashFd); return false; }
    if (validMetadataFiles.isEmpty()) {
        const bool removed = removeTreeAt(trashFd, metaDirRaw);
        ::close(trashFd);
        return removed;
    }
    ::close(trashFd);
    if (!S_ISDIR(metaStat.st_mode)) return false;
    const int metaFd = openTrashMetadataDirectory(base, bin, false);
    if (metaFd < 0) return errno == ENOENT;
    const int metaScanFd = ::dup(metaFd);
    if (metaScanFd < 0) { ::close(metaFd); return false; }
    DIR *metaDir = ::fdopendir(metaScanFd);
    if (!metaDir) { ::close(metaScanFd); ::close(metaFd); return false; }
    QList<QByteArray> staleNames;
    bool metaOk = true;
    for (;;) {
        errno = 0;
        struct dirent *entry = ::readdir(metaDir);
        if (!entry) { if (errno) metaOk = false; break; }
        const QByteArray raw(entry->d_name);
        if (raw == "." || raw == "..") continue;
        const QString decoded = QFile::decodeName(raw);
        if (QFile::encodeName(decoded) != raw) { metaOk = false; break; }
        if (!validMetadataFiles.contains(decoded)) staleNames << raw;
    }
    if (::closedir(metaDir) != 0) metaOk = false;
    if (metaOk) {
        for (const QByteArray &stale : staleNames)
            if (!removeTreeAt(metaFd, stale)) metaOk = false;
    }
    ::close(metaFd);
    return metaOk;
}

// Deleting items from the trash is allowed, but never the trash root itself.
inline bool mayDeleteLocalEntry(const QString &root, const QString &trash, const QString &path, bool allowAdds = false, bool allowKobo = false) {
    const QString cleanTrash = QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (cleanPath == cleanTrash || isTrashMetadataPath(cleanTrash, cleanPath)) return false;
    if (pathWithin(cleanPath, cleanTrash))
        return safeLocalPath(root, cleanTrash) && safeLocalPath(root, QFileInfo(cleanPath).absolutePath());
    return !protectedLocalPath(root, cleanPath, allowAdds, allowKobo) && safeLocalPath(root, cleanPath);
}

// Prepare the one protected trash directory, never following a symlink.
inline bool ensureTrashDirectory(const QString &root, const QString &trash) {
    if (QDir::cleanPath(QFileInfo(trash).absoluteFilePath()) !=
        QDir::cleanPath(QFileInfo(root).absoluteFilePath()) + QLatin1String("/.kobrowse_trash")) return false;
    if (!safeLocalPath(root, trash, true)) return false;
    if (!QFileInfo(trash).exists()) {
        const int fd = openLocalDirectoryFd(root, root);
        if (fd < 0) return false;
        const int result = ::mkdirat(fd, ".kobrowse_trash", 0700);
        const int failure = errno; ::close(fd);
        if (result != 0 && failure != EEXIST) return false;
    }
    return safeLocalPath(root, trash) && QFileInfo(trash).isDir();
}

// Twenty random bits from the kernel CSPRNG, encoded as five hex digits.
// Collisions are retried; never fall back to a timestamp or overwrite an entry.
inline bool trashDestination(const QString &trash, const QString &name, bool isDir, QString &dest, QString &error,
                             QIODevice *entropy = nullptr, bool *wrapped = nullptr) {
    QString base = name, extension;
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (!isDir && dot > 0) { base = name.left(dot); extension = name.mid(dot); }
    const bool needsWrapper = name.size() + 6 > 255 || QFile::encodeName(name).size() + 6 > 255;
    if (wrapped) *wrapped = needsWrapper;
    if (needsWrapper) {
        // The shortened label is only the outer directory. The full original
        // name remains unchanged inside, including extensions and Unicode.
        base = name; extension.clear();
        while (base.size() > 180 || QFile::encodeName(base).size() > 180) {
            base.chop(1);
            if (!base.isEmpty() && base.at(base.size() - 1).isHighSurrogate()) base.chop(1);
        }
        while (base.endsWith(QLatin1Char('.')) || base.endsWith(QLatin1Char(' '))) base.chop(1);
        if (base.isEmpty()) base = QLatin1String("item");
    }
    QFile random(QLatin1String("/dev/urandom"));
    if (!entropy) {
        if (!random.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
            error = QCoreApplication::translate("FileOperations", "Недоступен источник случайных данных"); return false;
        }
        entropy = &random;
    }
    for (int attempt = 0; attempt < 64; ++attempt) {
        const QByteArray bytes = entropy->read(3);
        if (bytes.size() != 3) { error = QCoreApplication::translate("FileOperations", "Не удалось получить случайные данные"); return false; }
        const QString tail = QString::fromLatin1(bytes.toHex().left(5));
        const QString candidate = QDir(trash).filePath(base + QLatin1Char('_') + tail + extension);
        const QFileInfo info(candidate);
        if (!info.exists() && !info.isSymLink()) { dest = candidate; return true; }
    }
    error = QCoreApplication::translate("FileOperations", "Не удалось подобрать свободное имя в корзине"); return false;
}

// Moves may target the normal user area, or the trash root for a trash action.
// Trash contents may be moved out, but never the trash root or other protected entries.
inline bool moveLocalEntry(const QString &root, const QString &source, const QString &dest,
                           QString &error, bool toTrash = false, bool allowAdds = false, bool allowKobo = false,
                           AtomicRenameCall renameCall = nullptr) {
    const QString base = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString src = QDir::cleanPath(QFileInfo(source).absoluteFilePath());
    const QString dst = QDir::cleanPath(QFileInfo(dest).absoluteFilePath());
    const QString parent = QFileInfo(dst).absolutePath();
    const QString trash = base + QLatin1String("/.kobrowse_trash");
    const bool trashTarget = toTrash && pathWithin(parent, trash) && !isTrashMetadataPath(trash, dst);
    if (!safeLocalPath(base, src) || readOnlyLocalEntry(base, trash, src, allowAdds, allowKobo)
        || isTrashMetadataPath(trash, src) || isTrashMetadataPath(trash, dst)
        || !safeLocalPath(base, parent) || !QFileInfo(parent).isDir()
        || (!writableLocalDirectory(base, parent, allowAdds, allowKobo) && !trashTarget)
        || (!trashTarget && protectedLocalPath(base, dst, allowAdds, allowKobo))
        || !safeLocalPath(base, dst, true) || QFileInfo(dst).exists() || QFileInfo(dst).isSymLink()
        || (QFileInfo(src).isDir() && pathWithin(parent, src))) {
        error = QCoreApplication::translate("FileOperations", "Источник или место назначения защищены или недоступны"); return false;
    }
    const int result = renameNoReplaceInRoot(base, src, dst, renameCall);
    if (result) { error = atomicRenameError(result, dst); return false; }
    return true;
}

// Long names are kept verbatim inside a uniquely named wrapper directory.
// The source path is recorded before moving; the file's mtime becomes its
// deletion time so the existing date column can display it without a date field.
inline bool moveEntryToTrash(const QString &root, const QString &trash, const QString &src,
                             QString &error, bool allowAdds = false, bool allowKobo = false,
                             QIODevice *entropy = nullptr, bool *usedWrapper = nullptr,
                             QString *warning = nullptr) {
    if (usedWrapper) *usedWrapper = false;
    if (warning) warning->clear();
    if (!ensureTrashDirectory(root, trash)) { error = QCoreApplication::translate("FileOperations", "Корзина недоступна"); return false; }
    const QFileInfo fi(src);
    QString target; bool wrapped = false;
    if (!trashDestination(trash, fi.fileName(), fi.isDir(), target, error, entropy, &wrapped)) return false;
    if (!saveTrashEntryMetadata(root, trash, target, src, fi.fileName(), wrapped, error)) return false;
    if (!wrapped) {
        if (!moveLocalEntry(root, src, target, error, true, allowAdds, allowKobo)) {
            removeTrashEntryMetadata(root, trash, target);
            return false;
        }
        if (!setTrashModificationTimeToNow(target) && warning)
            *warning = QCoreApplication::translate("FileOperations", "Элемент перемещён, но дату удаления не удалось записать");
        return true;
    }
    const int trashFd = openLocalDirectoryFd(root, trash);
    if (trashFd < 0) {
        removeTrashEntryMetadata(root, trash, target);
        error = QCoreApplication::translate("FileOperations", "Корзина недоступна"); return false;
    }
    const QByteArray wrapperName = QFile::encodeName(QFileInfo(target).fileName());
    if (::mkdirat(trashFd, wrapperName.constData(), 0700) != 0) {
        const int result = errno; ::close(trashFd); removeTrashEntryMetadata(root, trash, target);
        error = atomicRenameError(result, target); return false;
    }
    const int wrapperFd = ::openat(trashFd, wrapperName.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat made;
    const bool identified = wrapperFd >= 0 && ::fstat(wrapperFd, &made) == 0;
    const QString inside = QDir(target).filePath(fi.fileName());
    const bool moved = identified && moveLocalEntry(root, src, inside, error, true, allowAdds, allowKobo);
    if (wrapperFd >= 0) ::close(wrapperFd);
    if (moved) {
        ::close(trashFd);
        if (usedWrapper) *usedWrapper = true;
        if ((!setTrashModificationTimeToNow(target) || !setTrashModificationTimeToNow(inside)) && warning)
            *warning = QCoreApplication::translate("FileOperations", "Элемент перемещён, но дату удаления не удалось записать");
        return true;
    }
    if (error.isEmpty()) error = QCoreApplication::translate("FileOperations", "Не удалось открыть папку в корзине");
    struct stat current;
    if (!identified || ::fstatat(trashFd, wrapperName.constData(), &current, AT_SYMLINK_NOFOLLOW) != 0
        || current.st_dev != made.st_dev || current.st_ino != made.st_ino || !S_ISDIR(current.st_mode)
        || ::unlinkat(trashFd, wrapperName.constData(), AT_REMOVEDIR) != 0)
        error += QCoreApplication::translate("FileOperations", "; проверьте папку в корзине: ") + target;
    ::close(trashFd);
    removeTrashEntryMetadata(root, trash, target);
    return false;
}

inline QString legacyTrashWrapperPrefix(const QString &originalName) {
    QString base = originalName;
    while (base.size() > 180 || QFile::encodeName(base).size() > 180) {
        base.chop(1);
        if (!base.isEmpty() && base.at(base.size() - 1).isHighSurrogate()) base.chop(1);
    }
    while (base.endsWith(QLatin1Char('.')) || base.endsWith(QLatin1Char(' '))) base.chop(1);
    return base.isEmpty() ? QLatin1String("item") : base;
}

inline bool legacyTrashWrapperPayload(const QString &entryPath, QString &payloadPath, QString &originalName) {
    const QFileInfo wrapper(entryPath);
    if (!wrapper.isDir() || wrapper.isSymLink()) return false;
    const QString entryName = wrapper.fileName();
    const QString prefix = legacyTrashOriginalName(entryName, true);
    if (prefix == entryName || legacyTrashWrapperPrefix(prefix) != prefix) return false;
    QFileInfoList children;
    if (!operationEntries(entryPath, children) || children.size() != 1) return false;
    const QFileInfo child = children.first();
    if (child.isSymLink() || child.fileName() == prefix
        || !child.fileName().startsWith(prefix)
        || (child.fileName().size() + 6 <= 255 && QFile::encodeName(child.fileName()).size() + 6 <= 255)
        || legacyTrashWrapperPrefix(child.fileName()) != prefix) return false;
    payloadPath = child.absoluteFilePath(); originalName = child.fileName();
    return true;
}

inline QString restoreTrashCandidateName(const QString &name, bool isDir, int suffix) {
    if (!suffix) return name;
    QString base = name, extension;
    if (!isDir) {
        const int dot = name.lastIndexOf(QLatin1Char('.'));
        if (dot > 0) { base = name.left(dot); extension = name.mid(dot); }
    }
    const QString tail = QLatin1Char('_') + QString::number(suffix);
    while (!base.isEmpty() && (base.size() + tail.size() + extension.size() > 255
            || QFile::encodeName(base + tail + extension).size() > 255)) {
        base.chop(1);
        if (!base.isEmpty() && base.at(base.size() - 1).isHighSurrogate()) base.chop(1);
    }
    return base.isEmpty() ? QString() : base + tail + extension;
}

inline bool restoreTrashEntry(const QString &root, const QString &trash, const QString &entryPath,
                              const QString &fallbackDirectory, bool allowAdds, bool allowKobo,
                              QString &restoredPath, QString &error, QString *warning = nullptr) {
    restoredPath.clear(); error.clear(); if (warning) warning->clear();
    QString entryName;
    if (!directTrashEntryName(trash, entryPath, entryName) || !safeLocalPath(root, entryPath)
        || isTrashMetadataPath(trash, entryPath)) {
        error = QCoreApplication::translate("FileOperations", "Выберите элемент верхнего уровня корзины"); return false;
    }
    TrashEntryMetadata metadata; bool hasMetadata = false;
    if (!loadTrashEntryMetadata(root, trash, entryPath, metadata, hasMetadata, error)) return false;

    QString payloadPath = entryPath;
    QString originalName;
    bool wrapped = false;
    QString targetDirectory;
    if (hasMetadata) {
        originalName = metadata.originalName;
        wrapped = metadata.wrapped;
        payloadPath = wrapped ? QDir(entryPath).filePath(originalName) : entryPath;
        const QString originalDirectory = QFileInfo(metadata.originalPath).absolutePath();
        if (safeLocalPath(root, originalDirectory) && QFileInfo(originalDirectory).isDir()
            && writableLocalDirectory(root, originalDirectory, allowAdds, allowKobo))
            targetDirectory = originalDirectory;
    } else {
        const QFileInfo item(entryPath);
        if (!legacyTrashWrapperPayload(entryPath, payloadPath, originalName))
            originalName = legacyTrashOriginalName(entryName, item.isDir());
        wrapped = payloadPath != entryPath;
    }
    if (targetDirectory.isEmpty()) {
        const QString fallback = QDir::cleanPath(QFileInfo(fallbackDirectory).absoluteFilePath());
        if (!fallbackDirectory.isEmpty() && safeLocalPath(root, fallback) && QFileInfo(fallback).isDir()
            && !pathWithin(fallback, trash) && writableLocalDirectory(root, fallback, allowAdds, allowKobo))
            targetDirectory = fallback;
    }
    if (targetDirectory.isEmpty()) {
        error = QCoreApplication::translate("FileOperations", "Исходная папка недоступна. Перейдите в нужную папку, откройте корзину снова и повторите восстановление");
        return false;
    }
    if (!safeLocalPath(root, payloadPath) || !QFileInfo(payloadPath).exists() || QFileInfo(payloadPath).isSymLink()
        || originalName.isEmpty() || originalName == QLatin1String(".") || originalName == QLatin1String("..")) {
        error = QCoreApplication::translate("FileOperations", "Элемент корзины отсутствует или повреждён"); return false;
    }
    if (wrapped) {
        QFileInfoList children;
        if (!operationEntries(entryPath, children) || children.size() != 1
            || children.first().absoluteFilePath() != payloadPath) {
            error = QCoreApplication::translate("FileOperations", "Папка длинного имени изменилась; восстановление остановлено"); return false;
        }
    }
    QFileInfoList existing;
    if (!operationEntries(targetDirectory, existing)) {
        error = QCoreApplication::translate("FileOperations", "Не удалось прочитать папку восстановления"); return false;
    }
    QSet<QString> occupied;
    for (const QFileInfo &item : existing)
        occupied.insert(item.fileName().normalized(QString::NormalizationForm_C).toCaseFolded());
    const bool isDir = QFileInfo(payloadPath).isDir();
    for (int suffix = 0; suffix < 100000; ++suffix) {
        const QString candidateName = restoreTrashCandidateName(originalName, isDir, suffix);
        if (candidateName.isEmpty() || QFile::encodeName(candidateName).isEmpty()
            || QFile::decodeName(QFile::encodeName(candidateName)) != candidateName) {
            error = QCoreApplication::translate("FileOperations", "Исходное имя слишком длинное для выбранной папки"); return false;
        }
        const QString folded = candidateName.normalized(QString::NormalizationForm_C).toCaseFolded();
        const QString destination = QDir(targetDirectory).filePath(candidateName);
        if (occupied.contains(folded) || QFileInfo(destination).exists() || QFileInfo(destination).isSymLink()) continue;
        if (!moveLocalEntry(root, payloadPath, destination, error, false, allowAdds, allowKobo)) {
            if (error == QCoreApplication::translate("FileOperations", "Имя уже занято")) { error.clear(); continue; }
            return false;
        }
        restoredPath = destination;
        if (wrapped && !removeTreeNoFollow(root, entryPath) && warning)
            *warning = QCoreApplication::translate("FileOperations", "Файл восстановлен, но пустую папку-обёртку не удалось убрать");
        if (hasMetadata && !removeTrashEntryMetadata(root, trash, entryPath) && warning)
            *warning = QCoreApplication::translate("FileOperations", "Файл восстановлен, но запись о его исходном месте осталась в корзине");
        return true;
    }
    error = QCoreApplication::translate("FileOperations", "Не удалось подобрать свободное имя для восстановления");
    return false;
}

enum FirmwareStatus { FirmwareUnavailable, FirmwareSupported, FirmwareUnsupported };

// Check /.kobo/version inside root without following symlinks. Missing or
// unreadable version metadata returns FirmwareUnavailable rather than forcing removal.
inline FirmwareStatus checkOnboardFirmware(const QString &root, QByteArray *rawVersion = nullptr) {
    if (rawVersion) rawVersion->clear();
    const QString versionPath = root + QLatin1String("/.kobo/version");
    const QFileInfo info(versionPath);
    if (!info.exists() || info.isSymLink() || !info.isFile() || !safeLocalPath(root, versionPath))
        return FirmwareUnavailable;
    QFile file(versionPath);
    if (!file.open(QIODevice::ReadOnly)) return FirmwareUnavailable;
    const QByteArray data = file.readAll();
    qulonglong parsed[3] = { 0, 0, 0 };
    if (file.error() != QFile::NoError || !parseKoboFirmwareVersion(data, parsed))
        return FirmwareUnavailable;
    if (rawVersion) *rawVersion = data;
    return minimumFirmwareSupported(data) ? FirmwareSupported : FirmwareUnsupported;
}

// Missing marker only requests removal if the app directory is actually present.
// An unavailable onboard mount or a symlink is not a request to uninstall.
inline bool uninstallRequested(const QString &root) {
    const QString app = root + QLatin1String("/.adds/kobrowse");
    const QString marker = app + QLatin1String("/uninstall");
    if (!safeLocalPath(root, app) || !QFileInfo(app).isDir()) return false;
    struct stat info;
    errno = 0;
    return ::lstat(QFile::encodeName(marker).constData(), &info) != 0 && errno == ENOENT;
}

// Mark the installed application for automatic uninstallation without following links.
inline bool requestAppUninstall(const QString &root, QString *error = nullptr) {
    if (error) error->clear();
    if (uninstallRequested(root)) return true;
    const QString app = root + QLatin1String("/.adds/kobrowse");
    const QString marker = app + QLatin1String("/uninstall");
    if (!safeLocalPath(root, app) || !QFileInfo(app).isDir()) {
        if (error) *error = QLatin1String("application directory unavailable");
        return false;
    }
    const QFileInfo markerInfo(marker);
    if (markerInfo.isSymLink() || !markerInfo.isFile() || !safeLocalPath(root, marker)) {
        if (error) *error = QLatin1String("uninstall marker is not a safe regular file");
        return false;
    }
    if (!QFile::remove(marker) || !uninstallRequested(root)) {
        if (error) *error = QLatin1String("failed to remove uninstall marker");
        return false;
    }
    return true;
}

// Preserve the complete app data directory, not just known settings and logs.
// Caller waits until NickelHook's failsafe has restored the plugin filename.
// The plugin path is supplied by the caller so tests can use a fake file.
inline bool cleanupAppInstall(const QString &root, const QString &plugin, QString &error) {
    const QString app = root + QLatin1String("/.adds/kobrowse");
    const QString menu = root + QLatin1String("/.adds/nm/kobrowse");
    const QString trash = root + QLatin1String("/.kobrowse_trash");
    if (!uninstallRequested(root) || !safeLocalPath(root, trash, true)
        || (!QFileInfo(trash).exists() && !QDir().mkdir(trash))
        || !safeLocalPath(root, trash) || !QFileInfo(trash).isDir()) {
        error = QCoreApplication::translate("FileOperations", "Каталог приложения или корзина недоступны"); return false;
    }
    const QFileInfo pluginInfo(plugin);
    if (!pluginInfo.exists() || !pluginInfo.isFile() || pluginInfo.isSymLink()) {
        error = QCoreApplication::translate("FileOperations", "Библиотека приложения недоступна"); return false;
    }
    const QString prefix = trash + QLatin1String("/kobrowse-uninstall-")
        + QDateTime::currentDateTime().toString(QLatin1String("yyyyMMdd-hhmmss"));
    QString backup = prefix;
    for (int n = 1; QFileInfo(backup).exists() || QFileInfo(backup).isSymLink(); ++n)
        backup = prefix + QLatin1Char('-') + QString::number(n);
    if (!uninstallRequested(root) || !safeLocalPath(root, backup, true) || renameNoReplaceInRoot(root, app, backup) != 0) {
        error = QCoreApplication::translate("FileOperations", "Не удалось сохранить настройки и журнал в корзине"); return false;
    }
    if (!QFile::remove(plugin)) {
        error = QCoreApplication::translate("FileOperations", "Не удалось удалить библиотеку");
        if (!safeLocalPath(root, app, true) || renameNoReplaceInRoot(root, backup, app) != 0)
            error += QCoreApplication::translate("FileOperations", "; данные остались в корзине: ") + backup;
        return false;
    }
    const QFileInfo menuInfo(menu);
    if ((menuInfo.exists() || menuInfo.isSymLink()) && !removeTreeNoFollow(root, menu)) {
        error = QCoreApplication::translate("FileOperations", "Библиотека удалена, пункт меню остался; данные в корзине: ") + backup;
        return false;
    }
    return true;
}

// Copy into an isolated sibling directory; publish the completed entry only.
// Optional hooks allow deterministic failure/cancellation injection in tests.
typedef bool (*CopyFileOperation)(const QString &, const QString &);
typedef void (*CopyChunkHook)(OperationCancel *, qint64);
inline bool copyCancelled(OperationCancel *cancel, QString &error) {
    if (!cancel || !cancel->requested()) return false;
    error = QCoreApplication::translate("FileOperations", "Копирование отменено"); return true;
}
// Режим исходника переносим по пути: у QFile, открытого готовым дескриптором,
// нет имени, и Qt в этом случае применяет chmod к пустому пути — на прошивке
// это ENOENT, то есть предупреждение на каждой копии. Сначала сравниваем
// фактические режимы: на FAT они синтезируются из опций монтирования, поэтому
// у копии те же биты и менять нечего. Предупреждаем только о реальной потере
// исполняемости, а не о любом отказе chmod.
inline void carryFilePermissions(const QString &src, const QString &dst, QString &warning) {
    const QByteArray srcPath = QFile::encodeName(src), dstPath = QFile::encodeName(dst);
    struct stat source, target;
    if (::stat(srcPath.constData(), &source) != 0 || ::stat(dstPath.constData(), &target) != 0) return;
    // Только биты прав: setuid/setgid копии не нужны и небезопасны.
    const mode_t mask = 0777;
    if ((source.st_mode & mask) == (target.st_mode & mask)) return;
    if (::chmod(dstPath.constData(), source.st_mode & mask) == 0) return;
    const int code = errno;
    // Отказ chmod ещё не означает потерю: проверяем, что получилось на диске.
    if (::stat(dstPath.constData(), &target) == 0
        && ((source.st_mode ^ target.st_mode) & 0111) == 0) return;
    const QString note = QCoreApplication::translate("FileOperations", "Права на запуск не перенесены (%1); файл скопирован")
                             .arg(QString::fromLocal8Bit(std::strerror(code)));
    warning = warning.isEmpty() ? note : warning + QString::fromUtf8("; ") + note;
}
#ifdef KOBROWSE_FILE_FAILURE_TEST
inline bool (*&copyWriteFailureHook())(const QString &, qint64) {
    static bool (*hook)(const QString &, qint64) = nullptr;
    return hook;
}
#endif
inline bool copyFileInChunks(const QString &src, const QString &dst, OperationCancel *cancel,
                             QString &error, CopyChunkHook hook) {
    QFile input(src);
    if (!input.open(QIODevice::ReadOnly)) { error = QCoreApplication::translate("FileOperations", "Не удалось прочитать файл"); return false; }
    const int fd = ::open(QFile::encodeName(dst).constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) { error = QCoreApplication::translate("FileOperations", "Не удалось создать временный файл"); return false; }
    QFile output;
    if (!output.open(fd, QIODevice::WriteOnly, QFile::AutoCloseHandle)) {
        ::close(fd); error = QCoreApplication::translate("FileOperations", "Не удалось открыть временный файл"); return false;
    }
    char bytes[32768]; qint64 total = 0;
    for (;;) {
        if (copyCancelled(cancel, error)) return false;
        const qint64 size = input.read(bytes, sizeof(bytes));
        if (size < 0) { error = QCoreApplication::translate("FileOperations", "Ошибка чтения файла"); return false; }
        if (!size) break;
        qint64 written = 0;
        while (written < size) {
            if (copyCancelled(cancel, error)) return false;
#ifdef KOBROWSE_FILE_FAILURE_TEST
            const auto fail = copyWriteFailureHook();
            const qint64 n = fail && fail(src, total + written)
                ? (errno = ENOSPC, qint64(-1)) : output.write(bytes + written, size - written);
#else
            const qint64 n = output.write(bytes + written, size - written);
#endif
            if (n <= 0) { error = QCoreApplication::translate("FileOperations", "Ошибка записи файла"); return false; }
            written += n;
        }
        total += size;
        if (hook) hook(cancel, total);
    }
    if (copyCancelled(cancel, error)) return false;
    // QFSFileEngine::flush() для файла, открытого по дескриптору, в одних
    // версиях Qt ничего не делает, в других вызывает fsync. Поэтому проверяем
    // его, но различаем полную карту и прочие отказы: при нехватке места файл
    // публиковать нельзя, при прочих ошибках синхронизации данные уже записаны
    // и копию терять незачем — достаточно предупредить.
    if (!output.flush()) {
        const int syncError = errno;
        if (syncError == ENOSPC) {
            error = QCoreApplication::translate("FileOperations", "На карте закончилось место (%1)")
                    .arg(QString::fromLocal8Bit(std::strerror(syncError)));
            return false;
        }
        error = QCoreApplication::translate("FileOperations", "Карта не подтвердила запись (%1); файл скопирован")
                .arg(QString::fromLocal8Bit(std::strerror(syncError)));
    }
    // На FAT права синтезируются из опций монтирования, и смена режима там может
    // быть запрещена. Отказ chmod не отменяет уже готовую копию: переносим права
    // по возможности и предупреждаем только о потере исполнимости.
    carryFilePermissions(src, dst, error);
    return true;
}
inline bool copyStagedContents(const QString &root, const QString &src, const QString &dst,
                               QString &error, CopyFileOperation copyFile, OperationCancel *cancel = nullptr,
                               CopyChunkHook hook = nullptr) {
    if (copyCancelled(cancel, error)) return false;
    if (!safeLocalPath(root, src)) { error = QCoreApplication::translate("FileOperations", "Источник недоступен"); return false; }
    const QFileInfo fi(src);
    if (fi.isDir()) {
        if (!QDir().mkdir(dst)) { error = QCoreApplication::translate("FileOperations", "Не удалось создать временную папку"); return false; }
        if (!QDir(src).isReadable()) { error = QCoreApplication::translate("FileOperations", "Не удалось прочитать папку"); return false; }
        QFileInfoList children;
        if (!operationEntries(src, children)) { error = QCoreApplication::translate("FileOperations", "Не удалось прочитать содержимое папки"); return false; }
        for (const QFileInfo &child : children)
            if (!copyStagedContents(root, child.absoluteFilePath(), dst + QLatin1Char('/') + child.fileName(), error, copyFile, cancel, hook))
                return false;
        return !copyCancelled(cancel, error);
    }
    if (!fi.isFile()) { error = QCoreApplication::translate("FileOperations", "Не удалось скопировать: ") + fi.fileName(); return false; }
    if (cancel && !copyFile) return copyFileInChunks(src, dst, cancel, error, hook);
    if (!(copyFile ? copyFile(src, dst) : QFile::copy(src, dst))) {
        error = QCoreApplication::translate("FileOperations", "Не удалось скопировать: ") + fi.fileName(); return false;
    }
    return !copyCancelled(cancel, error);
}
inline bool copyStagedTree(const QString &root, const QString &src, const QString &dst,
                           QString &error, CopyFileOperation copyFile = nullptr, bool allowAdds = false, bool allowKobo = false,
                           OperationCancel *cancel = nullptr, CopyChunkHook hook = nullptr, const struct stat *replace = nullptr) {
    // Публикация одного элемента не прерывает пакет: токен возвращается в
    // рабочее состояние, чтобы запрос во время публикации остановил следующий
    // элемент. Вызывающий завершает токен сам (см. PasteRunner).
    struct PublicationToken {
        OperationCancel *token; bool active;
        ~PublicationToken() { if (token && active) token->endPublication(); }
    } publication = { cancel, false };
    if (copyCancelled(cancel, error)) return false;
    const QFileInfo source(src), target(dst);
    const QString parent = target.absolutePath();
    const QString trash = QDir::cleanPath(QFileInfo(root).absoluteFilePath()) + QLatin1String("/.kobrowse_trash");
    if (trashSubtreePath(root, src) || trashSubtreePath(root, dst) || trashSubtreePath(root, parent)
        || readOnlyLocalEntry(root, trash, src, allowAdds, allowKobo) || !safeCopyTree(root, src, cancel)
        || !safeLocalPath(root, parent) || !QFileInfo(parent).isDir()
        || !writableLocalDirectory(root, parent, allowAdds, allowKobo)
        || protectedLocalPath(root, dst, allowAdds, allowKobo)
        || !safeLocalPath(root, dst, true) || (!replace && target.exists()) || target.isSymLink()
        || (source.isDir() && pathWithin(parent, source.absoluteFilePath()))) {
        if (!copyCancelled(cancel, error)) error = QCoreApplication::translate("FileOperations", "Источник или место назначения недоступны");
        return false;
    }
    QTemporaryDir temporary(parent + QLatin1String("/.kobrowse-copy-XXXXXX"));
    if (!temporary.isValid() || !safeLocalPath(root, temporary.path())) {
        error = QCoreApplication::translate("FileOperations", "Не удалось создать временную папку"); return false;
    }
    temporary.setAutoRemove(false);
    const auto cleanup = [&temporary, &error]() {
        if (!temporary.remove()) error += QCoreApplication::translate("FileOperations", "; временную папку не удалось удалить: ") + temporary.path();
    };
    const QString staged = temporary.path() + QLatin1String("/entry");
    if (!copyStagedContents(root, src, staged, error, copyFile, cancel, hook)) {
        cleanup(); return false;
    }
    if (!safeLocalPath(root, dst, true) || (!replace && QFileInfo(dst).exists()) || QFileInfo(dst).isSymLink()) {
        error = QCoreApplication::translate("FileOperations", "Не удалось сохранить копию");
        cleanup(); return false;
    }
    // A cancellation can win until publication starts. After this atomic
    // hand-off a late request cannot relabel a published file as cancelled.
    if (cancel && !cancel->beginPublication()) {
        error = QCoreApplication::translate("FileOperations", "Копирование отменено"); cleanup(); return false;
    }
    publication.active = cancel != nullptr;
    const int result = replace ? replaceRegularInRoot(root, staged, dst, *replace)
                               : renameNoReplaceInRoot(root, staged, dst);
    if (result) {
        error = atomicRenameError(result, dst);
        cleanup(); return false;
    }
    if (!temporary.remove()) {
        error = QCoreApplication::translate("FileOperations", "Копия создана, но временную папку не удалось удалить: ") + temporary.path();
    }
    return true;
}

// Create exactly one child without overwriting any existing name or link.
inline bool createLocalDirectory(const QString &root, const QString &parent, const QString &name,
                                 QString &error, bool allowAdds = false, bool allowKobo = false) {
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")
        || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))
        || name.contains(QChar(0)) || name.contains(QLatin1Char('\n')) || name.contains(QLatin1Char('\r'))) {
        error = QCoreApplication::translate("FileOperations", "Недопустимое имя"); return false;
    }
    if (name.size() > 255 || name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        error = QCoreApplication::translate("FileOperations", "Недопустимое имя"); return false;
    }
    for (int i = 0; i < name.size(); ++i) {
        if (name.at(i).unicode() < 32 || name.at(i).unicode() == 127
            || QString::fromLatin1(":*?\"<>|").contains(name.at(i))) {
            error = QCoreApplication::translate("FileOperations", "Недопустимое имя"); return false;
        }
    }
    const QString stem = name.section(QLatin1Char('.'), 0, 0).toUpper();
    if (stem == QLatin1String("CON") || stem == QLatin1String("PRN") || stem == QLatin1String("AUX") || stem == QLatin1String("NUL")
        || (stem.size() == 4 && (stem.startsWith(QLatin1String("COM")) || stem.startsWith(QLatin1String("LPT")))
            && stem.at(3) >= QLatin1Char('1') && stem.at(3) <= QLatin1Char('9'))) {
        error = QCoreApplication::translate("FileOperations", "Недопустимое имя"); return false;
    }
    if (!safeLocalPath(root, parent) || !QFileInfo(parent).isDir() || !writableLocalDirectory(root, parent, allowAdds, allowKobo)) {
        error = QCoreApplication::translate("FileOperations", "Папка недоступна для изменений"); return false;
    }
    QFileInfoList existing;
    if (!operationEntries(parent, existing)) { error = QCoreApplication::translate("FileOperations", "Не удалось прочитать папку"); return false; }
    const QString folded = name.normalized(QString::NormalizationForm_C).toCaseFolded();
    for (const QFileInfo &item : existing) {
        if (item.fileName().normalized(QString::NormalizationForm_C).toCaseFolded() == folded) {
            error = QCoreApplication::translate("FileOperations", "Имя уже занято или недоступно"); return false;
        }
    }
    const QString dest = QDir(parent).filePath(name);
    if (protectedLocalPath(root, dest, allowAdds, allowKobo) || !safeLocalPath(root, dest, true)
        || QFileInfo(dest).exists() || QFileInfo(dest).isSymLink()) {
        error = QCoreApplication::translate("FileOperations", "Имя уже занято или недоступно"); return false;
    }
    // Reserve the name atomically in the opened parent, without following links.
    const int fd = openLocalDirectoryFd(root, parent);
    if (fd < 0) { error = QCoreApplication::translate("FileOperations", "Папка недоступна для изменений"); return false; }
    const int result = ::mkdirat(fd, QFile::encodeName(name).constData(), 0777);
    ::close(fd);
    if (result != 0) { error = QCoreApplication::translate("FileOperations", "Не удалось создать папку"); return false; }
    return true;
}

// Injectable only for failure-path tests; production uses renameNoReplaceInRoot.
typedef int (*CaseRenameCall)(const QString &, const QString &, const QString &);
inline int caseRenameMove(const QString &root, const QString &source, const QString &destination, CaseRenameCall call) {
    return call ? call(root, source, destination) : renameNoReplaceInRoot(root, source, destination);
}
// Rename one local, non-protected entry; never replace an existing destination.
inline bool renameLocalEntry(const QString &root, const QString &source, const QString &name, QString &error,
                             bool allowAdds = false, bool allowKobo = false, CaseRenameCall caseMove = nullptr) {
    error.clear();
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")
        || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))
        || name.contains(QChar(0)) || name.contains(QLatin1Char('\n')) || name.contains(QLatin1Char('\r'))) {
        error = QCoreApplication::translate("FileOperations", "Недопустимое имя"); return false;
    }
    if (!safeLocalPath(root, source) || protectedLocalPath(root, source, allowAdds, allowKobo)) {
        error = QCoreApplication::translate("FileOperations", "Ссылка или защищённый путь недоступны"); return false;
    }
    const QFileInfo fi(source);
    const QString dest = fi.absolutePath() + QLatin1Char('/') + name;
    if (dest == source) return true;
    if (protectedLocalPath(root, dest, allowAdds, allowKobo) || !safeLocalPath(root, dest, true)) {
        error = QCoreApplication::translate("FileOperations", "Имя уже занято или недоступно"); return false;
    }
    if (QFileInfo(dest).exists() || QFileInfo(dest).isSymLink()) {
        // On VFAT a case-only spelling resolves to the source itself. Never
        // treat another directory entry (including a hard link) as that source.
        const QString oldName = fi.fileName();
        struct stat before, target;
        QFileInfoList entries;
        bool exactDestination = false, exactSource = false;
        if (oldName.toCaseFolded() != name.toCaseFolded()
            || !operationEntries(fi.absolutePath(), entries)
            || ::lstat(QFile::encodeName(source).constData(), &before) != 0
            || ::lstat(QFile::encodeName(dest).constData(), &target) != 0
            || (!S_ISREG(before.st_mode) && !S_ISDIR(before.st_mode))
            || before.st_dev != target.st_dev || before.st_ino != target.st_ino) {
            error = QCoreApplication::translate("FileOperations", "Имя уже занято или недоступно"); return false;
        }
        for (const QFileInfo &entry : entries) {
            if (entry.fileName() == name) exactDestination = true;
            if (entry.fileName() == oldName) exactSource = true;
        }
        if (exactDestination || !exactSource) {
            error = QCoreApplication::translate("FileOperations", "Имя уже занято или недоступно"); return false;
        }
        // Rename via a private directory: a direct case-only rename can be a
        // no-op on VFAT. Preserve the staged entry if final rename and rollback
        // both fail; never recursively remove it.
        QTemporaryDir temporary(fi.absolutePath() + QLatin1String("/.kobrowse-rename-XXXXXX"));
        if (!temporary.isValid()) { error = QCoreApplication::translate("FileOperations", "Не удалось создать временную папку"); return false; }
        temporary.setAutoRemove(false);
        // Preserve the original leaf name inside the staging directory, so it
        // remains identifiable after an interruption before the final rename.
        const QString staged = QDir(temporary.path()).filePath(oldName);
        int result = caseRenameMove(root, source, staged, caseMove);
        if (result) {
            error = atomicRenameError(result, staged);
            if (::rmdir(QFile::encodeName(temporary.path()).constData()) != 0) error += QCoreApplication::translate("FileOperations", "; временная папка: ") + temporary.path();
            return false;
        }
        result = caseRenameMove(root, staged, dest, caseMove);
        if (result) {
            error = atomicRenameError(result, dest);
            const int rollback = caseRenameMove(root, staged, source, caseMove);
            if (rollback) error += QCoreApplication::translate("FileOperations", "; возврат не выполнен, проверьте: ") + staged;
            else if (::rmdir(QFile::encodeName(temporary.path()).constData()) != 0) error += QCoreApplication::translate("FileOperations", "; временная папка: ") + temporary.path();
            return false;
        }
        if (::rmdir(QFile::encodeName(temporary.path()).constData()) != 0) error = QCoreApplication::translate("FileOperations", "Переименовано, но осталась временная папка: ") + temporary.path();
        return true;
    }
    const int result = renameNoReplaceInRoot(root, source, dest);
    if (result) { error = atomicRenameError(result, dest); return false; }
    return true;
}

inline QString archiveDestination(const QString &dir, const QString &firstName) {
    const QString base = dir + QLatin1Char('/') + firstName;
    QString candidate = base + QLatin1String(".zip");
    for (int n = 1; QFileInfo(candidate).exists() || QFileInfo(candidate).isSymLink(); ++n)
        candidate = base + QLatin1Char('_') + QString::number(n) + QLatin1String(".zip");
    return candidate;
}
#endif
