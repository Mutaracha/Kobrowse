#ifndef KOBROWSE_PASTE_BATCH_H
#define KOBROWSE_PASTE_BATCH_H

// Пакетное копирование/перемещение без виджетов. Здесь нет ни Qt-событий, ни
// доступа к окну: пакет можно выполнять в отдельном потоке, не блокируя экран.
// Отмена проверяется только в безопасных точках: перед элементом, во время
// чтения/записи и до публикации. Уже опубликованный элемент не откатывается.

#include "file_mutations.h"
#include "operation_cancel.h"
#include <QStringList>

struct PasteRequest {
    QString root;        // корень /mnt/onboard
    QString trash;       // корзина внутри корня
    QString directory;   // папка назначения
    QStringList sources; // выбранные элементы в порядке копирования
    bool cut;
    bool allowAdds;
    bool allowKobo;
    CopyChunkHook hook; // только для тестов: замедление или инъекция отказа
    PasteRequest() : cut(false), allowAdds(false), allowKobo(false), hook(nullptr) {}
};

struct PasteOutcome {
    QString summary;    // короткий итог для нижнего колонтитула
    QString detail;     // подробный список: не выполнено и выполнено
    QStringList remaining; // при cut — что осталось в буфере
    int done;
    int alreadyHere;
    int failed;
    bool cancelled;     // остановлено по запросу пользователя
    bool stopped;       // запрос пришёл, но текущий элемент успел опубликоваться
    bool suspended;     // устройство уходило в сон во время работы
    PasteOutcome() : done(0), alreadyHere(0), failed(0), cancelled(false), stopped(false), suspended(false) {}
};

namespace PasteBatch {
inline QString sourceLabel(const QString &path) { return QFileInfo(path).fileName(); }

inline QString uniqueName(const QString &dir, const QString &name, bool isDir) {
    QString base = name, ext;
    if (!isDir) {
        const int dot = name.lastIndexOf(QLatin1Char('.'));
        if (dot > 0) { base = name.left(dot); ext = name.mid(dot); }
    }
    QString candidate = dir + QLatin1Char('/') + name;
    for (int n = 1; QFileInfo(candidate).exists() || QFileInfo(candidate).isSymLink(); ++n)
        candidate = dir + QLatin1Char('/') + base + QString::fromUtf8(" (%1)").arg(n) + ext;
    return candidate;
}
}

