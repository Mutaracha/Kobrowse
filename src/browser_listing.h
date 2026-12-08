#ifndef KOBROWSE_BROWSER_LISTING_H
#define KOBROWSE_BROWSER_LISTING_H

#include "file_dates.h"
#include "file_policy.h"
#include "trash_view.h"
#include <QVector>

namespace BrowserListing {

struct Options {
    QString root, trash;
    bool showHidden, allowAdds, allowKobo;
    BrowserSort sort;
    bool ascending;
};

struct Row {
    QFileInfo file;
    QDateTime date;
    QString restoreOrigin;
    bool readOnly;
};

struct Listing {
    bool readable = false;
    QFileInfoList qtEntries, sortedEntries; // Raw and filtered inputs for root diagnostics.
    QVector<Row> rows;
};

inline QDateTime trashDate(const QFileInfo &entry) {
    const QDateTime deletion = legacyTrashDeletionTime(entry.fileName());
    return deletion.isValid() ? deletion : entry.lastModified();
}

inline Listing read(const QString &path, const Options &options) {
    Listing listing;
    const QDir dir(path);
    if (!dir.isReadable()) return listing;
    listing.readable = true;
    const bool trashRoot = path == options.trash;
    listing.qtEntries = browserQtEntries(dir, options.showHidden);
    listing.sortedEntries = completeBrowserEntries(dir, listing.qtEntries, options.showHidden);
    auto &entries = listing.sortedEntries;
    for (int i = entries.size() - 1; i >= 0; --i) {
        if (hideRootBrowserDirectory(options.root, entries.at(i))
            || (trashRoot && isTrashMetadataPath(options.trash, entries.at(i).absoluteFilePath())))
            entries.removeAt(i);
    }
    sortBrowserEntries(entries, options.sort, options.ascending, trashRoot ? &trashDate : nullptr);
    for (const QFileInfo &file : entries) {
        if (file.fileName().endsWith(QStringLiteral(".kobrowse_tmp"))) continue;
        const QString absolute = file.absoluteFilePath();
        listing.rows.append(Row{file, trashRoot ? trashDate(file) : file.lastModified(),
            trashRoot ? KobrowseTrashView::restoreOrigin(options.root, options.trash, absolute) : QString(),
            readOnlyLocalEntry(options.root, options.trash, absolute, options.allowAdds, options.allowKobo)});
    }
    return listing;
}

} // namespace BrowserListing
#endif
