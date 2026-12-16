#ifndef KOBROWSE_PASTE_BATCH_H
#define KOBROWSE_PASTE_BATCH_H

// Пакетное копирование/перемещение без виджетов. Здесь нет ни Qt-событий, ни
// доступа к окну: пакет можно выполнять в отдельном потоке, не блокируя экран.
// Отмена проверяется только в безопасных точках: перед элементом, во время
// чтения/записи и до публикации. Уже опубликованный элемент не откатывается.

#include <QCoreApplication>
#include "file_mutations.h"
#include "operation_cancel.h"
#include <QStringList>
#include <QSet>
#include <QMap>

struct PasteRequest {
    QString root;        // корень /mnt/onboard
    QString trash;       // корзина внутри корня
    QString directory;   // папка назначения
    QStringList sources; // выбранные элементы в порядке копирования
    QStringList destinations; // snapshot: one exact destination per source
    QSet<int> conflicts; // entries requiring a numbered destination
    QMap<int, struct stat> replacementTargets;
    bool replaceConflicts = false;
    bool cut;
    bool allowAdds;
    bool allowKobo;
    CopyChunkHook hook; // только для тестов: замедление или инъекция отказа
    PasteRequest() : cut(false), allowAdds(false), allowKobo(false), hook(nullptr) {}
};

struct PasteOutcome {
    QString summary;    // короткий итог для нижнего колонтитула
    QString detail;     // краткий список ошибок для UI (без технических путей)
    QString errorLog;   // полная техническая сводка ошибок для kobrowse_errors.log
    QStringList remaining; // failed or unprocessed sources
    int done;
    int alreadyHere;
    int failed;
    bool affectedBooks; // хотя бы один завершённый элемент затрагивает файлы книг
    bool cancelled;     // остановлено по запросу пользователя
    bool stopped;       // запрос пришёл, но текущий элемент успел опубликоваться
    bool suspended;     // устройство уходило в сон во время работы
    PasteOutcome()
        : done(0), alreadyHere(0), failed(0), affectedBooks(false),
          cancelled(false), stopped(false), suspended(false) {}
};

namespace PasteBatch {
inline QString sourceLabel(const QString &path) { return QFileInfo(path).fileName(); }
inline QString conciseError(const QString &raw) {
    const QString head = raw.section(QLatin1Char(';'), 0, 0).trimmed();
    return head.isEmpty() ? QCoreApplication::translate("Paste", "ошибка операции") : head;
}

inline QStringList planDestinations(PasteRequest &request) {
    QStringList conflicts;
    QSet<QString> reserved;
    request.destinations.clear();
    request.conflicts.clear();
    request.replacementTargets.clear();
    const QDir directory(request.directory);
    for (const QString &source : request.sources) {
        const QFileInfo info(source);
        const QString name = info.fileName();
        if (name.isEmpty() || (request.cut && info.absolutePath() == directory.absolutePath())) {
            request.destinations << QString();
            continue;
        }
        QString base = name, ext;
        const int dot = name.lastIndexOf(QLatin1Char('.'));
        if (!info.isDir() && dot > 0) { base = name.left(dot); ext = name.mid(dot); }
        QString candidate = name;
        for (int n = 1; ; ++n) {
            const QFileInfo target(directory.filePath(candidate));
            if (!reserved.contains(candidate.toCaseFolded()) && !target.exists() && !target.isSymLink()) break;
            candidate = base + QString::fromUtf8(" (%1)").arg(n) + ext;
        }
        reserved.insert(candidate.toCaseFolded());
        request.destinations << directory.filePath(candidate);
        if (candidate != name) {
            request.conflicts.insert(request.destinations.size() - 1);
            struct stat srcStat, dstStat;
            const QString original = directory.filePath(name);
            if (::lstat(QFile::encodeName(source).constData(), &srcStat) == 0 && S_ISREG(srcStat.st_mode)
                && ::lstat(QFile::encodeName(original).constData(), &dstStat) == 0 && S_ISREG(dstStat.st_mode)
                && (srcStat.st_dev != dstStat.st_dev || srcStat.st_ino != dstStat.st_ino)
                && !readOnlyLocalEntry(request.root, request.trash, original, request.allowAdds, request.allowKobo))
                request.replacementTargets.insert(request.destinations.size() - 1, dstStat);
            conflicts << QString::fromUtf8("%1 → %2").arg(name, candidate);
        }
    }
    return conflicts;
}
}

