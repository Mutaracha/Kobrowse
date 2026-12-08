#ifndef KOBROWSE_UI_TEXT_H
#define KOBROWSE_UI_TEXT_H

#include <QCoreApplication>

// Source catalogue (Russian fallback). Keep keys/protocol strings out of it.
namespace KobrowseUi {
inline QString confirmationCancel() {
    return QCoreApplication::translate("ConfirmationCard", "Отмена");
}
inline QString confirmationYes() {
    return QCoreApplication::translate("ConfirmationCard", "Да");
}

inline QString unsupportedFile() {
    return QCoreApplication::translate("FileOpen", "Формат файла не поддерживается");
}
inline QString extensionlessOpenHint() {
    return QCoreApplication::translate("FileOpen", "Файл без расширения: используйте «Открыть как текст» в меню файла");
}
inline QString unsupportedWebp() {
    return QCoreApplication::translate("ImageViewer", "Просмотр изображений WebP не поддерживается");
}

inline QString screenshotLabel() {
    return QCoreApplication::translate("KobrowseSettings", "Скриншоты кнопкой питания");
}
inline QString screenshotHint() {
    return QCoreApplication::translate("KobrowseSettings", "Включает штатные снимки и сохраняет их в .kobrowse_scr. При выключении кнопка питания снова работает штатно.");
}
inline QString screenshotState(bool enabled) {
    return enabled ? QCoreApplication::translate("KobrowseSettings", "включены")
                   : QCoreApplication::translate("KobrowseSettings", "выключены");
}
inline QString screenshotUnavailable() {
    return QCoreApplication::translate("KobrowseSettings", "Не удалось применить настройку скриншотов в Nickel");
}
inline QString pagePrompt() {
    return QCoreApplication::translate("KobrowsePage", "Страница (1–%1): <u>%2</u>");
}
inline QString pageGo() {
    return QCoreApplication::translate("KobrowsePage", "Перейти");
}
}
#endif
