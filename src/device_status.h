#ifndef KOBROWSE_DEVICE_STATUS_H
#define KOBROWSE_DEVICE_STATUS_H
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QHBoxLayout>
#include <QPainter>
#include <QImage>
#include <QTime>
#include <QTimer>
#include <sys/statvfs.h>
#include <QGuiApplication>
#include <functional>

#ifndef KOBROWSE_BUILD_NUMBER
#define KOBROWSE_BUILD_NUMBER "local"
#endif
#ifndef KOBROWSE_BUILD_COMMIT
#define KOBROWSE_BUILD_COMMIT "unknown"
#endif

struct BatteryStatus { int percent; bool charging; };
inline BatteryStatus readBatteryStatus(const QString &directory) {
    BatteryStatus result = { -1, false };
    const QDir supplies(directory);
    const QStringList entries = supplies.entryList(QDir::Dirs | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : entries) {
        const QString path = supplies.filePath(name);
        QFile type(path + QLatin1String("/type"));
        if (!type.open(QIODevice::ReadOnly) || QString::fromLatin1(type.readAll()).trimmed().compare(QLatin1String("Battery"), Qt::CaseInsensitive)) continue;
        QFile capacity(path + QLatin1String("/capacity"));
        if (!capacity.open(QIODevice::ReadOnly)) continue;
        bool ok = false;
        const int value = QString::fromLatin1(capacity.readAll()).trimmed().toInt(&ok);
        if (!ok || value < 0 || value > 100) continue;
        result.percent = value;
        QFile status(path + QLatin1String("/status"));
        if (status.open(QIODevice::ReadOnly)) {
            const QString state = QString::fromLatin1(status.readAll()).trimmed();
            result.charging = state.compare(QLatin1String("Charging"), Qt::CaseInsensitive) == 0
                           || state.compare(QLatin1String("Full"), Qt::CaseInsensitive) == 0;
        }
        break;
    }
    return result;
}
class BatteryIcon : public QWidget {
public:
    explicit BatteryIcon(QWidget *parent = nullptr) : QWidget(parent) { setScale(1); }
    void setScale(qreal scale) { setFixedSize(qMax(1, qRound(40 * scale)), qMax(1, qRound(25 * scale))); }
    void setBattery(BatteryStatus value) {
        if (status.percent != value.percent || status.charging != value.charging) { status = value; update(); }
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.scale(width() / 32.0, height() / 20.0);
        p.translate(32, 0); p.scale(-1, 1); // Mirror the terminal and charge fill together.
        p.setPen(QPen(Qt::black, 1.5)); p.setBrush(Qt::white);
        p.drawRect(QRectF(1, 3, 26, 14)); p.fillRect(QRectF(28, 7, 3, 6), Qt::black);
        if (status.percent >= 0) p.fillRect(QRectF(3, 5, 22.0 * status.percent / 100, 10), Qt::black);
    }
private:
    BatteryStatus status = { -1, false };
};
class ScreenshotStatusIcon : public QWidget {
public:
    explicit ScreenshotStatusIcon(QWidget *parent) : QWidget(parent) {}
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        // Embedded scr.png reference; no resource file lookup on refresh.
        static const QImage icon = QImage::fromData(QByteArray::fromBase64(
            "iVBORw0KGgoAAAANSUhEUgAAAEAAAAAyCAMAAADbXS0mAAAAG1BMVEX///8oJSYiICEjICEjHyApJiciHyAnJCUzLi8qyq/bAAAA"
            "AXRSTlMAQObYZgAAAgtJREFUSMetlguWwyAIRYWH6P5XPP6DUdvMZF57mkTjLSCizn0WkXslhvArgAjk0Yt+p9SuFXDqHo5CsjB+"
            "2iUDRLMdo70J+XGExwO3rgEYGAEWgHQjQnrUsLWxAjYuhNwTOsDcL0HMLuyUBsECDsENOKHdzYI6Fc6XX1dv0icC0beW1lg7JwBV"
            "ACGrhQhD0tuuK6gCaLbgAowXO+MAGC6kpsKZAPO0XgmSlUfCBBEl3W6A20Ch6APvAdQsgE2XOfNEa9L40lNdqJ5YwJJvhuVNvCoA"
            "C4BMyO5mXFWBsQKCBcjOBok2tQbA5IEBrPGfEjXuXNjlwdGCDSAqc6sKJ4CJQX+E6oUdscz2x1oAZnlj7WntUvU7jv/ZOBGxAhQt"
            "vWseRGPpnEoUqUc4pNkE0ki9Zh++VMYw+WpTworiuLsAJYim1OoKEDRQdBfAETM42ZdRU1h1BchYzqTg5MO0bxFu08KLC2LqwWYW"
            "4r3lHIM1AbZI60Ub5gdgXY2fCaAW4PgrwEUw/sVlOYuct+BleJYvAHmwsVQbtkGHPASc9NSFT4DXFvwbgP4EkLcxkKWs/xawbK47"
            "PTxgmHjcpDgdccjU6gyAEgcqKhdO31AAks+73NvqLZNOtdXuJ+ZQoSXhpWSt9Fa7+QxzvG7Eyt2FXJpy8S7nxd4v7N13nWPwUDUG"
            "L5RqzbvjvqPw5YUfbcMWLg1ZhAkAAAAASUVORK5CYII="
        ), "PNG");
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QSize fitted = icon.size().scaled(size(), Qt::KeepAspectRatio);
        p.drawImage(QRect(QPoint((width() - fitted.width()) / 2, (height() - fitted.height()) / 2), fitted), icon);
    }
};
class DeviceStatusBar : public QWidget {
public:
    explicit DeviceStatusBar(QWidget *parent = nullptr, const QString &powerDirectory = QString::fromLatin1("/sys/class/power_supply"),
                             const QString &storageDirectory = QString::fromLatin1("/mnt/onboard"))
        : QWidget(parent), powerDirectory(powerDirectory), storageDirectory(storageDirectory) {
        setObjectName(QLatin1String("kobrowseDeviceStatus"));
        QHBoxLayout *row = new QHBoxLayout(this); row->setContentsMargins(0, 0, 0, 0);
        m_clock = new QLabel(this); m_clock->setObjectName(QLatin1String("statusClock")); row->addWidget(m_clock);
        m_screenshot = new ScreenshotStatusIcon(this);
        m_screenshot->setObjectName(QLatin1String("statusScreenshotIcon"));
        m_screenshot->setFixedSize(24, 20);
        m_screenshotBox = new QWidget(this);
        auto *screenshotRow = new QHBoxLayout(m_screenshotBox);
        screenshotRow->setContentsMargins(6, 0, 0, 0);
        screenshotRow->addWidget(m_screenshot);
        row->addWidget(m_screenshotBox); row->addStretch(1);
        m_build = new QLabel(QString::fromLatin1("#%1 %2").arg(QLatin1String(KOBROWSE_BUILD_NUMBER), QLatin1String(KOBROWSE_BUILD_COMMIT)), this);
        m_build->setObjectName(QLatin1String("statusBuild")); row->addWidget(m_build);
        m_free = new QLabel(this); m_free->setObjectName(QLatin1String("statusFree")); row->addWidget(m_free); row->addStretch(1);
        m_battery = new QLabel(this); m_battery->setObjectName(QLatin1String("statusBattery")); row->addWidget(m_battery);
        m_icon = new BatteryIcon(this); m_icon->setObjectName(QLatin1String("statusBatteryIcon")); row->addWidget(m_icon);
        connect(&timer, &QTimer::timeout, this, [this]() { refresh(); });
        if (QGuiApplication *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
            connect(app, &QGuiApplication::applicationStateChanged, this,
                    [this](Qt::ApplicationState state) { if (state == Qt::ApplicationActive) refresh(); });
        timer.start(60000); refresh();
        brightnessTimer.setSingleShot(true);
        connect(&brightnessTimer, &QTimer::timeout, this, [this]() { clearBrightness(); });
    }
    void setScreenshotProvider(const std::function<bool()> &provider) {
        screenshotEnabled = provider;
        refreshScreenshot();
    }
    void refreshScreenshot() {
        const bool visible = screenshotEnabled && screenshotEnabled();
        if (m_screenshotBox->isHidden() == visible) m_screenshotBox->setVisible(visible);
        if (m_screenshot->isHidden() == visible) m_screenshot->setVisible(visible);
    }
    void showBrightness(int percent) {
        brightnessTimer.stop(); brightnessActive = true; brightnessPercent = percent;
        updateCenter();
    }
    void setSelectionCount(int count) {
        count = qMax(0, count);
        if (selectionCount == count) return;
        selectionCount = count; updateCenter();
    }
    void setStatusText(const QString &text) {
        if (statusOverride == text) return;
        statusOverride = text;
        updateCenter();
    }
    QString statusText() const { return statusOverride; }
    void hideBrightnessSoon() { brightnessTimer.start(1500); }
    void clearBrightness() {
        brightnessTimer.stop(); brightnessActive = false;
        updateCenter();
    }
    void setStatusFont(const QFont &font) {
        setFont(font);
        // Nickel may supply a QLabel font via its application stylesheet.
        // Set both the actual font and a local rule on each label.
        QString family = font.family(); family.remove(QLatin1Char('"')); family.remove(QLatin1Char('\\'));
        const QString style = QString::fromLatin1("font-family: \"%1\"; font-size: %2px; font-weight: normal;")
            .arg(family).arg(font.pixelSize());
        m_clock->setFont(font); m_clock->setStyleSheet(style);
        m_build->setFont(font); m_build->setStyleSheet(style);
        m_free->setFont(font); m_free->setStyleSheet(style);
        m_battery->setFont(font); m_battery->setStyleSheet(style);
    }
    void setScale(qreal scale) {
        m_icon->setScale(scale);
        m_screenshotBox->layout()->setContentsMargins(qRound(6 * scale), 0, 0, 0);
        m_screenshot->setFixedSize(qMax(1, qRound(24 * scale)), qMax(1, qRound(20 * scale)));
        layout()->setSpacing(qMax(2, qRound(5 * scale)));
        // The outer window already supplies one unit of margin.
        layout()->setContentsMargins(qRound(32 * scale), 0, qRound(32 * scale), qMax(2, qRound(3 * scale)));
    }
    void refresh() {
        refreshScreenshot();
        const QString now = QTime::currentTime().toString(QLatin1String("H:mm"));
        if (m_clock->text() != now) m_clock->setText(now);
        const BatteryStatus battery = readBatteryStatus(powerDirectory);
        const QString text = battery.percent < 0 ? QString::fromLatin1("--%")
            : QString::number(battery.percent) + QLatin1String("%") + (battery.charging ? QLatin1String(" +") : QLatin1String(""));
        if (m_battery->text() != text) m_battery->setText(text);
        m_icon->setBattery(battery);
        struct statvfs fs;
        QString freeText = QString::fromUtf8("Своб.: --");
        if (::statvfs(QFile::encodeName(storageDirectory).constData(), &fs) == 0) {
            const double bytes = double(fs.f_bavail) * double(fs.f_frsize ? fs.f_frsize : fs.f_bsize);
            freeText = bytes >= 1024.0 * 1024 * 1024
                ? QString::fromUtf8("Своб.: %1 ГБ").arg(bytes / (1024.0 * 1024 * 1024), 0, 'f', 1)
                : QString::fromUtf8("Своб.: %1 МБ").arg(bytes / (1024.0 * 1024), 0, 'f', 0);
        }
        if (m_free->text() != freeText) m_free->setText(freeText);
    }
protected:
    void paintEvent(QPaintEvent *event) override {
        QWidget::paintEvent(event);
        QPainter painter(this);
        painter.fillRect(0, height() - qMax(1, layout()->contentsMargins().bottom() - 1),
                         width(), qMax(1, layout()->contentsMargins().bottom() - 1), QColor(150, 150, 150));
    }
private:
    void updateCenter() {
        const QString text = brightnessActive ? QString::fromUtf8("Яркость: %1%").arg(brightnessPercent)
            : selectionCount ? QString::fromUtf8("Выделено: %1").arg(selectionCount)
            : !statusOverride.isEmpty() ? statusOverride
            : QString::fromLatin1("#%1 %2").arg(QLatin1String(KOBROWSE_BUILD_NUMBER), QLatin1String(KOBROWSE_BUILD_COMMIT));
        if (m_build->text() != text) m_build->setText(text);
        m_free->setVisible(selectionCount == 0 && statusOverride.isEmpty());
    }
    int selectionCount = 0, brightnessPercent = 0;
    bool brightnessActive = false;
    QString statusOverride;
    QString powerDirectory, storageDirectory;
    QWidget *m_screenshotBox = nullptr;
    ScreenshotStatusIcon *m_screenshot = nullptr;
    std::function<bool()> screenshotEnabled;
    QLabel *m_clock = nullptr, *m_build = nullptr, *m_free = nullptr, *m_battery = nullptr;
    BatteryIcon *m_icon = nullptr;
    QTimer timer, brightnessTimer;
};
#endif
