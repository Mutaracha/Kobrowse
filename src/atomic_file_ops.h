#ifndef KOBROWSE_ATOMIC_FILE_OPS_H
#define KOBROWSE_ATOMIC_FILE_OPS_H

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

// Traverse from an opened root using O_NOFOLLOW for every relative component.
// Open descriptors pin parent directories even if their pathnames are replaced.
inline int openLocalDirectoryFd(const QString &root, const QString &path) {
    const QString base = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString target = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (target != base && !target.startsWith(base + QLatin1Char('/'))) { errno = EPERM; return -1; }
    int fd = ::open(QFile::encodeName(base).constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (target == base) return fd;
    const QStringList parts = target.mid(base.size() + 1).split(QLatin1Char('/'));
    for (const QString &part : parts) {
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String("..")) {
            ::close(fd); errno = EPERM; return -1;
        }
        const int next = ::openat(fd, QFile::encodeName(part).constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (next < 0) { const int saved = errno; ::close(fd); errno = saved; return -1; }
        ::close(fd); fd = next;
    }
    return fd;
}

// Native renameat2 does not overwrite even if the destination appears after preflight.
typedef int (*AtomicRenameCall)(int, const char *, int, const char *);
inline int kernelRenameNoReplace(int fromFd, const char *from, int toFd, const char *to) {
#if defined(SYS_renameat2)
    const long number = SYS_renameat2;
#elif defined(__arm__)
    const long number = 382;
#else
    Q_UNUSED(fromFd); Q_UNUSED(from); Q_UNUSED(toFd); Q_UNUSED(to);
    return ENOSYS;
#endif
#if defined(SYS_renameat2) || defined(__arm__)
    if (::syscall(number, fromFd, from, toFd, to, 1U) == 0) return 0;
    return errno;
#endif
}
// Fallback for old VFAT: atomically reserve an empty entry, check its identity,
// and rename over that reservation. The final check and rename are NOT atomic
// with respect to a concurrent process replacing the reservation.
typedef void (*AtomicReservationHook)(int, const char *);
inline int renameOverReservation(int fromFd, const char *from, int toFd, const char *to,
                                 bool directory, AtomicReservationHook hook = nullptr) {
    int fd = -1;
    if (directory) {
        if (::mkdirat(toFd, to, 0700) != 0) return errno;
        fd = ::openat(toFd, to, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    } else {
        fd = ::openat(toFd, to, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0) return errno;
    }
    if (fd < 0) return EUCLEAN; // Could not verify or safely clean the reservation.
    struct stat reserved, current;
    const bool identified = ::fstat(fd, &reserved) == 0;
    if (hook) hook(toFd, to);
    const bool same = identified && ::fstatat(toFd, to, &current, AT_SYMLINK_NOFOLLOW) == 0
        && current.st_dev == reserved.st_dev && current.st_ino == reserved.st_ino
        && (directory ? S_ISDIR(current.st_mode) : S_ISREG(current.st_mode) && current.st_size == 0);
    int result = ESTALE;
    if (same) result = ::renameat(fromFd, from, toFd, to) == 0 ? 0 : errno;
    if (result != 0 && same) {
        struct stat again;
        if (::fstatat(toFd, to, &again, AT_SYMLINK_NOFOLLOW) != 0 || again.st_dev != reserved.st_dev
            || again.st_ino != reserved.st_ino || (!directory && (!S_ISREG(again.st_mode) || again.st_size != 0))
            || ::unlinkat(toFd, to, directory ? AT_REMOVEDIR : 0) != 0) result = EUCLEAN;
    }
    ::close(fd); return result;
}
inline int renameNoReplaceInRoot(const QString &root, const QString &source, const QString &destination,
                                 AtomicRenameCall call = nullptr, AtomicReservationHook reservationHook = nullptr) {
    const QFileInfo src(source), dst(destination);
    const QByteArray from = QFile::encodeName(src.fileName()), to = QFile::encodeName(dst.fileName());
    if (from.isEmpty() || to.isEmpty() || QFile::decodeName(from) != src.fileName() || QFile::decodeName(to) != dst.fileName()) return EINVAL;
    int fromFd = openLocalDirectoryFd(root, src.absolutePath());
    if (fromFd < 0) return errno;
    int toFd = openLocalDirectoryFd(root, dst.absolutePath());
    if (toFd < 0) { const int result = errno; ::close(fromFd); return result; }
    struct stat st;
    int result;
    if (::fstatat(fromFd, from.constData(), &st, AT_SYMLINK_NOFOLLOW) != 0) result = errno;
    else if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) result = EPERM;
    else {
        result = (call ? call : kernelRenameNoReplace)(fromFd, from.constData(), toFd, to.constData());
        if (result == ENOSYS || result == EINVAL || result == EOPNOTSUPP)
            result = renameOverReservation(fromFd, from.constData(), toFd, to.constData(), S_ISDIR(st.st_mode), reservationHook);
    }
    ::close(toFd); ::close(fromFd);
    return result;
}
// Publish over the approved regular file; recheck its identity immediately
// before rename. This check and rename are not a filesystem CAS.
inline int replaceRegularInRoot(const QString &root, const QString &source,
                                const QString &destination, const struct stat &expected) {
    const QFileInfo src(source), dst(destination);
    const QByteArray from = QFile::encodeName(src.fileName()), to = QFile::encodeName(dst.fileName());
    if (from.isEmpty() || to.isEmpty() || QFile::decodeName(from) != src.fileName()
        || QFile::decodeName(to) != dst.fileName()) return EINVAL;
    const int fromFd = openLocalDirectoryFd(root, src.absolutePath());
    if (fromFd < 0) return errno;
    const int toFd = openLocalDirectoryFd(root, dst.absolutePath());
    if (toFd < 0) { const int result = errno; ::close(fromFd); return result; }
    struct stat a, b;
    int result = ESTALE;
    if (::fstatat(fromFd, from.constData(), &a, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(a.st_mode)
        && ::fstatat(toFd, to.constData(), &b, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(b.st_mode)
        && (a.st_dev != b.st_dev || a.st_ino != b.st_ino)
        && b.st_dev == expected.st_dev && b.st_ino == expected.st_ino && b.st_size == expected.st_size
        && b.st_mtime == expected.st_mtime && b.st_ctime == expected.st_ctime)
        result = ::renameat(fromFd, from.constData(), toFd, to.constData()) == 0 ? 0 : errno;
    ::close(toFd); ::close(fromFd);
    return result;
}
inline QString atomicRenameError(int result, const QString &destination = QString()) {
    if (result == EEXIST || result == ENOTEMPTY) return QCoreApplication::translate("FileOperations", "Имя уже занято");
    if (result == EUCLEAN) return QCoreApplication::translate("FileOperations", "Операция не завершена; проверьте элемент: ") + destination;
    if (result == ESTALE) return QCoreApplication::translate("FileOperations", "Место назначения изменилось во время операции");
    return QCoreApplication::translate("FileOperations", "Не удалось безопасно переместить или сохранить файл (ошибка %1)").arg(result);
}
#endif
