#ifndef KOBROWSE_LANGUAGE_H
#define KOBROWSE_LANGUAGE_H

#include "../file_policy.h"
#include <QCoreApplication>
#include <QSettings>
#include <QPointer>
#include <QTranslator>

namespace KobrowseUi {
inline QString languageMode(const QString &value) {
    const QString mode = value.trimmed().toLower();
    return mode == QLatin1String("ru") || mode == QLatin1String("en") ? mode : QStringLiteral("auto");
}

inline QString nickelLocale(const QString &root) {
    const QString path = root + QStringLiteral("/.kobo/Kobo/Kobo eReader.conf");
    if (!safeLocalPath(root, path) || !QFileInfo(path).isFile()) return QString();
    const QSettings preferences(path, QSettings::IniFormat);
    return preferences.value(QStringLiteral("ApplicationPreferences/CurrentLocale")).toString().trimmed();
}

inline bool wantsEnglish(const QString &root, const QString &value) {
    const QString mode = languageMode(value);
    if (mode != QLatin1String("auto")) return mode == QLatin1String("en");
    const QString locale = nickelLocale(root).toLower();
    return locale != QLatin1String("ru") && locale != QLatin1String("ru_ru") && locale != QLatin1String("ru-ru");
}

class LanguageSession {
public:
    // Called between windows, never while a Kobrowse UI is still visible.
    bool refresh(const QString &root, const QString &mode, QCoreApplication &app) {
        if (!wantsEnglish(root, mode)) {
            if (m_english) {
                app.removeTranslator(m_english.data());
                delete m_english.data();
            }
            return false;
        }
        if (m_english) return true;
        const QString catalogue = root + QStringLiteral("/.adds/kobrowse/i18n/kobrowse_en.qm");
        if (!safeLocalPath(root, catalogue) || !QFileInfo(catalogue).isFile()) return false;
        auto *translator = new QTranslator(&app);
        if (translator->load(catalogue) && app.installTranslator(translator)) {
            m_english = translator;
            return true;
        }
        delete translator;
        return false;
    }

private:
    QPointer<QTranslator> m_english;
};
} // namespace KobrowseUi
#endif
