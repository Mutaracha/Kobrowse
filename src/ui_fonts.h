#ifndef KOBROWSE_UI_FONTS_H
#define KOBROWSE_UI_FONTS_H

#include <QFont>
#include <QFontDatabase>
#include <QSet>
#include <QStringList>
#include <functional>

namespace KobrowseFonts {

inline QString preferredAvenirFamily(const QStringList &available) {
    const char *preferred[] = { "Avenir Next", "Avenir" };
    for (const char *name : preferred)
        for (const QString &family : available)
            if (family.compare(QLatin1String(name), Qt::CaseInsensitive) == 0) return family;
    return QString(); // Kobo's current UI font if neither family is installed.
}

// Скрывает в настройках дубликаты (в т.ч. системный алиас «Kobo», дублирующий
// Georgia), системные латинские гарнитуры Kobo без кириллицы и CJK-шрифты с
// полноширинными заменителями кириллицы. Оставляет Avenir / Avenir Next,
// Georgia, IBM Plex и пользовательские кириллические шрифты без повторов.
inline bool isExcludedKoboFontFamily(const QString &raw) {
    const QString base = raw.section(QLatin1Char('['), 0, 0).trimmed();
    if (base.isEmpty()) return true;
    const char *exact[] = {
        "Kobo", "Kobo Nickel", "KoboNickel",
        "AR UDJingxihei",
        "KBJ-UDKakugo Pr6N M", "KBJ-UDKakugoPr6N-M",
        "KBJ-TsukuMin Pr6N RB", "KBJ-TsukuMinPr6N-RB",
        "Kobo UD Kakugo", "UD Kakugo",
        "Rakuten Sans", "Rakuten Sans UI App", "RakutenSansUIApp",
        "Rakuten Serif", "Rakuten Serif App", "RakutenSerifApp",
        "Amasis", "OpenDyslexic", "Malabar",
        "Gothic MB101", "Ryumin",
        "Caecilia", "PMN Caecilia", "Gill Sans", "GilSans"
    };
    for (const char *item : exact)
        if (base.compare(QLatin1String(item), Qt::CaseInsensitive) == 0) return true;
    if (base.startsWith(QLatin1String("KBJ-"), Qt::CaseInsensitive)
        || base.startsWith(QLatin1String("Rakuten"), Qt::CaseInsensitive))
        return true;
    return false;
}

inline bool isCoreCyrillicFontFamily(const QString &raw) {
    const QString base = raw.section(QLatin1Char('['), 0, 0).trimmed();
    if (base.compare(QLatin1String("Avenir Next"), Qt::CaseInsensitive) == 0
        || base.compare(QLatin1String("Avenir"), Qt::CaseInsensitive) == 0
        || base.compare(QLatin1String("Georgia"), Qt::CaseInsensitive) == 0
        || base.startsWith(QLatin1String("IBM Plex"), Qt::CaseInsensitive))
        return true;
    return false;
}

inline QStringList filterSelectableListFonts(
    const QStringList &rawFamilies,
    const std::function<bool(const QString &)> &supportsCyrillic = std::function<bool(const QString &)>()) {
    bool hasAvenirNext = false;
    for (const QString &family : rawFamilies) {
        const QString base = family.section(QLatin1Char('['), 0, 0).trimmed();
        if (base.compare(QLatin1String("Avenir Next"), Qt::CaseInsensitive) == 0) {
            hasAvenirNext = true;
            break;
        }
    }
    QFontDatabase db;
    QSet<QString> seen;
    QStringList result;
    for (const QString &family : rawFamilies) {
        const QString trimmed = family.trimmed();
        const QString base = trimmed.section(QLatin1Char('['), 0, 0).trimmed();
        if (base.isEmpty() || isExcludedKoboFontFamily(base)) continue;
        if (hasAvenirNext && base.compare(QLatin1String("Avenir"), Qt::CaseInsensitive) == 0) continue;
        const bool cyrillic = isCoreCyrillicFontFamily(base)
            || (supportsCyrillic ? supportsCyrillic(trimmed)
                                 : db.writingSystems(trimmed).contains(QFontDatabase::Cyrillic));
        if (!cyrillic) continue;
        const QString key = base.toLower();
        if (seen.contains(key)) continue;
        seen.insert(key);
        result << trimmed;
    }
    return result;
}
// Единый шрифт интерфейса и меню: Avenir Next / Avenir (с поддержкой кириллицы
// на Kobo), а не латинские Kobo Nickel / Rakuten Sans UI App, которые приводят
// к посимвольному откату кириллицы в полноширинные CJK-шрифты.
inline QFont avenirFont() {
    const QString family = preferredAvenirFamily(QFontDatabase().families());
    QFont font = family.isEmpty() ? QFont() : QFont(family);
    font.setStyleHint(QFont::SansSerif);
    return font;
}

// Единый шрифт заголовков окон и разделов: Georgia.
inline QFont georgiaFont() {
    const QStringList families = QFontDatabase().families();
    for (const QString &family : families)
        if (family.compare(QLatin1String("Georgia"), Qt::CaseInsensitive) == 0) {
            QFont f(family);
            f.setStyleHint(QFont::Serif);
            return f;
        }
    QFont fallback(QLatin1String("Georgia"));
    fallback.setStyleHint(QFont::Serif);
    return fallback;
}

} // namespace KobrowseFonts
#endif
