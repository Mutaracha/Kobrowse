#ifndef KOBROWSE_FILE_DATES_H
#define KOBROWSE_FILE_DATES_H

#include <QByteArray>
#include <QDateTime>
#include <QFile>
#include <QtGlobal>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/syscall.h>
#include <unistd.h>

// Linux statx uses a stable 256-byte structure. The SDK can have older headers
// and Qt, so read the documented mask and birth-time fields without linking to
// newer libc/Qt symbols. The caller shows unavailable when not reported; POSIX
// ctime is metadata change time and must never be presented as creation time.
typedef int (*BirthTimeQuery)(const QByteArray &, void *);
inline int queryKernelBirthTime(const QByteArray &path, void *buffer) {
#if defined(SYS_statx)
    const long number = SYS_statx;
#elif defined(__arm__)
    const long number = 397;
#else
    Q_UNUSED(path); Q_UNUSED(buffer); return -1;
#endif
#if defined(SYS_statx) || defined(__arm__)
    return int(::syscall(number, AT_FDCWD, path.constData(), AT_SYMLINK_NOFOLLOW, 0x800U, buffer));
#endif
}
inline QDateTime fileBirthTime(const QString &path, BirthTimeQuery query = nullptr) {
    const QByteArray encoded = QFile::encodeName(path);
    if (encoded.isEmpty() || encoded.contains('\0') || QFile::decodeName(encoded) != path) return QDateTime();
    alignas(8) unsigned char data[256] = {};
    if ((query ? query : queryKernelBirthTime)(encoded, data) != 0) return QDateTime();
    quint32 mask = 0, nsec = 0; qint64 seconds = 0;
    std::memcpy(&mask, data, sizeof mask);
    std::memcpy(&seconds, data + 0x50, sizeof seconds);
    std::memcpy(&nsec, data + 0x58, sizeof nsec);
    if (!(mask & 0x800U) || nsec >= 1000000000U
        || seconds > (std::numeric_limits<qint64>::max() - 999) / 1000
        || seconds < std::numeric_limits<qint64>::min() / 1000) return QDateTime();
    return QDateTime::fromMSecsSinceEpoch(seconds * 1000 + nsec / 1000000).toLocalTime();
}
#endif
