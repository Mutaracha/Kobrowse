#include "../src/brightness.h"
#include <QApplication>
#include <QTextStream>
#include <new>
#include <cstdlib>

static void require(bool ok, const char *message) {
    if (!ok) { QTextStream(stderr) << "FAIL: " << message << '\n'; std::exit(1); }
}

static int level = 40, saves = 0, cancellations = 0, writes = 0;
static int lightDestroyed = 0, committerDestroyed = 0;
static bool hasSensor = false, hasLight = true, failSet = false;

struct FakeLight : QObject {
    explicit FakeLight(QObject *parent) : QObject(parent) {}
    ~FakeLight() override { ++lightDestroyed; }
};
struct FakeCommitter : QObject {
    explicit FakeCommitter(QObject *parent) : QObject(parent) {}
    ~FakeCommitter() override { ++committerDestroyed; }
};

static const void *currentDevice() { return &level; }
static bool supportsFrontLight(const void *) { return hasLight; }
static bool hasAmbientSensor(const void *) { return hasSensor; }
static void constructFrontLight(void *storage, QObject *parent) { new (storage) FakeLight(parent); }
static int currentLevel(const void *) { return level; }
static int maximumLevel(const void *) { return 100; }
static void writeLevel(const void *, int value, int) {
    ++writes;
    if (!failSet) level = value;
}
static void stopNativeRamp(void *) { ++cancellations; }
static void constructCommitter(void *storage, QObject *parent, void *) {
    new (storage) FakeCommitter(parent);
}
static void commitGesture(void *) { ++saves; }

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const QSize screen(1000, 1000);
    BrightnessGesture gesture;

    gesture.begin(QPoint(100, 600), screen, true);
    require(!gesture.active() && !gesture.move(QPoint(101, 570)), "vertical dead zone");
    require(gesture.move(QPoint(102, 500)) && gesture.active(), "vertical gesture locks after threshold");
    require(gesture.move(QPoint(103, 490)), "active gesture stays consumed");
    require(gesture.change(QPoint(102, 500)) == 15, "upward movement has symmetric sensitivity");
    require(gesture.change(QPoint(100, 700)) == -15, "downward movement reduces brightness");
    require(gesture.change(QPoint(100, 600)) == 0, "return to origin has no change");
    gesture.cancel();
    require(!gesture.active() && !gesture.move(QPoint(100, 300)), "cancel ends gesture state");

    gesture.begin(QPoint(5, 600), screen, true);
    require(!gesture.move(QPoint(5, 568)), "32-pixel dead-zone boundary is not enough");
    require(!gesture.move(QPoint(35, 560)), "vertical movement must dominate diagonals");
    require(gesture.move(QPoint(35, 554)), "vertical movement beyond 1.5-times horizontal locks in");
    gesture.cancel();

    gesture.begin(QPoint(130, 600), screen, true);
    require(gesture.move(QPoint(130, 500)), "13 percent edge boundary is inclusive");
    gesture.begin(QPoint(131, 600), screen, true);
    require(!gesture.move(QPoint(131, 400)), "outside edge is not a candidate");
    gesture.begin(QPoint(5, 600), screen, true);
    require(!gesture.move(QPoint(60, 600)) && !gesture.move(QPoint(5, 400)),
            "horizontal intent cannot turn into a brightness gesture");
    gesture.begin(QPoint(5, 600), screen, false);
    require(!gesture.move(QPoint(5, 400)), "disabled gesture is ignored");
    gesture.begin(QPoint(0, 100), QSize(1000, 0), true);
    require(gesture.move(QPoint(0, 50)) && gesture.change(QPoint(0, 50)) == 7500,
            "zero-height screen uses a safe divisor");

    require(NativeBrightness::firmwareSupported("serial,kernel,4.38.21908,other\n"), "minimum firmware accepted");
    require(NativeBrightness::firmwareSupported("serial,kernel,4.38.99999"), "newer patch accepted");
    require(NativeBrightness::firmwareSupported("serial,kernel,4.40.1"), "newer minor accepted numerically");
    require(NativeBrightness::firmwareSupported("serial,kernel,5.0.1"), "newer major accepted");
    require(!NativeBrightness::firmwareSupported("serial,kernel,4.38.21907"), "older patch refused");
    require(!NativeBrightness::firmwareSupported("serial,kernel,4.9.99999"), "older minor refused numerically");
    require(!NativeBrightness::firmwareSupported("serial,kernel,4.38.21908extra"), "version suffix refused");
    require(!NativeBrightness::firmwareSupported("serial,kernel,4.38.-1"), "negative version refused");
    require(!NativeBrightness::firmwareSupported("serial,kernel,4.38.999999999999999999999999"), "overflow refused");
    require(!NativeBrightness::firmwareSupported("bad"), "malformed firmware refused");
    require(NativeBrightness::knownSensorlessProduct("io")
            && NativeBrightness::knownSensorlessProduct("io\n")
            && NativeBrightness::knownSensorlessProduct(" alyssum \r\n")
            && NativeBrightness::knownSensorlessProduct("alyssum"), "known sensorless products accepted");
    require(!NativeBrightness::knownSensorlessProduct("io-prototype")
            && !NativeBrightness::knownSensorlessProduct("unknown"), "unknown product strings fail closed");

    NativeBrightness::Api api;
    api.currentDevice = currentDevice;
    api.supportsFrontLight = supportsFrontLight;
    api.hasAmbientSensor = hasAmbientSensor;
    api.constructFrontLight = constructFrontLight;
    api.currentLevel = currentLevel;
    api.maximumLevel = maximumLevel;
    api.writeLevel = writeLevel;
    api.stopNativeRamp = stopNativeRamp;
    api.constructCommitter = constructCommitter;
    api.commitGesture = commitGesture;

    QObject owner;
    {
        NativeBrightness::Api missing = api;
        missing.commitGesture = nullptr;
        NativeBrightness unavailable(&owner, missing, sizeof(FakeLight), sizeof(FakeCommitter));
        require(!unavailable.begin() && unavailable.errorDetail().contains("finishGesture"),
                "missing required Nickel API disables brightness and names the symbol");
        NativeBrightness undersized(&owner, api, sizeof(QObject) - 1, sizeof(FakeCommitter));
        require(!undersized.begin() && undersized.errorDetail().contains("storage"),
                "undersized opaque object storage fails closed");

        NativeBrightness::Api noSensor = api;
        noSensor.hasAmbientSensor = nullptr;
        NativeBrightness safe(&owner, noSensor, sizeof(FakeLight), sizeof(FakeCommitter));
        const QByteArray oldProduct = qgetenv("PRODUCT");
        qputenv("PRODUCT", "unknown");
        require(!safe.begin() && safe.errorDetail().contains("sensor capability"),
                "unknown product with missing sensor query fails closed");
        qputenv("PRODUCT", "io-prototype");
        require(!safe.begin(), "lookalike product does not bypass sensor check");
        qputenv("PRODUCT", "io");
        require(safe.begin() && safe.finish(false), "known sensorless product can proceed without optional query");
        qputenv("PRODUCT", "alyssum");
        require(safe.begin() && safe.finish(false), "second known sensorless product can proceed");
        qputenv("PRODUCT", oldProduct);

        hasSensor = true;
        NativeBrightness sensorDevice(&owner, api, sizeof(FakeLight), sizeof(FakeCommitter));
        QString diagnostics;
        sensorDevice.setLogger([&diagnostics](const QString &message) { diagnostics += message + QLatin1Char('\n'); });
        require(!sensorDevice.begin(), "automatic-brightness sensor is not silently disabled");
        hasSensor = false;
        hasLight = false;
        require(!sensorDevice.begin(), "device without a frontlight is rejected");
        hasLight = true;

        require(sensorDevice.begin() && sensorDevice.startLevel() == 40, "backend reads the initial level");
        require(sensorDevice.setLevel(120) == 100 && level == 100, "write is clamped to maximum");
        require(sensorDevice.setLevel(80) == 80 && sensorDevice.setLevel(55) == 55,
                "intermediate swipe steps update brightness without per-frame log spam");
        require(sensorDevice.setLevel(-2) == 0 && level == 0, "write is clamped to minimum");
        require(diagnostics.count(QLatin1String("setLevel: cancelBrightnessChanging returned")) == 1,
                "successful swipe logs only the initial setLevel step per gesture");
        require(sensorDevice.finish(false) && level == 40 && saves == 0,
                "cancel restores initial level without persisting");
        require(diagnostics.contains("steps=4"), "finish summarizes total steps in the gesture");
        require(sensorDevice.begin() && sensorDevice.setLevel(75) == 75 && sensorDevice.finish(true),
                "changed value can request persistence");
        require(saves == 1 && committerDestroyed == 1 && level == 75,
                "save request uses a temporary Nickel committer");
        require(sensorDevice.begin() && sensorDevice.setLevel(75) == 75
                && sensorDevice.finish(true) && saves == 1, "unchanged gesture does not request persistence");

        require(sensorDevice.begin(), "start failed-write scenario");
        require(sensorDevice.setLevel(70) == 70, "first step succeeds before simulated failure");
        failSet = true;
        require(sensorDevice.setLevel(50) == -1, "write failure is reported");
        require(diagnostics.contains("status=mismatch"),
                "later write failure in the same gesture is still logged immediately");
        failSet = false;
        require(sensorDevice.finish(false) && level == 75, "cancel restores after a failed write");
        require(sensorDevice.begin() && sensorDevice.setLevel(30) == 30,
                "begin another gesture before backend destruction");
        require(diagnostics.contains("Device::getCurrentDevice -> non-null")
                && diagnostics.contains("setBrightness(100,0)=called (void)")
                && diagnostics.contains("finish(cancel): cancelBrightnessChanging returned")
                && diagnostics.contains("status=restored")
                && diagnostics.contains("BrightnessEventFilter::finishGesture returned")
                && diagnostics.contains("async persistence result unavailable"),
                "brightness diagnostics record private call results and async-save limitation");
    }
    require(level == 75 && lightDestroyed == 2 && saves == 1 && cancellations > 0 && writes > 0,
            "backend destruction restores level and releases its native object");

    QTextStream(stdout) << "Brightness gesture and mock native backend tests passed\n";
}
