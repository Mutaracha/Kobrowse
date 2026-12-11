#ifndef KOBROWSE_ZIP_EXTRACT_H
#define KOBROWSE_ZIP_EXTRACT_H
#include <QString>
#include <QSet>
#include <QStringList>
#include "zip_validator.h"
#include <functional>

#include "operation_cancel.h"

using ZipExtractChunkHook = std::function<void(int, OperationCancel *)>;

struct ZipPreview {
    ZipContents contents;
    QStringList conflicts; // occupied top-level names at the time of preview
};
bool previewZipArchive(const QString &root, const QString &archive, ZipPreview &preview,
                       QString &error, bool allowAdds = false, bool allowKobo = false,
                       OperationCancel *cancel = nullptr);

// Optional failure injection for isolated tests. A publish callback returns an
// errno value (0 on success). Production always passes nullptr.
struct ZipExtractHooks {
    bool (*write)(int fd, const char *bytes, int size) = nullptr;
    int (*publish)(const QString &source, const QString &destination) = nullptr;
    bool (*cleanup)(const QString &root, const QString &stage) = nullptr;
    bool (*copyWrite)(int fd, const char *bytes, int size) = nullptr;
};

// ZIP stays in place. Fully checked top-level entries are published beside it;
// collisions receive suffixes. On partial publication, error reports outputs
// and the retained staging directory. Existing files are not overwritten.
bool extractZipArchive(const QString &root, const QString &archive, QString &published,
                       QString &error, bool allowAdds = false, const ZipExtractHooks *hooks = nullptr,
                       bool allowKobo = false, OperationCancel *cancel = nullptr,
                       const ZipExtractChunkHook &chunkHook = ZipExtractChunkHook(),
                       int *publishedCount = nullptr, bool *affectedBooks = nullptr, const QSet<QString> *selected = nullptr);
#endif
