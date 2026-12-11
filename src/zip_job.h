#ifndef KOBROWSE_ZIP_JOB_H
#define KOBROWSE_ZIP_JOB_H

#include <QMutex>
#include <QString>
#include <QStringList>
#include <QThread>
#include <atomic>
#include <memory>

#include "operation_cancel.h"
#include "zip_extract.h"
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
    QString errorLog;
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

struct ZipExtractRequest {
    QString root;
    QString archive;
    bool allowAdds;
    bool allowKobo;
    const ZipExtractHooks *hooks;
    ZipExtractChunkHook chunkHook;
    bool previewOnly = false;
    bool selective = false;
    QSet<QString> selected;
    ZipExtractRequest() : allowAdds(false), allowKobo(false), hooks(nullptr) {}
};

struct ZipExtractOutcome {
    QString archive;
    QString publishedDir;
    ZipPreview preview;
    bool previewOnly = false;
    QString summary;
    QString detail;
    QString errorLog;
    int publishedCount;
    bool affectedBooks;
    bool ok;
    bool cancelled;
    bool suspended;
    ZipExtractOutcome()
        : publishedCount(0), affectedBooks(false), ok(false),
          cancelled(false), suspended(false) {}
};

ZipExtractOutcome runZipExtract(const ZipExtractRequest &request, OperationCancel *cancel);

// Выполняет проверку и распаковку ZIP в отдельном потоке с отменой, защитой
// от автосна и остановкой перед передачей накопителя по USB.
class ZipExtractRunner : public QThread {
public:
    explicit ZipExtractRunner(const ZipExtractRequest &request, QObject *parent = nullptr);
    ~ZipExtractRunner();
    std::shared_ptr<OperationCancel> cancel() const { return token_; }
    void requestCancel() { token_->request(); }
    bool hasOutcome() const;
    ZipExtractOutcome outcome() const;
    static int activeJobs() { return active_.load(); }
    static void cancelAll();
protected:
    void run() override;
private:
    ZipExtractRequest request_;
    std::shared_ptr<OperationCancel> token_;
    mutable QMutex mutex_;
    ZipExtractOutcome outcome_;
    bool hasOutcome_;
    static std::atomic<int> active_;
};

#endif
