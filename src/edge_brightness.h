#ifndef KOBROWSE_EDGE_BRIGHTNESS_H
#define KOBROWSE_EDGE_BRIGHTNESS_H

#include "brightness.h"
#include <QEvent>
#include <QWidget>

// Non-browser surfaces share gesture arbitration without a global event filter.
class EdgeBrightness {
public:
    explicit EdgeBrightness(QWidget *owner) : backend(owner) {}
    ~EdgeBrightness() { cancel(); }
    void setBackend(BrightnessBackend *value) { cancel(); activeBackend = value ? value : &backend; }

    bool touch(QEvent::Type type, const QPoint &p, int count, const QSize &size,
               bool enabled, const std::function<void(int)> &committed) {
        if (type == QEvent::TouchBegin) {
            cancel(); consumed = false;
            gesture.begin(p, size, enabled && count == 1);
        } else if (type == QEvent::TouchUpdate) {
            if (count != 1) cancel();
            else if (!consumed && gesture.move(p)) {
                tracking = activeBackend->begin();
                consumed = tracking;
                if (!tracking) gesture.cancel();
            }
            if (tracking) apply(p);
        } else if (type == QEvent::TouchEnd || type == QEvent::TouchCancel) {
            const bool handled = consumed;
            if (tracking && type == QEvent::TouchEnd && count == 1) apply(p);
            if (tracking && type == QEvent::TouchEnd) {
                tracking = false;
                if (activeBackend->finish(true) && level >= 0) committed(level);
            }
            cancel(); consumed = false;
            return handled;
        }
        return consumed;
    }
    void cancel() {
        if (tracking) activeBackend->finish(false);
        tracking = false;
        gesture.cancel();
    }
private:
    void apply(const QPoint &p) {
        level = activeBackend->setLevel(qBound(0, activeBackend->startLevel() + gesture.change(p), 100));
        if (level < 0) cancel();
    }
    NativeBrightness backend;
    BrightnessBackend *activeBackend = &backend;
    BrightnessGesture gesture;
    bool tracking = false;
    bool consumed = false;
    int level = -1;
};

#endif
