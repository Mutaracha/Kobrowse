#ifndef KOBROWSE_BOOK_SURFACE_TRACE_H
#define KOBROWSE_BOOK_SURFACE_TRACE_H

#include <QElapsedTimer>
#include <QEvent>
#include <QSet>
#include <QWidget>
#include <functional>
#include <utility>

// Passive, bounded observer. A Show event is not evidence of a loaded chapter.
class BookSurfaceTrace : public QObject {
public:
    BookSurfaceTrace(QObject *parent, std::function<void(const QString &, qint64)> report)
        : QObject(parent), m_report(std::move(report)) { m_clock.start(); }

protected:
    bool eventFilter(QObject *target, QEvent *event) override {
        if (event->type() != QEvent::Show || m_seen.size() >= 8 || m_clock.elapsed() >= 5000) return false;
        const auto *widget = qobject_cast<QWidget *>(target);
        if (!widget) return false;
        const QString type = QString::fromLatin1(widget->metaObject()->className());
        if (!type.contains(QLatin1String("Reader"), Qt::CaseInsensitive) || m_seen.contains(type)) return false;
        m_seen.insert(type);
        m_report(type, m_clock.elapsed());
        return false;
    }

private:
    std::function<void(const QString &, qint64)> m_report;
    QElapsedTimer m_clock;
    QSet<QString> m_seen;
};

#endif
