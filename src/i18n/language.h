#ifndef KOBROWSE_LANGUAGE_H
#define KOBROWSE_LANGUAGE_H

#include "../file_policy.h"
#include <QCoreApplication>
#include <QFile>
#include <QTranslator>

namespace KobrowseUi {
// Separate, opt-in preference. Do not change the application's or Nickel's locale.
inline bool installEnglish(const QString &root, QCoreApplication &app) {
    const QString dir = root + QStringLiteral("/.adds/kobrowse");
    const QString preference = dir + QStringLiteral("/ui-language");
    const QString catalogue = dir + QStringLiteral("/kobrowse_en.qm");
    if (!safeLocalPath(root, preference) || !QFileInfo(preference).isFile()) return false;
    QByteArray language;
    {
        QFile file(preference);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 16) return false;
        language = file.read(16).trimmed();
    }
    if (language != "en" || !safeLocalPath(root, catalogue) || !QFileInfo(catalogue).isFile()) return false;
    auto *translator = new QTranslator(&app);
    if (translator->load(catalogue) && app.installTranslator(translator)) return true;
    delete translator;
    return false;
}
} // namespace KobrowseUi
#endif
