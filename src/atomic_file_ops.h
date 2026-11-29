#ifndef KOBROWSE_ATOMIC_FILE_OPS_H
#define KOBROWSE_ATOMIC_FILE_OPS_H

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

// No overwrite, including a destination created between preflight and syscall.
// No unsafe rename fallback on kernels/filesystems without RENAME_NOREPLACE.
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
inline int renameNoReplaceInRoot(const QString &root, const QString &source, const QString &destination,
                                 AtomicRenameCall call = nullptr) {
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
    else result = (call ? call : kernelRenameNoReplace)(fromFd, from.constData(), toFd, to.constData());
    ::close(toFd); ::close(fromFd);
    return result;
}
inline QString atomicRenameError(int result) {
    if (result == EEXIST || result == ENOTEMPTY) return QString::fromUtf8("Имя уже занято");
    if (result == ENOSYS || result == EINVAL || result == EOPNOTSUPP)
        return QString::fromUtf8("Безопасное перемещение без перезаписи не поддерживается этой системой");
    return QString::fromUtf8("Не удалось безопасно переместить или сохранить файл (ошибка %1)").arg(result);
}
#endif
