#include <QCoreApplication>
#include "zip_extract.h"
#include "zip_validator.h"
#include "file_mutations.h"
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>
#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
class StageSink : public ZipSink {
public:
    StageSink(const QString &path, const ZipExtractHooks *testHooks,
              OperationCancel *cancelToken, const ZipExtractChunkHook &hook)
        : base(path), hooks(testHooks), cancel(cancelToken), chunkHook(hook) { dirs.insert(QString()); }
    ~StageSink() { if (fd >= 0) ::close(fd); }
    bool beginArchive(quint64 total, int count, QString &error) override {
        if (cancel && cancel->requested()) return fail(error, QCoreApplication::translate("Zip", "Распаковка архива остановлена"));
        struct statvfs info;
        if (::statvfs(QFile::encodeName(base).constData(), &info) != 0)
            return fail(error, QCoreApplication::translate("Zip", "Не удалось определить свободное место"));
        const quint64 unit = info.f_frsize ? info.f_frsize : info.f_bsize;
        if (!unit || unit > 4 * 1024 * 1024) return fail(error, QCoreApplication::translate("Zip", "Не удалось определить свободное место"));
        const quint64 avail = quint64(info.f_bavail) > std::numeric_limits<quint64>::max() / unit
            ? std::numeric_limits<quint64>::max() : quint64(info.f_bavail) * unit;
        // Old kernels need a second copy during safe no-overwrite publication.
        const quint64 needed = 2 * total + 2 * quint64(count) * unit + 1024 * 1024;
        if (avail < needed) return fail(error, QCoreApplication::translate("Zip", "Недостаточно свободного места для распаковки"));
        return true;
    }
    bool begin(const QString &name, bool directory, QString &error) override {
        if (cancel && cancel->requested()) return fail(error, QCoreApplication::translate("Zip", "Распаковка архива остановлена"));
        if (fd >= 0) return fail(error, QCoreApplication::translate("Zip", "Не закрыт предыдущий файл"));
        QString path = name;
        if (directory) path.chop(1);
        const QStringList parts = path.split(QLatin1Char('/'));
        QString relative;
        const int parentCount = directory ? parts.size() : parts.size() - 1;
        for (int i = 0; i < parentCount; ++i) {
            if (!relative.isEmpty()) relative += QLatin1Char('/');
            relative += parts.at(i);
            if (dirs.contains(relative)) continue;
            if (QFile::decodeName(QFile::encodeName(parts.at(i))) != parts.at(i)
                || ::mkdir(QFile::encodeName(base + QLatin1Char('/') + relative).constData(), 0700) != 0)
                return fail(error, QCoreApplication::translate("Zip", "Не удалось создать папку или обнаружен конфликт имён"));
            dirs.insert(relative);
        }
        if (directory) return true;
        const QString leaf = parts.last();
        if (QFile::decodeName(QFile::encodeName(leaf)) != leaf)
            return fail(error, QCoreApplication::translate("Zip", "Имя файла невозможно сохранить без потерь"));
        fd = ::open(QFile::encodeName(base + QLatin1Char('/') + path).constData(),
                    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        return fd >= 0 || fail(error, QCoreApplication::translate("Zip", "Не удалось создать файл или обнаружен конфликт имён"));
    }
    bool write(const char *data, int size, QString &error) override {
        if (cancel && cancel->requested()) return fail(error, QCoreApplication::translate("Zip", "Распаковка архива остановлена"));
        if (fd < 0) return fail(error, QCoreApplication::translate("Zip", "Неожиданные данные папки ZIP"));
        if (hooks && hooks->write) {
            if (!hooks->write(fd, data, size)) return fail(error, QCoreApplication::translate("Zip", "Ошибка записи файла"));
            if (chunkHook) chunkHook(size, cancel);
            if (cancel && cancel->requested()) return fail(error, QCoreApplication::translate("Zip", "Распаковка архива остановлена"));
            return true;
        }
        int done = 0;
        while (done < size) {
            if (cancel && cancel->requested()) return fail(error, QCoreApplication::translate("Zip", "Распаковка архива остановлена"));
            const ssize_t n = ::write(fd, data + done, size - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return fail(error, QCoreApplication::translate("Zip", "Ошибка записи файла"));
            done += int(n);
            if (chunkHook) chunkHook(int(n), cancel);
            if (cancel && cancel->requested()) return fail(error, QCoreApplication::translate("Zip", "Распаковка архива остановлена"));
        }
        return true;
    }
    bool end(QString &error) override {
        if (fd < 0) return true;
        const bool flushed = ::fsync(fd) == 0;
        const bool closed = ::close(fd) == 0;
        fd = -1;
        if (cancel && cancel->requested()) return fail(error, QCoreApplication::translate("Zip", "Распаковка архива остановлена"));
        return (flushed && closed) || fail(error, QCoreApplication::translate("Zip", "Не удалось завершить запись файла"));
    }
private:
    static bool fail(QString &error, const QString &text) { error = text; return false; }
    QString base;
    const ZipExtractHooks *hooks;
    OperationCancel *cancel;
    ZipExtractChunkHook chunkHook;
    QSet<QString> dirs;
    int fd = -1;
};

bool cleanupStage(const QString &root, const QString &path, QString &error, const ZipExtractHooks *hooks) {
    const bool ok = hooks && hooks->cleanup ? hooks->cleanup(root, path) : removeTreeNoFollow(root, path);
    if (!ok) error += QCoreApplication::translate("Zip", "; временная папка сохранена: ") + path;
    return ok;
}

// Old Linux kernels and FAT do not reliably offer rename-with-no-replace or
// hard links. Reserve each new name with mkdir/O_EXCL and copy only verified
// staged contents. Never delete a partly published tree on failure: its name
// and the intact staging path are reported, so it can be inspected safely.
bool copyReserved(const QString &root, const QString &from, const QString &to,
                  bool &created, QString &error, const ZipExtractHooks *hooks,
                  OperationCancel *cancel, const ZipExtractChunkHook &chunkHook) {
    if (cancel && cancel->requested()) {
        error = QCoreApplication::translate("Zip", "Распаковка архива остановлена");
        return false;
    }
    if (!safeLocalPath(root, from) || !safeLocalPath(root, QFileInfo(to).absolutePath())) {
        error = QCoreApplication::translate("Zip", "Небезопасный путь публикации"); return false;
    }
    const QFileInfo src(from);
    if (src.isDir()) {
        if (::mkdir(QFile::encodeName(to).constData(), 0700) != 0) {
            error = QCoreApplication::translate("Zip", "Не удалось создать папку назначения"); return false;
        }
        created = true;
        QFileInfoList children;
        if (!operationEntries(from, children)) { error = QCoreApplication::translate("Zip", "Не удалось прочитать временную папку"); return false; }
        for (const QFileInfo &child : children) {
            bool childCreated = false;
            if (!copyReserved(root, child.absoluteFilePath(), to + QLatin1Char('/') + child.fileName(),
                              childCreated, error, hooks, cancel, chunkHook))
                return false;
        }
        return true;
    }
    if (!src.isFile() || src.isSymLink()) { error = QCoreApplication::translate("Zip", "Недопустимый временный файл"); return false; }
    int input = ::open(QFile::encodeName(from).constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (input < 0) { error = QCoreApplication::translate("Zip", "Не удалось открыть временный файл"); return false; }
    int output = ::open(QFile::encodeName(to).constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (output < 0) { ::close(input); error = QCoreApplication::translate("Zip", "Не удалось создать файл назначения"); return false; }
    created = true;
    bool ok = true, cancelled = false;
    char buffer[32768];
    for (;;) {
        if (cancel && cancel->requested()) { ok = false; cancelled = true; break; }
        ssize_t n = ::read(input, buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { ok = false; break; }
        if (!n) break;
        if (hooks && hooks->copyWrite) {
            if (!hooks->copyWrite(output, buffer, int(n))) { ok = false; break; }
            if (chunkHook) chunkHook(int(n), cancel);
            if (cancel && cancel->requested()) { ok = false; cancelled = true; break; }
            continue;
        }
        ssize_t done = 0;
        while (done < n) {
            if (cancel && cancel->requested()) { ok = false; cancelled = true; break; }
            const ssize_t w = ::write(output, buffer + done, size_t(n - done));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) { ok = false; break; }
            done += w;
        }
        if (!ok) break;
        if (chunkHook) chunkHook(int(n), cancel);
        if (cancel && cancel->requested()) { ok = false; cancelled = true; break; }
    }
    if (!cancelled && ::fsync(output) != 0) ok = false;
    if (::close(output) != 0) ok = false;
    if (::close(input) != 0) ok = false;
    if (!ok) {
        if (cancelled) {
            ::unlink(QFile::encodeName(to).constData());
            created = false;
            error = QCoreApplication::translate("Zip", "Распаковка архива остановлена");
        } else {
            error = QCoreApplication::translate("Zip", "Ошибка записи при публикации");
        }
    }
    return ok;
}

QString foldedZipName(const QString &name) {
    return name.normalized(QString::NormalizationForm_C).toCaseFolded();
}

bool exactZipNameOccupied(const QString &parent, const QString &name) {
    const QFileInfo candidate(parent + QLatin1Char('/') + name);
    return candidate.exists() || candidate.isSymLink(); // FAT short aliases and dangling links
}

bool nameOccupied(const QString &parent, const QString &name, bool &occupied) {
    QFileInfoList entries;
    if (!operationEntries(parent, entries)) return false;
    const QString folded = foldedZipName(name);
    occupied = false;
    for (const QFileInfo &entry : entries)
        if (foldedZipName(entry.fileName()) == folded) { occupied = true; break; }
    if (!occupied) occupied = exactZipNameOccupied(parent, name);
    return true;
}
}

static bool openZipSource(const QString &root, const QString &archive, QFile &source,
                          QString &error, bool allowAdds, bool allowKobo) {
    const QFileInfo info(archive);
    const QString parent = info.absolutePath();
    if (!safeLocalPath(root, archive) || !info.isFile() || protectedLocalPath(root, archive, allowAdds, allowKobo)
        || !safeLocalPath(root, parent) || !writableLocalDirectory(root, parent, allowAdds, allowKobo)) {
        error = QCoreApplication::translate("Zip", "Архив или папка защищены или недоступны"); return false;
    }
    const int raw = ::open(QFile::encodeName(archive).constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (raw < 0) { error = QCoreApplication::translate("Zip", "Не удалось открыть архив"); return false; }
    if (!source.open(raw, QIODevice::ReadOnly, QFile::AutoCloseHandle)) {
        ::close(raw); error = QCoreApplication::translate("Zip", "Не удалось открыть архив"); return false;
    }
    return true;
}

bool previewZipArchive(const QString &root, const QString &archive, ZipPreview &preview,
                       QString &error, bool allowAdds, bool allowKobo, OperationCancel *cancel) {
    preview = ZipPreview();
    QFile source;
    ZipPreview result;
    if (!openZipSource(root, archive, source, error, allowAdds, allowKobo)
        || !listZipArchive(source, result.contents, error, cancel)) return false;
    const QString parent = QFileInfo(archive).absolutePath();
    QFileInfoList existing;
    if (!operationEntries(parent, existing)) {
        error = QCoreApplication::translate("Zip", "Место назначения недоступно");
        return false;
    }
    QSet<QString> occupied, seen;
    for (const auto &entry : existing)
        occupied.insert(foldedZipName(entry.fileName()));
    for (const auto &entry : result.contents.entries) {
        if (cancel && cancel->requested()) return false;
        const QString name = entry.name.section(QLatin1Char('/'), 0, 0);
        if (seen.contains(name)) continue;
        seen.insert(name);
        if (occupied.contains(foldedZipName(name)) || exactZipNameOccupied(parent, name))
            result.conflicts << name;
    }
    preview = result;
    return true;
}

bool extractZipArchive(const QString &root, const QString &archive, QString &published,
                       QString &error, bool allowAdds, const ZipExtractHooks *hooks,
                       bool allowKobo, OperationCancel *cancel,
                       const ZipExtractChunkHook &chunkHook, int *publishedCount,
                       bool *affectedBooks, const QSet<QString> *selected) {
    published.clear(); error.clear();
    if (publishedCount) *publishedCount = 0;
    if (affectedBooks) *affectedBooks = false;
    if (cancel && cancel->requested()) {
        error = QCoreApplication::translate("Zip", "Распаковка архива остановлена");
        return false;
    }
    const QString parent = QFileInfo(archive).absolutePath();
    QFile source;
    if (!openZipSource(root, archive, source, error, allowAdds, allowKobo)) return false;
    QTemporaryDir temporary(parent + QLatin1String("/.kobrowse-extract-XXXXXX"));
    if (!temporary.isValid() || !safeLocalPath(root, temporary.path())) {
        error = QCoreApplication::translate("Zip", "Не удалось создать временную папку"); return false;
    }
    temporary.setAutoRemove(false);
    const QString stage = temporary.path();
    bool extracted;
    {
        StageSink sink(stage, hooks, cancel, chunkHook);
        extracted = processZipArchive(source, error, &sink, cancel, selected);
    } // Close any incomplete output before cleanup.
    source.close();
    if (!extracted) {
        if (error.isEmpty())
            error = (cancel && cancel->requested())
                ? QCoreApplication::translate("Zip", "Распаковка архива остановлена")
                : QCoreApplication::translate("Zip", "Не удалось проверить архив");
        cleanupStage(root, stage, error, hooks); return false;
    }
    if (cancel && cancel->requested()) {
        error = QCoreApplication::translate("Zip", "Распаковка архива остановлена");
        cleanupStage(root, stage, error, hooks);
        return false;
    }
    QFileInfoList entries;
    if (!operationEntries(stage, entries)) {
        error = QCoreApplication::translate("Zip", "Не удалось прочитать временную папку");
        cleanupStage(root, stage, error, hooks); return false;
    }
    std::stable_sort(entries.begin(), entries.end(), browserEntryLess);
    QStringList completed;
    for (const QFileInfo &entry : entries) {
        if (cancel && cancel->requested()) {
            error = QCoreApplication::translate("Zip", "Распаковка архива остановлена");
            cleanupStage(root, stage, error, hooks);
            if (publishedCount) *publishedCount = completed.size();
            return false;
        }
        const QString original = entry.fileName();
        QString base = original, ext;
        if (!entry.isDir()) {
            const int dot = original.lastIndexOf(QLatin1Char('.'));
            if (dot > 0) { base = original.left(dot); ext = original.mid(dot); }
        }
        bool success = false, partial = false;
        QString target;
        for (int n = 0; n < 10000; ++n) {
            if (cancel && cancel->requested()) {
                error = QCoreApplication::translate("Zip", "Распаковка архива остановлена");
                break;
            }
            const QString name = n == 0 ? original : base + QLatin1Char('_') + QString::number(n) + ext;
            target = parent + QLatin1Char('/') + name;
            bool occupied = false;
            if (!safeLocalPath(root, parent) || !writableLocalDirectory(root, parent, allowAdds, allowKobo)
                || protectedLocalPath(root, target, allowAdds, allowKobo) || !nameOccupied(parent, name, occupied)) {
                error = QCoreApplication::translate("Zip", "Место назначения недоступно"); break;
            }
            if (occupied) continue;
            const int result = hooks && hooks->publish ? hooks->publish(entry.absoluteFilePath(), target)
                                                        : renameNoReplaceInRoot(root, entry.absoluteFilePath(), target);
            if (result == 0) { success = true; break; }
            if (result == EEXIST || result == ENOTEMPTY) continue;
            if (result == ENOSYS || result == EINVAL || result == EOPNOTSUPP) {
                success = copyReserved(root, entry.absoluteFilePath(), target, partial, error, hooks, cancel, chunkHook);
                if (!success && cancel && cancel->requested() && partial && entry.isDir()) {
                    if (removeTreeNoFollow(root, target)) partial = false;
                }
                break;
            }
            if (result == EUCLEAN) { partial = true; error = atomicRenameError(result, target); }
            else error = QCoreApplication::translate("Zip", "Не удалось опубликовать файл");
            break;
        }
        if (!success) {
            if (publishedCount) *publishedCount = completed.size();
            if (cancel && cancel->requested() && !partial) {
                if (error.isEmpty()) error = QCoreApplication::translate("Zip", "Распаковка архива остановлена");
                cleanupStage(root, stage, error, hooks);
                return false;
            }
            if (error.isEmpty()) error = QCoreApplication::translate("Zip", "Не удалось выбрать свободное имя");
            if (partial) {
                completed.prepend(target + QCoreApplication::translate("Zip", " (не полностью)"));
                if (affectedBooks && !*affectedBooks && pathContainsBookFiles(root, target))
                    *affectedBooks = true;
            }
            if (!completed.isEmpty()) {
                error += QCoreApplication::translate("Zip", "; временная папка: ") + stage
                    + QCoreApplication::translate("Zip", "; опубликовано или начато: ") + completed.join(QString::fromUtf8(", "));
            } else cleanupStage(root, stage, error, hooks);
            return false;
        }
        completed << target;
        if (affectedBooks && !*affectedBooks && pathContainsBookFiles(root, target))
            *affectedBooks = true;
    }
    if (publishedCount) *publishedCount = completed.size();
    if (!cleanupStage(root, stage, error, hooks)) {
        error = QCoreApplication::translate("Zip", "Файлы извлечены, но не удалось удалить временную папку: ") + stage;
        return false;
    }
    published = parent;
    return true;
}
