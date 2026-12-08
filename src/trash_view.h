#ifndef KOBROWSE_TRASH_VIEW_H
#define KOBROWSE_TRASH_VIEW_H

#include "file_kind.h"
#include "trash_metadata.h"

namespace KobrowseTrashView {

enum PreviewKind { NoPreview, TextPreview, ImagePreview };

inline PreviewKind previewKind(const QString &trash, const QString &path) {
    if (trash.isEmpty() || !pathWithin(path, trash) || isTrashMetadataPath(trash, path)) return NoPreview;
    if (isTextFileName(path)) return TextPreview;
    if (isImageFileName(path)) return ImagePreview;
    return NoPreview;
}

inline QString restoreOrigin(const QString &root, const QString &trash, const QString &path) {
    TrashEntryMetadata metadata;
    bool found = false;
    QString error;
    if (!loadTrashEntryMetadata(root, trash, path, metadata, found, error) || !found) return QString();
    return metadata.originalPath;
}

} // namespace KobrowseTrashView
#endif
