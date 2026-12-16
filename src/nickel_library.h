#ifndef KOBROWSE_NICKEL_LIBRARY_H
#define KOBROWSE_NICKEL_LIBRARY_H

#include <QAction>
#include <QElapsedTimer>
#include <QCoreApplication>
#include <QStringList>
#include <QTimer>
#include <cstring>
#include <dlfcn.h>
#include <functional>
#include <memory>

namespace NickelLibrary {
using Log = std::function<void(const QString &)>;
using Completed = std::function<void()>;
using Failed = std::function<void(const QString &)>;

template <typename T> inline T symbol(const char *name) { return reinterpret_cast<T>(dlsym(RTLD_DEFAULT, name)); }

// Функции libnickel вызываются по адресам из dlsym (все методы — с this в r0;
// возврат объекта по значению — скрытый указатель в r0):
//   VolumeManager::getById(id, db)          — статический, Volume по значению
//   Device::getCurrentDevice()              — статический, Device*
//   Device::getDbName() const               — QString const&
//   AbstractReadingViewMixin::showReader(this, Volume, QVector<ContentKey>, ctrl, Bookmark)
//       — 4 аргумента; Kobalt перехватывает вызовы этой функции изнутри libnickel (через PLT),
//         прямой вызов по адресу из dlsym идёт мимо перехвата → штатная читалка Nickel
//   ReadingViewMixin::showReaderOrInfo(this, Volume, Bookmark)
//       — тот же путь, что и тап в библиотеке Nickel → проходит через Kobalt
//   PlugWorkflowManager::sharedInstance() / PlugWorkflowManager::sync()
//       — запуск штатной индексации книг с сигналом завершения doneProcessing()
// this — «пустой» ReadingViewMixin: только указатель на его vtable (_ZTV16ReadingViewMixin + 8).
inline bool open(const QString &path, bool viaKobalt, QString &err, bool *missingInLibrary,
                 const std::function<QString()> &notInLibrary, const Log &log,
                 const Completed &beforeDispatch) {
    auto getCur  = symbol<void *(*)()>("_ZN6Device16getCurrentDeviceEv");
    auto getDb   = symbol<const QString &(*)(void *)>("_ZNK6Device9getDbNameEv");
    auto getById = symbol<void (*)(void *, const QString &, const QString &)>("_ZN13VolumeManager7getByIdERK7QStringS2_");
    auto isValid = symbol<bool (*)(void *)>("_ZNK6Volume7isValidEv");
    auto volDtor = symbol<void (*)(void *)>("_ZN6VolumeD1Ev");
    auto bmCtor  = symbol<void (*)(void *)>("_ZN8BookmarkC1Ev");
    auto bmDtor  = symbol<void (*)(void *)>("_ZN8BookmarkD1Ev");
    auto showRdr = symbol<void (*)(void *, void *, void *, void *, void *)>(
        "_ZN24AbstractReadingViewMixin10showReaderERK6VolumeRK7QVectorI10ContentKeyEP25AbstractLibraryControllerIS0_ERK8Bookmark");
    auto showOrI = symbol<void (*)(void *, void *, void *)>("_ZN16ReadingViewMixin16showReaderOrInfoERK6VolumeRK8Bookmark");
    auto vtRVM   = symbol<char *>("_ZTV16ReadingViewMixin");
    auto shNull  = symbol<void *>("_ZN10QArrayData11shared_nullE"); // пустой QVector указывает сюда
    QStringList missing;
    if (!getCur) missing << QStringLiteral("Device::getCurrentDevice");
    if (!getDb) missing << QStringLiteral("Device::getDbName");
    if (!getById) missing << QStringLiteral("VolumeManager::getById");
    if (!isValid) missing << QStringLiteral("Volume::isValid");
    if (!volDtor) missing << QStringLiteral("Volume destructor");
    if (!bmCtor) missing << QStringLiteral("Bookmark constructor");
    if (!bmDtor) missing << QStringLiteral("Bookmark destructor");
    if (!vtRVM) missing << QStringLiteral("ReadingViewMixin vtable");
    if (viaKobalt ? !showOrI : !showRdr) missing << (viaKobalt ? QStringLiteral("ReadingViewMixin::showReaderOrInfo") : QStringLiteral("AbstractReadingViewMixin::showReader"));
    if (!viaKobalt && !shNull) missing << QStringLiteral("QArrayData::shared_null");
    if (!missing.isEmpty()) {
        err = QCoreApplication::translate("NickelLibrary", "Эта прошивка не поддерживает открытие книг из kobrowse");
        log(QStringLiteral("nickel-book: private symbols missing: ") + missing.join(QStringLiteral(", ")));
        return false;
    }
    log(QStringLiteral("nickel-book: required private symbols resolved; dispatch=%1")
         .arg(viaKobalt ? QStringLiteral("showReaderOrInfo") : QStringLiteral("showReader")));
    static void *mixin[16];                 // «пустой» ReadingViewMixin, живёт всё время
    mixin[0] = vtRVM + 8;

    log(QStringLiteral("nickel-book: Device::getCurrentDevice() call"));
    void *dev = getCur();
    if (!dev) {
        err = QCoreApplication::translate("NickelLibrary", "Nickel: устройство не найдено");
        log(QStringLiteral("nickel-book: Device::getCurrentDevice -> null"));
        return false;
    }
    log(QStringLiteral("nickel-book: Device::getCurrentDevice -> non-null"));
    const QString db = getDb(dev);
    log(QStringLiteral("nickel-book: Device::getDbName returned; database name omitted"));
    const QString id = QStringLiteral("file://") + path; // ContentID книги в базе Nickel

    alignas(8) char vol[256];               // с запасом: Volume = vptr + d-указатель
    std::memset(vol, 0, sizeof vol);
    log(QStringLiteral("nickel-book: VolumeManager::getById call; book id omitted"));
    getById(vol, id, db);
    log(QStringLiteral("nickel-book: VolumeManager::getById returned"));
    const bool validVolume = isValid(vol);
    log(QStringLiteral("nickel-book: Volume::isValid -> %1").arg(validVolume ? QStringLiteral("true") : QStringLiteral("false")));
    if (!validVolume) {
        volDtor(vol);
        log(QStringLiteral("nickel-book: Volume destructor returned after invalid lookup"));
        if (missingInLibrary) *missingInLibrary = true;
        err = notInLibrary();
        return false;
    }
    alignas(8) char bm[256];
    std::memset(bm, 0, sizeof bm);
    log(QStringLiteral("nickel-book: Bookmark constructor call"));
    bmCtor(bm);                             // пустая закладка — Nickel откроет с сохранённой позиции
    log(QStringLiteral("nickel-book: Bookmark constructor returned"));
    beforeDispatch();
    if (viaKobalt) {
        log(QStringLiteral("nickel-book: ReadingViewMixin::showReaderOrInfo call"));
        showOrI(mixin, vol, bm);
        log(QStringLiteral("nickel-book: showReaderOrInfo returned (void; reader handoff not verified)"));
    } else {
        void *vec = shNull;                 // пустой QVector<ContentKey>
        log(QStringLiteral("nickel-book: AbstractReadingViewMixin::showReader call"));
        showRdr(mixin, vol, &vec, nullptr, bm);
        log(QStringLiteral("nickel-book: showReader returned (void; reader handoff not verified)"));
    }
    bmDtor(bm);
    log(QStringLiteral("nickel-book: Bookmark destructor returned"));
    volDtor(vol);
    log(QStringLiteral("nickel-book: Volume destructor returned"));
    return true;
}

// Connect before starting sync: Nickel may emit doneProcessing inside sync().
inline void rescan(QObject *wf, void (*syncFn)(QObject *), QObject *parent,
                   int timeoutMs, int settleMs, const Log &log,
                   const std::function<bool()> &suppressFailure,
                   const Completed &onComplete, const Failed &onFailure) {
    const bool onClose = !onComplete && !onFailure;
    QElapsedTimer sinceSync;
    sinceSync.start();
    QObject *guard = new QObject(parent);
    QAction *doneAction = new QAction(guard);
    QTimer *timeout = new QTimer(guard);
    timeout->setSingleShot(true);
    timeout->setInterval(timeoutMs);
    std::shared_ptr<bool> complete = std::make_shared<bool>(false);
    QObject::connect(doneAction, &QAction::triggered, guard, [guard, complete, onComplete, settleMs, log, onClose, sinceSync, timeout]() {
        if (*complete) return;
        *complete = true;
        timeout->stop();
        if (onClose) {
            log(QStringLiteral("nickel-rescan: on close doneProcessing received; elapsed_ms=%1").arg(sinceSync.elapsed()));
            guard->deleteLater();
            return;
        }
        log(QStringLiteral("nickel-rescan: doneProcessing received; settle_ms=%1").arg(settleMs));
        QElapsedTimer elapsed;
        elapsed.start();
        QTimer *settle = new QTimer(guard);
        settle->setSingleShot(true);
        settle->setTimerType(Qt::PreciseTimer);
        settle->setInterval(settleMs);
        QObject::connect(settle, &QTimer::timeout, guard, [guard, onComplete, elapsed, log]() {
            log(QStringLiteral("nickel-rescan: settle complete; elapsed_ms=%1").arg(elapsed.elapsed()));
            guard->deleteLater();
            if (onComplete) onComplete();
        });
        settle->start();
    });
    QObject::connect(timeout, &QTimer::timeout, guard, [guard, complete, onFailure, log, suppressFailure, onClose, sinceSync]() {
        if (*complete) return;
        *complete = true;
        if (onClose)
            log(QStringLiteral("nickel-rescan: on close timed out waiting for doneProcessing; elapsed_ms=%1").arg(sinceSync.elapsed()));
        else
            log(QStringLiteral("nickel-rescan: timed out waiting for doneProcessing"));
        guard->deleteLater();
        if (onFailure && !suppressFailure())
            onFailure(QCoreApplication::translate("NickelLibrary", "Превышено время ожидания обновления библиотеки."));
    });
    if (!QObject::connect(wf, SIGNAL(doneProcessing()), doneAction, SLOT(trigger()), Qt::QueuedConnection)) {
        log(QStringLiteral("nickel-rescan: failed to connect doneProcessing signal"));
        delete guard;
        if (onClose) {
            log(QStringLiteral("nickel-rescan: calling PlugWorkflowManager::sync() on close without observer"));
            syncFn(wf);
        } else if (onFailure) onFailure(QCoreApplication::translate("NickelLibrary", "Не удалось подписаться на завершение обновления библиотеки."));
        return;
    }
    timeout->start();
    log(onClose ? QStringLiteral("nickel-rescan: calling PlugWorkflowManager::sync() on close; timeout_ms=%1").arg(timeoutMs)
                : QStringLiteral("nickel-rescan: calling PlugWorkflowManager::sync()"));
    syncFn(wf);
}

} // namespace NickelLibrary
#endif
