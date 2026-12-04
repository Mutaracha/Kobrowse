#include "zip_job.h"

#include <QFileInfo>
#include <QList>
#include <unistd.h>

#include "standby_guard.h"
#include "suspend_watch.h"

std::atomic<int> ZipCreateRunner::active_(0);

namespace {
QMutex &zipRunnersMutex() { static QMutex mutex; return mutex; }
QList<ZipCreateRunner *> &zipRunners() { static QList<ZipCreateRunner *> list; return list; }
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
            ? (QString::fromUtf8("Остановлено. Создан архив: ") + archiveName)
            : (QString::fromUtf8("Создан архив: ") + archiveName);
    } else if (cancel && cancel->requested()) {
        out.cancelled = true;
        out.published = false;
        out.summary = QString::fromUtf8("Создание архива остановлено");
        if (error.contains(QString::fromUtf8("временный архив не удалось удалить")))
            out.detail = error;
    } else {
        out.published = false;
        out.cancelled = false;
        out.summary = error.isEmpty() ? QString::fromUtf8("Не удалось создать архив") : error;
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
