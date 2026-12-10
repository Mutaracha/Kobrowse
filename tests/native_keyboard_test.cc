#include "../src/native_keyboard.h"
#include <QApplication>
#include <QTextStream>
#include <cstdlib>
#include <new>

enum KeyboardScript : int { Latin = 0, Cyrillic = 1 };

static int controllerCreates = 0, controllerDestroys = 0, receiverDestroys = 0;

class FakeFrame : public QWidget {
public:
    explicit FakeFrame(QWidget *parent) : QWidget(parent) {}
    QSize sizeHint() const override { return QSize(500, 170); }
};
class FakeReceiver : public QObject {
public:
    explicit FakeReceiver(QObject *editor, bool parentEditor)
        : QObject(parentEditor ? editor : nullptr) {}
    ~FakeReceiver() override { ++receiverDestroys; }
};
class FakeController : public QObject {
    Q_OBJECT
public:
    explicit FakeController(QWidget *parent) : QObject(parent), alive_(true), postSignalTouches_(0) { ++controllerCreates; }
    ~FakeController() override { alive_ = false; ++controllerDestroys; }
    void sendCommit() {
        QPointer<FakeController> self(this);
        emit commitRequested();
        if (self.isNull() || !alive_) {
            QTextStream(stderr) << "FAIL: controller destroyed while commitRequested() still on stack\n";
            std::exit(1);
        }
        ++postSignalTouches_;
    }
    void sendReturn() {
        QPointer<FakeController> self(this);
        emit returnPressed();
        if (self.isNull() || !alive_) {
            QTextStream(stderr) << "FAIL: controller destroyed while returnPressed() still on stack\n";
            std::exit(1);
        }
        ++postSignalTouches_;
    }
    void sendLanguage() { emit languageChanged(Cyrillic); }
    int postSignalTouches() const { return postSignalTouches_; }
signals:
    void commitRequested();
    void returnPressed();
    void languageChanged(KeyboardScript);
private:
    bool alive_;
    int postSignalTouches_;
};

static FakeController *controller = nullptr;
static int frames = 0, destroys = 0, receivers = 0, textReceivers = 0, attachments = 0, script = -1;
static int multiLineCalls = 0, standardKeysCalls = 0;
static bool lastMultiLineValue = false;
static bool failCreate = false, receiverParentsEditor = true;
static QString actionText;
static void require(bool ok, const char *message);

