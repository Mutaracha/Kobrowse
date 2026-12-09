#ifndef KOBROWSE_TRASH_METADATA_H
#define KOBROWSE_TRASH_METADATA_H

#include <QCoreApplication>
#include "file_policy.h"
#include "atomic_file_ops.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegExp>
#include <QString>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// This hidden directory is reserved for per-entry source-path records. Records
// are keyed by a hash of the top-level trash entry name, so long VFAT names do
// not produce overlong metadata filenames.
inline QString trashMetadataDirectoryPath(const QString &trash) {
    return QDir(trash).filePath(trashMetadataDirectoryName());
}
struct TrashEntryMetadata {
    QString entryName;
    QString originalPath;
    QString originalName;
    bool wrapped;
    TrashEntryMetadata() : wrapped(false) {}
};

inline QString trashMetadataFileName(const QString &entryName) {
    const QByteArray encoded = QFile::encodeName(entryName);
    if (encoded.isEmpty() || QFile::decodeName(encoded) != entryName) return QString();
    return QString::fromLatin1(QCryptographicHash::hash(encoded, QCryptographicHash::Sha256).toHex())
        + QLatin1String(".json");
}
inline bool directTrashEntryName(const QString &trash, const QString &entryPath, QString &entryName) {
    const QString bin = QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    const QString item = QDir::cleanPath(QFileInfo(entryPath).absoluteFilePath());
    if (item == bin || QFileInfo(item).absolutePath() != bin || isTrashMetadataPath(bin, item)) return false;
    entryName = QFileInfo(item).fileName();
    return !entryName.isEmpty() && entryName != QLatin1String(".") && entryName != QLatin1String("..");
}

