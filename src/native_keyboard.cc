#include <QCoreApplication>
#include "native_keyboard.h"
#include "brightness.h" // shared minimum-firmware policy
#include <QApplication>
#include <QFile>
#include <QThread>
#include <QStringList>
#include <dlfcn.h>
#include <new>

namespace {
template <typename Function> Function nickelSymbol(const char *name) {
    return reinterpret_cast<Function>(dlsym(RTLD_DEFAULT, name));
}

NativeKeyboard::Api loadKeyboardApi() {
    NativeKeyboard::Api api;
    api.constructFrame = nickelSymbol<decltype(api.constructFrame)>(
        "_ZN13KeyboardFrameC1EP7QWidget");
    api.destroyFrame = nickelSymbol<decltype(api.destroyFrame)>(
        "_ZN13KeyboardFrameD0Ev");
    api.createController = nickelSymbol<decltype(api.createController)>(
        "_ZN13KeyboardFrame14createKeyboardE14KeyboardScriptRK7QLocale");
    api.constructReceiver = nickelSymbol<decltype(api.constructReceiver)>(
        "_ZN16KeyboardReceiverC1EP9QLineEditb");
    api.constructTextReceiver = nickelSymbol<decltype(api.constructTextReceiver)>(
        "_ZN16KeyboardReceiverC1EP9QTextEditb");
    api.setReceiver = nickelSymbol<decltype(api.setReceiver)>(
        "_ZN24SearchKeyboardController11setReceiverEP16KeyboardReceiverb");
    api.setActionText = nickelSymbol<decltype(api.setActionText)>(
        "_ZN24SearchKeyboardController9setGoTextERK7QString");
    api.setMultiLineEntry = nickelSymbol<decltype(api.setMultiLineEntry)>(
        "_ZN24SearchKeyboardController17setMultiLineEntryEb");
    api.showStandardKeys = nickelSymbol<decltype(api.showStandardKeys)>(
        "_ZN26ExtendedKeyboardController16showStandardKeysEv");
    return api;
}

bool belongsToFrame(QObject *object, QWidget *frame) {
    if (!object || !frame) return false;
    QWidget *owner = qobject_cast<QWidget *>(object->parent());
    return owner && (owner == frame || frame->isAncestorOf(owner));
}
}

NativeKeyboard::Api::Api()
    : constructFrame(nullptr), destroyFrame(nullptr), createController(nullptr),
      constructReceiver(nullptr), constructTextReceiver(nullptr),
      setReceiver(nullptr), setActionText(nullptr),
      setMultiLineEntry(nullptr), showStandardKeys(nullptr) {}

bool NativeKeyboard::Api::complete(bool multiLine) const {
    const bool common = constructFrame && destroyFrame && createController
                     && setReceiver && setActionText;
    if (!common) return false;
    return multiLine ? (constructTextReceiver && setMultiLineEntry)
                     : bool(constructReceiver);
}

QString NativeKeyboard::Api::missingSymbols(bool multiLine) const {
    QStringList missing;
    if (!constructFrame) missing << QLatin1String("KeyboardFrame constructor");
    if (!destroyFrame) missing << QLatin1String("KeyboardFrame destructor");
    if (!createController) missing << QLatin1String("KeyboardFrame::createKeyboard");
    if (multiLine) {
        if (!constructTextReceiver) missing << QLatin1String("KeyboardReceiver(QTextEdit*) constructor");
        if (!setMultiLineEntry) missing << QLatin1String("SearchKeyboardController::setMultiLineEntry");
    } else if (!constructReceiver) {
        missing << QLatin1String("KeyboardReceiver constructor");
    }
    if (!setReceiver) missing << QLatin1String("SearchKeyboardController::setReceiver");
    if (!setActionText) missing << QLatin1String("SearchKeyboardController::setGoText");
    return missing.join(QLatin1String(", "));
}

