#include <QCoreApplication>
#include "zip_validator.h"
#include "operation_cancel.h"
#include "zip_path_manifest.h"
#include "zip_limits.h"

#include <QByteArray>
#include <QFile>
#include <QVector>
#include <QtEndian>
#include <algorithm>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

namespace {
const quint32 kEndRecord = 0x06054b50U;
const quint32 kDirectoryEntry = 0x02014b50U;
const quint32 kLocalEntry = 0x04034b50U;
const quint32 kDescriptorMark = 0x08074b50U;
const quint16 kDescriptorFlag = 1U << 3;
const quint16 kUtf8Flag = 1U << 11;
const quint16 kDeflateTuningFlags = (1U << 1) | (1U << 2);
const quint16 kAllowedFlags = kUtf8Flag | kDescriptorFlag | kDeflateTuningFlags;
const qint64 kEndRecordBytes = 22;
const qint64 kMaximumCommentBytes = 65535;
const qint64 kMaximumReadBytes = 4 * 1024 * 1024;
const int kTransferBlockBytes = 32768;

quint16 number16(const QByteArray &bytes, int offset) {
    return qFromLittleEndian<quint16>(reinterpret_cast<const uchar *>(bytes.constData() + offset));
}

quint32 number32(const QByteArray &bytes, int offset) {
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(bytes.constData() + offset));
}

bool reject(QString &error, const QString &message) {
    error = message;
    return false;
}

struct FileStamp {
    dev_t device;
    ino_t inode;
    off_t size;
    timespec modified;
    timespec changed;
};

bool captureStamp(QIODevice &device, FileStamp &stamp) {
    QFile *file = qobject_cast<QFile *>(&device);
    struct stat metadata;
    if (!file || file->handle() < 0 || ::fstat(file->handle(), &metadata) != 0
        || !S_ISREG(metadata.st_mode)) return false;
    stamp.device = metadata.st_dev;
    stamp.inode = metadata.st_ino;
    stamp.size = metadata.st_size;
    stamp.modified = metadata.st_mtim;
    stamp.changed = metadata.st_ctim;
    return true;
}

bool stampsMatch(const FileStamp &left, const FileStamp &right) {
    return left.device == right.device && left.inode == right.inode && left.size == right.size
        && left.modified.tv_sec == right.modified.tv_sec
        && left.modified.tv_nsec == right.modified.tv_nsec
        && left.changed.tv_sec == right.changed.tv_sec
        && left.changed.tv_nsec == right.changed.tv_nsec;
}

class Inflater {
public:
    Inflater() : state_(), ready_(inflateInit2(&state_, -MAX_WBITS) == Z_OK) {}
    ~Inflater() { if (ready_) inflateEnd(&state_); }
    bool ready() const { return ready_; }
    z_stream *state() { return &state_; }
private:
    z_stream state_;
    bool ready_;
};

struct ZipEntry {
    QByteArray rawName;
    quint16 flags;
    quint16 method;
    quint32 crc;
    quint32 packedBytes;
    quint32 plainBytes;
    quint32 headerOffset;
    qint64 dataOffset;
    qint64 recordEnd;
    bool directory;
};

class ZipArchiveInspector {
public:
    ZipArchiveInspector(QIODevice &source, QString &error, ZipSink *sink, OperationCancel *cancel)
        : source_(source), error_(error), sink_(sink), cancel_(cancel), fileLength_(0),
          directoryOffset_(0), directoryBytes_(0), endRecordOffset_(0), entryCount_(0),
          expandedBytes_(0) {}

    bool run(ZipContents *contents = nullptr, const QSet<QString> *selected = nullptr) {
        error_.clear();
        if (cancelled()) return false;
        if (!prepareSource()) return false;
        if (!readEndRecord()) return false;
        if (!readDirectory()) return false;
        if (!readLocalRecords()) return false;
        if (!contents && !verifyEntryBodies(selected)) return false;
        if (!verifySourceUnchanged()) return false;
        if (contents) {
            contents->entries.reserve(entries_.size());
            contents->totalBytes = expandedBytes_;
            for (const auto &entry : entries_)
                contents->entries.append(ZipListEntry{QString::fromUtf8(entry.rawName), entry.plainBytes, entry.directory});
        }
        return true;
    }

private:
    bool cancelled() {
        return cancel_ && cancel_->requested() && !reject(error_, QCoreApplication::translate("Zip", "Операция остановлена"));
    }

