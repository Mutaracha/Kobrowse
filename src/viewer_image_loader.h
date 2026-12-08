#ifndef KOBROWSE_VIEWER_IMAGE_LOADER_H
#define KOBROWSE_VIEWER_IMAGE_LOADER_H

#include "atomic_file_ops.h"
#include "file_policy.h"
#include "i18n/ui_text.h"
#include <QImageReader>
#include <QPainter>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

inline bool loadViewerImage(const QString &root, const QString &trash, const QString &path,
                            QImage &outImage, QString &errorOut, bool trashPreview = false) {
    if (path.endsWith(QLatin1String(".webp"), Qt::CaseInsensitive)) {
        errorOut = KobrowseUi::unsupportedWebp();
        return false;
    }
    const QString cleanRoot = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString cleanTrash = trash.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (((!cleanTrash.isEmpty() && pathWithin(cleanPath, cleanTrash)) || trashSubtreePath(cleanRoot, cleanPath))
        && !(trashPreview && pathWithin(cleanPath, cleanTrash) && !isTrashMetadataPath(cleanTrash, cleanPath))) {
        errorOut = QCoreApplication::translate("ImageViewer", "Открытие и распаковка файлов в корзине недоступны");
        return false;
    }
    if (!safeLocalPath(cleanRoot, cleanPath)) {
        errorOut = QCoreApplication::translate("ImageViewer", "Файл недоступен для просмотра");
        return false;
    }
    const QFileInfo fi(cleanPath);
    const QByteArray encodedName = QFile::encodeName(fi.fileName());
    if (encodedName.isEmpty() || QFile::decodeName(encodedName) != fi.fileName()) {
        errorOut = QCoreApplication::translate("ImageViewer", "Недопустимое имя файла");
        return false;
    }
    const int dirFd = openLocalDirectoryFd(cleanRoot, fi.absolutePath());
    if (dirFd < 0) {
        errorOut = QCoreApplication::translate("ImageViewer", "Нет доступа к папке файла");
        return false;
    }
    const int fd = ::openat(dirFd, encodedName.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    ::close(dirFd);
    if (fd < 0) {
        errorOut = QCoreApplication::translate("ImageViewer", "Не удалось открыть файл изображения");
        return false;
    }
    struct stat st;
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        errorOut = QCoreApplication::translate("ImageViewer", "Выбранный объект не является обычным файлом");
        return false;
    }
    if (st.st_size <= 0) {
        ::close(fd);
        errorOut = QCoreApplication::translate("ImageViewer", "Файл изображения пуст");
        return false;
    }
    if (st.st_size > 64LL * 1024 * 1024) {
        ::close(fd);
        errorOut = QCoreApplication::translate("ImageViewer", "Файл изображения слишком большой (макс. 64 МБ)");
        return false;
    }

    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        errorOut = QCoreApplication::translate("ImageViewer", "Не удалось открыть файл изображения");
        return false;
    }

    const QString suffix = fi.suffix().toLower();
    QImageReader reader(&file);
    if (reader.format().isEmpty() && !suffix.isEmpty()) {
        file.seek(0);
        reader.setDevice(&file);
        reader.setFormat(suffix.toLatin1());
    }

    const QSize origSize = reader.size();
    if (origSize.isValid()) {
        if (origSize.width() <= 0 || origSize.height() <= 0
            || qint64(origSize.width()) * qint64(origSize.height()) > 64LL * 1000 * 1000) {
            file.close();
            errorOut = QCoreApplication::translate("ImageViewer", "Слишком большое разрешение изображения");
            return false;
        }

    }

    QImage decoded = reader.read();
    file.close();
    if (!decoded.isNull() && qint64(decoded.width()) * decoded.height() > 64000000) {
        errorOut = QCoreApplication::translate("ImageViewer", "Слишком большое разрешение изображения");
        return false;
    }
    if (decoded.isNull()) {
        if (!suffix.isEmpty()) {
            const QList<QByteArray> supported = QImageReader::supportedImageFormats();
            bool formatSupported = false;
            const QByteArray suffixBytes = suffix.toLatin1();
            for (int i = 0; i < supported.size(); ++i) {
                if (supported.at(i).toLower() == suffixBytes
                    || (suffixBytes == "jpg" && supported.at(i).toLower() == "jpeg")
                    || (suffixBytes == "tif" && supported.at(i).toLower() == "tiff")) {
                    formatSupported = true;
                    break;
                }
            }
            if (!formatSupported) {
                errorOut = QCoreApplication::translate("ImageViewer", "Формат изображения «.%1» не поддерживается").arg(suffix);
                return false;
            }
        }
        errorOut = QCoreApplication::translate("ImageViewer", "Не удалось загрузить изображение");
        return false;
    }

    if (decoded.hasAlphaChannel()) {
        QImage composited(decoded.size(), QImage::Format_RGB32);
        composited.fill(Qt::white);
        QPainter painter(&composited);
        painter.drawImage(0, 0, decoded);
        painter.end();
        outImage = composited;
    } else {
        outImage = decoded;
    }
    return true;
}

#endif