void NativeKeyboard::trace(const QString &message) const {
    if (logger_) logger_(QLatin1String("nickel-keyboard: ") + message);
}

struct NativeKeyboard::CallbackScope {
    QPointer<NativeKeyboard> self;
    explicit CallbackScope(NativeKeyboard *kb) : self(kb) {
        if (self) ++self->callbackDepth_;
    }
    ~CallbackScope() {
        if (self) --self->callbackDepth_;
    }
};

void NativeKeyboard::initTimers() {
    connect(&scriptRefresh_, &QTimer::timeout,
            this, &NativeKeyboard::refreshAfterScriptChange);
    scriptRefresh_.setSingleShot(true);
    connect(&deferredReset_, &QTimer::timeout,
            this, &NativeKeyboard::performDeferredReset);
    deferredReset_.setSingleShot(true);
}

NativeKeyboard::NativeKeyboard(QWidget *host, QLineEdit *editor)
    : QObject(host), host_(host), editor_(editor), textEditor_(), frame_(),
      controller_(), receiver_(), api_(loadKeyboardApi()),
      frameStorageBytes_(28), receiverStorageBytes_(36),
      multiLine_(false), injected_(false), ready_(false), script_(0),
      callbackDepth_(0), deferredResetPending_(false),
      actionText_(QCoreApplication::translate("NativeKeyboard", "Поиск")) {
    initTimers();
}

NativeKeyboard::NativeKeyboard(QWidget *host, QTextEdit *textEditor)
    : QObject(host), host_(host), editor_(), textEditor_(textEditor), frame_(),
      controller_(), receiver_(), api_(loadKeyboardApi()),
      frameStorageBytes_(28), receiverStorageBytes_(36),
      multiLine_(true), injected_(false), ready_(false), script_(0),
      callbackDepth_(0), deferredResetPending_(false),
      actionText_(QCoreApplication::translate("NativeKeyboard", "Готово")) {
    initTimers();
}

NativeKeyboard::NativeKeyboard(QWidget *host, QLineEdit *editor, const Api &api,
                               size_t frameStorageBytes, size_t receiverStorageBytes)
    : QObject(host), host_(host), editor_(editor), textEditor_(), frame_(),
      controller_(), receiver_(), api_(api), frameStorageBytes_(frameStorageBytes),
      receiverStorageBytes_(receiverStorageBytes), multiLine_(false),
      injected_(true), ready_(false), script_(0), callbackDepth_(0),
      deferredResetPending_(false), actionText_(QCoreApplication::translate("NativeKeyboard", "Поиск")) {
    initTimers();
}

NativeKeyboard::NativeKeyboard(QWidget *host, QTextEdit *textEditor, const Api &api,
                               size_t frameStorageBytes, size_t receiverStorageBytes)
    : QObject(host), host_(host), editor_(), textEditor_(textEditor), frame_(),
      controller_(), receiver_(), api_(api), frameStorageBytes_(frameStorageBytes),
      receiverStorageBytes_(receiverStorageBytes), multiLine_(true),
      injected_(true), ready_(false), script_(0), callbackDepth_(0),
      deferredResetPending_(false), actionText_(QCoreApplication::translate("NativeKeyboard", "Готово")) {
    initTimers();
}

NativeKeyboard::~NativeKeyboard() { resetNow(); }

QWidget *NativeKeyboard::targetWidget() const {
    return multiLine_ ? static_cast<QWidget *>(textEditor_.data())
                      : static_cast<QWidget *>(editor_.data());
}