    bool prepareSource() {
        if (!source_.isOpen() || !source_.isReadable() || source_.isSequential())
            return reject(error_, QCoreApplication::translate("Zip", "Архив недоступен для чтения"));
        if (!captureStamp(source_, initialStamp_))
            return reject(error_, QCoreApplication::translate("Zip", "Архив должен быть обычным файлом"));
        fileLength_ = source_.size();
        if (fileLength_ != initialStamp_.size || fileLength_ < kEndRecordBytes
            || quint64(fileLength_) >= 0xffffffffULL)
            return reject(error_, QCoreApplication::translate("Zip", "Недопустимый размер ZIP32"));
        return true;
    }

    bool readRange(qint64 offset, qint64 length, QByteArray &result) {
        if (offset < 0 || length < 0 || length > kMaximumReadBytes
            || offset > fileLength_ || length > fileLength_ - offset
            || !source_.seek(offset)) return false;
        result.resize(int(length));
        qint64 received = 0;
        while (received < length) {
            const qint64 count = source_.read(result.data() + received, length - received);
            if (count <= 0) return false;
            received += count;
        }
        return true;
    }

    bool readEndRecord() {
        const qint64 tailOffset = qMax<qint64>(0, fileLength_ - (kEndRecordBytes + kMaximumCommentBytes));
        const qint64 tailLength = fileLength_ - tailOffset;
        QByteArray tail;
        if (!readRange(tailOffset, tailLength, tail))
            return reject(error_, QCoreApplication::translate("Zip", "Не удалось прочитать ZIP"));

        int endOffset = -1;
        for (int cursor = tail.size() - int(kEndRecordBytes); cursor >= 0; --cursor) {
            if (number32(tail, cursor) == kEndRecord
                && qint64(cursor) + kEndRecordBytes + number16(tail, cursor + 20) == tail.size()) {
                endOffset = cursor;
                break;
            }
        }
        if (endOffset < 0)
            return reject(error_, QCoreApplication::translate("Zip", "Повреждённый или отсутствующий конец ZIP"));

        const QByteArray record = tail.mid(endOffset, int(kEndRecordBytes));
        if (number16(record, 4) != 0 || number16(record, 6) != 0
            || number16(record, 8) != number16(record, 10))
            return reject(error_, QCoreApplication::translate("Zip", "Повреждённый или многотомный ZIP"));

        entryCount_ = number16(record, 10);
        directoryBytes_ = number32(record, 12);
        directoryOffset_ = number32(record, 16);
        endRecordOffset_ = tailOffset + endOffset;
        if (entryCount_ > ZipLimits::maxEntries || directoryBytes_ > ZipLimits::maxDirectory
            || quint64(directoryOffset_) + directoryBytes_ != quint64(endRecordOffset_))
            return reject(error_, QCoreApplication::translate("Zip", "ZIP превышает ограничения или повреждён"));
        return true;
    }

    bool validExtraFields(const QByteArray &extra) const {
        int cursor = 0;
        while (cursor < extra.size()) {
            if (extra.size() - cursor < 4) return false;
            const quint16 identifier = number16(extra, cursor);
            const quint16 payloadBytes = number16(extra, cursor + 2);
            if (identifier == 1 || payloadBytes > extra.size() - cursor - 4) return false;
            cursor += 4 + payloadBytes;
        }
        return true;
    }

