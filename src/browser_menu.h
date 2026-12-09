#ifndef KOBROWSE_BROWSER_MENU_H
#define KOBROWSE_BROWSER_MENU_H

#include "action_menu.h"
#include <QCoreApplication>

namespace BrowserMenu {
enum MenuAction { ActCopy, ActCut, ActDelete, ActZip, ActHome, ActRename, ActPaste, ActClose,
                      ActMkdir, ActCreateText, ActOpenAsText, ActRestore, ActRestoreHere, ActCancelRestore, ActRescanOpen, ActTrashInfo };

struct Context {
    int selectionSize = 0;
    bool trash = false, trashRoot = false, restorePicker = false;
    bool pendingRescan = false, pendingText = false, clipboard = false;
    bool writable = false, homeCandidate = false, textCandidate = false;
};

inline QList<ActionMenuEntry> entries(const Context &context, int row, int separator) {
    QList<ActionMenuEntry> entries;
    const bool selected = context.selectionSize != 0;
    const bool inTrash = context.trash;
    if (context.restorePicker) {
        entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Восстановить сюда"), ActRestoreHere, row, context.writable)
                << ActionMenuEntry(QString(), 0, separator, false)
                << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Отменить восстановление"), ActCancelRestore, row);
    } else if (context.pendingRescan) {
        entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Обновить библиотеку и открыть"), ActRescanOpen, row)
                << ActionMenuEntry(QString(), 0, separator, false)
                << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Закрыть меню"), ActClose, row);
    } else if (context.pendingText) {
        entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Открыть как текст"), ActOpenAsText, row)
                << ActionMenuEntry(QString(), 0, separator, false)
                << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Закрыть меню"), ActClose, row);
    } else if (inTrash) {
        if (selected) {
            if (context.selectionSize == 1) entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Информация"), ActTrashInfo, row);
            if (context.trashRoot)
                entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Восстановить"), ActRestore, row)
                        << ActionMenuEntry(QString(), 0, separator, false);
            entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Удалить"), ActDelete, row)
                    << ActionMenuEntry(QString(), 0, separator, false);
        }
        entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Закрыть меню"), ActClose, row);
    } else {
        if (selected && context.selectionSize == 1) {
            if (context.homeCandidate) {
                entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Сделать домашней"), ActHome, row)
                        << ActionMenuEntry(QString(), 0, separator, false);
            } else if (context.textCandidate) {
                entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Открыть как текст"), ActOpenAsText, row)
                        << ActionMenuEntry(QString(), 0, separator, false);
            }
        }
        if (context.writable)
            entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Создать папку"), ActMkdir, row)
                    << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Создать файл"), ActCreateText, row)
                    << ActionMenuEntry(QString(), 0, separator, false);
        if (selected) {
            entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Вырезать"), ActCut, row)
                    << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Копировать"), ActCopy, row);
        }
        if (context.clipboard) entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Вставить"), ActPaste, row);
        if (selected) {
            entries << ActionMenuEntry(QString(), 0, separator, false)
                    << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Архивировать"), ActZip, row)
                    << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Удалить"), ActDelete, row);
            if (context.selectionSize == 1)
                entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Переименовать"), ActRename, row);
        }
        if (!entries.isEmpty() && entries.last().enabled)
            entries << ActionMenuEntry(QString(), 0, separator, false);
        entries << ActionMenuEntry(QCoreApplication::translate("BrowserMenu", "Закрыть меню"), ActClose, row);
    }
    return entries;
}
} // namespace BrowserMenu
#endif