bool NativeKeyboard::prerequisitesMet() const {
    if (!host_ || !targetWidget()) {
        trace(QLatin1String("show refused: host or target editor is unavailable"));
        return false;
    }
    if (!qApp || QThread::currentThread() != qApp->thread()) {
        trace(QLatin1String("show refused: not on the Qt GUI thread"));
        return false;
    }
    if (!api_.complete(multiLine_)) {
        trace(QLatin1String("API symbols missing: ") + api_.missingSymbols(multiLine_));
        return false;
    }
    if (frameStorageBytes_ < sizeof(QObject) || receiverStorageBytes_ < sizeof(QObject)) {
        trace(QLatin1String("show refused: opaque Nickel storage is too small"));
        return false;
    }
    if (injected_) {
        trace(QLatin1String("prerequisites passed with injected API"));
        return true;
    }
    if (sizeof(void *) != 4) {
        trace(QLatin1String("show refused: process is not 32-bit"));
        return false;
    }
    QFile versionFile(QLatin1String("/mnt/onboard/.kobo/version"));
    if (!versionFile.open(QIODevice::ReadOnly)) {
        trace(QLatin1String("show refused: firmware version file is unavailable"));
        return false;
    }
    const bool supported = NativeBrightness::firmwareSupported(versionFile.read(512));
    trace(QLatin1String("firmware minimum check -> ")
          + (supported ? QLatin1String("supported") : QLatin1String("refused")));
    return supported;
}

bool NativeKeyboard::constructHostFrame() {
    if (frame_) return true;
    if (!host_ || frameStorageBytes_ < sizeof(QObject)) {
        trace(QLatin1String("KeyboardFrame construction refused: host or storage unavailable"));
        return false;
    }

    void *storage = ::operator new(frameStorageBytes_, std::nothrow);
    if (!storage) {
        trace(QLatin1String("KeyboardFrame construction refused: allocation failed"));
        return false;
    }
    trace(QLatin1String("KeyboardFrame(QWidget*) call"));
    try {
        api_.constructFrame(storage, host_.data());
    } catch (...) {
        ::operator delete(storage);
        trace(QLatin1String("KeyboardFrame(QWidget*) threw; storage released"));
        return false;
    }

    QObject *base = static_cast<QObject *>(storage);
    QWidget *widget = qobject_cast<QWidget *>(base);
    if (!widget) {
        delete base;
        trace(QLatin1String("KeyboardFrame constructor returned a non-widget QObject"));
        return false;
    }
    if (widget->parentWidget() != host_.data()) {
        trace(QLatin1String("KeyboardFrame parent check failed; destructor call"));
        api_.destroyFrame(widget);
        return false;
    }
    widget->setObjectName(QLatin1String("kobrowseNativeKeyboard"));
    widget->setPalette(QApplication::palette());
    widget->setStyleSheet(QLatin1String("QWidget{background:white;color:black;}"));
    frame_ = widget;
    trace(QLatin1String("KeyboardFrame constructor -> QWidget with expected host parent"));
    return true;
}