// Единственная точка входа пакета. Возвращает результат, даже если пакет
// остановлен: уже завершённые элементы остаются, текущий публикуется целиком.
inline PasteOutcome runPaste(PasteRequest request, OperationCancel *cancel) {
    if (request.destinations.size() != request.sources.size()) PasteBatch::planDestinations(request);
    PasteOutcome out;
    QStringList completedNames, uiFailed, logErrors;
    bool warned = false;
    const QString prefix = request.cut ? QCoreApplication::translate("Paste", "Перемещено")
                                       : QCoreApplication::translate("Paste", "Скопировано");
    const QString opTag = request.cut ? QString::fromUtf8("move") : QString::fromUtf8("copy");
    const QString cleanTrash = request.trash.isEmpty()
        ? QString()
        : QDir::cleanPath(QFileInfo(request.trash).absoluteFilePath());
    const QString cleanDirectory = QDir::cleanPath(QFileInfo(request.directory).absoluteFilePath());
    const bool directoryInTrash = trashSubtreePath(request.root, request.directory)
        || (!cleanTrash.isEmpty() && pathWithin(cleanDirectory, cleanTrash));
    for (int i = 0; i < request.sources.size(); ++i) {
        const QString source = request.sources.at(i);
        if (cancel && cancel->requested()) {
            out.cancelled = true;
            out.remaining << request.sources.mid(i);
            break;
        }
        QString error;
        const QFileInfo info(source);
        const QString cleanSource = QDir::cleanPath(info.absoluteFilePath());
        const bool sourceInTrash = trashSubtreePath(request.root, source)
            || (!cleanTrash.isEmpty() && pathWithin(cleanSource, cleanTrash));
        const QString name = PasteBatch::sourceLabel(source);
        if (directoryInTrash || sourceInTrash
            || !safeLocalPath(request.root, source)
            || readOnlyLocalEntry(request.root, request.trash, source,
                                  request.allowAdds, request.allowKobo)) {
            ++out.failed;
            warned = true;
            out.remaining << source;
            uiFailed << name + (directoryInTrash || sourceInTrash
                                                 ? QCoreApplication::translate("Paste", " — операция с корзиной недоступна")
                                                 : QCoreApplication::translate("Paste", " — нет доступа или защищён"));
            logErrors << QString::fromUtf8("paste %1 denied: %2 -> %3").arg(opTag, source, request.directory);
            continue;
        }
        const bool isDir = info.isDir();
        if (isDir && pathWithin(request.directory, source)) {
            ++out.failed;
            warned = true;
            out.remaining << source;
            uiFailed << name + QCoreApplication::translate("Paste", " — нельзя вставить папку в себя");
            logErrors << QString::fromUtf8("paste %1 into self: %2 -> %3").arg(opTag, source, request.directory);
            continue;
        }
        if (request.cut && info.absolutePath() == request.directory) { ++out.alreadyHere; continue; }
        if (!request.cut && !safeCopyTree(request.root, source, cancel)) {
            if (cancel && cancel->requested()) {
                out.cancelled = true;
                out.remaining << request.sources.mid(i);
                break;
            }
            ++out.failed;
            warned = true;
            out.remaining << source;
            uiFailed << name + QCoreApplication::translate("Paste", " — содержит ссылку или недоступный файл");
            logErrors << QString::fromUtf8("paste copy unsafe/unreadable tree: %1").arg(source);
            continue;
        }
        const auto approved = request.replacementTargets.constFind(i);
        const bool replace = request.replaceConflicts && approved != request.replacementTargets.constEnd();
        const QString destination = replace ? QDir(request.directory).filePath(name) : request.destinations.at(i);
        const QFileInfo target(destination);
        const QString destName = target.fileName();
        if (!replace && (target.exists() || target.isSymLink())) {
            ++out.failed;
            out.remaining << source;
            uiFailed << name + QString::fromUtf8(" — ") + atomicRenameError(EEXIST);
            logErrors << QString::fromUtf8("paste %1 conflict after preflight (%2 -> %3)").arg(opTag, source, destination);
            continue;
        }
        bool ok;
        if (replace) {
            const int result = request.cut
                ? (!writableLocalDirectory(request.root, request.directory, request.allowAdds, request.allowKobo)
                    || protectedLocalPath(request.root, destination, request.allowAdds, request.allowKobo)
                    ? EPERM : replaceRegularInRoot(request.root, source, destination, approved.value()))
                : 0;
            if (request.cut) {
                ok = result == 0;
                if (!ok) error = atomicRenameError(result, destination);
            } else {
                ok = copyStagedTree(request.root, source, destination, error, nullptr,
                                    request.allowAdds, request.allowKobo, cancel, request.hook, &approved.value());
            }
        } else if (request.cut) {
            if (cancel && cancel->requested()) {
                out.cancelled = true;
                out.remaining << request.sources.mid(i);
                break;
            }
            ok = moveLocalEntry(request.root, source, destination, error, false,
                                request.allowAdds, request.allowKobo);
        } else {
            ok = copyStagedTree(request.root, source, destination, error, nullptr,
                                request.allowAdds, request.allowKobo, cancel, request.hook);
        }
        if (ok) {
            ++out.done;
            completedNames << destName;
            if (!out.affectedBooks && pathContainsBookFiles(request.root, destination))
                out.affectedBooks = true;
            if (!error.isEmpty()) {
                warned = true;
                uiFailed << destName + QString::fromUtf8(" — ") + PasteBatch::conciseError(error);
                logErrors << QString::fromUtf8("paste %1 warning (%2 -> %3): %4").arg(opTag, source, destination, error);
            }
        } else if (cancel && cancel->requested()) {
            // Запрос пришёл во время публикации. Элемент либо уже опубликован
            // целиком, либо не появился вовсе; при отмене не засоряем UI
            // техническими предупреждениями.
            out.cancelled = true;
            out.stopped = true;
            // Only a successful publication marks an item done. A foreign
            // file may have appeared at the destination while we were copying.
            out.remaining << request.sources.mid(i);
            if (error.contains(QCoreApplication::translate("Paste", "временная папка")))
                logErrors << QString::fromUtf8("paste %1 cancel cleanup (%2): %3").arg(opTag, source, error);
            break;
        } else {
            ++out.failed;
            out.remaining << source;
            uiFailed << name + QString::fromUtf8(" — ") + PasteBatch::conciseError(error);
            logErrors << QString::fromUtf8("paste %1 failed (%2 -> %3): %4").arg(opTag, source, destination, error);
        }
    }
    ::sync();
    if (!logErrors.isEmpty()) out.errorLog = logErrors.join(QString::fromUtf8(" | "));
    if (!uiFailed.isEmpty()) {
        out.detail = QCoreApplication::translate("Paste", "Ошибки:\n") + uiFailed.join(QString::fromUtf8("\n"));
        if (!completedNames.isEmpty())
            out.detail += QCoreApplication::translate("Paste", "\nВыполнено: ") + completedNames.join(QString::fromUtf8(", "));
    }
    if (out.cancelled) {
        if (out.done == 0 && out.failed == 0) {
            out.summary = QCoreApplication::translate("Paste", "Отменено пользователем");
        } else {
            out.summary = QCoreApplication::translate("Paste", "Отменено пользователем. %1: %2%3").arg(prefix).arg(out.done)
                              .arg(out.failed ? QCoreApplication::translate("Paste", "; ошибок: %1").arg(out.failed)
                                              : QString());
        }
    } else if (!out.remaining.isEmpty()) {
        out.summary = QCoreApplication::translate("Paste", "Не выполнено: %1 из %2")
                          .arg(out.remaining.size()).arg(out.done + out.alreadyHere + out.remaining.size());
    } else if (warned) {
        out.summary = QCoreApplication::translate("Paste", "Выполнено с предупреждением");
    } else if (out.alreadyHere) {
        out.summary = out.done
            ? QCoreApplication::translate("Paste", "Перемещено: %1; уже здесь: %2").arg(out.done).arg(out.alreadyHere)
            : QCoreApplication::translate("Paste", "Уже в этой папке: %1").arg(out.alreadyHere);
    } else {
        out.summary = QString::fromUtf8("%1: %2").arg(prefix).arg(out.done);
    }
    return out;
}

#endif
