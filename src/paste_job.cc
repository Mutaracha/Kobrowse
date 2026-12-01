#include "paste_job.h"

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
    const PasteOutcome result = runPaste(request_, token_.get());
    token_->finish();
    QMutexLocker locker(&mutex_);
    outcome_ = result;
    hasOutcome_ = true;
}
