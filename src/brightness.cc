#include "brightness.h"

#include <QApplication>
#include <QFile>
#include <QThread>
#include <QStringList>
#include <QtMath>
#include <dlfcn.h>
#include <limits>
#include <new>

namespace {
// Nickel exposes constructors, not factories or public class definitions. Keep
// deliberately generous aligned storage for its opaque QObject subclasses;
// this is still a private-ABI assumption and must be checked on the device.
const size_t kNativeObjectStorageBytes = 512;

template <typename T> T lookupNickelSymbol(const char *name) {
    return reinterpret_cast<T>(dlsym(RTLD_DEFAULT, name));
}

int roundedMagnitude(qreal value) {
    if (value >= qreal(std::numeric_limits<int>::max()))
        return std::numeric_limits<int>::max();
    return qRound(value);
}
}

void BrightnessGesture::begin(const QPoint &point, const QSize &screen, bool enabled) {
    cancel();
    origin_ = point;
    screenHeight_ = qMax(1, screen.height());
    if (enabled && point.x() >= 0 && point.x() <= screen.width() * .13)
        phase_ = EdgeCandidate;
}

bool BrightnessGesture::move(const QPoint &point) {
    if (phase_ != EdgeCandidate && phase_ != Tracking) return false;
    if (phase_ == Tracking) return true;

    const qint64 dx = qint64(point.x()) - origin_.x();
    const qint64 dy = qint64(point.y()) - origin_.y();
    const qint64 horizontal = dx < 0 ? -dx : dx;
    const qint64 vertical = dy < 0 ? -dy : dy;

    // Once horizontal intent is clear, this touch cannot turn into a brightness
    // gesture later. A vertical gesture needs both a dead-zone crossing and
    // clear vertical dominance, so ordinary page turns remain untouched.
    if (horizontal > 32 && horizontal >= vertical) {
        phase_ = Rejected;
        return false;
    }
    if (vertical > 32 && qreal(vertical) > qreal(horizontal) * 1.5) {
        phase_ = Tracking;
        return true;
    }
    return false;
}

int BrightnessGesture::change(const QPoint &point) const {
    const qint64 delta = qint64(origin_.y()) - point.y();
    const quint64 magnitude = delta < 0 ? quint64(-delta) : quint64(delta);
    const qreal points = qreal(magnitude) * 150.0 / screenHeight_;
    const int amount = roundedMagnitude(points);
    return delta < 0 ? -amount : (delta > 0 ? amount : 0);
}

bool BrightnessGesture::active() const { return phase_ == Tracking; }

void BrightnessGesture::cancel() { phase_ = Idle; }

NativeBrightness::Api::Api()
    : currentDevice(nullptr), supportsFrontLight(nullptr), hasAmbientSensor(nullptr),
      constructFrontLight(nullptr), currentLevel(nullptr), maximumLevel(nullptr),
      writeLevel(nullptr), stopNativeRamp(nullptr), constructCommitter(nullptr),
      commitGesture(nullptr) {}

bool NativeBrightness::Api::valid() const {
    return currentDevice && supportsFrontLight && constructFrontLight && currentLevel
        && maximumLevel && writeLevel && stopNativeRamp && constructCommitter && commitGesture;
}

NativeBrightness::NativeBrightness(QObject *owner)
    : owner_(owner), light_(), api_(resolve()), injected_(false),
      lightStorageBytes_(kNativeObjectStorageBytes),
      commitStorageBytes_(kNativeObjectStorageBytes), error_(), logger_(),
      startLevel_(-1), loggedStep_(false), stepCount_(0) {}

NativeBrightness::NativeBrightness(QObject *owner, const Api &api, size_t lightStorageBytes,
                                   size_t commitStorageBytes)
    : owner_(owner), light_(), api_(api), injected_(true),
      lightStorageBytes_(lightStorageBytes), commitStorageBytes_(commitStorageBytes),
      error_(), logger_(), startLevel_(-1), loggedStep_(false), stepCount_(0) {}

NativeBrightness::~NativeBrightness() {
    finish(false);
    delete light_.data();
}

