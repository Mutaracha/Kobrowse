#ifndef KOBROWSE_PASTE_JOB_H
#define KOBROWSE_PASTE_JOB_H

#include <QThread>
#include <QMutex>
#include <atomic>
#include <memory>

#include "paste_batch.h"
#include "operation_cancel.h"

// Выполняет пакет в отдельном потоке. Объект живёт у приложения, а не у окна:
// закрытие или уничтожение окна не обрывает запись и не оставляет поток без
// владельца. Отмена — только через атомарный токен, без доступа к виджетам.
class PasteRunner : public QThread {
public:
    explicit PasteRunner(const PasteRequest &request, QObject *parent = nullptr);
    ~PasteRunner();
    std::shared_ptr<OperationCancel> cancel() const { return token_; }
    void requestCancel() { token_->request(); }
    bool hasOutcome() const;
    PasteOutcome outcome() const;
    // Сколько пакетов сейчас выполняется, включая уже завершившиеся, но ещё не
    // удалённые. Ненулевое значение запрещает закрывать окна (USB/сон).
    static int activeJobs() { return active_.load(); }
    // Просит все пакеты остановиться в безопасной точке: накопитель вот-вот
    // отдадут по USB или Nickel завершает работу.
    static void cancelAll();
protected:
    void run() override;
private:
    PasteRequest request_;
    std::shared_ptr<OperationCancel> token_;
    mutable QMutex mutex_;
    PasteOutcome outcome_;
    bool hasOutcome_;
    static std::atomic<int> active_;
};

#endif
