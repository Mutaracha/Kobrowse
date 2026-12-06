#ifndef KOBROWSE_SCREENSHOT_ARCHIVE_H
#define KOBROWSE_SCREENSHOT_ARCHIVE_H

#include <QDir>
#include <QSocketNotifier>
#include <sys/inotify.h>
#include <cstring>
#include "atomic_file_ops.h"

// Only observe new completed writes in the root, never enumerate old files.
class ScreenshotArchive : public QObject {
public:
    explicit ScreenshotArchive(const QString &root, QObject *parent = nullptr) : QObject(parent), root_(root) {}
    ~ScreenshotArchive() override { stop(); }
    void start() {
        if (fd_ >= 0) return;
        fd_ = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (fd_ < 0) return;
        if (::inotify_add_watch(fd_, QFile::encodeName(root_).constData(), IN_CLOSE_WRITE | IN_MOVED_TO | IN_ONLYDIR) < 0) {
            stop(); return;
        }
        notifier_ = new QSocketNotifier(fd_, QSocketNotifier::Read, this);
        connect(notifier_, &QSocketNotifier::activated, this, [this]() { drain(); });
    }
    void stop() {
        if (notifier_) { notifier_->setEnabled(false); notifier_->deleteLater(); notifier_ = nullptr; }
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
    }
    static bool matches(const QByteArray &name) {
        if (name.size() < 14 || !name.startsWith("screen_") || !name.endsWith(".png")) return false;
        for (int i = 7; i < name.size() - 4; ++i)
            if (name[i] < '0' || name[i] > '9') return false;
        return true;
    }
private:
    void archive(const QByteArray &name) {
        const int dir = openLocalDirectoryFd(root_, root_);
        if (dir < 0) return;
        const int file = ::openat(dir, name.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        struct stat st;
        char head[8], tail[12];
        const bool png = file >= 0 && ::fstat(file, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 20
            && ::pread(file, head, sizeof(head), 0) == sizeof(head)
            && std::memcmp(head, "\x89PNG\r\n\x1a\n", sizeof(head)) == 0
            && ::pread(file, tail, sizeof(tail), st.st_size - sizeof(tail)) == sizeof(tail)
            && std::memcmp(tail, "\0\0\0\0IEND\xae\x42\x60\x82", sizeof(tail)) == 0;
        if (file >= 0) ::close(file);
        if (png) ::mkdirat(dir, "kobrowse_scr", 0755);
        ::close(dir);
        if (!png) return;
        const QString src = QDir(root_).filePath(QFile::decodeName(name));
        const QDir dest(QDir(root_).filePath(QStringLiteral("kobrowse_scr")));
        const QString original = QFile::decodeName(name);
        const QString stem = original.left(original.size() - 4);
        for (int i = 1; i <= 1000; ++i) {
            const QString leaf = i == 1 ? original : stem + QStringLiteral("-%1.png").arg(i);
            const int result = renameNoReplaceInRoot(root_, src, dest.filePath(leaf));
            if (result != EEXIST) break;
        }
    }
    void drain() {
        alignas(inotify_event) char buffer[4096];
        const ssize_t count = ::read(fd_, buffer, sizeof(buffer));
        for (ssize_t i = 0; i + ssize_t(sizeof(inotify_event)) <= count;) {
            const auto *event = reinterpret_cast<const inotify_event *>(buffer + i);
            i += sizeof(inotify_event) + event->len;
            if (i > count) break;
            if (event->mask & IN_IGNORED) { stop(); break; }
            if (!event->len || (event->mask & IN_ISDIR) || !(event->mask & (IN_CLOSE_WRITE | IN_MOVED_TO))) continue;
            const QByteArray name(event->name);
            if (matches(name)) archive(name);
        }
    }
    QString root_;
    int fd_ = -1;
    QSocketNotifier *notifier_ = nullptr;
};
#endif
