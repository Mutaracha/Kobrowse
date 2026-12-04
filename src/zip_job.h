#ifndef KOBROWSE_ZIP_JOB_H
#define KOBROWSE_ZIP_JOB_H

#include <QMutex>
#include <QString>
#include <QStringList>
#include <QThread>
#include <atomic>
#include <memory>

#include "operation_cancel.h"
#include "zip_writer.h"

struct ZipCreateRequest {
    QString root;
    QString destination;
    QStringList sources;
    bool allowAdds;
    bool allowKobo;
    ZipChunkHook hook;
    ZipCreateRequest() : allowAdds(false), allowKobo(false) {}
};

struct ZipCreateOutcome {
    QString destination;
    QString summary;
    QString detail;
    bool published;
    bool cancelled;
    bool suspended;
    ZipCreateOutcome() : published(false), cancelled(false), suspended(false) {}
};

ZipCreateOutcome runZipCreate(const ZipCreateRequest &request, OperationCancel *cancel);

// Выполняет создание и проверку ZIP в отдельном потоке, не блокируя главный
// цикл событий Qt (чтобы сторожевой процесс sickel на Kobo не перезагружал
// устройство на больших архивах) и поддерживая кооперативную отмену, USB и сон.
class ZipCreateRunner : public QThread {
public:
    explicit ZipCreateRunner(const ZipCreateRequest &request, QObject *parent = nullptr);
    ~ZipCreateRunner();
    std::shared_ptr<OperationCancel> cancel() const { return token_; }
    void requestCancel() { token_->request(); }
    bool hasOutcome() const;
    ZipCreateOutcome outcome() const;
    static int activeJobs() { return active_.load(); }
    static void cancelAll();
protected:
    void run() override;
private:
    ZipCreateRequest request_;
    std::shared_ptr<OperationCancel> token_;
    mutable QMutex mutex_;
    ZipCreateOutcome outcome_;
    bool hasOutcome_;
    static std::atomic<int> active_;
};

#endif
