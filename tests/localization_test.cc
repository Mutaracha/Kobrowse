#include "../src/i18n/language.h"
#include "../src/i18n/ui_text.h"
#include "../src/config_store.h"
#include <QTemporaryDir>
#include <QTextStream>
#include <cstdlib>

static void require(bool ok, const char *message) {
    if (!ok) { QTextStream(stderr) << "FAIL: " << message << '\n'; std::exit(1); }
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    KobrowseUi::LanguageSession language;
    require(argc == 2, "catalogue path supplied");
    QTemporaryDir work;
    require(work.isValid(), "scratch root");
    const QString dir = work.path() + "/.adds/kobrowse";
    require(QDir().mkpath(dir), "create app folder");
    require(QDir().mkpath(dir + "/i18n"), "create translation folder");
    const QString qm = dir + "/i18n/kobrowse_en.qm";
    const QString nativeDir = work.path() + "/.kobo/Kobo";
    require(QDir().mkpath(nativeDir), "create Nickel config folder");
    int revision = 0;
    const auto writeLocale = [&](const QByteArray &value) {
        QFile file(nativeDir + "/Kobo eReader.conf");
        const QByteArray text = "[OtherSection]\nCurrentLocale=ru\n[ApplicationPreferences]\nCurrentLocale=" + value + "\n"
            // Qt can reuse parsed INI data when mtime and size are unchanged.
            // Vary the fixture size so rapid, same-length edits are observable.
            + "; fixture revision " + QByteArray(8 * ++revision, 'x') + "\n";
        require(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(), "write Nickel locale");
    };
    for (const auto &value : {"ru", "ru_RU", "ru-RU"}) {
        writeLocale(value);
        require(!KobrowseUi::keyboardWantsEnglish(work.path(), "auto")
                && KobrowseUi::keyboardWantsEnglish(work.path(), "en"), "keyboard follows Russian system locale unless overridden");
        require(!KobrowseUi::wantsEnglish(work.path(), "auto"), "auto recognizes Russian locales");
    }
    for (const auto &value : {"en", "fr_CA", "uk-UA", ""}) {
        writeLocale(value);
        require(KobrowseUi::keyboardWantsEnglish(work.path(), "auto")
                && !KobrowseUi::keyboardWantsEnglish(work.path(), "ru"), "keyboard falls back to English for unsupported layouts unless overridden");
        require(KobrowseUi::wantsEnglish(work.path(), "auto"), "other locales select English");
    }
    require(!language.refresh(work.path(), "auto", app) && KobrowseUi::pageGo() == QString::fromUtf8("Перейти"),
            "missing catalogue falls back to Russian");
    require(QFile::copy(QString::fromLocal8Bit(argv[1]), qm), "stage compiled catalogue");
    require(!language.refresh(work.path(), "ru", app), "Russian overrides Kobo locale");
    writeLocale("ru-RU");
    require(!language.refresh(work.path(), "auto", app), "auto uses Nickel config, not another group");
    const KobrowseConfig::Store store{work.path(), dir + "/settings.json", []() { return QString(); }};
    QJsonObject settings;
    require(store.save(QStringList() << "show_hidden", QStringList() << "0", settings), "save in Russian");
    require(language.refresh(work.path(), "en", app), "English catalogue loads");
    require(KobrowseUi::pagePrompt().arg(12) == QStringLiteral("Page (1–12):")
            && KobrowseUi::screenshotHint().contains(QStringLiteral(".kobrowse_scr")), "placeholder and path survive translation");
    for (int n : {0, 1, 2}) {
        const auto text = QCoreApplication::translate("SearchWindow", "Найдено: %n", nullptr, n);
        require(text == QString::number(n) + (n == 1 ? " result found" : " results found"), "English plural forms");
    }
    require(store.read(settings, false) && !KobrowseConfig::configOptionEnabled(settings, "show_hidden"), "Russian setting loads in English");
    require(store.save(QStringList() << "show_hidden" << "ui_language", QStringList() << "1" << "en", settings), "save in English");
    require(store.read(settings, false) && KobrowseConfig::configValue(settings, "ui_language").toString() == "en", "language mode persists in JSON");
    require(language.refresh(work.path(), "en", app) && app.findChildren<QTranslator *>().size() == 1,
            "reopening English does not duplicate translators");
    require(!language.refresh(work.path(), "ru", app) && app.findChildren<QTranslator *>().isEmpty(),
            "reopening in Russian removes only the Kobrowse translator");
    require(KobrowseUi::pageGo() == QString::fromUtf8("Перейти") && store.read(settings, false)
            && KobrowseConfig::configOptionEnabled(settings, "show_hidden"), "Russian fallback reads English-saved settings");
    writeLocale("en-US");
    require(language.refresh(work.path(), "auto", app) && KobrowseUi::pageGo() == QStringLiteral("Go"),
            "the next window can re-enable English without restarting the application");
}
