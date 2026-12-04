#ifndef KOBROWSE_BRIGHTNESS_H
#define KOBROWSE_BRIGHTNESS_H

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QPoint>
#include <QSize>
#include <QString>
#include <functional>
#include <cstddef>

// Kobrowse-owned state machine for the left-edge brightness gesture.
class BrightnessGesture {
public:
    void begin(const QPoint &point, const QSize &screen, bool enabled);
    bool move(const QPoint &point);
    int change(const QPoint &point) const;
    bool active() const;
    void cancel();
private:
    enum Phase { Idle, EdgeCandidate, Tracking, Rejected };
    QPoint origin_;
    int screenHeight_ = 1;
    Phase phase_ = Idle;
};

class BrightnessBackend {
public:
    virtual ~BrightnessBackend() {}
    virtual bool begin() = 0;
    virtual int startLevel() const = 0;
    virtual int setLevel(int percent) = 0;
    virtual bool finish(bool save) = 0;
    virtual QString errorDetail() const { return QString(); }
};

// Kobrowse's guarded adapter to private Nickel brightness APIs. These symbols
// are not a stable SDK; production use is disabled unless all required entry
// points and device/firmware prerequisites are present.
class NativeBrightness : public BrightnessBackend {
public:
    struct Api {
        const void *(*currentDevice)();
        bool (*supportsFrontLight)(const void *);
        bool (*hasAmbientSensor)(const void *);
        void (*constructFrontLight)(void *, QObject *);
        int (*currentLevel)(const void *);
        int (*maximumLevel)(const void *);
        void (*writeLevel)(const void *, int, int);
        void (*stopNativeRamp)(void *);
        void (*constructCommitter)(void *, QObject *, void *);
        void (*commitGesture)(void *);
        Api();
        bool valid() const;
    };

    explicit NativeBrightness(QObject *owner);
    // API injection and caller-sized storage are only for isolated fake-object
    // tests. Production uses runtime-resolved Nickel symbols and guarded defaults.
    NativeBrightness(QObject *owner, const Api &api, size_t lightStorageBytes,
                     size_t commitStorageBytes);
    ~NativeBrightness() override;

    static bool firmwareSupported(const QByteArray &version);
    static bool knownSensorlessProduct(const QByteArray &product);
    QString errorDetail() const override;
    void setLogger(const std::function<void(const QString &)> &logger) { logger_ = logger; }
    bool begin() override;
    int startLevel() const override;
    int setLevel(int percent) override;
    bool finish(bool save) override;

private:
    QString missingSymbols() const;
    void trace(const QString &message) const;
    bool failBegin(const QString &detail);
    static Api resolve();

    QPointer<QObject> owner_;
    QPointer<QObject> light_;
    Api api_;
    bool injected_;
    size_t lightStorageBytes_;
    size_t commitStorageBytes_;
    QString error_;
    std::function<void(const QString &)> logger_;
    int startLevel_;
    bool loggedStep_;
    int stepCount_;
};

#endif
