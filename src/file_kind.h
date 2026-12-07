#ifndef KOBROWSE_FILE_KIND_H
#define KOBROWSE_FILE_KIND_H
#include <QString>

enum FileKind { FileGeneric, FileBook, FileImage, FileArchive, FileTgz, FileFb2, FileEpub, FilePdf, FileText };

inline QString fileKindBaseNameLower(const QString &name) {
    int slash = name.lastIndexOf(QLatin1Char('/'));
    const int backSlash = name.lastIndexOf(QLatin1Char('\\'));
    if (backSlash > slash) slash = backSlash;
    return (slash >= 0 ? name.mid(slash + 1) : name).toLower();
}

inline bool isTextFileName(const QString &name) {
    const QString lower = fileKindBaseNameLower(name);
    const char *exts[] = { ".txt", ".log", ".md", ".json", ".ini", ".conf" };
    for (const char *ext : exts) {
        const QLatin1String suffix(ext);
        if (lower.size() > suffix.size() && lower.endsWith(suffix)) return true;
    }
    return false;
}

inline bool isImageFileName(const QString &name) {
    const QString lower = fileKindBaseNameLower(name);
    const char *exts[] = {
        ".jpg", ".jpeg", ".gif", ".png", ".bmp", ".tif", ".tiff", ".webp", ".svg"
    };
    for (const char *ext : exts) {
        const QLatin1String suffix(ext);
        if (lower.size() > suffix.size() && lower.endsWith(suffix)) return true;
    }
    return false;
}

// WebP is still an image for classification/indexing, but not for the viewer.
inline bool isViewerImageFileName(const QString &name) {
    return isImageFileName(name) && !fileKindBaseNameLower(name).endsWith(QLatin1String(".webp"));
}

inline bool hasNoFileExtension(const QString &name) {
    const QString lower = fileKindBaseNameLower(name);
    if (lower.isEmpty() || lower == QLatin1String(".") || lower == QLatin1String("..")) return false;
    const int dot = lower.lastIndexOf(QLatin1Char('.'));
    return dot <= 0 || dot == lower.size() - 1;
}

inline bool isBookFileName(const QString &name) {
    const QString lower = fileKindBaseNameLower(name);
    const char *exts[] = {
        ".kepub.epub", ".epub", ".kepub", ".pdf", ".fb2", ".fb2.zip",
        ".mobi", ".azw3", ".djvu", ".cbz", ".cbr", ".rtf", ".html", ".htm"
    };
    for (const char *ext : exts) {
        const QLatin1String suffix(ext);
        if (lower.size() > suffix.size() && lower.endsWith(suffix)) return true;
    }
    return false;
}

// Classification is visual only; it does not promise that Nickel or Kobrowse
// can open a particular file. Check compound archive names before book suffixes.
inline FileKind fileKind(const QString &name) {
    const QString lower = name.toLower();
    if (lower.endsWith(QLatin1String(".tgz"))) return FileTgz;
    const char *archives[] = { ".zip", ".rar", ".7z", ".tar", ".gz", ".cbz", ".cbr" };
    const char *books[] = { ".epub", ".kepub", ".pdf", ".mobi", ".azw3", ".djvu", ".html", ".htm", ".rtf", ".fb2" };
    for (const char *ext : archives) if (lower.endsWith(QLatin1String(ext))) return FileArchive;
    if (isImageFileName(lower)) return FileImage;
    if (isTextFileName(lower)) return FileText;
    if (lower.endsWith(QLatin1String(".fb2"))) return FileFb2;
    if (lower.endsWith(QLatin1String(".epub"))) return FileEpub;
    if (lower.endsWith(QLatin1String(".pdf"))) return FilePdf;
    for (const char *ext : books) if (lower.endsWith(QLatin1String(ext))) return FileBook;
    return FileGeneric;
}
#endif