static void constructFrame(void *storage, QWidget *parent) {
    new (storage) FakeFrame(parent);
    ++frames;
}
static void destroyFrame(QWidget *frame) { ++destroys; delete frame; }
static QObject *createController(QWidget *parent, int selectedScript, const QLocale &) {
    script = selectedScript;
    if (FakeController *existing = parent ? parent->findChild<FakeController *>() : nullptr)
        delete existing;
    if (failCreate) return nullptr;
    controller = new FakeController(parent);
    return controller;
}
static void constructReceiver(void *storage, QLineEdit *editor, bool) {
    new (storage) FakeReceiver(editor, receiverParentsEditor);
    ++receivers;
}
static void constructTextReceiver(void *storage, QTextEdit *editor, bool autoCaps) {
    require(!autoCaps, "multi-line QTextEdit receiver disables autoFormatCaps");
    new (storage) FakeReceiver(editor, receiverParentsEditor);
    ++textReceivers;
}
static void setMultiLineEntry(QObject *, bool multiLine) {
    lastMultiLineValue = multiLine;
    ++multiLineCalls;
}
static void showStandardKeys(QObject *) {
    ++standardKeysCalls;
}
static void setReceiver(QObject *, QObject *receiver, bool takeFocus) {
    require(receiver != nullptr && takeFocus, "controller receives the live adapter");
    ++attachments;
}
static void setActionText(QObject *, const QString &text) { actionText = text; }
static void require(bool ok, const char *message) {
    if (!ok) { QTextStream(stderr) << "FAIL: " << message << '\n'; std::exit(1); }
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QWidget host;
    host.resize(600, 800);
    QLineEdit editor(&host);
    host.show();

    NativeKeyboard::Api api;
    api.constructFrame = constructFrame;
    api.destroyFrame = destroyFrame;
    api.createController = createController;
    api.constructReceiver = constructReceiver;
    api.setReceiver = setReceiver;
    api.setActionText = setActionText;

    NativeKeyboard tooSmall(&host, &editor, api, sizeof(QObject) - 1, sizeof(FakeReceiver));
    require(!tooSmall.showKeyboard() && frames == 0, "undersized opaque storage fails before construction");

    int calls = 0, height = 0;
    QString diagnostics;
    {
        NativeKeyboard native(&host, &editor, api, sizeof(FakeFrame), sizeof(FakeReceiver));
        native.setLogger([&diagnostics](const QString &message) { diagnostics += message + QLatin1Char('\n'); });
        native.setActionText(QString::fromUtf8("Создать"));
        native.submitted = [&]() { ++calls; };
        native.heightChanged = [&](int value) { height = value; };
        require(native.showKeyboard() && height == 170 && script == 0
                && actionText == QString::fromUtf8("Создать"), "show native keyboard with action label");
        require(diagnostics.contains("KeyboardFrame(QWidget*) call")
                && diagnostics.contains("createKeyboard(script=0) call")
                && diagnostics.contains("createKeyboard -> controller with expected frame owner")
                && diagnostics.contains("setReceiver returned")
                && !diagnostics.contains(QString::fromUtf8("Создать")),
                "keyboard diagnostics record private calls/results without action text");
        QWidget *widget = host.findChild<QWidget *>("kobrowseNativeKeyboard");
        require(widget && native.owns(widget) && widget->geometry() == QRect(0, 630, 600, 170),
                "placement and ownership");
        controller->sendCommit();
        controller->sendReturn();
        require(calls == 2, "controller signals forwarded");
        require(!diagnostics.contains("commit signal -> forwarded"), "routine keyboard commits do not enter the log");
        host.resize(500, 700);
        native.place();
        require(widget->geometry() == QRect(0, 530, 500, 170), "resize moves keyboard");
        QPointer<FakeController> previousController(controller);
        controller->sendLanguage();
        app.processEvents();
        app.processEvents();
        require(script == 1 && receivers == 2 && frames == 1 && destroys == 0
                && attachments == 2 && controllerCreates == 2 && controllerDestroys == 1
                && receiverDestroys == 1 && previousController.isNull()
                && host.findChild<QWidget *>("kobrowseNativeKeyboard") == widget
                && actionText == QString::fromUtf8("Создать"),
                "language change reuses KeyboardFrame and replaces prior controller and receiver");
        controller->sendCommit();
        require(calls == 3, "new controller after language switch forwards commit");
        native.hideKeyboard();
        controller->sendCommit();
        require(calls == 3 && diagnostics.contains("commit signal -> suppressed"),
                "hidden keyboard does not submit and suppression is logged");
        require(native.showKeyboard(), "show again");
    }
    require(frames == 1 && destroys == 1 && controllerDestroys == 2 && receiverDestroys == 2
            && !host.findChild<QWidget *>("kobrowseNativeKeyboard"),
            "frame, controller and receiver destroyed once");

    {
        NativeKeyboard langFail(&host, &editor, api, sizeof(FakeFrame), sizeof(FakeReceiver));
        langFail.heightChanged = [&](int value) { height = value; };
        require(langFail.showKeyboard() && height == 170, "prepare language-switch failure test");
        failCreate = true;
        controller->sendLanguage();
        app.processEvents();
        app.processEvents();
        require(height == 0 && frames == 2 && destroys == 2
                && !host.findChild<QWidget *>("kobrowseNativeKeyboard"),
                "failed controller rebuild on language switch resets frame and notifies fallback");
    }
    require(controllerCreates == 3 && controllerDestroys == 3 && receiverDestroys == 3,
            "failed language switch leaves no leaked controller or receiver");

    failCreate = true;
    {
        NativeKeyboard native(&host, &editor, api, sizeof(FakeFrame), sizeof(FakeReceiver));
        native.setLogger([&diagnostics](const QString &message) { diagnostics += message + QLatin1Char('\n'); });
        require(!native.showKeyboard(), "failed controller creation falls back");
        require(diagnostics.contains("KeyboardFrame::createKeyboard -> null"),
                "null Nickel controller result is logged");
    }
    require(frames == 3 && destroys == 3 && controllerDestroys == 3,
            "failed creation cleans frame without leaking a controller");

    failCreate = false;
    receiverParentsEditor = false;
    {
        NativeKeyboard native(&host, &editor, api, sizeof(FakeFrame), sizeof(FakeReceiver));
        require(!native.showKeyboard(), "receiver with unexpected QObject owner is rejected");
    }
    receiverParentsEditor = true;
    require(frames == 4 && destroys == 4 && controllerCreates == 4
            && controllerDestroys == 4 && receiverDestroys == 4,
            "invalid receiver path destroys its frame and objects");

    {
        // Calling reset() re-entrantly inside submitted (while KeyboardController::keyPress
        // is still on the stack) must hide immediately and defer frame/controller deletion
        // until the signal unwinds, preventing use-after-free in Nickel's VirtualKeyboard.
        diagnostics.clear();
        NativeKeyboard reentrant(&host, &editor, api, sizeof(FakeFrame), sizeof(FakeReceiver));
        reentrant.setLogger([&diagnostics](const QString &message) { diagnostics += message + QLatin1Char('\n'); });
        int reentrantSubmits = 0;
        reentrant.submitted = [&]() {
            ++reentrantSubmits;
            reentrant.reset();
        };
        require(reentrant.showKeyboard(), "show native keyboard before re-entrant reset test");
        QPointer<FakeController> liveController(controller);
        controller->sendCommit();
        require(reentrantSubmits == 1 && !liveController.isNull()
                && liveController->postSignalTouches() == 1
                && frames == 5 && destroys == 4 && controllerDestroys == 4
                && diagnostics.contains("KeyboardFrame reset deferred until callback unwinds"),
                "re-entrant reset inside commit defers controller destruction until signal unwinds");
        app.processEvents();
        require(liveController.isNull() && frames == 5 && destroys == 5
                && controllerDestroys == 5 && receiverDestroys == 5
                && !host.findChild<QWidget *>("kobrowseNativeKeyboard"),
                "deferred reset destroys frame, controller, and receiver on next event-loop turn");
    }

    {
        // Multi-line QTextEdit mode: constructs QTextEdit KeyboardReceiver, enables
        // setMultiLineEntry(true) + showStandardKeys(), and forwards commitRequested()
        // ONLY (returnPressed() is a newline key in multi-line QTextEdit, not submit).
        QTextEdit multiEditor(&host);
        NativeKeyboard::Api textApi = api;
        textApi.constructTextReceiver = constructTextReceiver;
        textApi.setMultiLineEntry = setMultiLineEntry;
        textApi.showStandardKeys = showStandardKeys;

        int multiSubmits = 0;
        NativeKeyboard multiKb(&host, &multiEditor, textApi, sizeof(FakeFrame), sizeof(FakeReceiver));
        multiKb.setActionText(QString::fromUtf8("Готово"));
        multiKb.submitted = [&]() { ++multiSubmits; };
        require(multiKb.showKeyboard() && textReceivers == 1 && multiLineCalls == 1
                && lastMultiLineValue && standardKeysCalls == 1
                && actionText == QString::fromUtf8("Готово"),
                "multi-line QTextEdit keyboard configures receiver, setMultiLineEntry(true), and showStandardKeys()");
        controller->sendReturn();
        require(multiSubmits == 0, "returnPressed in multi-line QTextEdit mode inserts newline without submitting");
        controller->sendCommit();
        require(multiSubmits == 1, "commitRequested in multi-line QTextEdit mode triggers submitted");
        controller->sendLanguage();
        app.processEvents();
        app.processEvents();
        require(textReceivers == 2 && multiLineCalls == 2 && standardKeysCalls == 2,
                "language switch in multi-line mode reapplies setMultiLineEntry(true) and showStandardKeys()");
    }

    api.createController = nullptr;
    {
        NativeKeyboard native(&host, &editor, api, sizeof(FakeFrame), sizeof(FakeReceiver));
        native.setLogger([&diagnostics](const QString &message) { diagnostics += message + QLatin1Char('\n'); });
        require(!native.showKeyboard(), "missing API fails closed");
        require(diagnostics.contains("KeyboardFrame::createKeyboard"),
                "missing private keyboard symbol is identified in diagnostics");
    }
    require(frames == 6 && destroys == 6, "missing API constructs nothing");

    QTextStream(stdout) << "Native keyboard lifecycle tests passed\n";
}

#include "native_keyboard_test.moc"
