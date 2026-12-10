#ifndef KOBROWSE_BROWSER_CLIPBOARD_H
#define KOBROWSE_BROWSER_CLIPBOARD_H

#include "file_policy.h"
#include <QStringList>

// In-window file clipboard, independent of selection and worker lifetime.
class BrowserClipboard {
public:
    bool isEmpty() const { return m_paths.isEmpty(); }
    bool isCut() const { return m_cut; }
    const QStringList &paths() const { return m_paths; }

    void replace(const QStringList &paths, bool cut) { m_paths = paths; m_cut = cut; }
    void removeTree(const QString &root) {
        for (int i = m_paths.size() - 1; i >= 0; --i)
            if (pathWithin(m_paths.at(i), root)) m_paths.removeAt(i);
    }
    void renameTree(const QString &source, const QString &destination) {
        for (QString &path : m_paths)
            if (pathWithin(path, source)) path = destination + path.mid(source.size());
    }
    void finishPaste(const QStringList &remaining) {
        if (m_cut || !remaining.isEmpty()) m_paths = remaining;
    }

private:
    QStringList m_paths;
    bool m_cut = false;
};
#endif
