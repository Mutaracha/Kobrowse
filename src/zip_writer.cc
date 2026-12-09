#include <QCoreApplication>
#include "zip_writer.h"
#include "file_policy.h"
#include "atomic_file_ops.h"
#include "operation_cancel.h"
#include "zip_limits.h"
#include "zip_validator.h"
#include <QDataStream>
#include <QDateTime>
#include <QFile>
#include <QSet>
#include <QTemporaryFile>
#include <QVector>
#include <cerrno>
#include <zlib.h>

namespace {
const qint64 ZIP_LIMIT = 0xffffffffLL;
struct Entry {
    QByteArray name;
    quint32 offset, crc, size, compressed;
    quint16 time, date, method;
    bool directory;
};

bool writeBytes(QFile &file, const QByteArray &bytes) {
    return file.write(bytes.constData(), bytes.size()) == bytes.size();
}
QByteArray localHeader(const Entry &e) {
    QByteArray bytes; QDataStream d(&bytes, QIODevice::WriteOnly); d.setByteOrder(QDataStream::LittleEndian);
    d << quint32(0x04034b50) << quint16(20) << quint16(0x0800) << e.method << e.time << e.date
      << e.crc << e.compressed << e.size << quint16(e.name.size()) << quint16(0);
    bytes += e.name; return bytes;
}
QByteArray centralHeader(const Entry &e) {
    QByteArray bytes; QDataStream d(&bytes, QIODevice::WriteOnly); d.setByteOrder(QDataStream::LittleEndian);
    d << quint32(0x02014b50) << quint16(20) << quint16(20) << quint16(0x0800) << e.method << e.time << e.date
      << e.crc << e.compressed << e.size << quint16(e.name.size()) << quint16(0) << quint16(0)
      << quint16(0) << quint16(0) << quint32(e.directory ? 0x10 : 0) << e.offset;
    bytes += e.name; return bytes;
}
void setDate(Entry &e, const QDateTime &dt) {
    QDate date = dt.date(); QTime time = dt.time();
    if (!date.isValid() || date.year() < 1980) date = QDate(1980, 1, 1);
    if (date.year() > 2107) date = QDate(2107, 12, 31);
    if (!time.isValid()) time = QTime(0, 0, 0);
    e.date = quint16(((date.year() - 1980) << 9) | (date.month() << 5) | date.day());
    e.time = quint16((time.hour() << 11) | (time.minute() << 5) | (time.second() / 2));
}

class Writer {
public:
    Writer(const QString &root, QFile &out, QString &error, bool allowAdds, bool allowKobo,
           OperationCancel *cancel, const ZipChunkHook &hook)
        : root(root), out(out), error(error), allowAdds(allowAdds), allowKobo(allowKobo),
          cancel(cancel), hook(hook) {}
    bool add(const QString &path, const QString &name) {
        if (cancel && cancel->requested()) return fail(QCoreApplication::translate("Zip", "Создание архива остановлено"));
        if (!safeLocalPath(root, path)) return fail(QCoreApplication::translate("Zip", "Недоступный путь или ссылка"));
        QFileInfo info(path);
        if (!info.isDir() && !info.isFile()) return fail(QCoreApplication::translate("Zip", "Неподдерживаемый тип файла"));
        if (info.isFile() && (info.size() < 0 || quint64(info.size()) > ZipLimits::maxFile))
            return fail(QCoreApplication::translate("Zip", "Файл превышает предел распаковки: 256 МиБ"));
        if (protectedLocalPath(root, path, allowAdds, allowKobo)) return fail(QCoreApplication::translate("Zip", "Служебные данные нельзя архивировать"));
        if (entries.size() >= ZipLimits::maxEntries) return fail(QCoreApplication::translate("Zip", "В архиве больше 10000 записей"));
        if (out.pos() >= ZIP_LIMIT) return fail(QCoreApplication::translate("Zip", "Архив превышает предел ZIP32"));
        Entry e = {};
        e.directory = info.isDir();
        e.name = (name + (e.directory ? QLatin1String("/") : QLatin1String(""))).toUtf8();
        if (e.name.isEmpty() || e.name.size() > 65535) return fail(QCoreApplication::translate("Zip", "Слишком длинное имя в архиве"));
        e.offset = quint32(out.pos()); e.method = e.directory ? 0 : 8;
        setDate(e, info.lastModified());
        errno = 0;
        if (!writeBytes(out, localHeader(e))) return failWrite(QCoreApplication::translate("Zip", "Ошибка записи архива"));
        if (!e.directory && !writeFile(path, e)) return false;
        const qint64 end = out.pos();
        errno = 0;
        if (end >= ZIP_LIMIT || !out.seek(e.offset) || !writeBytes(out, localHeader(e)) || !out.seek(end))
            return failWrite(QCoreApplication::translate("Zip", "Ошибка записи или превышен предел ZIP32"));
        entries.append(e);
        if (e.directory) {
            if (!QDir(path).isReadable()) return fail(QCoreApplication::translate("Zip", "Папка недоступна"));
            QFileInfoList children;
            if (!operationEntries(path, children)) return fail(QCoreApplication::translate("Zip", "Не удалось прочитать содержимое папки"));
            for (const QFileInfo &child : children)
                if (!add(child.absoluteFilePath(), name + QLatin1Char('/') + child.fileName())) return false;
        }
        return true;
    }
    bool finish() {
        if (cancel && cancel->requested()) return fail(QCoreApplication::translate("Zip", "Создание архива остановлено"));
        if (out.pos() >= ZIP_LIMIT) return fail(QCoreApplication::translate("Zip", "Архив превышает предел ZIP32"));
        const quint32 offset = quint32(out.pos());
        for (const Entry &e : entries) {
            if (cancel && cancel->requested()) return fail(QCoreApplication::translate("Zip", "Создание архива остановлено"));
            errno = 0;
            if (!writeBytes(out, centralHeader(e)) || out.pos() >= ZIP_LIMIT)
                return failWrite(QCoreApplication::translate("Zip", "Ошибка записи или превышен предел ZIP32"));
        }
        const quint32 size = quint32(out.pos() - offset);
        QByteArray end; QDataStream d(&end, QIODevice::WriteOnly); d.setByteOrder(QDataStream::LittleEndian);
        d << quint32(0x06054b50) << quint16(0) << quint16(0) << quint16(entries.size())
          << quint16(entries.size()) << size << offset << quint16(0);
        errno = 0;
        if (out.pos() + end.size() >= ZIP_LIMIT || !writeBytes(out, end) || !out.flush())
            return failWrite(QCoreApplication::translate("Zip", "Ошибка завершения архива"));
        return true;
    }
private:
    bool fail(const QString &message) { error = message; return false; }
    bool failWrite(const QString &fallback) {
        if (errno == ENOSPC || out.error() == QFileDevice::ResourceError)
            return fail(QCoreApplication::translate("Zip", "Недостаточно свободного места для создания архива"));
        return fail(fallback);
    }
    bool writeFile(const QString &path, Entry &e) {
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) return fail(QCoreApplication::translate("Zip", "Не удалось прочитать файл"));
        z_stream z = {};
        if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            return fail(QCoreApplication::translate("Zip", "Не удалось начать сжатие"));
        unsigned char in[32768], compressed[32768];
        quint64 inputSize = 0, outputSize = 0;
        uLong crc = crc32(0L, Z_NULL, 0);
        bool ok = true, done = false, cancelled = false, noSpace = false;
        while (ok && !done) {
            if (cancel && cancel->requested()) { ok = false; cancelled = true; break; }
            const qint64 n = input.read(reinterpret_cast<char *>(in), sizeof(in));
            if (n < 0) { ok = false; break; }
            if (n > 0 && hook) hook(cancel, n);
            if (cancel && cancel->requested()) { ok = false; cancelled = true; break; }
            inputSize += quint64(n);
            if (inputSize > ZipLimits::maxFile) { deflateEnd(&z); return fail(QCoreApplication::translate("Zip", "Файл превышает предел распаковки: 256 МиБ")); }
            totalBytes += quint64(n);
            if (totalBytes > ZipLimits::maxTotal) { deflateEnd(&z); return fail(QCoreApplication::translate("Zip", "Общий размер файлов превышает предел распаковки: 1 ГиБ")); }
            crc = crc32(crc, in, uInt(n));
            z.next_in = in; z.avail_in = uInt(n);
            const int flush = n == 0 ? Z_FINISH : Z_NO_FLUSH;
            do {
                if (cancel && cancel->requested()) { ok = false; cancelled = true; break; }
                z.next_out = compressed; z.avail_out = sizeof(compressed);
                const int result = deflate(&z, flush);
                if (result != Z_OK && result != Z_STREAM_END) { ok = false; break; }
                const int count = int(sizeof(compressed) - z.avail_out);
                outputSize += quint64(count);
                errno = 0;
                if (outputSize >= quint64(ZIP_LIMIT) || out.pos() + count >= ZIP_LIMIT
                    || out.write(reinterpret_cast<const char *>(compressed), count) != count) {
                    if (errno == ENOSPC || out.error() == QFileDevice::ResourceError) noSpace = true;
                    ok = false;
                    break;
                }
                done = result == Z_STREAM_END;
            } while (z.avail_in || (flush == Z_FINISH && !done));
        }
        deflateEnd(&z);
        if (cancelled || (cancel && cancel->requested())) return fail(QCoreApplication::translate("Zip", "Создание архива остановлено"));
        if (noSpace) return fail(QCoreApplication::translate("Zip", "Недостаточно свободного места для создания архива"));
        if (!ok || !done) return fail(QCoreApplication::translate("Zip", "Ошибка чтения, сжатия или записи архива"));
        e.crc = quint32(crc); e.size = quint32(inputSize); e.compressed = quint32(outputSize);
        return true;
    }
    QString root; QFile &out; QString &error; bool allowAdds, allowKobo;
    OperationCancel *cancel; ZipChunkHook hook;
    QVector<Entry> entries;
    quint64 totalBytes = 0;
};
} // namespace

