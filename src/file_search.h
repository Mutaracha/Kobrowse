#ifndef KOBROWSE_FILE_SEARCH_H
#define KOBROWSE_FILE_SEARCH_H

#include "file_kind.h"
#include "file_policy.h"
#include <QRegExp>
#include <QVector>

struct FileSearchResult {
    QString path, name, relativeParent;
};

enum class SearchScope { All, Books, Text, Images, Archives, Count };

inline bool matchesSearchScope(const QString &name, SearchScope scope) {
    switch (scope) {
    case SearchScope::All: return true;
    case SearchScope::Books: return isBookFileName(name);
    case SearchScope::Text: return isTextFileName(name);
    case SearchScope::Images: return isImageFileName(name);
    case SearchScope::Archives: {
        const auto kind = fileKind(name);
        return kind == FileArchive || kind == FileTgz;
    }
    case SearchScope::Count: return false;
    }
    return false;
}

inline QVector<FileSearchResult> findLocalFiles(const QString &volumeRoot, const QString &query,
                                                SearchScope scope, bool showHidden) {
    QVector<FileSearchResult> matches;
    const QStringList tokens = query.split(QRegExp(QLatin1String("\\s+")), QString::SkipEmptyParts);
    if (tokens.isEmpty()) return matches;
    const QString root = QDir::cleanPath(QFileInfo(volumeRoot).absoluteFilePath());
    const bool booksOnly = scope == SearchScope::Books;
    const bool includeHidden = !booksOnly && showHidden;
    const int limit = 300;
    QStringList queue;
    if (QFileInfo(root).isDir() && !QFileInfo(root).isSymLink()) queue << root;
    for (int qi = 0; qi < queue.size() && matches.size() < limit; ++qi) {
        const QDir dir(queue.at(qi));
        if (!dir.isReadable()) continue;
        const QFileInfoList entries = browserEntries(dir, includeHidden);
        for (const QFileInfo &fi : entries) {
            if (fi.isSymLink() || hideRootBrowserDirectory(root, fi)) continue;
            const QString name = fi.fileName();
            if (name.endsWith(QLatin1String(".kobrowse_tmp"))) continue;
            if (!includeHidden && name.startsWith(QLatin1Char('.'))) continue;
            const QString path = QDir::cleanPath(fi.absoluteFilePath());
            if (!pathWithin(path, root) || trashSubtreePath(root, path)) continue;
            if (fi.isDir()) { queue << path; continue; }
            if (!fi.isFile() || !matchesSearchScope(name, scope)) continue;
            bool matchesAll = true;
            for (const QString &token : tokens)
                if (!name.contains(token, Qt::CaseInsensitive)) { matchesAll = false; break; }
            if (!matchesAll) continue;
            const QString parent = QDir::cleanPath(fi.absolutePath());
            const QString relative = !booksOnly && parent != root && pathWithin(parent, root)
                ? parent.mid(root.size()) : QString();
            matches.append(FileSearchResult{path, name, relative});
            if (matches.size() >= limit) break;
        }
    }
    return matches;
}

#endif