bool NativeKeyboard::attachController() {
    QWidget *target = targetWidget();
    if (!frame_ || !target) {
        trace(QLatin1String("createKeyboard refused: frame or target editor unavailable"));
        return false;
    }
    if (controller_) {
        disconnect(controller_.data(), nullptr, this, nullptr);
        controller_.clear();
    }
    trace(QString::fromLatin1("KeyboardFrame::createKeyboard(script=%1) call").arg(script_));
    QObject *created = api_.createController(frame_.data(), script_, QLocale());
    trace(QString::fromLatin1("KeyboardFrame::createKeyboard -> %1")
          .arg(QString::fromLatin1(!created ? "null"
                        : belongsToFrame(created, frame_.data()) ? "controller with expected frame owner"
                                                                 : "controller with unexpected owner")));
    if (!created || !belongsToFrame(created, frame_.data())) return false;

    void *storage = ::operator new(receiverStorageBytes_, std::nothrow);
    if (!storage) {
        trace(QLatin1String("KeyboardReceiver construction refused: allocation failed"));
        return false;
    }
    trace(QLatin1String(multiLine_ ? "KeyboardReceiver(QTextEdit*, false) call"
                                   : "KeyboardReceiver(QLineEdit*, false) call"));
    try {
        if (multiLine_) api_.constructTextReceiver(storage, textEditor_.data(), false);
        else api_.constructReceiver(storage, editor_.data(), false);
    } catch (...) {
        ::operator delete(storage);
        trace(QLatin1String("KeyboardReceiver constructor threw; storage released"));
        return false;
    }
    QObject *nextReceiver = static_cast<QObject *>(storage);
    if (nextReceiver->parent() != target) {
        delete nextReceiver;
        trace(QLatin1String("KeyboardReceiver parent check failed"));
        return false;
    }
    trace(QLatin1String(multiLine_ ? "KeyboardReceiver constructor -> QObject parented to QTextEdit"
                                   : "KeyboardReceiver constructor -> QObject parented to QLineEdit"));

    QPointer<QObject> previousReceiver = receiver_;
    controller_ = created;
    receiver_ = nextReceiver;
    try {
        trace(QLatin1String("SearchKeyboardController::setReceiver(receiver, true) call"));
        api_.setReceiver(created, nextReceiver, true);
        trace(QLatin1String("SearchKeyboardController::setReceiver returned"));
        trace(QLatin1String("SearchKeyboardController::setGoText(QString) call"));
        api_.setActionText(created, actionText_);
        trace(QLatin1String("SearchKeyboardController::setGoText returned; action text omitted"));
        if (multiLine_) {
            trace(QLatin1String("SearchKeyboardController::setMultiLineEntry(true) call"));
            api_.setMultiLineEntry(created, true);
            trace(QLatin1String("SearchKeyboardController::setMultiLineEntry returned"));
            if (api_.showStandardKeys) {
                trace(QLatin1String("ExtendedKeyboardController::showStandardKeys() call"));
                api_.showStandardKeys(created);
                trace(QLatin1String("ExtendedKeyboardController::showStandardKeys returned"));
            }
        }
    } catch (...) {
        trace(QLatin1String("keyboard controller setup threw; resetting objects"));
        reset();
        if (previousReceiver) delete previousReceiver.data();
        return false;
    }

    const bool commitConnected = connect(created, SIGNAL(commitRequested()), this, SLOT(commit()));
    // In multi-line QTextEdit mode, Nickel's lineBreakKey emits returnPressed()
    // after inserting '\n'; only the Go key (commitRequested) finishes input.
    const bool returnConnected = multiLine_
        ? true
        : bool(connect(created, SIGNAL(returnPressed()), this, SLOT(commit())));
    const bool scriptConnected = connect(created, SIGNAL(languageChanged(KeyboardScript)),
                                         this, SLOT(changeScript(KeyboardScript)));
    trace(QString::fromLatin1("controller signals connected: commit=%1 return=%2 language=%3")
          .arg(commitConnected ? 1 : 0).arg(returnConnected ? 1 : 0).arg(scriptConnected ? 1 : 0));
    if (!commitConnected || !returnConnected || !scriptConnected) {
        reset();
        if (previousReceiver) delete previousReceiver.data();
        return false;
    }

    ready_ = true;
    if (previousReceiver && previousReceiver != nextReceiver)
        delete previousReceiver.data();
    trace(QLatin1String("controller setup -> ready"));
    return true;
}

void NativeKeyboard::reset() {
    if (callbackDepth_ > 0) {
        // Нельзя синхронно уничтожать KeyboardFrame/SearchKeyboardController,
        // пока сигнал контроллера (commitRequested / returnPressed) ещё выполняется
        // на стеке VirtualKeyboard::virtualKeyPress / KeyboardController::keyPress.
        ready_ = false;
        scriptRefresh_.stop();
        hideKeyboard();
        deferredResetPending_ = true;
        deferredReset_.start(0);
        trace(QLatin1String("KeyboardFrame reset deferred until callback unwinds"));
        return;
    }
    resetNow();
}

void NativeKeyboard::performDeferredReset() {
    if (!deferredResetPending_ || callbackDepth_ > 0) return;
    resetNow();
}