bool createZipArchive(const QString &root, const QString &destination,
                      const QStringList &sources, QString &error, bool allowAdds, bool allowKobo,
                      OperationCancel *cancel, const ZipChunkHook &hook) {
    error.clear();
    if (cancel && cancel->requested()) {
        error = QCoreApplication::translate("Zip", "Создание архива остановлено");
        return false;
    }
    const QFileInfo target(destination);
    const QString dir = target.absolutePath();
    if (sources.isEmpty() || !safeLocalPath(root, dir)
        || !writableLocalDirectory(root, dir, allowAdds, allowKobo)
        || protectedLocalPath(root, destination, allowAdds, allowKobo)
        || !safeLocalPath(root, destination, true) || target.exists() || target.isSymLink()) {
        error = QCoreApplication::translate("Zip", "Недопустимое место или имя архива"); return false;
    }
    QSet<QString> names;
    for (const QString &src : sources) {
        if (cancel && cancel->requested()) {
            error = QCoreApplication::translate("Zip", "Создание архива остановлено");
            return false;
        }
        const QFileInfo info(src);
        if (info.absolutePath() != dir || names.contains(info.fileName())
            || protectedLocalPath(root, src, allowAdds, allowKobo)) {
            error = QCoreApplication::translate("Zip", "Недоступный, защищённый путь или ссылка"); return false;
        }
        if (!safeCopyTree(root, src, cancel)) {
            error = (cancel && cancel->requested())
                ? QCoreApplication::translate("Zip", "Создание архива остановлено")
                : QCoreApplication::translate("Zip", "Недоступный, защищённый путь или ссылка");
            return false;
        }
        names.insert(info.fileName());
    }
    QTemporaryFile temporary(dir + QLatin1String("/.kobrowse_zip_XXXXXX"));
    if (!temporary.open()) { error = QCoreApplication::translate("Zip", "Не удалось создать временный архив"); return false; }
    const auto cleanup = [&temporary, &error]() {
        const QString path = temporary.fileName();
        if (!temporary.remove()) {
            temporary.setAutoRemove(false);
            error += QCoreApplication::translate("Zip", "; временный архив не удалось удалить: ") + path;
        }
        return false;
    };
    Writer writer(root, temporary, error, allowAdds, allowKobo, cancel, hook);
    for (const QString &src : sources)
        if (!writer.add(src, QFileInfo(src).fileName())) return cleanup();
    if (!writer.finish()) return cleanup();
    // Validate exactly as the extractor does, including payload CRC, paths and
    // all limits. Keep the same open file and never publish a rejected archive.
    QString validationError;
    if (!validateZipArchive(temporary, validationError, cancel)) {
        error = (cancel && cancel->requested())
            ? QCoreApplication::translate("Zip", "Создание архива остановлено")
            : (QCoreApplication::translate("Zip", "Архив не соответствует условиям распаковки: ") + validationError);
        return cleanup();
    }
    if (cancel && !cancel->beginPublication()) {
        error = QCoreApplication::translate("Zip", "Создание архива остановлено");
        return cleanup();
    }
    const QString tempPath = temporary.fileName();
    temporary.setAutoRemove(false);
    temporary.close();
    const int result = renameNoReplaceInRoot(root, tempPath, destination);
    if (cancel) cancel->endPublication();
    if (result) {
        error = atomicRenameError(result, destination);
        if (!QFile::remove(tempPath))
            error += QCoreApplication::translate("Zip", "; временный архив не удалось удалить: ") + tempPath;
        return false;
    }
    return true;
}