bool NativeBrightness::firmwareSupported(const QByteArray &version) {
    const QList<QByteArray> fields = version.trimmed().split(',');
    if (fields.size() < 3) return false;
    const QList<QByteArray> numbers = fields.at(2).trimmed().split('.');
    if (numbers.size() != 3) return false;

    qulonglong part[3];
    for (int i = 0; i < 3; ++i) {
        const QByteArray &text = numbers.at(i);
        if (text.isEmpty()) return false;
        for (char c : text) if (c < '0' || c > '9') return false;
        bool ok = false;
        part[i] = text.toULongLong(&ok);
        if (!ok) return false;
    }
    return part[0] > 4 || (part[0] == 4
        && (part[1] > 38 || (part[1] == 38 && part[2] >= 21908)));
}

bool NativeBrightness::knownSensorlessProduct(const QByteArray &product) {
    // Fail closed for unknown and lookalike PRODUCT strings. Trim incidental
    // shell whitespace while requiring the exact Nickel model identifier.
    const QByteArray normalized = product.trimmed();
    return normalized == "io" || normalized == "alyssum";
}

QString NativeBrightness::errorDetail() const { return error_; }

void NativeBrightness::trace(const QString &message) const {
    if (logger_) logger_(QLatin1String("nickel-brightness: ") + message);
}

bool NativeBrightness::failBegin(const QString &detail) {
    error_ = detail;
    trace(QLatin1String("begin -> refused: ") + detail);
    return false;
}

bool NativeBrightness::begin() {
    if (startLevel_ >= 0) {
        trace(QString::fromLatin1("begin reused active gesture; original=%1").arg(startLevel_));
        return true;
    }
    error_.clear();
    trace(QString::fromLatin1("begin requested; api=%1; optional ambient-sensor query=%2")
          .arg(QString::fromLatin1(api_.valid() ? "complete" : "incomplete"))
          .arg(QString::fromLatin1(api_.hasAmbientSensor ? "available" : "missing")));
    if (!qApp || QThread::currentThread() != qApp->thread() || !owner_)
        return failBegin(QLatin1String("not in GUI thread or owner unavailable"));
    if (!api_.valid())
        return failBegin(QLatin1String("missing Nickel symbols: ") + missingSymbols());
    if (lightStorageBytes_ < sizeof(QObject) || commitStorageBytes_ < sizeof(QObject))
        return failBegin(QLatin1String("insufficient opaque Nickel object storage"));
    if (!injected_) {
        QFile versionFile(QLatin1String("/mnt/onboard/.kobo/version"));
        if (sizeof(void *) != 4)
            return failBegin(QLatin1String("not 32-bit Nickel"));
        if (!versionFile.open(QIODevice::ReadOnly))
            return failBegin(QLatin1String("cannot read firmware version"));
        if (!firmwareSupported(versionFile.read(512)))
            return failBegin(QLatin1String("firmware version unavailable or too old"));
        trace(QLatin1String("firmware minimum check -> supported (version value omitted)"));
    }

    trace(QLatin1String("Device::getCurrentDevice() call"));
    const void *device = api_.currentDevice();
    trace(QString::fromLatin1(device ? "Device::getCurrentDevice -> non-null"
                                    : "Device::getCurrentDevice -> null"));
    if (!device) return failBegin(QLatin1String("Nickel device unavailable"));

    trace(QLatin1String("Device::supportsLight() call"));
    const bool supportsLight = api_.supportsFrontLight(device);
    trace(QString::fromLatin1("Device::supportsLight -> %1")
          .arg(QString::fromLatin1(supportsLight ? "true" : "false")));
    if (!supportsLight) return failBegin(QLatin1String("device has no frontlight"));

    if (!api_.hasAmbientSensor
        && !knownSensorlessProduct(qgetenv("PRODUCT")))
        return failBegin(QLatin1String("sensor capability symbol missing and device is not known sensorless"));
    if (api_.hasAmbientSensor) {
        trace(QLatin1String("Device::hasAmbientLightSensor() call"));
        const bool hasSensor = api_.hasAmbientSensor(device);
        trace(QString::fromLatin1("Device::hasAmbientLightSensor -> %1")
              .arg(QString::fromLatin1(hasSensor ? "true" : "false")));
        if (hasSensor) {
            // Until automatic-brightness state can be managed safely, never let a
            // manual gesture silently switch that device out of automatic mode.
            return failBegin(QLatin1String("automatic brightness sensor unsupported"));
        }
    } else {
        trace(QLatin1String("ambient-sensor query skipped; exact sensorless-product allowlist required"));
    }

    if (!light_) {
        void *storage = ::operator new(lightStorageBytes_, std::nothrow);
        if (!storage) return failBegin(QLatin1String("cannot allocate Nickel frontlight storage"));
        trace(QLatin1String("FrontLight(QObject*) constructor call"));
        try {
            api_.constructFrontLight(storage, owner_.data());
        } catch (...) {
            ::operator delete(storage);
            return failBegin(QLatin1String("Nickel frontlight constructor failed"));
        }
        QObject *created = static_cast<QObject *>(storage);
        if (created->parent() != owner_.data()) {
            delete created;
            return failBegin(QLatin1String("Nickel frontlight ownership check failed"));
        }
        light_ = created;
        trace(QLatin1String("FrontLight constructor -> QObject with expected owner"));
    }
    if (!light_) return failBegin(QLatin1String("Nickel frontlight unavailable"));

    trace(QLatin1String("FrontLight::maxBrightness() call"));
    const int maximum = api_.maximumLevel(light_.data());
    trace(QString::fromLatin1("FrontLight::maxBrightness -> %1").arg(maximum));
    if (maximum != 100) return failBegin(QLatin1String("unexpected brightness range"));

    trace(QLatin1String("FrontLight::brightness() call"));
    const int current = api_.currentLevel(light_.data());
    trace(QString::fromLatin1("FrontLight::brightness -> %1").arg(current));
    if (current < 0 || current > 100) return failBegin(QLatin1String("invalid current brightness"));
    startLevel_ = current;
    loggedStep_ = false;
    stepCount_ = 0;
    trace(QString::fromLatin1("begin -> ready; initial level=%1").arg(startLevel_));
    return true;
}

