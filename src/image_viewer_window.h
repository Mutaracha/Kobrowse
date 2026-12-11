#ifndef KOBROWSE_IMAGE_VIEWER_WINDOW_H
#define KOBROWSE_IMAGE_VIEWER_WINDOW_H

#include "viewer_image_loader.h"
#include "window_chrome.h"
#include "edge_brightness.h"
#include <QApplication>
#include <QHBoxLayout>
#include <QLineF>
#include <QSet>
#include <QTimer>
#include <QTouchEvent>
#include <functional>

// Presentation and host services are provided by the application coordinator.
struct ImageViewerAppearance {
    double dpi;
    int gap, listPx, listDetailPx, swipePx;
    bool showHidden;
    QString listFont;
    QFont titleFont, counterFont;
    ChromeStyleProvider chromeStyle;
};

struct ImageViewerHost {
    std::function<void(QWidget *)> release;
    std::function<bool()> checkUsb;
    std::function<void(const char *)> traceAction;
    std::function<void(QObject *, QEvent *, QWidget *, QWidget *)> tracePaint;
    std::function<void(const QString &)> log;
    std::function<void(const QString &)> returnToFile;
};

class ImageViewerWindow : public QWidget {
#ifdef KOBROWSE_SETTINGS_TEST
    friend class SettingsUiTest;
#endif
public:
    ImageViewerWindow(QWidget *parent, const QString &filePath, const QImage &image,
                      const QString &root, const QString &trash, bool trashPreview,
                      const ImageViewerAppearance &appearance, const ImageViewerHost &host)
        : QWidget(parent), m_appearance(appearance), m_host(host),
          m_path(QDir::cleanPath(QFileInfo(filePath).absoluteFilePath())),
          m_fileName(QFileInfo(filePath).fileName()),
          m_image(image), m_root(root), m_trash(trash), m_trashPreview(trashPreview) {
        collectImages();
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAutoFillBackground(true);
        setStyleSheet(QString::fromUtf8("QWidget{background-color:#FFFFFF;color:#000000;}"));

        const double uiScale = m_appearance.dpi / 300.0;
        const int textInset = qMax(14, m_appearance.gap + qRound(20 * uiScale));
        const int vPad = qMax(6, qRound(m_appearance.listPx * .22));
        const int closeSize = qMax(56, qRound(72 * uiScale));

        m_topBar = new QWidget(this);
        m_topBar->setObjectName(QString::fromUtf8("imageViewerTopBar"));
        m_topBar->setAttribute(Qt::WA_AcceptTouchEvents);
        m_topBar->setAttribute(Qt::WA_StyledBackground, true);
        m_topBar->setStyleSheet(QString::fromUtf8(
            "QWidget#imageViewerTopBar{background-color:#FFFFFF;color:#000000;border-bottom:1px solid #000000;}"));

        QHBoxLayout *topRow = new QHBoxLayout(m_topBar);
        topRow->setContentsMargins(textInset, vPad, qMax(8, m_appearance.gap), vPad);
        topRow->setSpacing(8);

        auto *caption = new QWidget(m_topBar);
        auto *captionRow = new QHBoxLayout(caption);
        captionRow->setContentsMargins(0, 0, 0, 0);
        captionRow->setSpacing(0);
        m_counterLabel = new PlainLabel(QString(), caption);
        m_counterLabel->setObjectName(QString::fromUtf8("imageViewerCounter"));
        captionRow->addWidget(m_counterLabel, 0, Qt::AlignVCenter);
        m_titleLabel = new PlainLabel(m_fileName, caption);
        m_titleLabel->setObjectName(QString::fromUtf8("imageViewerTitle"));
        QFont titleFont = m_appearance.titleFont;
        titleFont.setPixelSize(qMax(16, qRound(m_appearance.listPx * .9)));
        titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        titleFont.setWordSpacing(0);
        titleFont.setStretch(QFont::Unstretched);
        titleFont.setBold(false);
        m_titleLabel->setFont(titleFont);
        m_titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        QFont counterFont = m_appearance.counterFont;
        counterFont.setPixelSize(qMax(1, titleFont.pixelSize() - qMax(1, qRound(m_appearance.dpi / 72.0))));
        counterFont.setBold(false);
        m_counterLabel->setFont(counterFont);
        // Center the caption as one line and share a baseline across the two fonts.
        const QFontMetrics titleMetrics(titleFont), counterMetrics(counterFont);
        const int baseline = qMax(titleMetrics.ascent(), counterMetrics.ascent());
        const int lineHeight = baseline + qMax(titleMetrics.height() - titleMetrics.ascent(),
                                               counterMetrics.height() - counterMetrics.ascent());
        for (auto *label : {m_counterLabel, m_titleLabel}) {
            label->setFixedHeight(lineHeight);
            label->setTextBaseline(baseline);
        }
        captionRow->addWidget(m_titleLabel, 1, Qt::AlignVCenter);
        topRow->addWidget(caption, 1, Qt::AlignVCenter);

        const auto addRotation = [&](int degrees, Icon icon, const QString &name) {
            auto *button = new ChromeControl(icon, QString(), m_topBar, m_appearance.chromeStyle);
            button->setIconScale(1.45);
            button->setFixedSize(closeSize, closeSize);
            button->setAttribute(Qt::WA_AcceptTouchEvents);
            button->setAccessibleName(name);
            button->setStyleSheet(QString::fromUtf8("QPushButton{border:none;background:white;} QPushButton:pressed{background:black;color:white;}"));
            connect(button, &QPushButton::clicked, this, [this, degrees]() {
                m_host.traceAction("rotate");
                m_rotation = (m_rotation + degrees + 360) % 360;
                m_cachedSize = QSize();
                clampPan();
                update();
            });
            topRow->addWidget(button, 0, Qt::AlignVCenter);
            return button;
        };
        m_rotateLeft = addRotation(-90, I_ROTATE_LEFT, QCoreApplication::translate("ImageViewer", "Повернуть против часовой стрелки"));
        m_rotateRight = addRotation(90, I_ROTATE_RIGHT, QCoreApplication::translate("ImageViewer", "Повернуть по часовой стрелке"));

        m_zoomBtn = new ChromeControl(I_ACTUAL_SIZE, QString(), m_topBar, m_appearance.chromeStyle);
        m_zoomBtn->setObjectName(QString::fromUtf8("imageViewerZoom"));
        m_zoomBtn->setAttribute(Qt::WA_AcceptTouchEvents);
        m_zoomBtn->setFixedSize(closeSize, closeSize);
        m_zoomBtn->setIconScale(1.45);
        syncZoomControls();
        connect(m_zoomBtn, &QPushButton::clicked, this, [this]() {
            m_host.traceAction(isZoomed() ? "fit-image" : "actual-size");
            m_actualSize = !isZoomed();
            m_zoom = 1;
            m_pan = QPointF();
            syncZoomControls();
            update();
        });
        topRow->addWidget(m_zoomBtn, 0, Qt::AlignVCenter);

        topRow->addSpacing(qMax(8, m_appearance.gap));
        m_closeBtn = new ChromeControl(I_CLOSE, QString(), m_topBar, m_appearance.chromeStyle);
        m_closeBtn->setObjectName(QString::fromUtf8("closeImageViewer"));
        m_closeBtn->setAttribute(Qt::WA_AcceptTouchEvents);
        m_closeBtn->setAccessibleName(QCoreApplication::translate("ImageViewer", "Закрыть просмотр изображения"));
        m_closeBtn->setIconScale(1.45);
        m_closeBtn->setFixedSize(closeSize, closeSize);
        connect(m_closeBtn, &QPushButton::clicked, this, [this]() { returnToFile(); });
        topRow->addWidget(m_closeBtn, 0, Qt::AlignVCenter);

        QFont detailFont = m_appearance.listFont.isEmpty() ? font() : QFont(m_appearance.listFont);
        detailFont.setPixelSize(qMax(1, m_appearance.listDetailPx));
        m_barHeight = qMax(closeSize, 2 * QFontMetrics(detailFont).lineSpacing()) + 2 * vPad + 1;
        m_topBar->hide();
        qApp->installEventFilter(this);
    }