    bool readDirectory() {
        QByteArray rawDirectory;
        if (!readRange(directoryOffset_, directoryBytes_, rawDirectory)
            || rawDirectory.size() != int(directoryBytes_))
            return reject(error_, QCoreApplication::translate("Zip", "Не удалось прочитать каталог ZIP"));

        ZipPathManifest names;
        quint64 totalPlainBytes = 0;
        int cursor = 0;
        for (int index = 0; index < entryCount_; ++index) {
            if (cancelled()) return false;
            if (rawDirectory.size() - cursor < 46
                || number32(rawDirectory, cursor) != kDirectoryEntry)
                return reject(error_, QCoreApplication::translate("Zip", "Повреждён каталог ZIP"));

            const int nameBytes = number16(rawDirectory, cursor + 28);
            const int extraBytes = number16(rawDirectory, cursor + 30);
            const int commentBytes = number16(rawDirectory, cursor + 32);
            const int next = cursor + 46 + nameBytes + extraBytes + commentBytes;
            if (nameBytes == 0 || next > rawDirectory.size()
                || number16(rawDirectory, cursor + 34) != 0)
                return reject(error_, QCoreApplication::translate("Zip", "Повреждён каталог ZIP"));

            const QByteArray extra = rawDirectory.mid(cursor + 46 + nameBytes, extraBytes);
            if (!validExtraFields(extra))
                return reject(error_, QCoreApplication::translate("Zip", "Повреждены дополнительные поля ZIP"));

            ZipEntry entry = {};
            entry.rawName = rawDirectory.mid(cursor + 46, nameBytes);
            entry.flags = number16(rawDirectory, cursor + 8);
            entry.method = number16(rawDirectory, cursor + 10);
            entry.crc = number32(rawDirectory, cursor + 16);
            entry.packedBytes = number32(rawDirectory, cursor + 20);
            entry.plainBytes = number32(rawDirectory, cursor + 24);
            entry.headerOffset = number32(rawDirectory, cursor + 42);
            entry.directory = entry.rawName.endsWith('/');

            if (!validEntryAttributes(rawDirectory, cursor, entry)
                || !validEntryEncodingAndMethod(entry))
                return reject(error_, QCoreApplication::translate("Zip", "Неподдерживаемый тип или параметры записи ZIP"));
            if (entry.plainBytes > ZipLimits::maxFile || entry.packedBytes > ZipLimits::maxFile
                || (entry.directory && entry.plainBytes != 0))
                return reject(error_, QCoreApplication::translate("Zip", "Неподдерживаемый или слишком большой элемент ZIP"));
            if (entry.plainBytes > ZipLimits::maxTotal - totalPlainBytes)
                return reject(error_, QCoreApplication::translate("Zip", "ZIP превышает общий предел распаковки"));
            totalPlainBytes += entry.plainBytes;

            QString pathError;
            if (!names.add(entry.rawName, (entry.flags & kUtf8Flag) != 0,
                           entry.directory, pathError))
                return reject(error_, QCoreApplication::translate("Zip", "Недопустимые имена или размер ZIP"));

            entries_.append(entry);
            cursor = next;
        }
        if (cursor != rawDirectory.size())
            return reject(error_, QCoreApplication::translate("Zip", "Некорректный размер каталога ZIP"));
        expandedBytes_ = totalPlainBytes;
        return true;
    }

    bool validEntryAttributes(const QByteArray &directory, int cursor, const ZipEntry &entry) const {
        const quint32 attributes = number32(directory, cursor + 38);
        const quint32 fileType = (attributes >> 16) & S_IFMT;
        const quint32 expectedType = entry.directory ? S_IFDIR : S_IFREG;
        return (!fileType || fileType == expectedType)
            && !(attributes & 0x08U) && (!(attributes & 0x10U) || entry.directory);
    }

    bool validEntryEncodingAndMethod(const ZipEntry &entry) const {
        const quint16 unsupported = quint16(~kAllowedFlags);
        if ((entry.flags & unsupported) != 0
            || (entry.method != 0 && entry.method != 8)) return false;
        if (entry.method == 0 && (entry.flags & kDeflateTuningFlags)) return false;
        return true;
    }