int NativeBrightness::startLevel() const { return startLevel_; }

int NativeBrightness::setLevel(int percent) {
    if (startLevel_ < 0 || !light_ || !api_.valid()) {
        trace(QLatin1String("setLevel -> refused: no active gesture or native object"));
        return -1;
    }
    const int desired = qBound(0, percent, 100);
    api_.stopNativeRamp(light_.data());
    const int before = api_.currentLevel(light_.data());
    const bool wrote = before != desired;
    if (wrote) api_.writeLevel(light_.data(), desired, 0);
    const int actual = api_.currentLevel(light_.data());
    ++stepCount_;
    const bool ok = actual == desired;
    // Avoid synchronous onboard flash writes on every intermediate touch frame:
    // record the first step of a gesture and any mismatch, summarizing in finish().
    if (logger_ && (!ok || !loggedStep_)) {
        loggedStep_ = true;
        trace(QString::fromLatin1("setLevel: cancelBrightnessChanging returned; brightness before=%1; "
                                  "setBrightness(%2,0)=%3; brightness after=%4; status=%5")
              .arg(before).arg(desired).arg(QString::fromLatin1(wrote ? "called (void)" : "skipped"))
              .arg(actual).arg(QString::fromLatin1(ok ? "ok" : "mismatch")));
    }
    return ok ? actual : -1;
}