    ~ImageViewerWindow() override {
        qApp->removeEventFilter(this);
        m_host.release(this);
    }

    bool isTopBarVisible() const { return m_topBar && m_topBar->isVisible(); }

    void setTopBarVisible(bool visible) {
        if (!m_topBar || (!visible && isZoomed()) || m_topBar->isHidden() == !visible) return;
        m_host.traceAction(visible ? "show-title" : "hide-title");
        if (visible) {
            placeTopBar();
            m_topBar->show();
            m_topBar->raise();
        } else {
            m_topBar->hide();
        }
        update();
    }

protected:
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        placeTopBar();
    }

    void hideEvent(QHideEvent *e) override {
        m_edgeBrightness.cancel();
        m_touchActive = false;
        m_moved = false;
        m_multi = Idle;
        if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
        QWidget::hideEvent(e);
    }

    void returnToFile() {
        if (m_host.returnToFile) m_host.returnToFile(m_path);
        close();
    }

    void closeEvent(QCloseEvent *e) override {
        qApp->removeEventFilter(this);
        m_host.release(this);
        QWidget::closeEvent(e);
    }

    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        clampPan();
        m_cachedSize = QSize();
        placeTopBar();
    }

    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::white);
        if (m_image.isNull() || width() <= 0 || height() <= 0) return;
        if (!isZoomed() && (m_cachedSize != size() || m_scaledPixmap.isNull())) {
            const QSize target = (m_rotation % 180) ? QSize(height(), width()) : size();
            const QImage scaled = m_image.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            m_scaledPixmap = QPixmap::fromImage(scaled);
            m_cachedSize = size();
        }
        painter.translate(width() / 2.0, height() / 2.0);
        painter.translate(m_pan);
        painter.rotate(m_rotation);
        if (isZoomed()) {
            const QSizeF display = imageDisplaySize();
            painter.setRenderHint(QPainter::SmoothPixmapTransform, !m_actualSize);
            painter.drawImage(QRectF(-display.width()/2, -display.height()/2, display.width(), display.height()), m_image);
        } else {
            painter.drawPixmap(-m_scaledPixmap.width() / 2, -m_scaledPixmap.height() / 2, m_scaledPixmap);
        }

    }

    bool event(QEvent *e) override {
        if (handleTouch(e)) return true;
        return QWidget::event(e);
    }

    bool eventFilter(QObject *obj, QEvent *e) override {
        if (!isVisible()) return false;
        if (e->type() == QEvent::Paint) m_host.tracePaint(obj, e, this, m_topBar);
        const QEvent::Type t = e->type();
        if (t == QEvent::Show && obj->isWidgetType() && obj != this) {
            QWidget *shown = static_cast<QWidget *>(obj);
            if (!isAncestorOf(shown) && !m_usbProbePending) {
                m_usbProbePending = true;
                QTimer::singleShot(0, this, [this]() {
                    m_usbProbePending = false;
                    if (isVisible()) m_host.checkUsb();
                });
            }
        }
        if (t == QEvent::TouchBegin && m_host.checkUsb()) return false;
        if (!(t == QEvent::TouchBegin || t == QEvent::TouchUpdate
              || t == QEvent::TouchEnd || t == QEvent::TouchCancel)
            || obj == this || !obj->isWidgetType())
            return false;
        QWidget *w = static_cast<QWidget *>(obj);
        if (isAncestorOf(w)) return handleTouch(e);
        if (w == window() || w->isAncestorOf(this)) {
            const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
            if (!pts.isEmpty() && rect().contains(mapFromGlobal(pts.first().screenPos().toPoint())))
                return handleTouch(e);
        }
        return false;
    }