inline int openTrashMetadataDirectory(const QString &root, const QString &trash, bool create) {
    const QString base = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString bin = QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    if (bin != base + QLatin1String("/.kobrowse_trash")) { errno = EPERM; return -1; }
    const int trashFd = openLocalDirectoryFd(base, bin);
    if (trashFd < 0) return -1;
    if (create && ::mkdirat(trashFd, QFile::encodeName(trashMetadataDirectoryName()).constData(), 0700) != 0
        && errno != EEXIST) {
        const int saved = errno; ::close(trashFd); errno = saved; return -1;
    }
    const int metadataFd = ::openat(trashFd, QFile::encodeName(trashMetadataDirectoryName()).constData(),
                                    O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    const int saved = errno;
    ::close(trashFd);
    errno = saved;
    if (metadataFd < 0) return -1;
    struct stat info;
    if (::fstat(metadataFd, &info) != 0) {
        const int failure = errno; ::close(metadataFd); errno = failure; return -1;
    }
    if (!S_ISDIR(info.st_mode)) { ::close(metadataFd); errno = ENOTDIR; return -1; }
    return metadataFd;
}

#ifdef KOBROWSE_FILE_FAILURE_TEST
inline ssize_t (*&trashMetadataWriteHook())(int, const void *, size_t) {
    static ssize_t (*hook)(int, const void *, size_t) = nullptr;
    return hook;
}
#endif
inline bool trashMetadataWriteAll(int fd, const QByteArray &data) {
    qint64 written = 0;
    while (written < data.size()) {
#ifdef KOBROWSE_FILE_FAILURE_TEST
        const auto writeBytes = trashMetadataWriteHook() ? trashMetadataWriteHook() : ::write;
#else
        const auto writeBytes = ::write;
#endif
        const ssize_t n = writeBytes(fd, data.constData() + written, size_t(data.size() - written));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        written += n;
    }
    return true;
}
inline bool writeTrashEntryMetadataRecord(const QString &root, const QString &trash, const QString &entryName,
                                          const QString &relativeSource, const QString &originalName,
                                          bool wrapped, QString &error) {
    const QString base = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString bin = QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    const QString metadataName = trashMetadataFileName(entryName);
    if (metadataName.isEmpty()) { error = QCoreApplication::translate("TrashMetadata", "Не удалось определить запись корзины"); return false; }
    QJsonObject object;
    object.insert(QLatin1String("version"), 1);
    object.insert(QLatin1String("entry"), entryName);
    object.insert(QLatin1String("source"), relativeSource);
    object.insert(QLatin1String("name"), originalName);
    object.insert(QLatin1String("wrapped"), wrapped);
    const QByteArray data = QJsonDocument(object).toJson(QJsonDocument::Compact);
    const int directory = openTrashMetadataDirectory(base, bin, true);
    if (directory < 0) { error = QCoreApplication::translate("TrashMetadata", "Не удалось открыть метаданные корзины"); return false; }
    const QByteArray fileName = QFile::encodeName(metadataName);
    const int fd = ::openat(directory, fileName.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        const int failure = errno; ::close(directory);
        error = QCoreApplication::translate("TrashMetadata", "Не удалось сохранить сведения о месте удаления (ошибка %1)").arg(failure);
        return false;
    }
    bool ok = trashMetadataWriteAll(fd, data) && ::fsync(fd) == 0;
    const int writeError = errno;
    if (::close(fd) != 0) ok = false;
    if (!ok) {
        ::unlinkat(directory, fileName.constData(), 0);
        error = QCoreApplication::translate("TrashMetadata", "Не удалось полностью сохранить сведения о месте удаления (ошибка %1)")
                    .arg(writeError ? writeError : EIO);
    }
    ::close(directory);
    return ok;
}
inline bool saveTrashEntryMetadata(const QString &root, const QString &trash, const QString &entryPath,
                                   const QString &originalPath, const QString &originalName,
                                   bool wrapped, QString &error) {
    QString entryName;
    const QString base = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString source = QDir::cleanPath(QFileInfo(originalPath).absoluteFilePath());
    const QString bin = QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    const QString entry = QDir::cleanPath(QFileInfo(entryPath).absoluteFilePath());
    if (!directTrashEntryName(bin, entry, entryName) || !safeLocalPath(base, source)
        || source == base || pathWithin(source, bin) || isTrashMetadataPath(bin, source)
        || QFileInfo(source).fileName() != originalName) {
        error = QCoreApplication::translate("TrashMetadata", "Не удалось подготовить сведения для восстановления"); return false;
    }
    const QByteArray sourceBytes = QFile::encodeName(source);
    if (sourceBytes.isEmpty() || QFile::decodeName(sourceBytes) != source) {
        error = QCoreApplication::translate("TrashMetadata", "Путь источника нельзя сохранить без потерь"); return false;
    }
    return writeTrashEntryMetadataRecord(base, bin, entryName, source.mid(base.size() + 1),
                                         originalName, wrapped, error);
}

// found=false means this is a legacy entry without stored source information.
// A present but malformed record is an error: do not silently restore it to an
// unrelated folder.
inline bool loadTrashEntryMetadata(const QString &root, const QString &trash, const QString &entryPath,
                                   TrashEntryMetadata &metadata, bool &found, QString &error) {
    found = false; metadata = TrashEntryMetadata();
    QString entryName;
    if (!directTrashEntryName(trash, entryPath, entryName)) {
        error = QCoreApplication::translate("TrashMetadata", "Элемент не является записью верхнего уровня корзины"); return false;
    }
    const QString fileName = trashMetadataFileName(entryName);
    if (fileName.isEmpty()) { error = QCoreApplication::translate("TrashMetadata", "Не удалось определить запись корзины"); return false; }
    const QString base = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString bin = QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    const int directory = openTrashMetadataDirectory(base, bin, false);
    if (directory < 0) {
        if (errno == ENOENT) return true;
        error = QCoreApplication::translate("TrashMetadata", "Не удалось прочитать метаданные корзины"); return false;
    }
    const QByteArray encoded = QFile::encodeName(fileName);
    const int fd = ::openat(directory, encoded.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    const int openError = errno;
    ::close(directory);
    if (fd < 0) {
        if (openError == ENOENT) return true;
        error = QCoreApplication::translate("TrashMetadata", "Не удалось открыть сведения о записи корзины"); return false;
    }
    found = true;
    struct stat info;
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0 || info.st_size > 16384) {
        ::close(fd); error = QCoreApplication::translate("TrashMetadata", "Повреждены сведения о записи корзины"); return false;
    }
    QByteArray data; data.resize(int(info.st_size));
    qint64 offset = 0;
    while (offset < data.size()) {
        const ssize_t n = ::read(fd, data.data() + offset, size_t(data.size() - offset));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ::close(fd); error = QCoreApplication::translate("TrashMetadata", "Не удалось полностью прочитать сведения корзины"); return false; }
        offset += n;
    }
    ::close(fd);
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        error = QCoreApplication::translate("TrashMetadata", "Повреждён формат сведений о записи корзины"); return false;
    }
    const QJsonObject object = doc.object();
    const QString relative = object.value(QLatin1String("source")).toString();
    const QString name = object.value(QLatin1String("name")).toString();
    if (object.value(QLatin1String("version")).toInt() != 1
        || object.value(QLatin1String("entry")).toString() != entryName
        || relative.isEmpty() || relative.startsWith(QLatin1Char('/'))
        || QDir::cleanPath(relative) != relative || relative == QLatin1String(".")
        || relative.split(QLatin1Char('/')).contains(QLatin1String(".."))
        || name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")
        || QFile::encodeName(name).isEmpty() || QFile::decodeName(QFile::encodeName(name)) != name
        || !object.value(QLatin1String("wrapped")).isBool()) {
        error = QCoreApplication::translate("TrashMetadata", "Некорректные сведения о пути записи корзины"); return false;
    }
    const QString source = QDir(base).filePath(relative);
    if (!pathWithin(QDir::cleanPath(source), base) || pathWithin(QDir::cleanPath(source), bin)
        || QFileInfo(source).fileName() != name) {
        error = QCoreApplication::translate("TrashMetadata", "Путь восстановления выходит за допустимую область"); return false;
    }
    metadata.entryName = entryName;
    metadata.originalPath = QDir::cleanPath(source);
    metadata.originalName = name;
    metadata.wrapped = object.value(QLatin1String("wrapped")).toBool();
    return true;
}