bool NativeBrightness::finish(bool save) {
    if (startLevel_ < 0) {
        trace(QLatin1String("finish -> no active gesture"));
        return true;
    }
    const int original = startLevel_;
    const int steps = stepCount_;
    startLevel_ = -1;
    loggedStep_ = false;
    stepCount_ = 0;
    if (!light_ || !api_.valid()) {
        trace(QLatin1String("finish -> failed: native object or API unavailable"));
        return false;
    }

    if (!save) {
        api_.stopNativeRamp(light_.data());
        const int before = api_.currentLevel(light_.data());
        const bool wrote = before != original;
        if (wrote) api_.writeLevel(light_.data(), original, 0);
        const int actual = api_.currentLevel(light_.data());
        trace(QString::fromLatin1("finish(cancel): cancelBrightnessChanging returned; brightness before=%1; "
                                  "setBrightness(%2,0)=%3; brightness after=%4; status=%5; steps=%6")
              .arg(before).arg(original).arg(QString::fromLatin1(wrote ? "called (void)" : "skipped"))
              .arg(actual).arg(QString::fromLatin1(actual == original ? "restored" : "mismatch"))
              .arg(steps));
        return actual == original;
    }

    trace(QLatin1String("finish(save): FrontLight::brightness() call"));
    const int current = api_.currentLevel(light_.data());
    trace(QString::fromLatin1("finish(save) current level -> %1; original=%2; steps=%3")
          .arg(current).arg(original).arg(steps));
    if (current == original) {
        trace(QLatin1String("finish(save) -> unchanged; Nickel commit skipped"));
        return true;
    }

    void *storage = ::operator new(commitStorageBytes_, std::nothrow);
    if (!storage) {
        error_ = QLatin1String("cannot allocate Nickel brightness commit storage");
        trace(QLatin1String("BrightnessEventFilter construction refused: allocation failed"));
        return false;
    }
    trace(QLatin1String("BrightnessEventFilter(QObject*, delegate*) constructor call"));
    try {
        api_.constructCommitter(storage, nullptr, nullptr);
    } catch (...) {
        ::operator delete(storage);
        error_ = QLatin1String("Nickel brightness commit constructor failed");
        trace(QLatin1String("BrightnessEventFilter constructor threw; storage released"));
        return false;
    }
    QObject *committer = static_cast<QObject *>(storage);
    if (committer->parent()) {
        delete committer;
        error_ = QLatin1String("Nickel brightness committer ownership check failed");
        trace(QLatin1String("BrightnessEventFilter parent check failed"));
        return false;
    }
    trace(QLatin1String("BrightnessEventFilter constructor -> QObject with no parent"));
    trace(QLatin1String("BrightnessEventFilter::finishGesture() call"));
    api_.commitGesture(committer);
    trace(QLatin1String("BrightnessEventFilter::finishGesture returned; async persistence result unavailable"));
    delete committer;
    trace(QLatin1String("BrightnessEventFilter released; finish(save) -> commit requested"));
    return true; // Nickel does not expose whether its asynchronous save completed.
}

QString NativeBrightness::missingSymbols() const {
    QStringList missing;
    if (!api_.currentDevice) missing << QLatin1String("Device::getCurrentDevice");
    if (!api_.supportsFrontLight) missing << QLatin1String("Device::supportsLight");
    if (!api_.constructFrontLight) missing << QLatin1String("FrontLight constructor");
    if (!api_.currentLevel) missing << QLatin1String("FrontLight::brightness");
    if (!api_.maximumLevel) missing << QLatin1String("FrontLight::maxBrightness");
    if (!api_.writeLevel) missing << QLatin1String("FrontLight::setBrightness");
    if (!api_.stopNativeRamp) missing << QLatin1String("FrontLight::cancelBrightnessChanging");
    if (!api_.constructCommitter) missing << QLatin1String("BrightnessEventFilter constructor");
    if (!api_.commitGesture) missing << QLatin1String("BrightnessEventFilter::finishGesture");
    return missing.join(QLatin1String(", "));
}

NativeBrightness::Api NativeBrightness::resolve() {
    Api api;
    api.currentDevice = lookupNickelSymbol<decltype(api.currentDevice)>(
        "_ZN6Device16getCurrentDeviceEv");
    api.supportsFrontLight = lookupNickelSymbol<decltype(api.supportsFrontLight)>(
        "_ZNK6Device13supportsLightEv");
    api.hasAmbientSensor = lookupNickelSymbol<decltype(api.hasAmbientSensor)>(
        "_ZNK6Device21hasAmbientLightSensorEv");
    api.constructFrontLight = lookupNickelSymbol<decltype(api.constructFrontLight)>(
        "_ZN10FrontLightC1EP7QObject");
    api.currentLevel = lookupNickelSymbol<decltype(api.currentLevel)>(
        "_ZNK10FrontLight10brightnessEv");
    api.maximumLevel = lookupNickelSymbol<decltype(api.maximumLevel)>(
        "_ZNK10FrontLight13maxBrightnessEv");
    api.writeLevel = lookupNickelSymbol<decltype(api.writeLevel)>(
        "_ZNK10FrontLight13setBrightnessEii");
    api.stopNativeRamp = lookupNickelSymbol<decltype(api.stopNativeRamp)>(
        "_ZN10FrontLight24cancelBrightnessChangingEv");
    api.constructCommitter = lookupNickelSymbol<decltype(api.constructCommitter)>(
        "_ZN21BrightnessEventFilterC1EP7QObjectP23BrightnessEventDelegate");
    api.commitGesture = lookupNickelSymbol<decltype(api.commitGesture)>(
        "_ZN21BrightnessEventFilter13finishGestureEv");
    return api;
}