private:
    void collectImages() {
        const QDir dir = QFileInfo(m_path).absoluteDir();
        const auto entries = browserQtEntries(dir, m_appearance.showHidden);
        for (const QFileInfo &entry : entries) {
            if (!entry.isSymLink() && entry.isFile() && isViewerImageFileName(entry.fileName()))
                m_images.append(entry.absoluteFilePath());
        }
        if (!m_images.contains(m_path)) m_images.append(m_path);
        m_imageIndex = m_images.indexOf(m_path);
    }

    void stepImage(int direction) {
        int next = m_imageIndex + direction;
        QImage image;
        for (; next >= 0 && next < m_images.size(); next += direction) {
            if (m_unreadable.contains(m_images.at(next))) continue;
            QString error;
            if (loadViewerImage(m_root, m_trash, m_images.at(next), image, error, m_trashPreview)) break;
            m_unreadable.insert(m_images.at(next));
            m_host.log(QString::fromUtf8("image paging skipped %1: %2").arg(QFileInfo(m_images.at(next)).fileName(), error));
        }
        if (image.isNull()) return;
        m_host.traceAction(direction > 0 ? "next-image" : "previous-image");
        m_imageIndex = next;
        m_path = m_images.at(next);
        m_fileName = QFileInfo(m_path).fileName();
        m_image = image;
        m_rotation = 0; m_zoom = 1.0; m_actualSize = false; m_pan = QPointF();
        syncZoomControls();
        m_scaledPixmap = QPixmap();
        placeTopBar();
        update();
    }

    void placeTopBar() {
        if (!m_topBar) return;
        m_topBar->setGeometry(0, 0, width(), m_barHeight);
        if (m_titleLabel && m_closeBtn) {
            const int avail = qMax(80, width() - 4 * m_closeBtn->width() - m_appearance.gap * 4 - 56);
            const QFontMetrics fm(m_titleLabel->font());
            const QString prefix = QString::fromUtf8("%1 / %2  ·  ").arg(m_imageIndex + 1).arg(m_images.size());
            m_counterLabel->setText(prefix);
            m_titleLabel->setText(fm.elidedText(m_fileName, Qt::ElideMiddle,
                qMax(0, avail - QFontMetrics(m_counterLabel->font()).width(prefix))));
        }
    }

    QPushButton *buttonAt(const QPoint &p) const {
        if (!m_topBar || !m_topBar->isVisible() || !m_closeBtn) return nullptr;
        for (QPushButton *button : {static_cast<QPushButton *>(m_closeBtn), static_cast<QPushButton *>(m_zoomBtn), m_rotateLeft, m_rotateRight})
            if (button->rect().contains(button->mapFrom(this, p))) return button;
        return nullptr;
    }

    bool isZoomed() const { return m_actualSize || m_zoom > 1; }
    QSize fitImageSize() const {
        return m_image.size().scaled((m_rotation % 180) ? QSize(height(), width()) : size(), Qt::KeepAspectRatio);
    }
    QSizeF imageDisplaySize() const {
        return m_actualSize ? QSizeF(m_image.size()) : QSizeF(fitImageSize()) * m_zoom;
    }
    void syncZoomControls() {
        const bool zoomed = isZoomed();
        m_zoomBtn->setChromeIcon(zoomed ? I_FIT_IMAGE : I_ACTUAL_SIZE);
        const QString name = zoomed ? QCoreApplication::translate("ImageViewer", "Вписать изображение")
                                    : QCoreApplication::translate("ImageViewer", "Масштаб 1:1");
        if (m_zoomBtn->accessibleName() != name) m_zoomBtn->setAccessibleName(name);
        if (zoomed) setTopBarVisible(true);
    }

    void clampPan() {
        if (!isZoomed() || m_image.isNull()) { m_pan = QPointF(); return; }
        QSizeF fitted = imageDisplaySize();
        if (m_rotation % 180) fitted.transpose();
        const qreal x = qMax<qreal>(0, (fitted.width() - width()) / 2);
        const qreal y = qMax<qreal>(0, (fitted.height() - height()) / 2);
        m_pan = QPointF(qBound(-x, m_pan.x(), x), qBound(-y, m_pan.y(), y));
    }

    bool handleTouch(QEvent *e) {
        const QEvent::Type t = e->type();
        if (t != QEvent::TouchBegin && t != QEvent::TouchUpdate
            && t != QEvent::TouchEnd && t != QEvent::TouchCancel)
            return false;
        const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
        const QPoint p = pts.isEmpty() ? QPoint() : mapFromGlobal(pts.first().screenPos().toPoint());

        // Track pinch once the movement passes a threshold. Stable
        // touch IDs keep the point ordering consistent.
        if (t == QEvent::TouchBegin) { m_multi = Idle; m_startDistance = 0; }
        if ((t == QEvent::TouchBegin || t == QEvent::TouchUpdate) && pts.size() == 2) {
            auto a = pts.at(0), b = pts.at(1);
            if (a.id() > b.id()) qSwap(a, b);
            const QLineF axis(a.screenPos(), b.screenPos());
            const QPointF midpoint = mapFromGlobal(axis.pointAt(.5).toPoint()) - QPointF(width()/2.0, height()/2.0);
            if (axis.length() >= 20) {
                if (!m_startDistance) {
                    m_startDistance = axis.length();
                    m_startZoom = m_actualSize ? qreal(m_image.width()) / qMax(1, fitImageSize().width()) : m_zoom; m_startPan = m_pan; m_startMidpoint = midpoint;
                }
                const qreal ratio = axis.length() / m_startDistance;
                if (m_multi == Tracking && qAbs(ratio - 1) >= .15) {
                    m_host.traceAction("pinch");
                    m_multi = Pinch;
                }
                if (m_multi == Pinch) {
                    const qreal zoom = qBound<qreal>(1, m_startZoom * ratio, qMax<qreal>(3, m_startZoom));
                    const QPointF oldPan = m_pan;
                    m_pan = midpoint - (m_startMidpoint - m_startPan) * (zoom / m_startZoom);
                    const bool zoomChanged = m_actualSize || !qFuzzyCompare(zoom, m_zoom);
                    m_actualSize = false;
                    m_zoom = zoom;
                    if (zoomChanged) syncZoomControls();
                    clampPan();
                    if (zoomChanged || oldPan != m_pan) update();
                }
            }
            if (m_multi == Idle) m_multi = Tracking;
            m_edgeBrightness.cancel(); m_touchActive = false;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            e->accept(); return true;
        }
        if (m_multi != Idle && t != QEvent::TouchBegin) {
            if (t == QEvent::TouchEnd || t == QEvent::TouchCancel) m_multi = Idle;
            e->accept(); return true;
        }
        const bool onImage = !isTopBarVisible() || !m_topBar->geometry().contains(p);
        if (t == QEvent::TouchBegin) { m_swipeDirection = 0; m_swipeUp = false; }
        if ((t == QEvent::TouchUpdate || t == QEvent::TouchEnd) && m_touchActive && m_swipeImage && pts.size() == 1) {
            const QPoint d = p - m_pressPos;
            if (isZoomed()) {
                if (d.manhattanLength() > m_appearance.swipePx || m_moved) {
                    if (!m_moved) m_host.traceAction("pan");
                    const QPointF oldPan = m_pan;
                    m_pan = m_dragStart + d;
                    clampPan();
                    if (oldPan != m_pan) update();
                }
            } else if (!m_swipeUp && !m_swipeDirection && qAbs(d.x()) > m_appearance.swipePx && qAbs(d.x()) >= qAbs(d.y())) {
                m_swipeDirection = d.x() < 0 ? 1 : -1;
                m_edgeBrightness.cancel();
            } else if (!m_swipeDirection && d.y() < -m_appearance.swipePx && -d.y() > qAbs(d.x())) {
                m_swipeUp = true;
            }
        }
        if (m_edgeBrightness.touch(t, p, pts.size(), size(), onImage && p.x() <= width() * 0.07,
                [](int) {})) {
            m_touchActive = false;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            e->accept();
            return true;
        }
        switch (t) {
        case QEvent::TouchBegin:
            m_touchActive = pts.size() == 1;
            m_swipeImage = m_touchActive && (!isTopBarVisible() || !m_topBar->geometry().contains(p));
            if (!m_touchActive) break;
            m_pressPos = p;
            m_dragStart = m_pan;
            m_moved = false;
            m_touchBtn = buttonAt(p);
            if (m_touchBtn) m_touchBtn->setDown(true);
            break;
        case QEvent::TouchUpdate:
            if (!m_touchActive) break;
            if (pts.size() != 1) {
                m_touchActive = false;
                if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
                break;
            }
            if (!pts.isEmpty() && (p - m_pressPos).manhattanLength() > m_appearance.swipePx) {
                m_moved = true;
                if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            } else if (m_touchBtn && !m_touchBtn->rect().contains(m_touchBtn->mapFrom(this, p))) {
                m_touchBtn->setDown(false);
                m_touchBtn = nullptr;
            }
            break;
        case QEvent::TouchEnd: {
            if (!m_touchActive) break;
            m_touchActive = false;
            if (m_touchBtn) {
                QPushButton *b = m_touchBtn;
                m_touchBtn = nullptr;
                b->setDown(false);
                if (!m_moved && b->isEnabled() && b->rect().contains(b->mapFrom(this, p)))
                    b->click();
                break;
            }
            const QPoint delta = p - m_pressPos;
            if (m_swipeDirection) {
                stepImage(m_swipeDirection);
                break;
            }
            if (m_swipeUp) { returnToFile(); break; }
            if (!m_moved && !pts.isEmpty() && delta.manhattanLength() <= m_appearance.swipePx) {
                if (!isTopBarVisible() || !m_topBar->geometry().contains(p)) setTopBarVisible(!isTopBarVisible());
            }
            break;
        }
        case QEvent::TouchCancel:
            m_touchActive = false;
            m_moved = false;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            break;
        default:
            break;
        }
        e->accept();
        return true;
    }

    const ImageViewerAppearance m_appearance;
    const ImageViewerHost m_host;
    EdgeBrightness m_edgeBrightness{this};
    int m_swipeDirection = 0;
    bool m_swipeUp = false, m_actualSize = false;
    ChromeControl *m_zoomBtn = nullptr;
    QPushButton *m_rotateLeft = nullptr, *m_rotateRight = nullptr;
    enum MultiGesture { Idle, Tracking, Pinch } m_multi = Idle;
    qreal m_startDistance = 0, m_startZoom = 1;
    int m_rotation = 0;
    qreal m_zoom = 1;
    QPointF m_pan, m_dragStart, m_startPan, m_startMidpoint;
    QSet<QString> m_unreadable;
    QString m_path;
    QString m_fileName;
    QImage m_image;
    QString m_root, m_trash;
    bool m_trashPreview;
    QStringList m_images;
    int m_imageIndex = 0;
    bool m_swipeImage = false;
    bool m_usbProbePending = false;
    QPixmap m_scaledPixmap;
    QSize m_cachedSize;
    int m_barHeight = 72;
    QWidget *m_topBar = nullptr;
    PlainLabel *m_titleLabel = nullptr, *m_counterLabel = nullptr;
    ChromeControl *m_closeBtn = nullptr;
    QPoint m_pressPos;
    bool m_touchActive = false;
    bool m_moved = false;
    QPushButton *m_touchBtn = nullptr;
};

#endif
