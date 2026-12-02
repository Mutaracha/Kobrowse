#include "native_keyboard.h"
#include "brightness.h" // shared minimum-firmware policy
#include <QApplication>
#include <QFile>
#include <QThread>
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
    api.setReceiver = nickelSymbol<decltype(api.setReceiver)>(
        "_ZN24SearchKeyboardController11setReceiverEP16KeyboardReceiverb");
    api.setActionText = nickelSymbol<decltype(api.setActionText)>(
        "_ZN24SearchKeyboardController9setGoTextERK7QString");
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
      constructReceiver(nullptr), setReceiver(nullptr), setActionText(nullptr) {}

bool NativeKeyboard::Api::complete() const {
    return constructFrame && destroyFrame && createController && constructReceiver
        && setReceiver && setActionText;
}

NativeKeyboard::NativeKeyboard(QWidget *host, QLineEdit *editor)
    : QObject(host), host_(host), editor_(editor), frame_(), controller_(), receiver_(),
      api_(loadKeyboardApi()), frameStorageBytes_(28), receiverStorageBytes_(36),
      injected_(false), ready_(false), script_(0), actionText_(QString::fromUtf8("Поиск")) {
    connect(&scriptRefresh_, &QTimer::timeout,
            this, &NativeKeyboard::refreshAfterScriptChange);
    scriptRefresh_.setSingleShot(true);
}

NativeKeyboard::NativeKeyboard(QWidget *host, QLineEdit *editor, const Api &api,
                               size_t frameStorageBytes, size_t receiverStorageBytes)
    : QObject(host), host_(host), editor_(editor), frame_(), controller_(), receiver_(),
      api_(api), frameStorageBytes_(frameStorageBytes),
      receiverStorageBytes_(receiverStorageBytes), injected_(true), ready_(false),
      script_(0), actionText_(QString::fromUtf8("Поиск")) {
    connect(&scriptRefresh_, &QTimer::timeout,
            this, &NativeKeyboard::refreshAfterScriptChange);
    scriptRefresh_.setSingleShot(true);
}

NativeKeyboard::~NativeKeyboard() { reset(); }

bool NativeKeyboard::prerequisitesMet() const {
    if (!host_ || !editor_ || !qApp || QThread::currentThread() != qApp->thread()
        || !api_.complete() || frameStorageBytes_ < sizeof(QObject)
        || receiverStorageBytes_ < sizeof(QObject)) return false;
    if (injected_) return true;

    QFile versionFile(QLatin1String("/mnt/onboard/.kobo/version"));
    return sizeof(void *) == 4 && versionFile.open(QIODevice::ReadOnly)
        && NativeBrightness::firmwareSupported(versionFile.read(512));
}

bool NativeKeyboard::constructHostFrame() {
    if (frame_) return true;
    if (!host_ || frameStorageBytes_ < sizeof(QObject)) return false;

    void *storage = ::operator new(frameStorageBytes_, std::nothrow);
    if (!storage) return false;
    try {
        api_.constructFrame(storage, host_.data());
    } catch (...) {
        ::operator delete(storage);
        return false;
    }

    QObject *base = static_cast<QObject *>(storage);
    QWidget *widget = qobject_cast<QWidget *>(base);
    if (!widget) {
        delete base;
        return false;
    }
    if (widget->parentWidget() != host_.data()) {
        api_.destroyFrame(widget);
        return false;
    }
    widget->setObjectName(QLatin1String("kobrowseNativeKeyboard"));
    widget->setPalette(QApplication::palette());
    widget->setStyleSheet(QLatin1String("QWidget{background:white;color:black;}"));
    frame_ = widget;
    return true;
}

bool NativeKeyboard::attachController() {
    if (!frame_ || !editor_) return false;
    QObject *created = api_.createController(frame_.data(), script_, QLocale());
    if (!created || !belongsToFrame(created, frame_.data())) return false;

    void *storage = ::operator new(receiverStorageBytes_, std::nothrow);
    if (!storage) return false;
    try {
        api_.constructReceiver(storage, editor_.data(), false);
    } catch (...) {
        ::operator delete(storage);
        return false;
    }
    QObject *nextReceiver = static_cast<QObject *>(storage);
    if (nextReceiver->parent() != editor_.data()) {
        delete nextReceiver;
        return false;
    }

    QPointer<QObject> previousReceiver = receiver_;
    controller_ = created;
    receiver_ = nextReceiver;
    try {
        api_.setReceiver(created, nextReceiver, true);
        api_.setActionText(created, actionText_);
    } catch (...) {
        reset();
        if (previousReceiver) delete previousReceiver.data();
        return false;
    }

    const bool commitConnected = connect(created, SIGNAL(commitRequested()), this, SLOT(commit()));
    const bool returnConnected = connect(created, SIGNAL(returnPressed()), this, SLOT(commit()));
    const bool scriptConnected = connect(created, SIGNAL(languageChanged(KeyboardScript)),
                                         this, SLOT(changeScript(KeyboardScript)));
    if (!commitConnected || !returnConnected || !scriptConnected) {
        reset();
        if (previousReceiver) delete previousReceiver.data();
        return false;
    }

    ready_ = true;
    if (previousReceiver && previousReceiver != nextReceiver)
        delete previousReceiver.data();
    return true;
}

void NativeKeyboard::reset() {
    ready_ = false;
    scriptRefresh_.stop();
    controller_.clear();
    if (frame_) {
        QWidget *oldFrame = frame_.data();
        frame_.clear();
        api_.destroyFrame(oldFrame);
    }
    if (receiver_) {
        QObject *oldReceiver = receiver_.data();
        receiver_.clear();
        delete oldReceiver;
    }
}

bool NativeKeyboard::showKeyboard() {
    if (!prerequisitesMet()) return false;
    if (!ready_ || !frame_ || !controller_) {
        if (!constructHostFrame() || !attachController()) {
            reset();
            return false;
        }
    }
    place();
    if (!frame_ || !editor_) return false;
    frame_->show();
    frame_->raise();
    editor_->setFocus();
    return true;
}

void NativeKeyboard::place() {
    if (!frame_ || !host_) {
        if (heightChanged) heightChanged(0);
        return;
    }
    const int height = qMax(1, frame_->sizeHint().height());
    frame_->setGeometry(0, host_->height() - height, host_->width(), height);
    if (heightChanged) heightChanged(height);
}

void NativeKeyboard::hideKeyboard() {
    if (frame_) frame_->hide();
}

bool NativeKeyboard::owns(QWidget *widget) const {
    return frame_ && widget && (widget == frame_ || frame_->isAncestorOf(widget));
}

void NativeKeyboard::commit() {
    if (frame_ && frame_->isVisible() && host_ && host_->isVisible() && submitted)
        submitted();
}

void NativeKeyboard::changeScript(KeyboardScript script) {
    script_ = int(script);
    ready_ = false;
    scriptRefresh_.start(0);
}

void NativeKeyboard::refreshAfterScriptChange() {
    // Rebuild the frame after the languageChanged signal returns. The old frame
    // owns the previous controller, which may still hold the old receiver.
    reset();
    if (!host_ || !host_->isVisible()) {
        if (heightChanged) heightChanged(0);
        return;
    }
    if (!showKeyboard() && heightChanged) heightChanged(0);
}
