#include "../src/sleep_lifecycle.h"
#include "../src/usb_lifecycle.h"
#include "../src/nickel_library.h"
#include <QEventLoop>
#include <QApplication>
#include <QWidget>
#include <QTextStream>
#include <QStringList>
#include <QVariant>
#include <cstdlib>

class FakePowerManager : public QObject {
    Q_OBJECT
public:
    void sleep() { emit aboutToSleep(); }
    void earlyWake() { emit resumingFromSleep(); }
    void lateWake() { emit resumedFromSleep(); }
signals:
    void aboutToSleep();
    void resumingFromSleep();
    void resumedFromSleep();
};
class FakeUsbManager : public QObject {
    Q_OBJECT
public:
    void plug() { emit plugged(); }
    void unplug() { emit unplugged(); }
    void connectStorage() { emit aboutToConnect(); }
signals:
    void plugged();
    void unplugged();
    void aboutToConnect();
};
static void require(bool ok, const char *message) {
    if (!ok) { QTextStream(stderr) << "FAIL: " << message << '\n'; std::exit(1); }
}
static void restoreNow(SleepLifecycle &lifecycle) {
    require(QMetaObject::invokeMethod(&lifecycle, "tryRestore", Qt::DirectConnection), "invoke wake attempt");
}
static void testUsbLifecycle() {
    FakeUsbManager plug, workflow;
    std::atomic<bool> closing(false);
    UsbLifecycle::Jobs jobs{true, false};
    int closes = 0, cancellations = 0, restores = 0, logs = 0;
    bool pending = false, silenced = false;
    UsbLifecycle lifecycle({[&]() { return jobs; }, [&]() { ++cancellations; },
        []() { return true; }, [&]() { ++closes; silenced = closing.load(); },
        [&](const QString &) { ++logs; }, [&]() { ++restores; pending = true; },
        [&]() { return pending; }}, closing, nullptr);
    lifecycle.bind(&plug, &workflow);
    lifecycle.bind(&plug, &workflow);
    require(lifecycle.managersBound(), "both USB managers are bound");
    plug.plug();
    require(cancellations == 1 && restores == 1 && closes == 0 && logs == 0
            && !closing.load() && lifecycle.retryTimer().isActive() && lifecycle.retryTimer().interval() == 200,
            "native plug is synchronous, cancels pending work once and defers silent close");
    jobs.paste = false;
    require(QMetaObject::invokeMethod(const_cast<QTimer *>(&lifecycle.retryTimer()), "timeout", Qt::DirectConnection)
            && closes == 1 && silenced && !closing.load() && !lifecycle.retryTimer().isActive()
            && lifecycle.retryTimer().interval() == 0, "worker drain closes with USB guard and resets retry");
    plug.unplug();
    require(restores == 2 && closes == 1, "unplug only requests screenshot restoration");
    lifecycle.observeNativeView();
    require(restores == 2 && closes == 2 && silenced, "visible USB view closes without duplicating pending restoration");
    workflow.connectStorage();
    require(restores == 3 && closes == 3 && logs == 0, "aboutToConnect is also handled synchronously and silently");
    jobs.zip = true;
    lifecycle.close(false); lifecycle.close(false);
    require(logs == 1 && closes == 3, "non-signal drain logs only once during retries");
    jobs.zip = false;
    lifecycle.close(false);
    require(logs == 2 && closes == 4 && !silenced, "non-USB close retains normal logging");
    FakeUsbManager replacementPlug, replacementWorkflow;
    lifecycle.bind(&replacementPlug, &replacementWorkflow);
    plug.plug(); plug.unplug(); workflow.connectStorage();
    require(closes == 4 && restores == 3, "replaced USB sources are disconnected");
    replacementPlug.plug(); replacementWorkflow.connectStorage();
    require(closes == 6 && restores == 5 && silenced, "replacement sources remain bound once");
}