inline bool removeTrashEntryMetadata(const QString &root, const QString &trash, const QString &entryPath) {
    QString entryName;
    if (!directTrashEntryName(trash, entryPath, entryName)) return false;
    const QString fileName = trashMetadataFileName(entryName);
    if (fileName.isEmpty()) return false;
    const int directory = openTrashMetadataDirectory(root, trash, false);
    if (directory < 0) return errno == ENOENT;
    const QByteArray encoded = QFile::encodeName(fileName);
    const int result = ::unlinkat(directory, encoded.constData(), 0);
    const int failure = errno;
    ::close(directory);
    return result == 0 || failure == ENOENT;
}

inline bool setTrashModificationTimeToNow(const QString &path) {
    const QByteArray encoded = QFile::encodeName(path);
    if (encoded.isEmpty() || QFile::decodeName(encoded) != path) return false;
    struct stat info;
    if (::lstat(encoded.constData(), &info) != 0 || S_ISLNK(info.st_mode)) return false;
    struct timespec now;
    if (::clock_gettime(CLOCK_REALTIME, &now) != 0) return false;
    struct timespec times[2];
    times[0].tv_sec = info.st_atime; times[0].tv_nsec = 0;
    times[1] = now;
    return ::utimensat(AT_FDCWD, encoded.constData(), times, AT_SYMLINK_NOFOLLOW) == 0;
}

inline QDateTime legacyTrashDeletionTime(const QString &entryName) {
    if (entryName.size() < 16 || entryName.at(15) != QLatin1Char('_')) return QDateTime();
    const QString stamp = entryName.left(15);
    if (QRegExp(QLatin1String("^[0-9]{8}-[0-9]{6}$")).indexIn(stamp) != 0) return QDateTime();
    return QDateTime::fromString(stamp, QLatin1String("yyyyMMdd-hhmmss"));
}
inline QString legacyTrashOriginalName(const QString &entryName, bool isDir) {
    const QDateTime timestamp = legacyTrashDeletionTime(entryName);
    if (timestamp.isValid()) return entryName.mid(16);
    QString base = entryName, extension;
    if (!isDir) {
        const int dot = entryName.lastIndexOf(QLatin1Char('.'));
        if (dot > 0) { base = entryName.left(dot); extension = entryName.mid(dot); }
    }
    if (base.size() >= 6 && base.at(base.size() - 6) == QLatin1Char('_')
        && QRegExp(QLatin1String("^[0-9a-fA-F]{5}$")).indexIn(base.mid(base.size() - 5)) == 0) {
        base.chop(6);
        return base + extension;
    }
    return entryName;
}

#endif