// Единственная точка входа пакета. Возвращает результат, даже если пакет
// остановлен: уже завершённые элементы остаются, текущий публикуется целиком.
inline PasteOutcome runPaste(const PasteRequest &request, OperationCancel *cancel) {
    PasteOutcome out;
    QStringList completed, failed;
    bool warned = false;
    const QString prefix = request.cut ? QString::fromUtf8("Перемещено")
                                       : QString::fromUtf8("Скопировано");
    for (int i = 0; i < request.sources.size(); ++i) {
        const QString source = request.sources.at(i);
        if (cancel && cancel->requested()) {
            out.cancelled = true;
            out.remaining << request.sources.mid(i);
            for (int j = i; j < request.sources.size(); ++j)
                failed << request.sources.at(j) + QString::fromUtf8(" — остановлено, не выполнялось");
            break;
        }
        QString error;
        const QFileInfo info(source);
        if (!safeLocalPath(request.root, source)
            || readOnlyLocalEntry(request.root, request.trash, source,
                                  request.allowAdds, request.allowKobo)) {
            ++out.failed;
            warned = true;
            out.remaining << source;
            failed << source + QString::fromUtf8(" — недоступный или защищённый путь: ") + info.fileName();
            continue;
        }
        const bool isDir = info.isDir();
        if (isDir && pathWithin(request.directory, source)) {
            ++out.failed;
            warned = true;
            out.remaining << source;
            failed << source + QString::fromUtf8(" — папку нельзя вставить в саму себя");
            continue;
        }
        if (request.cut && info.absolutePath() == request.directory) { ++out.alreadyHere; continue; }
        if (!request.cut && !safeCopyTree(request.root, source, cancel)) {
            if (cancel && cancel->requested()) {
                out.cancelled = true;
                out.remaining << request.sources.mid(i);
                for (int j = i; j < request.sources.size(); ++j)
                    failed << request.sources.at(j) + QString::fromUtf8(" — остановлено, не выполнялось");
                break;
            }
            ++out.failed;
            warned = true;
            out.remaining << source;
            failed << source + QString::fromUtf8(" — не удалось скопировать: ссылка или недоступный файл в ")
                      + info.fileName();
            continue;
        }
        const QString destination = PasteBatch::uniqueName(request.directory, info.fileName(), isDir);
        bool ok;
        if (request.cut) {
            // Переименование в пределах тома: исходник исчезает только вместе
            // с появлением элемента под новым именем. Отмена перед вызовом.
            if (cancel && cancel->requested()) {
                out.cancelled = true;
                out.remaining << request.sources.mid(i);
                for (int j = i; j < request.sources.size(); ++j)
                    failed << request.sources.at(j) + QString::fromUtf8(" — остановлено, не выполнялось");
                break;
            }
            ok = moveLocalEntry(request.root, source, destination, error, false,
                                request.allowAdds, request.allowKobo);
        } else {
            ok = copyStagedTree(request.root, source, destination, error, nullptr,
                                request.allowAdds, request.allowKobo, cancel, request.hook);
        }
        if (ok) {
            if (request.cut && QFileInfo(source).absolutePath() == QDir::cleanPath(QFileInfo(request.trash).absoluteFilePath())
                && !removeTrashEntryMetadata(request.root, request.trash, source))
                error = QString::fromUtf8("Элемент перемещён из корзины, но его запись о восстановлении осталась");
            ++out.done;
            completed << source + QString::fromUtf8(" → ") + destination;
            if (!error.isEmpty()) { warned = true; failed << error; }
        } else if (cancel && cancel->requested()) {
            // Запрос пришёл во время публикации. Элемент либо уже опубликован
            // целиком, либо не появился вовсе; отменой это не переименовывается.
            out.cancelled = true;
            out.stopped = true;
            if (QFileInfo(destination).exists()) {
                ++out.done;
                completed << source + QString::fromUtf8(" → ") + destination
                          + QString::fromUtf8(" (успел завершиться)");
                out.remaining << request.sources.mid(i + 1);
            } else {
                out.remaining << request.sources.mid(i);
                failed << source + QString::fromUtf8(" — остановлено, не опубликовано");
            }
            for (int j = i + 1; j < request.sources.size(); ++j)
                failed << request.sources.at(j) + QString::fromUtf8(" — остановлено, не выполнялось");
            break;
        } else {
            ++out.failed;
            out.remaining << source;
            failed << source + QString::fromUtf8(" — ") + error;
        }
    }
    ::sync();
    if (!failed.isEmpty()) {
        out.detail = QString::fromUtf8("Не выполнено или предупреждения:\n") + failed.join(QString::fromUtf8("\n"));
        if (!completed.isEmpty())
            out.detail += QString::fromUtf8("\n\nВыполнено:\n") + completed.join(QString::fromUtf8("\n"));
    }
    if (out.cancelled) {
        out.summary = QString::fromUtf8("Остановлено. %1: %2%3").arg(prefix).arg(out.done)
                          .arg(out.failed ? QString::fromUtf8("; не выполнено: %1").arg(out.remaining.size())
                                          : QString());
    } else if (!out.remaining.isEmpty()) {
        out.summary = QString::fromUtf8("Не выполнено: %1 из %2. Подробности выше")
                          .arg(out.remaining.size()).arg(out.done + out.alreadyHere + out.remaining.size());
    } else if (warned) {
        out.summary = QString::fromUtf8("Выполнено с предупреждением; подробности выше");
    } else if (out.alreadyHere) {
        out.summary = out.done
            ? QString::fromUtf8("Перемещено: %1; уже в этой папке: %2").arg(out.done).arg(out.alreadyHere)
            : QString::fromUtf8("Уже в этой папке: %1").arg(out.alreadyHere);
    } else {
        out.summary = QString::fromUtf8("%1: %2").arg(prefix).arg(out.done);
    }
    return out;
}

#endif