    bool readLocalRecords() {
        for (int index = 0; index < entries_.size(); ++index) {
            if (cancelled()) return false;
            ZipEntry &entry = entries_[index];
            const quint64 headerOffset = entry.headerOffset;
            if (headerOffset > directoryOffset_ || directoryOffset_ - headerOffset < 30)
                return reject(error_, QCoreApplication::translate("Zip", "Повреждён локальный заголовок ZIP"));

            const qint64 localOffset = qint64(headerOffset);
            QByteArray header;
            if (!readRange(localOffset, 30, header) || header.size() != 30
                || number32(header, 0) != kLocalEntry
                || number16(header, 6) != entry.flags
                || number16(header, 8) != entry.method
                || number16(header, 26) != entry.rawName.size())
                return reject(error_, QCoreApplication::translate("Zip", "Несовпадение заголовков ZIP"));

            const bool descriptorFollows = (entry.flags & kDescriptorFlag) != 0;
            if (!localSizesAgree(header, entry, descriptorFollows))
                return reject(error_, QCoreApplication::translate("Zip", "Несовпадение размеров или CRC ZIP"));

            const int localNameBytes = number16(header, 26);
            const int localExtraBytes = number16(header, 28);
            const qint64 dataOffset = localOffset + 30 + localNameBytes + localExtraBytes;
            if (quint64(dataOffset) > directoryOffset_)
                return reject(error_, QCoreApplication::translate("Zip", "Повреждены границы локальной записи ZIP"));

            QByteArray localName;
            QByteArray localExtra;
            if (!readRange(localOffset + 30, localNameBytes, localName)
                || localName != entry.rawName
                || !readRange(localOffset + 30 + localNameBytes, localExtraBytes, localExtra)
                || localExtra.size() != localExtraBytes || !validExtraFields(localExtra))
                return reject(error_, QCoreApplication::translate("Zip", "Несовпадение имени или дополнительных полей ZIP"));

            const quint64 available = directoryOffset_ - quint64(dataOffset);
            if (entry.packedBytes > available)
                return reject(error_, QCoreApplication::translate("Zip", "Данные записи ZIP выходят за границы каталога"));
            entry.dataOffset = dataOffset;
            entry.recordEnd = dataOffset + entry.packedBytes;
            if (descriptorFollows && !includeDataDescriptor(entry)) return false;
        }

        std::sort(entries_.begin(), entries_.end(), [](const ZipEntry &left, const ZipEntry &right) {
            return left.headerOffset < right.headerOffset;
        });
        for (int index = 1; index < entries_.size(); ++index) {
            if (quint64(entries_[index - 1].recordEnd) > entries_[index].headerOffset)
                return reject(error_, QCoreApplication::translate("Zip", "Перекрывающиеся записи ZIP"));
        }
        return true;
    }

    bool localSizesAgree(const QByteArray &header, const ZipEntry &entry, bool descriptor) const {
        const quint32 headerCrc = number32(header, 14);
        const quint32 headerPacked = number32(header, 18);
        const quint32 headerPlain = number32(header, 22);
        if (!descriptor)
            return headerCrc == entry.crc && headerPacked == entry.packedBytes
                && headerPlain == entry.plainBytes;
        return (!headerCrc || headerCrc == entry.crc)
            && (!headerPacked || headerPacked == entry.packedBytes)
            && (!headerPlain || headerPlain == entry.plainBytes);
    }

    bool includeDataDescriptor(ZipEntry &entry) {
        const qint64 remaining = qint64(directoryOffset_) - entry.recordEnd;
        const qint64 inspectBytes = qMin<qint64>(16, remaining);
        QByteArray descriptor;
        if (!readRange(entry.recordEnd, inspectBytes, descriptor))
            return reject(error_, QCoreApplication::translate("Zip", "Повреждён дескриптор ZIP"));

        qint64 descriptorBytes = 0;
        if (descriptor.size() >= 16 && number32(descriptor, 0) == kDescriptorMark
            && number32(descriptor, 4) == entry.crc
            && number32(descriptor, 8) == entry.packedBytes
            && number32(descriptor, 12) == entry.plainBytes) {
            descriptorBytes = 16;
        } else if (descriptor.size() >= 12 && number32(descriptor, 0) == entry.crc
                   && number32(descriptor, 4) == entry.packedBytes
                   && number32(descriptor, 8) == entry.plainBytes) {
            descriptorBytes = 12;
        } else {
            return reject(error_, QCoreApplication::translate("Zip", "Повреждён дескриптор ZIP"));
        }
        entry.recordEnd += descriptorBytes;
        return true;
    }

    bool verifyEntryBodies(const QSet<QString> *selected) {
        quint64 bytes = expandedBytes_;
        int count = entries_.size();
        if (selected) {
            bytes = 0; count = 0;
            for (const auto &entry : entries_) {
                if (cancelled()) return false;
                if (selected->contains(QString::fromUtf8(entry.rawName))) {
                    bytes += entry.plainBytes; ++count;
                }
            }
            if (!count || count != selected->size())
                return reject(error_, QCoreApplication::translate("Zip", "Выбранные записи ZIP недоступны"));
        }
        if (sink_ && !sink_->beginArchive(bytes, count, error_)) return false;
        for (const auto &entry : entries_) {
            if (cancelled()) return false;
            const QString name = QString::fromUtf8(entry.rawName);
            ZipSink *output = (!selected || selected->contains(name)) ? sink_ : nullptr;
            if (output && !output->begin(name, entry.directory, error_)) return false;
            if (!streamAndCheck(entry, output)) {
                if (error_.isEmpty()) error_ = QCoreApplication::translate("Zip", "Повреждённые данные или CRC ZIP");
                return false;
            }
            if (output && !output->end(error_)) return false;
        }
        return true;
    }

