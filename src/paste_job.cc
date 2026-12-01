#include "paste_job.h"

#include "standby_guard.h"
#include "suspend_watch.h"

std::atomic<int> PasteRunner::active_(0);

PasteRunner::PasteRunner(const PasteRequest &request, QObject *parent)
    : QThread(parent), request_(request), token_(std::make_shared<OperationCancel>()),
      hasOutcome_(false) {
    active_.fetch_add(1);
    setObjectName(QString::fromLatin1("kobrowse-paste"));
}

PasteRunner::~PasteRunner() {
    if (isRunning()) {
        requestCancel();
        // Точки отмены внутри копирования короткие; ждём только для того,
        // чтобы не уничтожить работающий QThread.
        wait(10000);
    }
    active_.fetch_sub(1);
}

bool PasteRunner::hasOutcome() const {
    QMutexLocker locker(&mutex_);
    return hasOutcome_;
}

PasteOutcome PasteRunner::outcome() const {
    QMutexLocker locker(&mutex_);
    return outcome_;
}

void PasteRunner::run() {
    // Устройство не должно уходить в автоматический standby, пока идёт запись:
    // токен снимается вместе с потоком, в том числе при ошибке и отмене.
    const StandbyGuard guard;
    const long long monotonicStart = suspendMonotonicMs(), boottimeStart = suspendBoottimeMs();
    PasteOutcome result = runPaste(request_, token_.get());
    token_->finish();
    // Сон мог произойти, даже если запрет не сработал (Kobalt владеет хуком).
    result.suspended = suspendOccurred(suspendMonotonicMs() - monotonicStart,
                                       suspendBoottimeMs() - boottimeStart);
    QMutexLocker locker(&mutex_);
    outcome_ = result;
    hasOutcome_ = true;
}