class FakeLibraryWorkflow : public QObject {
    Q_OBJECT
public:
    bool emitsDone = true;
    int syncs = 0;
    static void sync(QObject *obj) {
        auto *workflow = static_cast<FakeLibraryWorkflow *>(obj);
        ++workflow->syncs;
        if (workflow->emitsDone) {
            emit workflow->doneProcessing();
            emit workflow->doneProcessing();
        }
    }
signals:
    void doneProcessing();
};

static void testLibraryRescan() {
    FakeLibraryWorkflow workflow;
    QObject owner;
    int completed = 0, failed = 0;
    bool usb = false;
    QStringList messages;
    const auto log = [&](const QString &message) { messages.append(message); };
    const auto suppressed = [&]() { return usb; };
    const auto done = [&]() { ++completed; };
    const auto fail = [&](const QString &) { ++failed; };
    const auto run = [&]() {
        NickelLibrary::rescan(&workflow, FakeLibraryWorkflow::sync, &owner, 20, 0, log, suppressed, done, fail);
    };
    const auto process = []() {
        QEventLoop loop;
        QTimer::singleShot(80, &loop, SLOT(quit()));
        loop.exec();
    };
    run();
    require(workflow.syncs == 1 && completed == 0, "library completion is queued even if sync emits inline");
    process();
    require(completed == 1 && failed == 0 && owner.children().isEmpty(), "duplicate completion is ignored and request is released");
    workflow.emitsDone = false;
    run();
    process();
    require(completed == 1 && failed == 1 && owner.children().isEmpty(), "missing completion times out and releases request");
    usb = true;
    run();
    process();
    require(failed == 1 && owner.children().isEmpty(), "timeout during USB closure does not notify the window");
    NickelLibrary::rescan(&workflow, FakeLibraryWorkflow::sync, &owner, 20, 0, log, suppressed, {}, {});
    process();
    require(workflow.syncs == 4 && owner.children().isEmpty() && failed == 1
            && messages.last().contains("on close timed out"), "close timeout is logged without retry or notification");
    workflow.emitsDone = true;
    NickelLibrary::rescan(&workflow, FakeLibraryWorkflow::sync, &owner, 20, 0, log, suppressed, {}, {});
    process();
    require(workflow.syncs == 5 && owner.children().isEmpty() && completed == 1
            && messages.last().contains("on close doneProcessing received"), "close completion is logged without dispatching an open");
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    testUsbLifecycle();
    testLibraryRescan();
    QWidget host; host.resize(600, 800); host.show();
    QWidget browser(&host), search(&host); browser.show(); search.show(); app.processEvents();
    SleepViewState state(true, false, false, false, false);
    SleepLifecycle life([&state]() { return state; });
    FakePowerManager manager;
    require(life.bind(&manager) && life.bind(&manager), "idempotent binding");
    QStringList restored;
    life.attach(&search, 1, [&restored]() { restored << "search"; });
    life.attach(&browser, 0, [&restored]() { restored << "browser"; });
    life.attach(&browser, 0, [&restored]() { restored << "duplicate"; });
    int notifications = 0; life.didRestore = [&notifications]() { ++notifications; };
    manager.sleep();
    require(life.pending() && browser.isHidden() && search.isHidden()
            && browser.property("kobrowseSleepHidden").toBool(), "sleep hides managed overlays");
    state.sleeping = true; state.sleepView = true; life.poll(); manager.earlyWake(); restoreNow(life);
    require(life.pending() && browser.isHidden(), "sleep and native sleep view block restore");
    state.sleeping = false; restoreNow(life);
    require(life.pending() && browser.isHidden(), "visible native sleep view blocks restore");
    state.sleepView = false; state.pin = true; restoreNow(life);
    require(life.pending() && search.isHidden(), "PIN blocks restore");
    state.pin = false; state.usb = true; restoreNow(life);
    require(life.pending() && browser.isHidden(), "USB blocks restore");
    state.usb = false; state.available = false; restoreNow(life);
    require(life.pending() && browser.isHidden(), "missing queries fail closed");
    state.available = true; manager.lateWake(); restoreNow(life);
    require(!life.pending() && browser.isVisible() && search.isVisible()
            && restored == (QStringList() << "browser" << "search") && notifications == 1,
            "restore in stacking order and callback once");
    manager.lateWake(); restoreNow(life);
    require(notifications == 1 && restored.size() == 2, "duplicate resume does nothing");
    restored.clear();
    host.hide(); app.processEvents();
    require(!browser.isHidden() && !search.isHidden(), "parent hide does not explicitly hide children");
    manager.sleep();
    require(life.pending() && browser.isHidden() && search.isHidden(), "capture overlays when parent already hidden");
    manager.earlyWake(); restoreNow(life);
    require(life.pending() && browser.isHidden(), "hidden parent delays restore");
    host.show(); app.processEvents(); restoreNow(life);
    require(!life.pending() && browser.isVisible() && search.isVisible(), "restore after parent returns");
    // Polling also handles a missed sleep/resume signal, without guessing based
    // on a transient empty snapshot immediately after aboutToSleep.
    restored.clear(); state.sleeping = true; life.poll();
    require(life.pending() && browser.isHidden(), "poll detects missed sleep");
    manager.sleep(); // A duplicate sleep signal must not forget the observed state.
    state.sleeping = false; life.poll(); app.processEvents();
    require(!life.pending() && browser.isVisible() && search.isVisible(), "poll detects missed resume after repeated sleep signal");
    manager.sleep(); life.poll();
    require(life.pending() && browser.isHidden(), "no early restore before native sleep is observed");
    search.close(); manager.earlyWake(); restoreNow(life);
    require(browser.isVisible() && search.isHidden(), "closed search is not resurrected");
    SleepLifecycle unavailable([]() { return SleepViewState(); });
    QWidget other(&host); other.show();
    unavailable.attach(&other, 0);
    require(!unavailable.bind(&manager), "missing query prevents binding");
    manager.sleep(); require(other.isVisible(), "unavailable lifecycle never hides overlay");
    QObject missingSignals;
    SleepLifecycle missing([]() { return SleepViewState(true); });
    require(!missing.bind(&missingSignals), "missing signals prevent binding");
    // Связка без окон: сон всё равно отмечается (Kobalt запускают из Nickel, окно
    // Kobrowse не открывается), но прятать и восстанавливать нечего.
    int bareSleep = 0, bareWake = 0;
    SleepLifecycle bare([]() { return SleepViewState(true); });
    require(bare.bind(&manager), "bind without windows");
    bare.willSleep = [&bareSleep]() { ++bareSleep; };
    bare.woke = [&bareWake]() { ++bareWake; };
    manager.sleep(); app.processEvents();
    require(bareSleep == 1 && !bare.pending(), "sleep noted without open windows");
    manager.earlyWake(); restoreNow(bare);
    require(bareSleep == 1 && bareWake == 1 && !bare.pending(),
            "wake is noted without open windows, nothing to restore");
    manager.lateWake(); restoreNow(bare);
    require(bareWake == 1,
            "pair of resumingFromSleep and resumedFromSleep logs woke only once per sleep cycle");
    manager.sleep();
    require(bareSleep == 2, "repeated sleep is noted again");
    manager.lateWake();
    require(bareWake == 2, "next sleep cycle logs woke again even if only resumedFromSleep arrives");

    bool delayedAvailable = false;
    int delayedSleep = 0, delayedWake = 0;
    SleepLifecycle delayed([&delayedAvailable]() { return SleepViewState(delayedAvailable); });
    delayed.willSleep = [&delayedSleep]() { ++delayedSleep; };
    delayed.woke = [&delayedWake]() { ++delayedWake; };
    require(!delayed.bind(&manager) && !delayed.connected(),
            "early bind fails cleanly while native sleep queries are not yet ready");
    delayedAvailable = true;
    require(delayed.bind(&manager) && delayed.connected(),
            "deferred bind succeeds once native sleep queries become ready");
    manager.sleep(); manager.earlyWake(); manager.lateWake();
    require(delayedSleep == 1 && delayedWake == 1,
            "deferred bind observes subsequent sleep/wake cycle once each");
    QTextStream(stdout) << "Sleep lifecycle tests passed\n";
}
#include "sleep_lifecycle_test.moc"