    bool readPayloadBlock(char *buffer, int bytes) {
        int filled = 0;
        while (filled < bytes) {
            if (cancelled()) return false;
            const qint64 got = source_.read(buffer + filled, bytes - filled);
            if (got <= 0) return false;
            filled += int(got);
        }
        return true;
    }

    bool streamAndCheck(const ZipEntry &entry, ZipSink *output) {
        if (!source_.seek(entry.dataOffset)) return false;
        quint64 packedRemaining = entry.packedBytes;
        quint64 plainProduced = 0;
        uLong checksum = crc32(0L, Z_NULL, 0);
        char compressed[kTransferBlockBytes];
        char expanded[kTransferBlockBytes];

        if (entry.method == 0) {
            if (entry.packedBytes != entry.plainBytes) return false;
            while (packedRemaining) {
                if (cancelled()) return false;
                const int block = int(qMin<quint64>(packedRemaining, kTransferBlockBytes));
                if (!readPayloadBlock(compressed, block)) return false;
                checksum = crc32(checksum, reinterpret_cast<const Bytef *>(compressed), uInt(block));
                if (output && !output->write(compressed, block, error_)) return false;
                packedRemaining -= quint64(block);
                plainProduced += quint64(block);
            }
        } else if (!inflatePayload(entry, packedRemaining, plainProduced, checksum,
                                   compressed, expanded, output)) {
            return false;
        }
        return plainProduced == entry.plainBytes && quint32(checksum) == entry.crc;
    }

    bool inflatePayload(const ZipEntry &entry, quint64 &packedRemaining,
                        quint64 &plainProduced, uLong &checksum,
                        char *compressed, char *expanded, ZipSink *output) {
        Inflater inflater;
        if (!inflater.ready()) return false;
        z_stream *stream = inflater.state();
        bool finished = false;
        while (!finished) {
            if (cancelled()) return false;
            if (!stream->avail_in && packedRemaining) {
                const int block = int(qMin<quint64>(packedRemaining, kTransferBlockBytes));
                if (!readPayloadBlock(compressed, block)) return false;
                packedRemaining -= quint64(block);
                stream->next_in = reinterpret_cast<Bytef *>(compressed);
                stream->avail_in = uInt(block);
            }

            stream->next_out = reinterpret_cast<Bytef *>(expanded);
            stream->avail_out = uInt(kTransferBlockBytes);
            const uInt inputBefore = stream->avail_in;
            const int code = inflate(stream, Z_NO_FLUSH);
            const int produced = kTransferBlockBytes - int(stream->avail_out);
            if (quint64(produced) > quint64(entry.plainBytes) - plainProduced) return false;
            plainProduced += quint64(produced);
            checksum = crc32(checksum, reinterpret_cast<const Bytef *>(expanded), uInt(produced));
            if (produced && output && !output->write(expanded, produced, error_)) return false;

            if (code == Z_STREAM_END) finished = true;
            else if (code != Z_OK || (produced == 0 && inputBefore == stream->avail_in)) return false;
        }
        return packedRemaining == 0 && stream->avail_in == 0;
    }

    bool verifySourceUnchanged() {
        FileStamp finalStamp;
        if (!captureStamp(source_, finalStamp) || !stampsMatch(initialStamp_, finalStamp))
            return reject(error_, QCoreApplication::translate("Zip", "Архив изменился во время проверки"));
        return true;
    }

    QIODevice &source_;
    QString &error_;
    ZipSink *sink_;
    OperationCancel *cancel_;
    qint64 fileLength_;
    quint64 directoryOffset_;
    quint32 directoryBytes_;
    quint64 endRecordOffset_;
    quint16 entryCount_;
    quint64 expandedBytes_;
    FileStamp initialStamp_;
    QVector<ZipEntry> entries_;
};
}

bool processZipArchive(QIODevice &source, QString &error, ZipSink *sink,
                       OperationCancel *cancel, const QSet<QString> *selected) {
    ZipArchiveInspector inspection(source, error, sink, cancel);
    return inspection.run(nullptr, selected);
}

bool listZipArchive(QIODevice &source, ZipContents &contents, QString &error, OperationCancel *cancel) {
    contents = ZipContents();
    ZipArchiveInspector inspection(source, error, nullptr, cancel);
    return inspection.run(&contents);
}
