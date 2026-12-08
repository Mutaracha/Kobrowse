#ifndef KOBROWSE_BROWSER_SELECTION_H
#define KOBROWSE_BROWSER_SELECTION_H

#include <QSet>
#include <QStringList>

// Explicit marks are independent of Qt's current row and of the visible page.
class BrowserSelection {
public:
    bool isEmpty() const { return m_marked.isEmpty(); }
    int size() const { return m_marked.size(); }
    bool contains(const QString &path) const { return m_marked.contains(path); }
    const QSet<QString> &paths() const { return m_marked; }
    const QStringList &ordered() const { return m_order; }
    QString singlePath() const { return size() == 1 ? *m_marked.constBegin() : QString(); }

    void clear() { m_marked.clear(); m_order.clear(); }
    void add(const QString &path) {
        if (contains(path)) return;
        m_marked.insert(path);
        m_order << path;
    }
    void remove(const QString &path) { m_marked.remove(path); m_order.removeAll(path); }
    bool toggle(const QString &path) {
        if (contains(path)) { remove(path); return false; }
        add(path);
        return true;
    }
    void keepFailed(const QSet<QString> &failed, const QStringList &attempted) {
        m_marked = failed;
        m_order.clear();
        for (const auto &path : attempted) if (failed.contains(path)) m_order << path;
    }
    QStringList withUnorderedPaths() const {
        QStringList result = m_order;
        for (const auto &path : m_marked) if (!result.contains(path)) result << path;
        return result;
    }

private:
    QSet<QString> m_marked;
    QStringList m_order;
};
#endif
