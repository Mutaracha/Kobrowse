#ifndef KOBROWSE_SCREEN_TRACE_H
#define KOBROWSE_SCREEN_TRACE_H

#include <QElapsedTimer>
#include <QPaintEvent>
#include <QWidget>
#include <cstring>

// Nickel Qt 5.2 encodes these policies as Kobo widget attributes (see
// Kobalt's nickel-qt5 refresh backend). Do not set them on the Nickel host,
// or use their numeric values on desktop Qt where the enum is different.
inline void preferPartialEink(QWidget *widget) {
#if defined(__arm__) && QT_VERSION < QT_VERSION_CHECK(5, 3, 0)
    widget->setAttribute(static_cast<Qt::WidgetAttribute>(129), false); // heuristic
    widget->setAttribute(static_cast<Qt::WidgetAttribute>(131), false); // full
    widget->setAttribute(static_cast<Qt::WidgetAttribute>(130), true);  // partial
#else
    Q_UNUSED(widget);
#endif
}

// Correlation is temporal, not proof of causation. Window families have
// separate histories so a paint does not inherit another window's action.
class ScreenTrace {
public:
    struct Stamp {
        QElapsedTimer age;
        quint64 id = 0;
        const char *label = nullptr; // fixed vocabulary, never user text
    };
    const Stamp &stamp(const char *surface) const { return actions[family(surface)]; }
    QString action(const char *type, const char *surface, const char *detail) {
        Stamp &entry = actions[family(surface)];
        entry.id = ++serial;
        entry.label = detail;
        entry.age.start();
        return QStringLiteral("%1 %2 %3 action_id=%4")
            .arg(QString::fromUtf8(type), QString::fromUtf8(surface), QString::fromUtf8(detail)).arg(entry.id);
    }
    QString fullPaint(const char *surface, const QWidget &widget, const QPaintEvent &event) const {
        if (widget.rect().isEmpty() || !QRegion(widget.rect()).subtracted(event.region()).isEmpty()) return QString();
        const Stamp &entry = stamp(surface);
        const qint64 age = entry.age.isValid() ? entry.age.elapsed() : -1;
        const QString context = age >= 0 && age <= 750
            ? QStringLiteral(" recent_action=%1 action_id=%2 age_ms=%3").arg(QString::fromUtf8(entry.label)).arg(entry.id).arg(age)
            : QStringLiteral(" recent_action=none");
        return QStringLiteral("qt-full-paint %1 whole widget%2").arg(QString::fromUtf8(surface), context);
    }
private:
    static int family(const char *surface) {
        if (!std::strncmp(surface, "search", 6) || !std::strncmp(surface, "name-input", 10)) return 1;
        if (!std::strncmp(surface, "editor", 6) || !std::strcmp(surface, "text-editor")) return 2;
        if (!std::strncmp(surface, "image", 5)) return 3;
        return 0;
    }
    Stamp actions[4];
    quint64 serial = 0;
};

#endif