void NativeKeyboard::resetNow() {
    deferredResetPending_ = false;
    deferredReset_.stop();
    ready_ = false;
    scriptRefresh_.stop();
    controller_.clear();
    if (frame_) {
        QWidget *oldFrame = frame_.data();
        frame_.clear();
        trace(QLatin1String("KeyboardFrame destructor call"));
        api_.destroyFrame(oldFrame);
        trace(QLatin1String("KeyboardFrame destructor returned"));
    }
    if (receiver_) {
        QObject *oldReceiver = receiver_.data();
        receiver_.clear();
        delete oldReceiver;
        trace(QLatin1String("KeyboardReceiver released"));
    }
}

bool NativeKeyboard::showKeyboard() {
    trace(QLatin1String("show requested"));
    if (!prerequisitesMet()) {
        trace(QLatin1String("show -> refused; caller should keep fallback input"));
        return false;
    }
    if (deferredResetPending_ && callbackDepth_ == 0)
        resetNow();
    if (!ready_ || !frame_ || !controller_) {
        if (!constructHostFrame() || !attachController()) {
            trace(QLatin1String("show -> setup failed; resetting private objects"));
            reset();
            return false;
        }
    }
    place();
    QWidget *target = targetWidget();
    if (!frame_ || !target) {
        trace(QLatin1String("show -> failed after setup: frame or editor was destroyed"));
        return false;
    }
    frame_->show();
    frame_->raise();
    target->setFocus();
    trace(QString::fromLatin1("frame show -> visible=%1")
          .arg(QString::fromLatin1(frame_->isVisible() ? "yes" : "no")));
    return true;
}

void NativeKeyboard::place() {
    if (!frame_ || !host_) {
        if (heightChanged) {
            CallbackScope scope(this);
            heightChanged(0);
        }
        return;
    }
    const int height = qMax(1, frame_->sizeHint().height());
    frame_->setGeometry(0, host_->height() - height, host_->width(), height);
    if (heightChanged) {
        CallbackScope scope(this);
        heightChanged(height);
    }
}

void NativeKeyboard::hideKeyboard() {
    if (!frame_) return;
    const bool wasVisible = frame_->isVisible();
    frame_->hide();
    trace(QString::fromLatin1("KeyboardFrame hide -> visible_before=%1 visible_after=%2")
          .arg(wasVisible ? 1 : 0).arg(frame_ && frame_->isVisible() ? 1 : 0));
}

bool NativeKeyboard::owns(QWidget *widget) const {
    return frame_ && widget && (widget == frame_ || frame_->isAncestorOf(widget));
}

void NativeKeyboard::commit() {
    const bool forwarded = frame_ && frame_->isVisible() && host_ && host_->isVisible() && bool(submitted);
    trace(QString::fromLatin1(forwarded ? "commit signal -> forwarded"
                                        : "commit signal -> suppressed (hidden or no receiver)"));
    if (forwarded) {
        CallbackScope scope(this);
        submitted();
    }
}

void NativeKeyboard::changeScript(KeyboardScript script) {
    script_ = int(script);
    ready_ = false;
    trace(QString::fromLatin1("languageChanged -> script=%1; queued rebuild").arg(script_));
    scriptRefresh_.start(0);
}

void NativeKeyboard::refreshAfterScriptChange() {
    // Rebuild the controller inside the existing KeyboardFrame after the
    // languageChanged signal returns: in Nickel, KeyboardFrame::createKeyboard
    // cleans up its previous controller via AbstractController::forceCleanup,
    // avoiding unnecessary KeyboardFrame destruction on every layout switch.
    trace(QLatin1String("refreshing keyboard controller after language change"));
    if (!host_ || !host_->isVisible()) {
        trace(QLatin1String("language refresh deferred: host is hidden"));
        hideKeyboard();
        if (heightChanged) heightChanged(0);
        return;
    }
    if (!showKeyboard() && heightChanged) heightChanged(0);
}
