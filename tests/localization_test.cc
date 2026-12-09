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
    require(argc == 2, "catalogue path supplied");
    QTemporaryDir work;
    require(work.isValid(), "scratch root");
    const QString dir = work.path() + "/.adds/kobrowse";
    require(QDir().mkpath(dir), "create app folder");
    const QString preference = dir + "/ui-language";
    const QString qm = dir + "/kobrowse_en.qm";
    const auto writePreference = [&](const QByteArray &value) {
        QFile file(preference);
        require(file.open(QIODevice::WriteOnly) && file.write(value) == value.size(), "write language preference");
    };
    require(!KobrowseUi::installEnglish(work.path(), app) && KobrowseUi::pageGo() == QString::fromUtf8("Перейти"),
            "Russian is the default with no preference");
    require(QFile::copy(QString::fromLocal8Bit(argv[1]), qm), "stage compiled catalogue");
    writePreference("ru\n");
    require(!KobrowseUi::installEnglish(work.path(), app), "Russian does not install translator");
    const KobrowseConfig::Store store{work.path(), dir + "/settings.json", []() { return QString(); }};
    QJsonObject settings;
    require(store.save(QStringList() << "show_hidden", QStringList() << "0", settings), "save in Russian");
    writePreference("en\n");
    require(KobrowseUi::installEnglish(work.path(), app), "English catalogue loads");
    require(KobrowseUi::pagePrompt().arg(12) == QStringLiteral("Page (1–12):")
            && KobrowseUi::screenshotHint().contains(QStringLiteral(".kobrowse_scr")), "placeholder and path survive translation");
    for (int n : {0, 1, 2}) {
        const auto text = QCoreApplication::translate("SearchWindow", "Найдено: %n", nullptr, n);
        require(text == QString::number(n) + (n == 1 ? " result found" : " results found"), "English plural forms");
    }
    require(store.read(settings, false) && !KobrowseConfig::configOptionEnabled(settings, "show_hidden"), "Russian setting loads in English");
    require(store.save(QStringList() << "show_hidden", QStringList() << "1", settings), "save in English");
    const auto translators = app.findChildren<QTranslator *>();
    require(translators.size() == 1 && app.removeTranslator(translators.first()), "remove English catalogue");
    require(KobrowseUi::pageGo() == QString::fromUtf8("Перейти") && store.read(settings, false)
            && KobrowseConfig::configOptionEnabled(settings, "show_hidden"), "Russian fallback reads English-saved settings");
}
