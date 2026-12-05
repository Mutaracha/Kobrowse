#include "zip_job.h"

#include <QFileInfo>
#include <QList>
#include <unistd.h>

#include "standby_guard.h"
#include "suspend_watch.h"

std::atomic<int> ZipCreateRunner::active_(0);
std::atomic<int> ZipExtractRunner::active_(0);

namespace {
QMutex &zipRunnersMutex() { static QMutex mutex; return mutex; }
QList<ZipCreateRunner *> &zipRunners() { static QList<ZipCreateRunner *> list; return list; }
QList<ZipExtractRunner *> &zipExtractRunners() { static QList<ZipExtractRunner *> list; return list; }

QString conciseReason(const QString &raw, const char *fallback) {
    const QString head = raw.section(QLatin1Char(';'), 0, 0).trimmed();
    return head.isEmpty() ? QString::fromUtf8(fallback) : head;
}
}

ZipCreateOutcome runZipCreate(const ZipCreateRequest &request, OperationCancel *cancel) {
    ZipCreateOutcome out;
    out.destination = request.destination;
    QString error;
    const bool ok = createZipArchive(request.root, request.destination, request.sources,
                                     error, request.allowAdds, request.allowKobo,
                                     cancel, request.hook);
    ::sync();
    const QString archiveName = QFileInfo(request.destination).fileName();
    if (ok) {
        out.published = true;
        out.cancelled = cancel && cancel->requested();
        out.summary = out.cancelled
            ? (QString::fromUtf8("Отменено пользователем. Создан архив: ") + archiveName)
            : (QString::fromUtf8("Создан архив: ") + archiveName);
    } else if (cancel && cancel->requested()) {
        out.cancelled = true;
        out.published = false;
        if (error.contains(QString::fromUtf8("временный архив не удалось удалить"))) {
            out.summary = QString::fromUtf8("Отменено с ошибкой очистки");
            out.errorLog = QString::fromUtf8("zip create cancel cleanup failed (%1): %2")
                               .arg(archiveName, error);
        } else {
            out.summary = QString::fromUtf8("Отменено пользователем");
        }
    } else {
        out.published = false;
        out.cancelled = false;
        const QString shortErr = conciseReason(error, "Не удалось создать архив");
        out.summary = shortErr;
        out.errorLog = QString::fromUtf8("zip create failed (%1): %2")
                           .arg(archiveName, error.isEmpty() ? shortErr : error);
    }
    return out;
}

ZipCreateRunner::ZipCreateRunner(const ZipCreateRequest &request, QObject *parent)
    : QThread(parent), request_(request), token_(std::make_shared<OperationCancel>()),
      hasOutcome_(false) {
    active_.fetch_add(1);
    setObjectName(QString::fromLatin1("kobrowse-zip"));
    QMutexLocker locker(&zipRunnersMutex());
    zipRunners().append(this);
}

void ZipCreateRunner::cancelAll() {
    QMutexLocker locker(&zipRunnersMutex());
    for (ZipCreateRunner *runner : zipRunners()) runner->requestCancel();
}

ZipCreateRunner::~ZipCreateRunner() {
    if (isRunning()) {
        requestCancel();
        wait(10000);
    }
    {
        QMutexLocker locker(&zipRunnersMutex());
        zipRunners().removeAll(this);
    }
    active_.fetch_sub(1);
}

bool ZipCreateRunner::hasOutcome() const {
    QMutexLocker locker(&mutex_);
    return hasOutcome_;
}

ZipCreateOutcome ZipCreateRunner::outcome() const {
    QMutexLocker locker(&mutex_);
    return outcome_;
}

void ZipCreateRunner::run() {
    const StandbyGuard guard;
    const long long monotonicStart = suspendMonotonicMs(), boottimeStart = suspendBoottimeMs();
    ZipCreateOutcome result = runZipCreate(request_, token_.get());
    token_->finish();
    result.suspended = suspendOccurred(suspendMonotonicMs() - monotonicStart,
                                       suspendBoottimeMs() - boottimeStart);
    QMutexLocker locker(&mutex_);
    outcome_ = result;
    hasOutcome_ = true;
}

ZipExtractOutcome runZipExtract(const ZipExtractRequest &request, OperationCancel *cancel) {
    ZipExtractOutcome out;
    out.archive = request.archive;
    QString published, error;
    int publishedCount = 0;
    bool affectedBooks = false;
    const bool ok = extractZipArchive(request.root, request.archive, published, error,
                                      request.allowAdds, request.hooks, request.allowKobo,
                                      cancel, request.chunkHook, &publishedCount, &affectedBooks);
    ::sync();
    out.publishedCount = publishedCount;
    out.affectedBooks = affectedBooks;
    const QString archiveName = QFileInfo(request.archive).fileName();
    if (ok) {
        out.ok = true;
        out.publishedDir = published;
        out.cancelled = cancel && cancel->requested();
        out.summary = out.cancelled
            ? QString::fromUtf8("Отменено пользователем. Архив распакован")
            : QString::fromUtf8("Архив распакован в текущую папку");
    } else if (cancel && cancel->requested()
               && !error.contains(QString::fromUtf8("временная папка сохранена"))
               && !error.contains(QString::fromUtf8("не полностью"))) {
        out.cancelled = true;
        out.ok = false;
        out.summary = publishedCount > 0
            ? QString::fromUtf8("Отменено пользователем. Извлечено: %1").arg(publishedCount)
            : QString::fromUtf8("Отменено пользователем");
    } else {
        out.ok = false;
        out.cancelled = cancel && cancel->requested();
        const QString shortErr = conciseReason(error, "Не удалось распаковать архив");
        out.summary = QString::fromUtf8("Ошибка распаковки: ") + shortErr;
        out.errorLog = QString::fromUtf8("zip extract failed (%1): %2")
                           .arg(archiveName, error.isEmpty() ? shortErr : error);
    }
    return out;
}

ZipExtractRunner::ZipExtractRunner(const ZipExtractRequest &request, QObject *parent)
    : QThread(parent), request_(request), token_(std::make_shared<OperationCancel>()),
      hasOutcome_(false) {
    active_.fetch_add(1);
    setObjectName(QString::fromLatin1("kobrowse-unzip"));
    QMutexLocker locker(&zipRunnersMutex());
    zipExtractRunners().append(this);
}

void ZipExtractRunner::cancelAll() {
    QMutexLocker locker(&zipRunnersMutex());
    for (ZipExtractRunner *runner : zipExtractRunners()) runner->requestCancel();
}

ZipExtractRunner::~ZipExtractRunner() {
    if (isRunning()) {
        requestCancel();
        wait(10000);
    }
    {
        QMutexLocker locker(&zipRunnersMutex());
        zipExtractRunners().removeAll(this);
    }
    active_.fetch_sub(1);
}

bool ZipExtractRunner::hasOutcome() const {
    QMutexLocker locker(&mutex_);
    return hasOutcome_;
}

ZipExtractOutcome ZipExtractRunner::outcome() const {
    QMutexLocker locker(&mutex_);
    return outcome_;
}

void ZipExtractRunner::run() {
    const StandbyGuard guard;
    const long long monotonicStart = suspendMonotonicMs(), boottimeStart = suspendBoottimeMs();
    ZipExtractOutcome result = runZipExtract(request_, token_.get());
    token_->finish();
    result.suspended = suspendOccurred(suspendMonotonicMs() - monotonicStart,
                                       suspendBoottimeMs() - boottimeStart);
    QMutexLocker locker(&mutex_);
    outcome_ = result;
    hasOutcome_ = true;
}
