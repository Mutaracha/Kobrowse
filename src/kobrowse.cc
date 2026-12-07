// kobrowse — файловый менеджер для Kobo (плагин Nickel на NickelHook)
// Окно открывается по файлу-сигналу /tmp/kobrowse.open, который создаёт пункт NickelMenu.

#include <QAction>
#include <QApplication>
#include <QBrush>
#include <QDesktopWidget>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QRegExp>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QGlyphRun>
#include <QImage>
#include <QImageReader>
#include <QPixmap>
#include <QRawFont>
#include <QGuiApplication>
#include <QInputMethod>
#include <QHash>
#include <QScreen>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QPainter>
#include <QPaintEvent>
#include <QPainterPath>
#include <QtMath>
#include <QTextLayout>
#include <QAbstractTextDocumentLayout>
#include <QTextBlock>
#include <QTextFrame>
#include <QTextEdit>
#include <QTextDocument>
#include <QTextBoundaryFinder>
#include <QPointer>
#include <QPushButton>
#include <QPolygonF>
#include <QScrollBar>
#include <QScrollArea>
#include <QSet>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QShowEvent>
#include <QSizePolicy>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTouchEvent>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVector>
#include <QWidget>
#include <QWindow>

#include <unistd.h> // sync()
#include <atomic>   // счётчики защиты от standby читаются из хука
#include <dlfcn.h>  // dlsym — функции Nickel
#include <cstring>
#include "can_suspend_elf.h"
#include "hook_chain.h"
#include <functional>
#include <memory>

#include <NickelHook.h>

#include "path_label.h"
#include "sleep_policy.h"
#include "sleep_lifecycle.h"
#include "firmware_version.h"
#include "file_policy.h"
#include "screenshot_path.h"
#include "native_screenshot_settings.h"
#include "i18n/ui_text.h"
#include "file_dates.h"
#include "file_mutations.h"
#include "paste_batch.h"
#include "paste_job.h"
#include "zip_job.h"
#include "standby_guard.h"
#include "zip_writer.h"
#include "zip_extract.h"
#include "pagination.h"
#include "home_folder.h"
#include "action_menu.h"
#include "item_style.h"
#include "file_kind.h"
#include "settings_model.h"
#include "footer_notice.h"
#include "device_status.h"
#include "setting_slider.h"
#include "brightness.h"
#include "trash_view_state.h"
#include "native_keyboard.h"
#include "index_filter.h"
#include "text_document.h"
#include <dirent.h>
#include <cerrno>

// ---------- настройки ----------
static const char *KOBROWSE_ROOT    = "/mnt/onboard";   // выше этой папки не поднимаемся
static const char *KOBROWSE_TRIGGER = "/tmp/kobrowse.open"; // файл-сигнал от NickelMenu
static const char *KOBROWSE_DIAG    = "/tmp/kobrowse.diag"; // сигнал: диагностика шрифтов интерфейса Nickel
static double SCREEN_DPI = 300;        // плотность экрана; уточняется по устройству в loadConfig
static const char *KOBROWSE_HOME    = "/mnt/onboard/.adds/kobrowse/home_path";
static const char *KOBROWSE_JSON    = "/mnt/onboard/.adds/kobrowse/kobrowse.json";
static const int   LOG_TAPS     = 30;  // отладка: сколько касаний записать в лог
static const int   SWIPE_PX     = 40;  // сдвиг пальца больше этого — перетаскивание, а не нажатие
static const char *KOBROWSE_TRASH   = "/mnt/onboard/.kobrowse_trash"; // корзина (папка с точкой — Nickel её не индексирует)
static const char *KOBROWSE_LOG     = "/mnt/onboard/.adds/kobrowse/logs/kobrowse.log";
static const char *KOBROWSE_SCREEN_LOG = "/mnt/onboard/.adds/kobrowse/logs/screen.log";
static const char *KOBROWSE_SLEEP_LOG = "/mnt/onboard/.adds/kobrowse/logs/sleep.log";
static const char *KOBROWSE_ERROR_LOG = "/mnt/onboard/.adds/kobrowse/logs/errors.log";
static const int   LOG_EVENTS   = 0;   // сколько событий окна записать в лог (отладка)

// Функции Nickel (libnickel), загружаются при старте плагина
class MainWindowController;
static MainWindowController *(*MWC_sharedInstance)() = nullptr;
static QWidget *(*MWC_currentView)(MainWindowController *) = nullptr;

static QString u8(const char *s) { return QString::fromUtf8(s); }

// ---------- внешний вид: значения настроек (пересчитаны в пиксели) ----------
// Заполняются loadConfig() при каждом открытии менеджера.
static int     LIST_PX, LIST_DETAIL_PX, TEXT_PX, FONT_BTN, FONT_MSG, GAP, BTN_MARGIN, BTN_HEIGHT, ICON_PX, LONG_TAP_MS;
static qreal   BTN_RADIUS, BTN_PEN;
static QString LIST_FONT, BTN_FONT;
// Резервная клавиатура поиска: 0 — кегль считается от высоты клавиши.
static int     KEY_FONT_PX = 0, FUNC_PX = 0;
static bool    KEY_FONT_SET = false, FUNC_FONT_SET = false;
static int     KEY_PX = 34;             // кегль поля запроса; уточняется в buildKeyboard()
// Список результатов поиска — свои кегль и гарнитура, чтобы не менять вид списка файлов.
static int     SEARCH_LIST_PX = 42;
static QString SEARCH_LIST_FONT;
static bool    SHOW_HIDDEN = true, TRASH_ENABLED = true, ALLOW_ADDS = false, OPEN_BOOKS = true;
static bool    USE_NATIVE_KEYBOARD = true;
static std::atomic<bool> g_redirectScreenshots(false);
static bool g_screenshotsRequested = false, g_screenshotRestorePending = false;
static bool g_screenshotConfigPending = false;
static int g_screenshotReadyTicks = 0, g_screenshotRestoreAttempts = 0;
static QElapsedTimer g_screenshotRestoreDelay;
static void queueScreenshotRestore() {
    if (!g_screenshotsRequested) return;
    g_screenshotRestorePending = true;
    g_screenshotReadyTicks = g_screenshotRestoreAttempts = 0;
    g_screenshotRestoreDelay.restart();
    g_redirectScreenshots.store(false);
}
static QString (*g_originalScreenshotPath)(void *) = nullptr;
static bool    HIDE_KOBO_IMAGES = true, HIDE_KOBO_TEXT = true, HIDE_KOBO_DOTFILES = true;

// Ключи настроек kobrowse.json: имя, значение по умолчанию, пояснение
struct CfgKey { const char *key, *def, *comment; };
static const CfgKey CFG_KEYS[] = {
    { "list_pt",       "8.5",           "Размер шрифта списка, пт: от 7 до 14; шаг 0.5." },
    { "text_pt",       "10.0",          "Размер шрифта просмотра и правки текста, пт: от 7 до 18; шаг 0.5." },
    { "list_font",     "Avenir",        "Шрифт списка: пустое значение — системный; по умолчанию Avenir или Avenir Next, если доступен." },
    { "long_tap_ms",   "450",           "Длительность долгого нажатия, мс: от 350 до 700; шаг 50." },
    { "allow_adds_edit", "0",           "Разрешить изменение содержимого .adds: 1 — да, 0 — нет. Корень .adds защищён." },
    { "trash_enabled", "1",             "Корзина: 1 — перемещать в корзину, 0 — удалять после подтверждения." },
    { "logging_enabled", "0",           "Журнал отладки: 1 — включён, 0 — выключен. Старые записи могут содержать личные данные." },
    { "screen_logging_enabled", "0", "Диагностика полных перерисовок областей интерфейса Qt." },
    { "sleep_logging_enabled", "0",     "Отдельный журнал сна и standby; записи могут содержать сведения о модулях." },
    { "show_hidden",   "1",             "Скрытые файлы и папки: 1 — показывать, 0 — скрывать." },
    { "archive_screenshots", "0", "Включать штатные скриншоты и сохранять их в kobrowse_scr." },
    { "use_native_keyboard", "1",      "Клавиатура: 1 — системная Kobo, 0 — собственная Kobrowse." },
    { "open_books",    "1",             "Открытие книг: 1 — открывать в читалке, 0 — не открывать." },
    { "hide_kobo_images", "1",          "Индексация Kobo: 1 — скрывать изображения, 0 — не скрывать." },
    { "hide_kobo_text", "1",            "Индексация Kobo: 1 — скрывать текстовые файлы редактора (.txt, .log, .md, .json, .ini, .conf), 0 — не скрывать." },
    { "hide_kobo_dotfiles", "1",        "Индексация Kobo: 1 — скрывать папки и файлы с точкой (кроме .kobo, .kobo-* (включая .kobo-images) и .adobe-digital-editions), 0 — не скрывать." },
};

static QString defaultListFont() {
    const QStringList available = QFontDatabase().families();
    const char *preferred[] = { "Avenir Next", "Avenir" };
    for (const char *name : preferred)
        for (const QString &family : available)
            if (family.compare(u8(name), Qt::CaseInsensitive) == 0) return family;
    return QString(); // Kobo's current UI font if neither family is installed.
}

// Скрывает в настройках дубликаты (в т.ч. системный алиас «Kobo», дублирующий
// Georgia), системные латинские гарнитуры Kobo без кириллицы и CJK-шрифты с
// полноширинными заменителями кириллицы. Оставляет Avenir / Avenir Next,
// Georgia, IBM Plex и пользовательские кириллические шрифты без повторов.
static bool isExcludedKoboFontFamily(const QString &raw) {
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
        if (base.compare(u8(item), Qt::CaseInsensitive) == 0) return true;
    if (base.startsWith(u8("KBJ-"), Qt::CaseInsensitive)
        || base.startsWith(u8("Rakuten"), Qt::CaseInsensitive))
        return true;
    return false;
}

static bool isCoreCyrillicFontFamily(const QString &raw) {
    const QString base = raw.section(QLatin1Char('['), 0, 0).trimmed();
    if (base.compare(u8("Avenir Next"), Qt::CaseInsensitive) == 0
        || base.compare(u8("Avenir"), Qt::CaseInsensitive) == 0
        || base.compare(u8("Georgia"), Qt::CaseInsensitive) == 0
        || base.startsWith(u8("IBM Plex"), Qt::CaseInsensitive))
        return true;
    return false;
}

static QStringList filterSelectableListFonts(
    const QStringList &rawFamilies,
    const std::function<bool(const QString &)> &supportsCyrillic = std::function<bool(const QString &)>()) {
    bool hasAvenirNext = false;
    for (const QString &family : rawFamilies) {
        const QString base = family.section(QLatin1Char('['), 0, 0).trimmed();
        if (base.compare(u8("Avenir Next"), Qt::CaseInsensitive) == 0) {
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
        if (hasAvenirNext && base.compare(u8("Avenir"), Qt::CaseInsensitive) == 0) continue;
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
static QString cfgDefault(const QString &key) {
    if (key == u8("list_font")) return defaultListFont();
    for (const CfgKey &k : CFG_KEYS) if (key == u8(k.key)) return u8(k.def);
    return QString();
}

static int ptToPx(double pt) { return qRound(pt * SCREEN_DPI / 72.0); }

// Kobalt scales its 300-ppi design by panel density, not screen width.
// PRODUCT is provided by Kobo; Qt's generic 96/100 dpi is not panel density.
static void detectDpi() {
    struct ModelDensity { const char *prefix; int ppi; };
    static const ModelDensity models[] = {
        {"trilogy",167}, {"pika",167}, {"pixie",200}, {"kraken",212},
        {"phoenix",212}, {"star",212}, {"luna",212}, {"dragon",265},
        {"dahlia",265}, {"snow",265}, {"europa",227}, {"condor",227},
        {"alyssum",300}, {"nova",300}, {"goldfinch",300}, {"spa",300},
        {"storm",300}, {"io",300}, {"monza",300}, {"frost",300},
        {"cadmus",300}, {"daylight",300}
    };
    const QByteArray product = qgetenv("PRODUCT");
    for (const ModelDensity &model : models) {
        if (product.startsWith(model.prefix)) { SCREEN_DPI = model.ppi; return; }
    }
    const QScreen *screen = QGuiApplication::primaryScreen();
    const qreal dpi = screen ? screen->logicalDotsPerInch() : 0;
    SCREEN_DPI = dpi >= 150 && dpi <= 400 ? dpi : 300;
}

static bool bookOpenEnabledFor(const QVariant &value) {
    if (value.type() == QVariant::Bool) return value.toBool();
    const QString mode = value.toString().trimmed().toLower();
    if (mode == u8("1") || mode == u8("true") || mode == u8("auto")) return true;
    if (mode == u8("0") || mode == u8("false")) return false;
    return false;
}

static bool validKobrowseConfigObject(const QJsonObject &root) {
    if (!root.contains(u8("kobrowse"))) return true;
    if (!root.value(u8("kobrowse")).isObject()) return false;
    const QJsonObject kb = root.value(u8("kobrowse")).toObject();
    for (int g = 0; g < GroupCount; ++g) {
        const char *gName = settingGroupJsonName(static_cast<SettingGroup>(g));
        if (!gName) continue;
        const QString gKey = QString::fromLatin1(gName);
        if (kb.contains(gKey) && !kb.value(gKey).isObject()) return false;
    }
    return true;
}

// Organize known keys into logical group sub-objects, drop obsolete appearance keys,
// and preserve unknown keys.
static bool normalizeGroupedKobrowseSettings(QJsonObject &kb) {
    bool changed = false;
    static const char *const obsoleteKeys[] = {
        "scale_pct", "icon_pt", "btn_radius_pt", "btn_font", "btn_pt", "msg_pt",
        "gap_pt", "btn_margin_pt", "btn_height_pt", "btn_pen_pt",
        "key_font_pt", "func_pt", "key_pt", "search_list_pt", "search_list_font"
    };
    for (const char *obsolete : obsoleteKeys) {
        const QString key = QString::fromLatin1(obsolete);
        if (kb.contains(key)) {
            kb.remove(key);
            changed = true;
        }
    }
    for (const CfgKey &entry : CFG_KEYS) {
        const QString k = u8(entry.key);
        const char *gName = settingGroupJsonName(settingGroup(k));
        if (!gName) continue;
        const QString gKey = QString::fromLatin1(gName);
        QJsonObject gObj = kb.value(gKey).toObject();
        if (!gObj.contains(k)) {
            if (kb.contains(k) && !kb.value(k).isObject()) {
                QJsonValue migratedVal = kb.value(k);
                if (k == u8("open_books") && migratedVal.isString()
                    && migratedVal.toString().trimmed().toLower() == u8("auto"))
                    migratedVal = u8("1");
                gObj.insert(k, migratedVal);
            } else {
                gObj.insert(k, cfgDefault(k));
            }
            changed = true;
        } else if (k == u8("open_books") && gObj.value(k).isString()
                   && gObj.value(k).toString().trimmed().toLower() == u8("auto")) {
            gObj.insert(k, u8("1"));
            changed = true;
        }
        if (kb.contains(k) && !kb.value(k).isObject()) {
            kb.remove(k);
            changed = true;
        }
        if (kb.value(gKey).toObject() != gObj) {
            kb.insert(gKey, gObj);
            changed = true;
        }
    }
    return changed;
}

static bool writeConfigDocument(const QString &jsonPath, const QJsonObject &config) {
    QSaveFile output(jsonPath);
    if (!output.open(QIODevice::WriteOnly)) return false;
    const QByteArray bytes = QJsonDocument(config).toJson(QJsonDocument::Indented);
    return output.write(bytes) == bytes.size() && output.commit();
}

// Existing invalid JSON is never replaced.
static bool configRead(QJsonObject &out, bool initialize) {
    const QString root = u8(KOBROWSE_ROOT), json = u8(KOBROWSE_JSON);
    if (!safeLocalPath(root, json, true)) return false;
    QFile f(json);
    if (f.open(QIODevice::ReadOnly)) {
        const QByteArray data = f.readAll();
        QJsonParseError error;
        const QJsonDocument doc = QJsonDocument::fromJson(data, &error);
        if (f.error() != QFile::NoError || error.error != QJsonParseError::NoError || !doc.isObject()) return false;
        out = doc.object();
        if (!validKobrowseConfigObject(out)) return false;
        if (initialize) {
            QJsonObject kb = out.value(u8("kobrowse")).toObject();
            if (!out.contains(u8("kobrowse")) || normalizeGroupedKobrowseSettings(kb)) {
                out.insert(u8("kobrowse"), kb);
                writeConfigDocument(json, out);
            }
        }
        return true;
    }
    if (QFileInfo(json).exists() || QFileInfo(json).isSymLink() || !initialize) return false;
    QJsonObject settings;
    normalizeGroupedKobrowseSettings(settings);
    out.insert(u8("kobrowse"), settings);
    return writeConfigDocument(json, out);
}
static QVariant configValue(const QJsonObject &config, const QString &key, const QVariant &fallback = QVariant()) {
    const QJsonObject kb = config.value(u8("kobrowse")).toObject();
    if (const char *gName = settingGroupJsonName(settingGroup(key))) {
        const QJsonObject gObj = kb.value(QString::fromLatin1(gName)).toObject();
        if (gObj.contains(key)) return gObj.value(key).toVariant();
    }
    return (kb.contains(key) && !kb.value(key).isObject()) ? kb.value(key).toVariant() : fallback;
}

static std::atomic<bool> g_loggingEnabled(false);
static std::atomic<bool> g_sleepLoggingEnabled(false);
static std::atomic<bool> g_screenLoggingEnabled(false);
static std::atomic<bool> g_logFlagsInitialized(false);
static const char *g_logFlagsJsonPtr = nullptr;
#ifdef KOBROWSE_SETTINGS_TEST
static int g_testLogConfigReads = 0;
static int g_testSlotScans = 0;
#endif

static bool configOptionEnabled(const QJsonObject &config, const QString &key) {
    const QVariant val = configValue(config, key, 0);
    if (val.type() == QVariant::Bool) return val.toBool();
    bool ok = false;
    const double num = val.toString().trimmed().toDouble(&ok);
    return ok ? (num != 0.0) : val.toBool();
}
static bool configOptionEnabledDefault(const QJsonObject &config, const QString &key, bool defaultValue) {
    const QVariant val = configValue(config, key);
    if (!val.isValid()) return defaultValue;
    if (val.type() == QVariant::Bool) return val.toBool();
    bool ok = false;
    const double num = val.toString().trimmed().toDouble(&ok);
    return ok ? (num != 0.0) : defaultValue;
}
static void syncNickelIndexFilterFlags(const QJsonObject &config, bool valid) {
    const bool hideImages = valid ? configOptionEnabledDefault(config, u8("hide_kobo_images"), true) : true;
    const bool hideText = valid ? configOptionEnabledDefault(config, u8("hide_kobo_text"), true) : true;
    const bool hideDotfiles = valid ? configOptionEnabledDefault(config, u8("hide_kobo_dotfiles"), true) : true;
    HIDE_KOBO_IMAGES = hideImages;
    HIDE_KOBO_TEXT = hideText;
    HIDE_KOBO_DOTFILES = hideDotfiles;
    setNickelIndexFilterOptions(hideImages, hideText, hideDotfiles);
}
static void syncCachedLogFlags(const QJsonObject &config, bool valid) {
    g_loggingEnabled.store(valid && configOptionEnabled(config, u8("logging_enabled")));
    g_sleepLoggingEnabled.store(valid && configOptionEnabled(config, u8("sleep_logging_enabled")));
    g_screenLoggingEnabled.store(valid && configOptionEnabled(config, u8("screen_logging_enabled")));
    syncNickelIndexFilterFlags(config, valid);
    g_logFlagsJsonPtr = KOBROWSE_JSON;
    g_logFlagsInitialized.store(true);
}
static void refreshCachedLogFlagsFromDisk() {
    const QString root = u8(KOBROWSE_ROOT);
    const QString app = root + u8("/.adds/kobrowse");
    if (!safeLocalPath(root, app) || !QFileInfo(app).isDir()) {
        g_loggingEnabled.store(false);
        g_sleepLoggingEnabled.store(false);
        g_screenLoggingEnabled.store(false);
        syncNickelIndexFilterFlags(QJsonObject(), false);
        return; // onboard storage may not be mounted yet; retry once available
    }
    const QString json = u8(KOBROWSE_JSON);
    if (!QFileInfo(json).exists() && !QFileInfo(json).isSymLink()) {
        syncCachedLogFlags(QJsonObject(), false);
        return;
    }
#ifdef KOBROWSE_SETTINGS_TEST
    ++g_testLogConfigReads;
#endif
    QJsonObject st;
    const bool ok = configRead(st, false);
    syncCachedLogFlags(st, ok);
}
static bool isGeneralLoggingEnabled(bool allowLazyRefresh = true) {
    if (allowLazyRefresh && (!g_logFlagsInitialized.load() || g_logFlagsJsonPtr != KOBROWSE_JSON))
        refreshCachedLogFlagsFromDisk();
    return g_loggingEnabled.load();
}
static bool isSleepLoggingEnabled(bool allowLazyRefresh = true) {
    if (allowLazyRefresh && (!g_logFlagsInitialized.load() || g_logFlagsJsonPtr != KOBROWSE_JSON))
        refreshCachedLogFlagsFromDisk();
    return g_sleepLoggingEnabled.load();
}

static bool saveConfig(const QStringList &keys, const QStringList &vals) {
    if (keys.size() != vals.size()) return false;
    QJsonObject config;
    if (!configRead(config, true)) return false;
    QJsonObject kb = config.value(u8("kobrowse")).toObject();
    normalizeGroupedKobrowseSettings(kb);
    for (int i = 0; i < keys.size(); ++i) {
        const QString &key = keys.at(i);
        if (const char *gName = settingGroupJsonName(settingGroup(key))) {
            const QString gKey = QString::fromLatin1(gName);
            QJsonObject gObj = kb.value(gKey).toObject();
            gObj.insert(key, vals.at(i));
            kb.remove(key);
            kb.insert(gKey, gObj);
        } else {
            kb.insert(key, vals.at(i));
        }
    }
    config.insert(u8("kobrowse"), kb);
    const QString path = u8(KOBROWSE_JSON);
    if (!safeLocalPath(u8(KOBROWSE_ROOT), path, true)) return false;
    if (!writeConfigDocument(path, config)) return false;
    syncCachedLogFlags(config, true);
    return true;
}
static void loadConfig() {
    detectDpi();
    const QString appDir = QFileInfo(u8(KOBROWSE_JSON)).absolutePath();
    if (safeLocalPath(u8(KOBROWSE_ROOT), appDir, true)) QDir().mkpath(appDir);
    QJsonObject st;
    const bool canUpdate = configRead(st, true);
    syncCachedLogFlags(st, canUpdate);
    auto num = [&st, canUpdate](const char *key, double def, double lo, double hi) {
        if (!canUpdate) return def;
        bool ok = false;
        const QVariant value = configValue(st, u8(key));
        const double v = value.type() == QVariant::Bool ? (ok = true, value.toBool() ? 1.0 : 0.0)
            : value.toString().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
        return (ok && v >= lo && v <= hi) ? v : def;
    };
    OPEN_BOOKS = canUpdate ? bookOpenEnabledFor(configValue(st, u8("open_books"), u8("1"))) : true;
    const double listPt = qBound(7.0, num("list_pt", 8.5, 4, 24), 14.0);
    LIST_PX = ptToPx(listPt);
    LIST_DETAIL_PX = ptToPx(listPt * 0.75 - 0.5);
    const double textPt = qBound(7.0, num("text_pt", 10.0, 4, 30), 18.0);
    TEXT_PX = ptToPx(textPt);
    // Fixed Kobo-proportional chrome; legacy appearance keys are preserved but ignored.
    const double uiScale = SCREEN_DPI / 300.0;
    FONT_BTN = qRound(32 * uiScale); FONT_MSG = qRound(30 * uiScale); GAP = qRound(16 * uiScale);
    BTN_MARGIN = qRound(12 * uiScale); BTN_HEIGHT = qRound(72 * uiScale); ICON_PX = qRound(32 * uiScale);
    BTN_RADIUS = 0; BTN_PEN = qMax(1.0, 2 * uiScale);
    LONG_TAP_MS = int(qBound(350.0, num("long_tap_ms", 450, 150, 3000), 700.0));
    KEY_FONT_SET = false; FUNC_FONT_SET = false;
    KEY_FONT_PX = 0; FUNC_PX = 0;
    SEARCH_LIST_PX = ptToPx(10); SEARCH_LIST_FONT.clear();
    LIST_FONT   = canUpdate ? configValue(st, u8("list_font"), cfgDefault(u8("list_font"))).toString().trimmed() : cfgDefault(u8("list_font"));
    if (LIST_FONT.isEmpty() || LIST_FONT.compare(u8("Kobo"), Qt::CaseInsensitive) == 0
        || LIST_FONT.compare(u8("Avenir"), Qt::CaseInsensitive) == 0) {
        const QString resolved = defaultListFont();
        if (!resolved.isEmpty() && (LIST_FONT.isEmpty() || LIST_FONT.compare(u8("Kobo"), Qt::CaseInsensitive) == 0
                                    || resolved.compare(u8("Avenir Next"), Qt::CaseInsensitive) == 0))
            LIST_FONT = resolved;
    }
    BTN_FONT.clear();
    SHOW_HIDDEN = num("show_hidden", 1, 0, 1) != 0;
    TRASH_ENABLED = num("trash_enabled", 1, 0, 1) != 0;
    ALLOW_ADDS = num("allow_adds_edit", 0, 0, 1) != 0;
    HIDE_KOBO_IMAGES = num("hide_kobo_images", 1, 0, 1) != 0;
    HIDE_KOBO_TEXT = num("hide_kobo_text", 1, 0, 1) != 0;
    const bool requested = num("archive_screenshots", 0, 0, 1) != 0;
    if (requested && !g_screenshotsRequested) {
        g_screenshotsRequested = true;
        queueScreenshotRestore();
    } else if (!requested) {
        if (g_screenshotsRequested) g_screenshotRestorePending = false;
        g_screenshotsRequested = false;
        g_redirectScreenshots.store(false);
    }
    USE_NATIVE_KEYBOARD = num("use_native_keyboard", 1, 0, 1) != 0;
    HIDE_KOBO_DOTFILES = num("hide_kobo_dotfiles", 1, 0, 1) != 0;
    setNickelIndexFilterOptions(HIDE_KOBO_IMAGES, HIDE_KOBO_TEXT, HIDE_KOBO_DOTFILES);
    ensureNickelIndexFilterHooks();
}

static bool usbPluggedInViewVisible() {
    typedef const void *(*GetManager)();
    typedef bool (*Query)(const void *);
    const GetManager usbWorkflow = reinterpret_cast<GetManager>(
        dlsym(RTLD_DEFAULT, "_ZN19PlugWorkflowManager14sharedInstanceEv"));
    const Query usbVisible = reinterpret_cast<Query>(
        dlsym(RTLD_DEFAULT, "_ZN19PlugWorkflowManager20pluggedInViewVisibleEv"));
    const void *usb = usbWorkflow ? usbWorkflow() : nullptr;
    return usb && usbVisible && usbVisible(usb);
}

static std::atomic<bool> g_usbClosingWindows(false);
static void setupLifecycleSignals();

// Every diagnostic log opens and closes its file immediately; Nickel may later
// hand /mnt/onboard to USB, so no file descriptor is kept across events.
// Disabled logs return from the in-memory atomic cache without touching storage.
static void appendLogLineToPath(const QString &path, const QString &msg) {
    if (g_usbClosingWindows.load() || usbPluggedInViewVisible()) return;
    const QString root = u8(KOBROWSE_ROOT);
    const QString app = root + u8("/.adds/kobrowse");
    if (!safeLocalPath(root, app) || !QFileInfo(app).isDir()) return;
    const QString dir = QFileInfo(path).absolutePath();
    if (!safeLocalPath(root, dir, true) || !QDir().mkpath(dir)
        || !safeLocalPath(root, dir) || !safeLocalPath(root, path, true)) return;
    QFile f(path);
    if (f.open(QIODevice::Append | QIODevice::Text)) {
        f.write((QDateTime::currentDateTime().toString(u8("yyyy-MM-dd hh:mm:ss.zzz ")) + msg + u8("\n")).toUtf8());
        f.close();
    }
}
// Correlation is temporal, not proof of causation. Keep distinct histories
// for independent windows, so an editor action never labels a browser paint.
struct ScreenActionStamp {
    QElapsedTimer age;
    quint64 id = 0;
    const char *label = nullptr; // fixed diagnostic vocabulary, never user input
};
static ScreenActionStamp g_screenActions[4];
static quint64 g_screenActionId = 0;
static ScreenActionStamp &screenActionFor(const char *surface) {
    if (!strncmp(surface, "search", 6) || !strncmp(surface, "name-input", 10)) return g_screenActions[1];
    if (!strncmp(surface, "editor", 6) || !strcmp(surface, "text-editor")) return g_screenActions[2];
    if (!strncmp(surface, "image", 5)) return g_screenActions[3];
    return g_screenActions[0];
}
// Nickel Qt 5.2 encodes these policies as Kobo widget attributes (see
// Kobalt's nickel-qt5 refresh backend). Do not set them on the Nickel host,
// or use their numeric values on desktop Qt where the enum is different.
static void preferPartialEink(QWidget *widget) {
#if defined(__arm__) && QT_VERSION < QT_VERSION_CHECK(5, 3, 0)
    widget->setAttribute(static_cast<Qt::WidgetAttribute>(129), false); // heuristic
    widget->setAttribute(static_cast<Qt::WidgetAttribute>(131), false); // full
    widget->setAttribute(static_cast<Qt::WidgetAttribute>(130), true);  // partial
#else
    Q_UNUSED(widget);
#endif
}

// Qt paint coverage is not an E-Ink waveform or a framebuffer ioctl trace.
static void screenTrace(const char *type, const char *surface, const char *detail) {
    if (!g_screenLoggingEnabled.load()) return;
    ScreenActionStamp &stamp = screenActionFor(surface);
    stamp.id = ++g_screenActionId;
    stamp.label = detail;
    stamp.age.start();
    appendLogLineToPath(u8(KOBROWSE_SCREEN_LOG), u8("%1 %2 %3 action_id=%4")
        .arg(u8(type), u8(surface), u8(detail)).arg(stamp.id));
}
static void traceFullPaint(const char *surface, const QWidget *widget, const QPaintEvent *event) {
    if (!g_screenLoggingEnabled.load() || widget->rect().isEmpty()) return;
    if (!QRegion(widget->rect()).subtracted(event->region()).isEmpty()) return;
    const ScreenActionStamp &stamp = screenActionFor(surface);
    const qint64 age = stamp.age.isValid() ? stamp.age.elapsed() : -1;
    const QString context = age >= 0 && age <= 750
        ? u8(" recent_action=%1 action_id=%2 age_ms=%3").arg(u8(stamp.label)).arg(stamp.id).arg(age)
        : u8(" recent_action=none");
    appendLogLineToPath(u8(KOBROWSE_SCREEN_LOG), u8("qt-full-paint %1 whole widget%2").arg(u8(surface), context));
}
// Application filters also receive Nickel's events. Only identify explicitly
// Kobrowse-owned surfaces; never infer ownership from the host window.
static void traceSurfacePaint(QObject *target, QEvent *event, const QWidget *surface, const char *name) {
    if (surface && target == surface && event->type() == QEvent::Paint && surface->isVisible())
        traceFullPaint(name, surface, static_cast<QPaintEvent *>(event));
}
static void klog(const QString &msg) {
    if (!isGeneralLoggingEnabled()) return;
    appendLogLineToPath(u8(KOBROWSE_LOG), msg);
}
static void sleeplog(const QString &msg) {
    if (!isSleepLoggingEnabled()) return;
    appendLogLineToPath(u8(KOBROWSE_SLEEP_LOG), msg);
}
// Ошибки и срывы операций пишутся в отдельный журнал вне зависимости от
// настройки логирования (с сохранением защиты при передаче тома по USB).
static void errlog(const QString &msg) {
    appendLogLineToPath(u8(KOBROWSE_ERROR_LOG), msg);
}

// Размер файла в читаемом виде
static QString humanSize(qint64 b) {
    if (b < 1024) return QString::number(b) + u8(" Б");
    if (b < 1024 * 1024) return QString::number(b / 1024.0, 'f', 1) + u8(" КБ");
    if (b < 1024LL * 1024 * 1024) return QString::number(b / (1024.0 * 1024.0), 'f', 1) + u8(" МБ");
    return QString::number(b / (1024.0 * 1024.0 * 1024.0), 'f', 1) + u8(" ГБ");
}

// ---------- файловые операции ----------

// Данные строки списка
static const int ROLE_PATH = Qt::UserRole,     // полный путь
                 ROLE_DIR  = Qt::UserRole + 1, // это папка
                 ROLE_MARK = Qt::UserRole + 2, // строка отмечена
                 ROLE_DETAIL = Qt::UserRole + 4, // дата и размер
                 ROLE_PARENT = Qt::UserRole + 5, // специальная строка «..»
                 ROLE_READONLY = Qt::UserRole + 6, // защита от операций
                 ROLE_KIND = Qt::UserRole + 7, // тип файла для значка
                 ROLE_DATE = Qt::UserRole + 8, ROLE_SIZE = Qt::UserRole + 9;

// Разбивка текста на строки по ширине: по словам, а слово длиннее строки — где угодно.
// Возвращает высоту; если painter задан — ещё и рисует.
static qreal layoutText(const QString &text, const QFont &f, qreal width,
                        QPainter *p = nullptr, const QPointF &pos = QPointF()) {
    QTextLayout tl(text, f);
    QTextOption o;
    o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    tl.setTextOption(o);
    tl.beginLayout();
    qreal y = 0;
    for (;;) {
        QTextLine line = tl.createLine();
        if (!line.isValid()) break;
        line.setLineWidth(width);
        line.setPosition(QPointF(0, y));
        y += line.height();
    }
    tl.endLayout();
    if (p) tl.draw(p, pos);
    return y;
}

// Share exact pixel boundaries between header hit areas and painted rows.
struct BrowserColumns { int name, date, size; };
// Отступ текста внутри колонки: заголовок встаёт ровно над значениями.
static const int COLUMN_TEXT_INSET = 3;
static BrowserColumns browserColumns(int width, const QFont &listFont) {
    QFont detail = listFont; detail.setPixelSize(qMax(10, LIST_DETAIL_PX));
    const QFontMetrics fm(detail);
    // Allow for the arrow, label and padding even when the column is active.
    QFont header = listFont;
    header.setPixelSize(qRound(qMax(10, qMax(12, qRound(26 * SCREEN_DPI / 300.0)) * 3 / 4) * 1.5));
    const QFontMetrics hm(header);
    const int inset = qMax(6, qRound(8 * SCREEN_DPI / 300.0));
    int date = qMax(fm.width(u8("88.88.88")) + 12, hm.width(u8("↓  Дата")) + 2 * inset + 2);
    int size = qMax(fm.width(u8("888.8 МБ")) + 12, hm.width(u8("↓  Размер")) + 2 * inset + 2);
    const int budget = qMax(2, width - qMax(qMax(32, ICON_PX * 2) + 24, width / 3));
    if (date + size > budget) {
        date = qMax(1, budget * date / (date + size));
        size = qMax(1, budget - date);
    }
    BrowserColumns result = { qMax(1, width - date - size), date, size };
    return result;
}

// Единый шрифт интерфейса и меню: Avenir Next / Avenir (с поддержкой кириллицы
// на Kobo), а не латинские Kobo Nickel / Rakuten Sans UI App, которые приводят
// к посимвольному откату кириллицы в полноширинные CJK-шрифты.
static QFont avenirFont() {
    const QStringList families = QFontDatabase().families();
    const char *preferred[] = { "Avenir Next", "Avenir" };
    for (const char *name : preferred)
        for (const QString &family : families)
            if (family.compare(u8(name), Qt::CaseInsensitive) == 0) {
                QFont f(family);
                f.setStyleHint(QFont::SansSerif);
                return f;
            }
    QFont fallback;
    fallback.setStyleHint(QFont::SansSerif);
    return fallback;
}

// Единый шрифт заголовков окон и разделов: Georgia.
static QFont georgiaFont() {
    const QStringList families = QFontDatabase().families();
    for (const QString &family : families)
        if (family.compare(u8("Georgia"), Qt::CaseInsensitive) == 0) {
            QFont f(family);
            f.setStyleHint(QFont::Serif);
            return f;
        }
    QFont fallback(u8("Georgia"));
    fallback.setStyleHint(QFont::Serif);
    return fallback;
}

static QFont sansFont() {
    const QStringList fam = QFontDatabase().families();
    if (!BTN_FONT.isEmpty())
        for (const QString &f : fam)
            if (f.compare(BTN_FONT, Qt::CaseInsensitive) == 0) return QFont(f);
    return avenirFont();
}

// Контрастные пиктограммы и двухстрочные сведения удобны на e-ink.
class RowDelegate : public QStyledItemDelegate {
public:
    RowDelegate(QWidget *view, const QFont &f) : QStyledItemDelegate(view), m_view(view), m_font(f) {}
    void setMaxRowHeight(int height) { m_maxHeight = height; }
    void setListFont(const QFont &font) { m_font = font; }
    QString displayedName(const QModelIndex &idx) const {
        QString name = idx.data().toString();
        name.replace(QLatin1Char('\n'), QLatin1Char(' '));
        name.replace(QLatin1Char('\r'), QLatin1Char(' '));
        name.replace(QLatin1Char('\t'), QLatin1Char(' '));
        // The model retains the full name for every file operation and sort.
        // Keep extensions visible for text documents (.txt, .log, .md) so logs and notes remain distinct.
        const FileKind kind = fileKind(name);
        if (!idx.data(ROLE_DIR).toBool() && kind != FileGeneric && kind != FileText) {
            const int dot = name.lastIndexOf(QLatin1Char('.'));
            if (dot > 0) name.truncate(dot);
        }
        return QFontMetrics(fontFor(idx)).elidedText(name, Qt::ElideRight, int(textWidth()));
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &idx) const override {
        const qreal h = layoutText(displayedName(idx), fontFor(idx), textWidth());
        // Parent row uses the same two-line minimum as entries with a date.
        const int detailHeight = QFontMetrics(detailFont()).lineSpacing() * 2;
        const int wanted = qMax(iconSize(), qMax(int(h), detailHeight)) + 2 * PAD_V + 1;
        return QSize(m_view->width(), m_maxHeight > 0 ? qMin(wanted, m_maxHeight) : wanted);
    }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override {
        const bool mark = idx.data(ROLE_MARK).toBool();
        const QColor ink = mark ? Qt::white : Qt::black;
        p->save();
        p->fillRect(opt.rect, mark ? Qt::black : Qt::white);
        p->setPen(QPen(itemIconColor(idx.data(ROLE_READONLY).toBool(), mark),
                       qMax(1, ICON_PX / 16)));
        p->setBrush(Qt::NoBrush);
        const int sz = iconSize();
        const QRectF r(opt.rect.left() + PAD_H, opt.rect.top() + PAD_V, sz, sz);
        if (idx.data(ROLE_DIR).toBool()) {
            // Two overlapping folders: outlined back and filled front.
            p->setRenderHint(QPainter::Antialiasing, true);
            QPen outline = p->pen(); outline.setWidthF(qMax(1.0, sz * .035));
            outline.setJoinStyle(Qt::RoundJoin); outline.setCapStyle(Qt::RoundCap);
            p->setPen(outline);
            QPainterPath rear;
            rear.moveTo(r.left() + sz * .16, r.top() + sz * .25);
            rear.lineTo(r.left() + sz * .16, r.top() + sz * .14);
            rear.quadTo(r.left() + sz * .16, r.top() + sz * .11, r.left() + sz * .20, r.top() + sz * .11);
            rear.lineTo(r.left() + sz * .46, r.top() + sz * .11);
            rear.quadTo(r.left() + sz * .49, r.top() + sz * .11, r.left() + sz * .52, r.top() + sz * .19);
            rear.lineTo(r.left() + sz * .94, r.top() + sz * .19);
            rear.quadTo(r.left() + sz * .97, r.top() + sz * .19, r.left() + sz * .97, r.top() + sz * .22);
            rear.lineTo(r.left() + sz * .97, r.top() + sz * .80);
            rear.lineTo(r.left() + sz * .87, r.top() + sz * .80);
            p->drawPath(rear);
            QPainterPath front;
            front.moveTo(r.left() + sz * .09, r.top() + sz * .24);
            front.quadTo(r.left() + sz * .09, r.top() + sz * .20, r.left() + sz * .13, r.top() + sz * .20);
            front.lineTo(r.left() + sz * .37, r.top() + sz * .20);
            front.quadTo(r.left() + sz * .40, r.top() + sz * .20, r.left() + sz * .43, r.top() + sz * .28);
            front.lineTo(r.left() + sz * .86, r.top() + sz * .28);
            front.quadTo(r.left() + sz * .89, r.top() + sz * .28, r.left() + sz * .89, r.top() + sz * .31);
            front.lineTo(r.left() + sz * .89, r.top() + sz * .86);
            front.quadTo(r.left() + sz * .89, r.top() + sz * .89, r.left() + sz * .86, r.top() + sz * .89);
            front.lineTo(r.left() + sz * .12, r.top() + sz * .89);
            front.quadTo(r.left() + sz * .09, r.top() + sz * .89, r.left() + sz * .09, r.top() + sz * .86);
            front.closeSubpath();
            p->setBrush(outline.color()); p->drawPath(front); p->setBrush(Qt::NoBrush);
            p->setRenderHint(QPainter::Antialiasing, false);
        } else {
            const QRectF box = r.adjusted(sz * .03, sz * .07, -sz * .03, -sz * .07);
            const int kind = idx.data(ROLE_KIND).toInt();
            if (kind == FileImage) p->drawRect(box);
            if (kind == FileBook || kind == FileFb2 || kind == FilePdf || kind == FileEpub) {
                // Book outline based on the supplied FB2 reference, with a thin spine.
                QPainterPath book;
                book.moveTo(box.right(), box.top()); book.lineTo(box.left() + sz * .18, box.top());
                book.cubicTo(box.left(), box.top(), box.left(), box.top() + sz * .13, box.left(), box.top() + sz * .2);
                book.lineTo(box.left(), box.bottom() - sz * .16);
                book.cubicTo(box.left(), box.bottom() - sz * .04, box.left() + sz * .08, box.bottom(), box.left() + sz * .18, box.bottom());
                book.lineTo(box.right(), box.bottom());
                book.moveTo(box.left(), box.bottom() - sz * .16);
                book.cubicTo(box.left(), box.bottom() - sz * .27, box.left() + sz * .08, box.bottom() - sz * .30, box.left() + sz * .18, box.bottom() - sz * .30);
                book.lineTo(box.right(), box.bottom() - sz * .30); book.lineTo(box.right(), box.top());
                QPen bookPen = p->pen(); bookPen.setWidthF(qMax(1.0, bookPen.widthF() * 1.3)); p->setPen(bookPen);
                p->drawPath(book);
                QString ext = QFileInfo(idx.data().toString()).suffix().toUpper();
                if (ext.isEmpty()) ext = u8("TXT");
                QFont badge = avenirFont(); badge.setWeight(QFont::Bold);
                int badgeSize = qMax(8, qRound(sz * .30)); badge.setPixelSize(badgeSize);
                while (badgeSize > 8 && QFontMetrics(badge).width(ext) > box.width() * .82) badge.setPixelSize(--badgeSize);
                p->setFont(badge);
                p->drawText(QRectF(box.left() + sz * .08, box.top(), box.width() - sz * .13, box.height() * .70), Qt::AlignCenter, ext);
            } else if (kind == FileImage) {
                p->drawEllipse(QPointF(box.left() + sz * .20, box.top() + sz * .21), sz * .06, sz * .06);
                QPolygonF mountains;
                mountains << QPointF(box.left() + sz * .05, box.bottom() - sz * .10)
                          << QPointF(box.left() + sz * .28, box.top() + sz * .48)
                          << QPointF(box.left() + sz * .40, box.top() + sz * .60)
                          << QPointF(box.left() + sz * .52, box.top() + sz * .43)
                          << QPointF(box.right() - sz * .05, box.bottom() - sz * .10);
                p->drawPolyline(mountains);
            } else if (kind == FileTgz) {
                const qreal x=box.left(), y=box.top(), w=box.width(), h=box.height();
                QPen line = p->pen(); line.setWidthF(qMax(1.0, sz * .075));
                line.setJoinStyle(Qt::RoundJoin); p->setPen(line);
                QPainterPath parcel; parcel.moveTo(x+w*.05,y+h*.25); parcel.lineTo(x+w*.22,y+h*.05);
                parcel.lineTo(x+w*.78,y+h*.05); parcel.lineTo(x+w*.95,y+h*.25);
                parcel.lineTo(x+w*.95,y+h*.92); parcel.lineTo(x+w*.05,y+h*.92); parcel.closeSubpath();
                p->drawPath(parcel);
                p->drawLine(QPointF(x+w*.05,y+h*.25), QPointF(x+w*.95,y+h*.25));
                QPolygonF arrow; arrow << QPointF(x+w*.42,y+h*.40) << QPointF(x+w*.58,y+h*.40)
                    << QPointF(x+w*.58,y+h*.57) << QPointF(x+w*.73,y+h*.57)
                    << QPointF(x+w*.50,y+h*.78) << QPointF(x+w*.27,y+h*.57)
                    << QPointF(x+w*.42,y+h*.57);
                p->setPen(Qt::NoPen); p->setBrush(line.color()); p->drawPolygon(arrow); p->setBrush(Qt::NoBrush);
            } else if (kind == FileArchive || kind == FileText || kind == FileGeneric) {
                const qreal x = box.left(), y = box.top(), w = box.width(), h = box.height();
                QPen pagePen = p->pen(); pagePen.setWidthF(qMax(1.0, sz * .06));
                pagePen.setJoinStyle(Qt::RoundJoin); pagePen.setCapStyle(Qt::RoundCap); p->setPen(pagePen);
                QPainterPath page;
                page.moveTo(x+w*.10, y); page.lineTo(x+w*.65, y); page.lineTo(x+w*.98, y+h*.25);
                page.lineTo(x+w*.98, y+h*.93); page.quadTo(x+w*.98, y+h, x+w*.91, y+h);
                page.lineTo(x+w*.10, y+h); page.quadTo(x+w*.02, y+h, x+w*.02, y+h*.93);
                page.lineTo(x+w*.02, y+h*.07); page.quadTo(x+w*.02, y, x+w*.10, y); page.closeSubpath();
                p->drawPath(page);
                p->drawLine(QPointF(x+w*.65,y), QPointF(x+w*.65,y+h*.25));
                p->drawLine(QPointF(x+w*.65,y+h*.25), QPointF(x+w*.98,y+h*.25));
                if (kind == FileArchive) {
                    p->setBrush(pagePen.color()); p->setPen(Qt::NoPen);
                    for (int i=0; i<5; ++i)
                        p->drawRect(QRectF(x+w*(i%2 ? .36 : .41), y+h*(.05+i*.075), w*.09, h*.045));
                    p->setBrush(Qt::NoBrush); p->setPen(pagePen);
                    p->drawRoundedRect(QRectF(x+w*.36, y+h*.44, w*.16, h*.18), w*.04, w*.04);
                } else if (kind == FileText) {
                    p->drawLine(QPointF(x+w*.22, y+h*.42), QPointF(x+w*.78, y+h*.42));
                    p->drawLine(QPointF(x+w*.22, y+h*.58), QPointF(x+w*.78, y+h*.58));
                    p->drawLine(QPointF(x+w*.22, y+h*.74), QPointF(x+w*.60, y+h*.74));
                }
            }
        }
        p->setPen(ink);
        const QPointF pos(opt.rect.left() + PAD_H * 2 + sz, opt.rect.top() + PAD_V);
        p->setClipRect(opt.rect);
        layoutText(displayedName(idx), fontFor(idx), textWidth(), p, pos);
        const BrowserColumns columns = browserColumns(opt.rect.width(), m_font);
        const int dateLeft = opt.rect.left() + columns.name;
        const int sizeLeft = dateLeft + columns.date;
        const QRect dateRect(dateLeft + COLUMN_TEXT_INSET, opt.rect.top() + PAD_V,
                             qMax(1, sizeLeft - dateLeft - 2 * COLUMN_TEXT_INSET), opt.rect.height() - 2 * PAD_V);
        const QRect sizeRect(sizeLeft + COLUMN_TEXT_INSET, opt.rect.top() + PAD_V,
                             qMax(1, opt.rect.right() - sizeLeft - 2 * COLUMN_TEXT_INSET), opt.rect.height() - 2 * PAD_V);
        QFont dateFont = detailFont();
        const QString date = idx.data(ROLE_DATE).toString();
        const QStringList dateLines = date.split(QLatin1Char('\n'));
        int datePx = dateFont.pixelSize();
        while (datePx > 10 && (QFontMetrics(dateFont).width(dateLines.value(0)) > dateRect.width()
                              || QFontMetrics(dateFont).width(dateLines.value(1)) > dateRect.width()))
            dateFont.setPixelSize(--datePx);
        p->setFont(dateFont);
        p->setPen(mark ? QColor(Qt::white) : QColor(80, 80, 80));
        p->drawText(dateRect, Qt::AlignVCenter | Qt::AlignLeft, date);
        QFont sizeFont = detailFont(); int sizePx = sizeFont.pixelSize();
        const QString size = idx.data(ROLE_SIZE).toString();
        while (sizePx > 10 && QFontMetrics(sizeFont).width(size) > sizeRect.width()) sizeFont.setPixelSize(--sizePx);
        p->setFont(sizeFont);
        p->setPen(ink);
        p->drawText(sizeRect, Qt::AlignVCenter | Qt::AlignRight,
                    QFontMetrics(sizeFont).elidedText(size, Qt::ElideRight, sizeRect.width()));
        if (!mark) {
            // Строка «..» остаётся пунктиром прежней толщины, но того же серого,
            // что и сплошные разделители остальных строк.
            const bool parentRow = idx.data(ROLE_PARENT).toBool();
            p->setPen(QPen(QColor(150, 150, 150),
                           parentRow ? qMax(1, qRound(1.5 * SCREEN_DPI / 300.0)) : 1,
                           parentRow ? Qt::DashLine : Qt::SolidLine, Qt::FlatCap));
            p->drawLine(opt.rect.bottomLeft(), opt.rect.bottomRight());
        }
        p->restore();
    }
private:
    enum { PAD_V = 10, PAD_H = 6 };
    int iconSize() const { return qMax(32, ICON_PX * 2); }
    QFont detailFont() const { QFont f = m_font; f.setPixelSize(qMax(10, LIST_DETAIL_PX)); return f; }
    QFont fontFor(const QModelIndex &idx) const {
        QFont f = m_font;
        f.setBold(idx.data(ROLE_DIR).toBool());
        return f;
    }
    qreal textWidth() const {
        const QAbstractScrollArea *area = qobject_cast<const QAbstractScrollArea *>(m_view);
        const int width = area ? area->viewport()->width() : m_view->width();
        return qMax(1, browserColumns(width, m_font).name - iconSize() - 3 * PAD_H);
    }
    QWidget *m_view;
    QFont m_font;
    int m_maxHeight = 0;
};

class BrowserColumnHeader : public QWidget {
public:
    BrowserColumnHeader(QWidget *parent, const QFont &listFont) : QWidget(parent), m_listFont(listFont) {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_layout = new QHBoxLayout(this); m_layout->setContentsMargins(0, 0, 0, 3); m_layout->setSpacing(0);
    }
    void addColumn(QPushButton *button) { m_columns << button; m_layout->addWidget(button); }
    void setListFont(const QFont &font) { m_listFont = font; applyWidths(); }
protected:
    void paintEvent(QPaintEvent *event) override {
        QWidget::paintEvent(event);
        QPainter painter(this);
        // Одна линия вместо двух: две тонкие на e-ink читались как двойной разделитель.
        painter.fillRect(0, height() - 2, width(), 2, QColor(150, 150, 150));
    }
    void resizeEvent(QResizeEvent *event) override { QWidget::resizeEvent(event); applyWidths(); }
private:
    void applyWidths() {
        if (m_columns.size() != 3 || width() <= 1) return;
        const BrowserColumns c = browserColumns(width(), m_listFont);
        m_columns[0]->setFixedWidth(c.name); m_columns[1]->setFixedWidth(c.date); m_columns[2]->setFixedWidth(c.size);
    }
    QFont m_listFont;
    QHBoxLayout *m_layout;
    QVector<QPushButton *> m_columns;
};

// Иконки кнопок — рисуются линиями (QPainter), без файлов и шрифтов
enum Icon { I_NONE, I_COPY, I_CUT, I_TRASH, I_INFO, I_DESELECT, I_FOLDER_UP, I_CHEV_UP, I_CHEV_DOWN,
            I_EYE, I_EYE_OFF, I_CLOSE, I_CLIPBOARD, I_CLIPBOARD_X, I_GEAR, I_BACK, I_SEARCH, I_MORE, I_HOME, I_ACTUAL_SIZE, I_FIT_IMAGE };

// Рисует иконку в квадрате r; координаты в сетке 24×24 (как у Tabler Icons)
static qreal chromeOutlineWidth(qreal scale = 1.0) { return 0.9 * scale; }
static void drawIcon(QPainter *p, Icon ic, const QRectF &r, const QColor &c, qreal outlineScale = 1.0) {
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    p->translate(r.topLeft());
    p->scale(r.width() / 24.0, r.height() / 24.0);
    QPen pen(c, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p->setPen(pen);
    p->setBrush(Qt::NoBrush);
    switch (ic) {
    case I_BACK:
        p->setPen(QPen(c, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawLine(QPointF(20, 12), QPointF(4, 12));
        p->drawLine(QPointF(4, 12), QPointF(10, 6));
        p->drawLine(QPointF(4, 12), QPointF(10, 18));
        break;
    case I_HOME: { // Continuous roof and walls, open doorway like the reference.
        p->setPen(QPen(c, chromeOutlineWidth(outlineScale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath house; house.moveTo(1.8, 11); house.lineTo(12, 1.8); house.lineTo(22.2, 11);
        house.lineTo(20, 11); house.lineTo(20, 22); house.lineTo(14, 22);
        house.lineTo(14, 15.5); house.lineTo(10, 15.5); house.lineTo(10, 22);
        house.lineTo(4, 22); house.lineTo(4, 11); house.closeSubpath(); p->drawPath(house);
        break;
    }
    case I_SEARCH: { // Lens with a curved inner reflection and outlined grip.
        p->setPen(QPen(c, chromeOutlineWidth(outlineScale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath lens;
        lens.moveTo(16.2, 13.9);
        lens.cubicTo(18.7, 10.7, 17.8, 5.9, 14.9, 3.5);
        lens.cubicTo(11.8, .9, 7.4, 1.1, 4.6, 3.9);
        lens.cubicTo(1.7, 6.7, 1.7, 11.5, 4.6, 14.4);
        lens.cubicTo(7.1, 17, 11.4, 17.5, 14.3, 15.5);
        lens.lineTo(17.1, 18.2);
        lens.quadTo(16.8, 18.9, 17.4, 19.5);
        lens.lineTo(21.0, 23.0); lens.quadTo(21.6, 23.6, 22.2, 23.0);
        lens.lineTo(23.0, 22.2); lens.quadTo(23.6, 21.6, 23.0, 21.0);
        lens.lineTo(19.4, 17.4); lens.quadTo(18.9, 16.9, 18.2, 17.1);
        lens.closeSubpath(); p->drawPath(lens);
        QPainterPath reflection; reflection.moveTo(4.9, 7.4);
        reflection.cubicTo(4.4, 10.7, 6.8, 14.4, 11.0, 14.3);
        p->drawPath(reflection);
        break;
    }
    case I_MORE:
        p->setBrush(c);
        p->drawEllipse(QPointF(12, 5), 1.5, 1.5);
        p->drawEllipse(QPointF(12, 12), 1.5, 1.5);
        p->drawEllipse(QPointF(12, 19), 1.5, 1.5);
        break;
    case I_COPY:                       // два листа
        p->drawRoundedRect(QRectF(4, 4, 11, 11), 1.5, 1.5);
        p->setBrush(Qt::white);
        p->drawRoundedRect(QRectF(9, 9, 11, 11), 1.5, 1.5);
        break;
    case I_CUT:                        // ножницы
        p->drawEllipse(QPointF(7, 18), 3, 3);
        p->drawEllipse(QPointF(17, 18), 3, 3);
        p->drawLine(QPointF(9, 15.6), QPointF(17, 4));
        p->drawLine(QPointF(15, 15.6), QPointF(7, 4));
        break;
    case I_TRASH: { // Lid, handle and three vertical bars.
        p->setPen(QPen(c, chromeOutlineWidth(outlineScale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawRect(QRectF(2.8, 6.4, 18.4, 1.5));
        QPainterPath handle; handle.moveTo(9, 6.3); handle.lineTo(9, 4.9);
        handle.quadTo(9, 3.8, 10.2, 3.8); handle.lineTo(13.8, 3.8);
        handle.quadTo(15, 3.8, 15, 4.9); handle.lineTo(15, 6.3); p->drawPath(handle);
        QPainterPath body; body.moveTo(4.2, 8); body.lineTo(5.6, 21);
        body.lineTo(18.4, 21); body.lineTo(19.8, 8); p->drawPath(body);
        p->drawLine(QPointF(8.0, 10.1), QPointF(8.4, 19));
        p->drawLine(QPointF(12, 10.1), QPointF(12, 19));
        p->drawLine(QPointF(16.0, 10.1), QPointF(15.6, 19));
        break;
    }
    case I_INFO:                       // «i» в круге
        p->drawEllipse(QPointF(12, 12), 9, 9);
        p->drawLine(QPointF(12, 11), QPointF(12, 16.5));
        p->setBrush(c);
        p->drawEllipse(QPointF(12, 7.8), 0.6, 0.6);
        break;
    case I_DESELECT: {                 // пунктирная рамка
        QPen d = pen; d.setStyle(Qt::DashLine); d.setCapStyle(Qt::FlatCap);
        p->setPen(d);
        p->drawRect(QRectF(4, 4, 16, 16));
        break;
    }
    case I_FOLDER_UP: {                // папка со стрелкой вверх
        QPolygonF f; f << QPointF(3, 6) << QPointF(9, 6) << QPointF(11, 8) << QPointF(21, 8)
                       << QPointF(21, 19) << QPointF(3, 19) << QPointF(3, 6);
        p->drawPolyline(f);
        p->drawLine(QPointF(12, 17), QPointF(12, 11));
        QPolygonF a; a << QPointF(9.5, 13.5) << QPointF(12, 11) << QPointF(14.5, 13.5);
        p->drawPolyline(a);
        break;
    }
    case I_CHEV_UP:
    case I_CHEV_DOWN: { // Broad chevron, not a solid triangle.
        QPolygonF shape;
        shape << QPointF(1.5, 5) << QPointF(7.0, 5) << QPointF(12, 11.0)
              << QPointF(17.0, 5) << QPointF(22.5, 5) << QPointF(12, 19);
        if (ic == I_CHEV_UP) for (int i = 0; i < shape.size(); ++i) shape[i].setY(24 - shape[i].y());
        p->setPen(Qt::NoPen); p->setBrush(c); p->drawPolygon(shape);
        break;
    }
    case I_EYE:
    case I_EYE_OFF: {                  // глаз; перечёркнутый — скрытые не показаны
        QPainterPath e;
        e.moveTo(2, 12);
        e.cubicTo(6, 5, 18, 5, 22, 12);
        e.cubicTo(18, 19, 6, 19, 2, 12);
        p->drawPath(e);
        p->drawEllipse(QPointF(12, 12), 3, 3);
        if (ic == I_EYE_OFF) p->drawLine(QPointF(4, 4), QPointF(20, 20));
        break;
    }
    case I_ACTUAL_SIZE:
    case I_FIT_IMAGE: {
        p->setPen(QPen(c, 2.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        for (int sx : {-1, 1}) for (int sy : {-1, 1}) {
            const bool outward = ic == I_FIT_IMAGE;
            const qreal tip = outward ? 9 : 4.5;
            const qreal tail = outward ? 4.5 : 9;
            const qreal wing = outward ? 5 : 8.5;
            const QPointF head(12 + sx * tip, 12 + sy * tip);
            p->drawLine(head, QPointF(12 + sx * tail, 12 + sy * tail));
            p->drawLine(head, QPointF(12 + sx * wing, head.y()));
            p->drawLine(head, QPointF(head.x(), 12 + sy * wing));
        }
        break;
    }
    case I_CLOSE:
        p->drawLine(QPointF(6, 6), QPointF(18, 18));
        p->drawLine(QPointF(18, 6), QPointF(6, 18));
        break;
    case I_GEAR: { // Rounded eight-tooth outline and a single large inner circle.
        QVector<QPointF> points;
        const qreal pi = 3.141592653589793;
        for (int i = 0; i < 8; ++i) {
            const qreal center = -pi / 2 + i * pi / 4;
            const qreal offsets[] = { -.34, -.22, .22, .34 };
            const qreal radii[] = { 8.0, 10.5, 10.5, 8.0 };
            for (int j = 0; j < 4; ++j)
                points << QPointF(12 + radii[j] * qCos(center + offsets[j]), 12 + radii[j] * qSin(center + offsets[j]));
        }
        QPainterPath gear;
        for (int i = 0; i < points.size(); ++i) {
            const QPointF prev = points[(i + points.size() - 1) % points.size()];
            const QPointF cur = points[i], next = points[(i + 1) % points.size()];
            const QPointF start = cur * .7 + prev * .3, end = cur * .7 + next * .3;
            if (i == 0) gear.moveTo(start); else gear.lineTo(start);
            gear.quadTo(cur, end);
        }
        gear.closeSubpath();
        p->setPen(QPen(c, chromeOutlineWidth(outlineScale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawPath(gear); p->drawEllipse(QPointF(12, 12), 4.5, 4.5);
        break;
    }
    case I_CLIPBOARD:
    case I_CLIPBOARD_X:                // планшет; с крестиком — очистить
        p->drawRoundedRect(QRectF(5, 5, 14, 16), 1.5, 1.5);
        p->setBrush(Qt::white);
        p->drawRoundedRect(QRectF(9, 3, 6, 4), 1, 1);
        if (ic == I_CLIPBOARD_X) {
            p->drawLine(QPointF(10, 12), QPointF(14, 16));
            p->drawLine(QPointF(14, 12), QPointF(10, 16));
        }
        break;
    case I_NONE:
        break;
    }
    p->restore();
}

// Лицевая сторона кнопки: иконка сверху, подпись под ней (по центру, перенос по словам).
// Прозрачна для касаний — tapAt поднимается от неё к QPushButton.
class ButtonFace : public QWidget {
public:
    ButtonFace(Icon ic, const QString &t, QWidget *parent) : QWidget(parent), m_icon(ic), m_text(t) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    void setFace(Icon ic, const QString &t) { m_icon = ic; m_text = t; updateGeometry(); update(); }
    const QString &text() const { return m_text; }
    QSize sizeHint() const override {
        const QFontMetrics fm(font());
        return QSize(fm.width(m_text) + 2 * BTN_MARGIN + 4, fm.lineSpacing() + 8);
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPushButton *button = qobject_cast<QPushButton *>(parentWidget());
        const bool on = !button || button->isEnabled();
        const bool inverted = button && (button->isDown() || button->property("selectedTab").toBool());
        const QColor c = inverted ? QColor(Qt::white) : (on ? QColor(Qt::black) : QColor(160, 160, 160));
        const qreal h = BTN_PEN / 2.0;
        p.setPen(QPen(on ? QColor(Qt::black) : QColor(160, 160, 160), BTN_PEN));
        p.setBrush(inverted ? Qt::black : Qt::white);
        p.drawRoundedRect(QRectF(rect()).adjusted(h, h, -h, -h), BTN_RADIUS, BTN_RADIUS);
        p.setPen(c);
        p.setFont(font());
        if (m_icon == I_NONE) {            // кнопка без иконки — подпись по центру
            p.drawText(rect().adjusted(BTN_MARGIN, 0, -BTN_MARGIN, 0),
                       Qt::AlignCenter | Qt::TextWordWrap | Qt::TextWrapAnywhere, m_text);
            return;
        }
        const int top = 12;
        drawIcon(&p, m_icon, QRectF((width() - ICON_PX) / 2.0, top, ICON_PX, ICON_PX), c);
        p.setPen(c);
        const QRect tr(BTN_MARGIN, top + ICON_PX + 4, width() - 2 * BTN_MARGIN, height() - top - ICON_PX - 6);
        p.drawText(tr, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap | Qt::TextWrapAnywhere, m_text);
    }
private:
    Icon    m_icon;
    QString m_text;
};

// Компактные элементы навигации по образцу верхней панели Kobalt.
class ChromeButton : public QPushButton {
public:
    ChromeButton(Icon icon, const QString &text, QWidget *parent, bool framed = false)
        : QPushButton(parent), m_icon(icon), m_text(text), m_framed(framed) {
        setFocusPolicy(Qt::NoFocus);
        setAccessibleName(text);
    }
    void setChromeIcon(Icon icon) { if (m_icon != icon) { m_icon = icon; update(); } }
    void setIconScale(qreal scale) { m_iconScale = scale; update(); }
    void setLargePlainIcon(bool value) { m_largePlainIcon = value; update(); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        const bool pressed = isEnabled() && isDown() && !m_largePlainIcon;
        const QColor ink = pressed ? QColor(Qt::white) : (isEnabled() ? QColor(Qt::black) : QColor(165, 165, 165));
        if (pressed) p.fillRect(rect(), Qt::black);
        if (m_framed) {
            p.setRenderHint(QPainter::Antialiasing, true); p.setPen(QPen(ink, qMax(1.0, BTN_PEN)));
            p.setBrush(pressed ? Qt::black : Qt::white); p.drawRoundedRect(QRectF(rect()).adjusted(2, 2, -2, -2), BTN_RADIUS, BTN_RADIUS);
        }
        const int iconSize = qRound(ICON_PX * m_iconScale * ((m_icon == I_CHEV_UP || m_icon == I_CHEV_DOWN) ? 1.6 : 1.0));
        const int size = m_largePlainIcon ? qRound(qMin(height(), width()) * 1.08 * m_iconScale)
                                          : qMin(iconSize, qMin(height() - 8, width() - 8));
        if (size <= 0) return;
        const int left = m_text.isEmpty() ? (width() - size) / 2 : (m_framed ? 12 : 4);
        // Enlarging a toolbar icon must not thicken its outline compared with
        // the search lens, which is drawn at the unscaled toolbar size.
        const qreal outlineScale = m_largePlainIcon ? qRound(qMin(height(), width()) * 1.08) / qreal(size) : 1.0;
        drawIcon(&p, m_icon, QRectF(left, (height() - size) / 2, size, size), ink, outlineScale);
        if (!m_text.isEmpty()) {
            p.setPen(ink); p.setFont(font());
            p.drawText(QRect(left + size + 8, 0, width() - left - size - 8, height()),
                       Qt::AlignLeft | Qt::AlignVCenter, m_text);
        }
    }
private:
    Icon m_icon;
    QString m_text;
    bool m_framed;
    bool m_largePlainIcon = false;
    qreal m_iconScale = 1.0;
};

// Geometric plus/minus avoids font-dependent baseline offsets on Kobo.
class SettingStepButton : public QPushButton {
public:
    SettingStepButton(const QString &text, QWidget *parent) : QPushButton(text, parent), plus(text == QLatin1String("+")) {}
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing, true);
        const bool down = isEnabled() && isDown();
        const QColor ink = isEnabled() ? (down ? QColor(Qt::white) : QColor(Qt::black)) : QColor(170, 170, 170);
        p.fillRect(rect(), down ? Qt::black : Qt::white);
        p.setPen(QPen(ink, qMax(1.0, BTN_PEN))); p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(rect()).adjusted(BTN_PEN/2, BTN_PEN/2, -BTN_PEN/2, -BTN_PEN/2));
        const qreal length = qMin(width(), height()) * .48;
        const QPointF center(width() / 2.0, height() / 2.0);
        p.setPen(QPen(ink, qMax(2.0, BTN_PEN * 1.5), Qt::SolidLine, Qt::SquareCap));
        p.drawLine(center + QPointF(-length/2, 0), center + QPointF(length/2, 0));
        if (plus) p.drawLine(center + QPointF(0, -length/2), center + QPointF(0, length/2));
    }
private:
    bool plus;
};

// Рисованный переключатель: одинаково виден на Qt 5 и e-ink.
class SettingSwitch : public QPushButton {
public:
    explicit SettingSwitch(QWidget *parent) : QPushButton(parent) { setCheckable(true); setFocusPolicy(Qt::NoFocus); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing, true);
        const qreal h = qMax(12.0, qMin(height() - 12, width() - 12) * .85);
        const QRectF box((width()-h)/2, (height()-h)/2, h, h);
        const QColor ink = Qt::black;
        p.setPen(QPen(ink, qMax(1.5, h / 20.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(isChecked() ? Qt::black : Qt::white); p.drawRect(box);
        if (isChecked()) {
            p.setPen(QPen(Qt::white, qMax(1.5, h / 20.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPolygonF check; check << QPointF(box.left()+h*.18, box.top()+h*.52)
                << QPointF(box.left()+h*.42, box.top()+h*.75) << QPointF(box.left()+h*.84, box.top()+h*.24);
            p.drawPolyline(check);
        }
    }
};

// ---------- открытие книги и обновление библиотеки через Nickel ----------
// Функции libnickel вызываются по адресам из dlsym (все методы — с this в r0;
// возврат объекта по значению — скрытый указатель в r0):
//   VolumeManager::getById(id, db)          — статический, Volume по значению
//   Device::getCurrentDevice()              — статический, Device*
//   Device::getDbName() const               — QString const&
//   AbstractReadingViewMixin::showReader(this, Volume, QVector<ContentKey>, ctrl, Bookmark)
//       — 4 аргумента; Kobalt перехватывает вызовы этой функции изнутри libnickel (через PLT),
//         прямой вызов по адресу из dlsym идёт мимо перехвата → штатная читалка Nickel
//   ReadingViewMixin::showReaderOrInfo(this, Volume, Bookmark)
//       — тот же путь, что и тап в библиотеке Nickel → проходит через Kobalt
//   PlugWorkflowManager::sharedInstance() / PlugWorkflowManager::sync()
//       — запуск штатной индексации книг с сигналом завершения doneProcessing()
// this — «пустой» ReadingViewMixin: только указатель на его vtable (_ZTV16ReadingViewMixin + 8).
template <typename T> static T nsym(const char *n) { return reinterpret_cast<T>(dlsym(RTLD_DEFAULT, n)); }

static bool bookOpenAllowed() { return OPEN_BOOKS; }
static QString bookOpenDenial() {
    return bookOpenAllowed() ? QString() : u8("Открытие книг выключено в настройках");
}
static QString bookNotInLibraryMessage() {
    return u8("Книги нет в библиотеке Nickel. Обновите библиотеку устройства.");
}
#ifdef KOBROWSE_SETTINGS_TEST
static std::function<bool(const QString &, bool, QString &)> testBookOpener;
static std::function<bool(const std::function<void()> &, QString &)> testLibraryRescanner;
#endif
static bool openBook(const QString &path, bool viaKobalt, QString &err, bool *missingInLibrary = nullptr) {
    if (missingInLibrary) *missingInLibrary = false;
    // Enforce policy at the single gateway too, before looking up any private API.
    err = bookOpenDenial();
    if (!err.isEmpty()) { klog(u8("nickel-book: open refused by settings")); return false; }
    if (!safeLocalPath(u8(KOBROWSE_ROOT), path) || !QFileInfo(path).isFile()) {
        err = u8("Ссылка или файл вне накопителя недоступен");
        klog(u8("nickel-book: open refused; path is not a regular local file"));
        return false;
    }
#ifdef KOBROWSE_SETTINGS_TEST
    if (testBookOpener) {
        const bool ok = testBookOpener(path, viaKobalt, err);
        if (!ok && missingInLibrary && err == bookNotInLibraryMessage()) *missingInLibrary = true;
        return ok;
    }
#endif
    auto getCur  = nsym<void *(*)()>("_ZN6Device16getCurrentDeviceEv");
    auto getDb   = nsym<const QString &(*)(void *)>("_ZNK6Device9getDbNameEv");
    auto getById = nsym<void (*)(void *, const QString &, const QString &)>("_ZN13VolumeManager7getByIdERK7QStringS2_");
    auto isValid = nsym<bool (*)(void *)>("_ZNK6Volume7isValidEv");
    auto volDtor = nsym<void (*)(void *)>("_ZN6VolumeD1Ev");
    auto bmCtor  = nsym<void (*)(void *)>("_ZN8BookmarkC1Ev");
    auto bmDtor  = nsym<void (*)(void *)>("_ZN8BookmarkD1Ev");
    auto showRdr = nsym<void (*)(void *, void *, void *, void *, void *)>(
        "_ZN24AbstractReadingViewMixin10showReaderERK6VolumeRK7QVectorI10ContentKeyEP25AbstractLibraryControllerIS0_ERK8Bookmark");
    auto showOrI = nsym<void (*)(void *, void *, void *)>("_ZN16ReadingViewMixin16showReaderOrInfoERK6VolumeRK8Bookmark");
    auto vtRVM   = nsym<char *>("_ZTV16ReadingViewMixin");
    auto shNull  = nsym<void *>("_ZN10QArrayData11shared_nullE"); // пустой QVector указывает сюда
    QStringList missing;
    if (!getCur) missing << u8("Device::getCurrentDevice");
    if (!getDb) missing << u8("Device::getDbName");
    if (!getById) missing << u8("VolumeManager::getById");
    if (!isValid) missing << u8("Volume::isValid");
    if (!volDtor) missing << u8("Volume destructor");
    if (!bmCtor) missing << u8("Bookmark constructor");
    if (!bmDtor) missing << u8("Bookmark destructor");
    if (!vtRVM) missing << u8("ReadingViewMixin vtable");
    if (viaKobalt ? !showOrI : !showRdr) missing << (viaKobalt ? u8("ReadingViewMixin::showReaderOrInfo") : u8("AbstractReadingViewMixin::showReader"));
    if (!viaKobalt && !shNull) missing << u8("QArrayData::shared_null");
    if (!missing.isEmpty()) {
        err = u8("Эта прошивка не поддерживает открытие книг из kobrowse");
        klog(u8("nickel-book: private symbols missing: ") + missing.join(u8(", ")));
        return false;
    }
    klog(u8("nickel-book: required private symbols resolved; dispatch=%1")
         .arg(viaKobalt ? u8("showReaderOrInfo") : u8("showReader")));
    static void *mixin[16];                 // «пустой» ReadingViewMixin, живёт всё время
    mixin[0] = vtRVM + 8;

    klog(u8("nickel-book: Device::getCurrentDevice() call"));
    void *dev = getCur();
    if (!dev) {
        err = u8("Nickel: устройство не найдено");
        klog(u8("nickel-book: Device::getCurrentDevice -> null"));
        return false;
    }
    klog(u8("nickel-book: Device::getCurrentDevice -> non-null"));
    const QString db = getDb(dev);
    klog(u8("nickel-book: Device::getDbName returned; database name omitted"));
    const QString id = u8("file://") + path; // ContentID книги в базе Nickel

    alignas(8) char vol[256];               // с запасом: Volume = vptr + d-указатель
    std::memset(vol, 0, sizeof vol);
    klog(u8("nickel-book: VolumeManager::getById call; book id omitted"));
    getById(vol, id, db);
    klog(u8("nickel-book: VolumeManager::getById returned"));
    const bool validVolume = isValid(vol);
    klog(u8("nickel-book: Volume::isValid -> %1").arg(validVolume ? u8("true") : u8("false")));
    if (!validVolume) {
        volDtor(vol);
        klog(u8("nickel-book: Volume destructor returned after invalid lookup"));
        if (missingInLibrary) *missingInLibrary = true;
        err = bookNotInLibraryMessage();
        return false;
    }
    alignas(8) char bm[256];
    std::memset(bm, 0, sizeof bm);
    klog(u8("nickel-book: Bookmark constructor call"));
    bmCtor(bm);                             // пустая закладка — Nickel откроет с сохранённой позиции
    klog(u8("nickel-book: Bookmark constructor returned"));
    if (viaKobalt) {
        klog(u8("nickel-book: ReadingViewMixin::showReaderOrInfo call"));
        showOrI(mixin, vol, bm);
        klog(u8("nickel-book: showReaderOrInfo returned (void; reader handoff not verified)"));
    } else {
        void *vec = shNull;                 // пустой QVector<ContentKey>
        klog(u8("nickel-book: AbstractReadingViewMixin::showReader call"));
        showRdr(mixin, vol, &vec, nullptr, bm);
        klog(u8("nickel-book: showReader returned (void; reader handoff not verified)"));
    }
    bmDtor(bm);
    klog(u8("nickel-book: Bookmark destructor returned"));
    volDtor(vol);
    klog(u8("nickel-book: Volume destructor returned"));
    return true;
}

static int g_rescanSettleMs = 50;
static int g_rescanTimeoutMs = 120000;

static void runLibraryRescan(const std::function<void()> &onComplete = std::function<void()>(),
                             const std::function<void(const QString &)> &onFailure = std::function<void(const QString &)>()) {
#ifdef KOBROWSE_SETTINGS_TEST
    if (testLibraryRescanner) {
        QString rescanErr;
        if (!testLibraryRescanner(onComplete ? onComplete : std::function<void()>([]() {}), rescanErr)) {
            if (onFailure) onFailure(rescanErr.isEmpty() ? u8("Не удалось обновить библиотеку устройства.") : rescanErr);
        }
        return;
    }
#endif
    auto getWf = nsym<QObject *(*)()>("_ZN19PlugWorkflowManager14sharedInstanceEv");
    auto syncFn = nsym<void (*)(QObject *)>("_ZN19PlugWorkflowManager4syncEv");
    if (!getWf || !syncFn) {
        klog(u8("nickel-rescan: PlugWorkflowManager symbols missing"));
        if (onFailure) onFailure(u8("Эта прошивка не поддерживает обновление библиотеки из Kobrowse."));
        return;
    }
    QObject *wf = getWf();
    if (!wf) {
        klog(u8("nickel-rescan: PlugWorkflowManager::sharedInstance -> null"));
        if (onFailure) onFailure(u8("Не удалось запустить обновление библиотеки устройства."));
        return;
    }
    if (!onComplete && !onFailure) {
        klog(u8("nickel-rescan: calling PlugWorkflowManager::sync() on close"));
        syncFn(wf);
        return;
    }
    QObject *guard = new QObject(QCoreApplication::instance());
    QAction *doneAction = new QAction(guard);
    QTimer *timeout = new QTimer(guard);
    timeout->setSingleShot(true);
    timeout->setInterval(g_rescanTimeoutMs);
    std::shared_ptr<bool> complete = std::make_shared<bool>(false);
    QObject::connect(doneAction, &QAction::triggered, guard, [guard, complete, onComplete]() {
        if (*complete) return;
        *complete = true;
        klog(u8("nickel-rescan: doneProcessing received"));
        QTimer *settle = new QTimer(guard);
        settle->setSingleShot(true);
        settle->setInterval(g_rescanSettleMs);
        QObject::connect(settle, &QTimer::timeout, guard, [guard, onComplete]() {
            guard->deleteLater();
            if (onComplete) onComplete();
        });
        settle->start();
    });
    QObject::connect(timeout, &QTimer::timeout, guard, [guard, complete, onFailure]() {
        if (*complete) return;
        *complete = true;
        klog(u8("nickel-rescan: timed out waiting for doneProcessing"));
        guard->deleteLater();
        if (!g_usbClosingWindows.load() && onFailure)
            onFailure(u8("Превышено время ожидания обновления библиотеки."));
    });
    if (!QObject::connect(wf, SIGNAL(doneProcessing()), doneAction, SLOT(trigger()), Qt::QueuedConnection)) {
        klog(u8("nickel-rescan: failed to connect doneProcessing signal"));
        delete guard;
        if (onFailure) onFailure(u8("Не удалось подписаться на завершение обновления библиотеки."));
        return;
    }
    timeout->start();
    klog(u8("nickel-rescan: calling PlugWorkflowManager::sync()"));
    syncFn(wf);
}

static void rescanLibraryAndOpenBook(const QString &path,
                                     const std::function<void()> &onSuccess,
                                     const std::function<void(const QString &)> &onFailure) {
    auto finishAfterRescan = [path, onSuccess, onFailure]() {
        if (g_usbClosingWindows.load()) return;
        QString err;
        if (openBook(path, true, err)) {
            if (onSuccess) onSuccess();
        } else {
            if (onFailure) onFailure(err);
        }
    };
    runLibraryRescan(finishAfterRescan, onFailure);
}

static QWidget *koboHostWindow();
static bool enforceMinimumFirmware();

// ================= ПОИСК КНИГ =================
// Открывается кнопкой «Поиск» в окне kobrowse (и по сигналу /tmp/ksearch.open).
static const char *KSEARCH_TRIGGER = "/tmp/ksearch.open";

// ---- раскладки в стиле Plato: 2 языка × 4 уровня (обычный, Shift, Alt, Shift+Alt) ----
struct KeyDef {
    QString role;   // out, Sft, Ret, Alt, Cmb, Spc, DB, DF, MB, MF
    double stretch;
};

struct KbLayout {
    QString name;
    QString outputs[4][3];   // [уровень][ряд]
    QVector<KeyDef> keys[4];
};

static KeyDef KD(const char *role, double stretch = 1.0) {
    KeyDef d; d.role = QString::fromUtf8(role); d.stretch = stretch; return d;
}

static QVector<KbLayout> makeLayouts() {
    QVector<KbLayout> layouts(4);
    const char *names[] = {"Русская · ЙЦУКЕН", "English · QWERTY", "?123", "=\\<"};
    const char *rows[4][3] = {
        {"йцукенгшщзх", "фывапролджэ", "ячсмитьбю"},
        {"qwertyuiop", "asdfghjkl", "zxcvbnm"},
        {"@#$_&-+()/", "*\"':;!?", ""},
        {"~`|•√π÷×§∆", "£¢€¥^°={}\\", "%©®™✓[]"}
    };
    for (int mode = 0; mode < layouts.size(); ++mode) {
        KbLayout &l = layouts[mode];
        l.name = u8(names[mode]);
        for (int r = 0; r < 3; ++r) {
            const QString chars = u8(rows[mode][r]);
            for (int level = 0; level < 4; ++level)
                l.outputs[level][r] = (mode < 2 && level % 2) ? chars.toUpper() : chars;
            if ((mode < 2 && r == 2) || (mode >= 2 && chars.size() == 7))
                l.keys[r] << KD(mode < 2 ? "Sft" : (mode == 2 ? "More" : "Symbols"), mode == 0 ? 1.0 : 1.53);
            for (int i = 0; i < chars.size(); ++i) l.keys[r] << KD("out");
            if ((mode < 2 && r == 2) || (mode >= 2 && chars.size() == 7)) l.keys[r] << KD("DB", mode == 0 ? 1.0 : 1.53);
        }
        if (mode < 2) {
            l.keys[3] << KD("Symbols", 1.25) << KD("Comma") << KD("Lang") << KD("MB")
                      << KD("Spc", 4.78) << KD("MF") << KD("Period") << KD("Ret", 1.25);
        } else {
            l.keys[3] << KD("ABC", 1.25) << KD("MB") << KD("Spc", 5.8) << KD("MF") << KD("Ret", 1.25);
        }
    }
    return layouts;
}

static int g_keyboardLayout = 0, g_keyboardLanguage = 0;
static int keyboardLayoutForRole(const QString &role) {
    if (role == "Symbols") return 2;
    if (role == "More") return 3;
    if (role == "ABC") return g_keyboardLanguage;
    return -1;
}
static const QVector<KbLayout> KB = makeLayouts();
static const QVector<KeyDef> KB_DIGITS(10, KD("Digit"));
static QString keyboardDigit(int column) { return QString::number((column + 1) % 10); }
static QString keyboardHoldDigit(int layout, int row, int column) {
    return layout < 2 && row == 0 && column >= 0 && column < 10 ? keyboardDigit(column) : QString();
}


static QString roleLabel(const QString &role) {
    if (role == "Sft") return u8("Shift");
    if (role == "Ret") return u8("Return");
    if (role == "Symbols") return u8("?123");
    if (role == "More") return u8("=\\<");
    if (role == "Comma") return u8(",");
    if (role == "Period") return u8(".");
    if (role == "Alt") return u8("Alt");
    if (role == "Cmb") return u8("Cmb");
    if (role == "Spc") return u8("Space");
    if (role == "DB")  return u8("DelBwd");
    if (role == "DF")  return u8("DelFwd");
    if (role == "MB")  return u8("MoveBwd");
    if (role == "MF")  return u8("MoveFwd");
    return role;
}

static bool hasLongAction(const QString &role) {
    return role == "DB" || role == "DF" || role == "MB" || role == "MF";
}

static bool isIconRole(const QString &role) {
    return role == "DB" || role == "DF" || role == "MB" || role == "MF" ||
           role == "Sft" || role == "Ret" || role == "Cls" || role == "Book" || role == "Lang";
}

// Полная таблица DEFAULT_COMBINATIONS из Plato (doc/MANUAL.md, keyboard.rs).
static const QHash<QString, QString> &combinations() {
    static QHash<QString, QString> m;
    if (m.isEmpty()) {
        static const char *lines[] = {
            "oe œ", "Oe Œ", "ae æ", "AE Æ", "c, ç", "C, Ç",
            "a; ą", "e; ę", "A; Ą", "E; Ę",
            "a~ ã", "o~ õ", "n~ ñ", "A~ Ã", "O~ Õ", "N~ Ñ",
            "a' á", "e' é", "i' í", "o' ó", "u' ú", "y' ý", "z' ź", "s' ś", "c' ć", "n' ń",
            "A' Á", "E' É", "I' Í", "O' Ó", "U' Ú", "Y' Ý", "Z' Ź", "S' Ś", "C' Ć", "N' Ń",
            "a` à", "e` è", "i` ì", "o` ò", "u` ù", "A` À", "E` È", "I` Ì", "O` Ò", "U` Ù",
            "a^ â", "e^ ê", "i^ î", "o^ ô", "u^ û", "w^ ŵ", "y^ ŷ",
            "A^ Â", "E^ Ê", "I^ Î", "O^ Ô", "U^ Û", "W^ Ŵ", "Y^ Ŷ",
            "a: ä", "e: ë", "i: ï", "o: ö", "u: ü", "y: ÿ",
            "A: Ä", "E: Ë", "I: Ï", "O: Ö", "U: Ü", "Y: Ÿ",
            "u\" ű", "o\" ő", "U\" Ű", "O\" Ő",
            "z. ż", "Z. Ż", "th þ", "Th Þ", "ao å", "Ao Å",
            "l/ ł", "d/ đ", "o/ ø", "L/ Ł", "D/ Đ", "O/ Ø",
            "mu µ", "l- £", "pp ¶", "so §", "|- †", "|= ‡",
            "ss ß", "Ss ẞ", "o_ º", "a_ ª", "oo °",
            "!! ¡", "?? ¿", ".- ·", ".= •", ".> ›", ".< ‹",
            "'1 ′", "'2 ″", "[[ ⟦", "]] ⟧",
            "+- ±", "-: ÷", "<= ≤", ">= ≥", "=/ ≠", "-, ¬", "~~ ≈",
            "<< «", ">> »",
            "12 ½", "13 ⅓", "23 ⅔", "14 ¼", "34 ¾", "15 ⅕", "25 ⅖", "35 ⅗", "45 ⅘",
            "16 ⅙", "56 ⅚", "18 ⅛", "38 ⅜", "58 ⅝", "78 ⅞",
            "#f ♭", "#n ♮", "#s ♯", "%o ‰",
            "e= €", "or ®", "oc ©", "op ℗", "tm ™"
        };
        for (unsigned i = 0; i < sizeof(lines) / sizeof(*lines); ++i) {
            const QString s = QString::fromUtf8(lines[i]);
            const int sp = s.indexOf(QLatin1Char(' '));
            if (sp > 0) m.insert(s.left(sp), s.mid(sp + 1));
        }
    }
    return m;
}

// Клавиша с векторной иконкой вместо длинной подписи. Фон/рамку рисует QSS,
// иконку — QPainter в том же цвете, что и текст (жёсткая инверсия при pressed/locked).
class KeyButton : public QPushButton {
public:
    explicit KeyButton(QWidget *parent = nullptr) : QPushButton(parent) {}
protected:
    void paintEvent(QPaintEvent *e) override {
        QPushButton::paintEvent(e);
        const QString role = property("role").toString();
        const QString digit = property("holdDigit").toString();
        if (!digit.isEmpty()) {
            QPainter p(this);
            QFont hint(font());
            hint.setPixelSize(qMax(8, qRound(height() * .23)));
            p.setFont(hint);
            p.setPen(isDown() ? QColor(220, 220, 220) : QColor(95, 95, 95));
            const int inset = qMax(2, qRound(height() * .06));
            p.drawText(rect().adjusted(inset, inset, -inset, -inset), Qt::AlignTop | Qt::AlignRight, digit);
        }
        if (!isIconRole(role) || (role == u8("Ret") && !text().isEmpty())) return;

        const bool inverted = isDown() || property("locked").toBool();
        const QColor ink = inverted ? QColor(Qt::white) : QColor(Qt::black);

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        QPen pen(ink);
        pen.setWidthF(qMax(2.5, height() * .055));
        pen.setJoinStyle(Qt::MiterJoin);
        pen.setCapStyle(Qt::SquareCap);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);

        const qreal w = qreal(width());
        const qreal h = qreal(height());
        const qreal cx = w / 2.0;
        const qreal cy = h / 2.0;

        if (role == "Lang") {
            const qreal r = qMin(w, h) * .29;
            p.drawEllipse(QPointF(cx, cy), r, r);
            p.drawEllipse(QPointF(cx, cy), r * .45, r);
            p.drawLine(QPointF(cx - r, cy), QPointF(cx + r, cy));
            return;
        }

        if (role == "Cls") {
            const qreal m = qMin(w, h) * 0.28;
            p.drawLine(QPointF(m, m), QPointF(w - m, h - m));
            p.drawLine(QPointF(w - m, m), QPointF(m, h - m));
            return;
        }

        if (role == "MB" || role == "MF") {
            const bool left = (role == "MB");
            const qreal xa = w * 0.20;
            const qreal xb = w * 0.80;
            const qreal tipX = left ? xa : xb;
            const qreal tailX = left ? xb : xa;
            p.drawLine(QPointF(tailX, cy), QPointF(tipX, cy));
            const qreal wing = w * 0.15;
            const qreal dy = h * 0.17;
            const qreal bx = left ? (tipX + wing) : (tipX - wing);
            p.drawLine(QPointF(tipX, cy), QPointF(bx, cy - dy));
            p.drawLine(QPointF(tipX, cy), QPointF(bx, cy + dy));
            return;
        }

        if (role == "Book") {
            const qreal s = qMin(w, h) * 0.54;
            const qreal ox = (w - s) / 2.0;
            const qreal oy = (h - s) / 2.0;
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.translate(ox, oy);
            p.scale(s / 24.0, s / 24.0);
            p.setPen(QPen(ink, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPainterPath leftPage;
            leftPage.moveTo(3.5, 5.5);
            leftPage.quadTo(8.0, 4.7, 12.0, 6.8);
            leftPage.lineTo(12.0, 19.2);
            leftPage.quadTo(8.0, 17.1, 3.5, 17.9);
            leftPage.closeSubpath();
            p.drawPath(leftPage);
            QPainterPath rightPage;
            rightPage.moveTo(12.0, 6.8);
            rightPage.quadTo(16.0, 4.7, 20.5, 5.5);
            rightPage.lineTo(20.5, 17.9);
            rightPage.quadTo(16.0, 17.1, 12.0, 19.2);
            rightPage.closeSubpath();
            p.drawPath(rightPage);
            p.restore();
            return;
        }

        if (role == "DB" || role == "DF") {
            const bool back = (role == "DB");
            const bool barCell = property("barCell").toBool();
            const qreal boxW = barCell ? qMin(w, h) * 0.72 : w;
            const qreal boxH = barCell ? qMin(w, h) * 0.72 : h;
            const qreal ox = (w - boxW) / 2.0;
            const qreal oy = (h - boxH) / 2.0;
            const qreal midY = oy + boxH * 0.50;
            if (barCell) {
                p.setRenderHint(QPainter::Antialiasing, true);
                pen.setWidthF(qMax(2.5, qMin(w, h) * 0.055));
                pen.setJoinStyle(Qt::RoundJoin);
                pen.setCapStyle(Qt::RoundCap);
                p.setPen(pen);
            }
            QPolygonF poly;
            if (back) {
                poly << QPointF(ox + boxW * 0.80, oy + boxH * 0.24)
                     << QPointF(ox + boxW * 0.42, oy + boxH * 0.24)
                     << QPointF(ox + boxW * 0.16, midY)
                     << QPointF(ox + boxW * 0.42, oy + boxH * 0.76)
                     << QPointF(ox + boxW * 0.80, oy + boxH * 0.76);
            } else {
                poly << QPointF(ox + boxW * 0.20, oy + boxH * 0.24)
                     << QPointF(ox + boxW * 0.58, oy + boxH * 0.24)
                     << QPointF(ox + boxW * 0.84, midY)
                     << QPointF(ox + boxW * 0.58, oy + boxH * 0.76)
                     << QPointF(ox + boxW * 0.20, oy + boxH * 0.76);
            }
            p.drawPolygon(poly);
            const qreal xx = ox + (back ? boxW * 0.61 : boxW * 0.39);
            const qreal r = qMin(boxW * 0.095, boxH * 0.12);
            p.drawLine(QPointF(xx - r, midY - r), QPointF(xx + r, midY + r));
            p.drawLine(QPointF(xx + r, midY - r), QPointF(xx - r, midY + r));
            return;
        }

        if (role == "Sft") {
            QPolygonF arrow;
            arrow << QPointF(cx, h * 0.16)
                  << QPointF(w * 0.76, h * 0.48)
                  << QPointF(w * 0.62, h * 0.48)
                  << QPointF(w * 0.62, h * 0.80)
                  << QPointF(w * 0.38, h * 0.80)
                  << QPointF(w * 0.38, h * 0.48)
                  << QPointF(w * 0.24, h * 0.48);
            if (property("locked").toBool()) {
                p.setBrush(QBrush(ink));
                p.drawPolygon(arrow);
                p.setBrush(Qt::NoBrush);
            } else {
                p.drawPolygon(arrow);
            }
            return;
        }

        if (role == "Ret") {
            p.drawLine(QPointF(w * 0.78, h * 0.28), QPointF(w * 0.78, h * 0.62));
            p.drawLine(QPointF(w * 0.78, h * 0.62), QPointF(w * 0.24, h * 0.62));
            p.drawLine(QPointF(w * 0.24, h * 0.62), QPointF(w * 0.38, h * 0.48));
            p.drawLine(QPointF(w * 0.24, h * 0.62), QPointF(w * 0.38, h * 0.76));
        }
    }
};

// Строка запроса: свой виджет, курсор виден, тап ставит курсор в позицию.
class QueryField : public QWidget {
public:
    QueryField(QWidget *parent, const QFont &f) : QWidget(parent), m_f(f), m_cursor(0) {
        setAttribute(Qt::WA_StyledBackground, true);
        setStyleSheet(u8("background-color:#FFFFFF;border:none;border-radius:0px;"));
        setMinimumHeight(0);
    }
    void setHorizontalInset(int px) { m_inset = qMax(8, px); update(); }
    void setQueryFont(const QFont &f) { m_f = f; update(); }
    void setText(const QString &t) { m_text = t; m_cursor = qBound(0, m_cursor, m_text.length()); update(); }
    void setCursor(int c) { m_cursor = qBound(0, c, m_text.length()); update(); }
    QString text() const { return m_text; }
    int cursorAt(const QPoint &p) const {
        const int start = visibleStart(); const QFontMetrics fm(m_f);
        int x = m_inset;
        for (int i = start; i < m_text.length(); ++i) {
            const int w = fm.width(QString(m_text.at(i)));
            if (x + w / 2 > p.x()) return i;
            x += w;
        }
        return m_text.length();
    }
    std::function<void(const QPoint &)> onTap;
protected:
    void mousePressEvent(QMouseEvent *e) override {
        if (onTap) onTap(e->pos());
        QWidget::mousePressEvent(e);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setFont(m_f); p.setPen(Qt::black);
        const int start = visibleStart();
        const QString shown = m_text.mid(start);
        p.drawText(rect().adjusted(m_inset, 0, -m_inset, 0), Qt::AlignLeft | Qt::AlignVCenter, shown);
        const int cx = m_inset + QFontMetrics(m_f).width(shown.left(qMax(0, m_cursor - start)));
        const int cm = qMax(4, qRound(height() * 0.18));
        p.drawLine(cx, cm, cx, height() - cm);
        p.drawLine(cx + 1, cm, cx + 1, height() - cm);
    }
private:
    int visibleStart() const {
        const QFontMetrics fm(m_f); const int avail = qMax(width() - 2 * m_inset, 60);
        int s = 0; while (s < m_text.length() && fm.width(m_text.mid(s)) > avail) ++s;
        return s;
    }
    QFont m_f; QString m_text; int m_cursor; int m_inset = 12;
};

// ---- список результатов поиска ----

// Строка результата: имя целиком в 1–3+ строки, отступы сверху/снизу PAD_V,
// снизу чёрная разделительная линия. Только #FFFFFF / #000000, без выключки.
class ResultDelegate : public QStyledItemDelegate {
public:
    ResultDelegate(QWidget *view, const QFont &f, int padH = 16)
        : QStyledItemDelegate(view), m_view(view), m_f(f), m_padH(qMax(8, padH)) {
        m_sub = m_f;
        m_sub.setPixelSize(qMax(11, qRound(m_f.pixelSize() * 0.72)));
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &idx) const override {
        qreal h = layoutText(idx.data().toString(), m_f, nameWidth());
        const QString sub = idx.data(Qt::UserRole + 1).toString();
        if (!sub.isEmpty()) h += 3 + QFontMetrics(m_sub).lineSpacing();
        return QSize(m_view->width(), int(h) + 2 * PAD_V + 1);
    }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
        p->save();
        p->fillRect(o.rect, QColor(0xFF, 0xFF, 0xFF));
        p->setPen(QColor(0x00, 0x00, 0x00));
        const qreal mainH = layoutText(idx.data().toString(), m_f, nameWidth(), p,
                                       QPointF(o.rect.left() + m_padH, o.rect.top() + PAD_V));
        const QString sub = idx.data(Qt::UserRole + 1).toString();
        if (!sub.isEmpty()) {
            p->setFont(m_sub);
            p->setPen(QColor(0x44, 0x44, 0x44));
            const QFontMetrics sfm(m_sub);
            p->drawText(QRect(o.rect.left() + m_padH, int(o.rect.top() + PAD_V + mainH + 3),
                              int(nameWidth()), sfm.lineSpacing()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        sfm.elidedText(sub, Qt::ElideMiddle, int(nameWidth())));
            p->setPen(QColor(0x00, 0x00, 0x00));
        }
        p->setPen(QPen(QColor(150, 150, 150), 1, Qt::SolidLine, Qt::FlatCap));
        p->drawLine(o.rect.bottomLeft(), o.rect.bottomRight());
        p->restore();
    }
private:
    enum { PAD_V = 10 };
    qreal nameWidth() const { return qMax(100, m_view->width() - 2 * m_padH); }
    QWidget *m_view; QFont m_f, m_sub; int m_padH;
};

// Надпись, которую рисуем по символам: набор всей строки некоторыми гарнитурами добавляет
// разрядку, которой нет ни в letterSpacing, ни в ширинах отдельных букв.
// Посимвольный вывод даёт гарантированно плотный текст.
class PlainLabel : public QLabel {
public:
    explicit PlainLabel(const QString &t, QWidget *parent = nullptr) : QLabel(t, parent) {}
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setPen(palette().color(QPalette::WindowText));
        const QFont f = font();
        p.setFont(f);
        const QFontMetrics fm(f);
        const QString t = text();
        const int y = (height() - fm.height()) / 2 + fm.ascent();
        int x = 0;
        for (int i = 0; i < t.size(); ++i) {
            const QString ch(t.at(i));
            p.drawText(x, y, ch);
            x += fm.width(ch);
        }
    }
};

// Шрифт списка результатов поиска: кегль SEARCH_LIST_PX.
// Трекинг, межсловный интервал и растяжение сброшены явно: буквы и слова не раздвигаются.
static QFont makeListFont(const QFont &base) {
    QFont f = SEARCH_LIST_FONT.isEmpty() ? base : QFont(SEARCH_LIST_FONT);
    f.setPixelSize(SEARCH_LIST_PX);
    f.setBold(false);
    f.setLetterSpacing(QFont::AbsoluteSpacing, 0);
    f.setWordSpacing(0);
    f.setStretch(QFont::Unstretched);
    return f;
}

// Одинаковая настройка QTreeWidget для списков как в kobrowse.
static void setupResultList(QTreeWidget *list, const QFont &f, int padH = 16) {
    list->setFont(f);
    list->setColumnCount(1);
    list->setHeaderHidden(true);
    list->setRootIsDecorated(false);
    list->setIndentation(0);
    list->setUniformRowHeights(false);                  // высота строки по содержимому
    list->setItemDelegate(new ResultDelegate(list, f, padH));
    list->setSelectionMode(QAbstractItemView::NoSelection);
    list->setFocusPolicy(Qt::NoFocus);
    list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);   // для перетаскивания пальцем
    list->setStyleSheet(u8("QTreeWidget{background-color:#FFFFFF;border:none;}"));
}

// E-Ink: строгий монохром. Прямоугольные клавиши, рамка 1px, жёсткая инверсия
// при нажатии и при зафиксированном модификаторе — как у Plato.
static QString keyQss() {
    return QString::fromUtf8(
        "QPushButton{background-color:#FFFFFF;color:#000000;border:1px solid #000000;"
        "border-radius:0px;padding:0px;}"
        "QPushButton:pressed{background-color:#000000;color:#FFFFFF;}"
        "QPushButton[locked=\"true\"]{background-color:#000000;color:#FFFFFF;}"
    );
}

// Геометрия Plato: зазор между клавишами равен 0.06 от высоты клавиши.
static const double PADDING_RATIO = 0.06;
static double maxLayoutWidth(const KbLayout &L) {
    double m = 0;
    for (int r = 0; r < 3; ++r) {
        const QVector<KeyDef> &row = L.keys[r];
        double s = (row.size() + 1) * PADDING_RATIO;
        for (int i = 0; i < row.size(); ++i) s += row.at(i).stretch;
        m = qMax(m, s);
    }
    return m;
}

static double keyboardRowUnit(const QVector<KeyDef> &row, int available, int gap) {
    double width = 0;
    for (const KeyDef &key : row) width += key.stretch;
    return qMax(1, available - (row.size() + 1) * gap) / width;
}

class SearchWindow;
class TextEditorWindow;
class ImageViewerWindow;
static SearchWindow *g_search = nullptr;
static QPointer<TextEditorWindow> g_editor;
static QPointer<ImageViewerWindow> g_imageViewer;
static void attachSleepWindow(QWidget *window);
static void closeBrowserAfterBookOpen();
static bool hideBrowserForBookRescan();
static void restoreBrowserAfterBookRescan(bool wasVisible);
static void browserClosed(QWidget *window);
static void openNonBookSearchResult(QWidget *fallbackHost, const QString &path);

struct ConfirmationCardUi {
    QWidget *card = nullptr;
    QLabel *text = nullptr;
    QPushButton *noButton = nullptr;
    QPushButton *yesButton = nullptr;
};

// Карточка подтверждения в едином стиле с окном прогресса копирования (m_workCard / m_workCancel):
// слева — «Отмена» (confirmNo), справа — основное действие подтверждения (confirmYes).
static ConfirmationCardUi buildConfirmationCard(QWidget *parent, const QFont &textFont, const QFont &buttonFont) {
    ConfirmationCardUi ui;
    ui.card = new QWidget(parent);
    ui.card->setObjectName(u8("confirm"));
    ui.card->setAttribute(Qt::WA_StyledBackground, true);
    ui.card->setAutoFillBackground(true);
    ui.card->setStyleSheet(u8("QWidget#confirm{background:white;border:2px solid black;}"));

    QVBoxLayout *cardLayout = new QVBoxLayout(ui.card);
    const int cardPadH = qMax(20, qRound(32 * SCREEN_DPI / 300.0));
    const int cardPadV = qMax(18, qRound(26 * SCREEN_DPI / 300.0));
    cardLayout->setContentsMargins(cardPadH, cardPadV, cardPadH, cardPadV);
    cardLayout->setSpacing(qMax(14, qRound(20 * SCREEN_DPI / 300.0)));

    ui.text = new QLabel(ui.card);
    ui.text->setFont(textFont);
    ui.text->setAlignment(Qt::AlignCenter);
    ui.text->setWordWrap(true);
    ui.text->setStyleSheet(u8("border:none;background:transparent;padding:0;"));
    cardLayout->addWidget(ui.text);

    QHBoxLayout *btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 0, 0, 0);
    btnRow->setSpacing(qMax(12, qRound(18 * SCREEN_DPI / 300.0)));

    QFont btnFont = buttonFont;
    btnFont.setBold(true);
    const int btnMinH = qMax(44, qRound(BTN_HEIGHT * 1.15));

    ui.noButton = new QPushButton(u8("Отмена"), ui.card);
    ui.noButton->setObjectName(u8("confirmNo"));
    ui.noButton->setFont(btnFont);
    ui.noButton->setFocusPolicy(Qt::NoFocus);
    ui.noButton->setAutoDefault(false);
    ui.noButton->setMinimumHeight(btnMinH);
    ui.noButton->setStyleSheet(u8(
        "QPushButton#confirmNo{background:white;color:black;border:2px solid black;border-radius:6px;padding:10px 18px;}"
        "QPushButton#confirmNo:pressed{background:black;color:white;}"));

    ui.yesButton = new QPushButton(u8("Да"), ui.card);
    ui.yesButton->setObjectName(u8("confirmYes"));
    ui.yesButton->setFont(btnFont);
    ui.yesButton->setFocusPolicy(Qt::NoFocus);
    ui.yesButton->setAutoDefault(false);
    ui.yesButton->setMinimumHeight(btnMinH);
    ui.yesButton->setStyleSheet(u8(
        "QPushButton#confirmYes{background:black;color:white;border:2px solid black;border-radius:6px;padding:10px 18px;}"
        "QPushButton#confirmYes:pressed{background:white;color:black;}"));

    btnRow->addWidget(ui.noButton, 1);
    btnRow->addWidget(ui.yesButton, 1);
    cardLayout->addLayout(btnRow);
    ui.card->hide();
    return ui;
}

static void placeConfirmationCard(QWidget *owner, QWidget *card, bool compact = false) {
    if (!owner || !card) return;
    const int margin = qMax(16, GAP * 2);
    const int availableW = qMax(1, owner->width() - 2 * margin);
    int preferredW = compact ? qMax(240, qRound(400 * SCREEN_DPI / 300.0))
                                   : qMax(qRound(380 * SCREEN_DPI / 300.0), qRound(owner->width() * 0.78));
    if (compact) {
        const auto *cancel = card->findChild<QPushButton *>(u8("confirmNo"));
        const auto *go = card->findChild<QPushButton *>(u8("confirmYes"));
        if (cancel && go && card->layout()) {
            const auto margins = card->layout()->contentsMargins();
            preferredW = qMax(preferredW, margins.left() + margins.right() + qMax(12, qRound(18 * SCREEN_DPI / 300.0))
                              + 2 * qMax(cancel->sizeHint().width(), go->sizeHint().width()));
        }
    }
    const int w = qMin(availableW, qMax(240, preferredW));
    card->setFixedWidth(w);
    card->adjustSize();
    const int h = qMin(qMax(1, owner->height() - 2 * margin),
                       card->layout() && card->layout()->hasHeightForWidth()
                           ? card->layout()->heightForWidth(w)
                           : card->sizeHint().height());
    card->setGeometry((owner->width() - w) / 2, (owner->height() - h) / 2, w, h);
}

static QWidget *buildPageKeypad(QWidget *card, const QFont &font, QString &input,
                                const std::function<void()> &changed, const std::function<int()> &pageCount) {
    QWidget *pad = new QWidget(card);
    QGridLayout *keys = new QGridLayout(pad);
    keys->setContentsMargins(0, 0, 0, 0);
    keys->setSpacing(qMax(3, GAP / 2));
    for (int i = 0; i < 11; ++i) {
        const QString label = i == 10 ? u8("⌫") : QString::number((i + 1) % 10);
        QPushButton *key = new QPushButton(label, pad);
        QFont digitFont = font;
        if (font.pixelSize() > 0) digitFont.setPixelSize(qRound(font.pixelSize() * 1.12));
        key->setFont(digitFont);
        key->setMinimumHeight(qMax(38, BTN_HEIGHT));
        key->setFocusPolicy(Qt::NoFocus);
        keys->addWidget(key, i / 3, i % 3);
        QObject::connect(key, &QPushButton::clicked, pad, [&input, changed, pageCount, i, label]() {
            if (i == 10) input.chop(1);
            else if (input.size() < QString::number(qMax(1, pageCount())).size()) input += label;
            changed();
        });
    }
    static_cast<QVBoxLayout *>(card->layout())->insertWidget(1, pad);
    return pad;
}

static void updatePageKeypad(QLabel *text, QPushButton *go, const QString &input, int total) {
    const int page = input.toInt();
    // Only fixed text and numeric key input are inserted into this markup.
    text->setText(KobrowseUi::pagePrompt()
                  .arg(total).arg(input.isEmpty() ? u8("&nbsp;&nbsp;&nbsp;&nbsp;&nbsp;") : input));
    go->setEnabled(page >= 1 && page <= total);
}

class SearchWindow : public QWidget {
#ifdef KOBROWSE_SETTINGS_TEST
    friend class SettingsUiTest;
#endif
public:
    explicit SearchWindow(QWidget *parent) : QWidget(parent), m_layout(g_keyboardLayout), m_shift(0), m_alt(0), m_combine(false) {
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAutoFillBackground(true);
        setStyleSheet(u8("QWidget{background-color:#FFFFFF;color:#000000;}"));
        const QString face = avenirFont().family();
        const double uiScale = SCREEN_DPI / 300.0;
        const int textInset = qMax(14, GAP + qRound(20 * uiScale));

        QFont f(u8("Georgia")); f.setStyleHint(QFont::Serif);
        f.setPixelSize(qMax(20, qRound(FONT_MSG * 1.45)));
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        f.setWordSpacing(0);
        f.setStretch(QFont::Unstretched);
        f.setBold(false);

        const QFont fList = makeListFont(QFont(face));
        QFont fKey(face);   fKey.setPixelSize(qMax(8, KEY_FONT_PX));   fKey.setBold(false);
        QFont inputFont = LIST_FONT.isEmpty() ? font() : QFont(LIST_FONT);
        inputFont.setPixelSize(ptToPx(12));
        QFont fFunc(face);  fFunc.setPixelSize(qMax(8, FUNC_PX));      fFunc.setBold(false);

        QVBoxLayout *lay = new QVBoxLayout(this);
        lay->setContentsMargins(0, qMax(4, qRound(8 * uiScale)), 0, qMax(6, GAP / 2));
        lay->setSpacing(0);

        m_deviceStatusBox = new QWidget(this);
        QHBoxLayout *statusLay = new QHBoxLayout(m_deviceStatusBox);
        statusLay->setContentsMargins(GAP, 0, GAP, 0);
        statusLay->setSpacing(0);
        m_deviceStatus = new DeviceStatusBar(m_deviceStatusBox, u8("/sys/class/power_supply"), u8(KOBROWSE_ROOT));
        m_deviceStatus->setScreenshotProvider([]() { return g_redirectScreenshots.load(); });
        QFont statusFont = avenirFont();
        statusFont.setPixelSize(qMax(12, qRound(26 * uiScale)));
        m_deviceStatus->setStatusFont(statusFont);
        m_deviceStatus->setScale(uiScale);
        statusLay->addWidget(m_deviceStatus);
        lay->addWidget(m_deviceStatusBox);

        m_entryPanel = new QWidget(this);
        m_entryPanel->setObjectName(u8("nameEntryPanel"));
        QVBoxLayout *panelLayout = new QVBoxLayout(m_entryPanel);
        panelLayout->setContentsMargins(0, qMax(6, qRound(10 * uiScale)), 0, 0);
        panelLayout->setSpacing(qMax(6, qRound(10 * uiScale)));

        m_titleRow = new QHBoxLayout();
        m_titleRow->setContentsMargins(textInset, 0, qMax(8, GAP), 0);
        m_titleRow->setSpacing(8);
        m_title = new PlainLabel(u8("Поиск"), m_entryPanel);
        m_title->setObjectName(u8("searchTitle"));
        m_title->setFont(f);
        m_titleRow->addWidget(m_title, 1);

        ChromeButton *closeBtn = new ChromeButton(I_CLOSE, QString(), m_entryPanel);
        closeBtn->setObjectName(u8("closeSearch"));
        closeBtn->setAccessibleName(u8("Закрыть"));
        closeBtn->setIconScale(1.45);
        const int closeSize = qMax(56, qRound(72 * uiScale));
        closeBtn->setFixedSize(closeSize, closeSize);
        connect(closeBtn, &QPushButton::clicked, [this]() { close(); });
        m_closeBtn = closeBtn;
        m_titleRow->addWidget(m_closeBtn, 0, Qt::AlignRight | Qt::AlignVCenter);
        panelLayout->addLayout(m_titleRow);

        const int barH = qMax(56, qMax(QFontMetrics(inputFont).height() + 24, qRound(84 * uiScale)));
        const int cellW = qMax(56, qRound(barH * 1.18));

        m_inputBar = new QWidget(m_entryPanel);
        m_inputBar->setObjectName(u8("searchInputBar"));
        m_inputBar->setAttribute(Qt::WA_StyledBackground, true);
        m_inputBar->setStyleSheet(u8("QWidget#searchInputBar{background:#fff;border-top:1px solid #000;border-bottom:2px solid #000;}"));
        QHBoxLayout *top = new QHBoxLayout(m_inputBar);
        m_inputRow = top;
        top->setContentsMargins(0, 1, 0, 2);
        top->setSpacing(0);

        m_field = new QueryField(m_inputBar, inputFont);
        m_field->setHorizontalInset(textInset);
        m_field->setFixedHeight(barH);
        m_field->onTap = [this](const QPoint &pos) {
            setCursorPos(m_field->cursorAt(pos));
            if (!isSearchKeyboardVisible()) beginInputProbe();
        };
        top->addWidget(m_field, 1);

        m_nativeField = new QLineEdit(m_inputBar);
        m_nativeField->setObjectName(u8("systemInputField"));
        m_nativeField->setFont(inputFont);
        m_nativeField->setFixedHeight(barH);
        m_nativeField->setStyleSheet(u8("QLineEdit{background:#fff;color:#000;border:none;border-radius:0px;padding:0 %1px;}").arg(textInset));
        m_nativeField->hide();
        top->addWidget(m_nativeField, 1);
        connect(m_nativeField, &QLineEdit::textChanged, [this](const QString &text) {
            m_field->setText(text); setCursorPos(m_nativeField->cursorPosition());
        });
        connect(m_nativeField, &QLineEdit::cursorPositionChanged, [this](int, int pos) { setCursorPos(pos); });
        connect(m_nativeField, &QLineEdit::returnPressed, [this]() { submitInput(); });

        const QString barCellQss = u8(
            "QPushButton{background-color:#FFFFFF;color:#000000;border:none;border-left:1px solid #000000;"
            "border-radius:0px;padding:0px;}"
            "QPushButton:pressed{background-color:#000000;color:#FFFFFF;}"
            "QPushButton[locked=\"true\"]{background-color:#000000;color:#FFFFFF;}");

        m_backspaceBtn = new KeyButton(m_inputBar);
        m_backspaceBtn->setObjectName(u8("nameBackspace"));
        m_backspaceBtn->setAccessibleName(u8("Очистить поле"));
        m_backspaceBtn->setProperty("role", "DB");
        m_backspaceBtn->setProperty("barCell", true);
        m_backspaceBtn->setFocusPolicy(Qt::NoFocus);
        m_backspaceBtn->setStyleSheet(barCellQss);
        m_backspaceBtn->setFixedSize(cellW, barH);
        connect(m_backspaceBtn, &QPushButton::clicked, this, [this]() {
            m_nativeField->clear();
            m_field->setText(QString());
            setCursorPos(0);
            if (!m_rename && !isSearchKeyboardVisible()) beginInputProbe();
        });
        top->addWidget(m_backspaceBtn);

        m_bookModeBtn = new KeyButton(m_inputBar);
        m_bookModeBtn->setObjectName(u8("searchBookScope"));
        m_bookModeBtn->setAccessibleName(u8("Область поиска: книги или все файлы"));
        m_bookModeBtn->setProperty("role", "Book");
        m_bookModeBtn->setProperty("barCell", true);
        m_bookModeBtn->setFocusPolicy(Qt::NoFocus);
        m_bookModeBtn->setStyleSheet(barCellQss);
        m_bookModeBtn->setFixedSize(cellW, barH);
        connect(m_bookModeBtn, &QPushButton::clicked, this, [this]() { setBooksOnly(!m_booksOnly); });
        top->addWidget(m_bookModeBtn);

        panelLayout->addWidget(m_inputBar);
        lay->addWidget(m_entryPanel);

        m_scopeBar = new QWidget(this);
        m_scopeBar->setObjectName(u8("searchScopeBar"));
        m_scopeBar->setAttribute(Qt::WA_StyledBackground, true);
        m_scopeBar->setStyleSheet(u8("QWidget#searchScopeBar{background:#fff;border-bottom:1px solid #000;}"));
        QHBoxLayout *scopeLay = new QHBoxLayout(m_scopeBar);
        scopeLay->setContentsMargins(textInset, qMax(6, qRound(10 * uiScale)), textInset, qMax(6, qRound(10 * uiScale)));
        scopeLay->setSpacing(0);
        m_scopeLabel = new QLabel(m_scopeBar);
        m_scopeLabel->setObjectName(u8("searchScopeLabel"));
        QFont scopeFont(face);
        scopeFont.setPixelSize(qMax(12, qRound(25 * uiScale)));
        scopeFont.setLetterSpacing(QFont::AbsoluteSpacing, qMax(0.5, 0.8 * uiScale));
        m_scopeLabel->setFont(scopeFont);
        scopeLay->addWidget(m_scopeLabel, 1);
        lay->addWidget(m_scopeBar);

        m_hintBox = new QWidget(this);
        QHBoxLayout *hintLay = new QHBoxLayout(m_hintBox);
        hintLay->setContentsMargins(textInset, qMax(10, qRound(18 * uiScale)), textInset, qMax(6, qRound(10 * uiScale)));
        hintLay->setSpacing(0);
        m_hintLabel = new QLabel(
            u8("Поиск не учитывает регистр. Нажмите «Поиск» на клавиатуре, чтобы начать."),
            m_hintBox);
        m_hintLabel->setObjectName(u8("searchHintLabel"));
        QFont hintFont(face);
        hintFont.setPixelSize(qMax(13, qRound(FONT_MSG * 0.92)));
        m_hintLabel->setFont(hintFont);
        m_hintLabel->setStyleSheet(u8("QLabel#searchHintLabel{color:#505050;background:transparent;}"));
        m_hintLabel->setWordWrap(true);
        hintLay->addWidget(m_hintLabel, 1);
        lay->addWidget(m_hintBox);

        // Клавиатура в стиле Plato: 4 ряда, геометрия считается от ширины окна.
        m_fKey = fKey; m_fFunc = fFunc;
        m_kbBox = new QWidget(this);
        m_kbLay = new QVBoxLayout(m_kbBox);
        m_kbLay->setContentsMargins(12, 6, 12, 0);
        m_kbLay->setSpacing(6);

        // Меню раскладок открывается долгим нажатием на Space.
        m_menu = new QFrame(this);
        m_menu->setFrameShape(QFrame::NoFrame);
        m_menu->setStyleSheet(u8("QFrame{background-color:#FFFFFF;border:1px solid #000000;}"));
        QVBoxLayout *mv = new QVBoxLayout(m_menu);
        mv->setContentsMargins(4, 4, 4, 4);
        mv->setSpacing(4);
        for (int i = 0; i < KB.size(); ++i) {
            QPushButton *b = new QPushButton(KB[i].name, m_menu);
            b->setFont(m_fFunc);
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet(keyQss());
            connect(b, &QPushButton::clicked, this, [this, i]() { setLayoutIndex(i); });
            mv->addWidget(b);
        }
        QPushButton *bCloseMenu = new QPushButton(u8("Закрыть"), m_menu);
        bCloseMenu->setFont(m_fFunc);
        bCloseMenu->setFocusPolicy(Qt::NoFocus);
        bCloseMenu->setStyleSheet(keyQss());
        connect(bCloseMenu, &QPushButton::clicked, this, [this]() { m_menu->hide(); });
        mv->addWidget(bCloseMenu);
        m_menu->hide();

        m_longTimer.setSingleShot(true);
        m_longTimer.setInterval(LONG_TAP_MS);
        connect(&m_longTimer, &QTimer::timeout, this, [this]() {
            if (m_longBtn) { m_longFired = true; onLongPress(m_longBtn); }
        });

        m_list = new QTreeWidget(this);
        setupResultList(m_list, fList, textInset);
        lay->addWidget(m_list, 1);

        m_rescanShade = new QWidget(this);
        m_rescanShade->setStyleSheet(u8("background-color:rgba(0,0,0,50);"));
        m_rescanShade->hide();
        m_rescanCard = buildConfirmationCard(this, fList, fList);
        m_rescanCard.yesButton->setText(u8("Обновить и открыть"));
        connect(m_rescanCard.noButton, &QPushButton::clicked, this, [this]() { hideRescanMenu(); });
        connect(m_rescanCard.yesButton, &QPushButton::clicked, this,
                [this]() { runRescanMenuAction(SearchActRescanOpen); });

        m_msg = new FooterNotice(this);
        QFont messageFont(face);
        messageFont.setPixelSize(FONT_MSG);
        m_msg->setFont(messageFont);
        m_msg->setFixedHeight(QFontMetrics(messageFont).lineSpacing() * 2 + 4);
        m_msg->hide();
        lay->addWidget(m_msg);
        lay->addWidget(m_kbBox);
        m_nativeSpace = new QWidget(this); m_nativeSpace->setFixedHeight(0); m_nativeSpace->hide();
        lay->addWidget(m_nativeSpace);
        m_nativeKeyboard = new NativeKeyboard(this, m_nativeField);
        m_nativeKeyboard->setLogger(isGeneralLoggingEnabled()
            ? std::function<void(const QString &)>([](const QString &message) { klog(message); })
            : std::function<void(const QString &)>());
        m_nativeKeyboard->submitted = [this]() { submitInput(); };
        m_nativeKeyboard->heightChanged = [this](int h) {
            if (!m_nativeActive) return;
            if (h <= 0) { m_nativeActive = false; useFallbackInput(); return; }
            m_nativeSpace->setFixedHeight(qMin(h, height())); m_nativeSpace->show();
            placeRescanMenu();
        };
        m_submitTimer.setSingleShot(true);
        connect(&m_submitTimer, &QTimer::timeout, [this]() { m_submitting = false; });
        m_inputTimer.setSingleShot(true); m_inputTimer.setInterval(800);
        connect(&m_inputTimer, &QTimer::timeout, [this]() { finishInputProbe(); });
        if (QGuiApplication::inputMethod())
            connect(QGuiApplication::inputMethod(), &QInputMethod::visibleChanged, this, [this]() { updateSystemInput(); });
        m_msgTimer.setSingleShot(true); m_msgTimer.setInterval(5000);
        connect(&m_msgTimer, &QTimer::timeout, this, [this]() { m_msg->setMessage(QString()); });

        updateScopeUi();
        qApp->installEventFilter(this);
    }

    void setBooksOnly(bool booksOnly) {
        if (m_booksOnly == booksOnly) {
            updateScopeUi();
            return;
        }
        m_booksOnly = booksOnly;
        updateScopeUi();
        if (m_hasSearched && !m_field->text().trimmed().isEmpty()) doSearch();
    }

    void startRename(const QString &name, const std::function<QString(const QString &)> &submit, const QString &title,
                     const QString &action = u8("Готово"), const std::function<void()> &cancelled = std::function<void()>(),
                     int initialCursor = -1) {
        m_rename = submit; m_cancelled = cancelled; m_title->setText(title); m_actionText = action;
        if (m_deviceStatusBox) m_deviceStatusBox->hide();
        if (m_bookModeBtn) m_bookModeBtn->hide();
        if (m_scopeBar) m_scopeBar->hide();
        if (m_hintBox) m_hintBox->hide();
        m_backspaceBtn->show();
        // Keep every gap and the error message inside a single opaque form.
        layout()->removeWidget(m_msg);
        layout()->setContentsMargins(0, 0, 0, qMax(6, GAP / 2));
        layout()->setSpacing(0);
        QVBoxLayout *panel = static_cast<QVBoxLayout *>(m_entryPanel->layout());
        panel->setContentsMargins(12, 10, 12, 8);
        if (m_titleRow) m_titleRow->setContentsMargins(0, 0, 0, 0);
        panel->addWidget(m_msg);
        m_msg->show();
        m_entryPanel->setAttribute(Qt::WA_StyledBackground, true);
        m_entryPanel->setAutoFillBackground(true);
        m_entryPanel->setStyleSheet(u8("QWidget#nameEntryPanel{background:#fff;border:2px solid #000;}"));
        m_inputBar->setStyleSheet(u8("QWidget#searchInputBar{background:#fff;border:1px solid #000;}"));
        m_inputRow->setContentsMargins(1, 1, 1, 1);
        m_nativeKeyboard->setActionText(action);
        QFont nameFont = LIST_FONT.isEmpty() ? font() : QFont(LIST_FONT);
        nameFont.setPixelSize(ptToPx(12));
        m_field->setFont(nameFont); m_field->setQueryFont(nameFont); m_nativeField->setFont(nameFont);
        const int controlSize = qMax(56, qMax(QFontMetrics(nameFont).height() + 24, m_field->height()));
        m_field->setFixedHeight(controlSize); m_nativeField->setFixedHeight(controlSize);
        m_backspaceBtn->setFixedSize(qMax(56, qRound(controlSize * 1.18)), controlSize);
        m_field->setText(name); setCursorPos(initialCursor < 0 ? name.size() : initialCursor);
        m_list->hide();
        setObjectName(u8("nameInputOverlay"));
        setAutoFillBackground(false);
        setAttribute(Qt::WA_StyledBackground, true);
        setStyleSheet(u8("QWidget#nameInputOverlay{background-color:rgba(0,0,0,120);color:#000;} QWidget{background-color:#fff;color:#000;}"));
        static_cast<QVBoxLayout *>(layout())->insertStretch(0, 1);
        updateKeys();
    }
    ~SearchWindow() { qApp->removeEventFilter(this); if (g_search == this) g_search = nullptr; }

protected:
    void closeEvent(QCloseEvent *event) override {
        m_longTimer.stop(); m_inputTimer.stop(); m_submitTimer.stop(); m_msgTimer.stop();
        qApp->removeEventFilter(this);
        if ((m_inputPending || m_systemInput) && QGuiApplication::inputMethod())
            QGuiApplication::inputMethod()->hide();
        if (g_usbClosingWindows.load()) {
            if (m_nativeField && m_nativeField->hasFocus()) m_nativeField->clearFocus();
            if (m_nativeKeyboard) {
                m_nativeKeyboard->setLogger(std::function<void(const QString &)>());
                // Освобождаем KeyboardFrame и контроллер Nickel синхронно только при
                // внешнем закрытии по сигналу USB, чтобы не удерживать ресурсы клавиатуры
                // перед umount /mnt/onboard. При обычном интерактивном close() (например,
                // из submitInput() по клавише «Готово» при создании папки/переименовании,
                // пока VirtualKeyboard::virtualKeyPress и KeyboardController::keyPress ещё
                // находятся на стеке вызовов) синхронное удаление контроллера приводит к
                // обращению к освобождённому объекту после возврата из сигнала; в штатном
                // пути KeyboardFrame скрывается, а уничтожается в ~SearchWindow() на DeferredDelete.
                m_nativeKeyboard->reset();
            }
        } else if (m_nativeKeyboard) {
            m_nativeKeyboard->hideKeyboard();
        }
        m_nativeActive = false; m_inputPending = false; m_systemInput = false;
        if (g_search == this) g_search = nullptr;
        if (!m_completed && m_cancelled) { const std::function<void()> cancel = m_cancelled; m_cancelled = std::function<void()>(); cancel(); }
        QWidget::closeEvent(event);
    }
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        if (m_deviceStatus && !m_rename) m_deviceStatus->refresh();
        if (!m_rename) updateScopeUi();
        const int w = qMax(240, this->width() - 24);
        if (m_kbBox && m_kbLay->count() && w != m_lastKbWidth) buildKeyboard();
        if (!m_keyboardDismissed || m_rename) beginInputProbe();
    }
    void hideEvent(QHideEvent *e) override {
        m_inputTimer.stop();
        m_longTimer.stop();
        m_touchActive = false;
        m_dismissGuardActive = false;
        hideRescanMenu();
        if ((m_inputPending || m_systemInput) && QGuiApplication::inputMethod()) QGuiApplication::inputMethod()->hide();
        if (m_nativeKeyboard) m_nativeKeyboard->hideKeyboard();
        m_nativeActive = false; m_inputPending = false; m_systemInput = false;
        QWidget::hideEvent(e);
    }
    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        const int w = qMax(240, this->width() - 24);
        if (m_kbBox && m_kbLay->count() && w != m_lastKbWidth) buildKeyboard();
        if (m_nativeActive && m_nativeKeyboard) m_nativeKeyboard->place();
        placeRescanMenu();
    }
    bool event(QEvent *e) override { if (handleTouch(e)) return true; return QWidget::event(e); }
    bool eventFilter(QObject *obj, QEvent *e) override {
        if (!isVisible()) return false;
        if (e->type() == QEvent::Paint && g_screenLoggingEnabled.load()) {
            traceSurfacePaint(obj, e, this, m_rename ? "name-input" : "search");
            traceSurfacePaint(obj, e, m_entryPanel, "name-input-card");
            traceSurfacePaint(obj, e, m_list->viewport(), "search-results");
            traceSurfacePaint(obj, e, m_kbBox, "search-keyboard");
            traceSurfacePaint(obj, e, m_rescanCard.card, "search-confirmation");
        }
        const QEvent::Type t = e->type();
        if (!(t == QEvent::TouchBegin || t == QEvent::TouchUpdate || t == QEvent::TouchEnd
              || t == QEvent::TouchCancel) || obj == this || !obj->isWidgetType()) return false;
        QWidget *w = static_cast<QWidget *>(obj);
        if ((m_inputPending || m_systemInput || m_nativeActive) && (w == m_nativeField || m_nativeField->isAncestorOf(w))) return false;
        if (m_nativeActive && m_nativeKeyboard->owns(w)) return false;
        if (isAncestorOf(w)) return handleTouch(e);
        if (w == window() || w->isAncestorOf(this)) {
            const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
            if (!pts.isEmpty() && rect().contains(mapFromGlobal(pts.first().screenPos().toPoint())))
                return handleTouch(e);
        }
        return false;
    }

private:
    bool isSearchKeyboardVisible() const {
        return m_nativeActive || m_systemInput || m_inputPending
            || (m_kbBox && m_kbBox->isVisible() && m_kbLay && m_kbLay->count() > 0);
    }
    void dismissSearchKeyboard() {
        screenTrace("action", m_rename ? "name-input" : "search", "hide-keyboard");
        if (m_rename) return;
        QRect dismissedRect;
        if ((m_nativeActive || m_systemInput || m_inputPending) && height() > 0 && width() > 0) {
            const int spaceH = (m_nativeSpace && m_nativeSpace->height() > 0)
                             ? m_nativeSpace->height()
                             : height() / 2;
            dismissedRect = QRect(0, qMax(0, height() - spaceH), width(), spaceH);
        } else if (m_kbBox && m_kbBox->isVisible() && m_kbLay && m_kbLay->count() > 0) {
            dismissedRect = m_kbBox->geometry();
        }
        m_touchActive = false;
        m_longTimer.stop();
        m_longBtn = nullptr;
        m_longFired = false;
        m_moved = false;
        m_twoFinger = false;
        if (!dismissedRect.isEmpty()) {
            m_dismissedKbRect = dismissedRect;
            m_dismissGuardTimer.restart();
            m_dismissGuardActive = true;
        }
        m_keyboardDismissed = true;
        m_inputTimer.stop();
        if (m_nativeField && m_nativeField->isVisible() && m_nativeField->text() == m_field->text()) {
            setCursorPos(m_nativeField->cursorPosition());
        }
        if ((m_inputPending || m_systemInput) && QGuiApplication::inputMethod())
            QGuiApplication::inputMethod()->hide();
        if (m_nativeKeyboard)
            m_nativeKeyboard->hideKeyboard();
        m_nativeActive = false;
        m_inputPending = false;
        m_systemInput = false;
        if (m_nativeField) m_nativeField->hide();
        if (m_nativeSpace) { m_nativeSpace->setFixedHeight(0); m_nativeSpace->hide(); }
        if (m_menu) m_menu->hide();
        if (m_kbBox) m_kbBox->hide();
        if (m_field) m_field->show();
        placeRescanMenu();
    }
    void beginInputProbe() {
        m_keyboardDismissed = false;
        m_dismissGuardActive = false;
        m_touchActive = false;
        if (m_inputPending || m_systemInput || m_nativeActive) return;
        const int initialCursor = m_cur;
        m_nativeField->setText(m_field->text()); m_nativeField->setCursorPosition(initialCursor);
        m_nativeActive = true;
        if (USE_NATIVE_KEYBOARD && m_nativeKeyboard && m_nativeKeyboard->showKeyboard()) {
            m_field->hide(); m_nativeField->show(); m_kbBox->hide();
            m_nativeKeyboard->place(); m_nativeField->setFocus(Qt::OtherFocusReason);
            return;
        }
        m_nativeActive = false;
        if (!USE_NATIVE_KEYBOARD || !QGuiApplication::inputMethod() || m_inputMethodUnavailable) { useFallbackInput(); return; }
        m_inputPending = true;
        m_nativeField->setText(m_field->text()); m_nativeField->setCursorPosition(initialCursor);
        m_field->hide(); m_nativeField->show(); m_nativeField->setFocus(Qt::OtherFocusReason);
        m_inputTimer.start(); QGuiApplication::inputMethod()->show();
        updateSystemInput();
    }
    void updateSystemInput() {
        QInputMethod *im = QGuiApplication::inputMethod();
        if (!im || (!m_inputPending && !m_systemInput)) return;
        if (im->isVisible() && isVisible()) {
            m_inputTimer.stop(); m_inputPending = false; m_systemInput = true;
            m_field->hide(); m_nativeField->show(); m_kbBox->hide();
            const int keyboardHeight = qBound(0, qRound(im->keyboardRectangle().height()), height() / 2);
            m_nativeSpace->setFixedHeight(keyboardHeight); m_nativeSpace->setVisible(keyboardHeight > 0);
        } else if (m_systemInput) {
            m_systemInput = false; useFallbackInput();
        }
    }
    void finishInputProbe() {
        if (!m_inputPending) return;
        if (QGuiApplication::inputMethod() && QGuiApplication::inputMethod()->isVisible()) updateSystemInput();
        else { m_inputPending = false; m_inputMethodUnavailable = true; useFallbackInput(); }
    }
    void useFallbackInput() {
        if (!m_kbLay->count()) buildKeyboard();
        m_field->setText(m_nativeField->text()); setCursorPos(m_nativeField->cursorPosition());
        m_nativeField->hide(); m_nativeSpace->hide(); m_field->show(); m_kbBox->show();
    }
    void submitInput() {
        if (m_submitting) return;
        m_submitting = true; m_submitTimer.start(0);
        releaseCombine();
        if (m_rename) { const QString error = m_rename(m_field->text()); if (error.isEmpty()) { m_completed = true; close(); } else showMsg(error); }
        else doSearch();
    }
    void insertText(const QString &s) {
        if (s.isEmpty()) return;
        const int c = cursorPos();
        m_field->setText(m_field->text().left(c) + s + m_field->text().mid(c));
        setCursorPos(c + s.length());
    }
    void insertChar(QChar ch) { insertText(QString(ch)); }
    void backspace() {
        const int c = cursorPos();
        if (c <= 0) return;
        const QString t = m_field->text();
        QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme, t);
        boundaries.setPosition(c); const int previous = boundaries.toPreviousBoundary();
        if (previous < 0) return;
        m_field->setText(t.left(previous) + t.mid(c)); setCursorPos(previous);
    }
    void deleteForward() {
        const int c = cursorPos(); const QString t = m_field->text();
        if (c >= t.length()) return;
        m_field->setText(t.left(c) + t.mid(c + 1));
    }
    void moveCursor(int d) { setCursorPos(cursorPos() + d); }
    int cursorPos() const { return m_cur; }
    void setCursorPos(int c) {
        m_cur = qBound(0, c, m_field->text().length());
        m_field->setCursor(m_cur);
    }
    static int wordStart(const QString &t, int pos) {
        int i = pos;
        while (i > 0 && t.at(i - 1).isSpace()) --i;
        while (i > 0 && !t.at(i - 1).isSpace()) --i;
        return i;
    }
    static int wordEnd(const QString &t, int pos) {
        const int n = t.length(); int i = pos;
        while (i < n && t.at(i).isSpace()) ++i;
        while (i < n && !t.at(i).isSpace()) ++i;
        return i;
    }
    void deleteWord(int dir) {
        const QString t = m_field->text(); const int c = cursorPos();
        if (dir < 0) {
            const int s = wordStart(t, c);
            if (s < c) { m_field->setText(t.left(s) + t.mid(c)); setCursorPos(s); }
        } else {
            const int e = wordEnd(t, c);
            if (e > c) m_field->setText(t.left(c) + t.mid(e));
        }
    }
    void moveWord(int dir) {
        const QString t = m_field->text();
        setCursorPos(dir < 0 ? wordStart(t, cursorPos()) : wordEnd(t, cursorPos()));
    }
    int level() const { return (m_shift > 0 ? 1 : 0) + (m_alt > 0 ? 2 : 0); }
    void releaseModifiers() {
        bool ch = false;
        if (m_shift == 1) { m_shift = 0; ch = true; }
        if (m_alt == 1) { m_alt = 0; ch = true; }
        if (ch) updateKeys();
    }
    void onOutputChar(const QString &s) {
        if (s.length() != 1) return;
        const QChar ch = s.at(0);
        if (m_combine) {
            m_combineBuf += ch;
            if (m_combineBuf.length() > 1) {
                const QHash<QString, QString> &cm = combinations();
                if (cm.contains(m_combineBuf)) insertText(cm.value(m_combineBuf));
                m_combineBuf.clear(); m_combine = false; updateKeys();
            }
        } else {
            insertChar(ch);
        }
        if (ch != QLatin1Char(' ')) releaseModifiers();
    }
    void releaseCombine() { m_combine = false; m_combineBuf.clear(); updateKeys(); }
    void onKeyClick(QPushButton *b) {
        screenTrace("action", m_rename ? "name-input" : "search", "keyboard-key");
        const QString role = b->property("role").toString();
        if (role == "out") { onOutputChar(b->text() == "&&" ? u8("&") : b->text()); return; }
        if (role == "Sft") { m_shift = (m_shift + 1) % 3; updateKeys(); return; }
        if (role == "Alt") { m_alt = (m_alt + 1) % 3; updateKeys(); return; }
        if (role == "Cmb") { m_combine = !m_combine; m_combineBuf.clear(); updateKeys(); return; }
        if (role == "Digit") { insertText(b->text()); return; }
        if (role == "Comma" || role == "Period") { insertText(roleLabel(role)); return; }
        const int nextLayout = role == "Lang" ? 1 - m_layout : keyboardLayoutForRole(role);
        if (nextLayout >= 0) { QTimer::singleShot(0, this, [this, nextLayout]() { setLayoutIndex(nextLayout); }); return; }
        if (role == "Spc") { insertChar(QLatin1Char(' ')); return; }
        if (role == "Ret") {
            submitInput(); return;
        }
        if (role == "DB") { backspace(); return; }
        if (role == "DF") { deleteForward(); return; }
        if (role == "MB") { moveCursor(-1); return; }
        if (role == "MF") { moveCursor(1); }
    }
    void onLongPress(QPushButton *b) {
        const QString digit = b->property("holdDigit").toString();
        if (!digit.isEmpty()) { insertText(digit); return; }
        const QString role = b->property("role").toString();
        if (role == "Spc") { showLayoutMenu(); return; }
        if (role == "DB") { deleteWord(-1); return; }
        if (role == "DF") { deleteWord(1); return; }
        if (role == "MB") { moveWord(-1); return; }
        if (role == "MF") { moveWord(1); }
    }
    QPushButton *buttonAt(const QPoint &p) const {
        for (QWidget *cur = childAt(p); cur && cur != this; cur = cur->parentWidget())
            if (QPushButton *b = qobject_cast<QPushButton *>(cur)) return b;
        return nullptr;
    }

    void buildKeyboard() {
        screenTrace("action", m_rename ? "name-input" : "search", "build-keyboard");
        // Удаляем старые ряды и кнопки, чтобы не оставалось дублей.
        m_longTimer.stop(); m_longBtn = nullptr; m_longFired = false;
        while (m_kbLay->count() > 0) { QLayoutItem *it = m_kbLay->takeAt(0); delete it; }
        for (int i = 0; i < m_btns.size(); ++i) delete m_btns.at(i);
        m_btns.clear();

        const KbLayout &L = KB[m_layout];
        const int availW = qMax(240, this->width() - 24);
        const double unit = double(availW) / maxLayoutWidth(L);
        const int kh = qMax(24, qRound(height() * 0.069));
        const int pad = qMax(2, qRound(availW * PADDING_RATIO / maxLayoutWidth(KB[0])));
        m_lastKbWidth = availW;
        m_kh = kh;

        // Шрифты клавиш рассчитываются от высоты клавиши.
        const int symPx = KEY_FONT_SET ? KEY_FONT_PX : qMax(10, qRound(kh * 0.52));
        const int funcPx = FUNC_FONT_SET ? FUNC_PX : qMax(8, qRound(kh * 0.34));
        m_fKey.setPixelSize(symPx);   m_fKey.setBold(false);
        m_fFunc.setPixelSize(funcPx); m_fFunc.setBold(false);

        if (m_menu) {
            const QList<QPushButton *> mbs = m_menu->findChildren<QPushButton *>();
            for (int i = 0; i < mbs.size(); ++i) {
                QFont mf = mbs.at(i)->font();
                mf.setPixelSize(funcPx);
                mf.setBold(false);
                mbs.at(i)->setFont(mf);
            }
        }

        m_kbLay->setSpacing(pad);
        for (int r = -1; r < 4; ++r) {
            if (r < 0 && m_layout != 2) continue;
            const QVector<KeyDef> &defs = r < 0 ? KB_DIGITS : L.keys[r];
            if (defs.isEmpty()) continue;
            const double rowUnit = r == 3 ? keyboardRowUnit(defs, availW, pad) : unit;
            QVector<int> widths;
            int sumW = 0;
            for (int i = 0; i < defs.size(); ++i) {
                const int wi = qMax(8, qRound(defs.at(i).stretch * rowUnit));
                widths << wi;
                sumW += wi;
            }
            // Центрируем ряд в availW: отступ = зазор + свободное место пополам.
            const int used = sumW + (defs.size() + 1) * pad;
            const int side = pad + qMax(0, (availW - used) / 2);

            QHBoxLayout *row = new QHBoxLayout();
            row->setContentsMargins(side, 0, side, 0);
            row->setSpacing(pad);
            int outIdx = 0;
            for (int i = 0; i < defs.size(); ++i) {
                const KeyDef &d = defs.at(i);
                QPushButton *b;
                const QString holdDigit = keyboardHoldDigit(m_layout, r, i);
                if (isIconRole(d.role) || !holdDigit.isEmpty()) {
                    KeyButton *ib = new KeyButton(m_kbBox);
                    ib->setText(QString());
                    b = ib;
                } else {
                    b = new QPushButton(m_kbBox);
                }
                b->setFont(isIconRole(d.role) ? m_fFunc : (d.role == "out" ? m_fKey : m_fFunc));
                b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                b->setFixedSize(widths.at(i), kh);
                b->setFocusPolicy(Qt::NoFocus);
                b->setStyleSheet(keyQss());
                b->setProperty("role", d.role);
                b->setProperty("row", r);
                if (!holdDigit.isEmpty()) b->setProperty("holdDigit", holdDigit);
                if (r < 0) b->setProperty("digit", i);
                b->setProperty("out", outIdx);
                if (d.role == "out") ++outIdx;
                connect(b, &QPushButton::clicked, this, [this, b]() { onKeyClick(b); });
                row->addWidget(b);
                m_btns << b;
            }
            m_kbLay->addLayout(row);
        }
        updateKeys();
    }

    void updateKeys() {
        const KbLayout &L = KB[m_layout];
        const int lv = level();
        for (int i = 0; i < m_btns.size(); ++i) {
            QPushButton *b = m_btns.at(i);
            const QString role = b->property("role").toString();
            if (role == "out") {
                const int r = b->property("row").toInt();
                const int idx = b->property("out").toInt();
                const QString s = L.outputs[lv][r];
                b->setText(idx < s.length() ? (s.at(idx) == QLatin1Char('&') ? u8("&&") : QString(s.at(idx))) : QString());
            } else if (role == u8("Ret") && m_rename) {
                b->setText(m_actionText);
            } else if (role == "Digit") {
                b->setText(keyboardDigit(b->property("digit").toInt()));
            } else if (role == "Spc" || isIconRole(role)) {
                b->setText(QString());
            } else {
                b->setText(roleLabel(role));
            }
            const bool locked = (role == "Sft" && m_shift == 2) ||
                                (role == "Alt" && m_alt == 2) ||
                                (role == "Cmb" && m_combine);
            b->setProperty("locked", locked);
            b->style()->unpolish(b);
            b->style()->polish(b);
        }
    }
    void setLayoutIndex(int i) {
        m_layout = g_keyboardLayout = qBound(0, i, KB.size() - 1);
        if (m_layout < 2) g_keyboardLanguage = m_layout;
        m_shift = 0; m_alt = 0; m_combine = false; m_combineBuf.clear();
        m_menu->hide();
        buildKeyboard();
    }
    void showLayoutMenu() {
        const int h = 3 * (m_kh + 4) + 8;
        const int w = qMin(width() - 40, 700);
        int y = m_kbBox->mapTo(this, QPoint(0, 0)).y() - h - 8;
        if (y < 8) y = 8;
        m_menu->setGeometry((width() - w) / 2, y, w, h);
        m_menu->raise();
        m_menu->show();
    }
    void showMsg(const QString &s) {
        m_msg->setMessage(s);
        if (m_rename) {
            m_msgTimer.start();
        } else {
            m_msgTimer.stop();
            if (m_deviceStatus) m_deviceStatus->setStatusText(s);
        }
    }

    static bool isBook(const QString &path) {
        return isBookFileName(path);
    }
    void updateScopeUi() {
        if (m_rename) return;
        if (m_bookModeBtn) {
            m_bookModeBtn->setProperty("locked", m_booksOnly);
            m_bookModeBtn->style()->unpolish(m_bookModeBtn);
            m_bookModeBtn->style()->polish(m_bookModeBtn);
            m_bookModeBtn->update();
        }
        if (m_scopeLabel) {
            m_scopeLabel->setText(m_booksOnly
                ? u8("ОБЛАСТЬ ПОИСКА: ТОЛЬКО КНИГИ")
                : u8("ОБЛАСТЬ ПОИСКА: ВСЕ ФАЙЛЫ"));
        }
    }
    void doSearch() {
        screenTrace("action", m_rename ? "name-input" : "search", "submit-search");
        hideRescanMenu();
        const QString q = m_field->text().trimmed();
        if (q.isEmpty()) { showMsg(u8("Введите часть названия")); return; }
        const QStringList tokens = q.split(QRegExp(u8("\\s+")), QString::SkipEmptyParts);
        m_list->clear(); m_paths.clear();
        m_hasSearched = true;
        const QString root = QDir::cleanPath(QFileInfo(u8(KOBROWSE_ROOT)).absoluteFilePath());
        const bool includeHidden = m_booksOnly ? false : SHOW_HIDDEN;
        QStringList queue;
        if (QFileInfo(root).isDir() && !QFileInfo(root).isSymLink()) queue << root;
        for (int qi = 0; qi < queue.size() && m_paths.size() < 300; ++qi) {
            QDir dir(queue.at(qi));
            if (!dir.isReadable()) continue;
            const QFileInfoList entries = browserEntries(dir, includeHidden);
            for (const QFileInfo &fi : entries) {
                if (fi.isSymLink()) continue;
                if (hideRootBrowserDirectory(root, fi)) continue;
                const QString name = fi.fileName();
                if (name.endsWith(u8(".kobrowse_tmp"))) continue;
                if (!includeHidden && name.startsWith(QLatin1Char('.'))) continue;
                const QString absPath = QDir::cleanPath(fi.absoluteFilePath());
                if (!pathWithin(absPath, root) || trashSubtreePath(root, absPath)) continue;
                if (fi.isDir()) {
                    queue << absPath;
                    continue;
                }
                if (!fi.isFile()) continue;
                if (m_booksOnly && !isBook(absPath)) continue;
                bool ok = true;
                for (const QString &tok : tokens)
                    if (!name.contains(tok, Qt::CaseInsensitive)) { ok = false; break; }
                if (!ok) continue;
                m_paths << absPath;
                QTreeWidgetItem *item = new QTreeWidgetItem(m_list);
                item->setText(0, name);
                const QString parentDir = QDir::cleanPath(fi.absolutePath());
                if (!m_booksOnly && parentDir != root && pathWithin(parentDir, root))
                    item->setData(0, Qt::UserRole + 1, parentDir.mid(root.size()));
                if (m_paths.size() >= 300) break;
            }
        }
        if (m_hintBox && !m_rename) m_hintBox->setVisible(m_paths.isEmpty());
        if (m_paths.isEmpty()) showMsg(u8("Ничего не найдено"));
        else showMsg(u8("Найдено: %1").arg(m_paths.size()));
        dismissSearchKeyboard();
        klog(u8("ksearch results: %1").arg(m_paths.size()));
    }
    enum SearchMenuAction { SearchActClose = 0, SearchActRescanOpen = 1 };
    void placeRescanMenu() {
        if (m_rescanCard.card->isHidden()) return;
        m_rescanShade->setGeometry(rect());
        placeConfirmationCard(this, m_rescanCard.card);
    }
    void hideRescanMenu() {
        m_pendingRescanBook.clear();
        m_rescanCard.card->hide();
        m_rescanShade->hide();
    }
    void showMissingBookMenu(const QString &path) {
        m_pendingRescanBook = path;
        m_rescanCard.text->setText(bookNotInLibraryMessage() + u8("\nОбновить библиотеку и открыть книгу?"));
        m_rescanShade->show(); m_rescanShade->raise();
        m_rescanCard.card->show();
        placeRescanMenu();
        m_rescanCard.card->raise();
    }
    void runRescanMenuAction(int action) {
        const QString bookPath = m_pendingRescanBook;
        hideRescanMenu();
        if (action == SearchActRescanOpen && !bookPath.isEmpty()) rescanAndOpenBook(bookPath);
    }
    void rescanAndOpenBook(const QString &path) {
        if (!safeLocalPath(u8(KOBROWSE_ROOT), path) || !QFileInfo(path).isFile()) {
            showMsg(u8("Ссылка или файл вне накопителя недоступен"));
            return;
        }
        const QString denial = bookOpenDenial();
        if (!denial.isEmpty()) { showMsg(denial); return; }
        const bool browserWasVisible = hideBrowserForBookRescan();
        hide();
        QPointer<SearchWindow> self(this);
        rescanLibraryAndOpenBook(path,
            [self]() {
                if (self) self->close();
                closeBrowserAfterBookOpen();
            },
            [self, browserWasVisible](const QString &err) {
                restoreBrowserAfterBookRescan(browserWasVisible);
                if (!self) return;
                self->show();
                self->raise();
                self->showMsg(err);
            });
    }
    void openResult(QTreeWidgetItem *it) {
        hideRescanMenu();
        const int row = m_list->indexOfTopLevelItem(it);
        if (row < 0 || row >= m_paths.size()) return;
        const QString path = m_paths.at(row);
        if (!safeLocalPath(u8(KOBROWSE_ROOT), path) || trashSubtreePath(u8(KOBROWSE_ROOT), path)) {
            showMsg(u8("Ссылка недоступна"));
            return;
        }
        if (!isBook(path)) {
            QWidget *fallbackHost = parentWidget();
            close();
            openNonBookSearchResult(fallbackHost, path);
            return;
        }
        const QString denial = bookOpenDenial();
        if (!denial.isEmpty()) { showMsg(denial); return; }
        hide();
        QString err;
        bool missingInLibrary = false;
        if (openBook(path, true, err, &missingInLibrary)) {
            close();
            closeBrowserAfterBookOpen();
        } else {
            show();
            raise();
            showMsg(err);
            if (missingInLibrary) showMissingBookMenu(path);
        }
    }

    bool handleTouch(QEvent *e) {
        const QEvent::Type t = e->type();
        if (t != QEvent::TouchBegin && t != QEvent::TouchUpdate && t != QEvent::TouchEnd
            && t != QEvent::TouchCancel) return false;
        const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
        const QPoint p = pts.isEmpty() ? QPoint() : mapFromGlobal(pts.first().screenPos().toPoint());
        switch (t) {
        case QEvent::TouchBegin: {
            if (m_dismissGuardActive) {
                if (m_dismissGuardTimer.isValid() && m_dismissGuardTimer.elapsed() < 250
                    && m_dismissedKbRect.contains(p)) {
                    m_touchActive = false;
                    e->accept();
                    return true;
                }
                m_dismissGuardActive = false;
            }
            m_touchActive = true;
            m_press.restart(); m_pressPos = p; m_moved = false; m_twoFinger = false;
            m_longBtn = buttonAt(p); m_longFired = false; m_longTimer.stop();
            if (m_longBtn && m_longBtn != m_backspaceBtn && m_longBtn != m_bookModeBtn
                && (hasLongAction(m_longBtn->property("role").toString()) || m_longBtn->property("holdDigit").isValid()))
                m_longTimer.start();
            else m_longBtn = nullptr;
            break;
        }
        case QEvent::TouchUpdate:
            if (!m_touchActive) {
                e->accept();
                return true;
            }
            if (pts.size() >= 2) {
                // Два пальца — перетаскивание списка по среднему положению (как в kobrowse)
                m_longTimer.stop(); m_longBtn = nullptr;
                const qreal y = (mapFromGlobal(pts.at(0).screenPos().toPoint()).y()
                                 + mapFromGlobal(pts.at(1).screenPos().toPoint()).y()) / 2.0;
                if (!m_twoFinger) {
                    m_twoFinger = true;
                    m_twoStartY = y;
                    m_scrollStart = m_list->verticalScrollBar()->value();
                } else if (inList(m_pressPos)) {
                    m_list->verticalScrollBar()->setValue(m_scrollStart - int(y - m_twoStartY));
                }
            } else if (!pts.isEmpty() && (p - m_pressPos).manhattanLength() > SWIPE_PX) {
                m_moved = true; m_longTimer.stop(); m_longBtn = nullptr;
            }
            break;
        case QEvent::TouchEnd:
            m_longTimer.stop();
            if (!m_touchActive) {
                m_longBtn = nullptr; m_longFired = false; m_twoFinger = false;
                e->accept();
                return true;
            }
            m_touchActive = false;
            if (!pts.isEmpty() && !m_twoFinger && !m_longFired) {
                if (!m_moved) {
                    tapAt(p);
                } else if (inList(m_pressPos) && m_list && m_list->verticalScrollBar()) {
                    const int dy = p.y() - m_pressPos.y();
                    if (qAbs(dy) > SWIPE_PX) {
                        QScrollBar *sb = m_list->verticalScrollBar();
                        const int step = qMax(80, m_list->viewport()->height() - 40);
                        sb->setValue(qBound(0, sb->value() + (dy < 0 ? step : -step), sb->maximum()));
                    }
                }
            }
            m_longBtn = nullptr; m_longFired = false; m_twoFinger = false;
            break;
        default:
            m_touchActive = false;
            m_longTimer.stop(); m_longBtn = nullptr; m_longFired = false; m_twoFinger = false;
            break;
        }
        e->accept(); return true;
    }
    bool inList(const QPoint &p) const {
        QWidget *w = childAt(p);
        return w && (w == m_list->viewport() || m_list->viewport()->isAncestorOf(w));
    }
    void tapAt(const QPoint &p) {
        if (m_rescanCard.card->isVisible()) {
            QPushButton *button = buttonAt(p);
            if (button && m_rescanCard.card->isAncestorOf(button)) button->click();
            return;
        }
        if (m_menu && m_menu->isVisible() && !m_menu->geometry().contains(p)) m_menu->hide();
        if (m_nativeField->isVisible()) {
            const QPoint nativePoint = m_nativeField->mapFrom(this, p);
            if (m_nativeField->rect().contains(nativePoint)) {
                m_nativeField->setFocus(Qt::MouseFocusReason);
                m_nativeField->setCursorPosition(m_nativeField->cursorPositionAt(nativePoint)); return;
            }
        }
        const QPoint fp = m_field->mapFrom(this, p);
        if (m_field->isVisible() && m_field->rect().contains(fp)) {
            setCursorPos(m_field->cursorAt(fp));
            if (!isSearchKeyboardVisible()) beginInputProbe();
            return;
        }
        if (m_list->isVisible()) {
            const QPoint vp = m_list->viewport()->mapFrom(this, p);
            if (m_list->viewport()->rect().contains(vp)) {
                QTreeWidgetItem *it = m_list->itemAt(vp);
                if (it) openResult(it);
                return;
            }
        }
        QWidget *w = childAt(p);
        for (QWidget *cur = w; cur && cur != this; cur = cur->parentWidget())
            if (QPushButton *b = qobject_cast<QPushButton *>(cur)) {
                if (b->isEnabled() && b->isVisible()) b->click();
                return;
            }
    }

    QWidget *m_deviceStatusBox = nullptr;
    DeviceStatusBar *m_deviceStatus = nullptr;
    QLabel *m_title;
    FooterNotice *m_msg;
    QueryField *m_field;
    QLineEdit *m_nativeField = nullptr;
    QWidget *m_nativeSpace = nullptr;
    NativeKeyboard *m_nativeKeyboard = nullptr;
    bool m_nativeActive = false, m_submitting = false;
    QTimer m_submitTimer;
    QTimer m_inputTimer;
    bool m_inputPending = false, m_systemInput = false;
    QTreeWidget *m_list;
    ConfirmationCardUi m_rescanCard;
    QWidget *m_rescanShade = nullptr;
    QString m_pendingRescanBook;
    QPushButton *m_closeBtn = nullptr, *m_backspaceBtn = nullptr, *m_bookModeBtn = nullptr;
    QWidget *m_entryPanel = nullptr, *m_inputBar = nullptr, *m_scopeBar = nullptr, *m_hintBox = nullptr;
    QLabel *m_scopeLabel = nullptr, *m_hintLabel = nullptr;
    bool m_booksOnly = false, m_hasSearched = false, m_keyboardDismissed = false, m_inputMethodUnavailable = false;
    QHBoxLayout *m_titleRow = nullptr, *m_inputRow = nullptr;
    QWidget *m_kbBox = nullptr;
    QVBoxLayout *m_kbLay = nullptr;
    QFrame *m_menu = nullptr;
    QVector<QPushButton *> m_btns;
    QFont m_fKey, m_fFunc;
    QStringList m_paths;
    std::function<QString(const QString &)> m_rename;
    std::function<void()> m_cancelled;
    bool m_completed = false;
    QString m_actionText;
    int m_layout, m_cur = 0;
    int m_shift, m_alt;
    bool m_combine;
    QString m_combineBuf;
    QPushButton *m_longBtn = nullptr;
    bool m_longFired = false;
    QTimer m_longTimer;
    int m_lastKbWidth = 0;
    int m_kh = 40;
    QElapsedTimer m_press;
    QPoint m_pressPos;
    bool m_moved = false;
    bool m_twoFinger = false;
    bool m_touchActive = false;
    bool m_dismissGuardActive = false;
    QRect m_dismissedKbRect;
    QElapsedTimer m_dismissGuardTimer;
    qreal m_twoStartY = 0;
    int m_scrollStart = 0;
    QTimer m_msgTimer;
};

static void ksearch_open() {
    if (!enforceMinimumFirmware() || uninstallRequested(u8(KOBROWSE_ROOT))) return;
    if (g_search) { g_search->raise(); return; }
    loadConfig();
    setupLifecycleSignals();
    QWidget *host = koboHostWindow();
    if (!host) { klog(u8("ksearch: no host")); return; }
    screenTrace("action", "search", "open");
    g_search = new SearchWindow(host);
    attachSleepWindow(g_search);
    g_search->setGeometry(host->rect());
    g_search->show(); g_search->raise();
    klog(u8("ksearch window shown"));
}

class NameInputWindow : public SearchWindow {
public:
    explicit NameInputWindow(QWidget *parent) : SearchWindow(parent) {}
};

static void krename_open(const QString &name, const std::function<QString(const QString &)> &submit,
                         const QString &title = u8("Переименовать"), const QString &action = u8("Готово"),
                         const std::function<void()> &cancelled = std::function<void()>(), int initialCursor = -1) {
    if (g_search) return;
    setupLifecycleSignals();
    QWidget *host = koboHostWindow();
    if (!host) return;
    g_search = new NameInputWindow(host);
    attachSleepWindow(g_search);
    g_search->startRename(name, submit, title, action, cancelled, initialCursor);
    g_search->setGeometry(host->rect());
    g_search->show(); g_search->raise();
}

// Поле текста с колонкой нумерации логических строк (\n), тонким серым разделителем
// и постраничным выводом без обрезанных по вертикали строк сверху и снизу.
class CodeTextEdit : public QTextEdit {
public:
    struct VisualLineSpan {
        int top;
        int bottom;
        int blockNum; // >0 только у первой визуальной строки абзаца (\n), 0 у переносов
    };

    explicit CodeTextEdit(QWidget *parent = nullptr) : QTextEdit(parent) {
        document()->setDocumentMargin(0);
        m_gutter = new GutterWidget(this);
        m_gutter->setObjectName(u8("textEditorGutter"));
        preferPartialEink(m_gutter);
        connect(document(), &QTextDocument::blockCountChanged, this, [this](int) {
            if (!m_updatingLayout) {
                QTimer::singleShot(0, this, [this]() {
                    if (!m_updatingLayout) updateGutterMetrics();
                });
            }
        });
        connect(document(), &QTextDocument::contentsChanged, this, [this]() {
            if (m_updatingLayout) return;
            if (m_gutter && m_gutter->isVisible()) m_gutter->update();
        });
        connect(this, &QTextEdit::cursorPositionChanged, this, [this]() {
            if (!m_updatingLayout && m_editMode) {
                m_gutter->update();
                viewport()->update();
                QTimer::singleShot(0, this, [this]() {
                    if (!m_updatingLayout && m_editMode) ensureWholeCursorLineVisible();
                });
            }
        });
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int val) {
            if (!m_snappingScroll && !m_updatingLayout && val > 0) snapScrollToWholeLine(val);
            if (m_gutter && m_gutter->isVisible()) m_gutter->update();
            viewport()->update();
        });
        updateGutterMetrics();
    }

    void setLineNumbersVisible(bool visible) {
        if (m_showLineNumbers == visible) {
            updateGutterMetrics();
            return;
        }
        m_showLineNumbers = visible;
        updateGutterMetrics();
        viewport()->update();
    }
    bool lineNumbersVisible() const { return m_showLineNumbers; }
    int gutterWidth() const { return m_gutterW; }
    QWidget *gutterWidget() const { return m_gutter; }

    QFont gutterFont() const {
        QFont gf = font();
        gf.setPixelSize(qMax(11, qRound(font().pixelSize() * 0.80)));
        gf.setBold(false);
        return gf;
    }

    QVector<VisualLineSpan> collectVisualLines(int stopAfterY = -1) const {
        QVector<VisualLineSpan> out;
        QTextDocument *doc = document();
        if (!doc) return out;
        QAbstractTextDocumentLayout *lay = doc->documentLayout();
        if (!lay) return out;
        for (QTextBlock blk = doc->begin(); blk.isValid(); blk = blk.next()) {
            if (!blk.isVisible()) continue;
            const QRectF br = lay->blockBoundingRect(blk);
            if (stopAfterY >= 0 && qFloor(br.top()) > stopAfterY) break;
            const QTextLayout *tl = blk.layout();
            const int lineCnt = tl ? tl->lineCount() : 0;
            if (lineCnt <= 0) {
                VisualLineSpan sp;
                sp.top = qFloor(br.top());
                sp.bottom = qMax(sp.top + 1, qCeil(br.bottom()));
                sp.blockNum = blk.blockNumber() + 1;
                out << sp;
            } else {
                for (int li = 0; li < lineCnt; ++li) {
                    const QTextLine ln = tl->lineAt(li);
                    const QRectF lr = ln.rect().translated(br.topLeft());
                    const int top = qFloor(lr.top());
                    if (stopAfterY >= 0 && top > stopAfterY) break;
                    VisualLineSpan sp;
                    sp.top = top;
                    sp.bottom = qMax(sp.top + 1, qCeil(lr.bottom()));
                    sp.blockNum = (li == 0) ? (blk.blockNumber() + 1) : 0;
                    out << sp;
                }
            }
        }
        return out;
    }

    void computeVisibleLineWindow(const QVector<VisualLineSpan> &lines, int scrollY, int vpH,
                                  int &firstIdx, int &lastIdx) const {
        firstIdx = -1;
        lastIdx = -1;
        if (lines.isEmpty() || vpH <= 0) return;
        for (int i = 0; i < lines.size(); ++i) {
            if (lines.at(i).top >= scrollY - 1) {
                firstIdx = i;
                break;
            }
            if (lines.at(i).top < scrollY && lines.at(i).bottom > scrollY + vpH) {
                firstIdx = i;
                lastIdx = i;
                return;
            }
        }
        if (firstIdx < 0) return;
        lastIdx = firstIdx - 1;
        for (int i = firstIdx; i < lines.size(); ++i) {
            if (lines.at(i).bottom <= scrollY + vpH + 1) lastIdx = i;
            else break;
        }
        if (lastIdx < firstIdx) lastIdx = firstIdx;
    }

    void rebuildPagination(bool editMode) {
        if (m_updatingLayout) return;
        m_updatingLayout = true;
        m_editMode = editMode;
        const int editInset = editMode ? qMax(7, qRound(9 * SCREEN_DPI / 300.0)) : 0;
        if (qRound(document()->documentMargin()) != editInset)
            document()->setDocumentMargin(editInset);
        updateGutterMetrics();

        if (editMode || !isVisible() || viewport()->width() < 120 || viewport()->height() < 60) {
            m_pageOffsets.clear();
            m_pageOffsets << 0;
            m_updatingLayout = false;
            if (m_gutter && m_gutter->isVisible()) m_gutter->update();
            viewport()->update();
            return;
        }

        const int vpW = viewport()->width();
        const int vpH = viewport()->height();
        {
            const bool wasBlocked = document()->blockSignals(true);
            if (qRound(document()->documentMargin()) != 0)
                document()->setDocumentMargin(0);
            if (qRound(document()->textWidth()) != vpW)
                document()->setTextWidth(vpW);
            document()->blockSignals(wasBlocked);
        }

        const QVector<VisualLineSpan> lines = collectVisualLines();
        m_pageOffsets.clear();
        if (lines.isEmpty()) {
            m_pageOffsets << 0;
        } else {
            int idx = 0;
            while (idx < lines.size()) {
                const int pageTop = qMax(0, lines.at(idx).top);
                int endIdx = idx;
                while (endIdx + 1 < lines.size() && lines.at(endIdx + 1).bottom - pageTop <= vpH)
                    ++endIdx;
                m_pageOffsets << pageTop;
                idx = endIdx + 1;
            }
        }

        const int desiredBottom = (m_pageOffsets.size() > 1) ? vpH : 0;
        {
            const bool wasBlocked = document()->blockSignals(true);
            QTextFrame *root = document()->rootFrame();
            QTextFrameFormat fmt = root->frameFormat();
            if (qRound(fmt.topMargin()) != 0 || qRound(fmt.leftMargin()) != 0
                || qRound(fmt.rightMargin()) != 0 || qRound(fmt.bottomMargin()) != desiredBottom) {
                fmt.setTopMargin(0);
                fmt.setLeftMargin(0);
                fmt.setRightMargin(0);
                fmt.setBottomMargin(desiredBottom);
                root->setFrameFormat(fmt);
                document()->setTextWidth(vpW);
            }
            document()->blockSignals(wasBlocked);
        }
        m_updatingLayout = false;
        if (m_gutter && m_gutter->isVisible()) m_gutter->update();
        viewport()->update();
    }

    int pageCount() const { return qMax(1, m_pageOffsets.size()); }

    int currentPageIndex() const {
        if (m_pageOffsets.isEmpty()) return 0;
        const int val = verticalScrollBar() ? verticalScrollBar()->value() : 0;
        int cur = 0;
        for (int i = 0; i < m_pageOffsets.size(); ++i) {
            if (m_pageOffsets.at(i) <= val + 2) cur = i;
            else break;
        }
        return cur;
    }

    void goToPage(int pageIdx) {
        if (m_pageOffsets.isEmpty() || !verticalScrollBar()) return;
        const int clamped = qBound(0, pageIdx, m_pageOffsets.size() - 1);
        m_snappingScroll = true;
        verticalScrollBar()->setValue(m_pageOffsets.at(clamped));
        m_snappingScroll = false;
        if (m_gutter && m_gutter->isVisible()) m_gutter->update();
        viewport()->update();
    }

    void ensureWholeCursorLineVisible() {
        QScrollBar *sb = verticalScrollBar();
        if (!sb) return;
        const QTextCursor cur = textCursor();
        const QTextBlock blk = cur.block();
        if (!blk.isValid() || !document() || !document()->documentLayout()) return;
        const QRectF br = document()->documentLayout()->blockBoundingRect(blk);
        const QTextLayout *tl = blk.layout();
        QRectF lr = br;
        if (tl && tl->lineCount() > 0) {
            QTextLine ln = tl->lineForTextPosition(cur.positionInBlock());
            if (!ln.isValid()) ln = tl->lineAt(tl->lineCount() - 1);
            lr = ln.rect().translated(br.topLeft());
        }
        const int lineTop = qMax(0, qFloor(lr.top()));
        const int lineBottom = qMax(lineTop + 1, qCeil(lr.bottom()));
        const int scrollY = sb->value();
        const int vpH = qMax(40, viewport()->height());
        const int inset = editScrollInset();
        if (lineTop < scrollY + inset) {
            m_snappingScroll = true;
            sb->setValue(qMax(0, lineTop - inset));
            m_snappingScroll = false;
        } else if (lineBottom + inset > scrollY + vpH) {
            const QVector<VisualLineSpan> lines = collectVisualLines();
            int target = qMax(0, lineTop - inset);
            for (int i = 0; i < lines.size(); ++i) {
                if (lines.at(i).top <= lineTop && lineBottom - lines.at(i).top + 2 * inset <= vpH) {
                    target = qMax(0, lines.at(i).top - inset);
                    break;
                }
            }
            m_snappingScroll = true;
            sb->setValue(qBound(0, target, sb->maximum()));
            m_snappingScroll = false;
        }
    }

    void updateGutterMetrics() {
        const double sc = SCREEN_DPI / 300.0;
        m_vPad = qMax(6, qRound(8 * sc));
        m_hPad = qMax(8, qRound(10 * sc));
        m_leftPad = qMax(4, qRound(6 * sc));
        m_sepGap = qMax(4, qRound(6 * sc));
        m_textGap = qMax(5, qRound(7 * sc));
        if (m_showLineNumbers) {
            const QFontMetrics gfm(gutterFont());
            int digitW = 0;
            for (char d = '0'; d <= '9'; ++d) digitW = qMax(digitW, gfm.width(QLatin1Char(d)));
            const int digits = qMax(2, QString::number(qMax(1, document() ? document()->blockCount() : 1)).size());
            m_gutterW = m_leftPad + digits * digitW + m_sepGap + 1;
            const int leftM = m_gutterW + m_textGap;
            if (m_appliedLeft != leftM || m_appliedVPad != m_vPad || m_appliedHPad != m_hPad) {
                m_appliedLeft = leftM; m_appliedVPad = m_vPad; m_appliedHPad = m_hPad;
                setViewportMargins(leftM, m_vPad, m_hPad, m_vPad);
            }
            placeGutter();
            if (m_gutter) m_gutter->show();
        } else {
            m_gutterW = 0;
            if (m_appliedLeft != m_hPad || m_appliedVPad != m_vPad || m_appliedHPad != m_hPad) {
                m_appliedLeft = m_hPad; m_appliedVPad = m_vPad; m_appliedHPad = m_hPad;
                setViewportMargins(m_hPad, m_vPad, m_hPad, m_vPad);
            }
            if (m_gutter) m_gutter->hide();
        }
    }

protected:
    void resizeEvent(QResizeEvent *e) override {
        QTextEdit::resizeEvent(e);
        placeGutter();
    }

    void paintEvent(QPaintEvent *e) override {
        QTextEdit::paintEvent(e);
        const int vpW = viewport()->width();
        const int vpH = viewport()->height();
        if (vpW <= 0 || vpH <= 0) return;
        const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
        const QVector<VisualLineSpan> lines = collectVisualLines();
        int firstIdx = -1, lastIdx = -1;
        computeVisibleLineWindow(lines, scrollY, vpH, firstIdx, lastIdx);
        QPainter mask(viewport());
        if (firstIdx < 0 || lastIdx < firstIdx) {
            mask.fillRect(0, 0, vpW, vpH, Qt::white);
            return;
        }
        const int clipTop = qMax(0, lines.at(firstIdx).top - scrollY);
        const int clipBottom = qMin(vpH, lines.at(lastIdx).bottom - scrollY);
        if (clipTop > 0)
            mask.fillRect(0, 0, vpW, clipTop, Qt::white);
        if (clipBottom < vpH && !(firstIdx == lastIdx && lines.at(firstIdx).bottom - lines.at(firstIdx).top > vpH))
            mask.fillRect(0, clipBottom, vpW, vpH - clipBottom, Qt::white);
        if (m_editMode && hasFocus() && !textCursor().hasSelection()) {
            const QRect caret = cursorRect();
            const int wing = qMax(2, caret.height() / 9);
            const int overhang = qMax(1, caret.height() / 16);
            const int x = caret.left();
            mask.setPen(QPen(Qt::black, qMax(2, qRound(3.0 * SCREEN_DPI / 300.0))));
            const int top = caret.top() - overhang;
            const int bottom = caret.bottom() + overhang;
            mask.drawLine(x, top, x, bottom);
            mask.drawLine(x - wing, top, x + wing, top);
            mask.drawLine(x - wing, bottom, x + wing, bottom);
        }
    }

private:
    class GutterWidget : public QWidget {
    public:
        explicit GutterWidget(CodeTextEdit *owner) : QWidget(owner), m_owner(owner) {
            setAttribute(Qt::WA_TransparentForMouseEvents, true);
        }
    protected:
        void paintEvent(QPaintEvent *) override {
            if (m_owner) m_owner->paintGutter(this);
        }
    private:
        CodeTextEdit *m_owner;
    };

    void placeGutter() {
        if (!m_gutter || m_gutterW <= 0) return;
        m_gutter->setGeometry(0, 2, m_gutterW, qMax(1, height() - 3));
    }

    int editScrollInset() const {
        return m_editMode ? qRound(document()->documentMargin()) : 0;
    }

    void snapScrollToWholeLine(int val) {
        QScrollBar *sb = verticalScrollBar();
        if (!sb) return;
        const int vpH = qMax(40, viewport()->height());
        const QVector<VisualLineSpan> lines = collectVisualLines(val + vpH + 8);
        if (lines.isEmpty()) return;
        const int inset = editScrollInset();
        int bestTop = qMax(0, lines.first().top - inset);
        int bestDist = qAbs(val - bestTop);
        for (int i = 1; i < lines.size(); ++i) {
            const int t = qMax(0, lines.at(i).top - inset);
            const int d = qAbs(val - t);
            if (d < bestDist) {
                bestDist = d;
                bestTop = t;
            }
        }
        const int snapped = qBound(0, bestTop, sb->maximum());
        if (snapped != val) {
            m_snappingScroll = true;
            sb->setValue(snapped);
            m_snappingScroll = false;
        }
    }

    void paintGutter(QWidget *g) {
        QPainter p(g);
        p.fillRect(g->rect(), Qt::white);
        p.setPen(QPen(QColor(150, 150, 150), 1, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(g->width() - 1, 0, g->width() - 1, g->height());

        const int vpH = viewport()->height();
        if (vpH <= 0) return;
        const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
        const QVector<VisualLineSpan> lines = collectVisualLines(scrollY + vpH + 8);
        int firstIdx = -1, lastIdx = -1;
        computeVisibleLineWindow(lines, scrollY, vpH, firstIdx, lastIdx);
        if (firstIdx < 0 || lastIdx < firstIdx) return;

        const int vpOffsetY = viewport()->y() - g->y();
        const int numW = qMax(1, g->width() - 1 - m_leftPad - m_sepGap);
        p.setFont(gutterFont());
        const int active = m_editMode ? textCursor().blockNumber() + 1 : -1;
        for (int i = firstIdx; i <= lastIdx; ++i) {
            const VisualLineSpan &sp = lines.at(i);
            if (sp.blockNum <= 0) continue;
            const int y = vpOffsetY + (sp.top - scrollY);
            const int h = qMax(1, sp.bottom - sp.top);
            const bool current = sp.blockNum == active;
            if (current) p.fillRect(0, y, g->width() - 1, h, Qt::black);
            p.setPen(current ? Qt::white : QColor(110, 110, 110));
            p.drawText(QRect(m_leftPad, y, numW, h), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(sp.blockNum));
        }
    }

    GutterWidget *m_gutter = nullptr;
    QVector<int> m_pageOffsets;
    bool m_showLineNumbers = true;
    bool m_editMode = false;
    bool m_updatingLayout = false;
    bool m_snappingScroll = false;
    int m_gutterW = 0, m_vPad = 8, m_hPad = 10, m_leftPad = 6, m_sepGap = 6, m_textGap = 7;
    int m_appliedLeft = -1, m_appliedVPad = -1, m_appliedHPad = -1;
};

// Встроенное окно просмотра и редактирования текстовых файлов (.txt, .log, .md, .json, .ini и др.).
// Non-browser surfaces share gesture arbitration without a global event filter.
class EdgeBrightness {
public:
    explicit EdgeBrightness(QWidget *owner) : backend(owner) {}
    ~EdgeBrightness() { cancel(); }

    bool touch(QEvent::Type type, const QPoint &p, int count, const QSize &size,
               bool enabled, const std::function<void(int)> &committed) {
        if (type == QEvent::TouchBegin) {
            cancel(); consumed = false;
            gesture.begin(p, size, enabled && count == 1);
        } else if (type == QEvent::TouchUpdate) {
            if (count != 1) cancel();
            else if (!consumed && gesture.move(p)) {
                tracking = backend.begin();
                consumed = tracking;
                if (!tracking) gesture.cancel();
            }
            if (tracking) apply(p);
        } else if (type == QEvent::TouchEnd || type == QEvent::TouchCancel) {
            const bool handled = consumed;
            if (tracking && type == QEvent::TouchEnd && count == 1) apply(p);
            if (tracking && type == QEvent::TouchEnd) {
                tracking = false;
                if (backend.finish(true) && level >= 0) committed(level);
            }
            cancel(); consumed = false;
            return handled;
        }
        return consumed;
    }
    void cancel() {
        if (tracking) backend.finish(false);
        tracking = false;
        gesture.cancel();
    }
private:
    void apply(const QPoint &p) {
        level = backend.setLevel(qBound(0, backend.startLevel() + gesture.change(p), 100));
        if (level < 0) cancel();
    }
    NativeBrightness backend;
    BrightnessGesture gesture;
    bool tracking = false;
    bool consumed = false;
    int level = -1;
};

class TextEditorWindow : public QWidget {
#ifdef KOBROWSE_SETTINGS_TEST
    friend class SettingsUiTest;
#endif
public:
    TextEditorWindow(QWidget *parent, const QString &root, const QString &trash, const QString &path,
                     const TextDocumentData &doc, bool allowAdds, bool allowKobo, bool startInEditMode,
                     const std::function<void()> &onSaved = std::function<void()>())
        : QWidget(parent),
          m_root(root), m_trash(trash), m_path(path),
          m_rawText(doc.text), m_savedText(doc.text),
          m_encoding(doc.encoding), m_crlf(doc.crlf), m_readOnly(doc.readOnly),
          m_isMarkdown(path.endsWith(u8(".md"), Qt::CaseInsensitive)),
          m_renderMarkdown(m_isMarkdown),
          m_allowAdds(allowAdds), m_allowKobo(allowKobo),
          m_startInEditMode(startInEditMode && !doc.readOnly),
          m_onSaved(onSaved)
    {
        setObjectName(u8("textEditorWindow"));
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAutoFillBackground(true);
        setStyleSheet(u8("QWidget{background:white;color:black;}"
                         "QPushButton{border:none;background:transparent;padding:0;}"));

        const QString face = avenirFont().family();
        const double uiScale = SCREEN_DPI / 300.0;
        m_fKey = QFont(face);
        m_fFunc = QFont(face);
        QFont fBtn = sansFont();
        fBtn.setPixelSize(qMax(14, qRound(FONT_BTN * 0.88)));
        QFont fSmall = avenirFont();
        fSmall.setPixelSize(qMax(12, qRound(FONT_MSG * 0.85)));
        m_docPx = qMax(12, TEXT_PX > 0 ? TEXT_PX : ptToPx(10.0));

        QVBoxLayout *lay = new QVBoxLayout(this);
        lay->setContentsMargins(GAP, qMax(4, qRound(8 * uiScale)), GAP, GAP);
        lay->setSpacing(qMax(6, GAP / 2));

        m_deviceStatus = new DeviceStatusBar(this, u8("/sys/class/power_supply"), m_root);
        m_deviceStatus->setScreenshotProvider([]() { return g_redirectScreenshots.load(); });
        QFont statusFont = avenirFont();
        statusFont.setPixelSize(qMax(12, qRound(26 * uiScale)));
        m_deviceStatus->setStatusFont(statusFont);
        m_deviceStatus->setScale(uiScale);
        lay->addWidget(m_deviceStatus);

        const int headSize = qMax(56, qRound(72 * uiScale));
        m_header = new QWidget(this);
        QHBoxLayout *head = new QHBoxLayout(m_header);
        head->setContentsMargins(qRound(20 * uiScale), 0, 0, 0);
        head->setSpacing(qMax(8, GAP / 2));

        m_titleLabel = new QLabel(m_header);
        m_titleLabel->setObjectName(u8("textEditorTitle"));
        QFont titleFont = georgiaFont();
        titleFont.setPixelSize(qMax(20, qRound(FONT_MSG * 1.45)));
        titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        titleFont.setWordSpacing(0);
        titleFont.setStretch(QFont::Unstretched);
        titleFont.setBold(false);
        m_titleLabel->setFont(titleFont);
        m_titleLabel->setTextFormat(Qt::PlainText);
        m_titleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        head->addWidget(m_titleLabel, 1);

        QFont pillFont = fBtn;
        pillFont.setBold(true);
        const int pillH = qMax(40, qRound(BTN_HEIGHT * 0.78));
        const QString outlinePillQss = u8(
            "QPushButton{background:white;color:black;border:2px solid black;border-radius:6px;padding:6px 14px;}"
            "QPushButton:pressed{background:black;color:white;}"
            "QPushButton:disabled{background:#f2f2f2;color:#777777;border:2px solid #888888;}");
        const QString primaryPillQss = u8(
            "QPushButton{background:black;color:white;border:2px solid black;border-radius:6px;padding:6px 14px;}"
            "QPushButton:pressed{background:white;color:black;}"
            "QPushButton:disabled{background:#eeeeee;color:#666666;border:2px solid #888888;}");

        m_mdToggleBtn = new QPushButton(m_header);
        m_mdToggleBtn->setObjectName(u8("textEditorMdToggle"));
        m_mdToggleBtn->setFont(pillFont);
        m_mdToggleBtn->setFocusPolicy(Qt::NoFocus);
        m_mdToggleBtn->setMinimumHeight(pillH);
        m_mdToggleBtn->setStyleSheet(outlinePillQss);
        connect(m_mdToggleBtn, &QPushButton::clicked, this, [this]() {
            if (m_editMode || !m_isMarkdown) return;
            m_renderMarkdown = !m_renderMarkdown;
            refreshDocumentContent(true);
            updateHeaderAndFooter();
        });
        head->addWidget(m_mdToggleBtn);

        m_editBtn = new QPushButton(m_header);
        m_editBtn->setObjectName(u8("textEditorEdit"));
        m_editBtn->setFont(pillFont);
        m_editBtn->setFocusPolicy(Qt::NoFocus);
        m_editBtn->setMinimumHeight(pillH);
        m_editBtn->setStyleSheet(outlinePillQss);
        connect(m_editBtn, &QPushButton::clicked, this, [this]() {
            if (!m_readOnly) setEditMode(!m_editMode);
        });
        head->addWidget(m_editBtn);

        m_saveBtn = new QPushButton(u8("Сохранить"), m_header);
        m_saveBtn->setObjectName(u8("textEditorSave"));
        m_saveBtn->setFont(pillFont);
        m_saveBtn->setFocusPolicy(Qt::NoFocus);
        m_saveBtn->setMinimumHeight(pillH);
        m_saveBtn->setStyleSheet(primaryPillQss);
        connect(m_saveBtn, &QPushButton::clicked, this, [this]() { saveDocument(); });
        head->addWidget(m_saveBtn);

        m_closeBtn = new ChromeButton(I_CLOSE, QString(), m_header);
        m_closeBtn->setObjectName(u8("closeTextEditor"));
        m_closeBtn->setAccessibleName(u8("Закрыть текстовый файл"));
        m_closeBtn->setIconScale(1.45);
        m_closeBtn->setFixedSize(headSize, headSize);
        connect(m_closeBtn, &QPushButton::clicked, this, [this]() { requestClose(); });
        head->addWidget(m_closeBtn);

        lay->addWidget(m_header);

        m_editor = new CodeTextEdit(this);
        preferPartialEink(this);
        preferPartialEink(m_editor);
        preferPartialEink(m_editor->viewport());
        m_editor->setObjectName(u8("textEditorView"));
        m_editor->setAcceptRichText(false);
        m_editor->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        m_editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_editor->setFrameShape(QFrame::NoFrame);
        m_editor->setStyleSheet(u8(
            "QTextEdit#textEditorView{background:white;color:black;border-top:2px solid black;"
            "border-bottom:1px solid black;padding:0px;}"));
        applyDocumentFont();
        connect(m_editor, &QTextEdit::textChanged, this, [this]() {
            if (m_syncingEditor || !m_editMode) return;
            m_rawText = m_editor->toPlainText();
            const bool nowDirty = (m_rawText != m_savedText);
            if (m_dirty != nowDirty) {
                m_dirty = nowDirty;
                updateHeaderAndFooter();
            } else {
                if (m_saveBtn) m_saveBtn->setEnabled(m_dirty);
                updateStatusLine();
            }
        });
        connect(m_editor->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int) { updatePagination(); });
        connect(m_editor->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int) { updatePagination(); });
        lay->addWidget(m_editor, 1);

        m_notice = new FooterNotice(this);
        m_notice->setObjectName(u8("textEditorNotice"));
        m_notice->setFont(fSmall);
        m_notice->setFixedHeight(QFontMetrics(fSmall).lineSpacing() * 2 + 4);
        m_notice->hide();
        lay->addWidget(m_notice);

        m_footer = new QWidget(this);
        QHBoxLayout *foot = new QHBoxLayout(m_footer);
        foot->setContentsMargins(0, 0, 0, 0);
        foot->setSpacing(qMax(8, GAP / 2));

        const int navBtnSize = qMax(44, qRound(BTN_HEIGHT * 0.85));
        m_prevPage = new ChromeButton(I_CHEV_UP, QString(), m_footer);
        m_prevPage->setObjectName(u8("textEditorPrevPage"));
        m_prevPage->setAccessibleName(u8("Предыдущая страница"));
        m_prevPage->setFixedSize(navBtnSize, navBtnSize);
        connect(m_prevPage, &QPushButton::clicked, this, [this]() { turnPage(-1); });
        foot->addWidget(m_prevPage);

        m_pageLabel = new QPushButton(u8("1 / 1"), m_footer);
        m_pageLabel->setFocusPolicy(Qt::NoFocus);
        m_pageLabel->setFixedHeight(navBtnSize);
        m_pageLabel->setAttribute(Qt::WA_AcceptTouchEvents);
        m_pageLabel->setStyleSheet(u8("QPushButton{border:0;background:white;color:black;padding:0;}"));
        connect(m_pageLabel, &QPushButton::clicked, this, [this]() { openPageJump(); });
        m_pageLabel->setObjectName(u8("textEditorPage"));
        m_pageLabel->setFont(fSmall);
        foot->addWidget(m_pageLabel);

        m_nextPage = new ChromeButton(I_CHEV_DOWN, QString(), m_footer);
        m_nextPage->setObjectName(u8("textEditorNextPage"));
        m_nextPage->setAccessibleName(u8("Следующая страница"));
        m_nextPage->setFixedSize(navBtnSize, navBtnSize);
        connect(m_nextPage, &QPushButton::clicked, this, [this]() { turnPage(1); });
        foot->addWidget(m_nextPage);

        foot->addStretch(1);

        m_encodingLabel = new QLabel(m_footer);
        m_encodingLabel->setObjectName(u8("textEditorEncoding"));
        m_encodingLabel->setFont(fSmall);
        m_encodingLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        foot->addWidget(m_encodingLabel);

        lay->addWidget(m_footer);

        // Встроенная клавиатура Nickel (многострочный QTextEdit) + резервная раскладка.
        m_nativeSpace = new QWidget(this);
        m_nativeSpace->setFixedHeight(0);
        m_nativeSpace->hide();
        lay->addWidget(m_nativeSpace);

        m_nativeKeyboard = new NativeKeyboard(this, m_editor);
        m_nativeKeyboard->setActionText(u8("Готово"));
        m_nativeKeyboard->setLogger(isGeneralLoggingEnabled()
            ? std::function<void(const QString &)>([](const QString &msg) { klog(msg); })
            : std::function<void(const QString &)>());
        m_nativeKeyboard->heightChanged = [this](int height) {
            m_nativeSpace->setFixedHeight(qMax(0, height));
            m_nativeSpace->setVisible(height > 0);
        };
        m_nativeKeyboard->submitted = [this]() {
            QTimer::singleShot(0, this, [this]() {
                if (m_editMode) setEditMode(false);
            });
        };

        m_kbBox = new QWidget(this);
        m_kbBox->setObjectName(u8("textEditorFallbackKb"));
        preferPartialEink(m_kbBox);
        m_kbLay = new QVBoxLayout(m_kbBox);
        m_kbLay->setContentsMargins(0, 0, 0, 0);
        m_kbBox->hide();
        lay->addWidget(m_kbBox);

        m_layoutMenu = new QWidget(this);
        m_layoutMenu->setStyleSheet(u8("background-color:#FFFFFF;border:1px solid #000000;"));
        QVBoxLayout *ml = new QVBoxLayout(m_layoutMenu);
        ml->setContentsMargins(4, 4, 4, 4);
        ml->setSpacing(4);
        for (int i = 0; i < KB.size(); ++i) {
            QPushButton *b = new QPushButton(KB.at(i).name, m_layoutMenu);
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet(keyQss());
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
            connect(b, &QPushButton::clicked, this, [this, i]() { setLayoutIndex(i); });
            ml->addWidget(b);
        }
        m_layoutMenu->hide();

        m_confirmShade = new QWidget(this);
        m_confirmShade->setObjectName(u8("pickerShade"));
        // Keep a modal input shield without dirtying the entire background.
        m_confirmShade->setAttribute(Qt::WA_NoSystemBackground);
        preferPartialEink(m_confirmShade);
        m_confirmShade->hide();

        QFont confirmTextFont = avenirFont();
        confirmTextFont.setPixelSize(FONT_BTN);
        QFont confirmBtnFont = confirmTextFont;
        confirmBtnFont.setPixelSize(FONT_BTN + ptToPx(2));
        const ConfirmationCardUi confirmUi = buildConfirmationCard(this, confirmTextFont, confirmBtnFont);
        m_confirm = confirmUi.card;
        preferPartialEink(m_confirm);
        m_confirmText = confirmUi.text;
        m_confirmNo = confirmUi.noButton;
        m_confirmYes = confirmUi.yesButton;
        connect(m_confirmNo, &QPushButton::clicked, this, [this]() {
            m_confirm->hide();
            m_confirmShade->hide();
            m_pageJumpOpen = false;
        });
        connect(m_confirmYes, &QPushButton::clicked, this, [this]() {
            m_confirm->hide();
            m_confirmShade->hide();
            if (m_pageJumpOpen) {
                m_pageJumpOpen = false;
                const int page = m_pageInput.toInt();
                if (page >= 1 && page <= m_editor->pageCount()) m_editor->goToPage(page - 1);
                updatePagination();
                return;
            }
            m_dirty = false;
            close();
        });

        m_longTimer.setSingleShot(true);
        m_longTimer.setInterval(LONG_TAP_MS);
        connect(&m_longTimer, &QTimer::timeout, this, [this]() {
            if (!m_longBtn) return;
            m_longFired = true;
            m_longBtn->setDown(false);
            onLongPress(m_longBtn);
        });

        m_noticeTimer.setSingleShot(true);
        m_noticeTimer.setInterval(4000);
        connect(&m_noticeTimer, &QTimer::timeout, this, [this]() {
            if (m_notice) m_notice->hide();
        });

        m_editor->setReadOnly(true);
        refreshDocumentContent(false);
        updateHeaderAndFooter();
        qApp->installEventFilter(this);
    }

    ~TextEditorWindow() override {
        qApp->removeEventFilter(this);
        if (g_editor.data() == this) g_editor.clear();
    }

    void requestClose() {
        if (m_editMode && m_editor) {
            m_rawText = m_editor->toPlainText();
            m_dirty = (m_rawText != m_savedText);
        }
        if (m_dirty) {
            m_pageJumpOpen = false;
            if (m_pagePad) m_pagePad->hide();
            m_confirmYes->setEnabled(true);
            m_confirmText->setText(u8("В файле «%1» есть несохранённые изменения.\nЗакрыть без сохранения?")
                                   .arg(QFileInfo(m_path).fileName()));
            m_confirmNo->setText(u8("Отмена"));
            m_confirmYes->setText(u8("Закрыть"));
            m_confirmShade->setGeometry(rect());
            m_confirmShade->show();
            m_confirmShade->raise();
            placeConfirmationCard(this, m_confirm);
            m_confirm->show();
            m_confirm->raise();
            return;
        }
        close();
    }

    bool saveDocument() {
        if (m_readOnly) {
            showNotice(u8("Файл открыт только для чтения"));
            return false;
        }
        if (m_editMode && m_editor) m_rawText = m_editor->toPlainText();
        QString error;
        TextDocumentEncoding usedEncoding = m_encoding;
        if (!saveTextDocument(m_root, m_trash, m_path, m_rawText, usedEncoding, m_crlf,
                              m_allowAdds, m_allowKobo, error)) {
            errlog(u8("text save failed (%1): %2").arg(m_path, error));
            showNotice(error.isEmpty() ? u8("Не удалось сохранить файл") : error);
            return false;
        }
        ::sync();
        m_savedText = m_rawText;
        m_encoding = usedEncoding;
        m_dirty = false;
        updateHeaderAndFooter();
        showNotice(u8("Сохранено"));
        if (m_onSaved) m_onSaved();
        return true;
    }

    void setEditMode(bool enable) {
        if (m_readOnly) enable = false;
        if (m_editMode == enable) return;
        // Raw view and editor share character offsets, including wrapped lines.
        const int sourceAnchor = m_editor->lineNumbersVisible()
            ? m_editor->cursorForPosition(QPoint(0, 2)).position() : 0;
        if (!enable && m_editor) {
            m_rawText = m_editor->toPlainText();
            m_dirty = (m_rawText != m_savedText);
        }
        screenTrace("action", "text-editor", enable ? "edit-mode" : "view-mode");
        m_editMode = enable;
        m_layoutMenu->hide();
        applyDocumentFont();
        m_footer->setVisible(!m_editMode);
        if (m_editMode) {
            m_editor->setReadOnly(false);
            refreshDocumentContent(false);
            QTextCursor cur = m_editor->textCursor();
            cur.setPosition(qBound(0, sourceAnchor, m_editor->document()->characterCount() - 1));
            m_editor->setTextCursor(cur);
            activateEditorKeyboard();
            m_editor->rebuildPagination(true);
            layout()->activate();
            QScrollBar *scroll = m_editor->verticalScrollBar();
            const int topInset = qRound(m_editor->document()->documentMargin());
            scroll->setValue(scroll->value() + m_editor->cursorRect(cur).top() - topInset);
        } else {
            deactivateEditorKeyboard();
            m_editor->setReadOnly(true);
            refreshDocumentContent(false);
        }
        updateHeaderAndFooter();
        updatePagination();
    }

    void refreshConfiguredFont() {
        m_docPx = qMax(12, TEXT_PX > 0 ? TEXT_PX : ptToPx(10.0));
        applyDocumentFont();
        refreshDocumentContent(true);
        updatePagination();
    }

protected:
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        if (m_deviceStatus) m_deviceStatus->refresh();
        updateHeaderAndFooter();
        if (m_startInEditMode) {
            m_startInEditMode = false;
            setEditMode(true);
        } else if (m_editMode) {
            activateEditorKeyboard();
        } else if (m_editor) {
            m_editor->rebuildPagination(false);
            updatePagination();
        }
        QTimer::singleShot(0, this, [this]() {
            if (m_editor) m_editor->rebuildPagination(m_editMode);
            updatePagination();
        });
    }

    void hideEvent(QHideEvent *e) override {
        m_edgeBrightness.cancel();
        m_touchActive = false;
        m_editorDrag = false;
        m_moved = false;
        m_longTimer.stop();
        m_longBtn = nullptr;
        if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
        m_layoutMenu->hide();
        deactivateEditorKeyboard();
        QWidget::hideEvent(e);
    }

    void closeEvent(QCloseEvent *e) override {
        m_longTimer.stop();
        m_noticeTimer.stop();
        qApp->removeEventFilter(this);
        if (QGuiApplication::inputMethod()) QGuiApplication::inputMethod()->hide();
        if (g_usbClosingWindows.load()) {
            if (m_editor && m_editor->hasFocus()) m_editor->clearFocus();
            if (m_nativeKeyboard) {
                m_nativeKeyboard->setLogger(std::function<void(const QString &)>());
                m_nativeKeyboard->reset();
            }
        } else if (m_nativeKeyboard) {
            m_nativeKeyboard->hideKeyboard();
        }
        m_nativeActive = false;
        if (g_editor.data() == this) g_editor.clear();
        QWidget::closeEvent(e);
    }

    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        if (m_confirm && m_confirm->isVisible()) {
            m_confirmShade->setGeometry(rect());
            placeConfirmationCard(this, m_confirm, m_pageJumpOpen);
        }
        if (m_editMode) {
            if (m_nativeActive && m_nativeKeyboard) {
                m_nativeKeyboard->place();
            } else if (m_kbBox && m_kbBox->isVisible()) {
                const int w = qMax(240, width() - 2 * GAP);
                if (w != m_lastKbWidth) buildFallbackKeyboard();
            }
        }
        if (m_editor) m_editor->rebuildPagination(m_editMode);
        updateHeaderAndFooter();
        updatePagination();
    }

    bool event(QEvent *e) override {
        if (handleTouch(e)) return true;
        return QWidget::event(e);
    }

    bool eventFilter(QObject *obj, QEvent *e) override {
        if (!isVisible()) return false;
        if (e->type() == QEvent::Paint && g_screenLoggingEnabled.load()) {
            traceSurfacePaint(obj, e, this, "text-editor");
            traceSurfacePaint(obj, e, m_editor->viewport(), "editor-viewport");
            traceSurfacePaint(obj, e, m_editor->gutterWidget(), "editor-gutter");
            traceSurfacePaint(obj, e, m_kbBox, "editor-keyboard");
            traceSurfacePaint(obj, e, m_confirm, "editor-confirmation");
        }
        const QEvent::Type t = e->type();
        if (!(t == QEvent::TouchBegin || t == QEvent::TouchUpdate || t == QEvent::TouchEnd
              || t == QEvent::TouchCancel) || obj == this || !obj->isWidgetType())
            return false;
        QWidget *w = static_cast<QWidget *>(obj);
        if (!m_confirm->isVisible()) {
            if (m_nativeActive && m_nativeKeyboard && m_nativeKeyboard->owns(w)) return false;
        }
        if (isAncestorOf(w)) return handleTouch(e);
        if (w == window() || w->isAncestorOf(this)) {
            const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
            if (!pts.isEmpty()) {
                const QPoint localPos = mapFromGlobal(pts.first().screenPos().toPoint());
                if (!m_confirm->isVisible() && m_nativeActive && m_nativeSpace
                    && m_nativeSpace->isVisible() && m_nativeSpace->geometry().contains(localPos))
                    return false;
                if (rect().contains(localPos))
                    return handleTouch(e);
            }
        }
        return false;
    }

private:
    void applyDocumentFont() {
        QFont docFont = LIST_FONT.isEmpty() ? avenirFont() : QFont(LIST_FONT);
        docFont.setPixelSize(m_docPx);
        docFont.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        docFont.setWordSpacing(0);
        docFont.setStretch(QFont::Unstretched);
        m_editor->setFont(docFont);
        m_editor->document()->setDefaultFont(docFont);
        m_editor->setCursorWidth(0);
        m_editor->updateGutterMetrics();
    }

    static bool hasLongUnbrokenRun(const QString &s) {
        int run = 0;
        for (int i = 0; i < s.size(); ++i) {
            const QChar ch = s.at(i);
            if (ch.isSpace()) run = 0;
            else if (++run > 4096) return true;
        }
        return false;
    }

    void refreshDocumentContent(bool keepScrollRatio) {
        const int prevPage = m_editor ? m_editor->currentPageIndex() : 0;
        const int prevCount = m_editor ? m_editor->pageCount() : 1;
        const bool renderedMd = (!m_editMode && m_isMarkdown && m_renderMarkdown);
        m_syncingEditor = true;
        m_editor->setLineNumbersVisible(!renderedMd);
        m_editor->setWordWrapMode(hasLongUnbrokenRun(m_rawText)
            ? QTextOption::WrapAnywhere
            : QTextOption::WrapAtWordBoundaryOrAnywhere);
        if (renderedMd) {
            m_editor->setHtml(renderMarkdownToHtml(m_rawText));
        } else {
            m_editor->setPlainText(m_rawText);
        }
        m_syncingEditor = false;
        m_editor->rebuildPagination(m_editMode);
        if (keepScrollRatio && prevCount > 1 && m_editor->pageCount() > 1) {
            const int targetPage = qRound(double(prevPage) * double(m_editor->pageCount() - 1) / double(prevCount - 1));
            m_editor->goToPage(targetPage);
        } else {
            m_editor->goToPage(0);
        }
        updatePagination();
    }

    void updateStatusLine() {
        if (!m_encodingLabel) return;
        const int charCount = m_rawText.size();
        const int lineCount = m_rawText.isEmpty()
            ? 0
            : (m_rawText.count(QLatin1Char('\n')) + (m_rawText.endsWith(QLatin1Char('\n')) ? 0 : 1));
        QString enc = textEncodingLabel(m_encoding);
        if (m_crlf) enc += u8(" (CRLF)");
        m_encodingLabel->setText(u8("симв.: %1 · строк: %2 · %3")
                                 .arg(charCount).arg(lineCount).arg(enc));
    }

    void updateHeaderAndFooter() {
        QString baseTitle = QFileInfo(m_path).fileName();
        if (m_dirty) baseTitle.prepend(u8("* "));
        if (m_readOnly) baseTitle += u8(" [чтение]");
        const int rightReserve = (m_readOnly ? 100 : 380) + (m_isMarkdown && !m_editMode ? 140 : 0);
        const int maxTitleW = qMax(80, width() - rightReserve);
        m_titleLabel->setText(QFontMetrics(m_titleLabel->font()).elidedText(baseTitle, Qt::ElideMiddle, maxTitleW));

        m_mdToggleBtn->setVisible(m_isMarkdown && !m_editMode);
        if (m_isMarkdown)
            m_mdToggleBtn->setText(m_renderMarkdown ? u8("Исходник") : u8("Чтение MD"));

        m_editBtn->setVisible(!m_readOnly);
        m_editBtn->setText(m_editMode ? u8("Просмотр") : u8("Править"));

        m_saveBtn->setVisible(!m_readOnly);
        m_saveBtn->setEnabled(m_dirty);

        updateStatusLine();
    }

    void updatePagination() {
        if (!m_pageLabel || !m_prevPage || !m_nextPage || !m_editor) return;
        const int totalPages = m_editor->pageCount();
        const int curIdx = qBound(0, m_editor->currentPageIndex(), totalPages - 1);
        const QFontMetrics pfm(m_pageLabel->font());
        int digitW = 0;
        for (char d = '0'; d <= '9'; ++d) digitW = qMax(digitW, pfm.width(QLatin1Char(d)));
        const int digits = QString::number(totalPages).size();
        const int pageW = 2 * digits * digitW + pfm.width(u8(" / ")) + 4;
        if (m_pageLabel->width() != pageW) m_pageLabel->setFixedWidth(pageW);
        m_pageLabel->setText(u8("%1 / %2").arg(curIdx + 1).arg(totalPages));
        m_prevPage->setEnabled(curIdx > 0);
        m_nextPage->setEnabled(curIdx + 1 < totalPages);
    }

    void openPageJump() {
        if (m_editMode || m_editor->pageCount() <= 1 || m_confirm->isVisible()) return;
        const auto update = [this]() {
            updatePageKeypad(m_confirmText, m_confirmYes, m_pageInput, m_editor->pageCount());
        };
        if (!m_pagePad) m_pagePad = buildPageKeypad(m_confirm, m_confirmYes->font(), m_pageInput, update,
                                                      [this]() { return m_editor->pageCount(); });
        m_pageInput.clear();
        m_pageJumpOpen = true;
        screenTrace("action", "text-editor", "open-page-keypad");
        m_pagePad->show();
        m_confirmYes->setText(KobrowseUi::pageGo());
        update();
        m_confirmShade->setGeometry(rect());
        m_confirmShade->show(); m_confirmShade->raise();
        placeConfirmationCard(this, m_confirm, true);
        m_confirm->show(); m_confirm->raise();
    }

    void turnPage(int direction) {
        if (!m_editor || !direction) return;
        m_editor->rebuildPagination(m_editMode);
        const int totalPages = m_editor->pageCount();
        const int nextIdx = qBound(0, m_editor->currentPageIndex() + (direction > 0 ? 1 : -1), totalPages - 1);
        if (nextIdx != m_editor->currentPageIndex()) screenTrace("action", "text-editor", "turn-page");
        m_editor->goToPage(nextIdx);
        updatePagination();
    }

    void showNotice(const QString &msg) {
        if (!m_notice) return;
        m_notice->setMessage(msg);
        m_notice->show();
        m_noticeTimer.start();
    }

    void activateEditorKeyboard() {
        if (!m_editMode) return;
        if (USE_NATIVE_KEYBOARD && m_nativeKeyboard && m_nativeKeyboard->showKeyboard()) {
            m_nativeActive = true;
            m_kbBox->hide();
            m_nativeKeyboard->place();
            m_editor->setFocus(Qt::OtherFocusReason);
            return;
        }
        m_nativeActive = false;
        m_nativeSpace->setFixedHeight(0);
        m_nativeSpace->hide();
        buildFallbackKeyboard();
        m_kbBox->show();
        m_editor->setFocus(Qt::OtherFocusReason);
    }

    void deactivateEditorKeyboard() {
        if (m_nativeKeyboard) m_nativeKeyboard->hideKeyboard();
        m_nativeActive = false;
        m_nativeSpace->setFixedHeight(0);
        m_nativeSpace->hide();
        if (m_kbBox) m_kbBox->hide();
    }

    int level() const { return (m_shift > 0 ? 1 : 0) + (m_alt > 0 ? 2 : 0); }
    void releaseModifiers() {
        bool ch = false;
        if (m_shift == 1) { m_shift = 0; ch = true; }
        if (m_alt == 1) { m_alt = 0; ch = true; }
        if (ch) updateFallbackKeys();
    }
    void insertEditorText(const QString &s) {
        if (!m_editMode || m_readOnly || !m_editor) return;
        m_editor->insertPlainText(s);
        m_editor->ensureCursorVisible();
    }
    void onOutputChar(const QString &s) {
        if (s.length() != 1) return;
        const QChar ch = s.at(0);
        if (m_combine) {
            m_combineBuf += ch;
            if (m_combineBuf.length() > 1) {
                const QHash<QString, QString> &cm = combinations();
                if (cm.contains(m_combineBuf)) insertEditorText(cm.value(m_combineBuf));
                m_combineBuf.clear();
                m_combine = false;
                updateFallbackKeys();
            }
        } else {
            insertEditorText(QString(ch));
        }
        if (ch != QLatin1Char(' ')) releaseModifiers();
    }
    void onKeyClick(QPushButton *b) {
        if (!b || !m_editMode || m_readOnly) return;
        screenTrace("action", "text-editor", "keyboard-key");
        const QString role = b->property("role").toString();
        if (role == u8("out")) { onOutputChar(b->text() == "&&" ? u8("&") : b->text()); return; }
        if (role == u8("Sft")) { m_shift = (m_shift + 1) % 3; updateFallbackKeys(); return; }
        if (role == u8("Alt")) { m_alt = (m_alt + 1) % 3; updateFallbackKeys(); return; }
        if (role == u8("Cmb")) { m_combine = !m_combine; m_combineBuf.clear(); updateFallbackKeys(); return; }
        if (role == u8("Digit")) { insertEditorText(b->text()); return; }
        if (role == "Comma" || role == "Period") { insertEditorText(roleLabel(role)); return; }
        const int nextLayout = role == "Lang" ? 1 - m_layout : keyboardLayoutForRole(role);
        if (nextLayout >= 0) { QTimer::singleShot(0, this, [this, nextLayout]() { setLayoutIndex(nextLayout); }); return; }
        if (role == u8("Spc")) { insertEditorText(u8(" ")); return; }
        if (role == u8("Ret")) { insertEditorText(u8("\n")); return; }
        QTextCursor cur = m_editor->textCursor();
        if (role == u8("DB")) { cur.deletePreviousChar(); m_editor->setTextCursor(cur); return; }
        if (role == u8("DF")) { cur.deleteChar(); m_editor->setTextCursor(cur); return; }
        if (role == u8("MB")) { cur.movePosition(QTextCursor::Left); m_editor->setTextCursor(cur); return; }
        if (role == u8("MF")) { cur.movePosition(QTextCursor::Right); m_editor->setTextCursor(cur); }
    }
    void onLongPress(QPushButton *b) {
        if (!b || !m_editMode || m_readOnly) return;
        const QString digit = b->property("holdDigit").toString();
        if (!digit.isEmpty()) { insertEditorText(digit); return; }
        const QString role = b->property("role").toString();
        if (role == u8("Spc")) {
            const int h = KB.size() * (m_kh + 4) + 8;
            const int w = qMin(width() - 40, 700);
            int y = m_kbBox->mapTo(this, QPoint(0, 0)).y() - h - 8;
            if (y < 8) y = 8;
            m_layoutMenu->setGeometry((width() - w) / 2, y, w, h);
            m_layoutMenu->raise();
            m_layoutMenu->show();
            return;
        }
        QTextCursor cur = m_editor->textCursor();
        if (role == u8("DB")) { cur.movePosition(QTextCursor::PreviousWord, QTextCursor::KeepAnchor); cur.removeSelectedText(); m_editor->setTextCursor(cur); return; }
        if (role == u8("DF")) { cur.movePosition(QTextCursor::NextWord, QTextCursor::KeepAnchor); cur.removeSelectedText(); m_editor->setTextCursor(cur); return; }
        if (role == u8("MB")) { cur.movePosition(QTextCursor::PreviousWord); m_editor->setTextCursor(cur); return; }
        if (role == u8("MF")) { cur.movePosition(QTextCursor::NextWord); m_editor->setTextCursor(cur); }
    }
    void setLayoutIndex(int i) {
        m_layout = g_keyboardLayout = qBound(0, i, KB.size() - 1);
        if (m_layout < 2) g_keyboardLanguage = m_layout;
        m_shift = 0; m_alt = 0; m_combine = false; m_combineBuf.clear();
        m_layoutMenu->hide();
        buildFallbackKeyboard();
    }
    void buildFallbackKeyboard() {
        screenTrace("action", "text-editor", "build-keyboard");
        const bool updatesEnabled = m_kbBox->updatesEnabled();
        if (updatesEnabled) m_kbBox->setUpdatesEnabled(false);
        m_longTimer.stop(); m_longBtn = nullptr; m_longFired = false;
        while (m_kbLay->count() > 0) { QLayoutItem *it = m_kbLay->takeAt(0); delete it; }
        for (int i = 0; i < m_btns.size(); ++i) delete m_btns.at(i);
        m_btns.clear();

        const KbLayout &L = KB[m_layout];
        const int availW = qMax(240, width() - 2 * GAP);
        const double unit = double(availW) / maxLayoutWidth(L);
        const int kh = qMax(24, qRound(height() * 0.069));
        // All four layouts have four rows; keep the editor viewport fixed.
        // Spacing is based on the viewport width, not the selected layout.
        const int pad = qMax(2, qRound(availW * PADDING_RATIO / maxLayoutWidth(KB[0])));
        const int keyboardHeight = 4 * kh + 3 * pad;
        if (m_kbBox->height() != keyboardHeight || m_kbBox->minimumHeight() != keyboardHeight)
            m_kbBox->setFixedHeight(keyboardHeight);
        m_lastKbWidth = availW;
        m_kh = kh;

        const int symPx = KEY_FONT_SET ? KEY_FONT_PX : qMax(10, qRound(kh * 0.52));
        const int funcPx = FUNC_FONT_SET ? FUNC_PX : qMax(8, qRound(kh * 0.34));
        m_fKey.setPixelSize(symPx);   m_fKey.setBold(false);
        m_fFunc.setPixelSize(funcPx); m_fFunc.setBold(false);

        const QList<QPushButton *> mbs = m_layoutMenu->findChildren<QPushButton *>();
        for (int i = 0; i < mbs.size(); ++i) {
            QFont mf = mbs.at(i)->font();
            mf.setPixelSize(funcPx);
            mf.setBold(false);
            mbs.at(i)->setFont(mf);
        }

        m_kbLay->setSpacing(pad);
        m_kbLay->setAlignment(Qt::AlignBottom);
        for (int r = -1; r < 4; ++r) {
            if (r < 0 && m_layout != 2) continue;
            const QVector<KeyDef> &defs = r < 0 ? KB_DIGITS : L.keys[r];
            if (defs.isEmpty()) continue;
            const double rowUnit = r == 3 ? keyboardRowUnit(defs, availW, pad) : unit;
            QVector<int> widths;
            int sumW = 0;
            for (int i = 0; i < defs.size(); ++i) {
                const int wi = qMax(8, qRound(defs.at(i).stretch * rowUnit));
                widths << wi;
                sumW += wi;
            }
            const int used = sumW + (defs.size() + 1) * pad;
            const int side = pad + qMax(0, (availW - used) / 2);

            QHBoxLayout *row = new QHBoxLayout();
            row->setContentsMargins(side, 0, side, 0);
            row->setSpacing(pad);
            int outIdx = 0;
            for (int i = 0; i < defs.size(); ++i) {
                const KeyDef &d = defs.at(i);
                const QString holdDigit = keyboardHoldDigit(m_layout, r, i);
                QPushButton *b = (isIconRole(d.role) || !holdDigit.isEmpty()) ? static_cast<QPushButton *>(new KeyButton(m_kbBox))
                                                    : new QPushButton(m_kbBox);
                b->setFont(isIconRole(d.role) ? m_fFunc : (d.role == u8("out") ? m_fKey : m_fFunc));
                b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                b->setFixedSize(widths.at(i), kh);
                b->setFocusPolicy(Qt::NoFocus);
                b->setStyleSheet(keyQss());
                b->setProperty("role", d.role);
                b->setProperty("row", r);
                if (!holdDigit.isEmpty()) b->setProperty("holdDigit", holdDigit);
                if (r < 0) b->setProperty("digit", i);
                b->setProperty("out", outIdx);
                if (d.role == u8("out")) ++outIdx;
                connect(b, &QPushButton::clicked, this, [this, b]() { onKeyClick(b); });
                row->addWidget(b);
                m_btns << b;
            }
            m_kbLay->addLayout(row);
        }
        updateFallbackKeys();
        if (updatesEnabled) m_kbBox->setUpdatesEnabled(true);
    }
    void updateFallbackKeys() {
        const KbLayout &L = KB[m_layout];
        const int lv = level();
        for (int i = 0; i < m_btns.size(); ++i) {
            QPushButton *b = m_btns.at(i);
            const QString role = b->property("role").toString();
            if (role == u8("out")) {
                const int r = b->property("row").toInt();
                const int idx = b->property("out").toInt();
                const QString s = L.outputs[lv][r];
                b->setText(idx < s.length() ? (s.at(idx) == QLatin1Char('&') ? u8("&&") : QString(s.at(idx))) : QString());
            } else if (role == u8("Digit")) {
                b->setText(keyboardDigit(b->property("digit").toInt()));
            } else if (role == u8("Spc") || isIconRole(role)) {
                b->setText(QString());
            } else {
                b->setText(roleLabel(role));
            }
            const bool locked = (role == u8("Sft") && m_shift == 2)
                             || (role == u8("Alt") && m_alt == 2)
                             || (role == u8("Cmb") && m_combine);
            b->setProperty("locked", locked);
            b->style()->unpolish(b);
            b->style()->polish(b);
        }
    }

    QPushButton *buttonAt(const QPoint &p) const {
        for (QWidget *cur = childAt(p); cur && cur != this; cur = cur->parentWidget())
            if (QPushButton *b = qobject_cast<QPushButton *>(cur)) return b;
        return nullptr;
    }
    bool inEditorArea(const QPoint &p) const {
        if (!m_editor || !m_editor->isVisible()) return false;
        return m_editor->rect().contains(m_editor->mapFrom(this, p));
    }

    bool handleTouch(QEvent *e) {
        const QEvent::Type t = e->type();
        if (t != QEvent::TouchBegin && t != QEvent::TouchUpdate
            && t != QEvent::TouchEnd && t != QEvent::TouchCancel) return false;
        const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
        const QPoint p = pts.isEmpty() ? QPoint() : mapFromGlobal(pts.first().screenPos().toPoint());
        if (t == QEvent::TouchBegin && m_notice && m_notice->isVisible()) m_notice->hide();

        if (m_confirm && m_confirm->isVisible()) {
            if (t == QEvent::TouchBegin) {
                QPushButton *b = buttonAt(p);
                m_touchBtn = (b && b->isEnabled() && m_confirm->isAncestorOf(b)) ? b : nullptr;
                if (m_touchBtn) m_touchBtn->setDown(true);
            } else if (t == QEvent::TouchUpdate && m_touchBtn) {
                if (!m_touchBtn->rect().contains(m_touchBtn->mapFrom(this, p))) {
                    m_touchBtn->setDown(false);
                    m_touchBtn = nullptr;
                }
            } else if (t == QEvent::TouchEnd || t == QEvent::TouchCancel) {
                QPushButton *b = m_touchBtn;
                m_touchBtn = nullptr;
                if (b) {
                    b->setDown(false);
                    if (t == QEvent::TouchEnd && b->isEnabled() && b->rect().contains(b->mapFrom(this, p)))
                        b->click();
                }
            }
            e->accept();
            return true;
        }

        if (m_edgeBrightness.touch(t, p, pts.size(), size(), inEditorArea(p) && !m_layoutMenu->isVisible(),
                [this](int level) { m_deviceStatus->showBrightness(level); m_deviceStatus->hideBrightnessSoon(); })) {
            m_touchActive = false;
            m_editorDrag = false;
            m_longTimer.stop();
            m_longBtn = nullptr;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            e->accept();
            return true;
        }

        switch (t) {
        case QEvent::TouchBegin: {
            m_touchActive = true;
            m_pressPos = p;
            m_moved = false;
            m_editorDrag = inEditorArea(p);
            m_scrollStart = m_editor->verticalScrollBar() ? m_editor->verticalScrollBar()->value() : 0;
            m_longTimer.stop();
            m_longFired = false;
            m_longBtn = nullptr;
            QPushButton *b = buttonAt(p);
            m_touchBtn = (b && b->isEnabled()) ? b : nullptr;
            if (m_touchBtn) {
                m_touchBtn->setDown(true);
                if (m_kbBox && m_kbBox->isVisible() && m_kbBox->isAncestorOf(m_touchBtn)
                    && (hasLongAction(m_touchBtn->property("role").toString()) || m_touchBtn->property("holdDigit").isValid())) {
                    m_longBtn = m_touchBtn;
                    m_longTimer.start();
                }
            }
            break;
        }
        case QEvent::TouchUpdate:
            if (!m_touchActive) break;
            if (!pts.isEmpty() && (p - m_pressPos).manhattanLength() > SWIPE_PX) {
                m_moved = true;
                m_longTimer.stop();
                m_longBtn = nullptr;
                if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            }
            if (m_moved && m_editorDrag && m_editMode && m_editor->verticalScrollBar()) {
                m_editor->verticalScrollBar()->setValue(m_scrollStart - (p.y() - m_pressPos.y()));
            }
            break;
        case QEvent::TouchEnd:
            if (!m_touchActive) break;
            m_touchActive = false;
            m_longTimer.stop();
            m_longBtn = nullptr;
            if (m_touchBtn) {
                QPushButton *b = m_touchBtn;
                m_touchBtn = nullptr;
                b->setDown(false);
                if (!m_longFired && !m_moved && b->isEnabled() && b->rect().contains(b->mapFrom(this, p)))
                    b->click();
                break;
            }
            if (m_layoutMenu->isVisible()) {
                m_layoutMenu->hide();
                break;
            }
            if (m_editorDrag) {
                m_editorDrag = false;
                if (m_moved && !m_editMode) {
                    const int dy = p.y() - m_pressPos.y();
                    if (qAbs(dy) > SWIPE_PX) turnPage(dy < 0 ? 1 : -1);
                } else if (!m_moved && m_editMode) {
                    QPoint vp = m_editor->viewport()->mapFrom(this, p);
                    vp.setX(qBound(0, vp.x(), qMax(0, m_editor->viewport()->width() - 1)));
                    vp.setY(qBound(0, vp.y(), qMax(0, m_editor->viewport()->height() - 1)));
                    m_editor->setTextCursor(m_editor->cursorForPosition(vp));
                    m_editor->setFocus(Qt::OtherFocusReason);
                    m_editor->ensureWholeCursorLineVisible();
                    m_editor->viewport()->update();
                }
            }
            break;
        case QEvent::TouchCancel:
            m_touchActive = false;
            m_editorDrag = false;
            m_longTimer.stop();
            m_longBtn = nullptr;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            break;
        default:
            break;
        }
        e->accept();
        return true;
    }

    EdgeBrightness m_edgeBrightness{this};
    QString m_root, m_trash, m_path;
    QString m_rawText, m_savedText;
    TextDocumentEncoding m_encoding = TextUtf8;
    bool m_crlf = false;
    bool m_readOnly = false;
    bool m_isMarkdown = false;
    bool m_renderMarkdown = false;
    bool m_allowAdds = false;
    bool m_allowKobo = false;
    bool m_startInEditMode = false;
    bool m_editMode = false;
    bool m_dirty = false;
    bool m_syncingEditor = false;
    bool m_nativeActive = false;
    std::function<void()> m_onSaved;

    int m_docPx = 24;
    DeviceStatusBar *m_deviceStatus = nullptr;
    QWidget *m_header = nullptr;
    ChromeButton *m_closeBtn = nullptr;
    QLabel *m_titleLabel = nullptr;
    QPushButton *m_mdToggleBtn = nullptr;
    QPushButton *m_editBtn = nullptr;
    QPushButton *m_saveBtn = nullptr;
    CodeTextEdit *m_editor = nullptr;
    FooterNotice *m_notice = nullptr;
    QWidget *m_footer = nullptr;
    ChromeButton *m_prevPage = nullptr;
    ChromeButton *m_nextPage = nullptr;
    QPushButton *m_pageLabel = nullptr;
    QWidget *m_pagePad = nullptr;
    QString m_pageInput;
    bool m_pageJumpOpen = false;
    QLabel *m_encodingLabel = nullptr;
    QWidget *m_nativeSpace = nullptr;
    NativeKeyboard *m_nativeKeyboard = nullptr;

    QWidget *m_kbBox = nullptr;
    QVBoxLayout *m_kbLay = nullptr;
    QWidget *m_layoutMenu = nullptr;
    QVector<QPushButton *> m_btns;
    QFont m_fKey, m_fFunc;
    int m_layout = g_keyboardLayout, m_shift = 0, m_alt = 0;
    bool m_combine = false;
    QString m_combineBuf;
    int m_lastKbWidth = 0, m_kh = 40;

    QWidget *m_confirmShade = nullptr;
    QWidget *m_confirm = nullptr;
    QLabel *m_confirmText = nullptr;
    QPushButton *m_confirmNo = nullptr;
    QPushButton *m_confirmYes = nullptr;

    QPoint m_pressPos;
    bool m_touchActive = false;
    bool m_moved = false;
    bool m_editorDrag = false;
    int m_scrollStart = 0;
    QPushButton *m_touchBtn = nullptr;
    QPushButton *m_longBtn = nullptr;
    bool m_longFired = false;
    QTimer m_longTimer;
    QTimer m_noticeTimer;
};

static bool loadViewerImage(const QString &root, const QString &trash, const QString &path,
                            QImage &outImage, QString &errorOut) {
    if (path.endsWith(QLatin1String(".webp"), Qt::CaseInsensitive)) {
        errorOut = KobrowseUi::unsupportedWebp();
        return false;
    }
    const QString cleanRoot = QDir::cleanPath(QFileInfo(root).absoluteFilePath());
    const QString cleanTrash = trash.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if ((!cleanTrash.isEmpty() && pathWithin(cleanPath, cleanTrash)) || trashSubtreePath(cleanRoot, cleanPath)) {
        errorOut = u8("Открытие и распаковка файлов в корзине недоступны");
        return false;
    }
    if (!safeLocalPath(cleanRoot, cleanPath)) {
        errorOut = u8("Файл недоступен для просмотра");
        return false;
    }
    const QFileInfo fi(cleanPath);
    const QByteArray encodedName = QFile::encodeName(fi.fileName());
    if (encodedName.isEmpty() || QFile::decodeName(encodedName) != fi.fileName()) {
        errorOut = u8("Недопустимое имя файла");
        return false;
    }
    const int dirFd = openLocalDirectoryFd(cleanRoot, fi.absolutePath());
    if (dirFd < 0) {
        errorOut = u8("Нет доступа к папке файла");
        return false;
    }
    const int fd = ::openat(dirFd, encodedName.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    ::close(dirFd);
    if (fd < 0) {
        errorOut = u8("Не удалось открыть файл изображения");
        return false;
    }
    struct stat st;
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        errorOut = u8("Выбранный объект не является обычным файлом");
        return false;
    }
    if (st.st_size <= 0) {
        ::close(fd);
        errorOut = u8("Файл изображения пуст");
        return false;
    }
    if (st.st_size > 64LL * 1024 * 1024) {
        ::close(fd);
        errorOut = u8("Файл изображения слишком большой (макс. 64 МБ)");
        return false;
    }

    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        errorOut = u8("Не удалось открыть файл изображения");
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
            errorOut = u8("Слишком большое разрешение изображения");
            return false;
        }

    }

    QImage decoded = reader.read();
    file.close();
    if (!decoded.isNull() && qint64(decoded.width()) * decoded.height() > 64000000) {
        errorOut = u8("Слишком большое разрешение изображения");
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
                errorOut = u8("Формат изображения «.%1» не поддерживается").arg(suffix);
                return false;
            }
        }
        errorOut = u8("Не удалось загрузить изображение");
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

class ImageViewerWindow : public QWidget {
#ifdef KOBROWSE_SETTINGS_TEST
    friend class SettingsUiTest;
#endif
public:
    ImageViewerWindow(QWidget *parent, const QString &filePath, const QImage &image,
                      const QString &root, const QString &trash)
        : QWidget(parent),
          m_path(QDir::cleanPath(QFileInfo(filePath).absoluteFilePath())),
          m_fileName(QFileInfo(filePath).fileName()),
          m_image(image), m_root(root), m_trash(trash) {
        collectImages();
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAutoFillBackground(true);
        setStyleSheet(u8("QWidget{background-color:#FFFFFF;color:#000000;}"));

        const double uiScale = SCREEN_DPI / 300.0;
        const int textInset = qMax(14, GAP + qRound(20 * uiScale));
        const int vPad = qMax(6, qRound(10 * uiScale));
        const int closeSize = qMax(56, qRound(72 * uiScale));

        m_topBar = new QWidget(this);
        m_topBar->setObjectName(u8("imageViewerTopBar"));
        m_topBar->setAttribute(Qt::WA_AcceptTouchEvents);
        m_topBar->setAttribute(Qt::WA_StyledBackground, true);
        m_topBar->setStyleSheet(u8(
            "QWidget#imageViewerTopBar{background-color:#FFFFFF;color:#000000;border-bottom:1px solid #000000;}"));

        QHBoxLayout *topRow = new QHBoxLayout(m_topBar);
        topRow->setContentsMargins(textInset, vPad, qMax(8, GAP), vPad);
        topRow->setSpacing(8);

        m_titleLabel = new PlainLabel(m_fileName, m_topBar);
        m_titleLabel->setObjectName(u8("imageViewerTitle"));
        QFont titleFont = georgiaFont();
        titleFont.setPixelSize(qMax(20, qRound(FONT_MSG * 1.45)));
        titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        titleFont.setWordSpacing(0);
        titleFont.setStretch(QFont::Unstretched);
        titleFont.setBold(false);
        m_titleLabel->setFont(titleFont);
        m_titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        topRow->addWidget(m_titleLabel, 1, Qt::AlignVCenter);

        m_zoomBtn = new ChromeButton(I_ACTUAL_SIZE, QString(), m_topBar);
        m_zoomBtn->setObjectName(u8("imageViewerZoom"));
        m_zoomBtn->setAttribute(Qt::WA_AcceptTouchEvents);
        m_zoomBtn->setFixedSize(closeSize, closeSize);
        m_zoomBtn->setIconScale(1.45);
        syncZoomControls();
        connect(m_zoomBtn, &QPushButton::clicked, this, [this]() {
            screenTrace("action", "image-viewer", isZoomed() ? "fit-image" : "actual-size");
            m_actualSize = !isZoomed();
            m_zoom = 1;
            m_pan = QPointF();
            syncZoomControls();
            update();
        });
        topRow->addWidget(m_zoomBtn, 0, Qt::AlignVCenter);

        m_closeBtn = new ChromeButton(I_CLOSE, QString(), m_topBar);
        m_closeBtn->setObjectName(u8("closeImageViewer"));
        m_closeBtn->setAttribute(Qt::WA_AcceptTouchEvents);
        m_closeBtn->setAccessibleName(u8("Закрыть просмотр изображения"));
        m_closeBtn->setIconScale(1.45);
        m_closeBtn->setFixedSize(closeSize, closeSize);
        connect(m_closeBtn, &QPushButton::clicked, this, [this]() { close(); });
        topRow->addWidget(m_closeBtn, 0, Qt::AlignVCenter);

        m_barHeight = closeSize + 2 * vPad + 1;
        m_topBar->hide();
        qApp->installEventFilter(this);
    }

    ~ImageViewerWindow() override {
        qApp->removeEventFilter(this);
        if (g_imageViewer.data() == this) g_imageViewer.clear();
    }

    bool isTopBarVisible() const { return m_topBar && m_topBar->isVisible(); }

    void setTopBarVisible(bool visible) {
        if (!m_topBar || (!visible && isZoomed()) || m_topBar->isHidden() == !visible) return;
        screenTrace("action", "image-viewer", visible ? "show-title" : "hide-title");
        if (visible) {
            placeTopBar();
            m_topBar->show();
            m_topBar->raise();
        } else {
            m_topBar->hide();
        }
        update();
    }

protected:
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        placeTopBar();
    }

    void hideEvent(QHideEvent *e) override {
        m_edgeBrightness.cancel();
        m_touchActive = false;
        m_moved = false;
        m_multi = Idle;
        if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
        QWidget::hideEvent(e);
    }

    void closeEvent(QCloseEvent *e) override {
        qApp->removeEventFilter(this);
        if (g_imageViewer.data() == this) g_imageViewer.clear();
        QWidget::closeEvent(e);
    }

    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        clampPan();
        m_cachedSize = QSize();
        placeTopBar();
    }

    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), Qt::white);
        if (m_image.isNull() || width() <= 0 || height() <= 0) return;
        if (!isZoomed() && (m_cachedSize != size() || m_scaledPixmap.isNull())) {
            const QSize target = (m_rotation % 180) ? QSize(height(), width()) : size();
            const QImage scaled = m_image.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            m_scaledPixmap = QPixmap::fromImage(scaled);
            m_cachedSize = size();
        }
        painter.translate(width() / 2.0, height() / 2.0);
        painter.translate(m_pan);
        painter.rotate(m_rotation);
        if (isZoomed()) {
            const QSizeF display = imageDisplaySize();
            painter.setRenderHint(QPainter::SmoothPixmapTransform, !m_actualSize);
            painter.drawImage(QRectF(-display.width()/2, -display.height()/2, display.width(), display.height()), m_image);
        } else {
            painter.drawPixmap(-m_scaledPixmap.width() / 2, -m_scaledPixmap.height() / 2, m_scaledPixmap);
        }

    }

    bool event(QEvent *e) override {
        if (handleTouch(e)) return true;
        return QWidget::event(e);
    }

    bool eventFilter(QObject *obj, QEvent *e) override {
        if (!isVisible()) return false;
        if (e->type() == QEvent::Paint && g_screenLoggingEnabled.load()) {
            traceSurfacePaint(obj, e, this, "image-viewer");
            traceSurfacePaint(obj, e, m_topBar, "image-title");
        }
        const QEvent::Type t = e->type();
        if (t == QEvent::Show && obj->isWidgetType() && obj != this) {
            QWidget *shown = static_cast<QWidget *>(obj);
            if (!isAncestorOf(shown) && !m_usbProbePending) {
                m_usbProbePending = true;
                QTimer::singleShot(0, this, [this]() {
                    m_usbProbePending = false;
                    if (isVisible() && usbPluggedInViewVisible()) setupLifecycleSignals();
                });
            }
        }
        if (t == QEvent::TouchBegin && usbPluggedInViewVisible()) {
            setupLifecycleSignals();
            return false;
        }
        if (!(t == QEvent::TouchBegin || t == QEvent::TouchUpdate
              || t == QEvent::TouchEnd || t == QEvent::TouchCancel)
            || obj == this || !obj->isWidgetType())
            return false;
        QWidget *w = static_cast<QWidget *>(obj);
        if (isAncestorOf(w)) return handleTouch(e);
        if (w == window() || w->isAncestorOf(this)) {
            const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
            if (!pts.isEmpty() && rect().contains(mapFromGlobal(pts.first().screenPos().toPoint())))
                return handleTouch(e);
        }
        return false;
    }

private:
    void collectImages() {
        const QDir dir = QFileInfo(m_path).absoluteDir();
        const auto entries = browserQtEntries(dir, SHOW_HIDDEN);
        for (const QFileInfo &entry : entries) {
            if (!entry.isSymLink() && entry.isFile() && isViewerImageFileName(entry.fileName()))
                m_images.append(entry.absoluteFilePath());
        }
        if (!m_images.contains(m_path)) m_images.append(m_path);
        m_imageIndex = m_images.indexOf(m_path);
    }

    void stepImage(int direction) {
        int next = m_imageIndex + direction;
        QImage image;
        for (; next >= 0 && next < m_images.size(); next += direction) {
            if (m_unreadable.contains(m_images.at(next))) continue;
            QString error;
            if (loadViewerImage(m_root, m_trash, m_images.at(next), image, error)) break;
            m_unreadable.insert(m_images.at(next));
            klog(error);
        }
        if (image.isNull()) return;
        screenTrace("action", "image-viewer", direction > 0 ? "next-image" : "previous-image");
        m_imageIndex = next;
        m_path = m_images.at(next);
        m_fileName = QFileInfo(m_path).fileName();
        m_image = image;
        m_rotation = 0; m_zoom = 1.0; m_actualSize = false; m_pan = QPointF();
        syncZoomControls();
        m_scaledPixmap = QPixmap();
        placeTopBar();
        update();
    }

    void placeTopBar() {
        if (!m_topBar) return;
        m_topBar->setGeometry(0, 0, width(), m_barHeight);
        if (m_titleLabel && m_closeBtn) {
            const int avail = qMax(80, width() - m_closeBtn->width() - m_zoomBtn->width() - GAP * 3 - 40);
            const QFontMetrics fm(m_titleLabel->font());
            const QString prefix = u8("%1 / %2  ·  ").arg(m_imageIndex + 1).arg(m_images.size());
            m_titleLabel->setText(prefix + fm.elidedText(m_fileName, Qt::ElideMiddle, qMax(0, avail - fm.width(prefix))));
        }
    }

    QPushButton *buttonAt(const QPoint &p) const {
        if (!m_topBar || !m_topBar->isVisible() || !m_closeBtn) return nullptr;
        for (QPushButton *button : {m_closeBtn, m_zoomBtn})
            if (button->rect().contains(button->mapFrom(this, p))) return button;
        return nullptr;
    }

    bool isZoomed() const { return m_actualSize || m_zoom > 1; }
    QSize fitImageSize() const {
        return m_image.size().scaled((m_rotation % 180) ? QSize(height(), width()) : size(), Qt::KeepAspectRatio);
    }
    QSizeF imageDisplaySize() const {
        return m_actualSize ? QSizeF(m_image.size()) : QSizeF(fitImageSize()) * m_zoom;
    }
    void syncZoomControls() {
        const bool zoomed = isZoomed();
        m_zoomBtn->setChromeIcon(zoomed ? I_FIT_IMAGE : I_ACTUAL_SIZE);
        const QString name = zoomed ? QCoreApplication::translate("ImageViewer", "Вписать изображение")
                                    : QCoreApplication::translate("ImageViewer", "Масштаб 1:1");
        if (m_zoomBtn->accessibleName() != name) m_zoomBtn->setAccessibleName(name);
        if (zoomed) setTopBarVisible(true);
    }

    void clampPan() {
        if (!isZoomed() || m_image.isNull()) { m_pan = QPointF(); return; }
        QSizeF fitted = imageDisplaySize();
        if (m_rotation % 180) fitted.transpose();
        const qreal x = qMax<qreal>(0, (fitted.width() - width()) / 2);
        const qreal y = qMax<qreal>(0, (fitted.height() - height()) / 2);
        m_pan = QPointF(qBound(-x, m_pan.x(), x), qBound(-y, m_pan.y(), y));
    }

    bool handleTouch(QEvent *e) {
        const QEvent::Type t = e->type();
        if (t != QEvent::TouchBegin && t != QEvent::TouchUpdate
            && t != QEvent::TouchEnd && t != QEvent::TouchCancel)
            return false;
        const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
        const QPoint p = pts.isEmpty() ? QPoint() : mapFromGlobal(pts.first().screenPos().toPoint());

        // Choose pinch or twist once the movement passes a threshold. Stable
        // touch IDs prevent a reordered point list from faking a rotation.
        if (t == QEvent::TouchBegin) { m_multi = Idle; m_startDistance = 0; m_twistAngle = 0; }
        if ((t == QEvent::TouchBegin || t == QEvent::TouchUpdate) && pts.size() == 2) {
            auto a = pts.at(0), b = pts.at(1);
            if (a.id() > b.id()) qSwap(a, b);
            const QLineF axis(a.screenPos(), b.screenPos());
            const QPointF midpoint = mapFromGlobal(axis.pointAt(.5).toPoint()) - QPointF(width()/2.0, height()/2.0);
            if (axis.length() >= 20) {
                if (!m_startDistance) {
                    m_startDistance = axis.length(); m_startAngle = axis.angle();
                    m_startZoom = m_actualSize ? qreal(m_image.width()) / qMax(1, fitImageSize().width()) : m_zoom; m_startPan = m_pan; m_startMidpoint = midpoint;
                }
                const qreal ratio = axis.length() / m_startDistance;
                qreal delta = axis.angle() - m_startAngle;
                if (delta > 180) delta -= 360;
                if (delta < -180) delta += 360;
                if (m_multi == Tracking) {
                    if (qAbs(delta) >= 30 && qAbs(delta) / 30 > qAbs(ratio - 1) / .15) m_multi = Twist;
                    else if (qAbs(ratio - 1) >= .15) {
                        screenTrace("action", "image-viewer", "pinch");
                        m_multi = Pinch;
                    }
                }
                if (m_multi == Twist) m_twistAngle = delta;
                if (m_multi == Pinch) {
                    const qreal zoom = qBound<qreal>(1, m_startZoom * ratio, qMax<qreal>(3, m_startZoom));
                    const QPointF oldPan = m_pan;
                    m_pan = midpoint - (m_startMidpoint - m_startPan) * (zoom / m_startZoom);
                    const bool zoomChanged = m_actualSize || !qFuzzyCompare(zoom, m_zoom);
                    m_actualSize = false;
                    m_zoom = zoom;
                    if (zoomChanged) syncZoomControls();
                    clampPan();
                    if (zoomChanged || oldPan != m_pan) update();
                }
            }
            if (m_multi == Idle) m_multi = Tracking;
            m_edgeBrightness.cancel(); m_touchActive = false;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            e->accept(); return true;
        }
        if (m_multi != Idle && t != QEvent::TouchBegin) {
            if (t == QEvent::TouchEnd && m_multi == Twist && qAbs(m_twistAngle) >= 30) {
                screenTrace("action", "image-viewer", "rotate");
                m_rotation = (m_rotation + (m_twistAngle < 0 ? 90 : 270)) % 360;
                m_cachedSize = QSize();
                clampPan();
                update();
            }
            if (t == QEvent::TouchEnd || t == QEvent::TouchCancel) m_multi = Idle;
            e->accept(); return true;
        }
        const bool onImage = !isTopBarVisible() || !m_topBar->geometry().contains(p);
        if (t == QEvent::TouchBegin) { m_swipeDirection = 0; m_swipeUp = false; }
        if ((t == QEvent::TouchUpdate || t == QEvent::TouchEnd) && m_touchActive && m_swipeImage && pts.size() == 1) {
            const QPoint d = p - m_pressPos;
            if (isZoomed()) {
                if (d.manhattanLength() > SWIPE_PX || m_moved) {
                    if (!m_moved) screenTrace("action", "image-viewer", "pan");
                    const QPointF oldPan = m_pan;
                    m_pan = m_dragStart + d;
                    clampPan();
                    if (oldPan != m_pan) update();
                }
            } else if (!m_swipeUp && !m_swipeDirection && qAbs(d.x()) > SWIPE_PX && qAbs(d.x()) >= qAbs(d.y())) {
                m_swipeDirection = d.x() < 0 ? 1 : -1;
                m_edgeBrightness.cancel();
            } else if (!m_swipeDirection && d.y() < -SWIPE_PX && -d.y() > qAbs(d.x())) {
                m_swipeUp = true;
            }
        }
        if (m_edgeBrightness.touch(t, p, pts.size(), size(), onImage && p.x() <= width() * 0.07,
                [](int) {})) {
            m_touchActive = false;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            e->accept();
            return true;
        }
        switch (t) {
        case QEvent::TouchBegin:
            m_touchActive = pts.size() == 1;
            m_swipeImage = m_touchActive && (!isTopBarVisible() || !m_topBar->geometry().contains(p));
            if (!m_touchActive) break;
            m_pressPos = p;
            m_dragStart = m_pan;
            m_moved = false;
            m_touchBtn = buttonAt(p);
            if (m_touchBtn) m_touchBtn->setDown(true);
            break;
        case QEvent::TouchUpdate:
            if (!m_touchActive) break;
            if (pts.size() != 1) {
                m_touchActive = false;
                if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
                break;
            }
            if (!pts.isEmpty() && (p - m_pressPos).manhattanLength() > SWIPE_PX) {
                m_moved = true;
                if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            } else if (m_touchBtn && !m_touchBtn->rect().contains(m_touchBtn->mapFrom(this, p))) {
                m_touchBtn->setDown(false);
                m_touchBtn = nullptr;
            }
            break;
        case QEvent::TouchEnd: {
            if (!m_touchActive) break;
            m_touchActive = false;
            if (m_touchBtn) {
                QPushButton *b = m_touchBtn;
                m_touchBtn = nullptr;
                b->setDown(false);
                if (!m_moved && b->isEnabled() && b->rect().contains(b->mapFrom(this, p)))
                    b->click();
                break;
            }
            const QPoint delta = p - m_pressPos;
            if (m_swipeDirection) {
                stepImage(m_swipeDirection);
                break;
            }
            if (m_swipeUp) { close(); break; }
            if (!m_moved && !pts.isEmpty() && delta.manhattanLength() <= SWIPE_PX && p.y() < height() / 4) {
                if (!isTopBarVisible() || !m_topBar->geometry().contains(p)) setTopBarVisible(!isTopBarVisible());
            }
            break;
        }
        case QEvent::TouchCancel:
            m_touchActive = false;
            m_moved = false;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            break;
        default:
            break;
        }
        e->accept();
        return true;
    }

    EdgeBrightness m_edgeBrightness{this};
    int m_swipeDirection = 0;
    bool m_swipeUp = false, m_actualSize = false;
    ChromeButton *m_zoomBtn = nullptr;
    enum MultiGesture { Idle, Tracking, Pinch, Twist } m_multi = Idle;
    qreal m_startDistance = 0, m_startAngle = 0, m_twistAngle = 0, m_startZoom = 1;
    int m_rotation = 0;
    qreal m_zoom = 1;
    QPointF m_pan, m_dragStart, m_startPan, m_startMidpoint;
    QSet<QString> m_unreadable;
    QString m_path;
    QString m_fileName;
    QImage m_image;
    QString m_root, m_trash;
    QStringList m_images;
    int m_imageIndex = 0;
    bool m_swipeImage = false;
    bool m_usbProbePending = false;
    QPixmap m_scaledPixmap;
    QSize m_cachedSize;
    int m_barHeight = 72;
    QWidget *m_topBar = nullptr;
    PlainLabel *m_titleLabel = nullptr;
    ChromeButton *m_closeBtn = nullptr;
    QPoint m_pressPos;
    bool m_touchActive = false;
    bool m_moved = false;
    QPushButton *m_touchBtn = nullptr;
};

static bool ktext_open(QWidget *fallbackHost, const QString &root, const QString &trash, const QString &path,
                       const TextDocumentData &doc, bool allowAdds, bool allowKobo, bool startInEditMode,
                       const std::function<void()> &onSaved = std::function<void()>()) {
    if (g_editor) g_editor->close();
    if (g_imageViewer) g_imageViewer->close();
    setupLifecycleSignals();
    QWidget *host = koboHostWindow();
    if (!host && fallbackHost) host = fallbackHost->window();
    if (!host) return false;
    screenTrace("action", "text-editor", "open");
    g_editor = new TextEditorWindow(host, root, trash, path, doc, allowAdds, allowKobo, startInEditMode, onSaved);
    attachSleepWindow(g_editor.data());
    g_editor->setGeometry(host->rect());
    g_editor->show();
    g_editor->raise();
    klog(u8("text editor shown"));
    return true;
}

static bool kimage_open(QWidget *fallbackHost, const QString &root, const QString &trash,
                        const QString &path, QString *errorOut = nullptr) {
    QWidget *host = koboHostWindow();
    if (!host && fallbackHost) host = fallbackHost->window();
    if (!host) {
        if (errorOut) *errorOut = u8("Не удалось открыть просмотр изображения");
        return false;
    }
    QImage image;
    QString err;
    if (!loadViewerImage(root, trash, path, image, err)) {
        if (errorOut) *errorOut = err;
        return false;
    }
    if (g_editor) g_editor->close();
    if (g_imageViewer) g_imageViewer->close();
    setupLifecycleSignals();
    screenTrace("action", "image-viewer", "open");
    g_imageViewer = new ImageViewerWindow(host, path, image, root, trash);
    attachSleepWindow(g_imageViewer.data());
    g_imageViewer->setGeometry(host->rect());
    g_imageViewer->show();
    g_imageViewer->raise();
    klog(u8("image viewer shown"));
    return true;
}


static void kobrowse_open();

// Пункты экрана «Настройки»: ключ kobrowse.json, подпись, тип, шаг, пределы, знаков после запятой
enum SetType { S_NUM, S_FONT, S_BOOL };
struct SetItem { const char *key, *label; SetType type; double step, lo, hi; int dec; };
static const SetItem SET_ITEMS[] = {
    { "list_pt",       "Размер шрифта списка",    S_NUM,  0.5, 7,   14,   1 },
    { "text_pt",       "Размер шрифта текста",    S_NUM,  0.5, 7,   18,   1 },
    { "list_font",     "Шрифт списка файлов",    S_FONT, 0,   0,   0,    0 },
    { "long_tap_ms",   "Долгое нажатие",         S_NUM,  50,  350, 700,  0 },
    { "allow_adds_edit", "Разрешить изменение .adds", S_BOOL, 0, 0, 1, 0 },
    { "allow_kobo_session", "Разрешить изменение .kobo", S_BOOL, 0, 0, 1, 0 },
    { "trash_enabled", "Перемещать удалённое в корзину", S_BOOL, 0, 0, 1, 0 },
    { "logging_enabled", "Записывать журнал отладки", S_BOOL, 0, 0, 1, 0 },
    { "screen_logging_enabled", "Записывать журнал экрана", S_BOOL, 0, 0, 1, 0 },
    { "sleep_logging_enabled", "Записывать журнал сна", S_BOOL, 0, 0, 1, 0 },
    { "show_hidden",   "Показывать скрытые файлы", S_BOOL, 0, 0, 1, 0 },
    { "open_books",    "Открывать книги в читалке", S_BOOL, 0, 0, 1, 0 },
    { "hide_kobo_images",   "Скрывать изображения",              S_BOOL, 0, 0, 1, 0 },
    { "hide_kobo_text",     "Скрывать текстовые файлы редактора", S_BOOL, 0, 0, 1, 0 },
    { "archive_screenshots", "Screenshots", S_BOOL, 0, 0, 1, 0 },
    { "use_native_keyboard", "Системная клавиатура Kobo",      S_BOOL, 0, 0, 1, 0 },
    { "hide_kobo_dotfiles", "Скрывать папки и файлы с точкой",    S_BOOL, 0, 0, 1, 0 },
};
static const int SET_COUNT = int(sizeof(SET_ITEMS) / sizeof(SET_ITEMS[0]));
static bool isFontSizeSetting(const QString &key) {
    return key == u8("list_pt") || key == u8("text_pt") || key == u8("long_tap_ms");
}
// Inline choices share the same black/white selection feedback as Kobo controls.
class SettingChoiceButton : public QPushButton {
public:
    SettingChoiceButton(const QString &label, const QFont &face, bool preview, QWidget *parent)
        : QPushButton(label, parent), m_face(face), m_preview(preview) {
        setFocusPolicy(Qt::NoFocus);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        const int lines = preview ? 2 : 1;
        setMinimumHeight(qMax(48, QFontMetrics(face).lineSpacing() * lines + 20));
        setAccessibleName(label);
    }
    void setSelected(bool selected) { m_selected = selected; update(); }
    bool isSelected() const { return m_selected; }
    QFont previewFont() const { return m_face; }
    static QString sampleText() { return u8("Съешь ещё этих мягких булок."); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        const bool selected = m_selected || isDown();
        p.fillRect(rect(), selected ? Qt::black : Qt::white);
        p.setPen(selected ? Qt::white : Qt::black);
        p.setFont(m_face);
        const QFontMetrics fm(m_face);
        if (m_preview) {
            const int left = qMax(8, BTN_MARGIN);
            const int available = qMax(1, width() - 2 * left);
            const int lineHeight = fm.lineSpacing();
            const int top = (height() - 2 * lineHeight) / 2;
            p.drawText(QRect(left, top, available, lineHeight), Qt::AlignLeft | Qt::AlignVCenter,
                       fm.elidedText(text(), Qt::ElideRight, available));
            p.drawText(QRect(left, top + lineHeight, available, lineHeight), Qt::AlignLeft | Qt::AlignVCenter,
                       fm.elidedText(sampleText(), Qt::ElideRight, available));
        } else {
            p.drawText(rect().adjusted(4, 0, -4, 0), Qt::AlignCenter,
                       fm.elidedText(text(), Qt::ElideRight, qMax(1, width() - 8)));
        }
        p.setPen(QPen(Qt::black, qMax(1.0, BTN_PEN)));
        p.drawRect(QRectF(rect()).adjusted(BTN_PEN/2, BTN_PEN/2, -BTN_PEN/2, -BTN_PEN/2));
    }
private:
    QFont m_face;
    bool m_preview, m_selected = false;
};

// ---------- окно менеджера ----------
// Read-only native state; the pointer is replaceable in isolated Qt tests.
static SleepViewState (*workLifecycleState)() = queryNativeSleepView;
// Определена ниже: держит хук canSuspend и связку с Kobalt (см. раздел standby).
static void ensureStandbyHook();
// Определена ниже: сводка последнего решения canSuspend для строки о сне.
static QString standbyState();
// Определена ниже: карта GOT-слотов canSuspend в загруженных модулях.
static QString describeCanSuspendSlots();
// Без Q_OBJECT: только сигналы Qt + лямбды, moc не нужен
class KobrowseWindow : public QWidget {
#ifdef KOBROWSE_SETTINGS_TEST
    friend class SettingsUiTest;
#endif
public:
    // parent — главное окно Nickel: менеджер лежит поверх его содержимого, а системные
    // диалоги Nickel (USB, питание) — отдельные окна и остаются сверху
    explicit KobrowseWindow(QWidget *parent)
        : QWidget(parent),
          m_root(u8(KOBROWSE_ROOT)), m_trash(u8(KOBROWSE_TRASH)), m_path(m_root), m_showHidden(SHOW_HIDDEN),
          m_nativeBrightness(this),
          m_openHideImages(HIDE_KOBO_IMAGES), m_openHideText(HIDE_KOBO_TEXT), m_openHideDotfiles(HIDE_KOBO_DOTFILES)
    {
        m_nativeBrightness.setLogger(isGeneralLoggingEnabled()
            ? std::function<void(const QString &)>([](const QString &message) { klog(message); })
            : std::function<void(const QString &)>());
        m_brightnessBackend = &m_nativeBrightness;
        m_path = readHomeFolder(m_root, u8(KOBROWSE_HOME));
        setAttribute(Qt::WA_DeleteOnClose);     // при закрытии окно удаляется из памяти
        setAttribute(Qt::WA_AcceptTouchEvents); // Nickel шлёт касания как QTouchEvent, не как мышь
        setAutoFillBackground(true);            // непрозрачный фон поверх Nickel
        setStyleSheet(u8("QWidget{background:white;color:black;}"
                         "QPushButton{border:none;background:transparent;padding:0;}"
                         "QTreeWidget{border:none;}"
                         ));

        QFont fBtn = sansFont(); fBtn.setPixelSize(FONT_BTN); // подписи кнопок — рубленым
        QFont fList = LIST_FONT.isEmpty() ? font() : QFont(LIST_FONT); // гарнитура и кегль из kobrowse.json
        fList.setPixelSize(LIST_PX);
        QFont fMsg = avenirFont();  fMsg.setPixelSize(FONT_MSG);
        m_bold = fList;       m_bold.setBold(true);

        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(GAP, qMax(4, qRound(8 * SCREEN_DPI / 300.0)), GAP, GAP);
        lay->setSpacing(qMax(4, GAP / 2));

        m_deviceStatus = new DeviceStatusBar(this, u8("/sys/class/power_supply"), m_root);
        m_deviceStatus->setScreenshotProvider([]() { return g_redirectScreenshots.load(); });
        QFont statusFont = avenirFont();
        statusFont.setPixelSize(qMax(12, qRound(26 * SCREEN_DPI / 300.0)));
        m_deviceStatus->setStatusFont(statusFont);
        m_deviceStatus->setScale(SCREEN_DPI / 300.0);
        lay->addWidget(m_deviceStatus);

        m_toolbar = new QWidget(this);
        QHBoxLayout *toolbar = new QHBoxLayout(m_toolbar);
        toolbar->setContentsMargins(0, 0, GAP, 0); toolbar->setSpacing(qMax(6, qRound(GAP * 2.25)));
        ChromeButton *back = new ChromeButton(I_BACK, u8("Закрыть Kobrowse"), m_toolbar);
        QFont toolbarFont = avenirFont();
        toolbarFont.setPixelSize(qMax(18, qRound(8 * SCREEN_DPI / 72.0)));
        QFont exitFont = georgiaFont();
        exitFont.setPixelSize(toolbarFont.pixelSize());
        back->setObjectName(u8("exitKobrowse")); back->setFont(exitFont); back->setIconScale(1.5);
        back->setMinimumHeight(qMax(48, qRound(72 * SCREEN_DPI / 300.0)));
        back->setFixedWidth(QFontMetrics(exitFont).width(u8("Закрыть Kobrowse")) + qRound(ICON_PX * 1.5) + 36);
        toolbar->addWidget(back); toolbar->addStretch(1);
        ChromeButton *find = new ChromeButton(I_SEARCH, QString(), m_toolbar);
        ChromeButton *settings = new ChromeButton(I_GEAR, QString(), m_toolbar);
        find->setLargePlainIcon(true); settings->setLargePlainIcon(true);
        find->setAccessibleName(u8("Поиск")); settings->setAccessibleName(u8("Настройки"));
        const int chromeHeight = qMax(48, qRound(72 * SCREEN_DPI / 300.0));
        find->setFixedSize(chromeHeight, chromeHeight); settings->setFixedSize(chromeHeight, chromeHeight);
        ChromeButton *home = new ChromeButton(I_HOME, QString(), m_toolbar);
        home->setLargePlainIcon(true); home->setAccessibleName(u8("Домашняя папка")); home->setFixedSize(chromeHeight, chromeHeight);
        toolbar->addWidget(home);
        connect(home, &QPushButton::clicked, [this]() {
            m_pendingRescanBook.clear(); m_menuRequested = false; m_actions->hide(); m_info->hide();
            m_marked.clear(); m_selectionOrder.clear();
            m_path = readHomeFolder(m_root, u8(KOBROWSE_HOME)); load();
        });
        m_trashButton = new ChromeButton(I_TRASH, QString(), m_toolbar);
        m_trashButton->setLargePlainIcon(true); m_trashButton->setIconScale(1.18); m_trashButton->setAccessibleName(u8("Открыть корзину")); m_trashButton->setFixedSize(chromeHeight, chromeHeight);
        m_trashButton->setVisible(TRASH_ENABLED); toolbar->addWidget(m_trashButton);
        connect(m_trashButton, &QPushButton::clicked, [this]() {
            if (m_restoreFolderPicker) { cancelRestoreFolderSelection(); return; }
            if (pathWithin(m_path, m_trash)) { m_path = m_trash; goUp(); } else openTrash();
        });
        m_emptyTrashButton = new ChromeButton(I_TRASH, u8("Очистить корзину"), m_toolbar, true);
        m_emptyTrashButton->setObjectName(u8("emptyTrash"));
        m_emptyTrashButton->setFont(toolbarFont); m_emptyTrashButton->setIconScale(1.5);
        m_emptyTrashButton->setMinimumHeight(chromeHeight);
        m_emptyTrashButton->setFixedWidth(QFontMetrics(toolbarFont).width(u8("Очистить корзину")) + qRound(ICON_PX * 1.5) + 36);
        m_emptyTrashButton->hide(); toolbar->insertWidget(toolbar->indexOf(home), m_emptyTrashButton);
        connect(m_emptyTrashButton, &QPushButton::clicked, [this]() { requestDeletion(2); });
        toolbar->addWidget(find); toolbar->addWidget(settings);
        connect(back, &QPushButton::clicked, [this]() { requestCloseBrowser(); });
        connect(find, &QPushButton::clicked, [this]() {
            if (m_restoreFolderPicker) cancelRestoreFolderSelection();
            ksearch_open();
        });
        connect(settings, &QPushButton::clicked, [this]() {
            if (m_restoreFolderPicker) cancelRestoreFolderSelection();
            showSettings(true);
        });
        lay->addWidget(m_toolbar);

        // Текущий путь остаётся видимым при прокрутке списка.
        m_pathHeader = new QWidget(this);
        QVBoxLayout *pathAndHeader = new QVBoxLayout(m_pathHeader);
        pathAndHeader->setContentsMargins(0, 0, 0, 0); pathAndHeader->setSpacing(0);
        m_pathLabel = new BrowserPathLabel(m_pathHeader);
        QFont pathFont = statusFont;
        const QString pathFamily = defaultListFont();
        if (!pathFamily.isEmpty()) pathFont.setFamily(pathFamily);
        pathFont.setPixelSize(qMax(12, qRound(FONT_MSG * 1.4) - ptToPx(1) - ptToPx(0.5)));
        m_pathLabel->setFont(pathFont);
        m_pathLabel->setWordWrap(false);
        m_pathLabel->setTextFormat(Qt::PlainText);
        m_pathLabel->setStyleSheet(u8("border:1px solid black;padding:5px 6px;"));
        pathAndHeader->addWidget(m_pathLabel);

        // Fully tappable labelled columns, with the active direction on the left.
        m_columnHeader = new BrowserColumnHeader(m_pathHeader, fList);
        for (int n = 0; n < 3; ++n) {
            QPushButton *button = new QPushButton(m_columnHeader);
            const char *names[] = { "Сортировать по имени", "Сортировать по дате", "Сортировать по размеру" };
            button->setAccessibleName(u8(names[n]));
            QFont headerFont = statusFont; headerFont.setPixelSize(qRound(qMax(10, statusFont.pixelSize() * 3 / 4) * 1.5));
            button->setObjectName(u8("sortColumn_%1").arg(n)); button->setFont(headerFont);
            button->setFocusPolicy(Qt::NoFocus); button->setAutoDefault(false);
            button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            button->setMinimumHeight(qMax(48, QFontMetrics(statusFont).lineSpacing() + 12));
            const int inset = qMax(6, qRound(8 * SCREEN_DPI / 300.0));
            // Заголовок встаёт над значениями своей колонки: «Дата» слева, как и
            // даты, «Размер» справа, как числа; отступ тот же, что в ячейке.
            const int leftInset = n == 1 ? COLUMN_TEXT_INSET : inset;
            const int rightInset = n == 2 ? COLUMN_TEXT_INSET : inset;
            const char *align = n == 2 ? "text-align:right;" : "text-align:left;";
            button->setStyleSheet(u8("QPushButton{border:none;background:white;color:black;%1padding-left:%2px;padding-right:%3px;} QPushButton:pressed{background:black;color:white;}")
                                  .arg(QLatin1String(align)).arg(leftInset).arg(rightInset));
            m_sortButtons << button; m_columnHeader->addColumn(button);
            connect(button, &QPushButton::clicked, [this, n]() { setSort(static_cast<BrowserSort>(n)); });
        }
        updateSortHeader(); pathAndHeader->addWidget(m_columnHeader);
        lay->addWidget(m_pathHeader);

        // Список файлов и папок
        m_list = new QTreeWidget(this);
        preferPartialEink(this);
        preferPartialEink(m_list);
        preferPartialEink(m_list->viewport());
        m_list->setFont(fList);
        m_list->setColumnCount(1);
        m_list->setHeaderHidden(true);
        m_list->setRootIsDecorated(false);
        m_list->setIndentation(0);
        m_list->setUniformRowHeights(false);   // высота строки по содержимому
        m_fileDelegate = new RowDelegate(m_list, fList);
        m_list->setItemDelegate(m_fileDelegate);
        m_list->setSelectionMode(QAbstractItemView::NoSelection);
        m_list->setFocusPolicy(Qt::NoFocus);
        // Полосы прокрутки скрыты: на e-ink листаем страницами кнопками
        m_list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel); // для перетаскивания пальцем
        lay->addWidget(m_list, 1);

        // Сведения о файле: скрыто, показывается кнопкой «Сведения»
        m_info = new QLabel(this);
        m_info->setFont(fMsg);
        m_info->setWordWrap(true);
        m_info->setStyleSheet(u8("border:2px solid black;padding:10px;"));
        m_info->setTextFormat(Qt::PlainText);
        m_info->hide();
        lay->addWidget(m_info);

        // Long operation reports grow upwards and remain scrollable on e-ink.
        m_operationInfo = new QTextEdit(this);
        m_operationInfo->setObjectName(u8("operationInfo"));
        m_operationInfo->setFont(fMsg); m_operationInfo->setReadOnly(true);
        m_operationInfo->setTextInteractionFlags(Qt::NoTextInteraction);
        m_operationInfo->setFocusPolicy(Qt::NoFocus);
        m_operationInfo->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_operationInfo->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        m_operationInfo->setStyleSheet(u8("QTextEdit#operationInfo{border:2px solid black;padding:10px;background:white;color:black;}"));
        m_operationInfo->hide(); lay->addWidget(m_operationInfo);

        // Экран «Настройки» (kobrowse.json): скрыт по умолчанию; на время показа прячутся список и панели.
        QFont settingsText = avenirFont();
        settingsText.setStyleHint(QFont::SansSerif);
        settingsText.setPixelSize(FONT_MSG + ptToPx(2));
        QFont settingsButton = settingsText; settingsButton.setPixelSize(FONT_BTN + ptToPx(2));
        buildSettings(settingsText, settingsButton);
        lay->addWidget(m_settings, 1);


        // Диагностика настроек: геометрия строк через 0,4 с после показа
        m_setGeom.setSingleShot(true);
        m_setGeom.setInterval(400);
        connect(&m_setGeom, &QTimer::timeout, this, [this]() { logSettingsGeometry(); });

        m_ensure.setSingleShot(true);
        m_ensure.setInterval(50);
        connect(&m_ensure, &QTimer::timeout, this, [this]() {
            for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
                QTreeWidgetItem *it = m_list->topLevelItem(i);
                if (it->data(0, ROLE_PATH).toString() == m_lastMarked) {
                    for (int page = 0; page + 1 < int(m_pageStarts.size()); ++page)
                        if (i >= m_pageStarts[page] && i < m_pageStarts[page + 1]) {
                            if (m_pageIndex != page) { m_pageIndex = page; applyPage(); }
                            break;
                        }
                    break;
                }
            }
        });

        // Контекстное меню — список операций поверх файлов, без панели кнопок.
        m_actions = new QTreeWidget(this);
        m_actions->setColumnCount(1);
        m_actions->setHeaderHidden(true);
        m_actions->setRootIsDecorated(false);
        m_actions->setIndentation(0);
        QFont actionFont = fList; actionFont.setPixelSize(ptToPx(12));
        m_actions->setFont(actionFont);
        m_actions->setFocusPolicy(Qt::NoFocus);
        m_actions->setSelectionMode(QAbstractItemView::NoSelection);
        m_actions->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_actions->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_actions->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        m_actions->setStyleSheet(u8("QTreeWidget{background:white;color:black;border:2px solid black;}"
                                   "QTreeWidget::item{padding-left:12px;padding-right:12px;}"));
        m_actions->setItemDelegate(new ActionMenuDelegate(m_actions));
        m_actions->hide();
        m_pickerShade = new QWidget(this);
        m_pickerShade->setObjectName(u8("pickerShade"));
        m_pickerShade->setAttribute(Qt::WA_NoSystemBackground);
        preferPartialEink(m_pickerShade);
        m_pickerShade->hide();
        connect(m_actions, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it, int) {
            if (it && (it->flags() & Qt::ItemIsEnabled)) runMenuAction(it->data(0, Qt::UserRole).toInt());
        });

        // Подтверждение операций — карточка в стиле окна копирования (m_workCard / m_workCancel):
        // слева — «Отмена» (confirmNo), справа — подтверждение действия (confirmYes).
        const ConfirmationCardUi confirmUi = buildConfirmationCard(this, settingsText, settingsButton);
        m_confirm = confirmUi.card;
        preferPartialEink(m_confirm);
        m_confirmText = confirmUi.text;
        m_confirmNo = confirmUi.noButton;
        m_confirmYes = confirmUi.yesButton;
        connect(m_confirmYes, &QPushButton::clicked, [this]() { confirmDeletion(); });
        connect(m_confirmNo, &QPushButton::clicked, [this]() {
            const int pending = m_pendingDelete;
            if (pending == 1) clearSelection();
            m_confirm->hide(); m_pickerShade->hide();
            m_pendingDelete = 0; m_confirmSetting = -1;
            m_pendingZip.clear(); m_pendingTextFile.clear(); m_pendingBookConfirmation.clear();
            if (pending == 11) {
                m_booksModified = false;
                m_openHideImages = HIDE_KOBO_IMAGES;
                m_openHideText = HIDE_KOBO_TEXT;
                m_openHideDotfiles = HIDE_KOBO_DOTFILES;
                close();
            }
        });

        m_workOverlay = new QWidget(this); m_workOverlay->setObjectName(u8("workOverlay"));
        m_workOverlay->setStyleSheet(u8("QWidget#workOverlay{background-color:rgba(0,0,0,50);}"));
        QVBoxLayout *workLayout = new QVBoxLayout(m_workOverlay);
        workLayout->setContentsMargins(GAP * 2, GAP * 2, GAP * 2, GAP * 2);
        m_workCard = new QWidget(m_workOverlay);
        m_workCard->setObjectName(u8("workCard"));
        m_workCard->setMinimumWidth(qRound(380 * SCREEN_DPI / 300.0));
        m_workCard->setStyleSheet(u8("QWidget#workCard{background:white;border:2px solid black;}"));
        QVBoxLayout *cardLayout = new QVBoxLayout(m_workCard);
        const int cardPadH = qMax(20, qRound(32 * SCREEN_DPI / 300.0));
        const int cardPadV = qMax(18, qRound(26 * SCREEN_DPI / 300.0));
        cardLayout->setContentsMargins(cardPadH, cardPadV, cardPadH, cardPadV);
        cardLayout->setSpacing(qMax(14, qRound(20 * SCREEN_DPI / 300.0)));
        m_workText = new QLabel(m_workCard);
        QFont workInfoFont = fMsg; workInfoFont.setItalic(true);
        m_workText->setFont(workInfoFont);
        m_workText->setAlignment(Qt::AlignCenter); m_workText->setWordWrap(true);
        m_workText->setStyleSheet(u8("border:none;background:transparent;padding:0;"));
        // Кнопка отмены видна сразу, без задержки, и контрастно отделена от
        // курсивного текста состояния внутри общей карточки.
        m_workCancel = new QPushButton(u8("Отменить"), m_workCard);
        m_workCancel->setObjectName(u8("workCancel"));
        m_workCancel->setAccessibleName(u8("Отменить операцию"));
        QFont cancelBtnFont = settingsButton; cancelBtnFont.setBold(true);
        m_workCancel->setFont(cancelBtnFont);
        m_workCancel->setMinimumSize(qRound(BTN_HEIGHT * 2.4), qRound(BTN_HEIGHT * 1.15));
        m_workCancel->setStyleSheet(u8(
            "QPushButton#workCancel{background:black;color:white;border:2px solid black;border-radius:6px;padding:10px 28px;}"
            "QPushButton#workCancel:pressed{background:white;color:black;}"
            "QPushButton#workCancel:disabled{background:#eeeeee;color:#444444;border:2px solid #666666;}"));
        m_workCancel->hide();
        connect(m_workCancel, &QPushButton::clicked, [this]() { requestPasteCancel(); });
        cardLayout->addWidget(m_workText);
        cardLayout->addWidget(m_workCancel, 0, Qt::AlignHCenter);
        workLayout->addStretch(1);
        workLayout->addWidget(m_workCard, 0, Qt::AlignHCenter);
        workLayout->addStretch(1);
        m_workOverlay->hide();
        m_workTimer.setSingleShot(true);
        connect(&m_workTimer, &QTimer::timeout, this, [this]() {
            // Recheck immediately before starting the still-pending synchronous
            // operation. A signal or the 700ms fallback may not have run yet.
            const SleepViewState state = workLifecycleState();
            if (state.available && state.usb) { close(); return; }
            if (property("kobrowseSleepHidden").toBool()) return; // restore callback re-arms it
            if (state.available && (state.sleeping || state.sleepView || state.pin)) {
                m_workTimer.start(250); return;
            }
            const std::function<void()> operation = m_work; m_work = std::function<void()>();
            if (operation) operation();
            load();
            m_busy = false; m_workOverlay->hide();
            if (!m_operationDetail.isEmpty()) {
                showOperationDetail(m_operationDetail);
                m_operationDetail.clear();
            }
        });

        m_holdTimer.setSingleShot(true);
        m_holdTimer.setInterval(LONG_TAP_MS);
        connect(&m_holdTimer, &QTimer::timeout, this, [this]() {
            if (m_moved || m_twoFinger) return;
            if (m_holdBlank) {
                m_holdFired = true; m_menuRequested = true; updateActions(); return;
            }
            if (m_holdPath.isEmpty()) return;
            if (m_restoreFolderPicker) {
                m_holdFired = true; m_menuRequested = true; updateActions(); return;
            }
            for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
                QTreeWidgetItem *it = m_list->topLevelItem(i);
                if (it->data(0, ROLE_PATH).toString() == m_holdPath) {
                    m_holdFired = true;
                    m_menuRequested = true;
                    toggleMark(it);
                    break;
                }
            }
        });

        // Нижняя строка: постраничная навигация и счётчик всей папки.
        m_footerLine = new QFrame(this); m_footerLine->setFrameShape(QFrame::NoFrame);
        m_footerLine->setFixedHeight(qMax(1, qRound(1.5 * SCREEN_DPI / 300.0)));
        m_footerLine->setStyleSheet(u8("background:black;border:none;")); lay->addWidget(m_footerLine);
        m_nav = new QWidget(this);
        QHBoxLayout *footer = new QHBoxLayout(m_nav);
        footer->setContentsMargins(GAP, 0, 0, 0); footer->setSpacing(qMax(6, qRound(GAP * 2.25)));
        m_prev = new ChromeButton(I_CHEV_UP, QString(), m_nav);
        m_next = new ChromeButton(I_CHEV_DOWN, QString(), m_nav);
        m_prev->setAccessibleName(u8("Предыдущая страница"));
        m_next->setAccessibleName(u8("Следующая страница"));
        QFont footerFont = statusFont; footerFont.setPixelSize(FONT_MSG);
        const int footerHeight = qMax(chromeHeight, QFontMetrics(footerFont).lineSpacing() * 2);
        m_prev->setFixedSize(chromeHeight, chromeHeight); m_next->setFixedSize(chromeHeight, chromeHeight);
        m_prev->setLargePlainIcon(true); m_next->setLargePlainIcon(true);
        m_pageLabel = new QPushButton(m_nav);
        m_pageLabel->setFocusPolicy(Qt::NoFocus);
        m_pageLabel->setFixedHeight(chromeHeight);
        m_pageLabel->setAttribute(Qt::WA_AcceptTouchEvents);
        m_pageLabel->setStyleSheet(u8("QPushButton{border:0;background:white;color:black;padding:0;}"));
        connect(m_pageLabel, &QPushButton::clicked, this, [this]() { openPageJump(); });
        m_pageLabel->setFont(footerFont);
        footer->addWidget(m_prev, 0, Qt::AlignVCenter);
        footer->addWidget(m_pageLabel);
        footer->addWidget(m_next, 0, Qt::AlignVCenter);
        m_footerNotice = new FooterNotice(m_nav); m_footerNotice->setFont(fMsg);
        m_footerNotice->setFixedHeight(footerHeight);
        footer->addWidget(m_footerNotice, 1);
        m_countLabel = new FooterCountsButton(m_nav); m_countLabel->setCounterFont(footerFont);
        m_countLabel->setMinimumHeight(footerHeight);
        m_countLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        m_nav->setMinimumHeight(footerHeight);
        m_countLabel->setAccessibleName(u8("Сведения"));
        connect(m_countLabel, &QPushButton::clicked, [this]() { showInfo(); });
        footer->addWidget(m_countLabel);
        lay->addWidget(m_nav);
        connect(m_prev, &QPushButton::clicked, [this]() { turnPage(-1); });
        connect(m_next, &QPushButton::clicked, [this]() { turnPage(1); });
        m_pageTimer.setSingleShot(true);
        connect(&m_pageTimer, &QTimer::timeout, this, [this]() { recalculatePages(); });

        load();

        // Касания внутри окна перехватываем на уровне приложения (см. eventFilter)
        qApp->installEventFilter(this);
    }

    ~KobrowseWindow() {
        klog(u8("window closed"));
        releasePaste();
        releaseZip();
        releaseZipExtract();
        cancelBrightness(); qApp->removeEventFilter(this);
    }
    void resumeDeferredWork() { if (m_busy && m_work && !m_workTimer.isActive()) m_workTimer.start(600); }
    // Фоновые задачи работают в отдельном потоке. Закрытие просит остановить их
    // в безопасной точке; неполный элемент не публикуется, очистка временного
    // файла выполняется по возможности, а уже опубликованные элементы остаются.
    bool pasteRunning() const { return !m_paste.isNull(); }
    bool zipRunning() const { return !m_zip.isNull() || !m_zipExtract.isNull(); }
    // Сигнал о сне только запрашивает остановку. Он не ждёт поток и не
    // гарантирует, что физический сон начнётся уже после его завершения.
    bool stopWorkForSleep() {
        const bool stoppingZip = !m_zip.isNull() || !m_zipExtract.isNull();
        if (!m_paste && !m_zip && !m_zipExtract) return false;
        const bool accepted = requestPasteCancel();
        if (accepted)
            sleeplog(stoppingZip ? u8("sleep: zip stop requested") : u8("sleep: paste stop requested"));
        return accepted;
    }

    void revealSearchResult(const QString &path) {
        if (path.isEmpty() || !safeLocalPath(m_root, path)) return;
        if (m_settings && m_settings->isVisible()) showSettings(false);
        if (m_confirm && m_confirm->isVisible()) {
            m_confirm->hide();
            if (m_pickerShade) m_pickerShade->hide();
            m_pendingDelete = 0;
            m_confirmSetting = -1;
            m_pendingZip.clear();
            m_pendingTextFile.clear();
        }
        const QFileInfo fi(path);
        const QString targetDir = fi.isDir() ? QDir::cleanPath(path) : fi.absolutePath();
        if (!safeLocalPath(m_root, targetDir) || !QFileInfo(targetDir).isDir()) return;
        clearSelection();
        m_path = targetDir;
        load();
        if (!fi.isDir()) {
            m_lastMarked = QDir::cleanPath(path);
            ensureMarkedVisible();
        }
        show();
        raise();
        if (fi.isFile() && !fi.isSymLink()) {
            if (isTextFileName(path)) openTextFile(path, false);
            else if (isImageFileName(path)) openImageFile(path);
        }
    }

protected:
    // Отпустить окно без ожидания: поток дойдёт до безопасной точки, попробует
    // очистить незавершённую копию и освободится после QThread::finished.
    void releasePaste() {
        if (!m_paste) return;
        disconnect(m_paste, nullptr, this, nullptr);
        m_paste->requestCancel();
        // Если поток уже завершился, сигнал finished больше не придёт.
        if (m_paste->isFinished()) m_paste->deleteLater();
        else connect(m_paste, &QThread::finished, m_paste, &QObject::deleteLater, Qt::QueuedConnection);
        m_paste = nullptr;
    }
    void releaseZip() {
        if (!m_zip) return;
        disconnect(m_zip, nullptr, this, nullptr);
        m_zip->requestCancel();
        if (m_zip->isFinished()) m_zip->deleteLater();
        else connect(m_zip, &QThread::finished, m_zip, &QObject::deleteLater, Qt::QueuedConnection);
        m_zip = nullptr;
    }
    void releaseZipExtract() {
        if (!m_zipExtract) return;
        disconnect(m_zipExtract, nullptr, this, nullptr);
        m_zipExtract->requestCancel();
        if (m_zipExtract->isFinished()) m_zipExtract->deleteLater();
        else connect(m_zipExtract, &QThread::finished, m_zipExtract, &QObject::deleteLater, Qt::QueuedConnection);
        m_zipExtract = nullptr;
    }
    void closeEvent(QCloseEvent *event) override {
        m_allowKobo = false;
        m_ensure.stop(); m_setGeom.stop(); m_holdTimer.stop(); m_pageTimer.stop(); m_workTimer.stop();
        m_work = std::function<void()>(); m_busy = false;
        releasePaste();
        releaseZip();
        releaseZipExtract();
        qApp->removeEventFilter(this); cancelBrightness();
        browserClosed(this);
        QWidget::closeEvent(event);
    }
    // Касания обрабатываем сами: TouchBegin нужно принять, иначе TouchEnd не придёт.
    // Касание с дочернего виджета (кнопка, список) поднимается сюда. Таймер
    // отмечает строку при удержании; TouchEnd обрабатывает только короткое нажатие.
    bool event(QEvent *e) override {
        const QEvent::Type t = e->type();
        if (m_logLeft > 0 && t != QEvent::Paint && t != QEvent::UpdateRequest) {
            --m_logLeft;
            klog(u8("event %1").arg(int(t)));
        }
        if (handleTouch(e)) return true;
        return QWidget::event(e);
    }

    // Перехват касаний на уровне приложения: что бы ни случилось с виджетами внутри
    // (скрытие ряда кнопок, перестройка списка), касание внутри окна попадёт сюда.
    bool eventFilter(QObject *obj, QEvent *e) override {
        const QEvent::Type t = e->type();
        if (t == QEvent::ApplicationDeactivate) { setTouchButton(nullptr); cancelBrightness(); }
        if (t == QEvent::Paint && g_screenLoggingEnabled.load() && isVisible()
            && !g_search && !g_editor && !g_imageViewer) {
            traceSurfacePaint(obj, e, this, "browser");
            traceSurfacePaint(obj, e, m_list ? m_list->viewport() : nullptr, "browser-list");
            traceSurfacePaint(obj, e, m_settingsScroll ? m_settingsScroll->viewport() : nullptr, "settings-viewport");
            traceSurfacePaint(obj, e, m_confirm, "browser-confirmation");
            traceSurfacePaint(obj, e, m_workCard, "browser-progress");
            traceSurfacePaint(obj, e, m_operationInfo, "browser-operation-report");
        }
        if (m_list && obj == m_list->viewport() && t == QEvent::Resize) m_pageTimer.start(0);
        if (m_settingsScroll && obj == m_settingsScroll->viewport() && t == QEvent::Resize) updateResetGeometry();
        if (!(t == QEvent::TouchBegin || t == QEvent::TouchUpdate || t == QEvent::TouchEnd
              || t == QEvent::TouchCancel) || obj == this || !obj->isWidgetType())
            return false;
        if (!isVisible() || (g_search && g_search->isVisible())
            || (g_editor && g_editor->isVisible()) || (g_imageViewer && g_imageViewer->isVisible()))
            return false;
        QWidget *w = static_cast<QWidget *>(obj);
        if (isAncestorOf(w)) return handleTouch(e);          // дочерний виджет менеджера
        // Событие пришло окну Nickel (под нами), но палец внутри менеджера — забираем
        if (w == window() || w->isAncestorOf(this)) {
            const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
            if (!pts.isEmpty() && rect().contains(mapFromGlobal(pts.first().screenPos().toPoint())))
                return handleTouch(e);
        }
        return false;
    }

    // Единая обработка касаний. Координаты берём экранные (screenPos) и переводим в окно —
    // не зависят от того, какому виджету Qt доставил событие.
    bool handleTouch(QEvent *e) {
        const QEvent::Type t = e->type();
        const bool touchEvent = t == QEvent::TouchBegin || t == QEvent::TouchUpdate
                                || t == QEvent::TouchEnd || t == QEvent::TouchCancel;
        if (!touchEvent) return false;
        const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
        const QPoint p = pts.isEmpty() ? QPoint() : mapFromGlobal(pts.first().screenPos().toPoint());
        // Новое касание снимает прошлые сообщения: замены по таймеру нет.
        if (t == QEvent::TouchBegin) clearMessagesForTouch();
        // Во время работы касания не доходят до списка. Отдельно распознаём
        // только кнопку отмены: она нужна сразу, а не после задержки.
        if (m_busy) {
            if (t == QEvent::TouchBegin) {
                m_busyTouches = qMax(m_busyTouches, pts.size());
                m_cancelTouch = m_workCancel->isVisible() && m_workCancel->isEnabled()
                    && m_workCancel->rect().contains(m_workCancel->mapFrom(this, p));
                if (m_cancelTouch) { m_workCancel->setDown(true); m_workCancel->repaint(); }
            } else if (t == QEvent::TouchEnd || t == QEvent::TouchCancel) {
                m_busyTouches = 0;
                const bool pressed = m_cancelTouch;
                m_cancelTouch = false;
                if (m_workCancel->isDown()) { m_workCancel->setDown(false); m_workCancel->repaint(); }
                if (pressed && t == QEvent::TouchEnd && m_workCancel->isEnabled()
                    && m_workCancel->rect().contains(m_workCancel->mapFrom(this, p)))
                    requestPasteCancel();
            }
            e->accept(); return true;
        }
        // Пакет завершился, пока палец был на стекле. Экран работы остаётся до
        // поднятия последнего пальца, а завершающее касание не попадает в список.
        if (m_overlayHidePending) {
            // TouchEnd в Qt приходит, когда поднят последний палец.
            if (t == QEvent::TouchEnd || t == QEvent::TouchCancel) {
                m_busyTouches = 0; m_overlayHidePending = false; finishWorkUi();
            }
            e->accept(); return true;
        }
        switch (t) {
        case QEvent::TouchBegin:
            setTouchButton(nullptr);
            cancelBrightness();
            m_brightnessConsumed = false;
            // Include the margin between the viewport and the physical edge.
            // The vertical bounds keep toolbar and footer controls untouched.
            {
                const QRect listRect(m_list->viewport()->mapTo(this, QPoint(0, 0)), m_list->viewport()->size());
                m_brightnessGesture.begin(p, size(), pts.size() == 1
                    && (m_settings->isVisible() || (p.y() >= listRect.top() && p.y() <= listRect.bottom()))
                    && !m_actions->isVisible()
                    && !m_confirm->isVisible());
            }
            m_press.start();
            m_pressPos = p;
            m_buttonTouchCancelled = false;
            m_moved = false;
            m_twoFinger = false;
            m_holdFired = false;
            m_holdPath.clear(); m_holdBlank = false;
            m_swipeList = false;
            m_holdTimer.stop();
            m_menuTouch = m_actions->isVisible()
                && m_actions->viewport()->rect().contains(m_actions->viewport()->mapFrom(this, p));
            m_menuScrollStart = m_actions->verticalScrollBar()->value();
            m_settingsTouch = !m_confirm->isVisible() && m_settings->isVisible() && m_settingsScroll
                && m_settingsScroll->viewport()->rect().contains(m_settingsScroll->viewport()->mapFrom(this, p));
            m_operationInfoTouch = !m_confirm->isVisible() && m_operationInfo->isVisible()
                && m_operationInfo->rect().contains(m_operationInfo->mapFrom(this, p));
            if (m_operationInfoTouch) m_operationInfoScrollStart = m_operationInfo->verticalScrollBar()->value();
            m_activeSlider = nullptr;
            if (m_settingsTouch && !m_confirm->isVisible() && pts.size() == 1) {
                QWidget *hit = childAt(p);
                for (SettingSlider *slider : m_sliders) {
                    if (slider && slider->isVisible() && (hit == slider || slider->isAncestorOf(hit))) {
                        m_activeSlider = slider; slider->begin(slider->mapFrom(this, p).x()); break;
                    }
                }
            }
            if (m_settingsTouch) m_settingsScrollStart = m_settingsScroll->verticalScrollBar()->value();
            if (pts.size() == 1 && !m_activeSlider && !m_actions->isVisible()) {
                for (QWidget *hit = childAt(p); hit && hit != this; hit = hit->parentWidget()) {
                    QPushButton *button = qobject_cast<QPushButton *>(hit);
                    if (button) {
                        if (button->isEnabled() && (!m_confirm->isVisible() || m_confirm->isAncestorOf(button)))
                            setTouchButton(button);
                        break;
                    }
                }
            }
            if (pts.size() >= 2) {
                m_swipeList = !m_menuTouch && !m_settings->isVisible() && !m_confirm->isVisible()
                    && !m_actions->isVisible() && inList(p);
                m_twoFinger = true;
                m_twoStartY = (mapFromGlobal(pts.at(0).screenPos().toPoint()).y()
                               + mapFromGlobal(pts.at(1).screenPos().toPoint()).y()) / 2.0;
                m_twoCurrentY = m_twoStartY;
                m_scrollStart = m_list->verticalScrollBar()->value();
            }
            if (pts.size() == 1 && !m_menuTouch && !m_confirm->isVisible()
                && m_pendingRescanBook.isEmpty() && inList(p)) {
                m_swipeList = !m_actions->isVisible();
                QTreeWidgetItem *item = m_list->itemAt(m_list->viewport()->mapFrom(this, p));
                if (item && !item->data(0, ROLE_PARENT).toBool()) {
                    m_holdPath = item->data(0, ROLE_PATH).toString();
                    if (!m_holdPath.isEmpty()) m_holdTimer.start();
                } else {
                    m_holdBlank = true; m_holdTimer.start();
                }
            }
            break;
        case QEvent::TouchUpdate:
            if (m_touchButton && (pts.size() != 1 || (p - m_pressPos).manhattanLength() > SWIPE_PX
                || !m_touchButton->rect().contains(m_touchButton->mapFrom(this, p)))) {
                m_buttonTouchCancelled = true; setTouchButton(nullptr);
            }
            if (m_brightnessConsumed) {
                if (pts.size() != 1) cancelBrightness();
                else if (m_brightnessTracking) updateBrightness(p);
                break;
            }
            if (pts.size() != 1 || m_holdFired) m_brightnessGesture.cancel();
            else if (m_brightnessGesture.move(p)) {
                m_brightnessConsumed = true; m_moved = true;
                m_holdTimer.stop(); m_holdPath.clear(); m_swipeList = false;
                if (m_activeSlider) { m_activeSlider->cancel(); m_activeSlider = nullptr; }
                if (m_brightnessBackend->begin()) {
                    m_brightnessTracking = true; updateBrightness(p);
                } else {
                    m_brightnessGesture.cancel();
                    klog(u8("brightness unavailable: ") + m_brightnessBackend->errorDetail());
                    showMessage(u8("Яркость недоступна; подробности в журнале, если он включён"));
                }
                break;
            }
            if (m_activeSlider) {
                if (pts.size() != 1) { m_activeSlider->cancel(); m_activeSlider = nullptr; m_moved = true; }
                else m_activeSlider->move(m_activeSlider->mapFrom(this, p).x());
                break;
            }
            if (m_operationInfoTouch && !pts.isEmpty()) {
                if ((p - m_pressPos).manhattanLength() > SWIPE_PX || pts.size() != 1) m_moved = true;
                if (m_moved) m_operationInfo->verticalScrollBar()->setValue(m_operationInfoScrollStart - (p.y() - m_pressPos.y()));
                break;
            }
            if (m_settingsTouch && !pts.isEmpty()) {
                if ((p - m_pressPos).manhattanLength() > SWIPE_PX) m_moved = true;
                if (pts.size() >= 2) m_moved = true;
                if (m_moved) m_settingsScroll->verticalScrollBar()->setValue(m_settingsScrollStart - (p.y() - m_pressPos.y()));
                break;
            }
            if (m_menuTouch && !pts.isEmpty()) {
                if ((p - m_pressPos).manhattanLength() > SWIPE_PX) m_moved = true;
                if (m_moved) m_actions->verticalScrollBar()->setValue(m_menuScrollStart - (p.y() - m_pressPos.y()));
                if (pts.size() >= 2) m_moved = true;
                break;
            }
            if (pts.size() >= 2) {
                m_holdTimer.stop(); m_holdPath.clear();
                // Два пальца — перетаскивание списка (по среднему положению пальцев)
                const qreal y = (mapFromGlobal(pts.at(0).screenPos().toPoint()).y()
                                 + mapFromGlobal(pts.at(1).screenPos().toPoint()).y()) / 2.0;
                if (!m_twoFinger) {
                    m_twoFinger = true;
                    m_twoStartY = y; m_twoCurrentY = y;
                    m_scrollStart = m_list->verticalScrollBar()->value();
                } else if (inList(m_pressPos)) {
                    m_twoCurrentY = y;
                }
            } else if (!pts.isEmpty() && (p - m_pressPos).manhattanLength() > SWIPE_PX) {
                m_moved = true;   // один палец сдвинулся — это не нажатие
                m_holdTimer.stop(); m_holdPath.clear();
            }
            break;
        case QEvent::TouchEnd: {
            if (m_touchButton && (pts.size() != 1 || !m_touchButton->rect().contains(m_touchButton->mapFrom(this, p))))
                m_buttonTouchCancelled = true;
            setTouchButton(nullptr);
            if (m_brightnessConsumed) {
                if (m_brightnessTracking && !pts.isEmpty()) updateBrightness(p);
                if (m_brightnessTracking) {
                    const bool saved = m_brightnessBackend->finish(true);
                    klog(saved ? u8("brightness gesture completed") : u8("brightness gesture finish failed"));
                    if (!saved) showMessage(u8("Не удалось завершить изменение яркости"));
                    m_brightnessTracking = false;
                    if (saved && m_lastBrightness >= 0) {
                        m_deviceStatus->showBrightness(m_lastBrightness);
                        m_deviceStatus->hideBrightnessSoon();
                    }
                }
                m_brightnessGesture.cancel(); m_brightnessConsumed = false;
                m_holdTimer.stop(); m_holdPath.clear(); m_twoFinger = false;
                break;
            }
            m_brightnessGesture.cancel();
            if (m_activeSlider) {
                if (!pts.isEmpty()) m_activeSlider->move(m_activeSlider->mapFrom(this, p).x());
                m_activeSlider->finish(); m_activeSlider = nullptr;
                break;
            }
            m_holdTimer.stop(); m_holdPath.clear();
            if (m_operationInfoTouch) {
                if (!m_moved && !m_twoFinger && !pts.isEmpty()) { m_operationInfo->hide(); m_pageTimer.start(0); }
                m_operationInfoTouch = false; m_twoFinger = false; break;
            }
            if (m_twoFinger && m_swipeList) {
                const int direction = pageSwipeDirection(0, int(m_twoCurrentY - m_twoStartY), SWIPE_PX);
                if (direction) turnPage(direction, true);
            }
            if (!pts.isEmpty() && !m_twoFinger && m_moved && !m_holdFired && m_swipeList) {
                const QPoint delta = p - m_pressPos;
                const int direction = pageSwipeDirection(delta.x(), delta.y(), SWIPE_PX);
                if (direction) turnPage(direction, true);
            } else if (!pts.isEmpty() && !m_twoFinger && !m_moved && !m_holdFired && !m_buttonTouchCancelled) tapAt(p, false);
            m_twoFinger = false;
            break;
        }
        default:              // TouchCancel
            setTouchButton(nullptr);
            cancelBrightness(); m_brightnessConsumed = false;
            if (m_activeSlider) { m_activeSlider->cancel(); m_activeSlider = nullptr; }
            m_holdTimer.stop(); m_holdPath.clear();
            m_operationInfoTouch = false; m_twoFinger = false;
            break;
        }
        e->accept();
        return true;
    }


    // Ширина окна изменилась — пересчитать высоты строк (перенос имён)
    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        if (m_list) m_list->doItemsLayout();
        if (m_workOverlay) m_workOverlay->setGeometry(rect());
        placeActionMenu();
        if (m_confirm && m_confirm->isVisible()) { m_pickerShade->setGeometry(rect()); placeConfirmation(); }
        m_pageTimer.start(0);
    }
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        m_pageTimer.start(0);
    }
    void hideEvent(QHideEvent *e) override {
        setTouchButton(nullptr);
        cancelBrightness();
        QWidget::hideEvent(e);
    }

private:
    void setTouchButton(QPushButton *button) {
        if (m_touchButton == button) return;
        if (m_touchButton) {
            QPushButton *old = m_touchButton.data();
            old->setDown(false); old->update();
            for (QWidget *child : old->findChildren<QWidget *>()) child->update();
            if (old->property("settingsChoice").toBool())
                for (QLabel *label : old->findChildren<QLabel *>())
                    label->setStyleSheet(u8("background:transparent;color:black;"));
        }
        m_touchButton = button;
        if (button) {
            button->setDown(true); button->update();
            for (QWidget *child : button->findChildren<QWidget *>()) child->update();
            if (button->property("settingsChoice").toBool())
                for (QLabel *label : button->findChildren<QLabel *>())
                    label->setStyleSheet(u8("background:transparent;color:white;"));
        }
    }
    void cancelBrightness() {
        if (m_brightnessTracking) {
            const bool restored = m_brightnessBackend->finish(false);
            m_brightnessTracking = false;
            klog(restored ? u8("brightness gesture cancelled") : u8("brightness: could not restore cancelled gesture"));
        }
        m_brightnessGesture.cancel();
        m_lastBrightness = -1;
        if (m_deviceStatus) m_deviceStatus->clearBrightness();
    }
    void updateBrightness(const QPoint &point) {
        const int desired = qBound(0, m_brightnessBackend->startLevel() + m_brightnessGesture.change(point), 100);
        const int actual = m_brightnessBackend->setLevel(desired);
        if (actual < 0) {
            cancelBrightness();
            showMessage(u8("Не удалось изменить яркость"));
            return;
        }
        m_lastBrightness = actual;
    }
    bool inList(const QPoint &p) const {
        QWidget *w = childAt(p);
        return w && (w == m_list->viewport() || m_list->viewport()->isAncestorOf(w));
    }

    void placeConfirmation() {
        placeConfirmationCard(this, m_confirm, m_pendingDelete == 12);
    }
    void showConfirmation(const QString &text = QString(),
                          const QString &yesText = u8("Да"),
                          const QString &noText = u8("Отмена")) {
        if (m_pagePad) m_pagePad->setVisible(m_pendingDelete == 12);
        if (!text.isEmpty()) m_confirmText->setText(text);
        if (m_confirmYes) {
            m_confirmYes->setText(yesText);
            if (m_pendingDelete != 12) m_confirmYes->setEnabled(true);
        }
        if (m_confirmNo) m_confirmNo->setText(noText);
        placeConfirmation(); m_pickerShade->setGeometry(rect()); m_pickerShade->show(); m_pickerShade->raise();
        m_confirm->show(); m_confirm->raise();
    }
    void updatePageJump() {
        updatePageKeypad(m_confirmText, m_confirmYes, m_pageInput, int(m_pageStarts.size()) - 1);
    }
    void openPageJump() {
        if (m_pageStarts.size() <= 2 || m_confirm->isVisible()) return;
        if (!m_pagePad)
            m_pagePad = buildPageKeypad(m_confirm, m_confirmYes->font(), m_pageInput, [this]() { updatePageJump(); },
                                        [this]() { return int(m_pageStarts.size()) - 1; });
        m_pageInput.clear();
        m_pendingDelete = 12;
        screenTrace("action", "browser", "open-page-keypad");
        updatePageJump();
        showConfirmation(QString(), KobrowseUi::pageGo());
    }

    bool indexFilterSettingsModified() const {
        return m_openHideImages != HIDE_KOBO_IMAGES
            || m_openHideText != HIDE_KOBO_TEXT
            || m_openHideDotfiles != HIDE_KOBO_DOTFILES;
    }
    void requestCloseBrowser() {
        const bool indexChanged = indexFilterSettingsModified();
        if ((m_booksModified || indexChanged) && !m_busy && !m_paste && !m_zip && !m_zipExtract) {
            m_pendingDelete = 11;
            const QString prompt = (indexChanged && !m_booksModified)
                ? u8("Правила индексации библиотеки изменены.\nОбновить библиотеку устройства?")
                : u8("Файлы книг были изменены.\nОбновить библиотеку устройства?");
            showConfirmation(prompt, u8("Обновить"), u8("Отмена"));
            return;
        }
        close();
    }

    // Показать отмеченную строку после того, как раскладка обновится
    // (ряд действий и сведения сжимают список и могли её закрыть)
    void ensureMarkedVisible() { m_ensure.start(); }

    // Касание в точке p (координаты окна)
    void tapAt(const QPoint &p, bool longTap) {
        if (m_actions->isVisible()) {
            const QPoint menuPoint = m_actions->viewport()->mapFrom(this, p);
            if (m_actions->viewport()->rect().contains(menuPoint)) {
                QTreeWidgetItem *item = m_actions->itemAt(menuPoint);
                if (item && (item->flags() & Qt::ItemIsEnabled)) runMenuAction(item->data(0, Qt::UserRole).toInt());
                return;
            }
            if (!m_pendingRescanBook.isEmpty() || !m_pendingOpenAsText.isEmpty()) {
                runMenuAction(ActClose);
                return;
            }
            const QPoint listPoint = m_list->viewport()->mapFrom(this, p);
            if ((m_list->isVisible() && m_list->viewport()->rect().contains(listPoint) && !m_list->itemAt(listPoint))
                || (m_nav->isVisible() && emptyFooterTap(m_nav, m_nav->mapFrom(this, p)))) {
                runMenuAction(ActClose);
                return;
            }
        }
        if (m_confirm->isVisible()) {
            QWidget *target = childAt(p);
            for (QWidget *cur = target; cur && cur != this; cur = cur->parentWidget()) {
                if (QPushButton *button = qobject_cast<QPushButton *>(cur)) {
                    if (m_confirm->isAncestorOf(button)) button->click();
                    return;
                }
            }
            return;
        }
        // Список проверяем по геометрии, не через childAt (надёжнее)
        const QPoint vp = m_list->viewport()->mapFrom(this, p);
        if (m_list->isVisible() && m_list->viewport()->rect().contains(vp)) {
            QTreeWidgetItem *it = m_list->itemAt(vp);
            if (m_tapLog > 0) {
                --m_tapLog;
                klog(u8("tap list %1,%2 item=%3 long=%4")
                         .arg(vp.x()).arg(vp.y()).arg(it ? 1 : 0).arg(longTap));
            }
            if (m_restoreFolderPicker) {
                if (it && it->data(0, ROLE_PARENT).toBool()) goUp();
                else if (it && it->data(0, ROLE_DIR).toBool()) onItem(it);
                else if (it) showMessage(u8("В режиме выбора можно только открыть папку назначения"));
                return;
            }
            // Долгое нажатие — отметить; если уже что-то отмечено, короткое тоже отмечает
            if (longTap || !m_marked.isEmpty()) toggleMark(it);
            else onItem(it);
            return;
        }
        QWidget *w = childAt(p);
        if (m_tapLog > 0) {
            --m_tapLog;
            klog(u8("tap %1,%2 child=%3").arg(p.x()).arg(p.y())
                     .arg(w ? QString::fromLatin1(w->metaObject()->className()) : u8("-")));
        }
        for (QWidget *cur = w; cur && cur != this; cur = cur->parentWidget()) {
            if (QPushButton *b = qobject_cast<QPushButton *>(cur)) {
                const QVariant stepRow = b->property("set_row");
                if (stepRow.isValid()) {          // «−»/«+» на экране настроек
                    const int dir = b->property("set_dir").toInt();
                    klog(u8("settings tap row %1 dir %2 (en=%3 vis=%4)")
                             .arg(stepRow.toInt()).arg(dir)
                             .arg(b->isEnabled() ? 1 : 0).arg(b->isVisible() ? 1 : 0));
                    if (b->isEnabled() && b->isVisible()) stepSetting(stepRow.toInt(), dir);
                    return;
                }
                if (b->isEnabled() && b->isVisible()) b->click();
                return;
            }
            if (cur == m_list->viewport()) {
                QTreeWidgetItem *it = m_list->itemAt(m_list->viewport()->mapFrom(this, p));
                // Долгое нажатие — отметить; если уже что-то отмечено, короткое тоже отмечает
                if (longTap || !m_marked.isEmpty()) toggleMark(it);
                else onItem(it);
                return;
            }
        }
    }

    static void setButtonFace(QPushButton *b, Icon ic, const QString &text) {
        if (ButtonFace *f = b->findChild<ButtonFace *>()) f->setFace(ic, text);
    }

    void clearMessagesForTouch() {
        if (m_footerNotice && !m_footerNotice->text().isEmpty()) m_footerNotice->setMessage(QString());
        if (m_settingsNotice && m_settingsNotice->isVisible()) {
            m_settingsNotice->setMessage(QString()); m_settingsNotice->hide();
        }
    }
    void showMessage(const QString &text) {
        if (m_settings && m_settings->isVisible() && m_settingsNotice) {
            m_settingsNotice->setMessage(text); m_settingsNotice->show();
        } else if (m_footerNotice) {
            m_footerNotice->setMessage(text);   // держится до следующего касания
        }
    }

    // Служебные каталоги видимы, но изменения в них запрещены.
    bool isProtected(const QString &path) const { return protectedLocalPath(m_root, path, ALLOW_ADDS, m_allowKobo); }

    // Отметка строки: флаг для RowDelegate (он рисует инверсию)
    void setMarkedLook(QTreeWidgetItem *it, bool on) {
        if (it->data(0, ROLE_MARK).toBool() != on) it->setData(0, ROLE_MARK, on);
        if (on) m_lastMarked = it->data(0, ROLE_PATH).toString();
    }

    // Сведения об одном отмеченном файле/папке
    void showInfo() {
        if (m_operationInfo->isVisible()) { m_operationInfo->hide(); m_pageTimer.start(0); return; }
        if (m_info->isVisible()) { m_info->hide(); return; }
        if (m_marked.size() > 1) {
            m_info->setText(u8("Выбрано элементов: %1").arg(m_marked.size()));
            m_info->show(); return;
        }
        const QFileInfo fi(m_marked.isEmpty() ? m_path : *m_marked.begin());
        QString t = fi.fileName() + u8("\n\n");
        if (fi.isSymLink()) {
            t += u8("Символическая ссылка: ") + fi.symLinkTarget() + u8("\n");
        } else if (fi.isDir()) {
            int n = 0;
            {
                KobrowseDirBypassScope bypass;
                n = QDir(fi.absoluteFilePath()).entryList(
                    QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).size();
            }
            t += u8("Папка, элементов: %1\n").arg(n);
        } else {
            t += u8("Размер: %1 (%2 байт)\n").arg(humanSize(fi.size())).arg(fi.size());
        }
        if (fi.isDir() && !fi.isSymLink()) {
            const QDateTime created = fileBirthTime(fi.absoluteFilePath());
            t += u8("Создана: ") + (created.isValid() ? created.toString(u8("dd.MM.yyyy hh:mm")) : u8("недоступна")) + u8("\n");
        }
        const QDateTime modified = fi.lastModified();
        t += (fi.isDir() && !fi.isSymLink() ? u8("Изменена: ") : u8("Изменён: "))
            + (modified.isValid() ? modified.toString(u8("dd.MM.yyyy hh:mm")) : u8("недоступна")) + u8("\n");
        t += u8("Где: ") + fi.absolutePath();
        m_info->setText(t);
        m_info->show();
        ensureMarkedVisible();
    }

    bool canOpenPathAsText(const QString &path) const {
        if (path.isEmpty() || inTrashView() || pathWithin(path, m_trash) || trashSubtreePath(m_root, path))
            return false;
        if (!safeLocalPath(m_root, path) || !hasNoFileExtension(path) || isTextFileName(path))
            return false;
        const QFileInfo fi(path);
        return fi.isFile() && !fi.isSymLink();
    }

    void toggleMark(QTreeWidgetItem *it) {
        if (!it || it->data(0, ROLE_PARENT).toBool()) return;
        const QString path = it->data(0, ROLE_PATH).toString();
        if (path.isEmpty()) return;
        m_pendingOpenAsText.clear();
        if (readOnlyLocalEntry(m_root, m_trash, path, ALLOW_ADDS, m_allowKobo)) {
            if (m_menuRequested && m_marked.isEmpty() && canOpenPathAsText(path)) {
                m_pendingOpenAsText = path;
                updateActions();
                return;
            }
            if (m_marked.isEmpty()) m_menuRequested = false;
            showMessage(u8("Защищённые элементы доступны только для просмотра"));
            return;
        }
        const bool on = !m_marked.contains(path);
        if (on) { m_marked.insert(path); m_selectionOrder << path; }
        else { m_marked.remove(path); m_selectionOrder.removeAll(path); }
        if (m_marked.isEmpty()) m_menuRequested = false;
        setMarkedLook(it, on);
        updateActions();
        // The tapped item is already on this page; a delayed relayout here
        // would repaint the entire file list after the menu appears.
    }

    void clearSelection() {
        m_marked.clear(); m_selectionOrder.clear();
        m_pendingRescanBook.clear();
        m_pendingOpenAsText.clear();
        m_menuRequested = false;
        if (m_deviceStatus) m_deviceStatus->setSelectionCount(0);
        if (m_actions) m_actions->hide();
        if (m_info) m_info->hide();
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) setMarkedLook(m_list->topLevelItem(i), false);
    }

    enum MenuAction { ActCopy, ActCut, ActDelete, ActZip, ActHome, ActRename, ActPaste, ActClose,
                      ActMkdir, ActCreateText, ActOpenAsText, ActRestore, ActRestoreHere, ActCancelRestore, ActRescanOpen };

    void placeActionMenu() {
        if (!m_actions) return;
        const QFontMetrics fm(m_actions->font());
        int widthNeeded = 0, heightNeeded = 6;
        for (int i = 0; i < m_actions->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = m_actions->topLevelItem(i);
            const QString label = item->text(0);
            if (!label.isEmpty()) widthNeeded = qMax(widthNeeded, fm.width(label));
            heightNeeded += item->sizeHint(0).height();
        }
        if (widthNeeded <= 0) widthNeeded = fm.width(u8("Закрыть меню"));
        const int sidePad = qMax(36, qRound(40 * SCREEN_DPI / 300.0));
        const int w = qBound(1, widthNeeded + sidePad, qMax(1, width() - 2 * GAP));
        const int top = qBound(0, m_pathLabel->mapTo(this, QPoint(0, m_pathLabel->height())).y(), qMax(0, height() - GAP - 1));
        const int h = qMin(qMax(1, height() - GAP - top), heightNeeded);
        const QRect geometry(width() - GAP - w, top, w, qMax(1, h));
        if (m_actions->geometry() != geometry) m_actions->setGeometry(geometry);
    }
    bool inTrashView() const {
        return pathWithin(m_path, m_trash) || trashSubtreePath(m_root, m_path);
    }

    void updateActions() {
        m_deviceStatus->setSelectionCount(m_marked.size());
        m_info->hide(); m_operationInfo->hide();
        const bool show = m_menuRequested && !m_settings->isVisible() && !m_confirm->isVisible();
        if (!show) { if (m_actions->isVisible()) m_actions->hide(); return; }
        const int row = qMax(BTN_HEIGHT, QFontMetrics(m_actions->font()).height() + 24);
        const int separator = qMax(5, GAP / 2);
        QList<ActionMenuEntry> entries;
        const bool selected = !m_marked.isEmpty();
        const bool inTrash = inTrashView();
        if (m_restoreFolderPicker) {
            const bool canRestoreHere = safeLocalPath(m_root, m_path)
                && writableLocalDirectory(m_root, m_path, ALLOW_ADDS, m_allowKobo)
                && !inTrash;
            entries << ActionMenuEntry(u8("Восстановить сюда"), ActRestoreHere, row, canRestoreHere)
                    << ActionMenuEntry(QString(), 0, separator, false)
                    << ActionMenuEntry(u8("Отменить восстановление"), ActCancelRestore, row);
        } else if (!m_pendingRescanBook.isEmpty()) {
            entries << ActionMenuEntry(u8("Обновить библиотеку и открыть"), ActRescanOpen, row)
                    << ActionMenuEntry(QString(), 0, separator, false)
                    << ActionMenuEntry(u8("Закрыть меню"), ActClose, row);
        } else if (!m_pendingOpenAsText.isEmpty()) {
            entries << ActionMenuEntry(u8("Открыть как текст"), ActOpenAsText, row)
                    << ActionMenuEntry(QString(), 0, separator, false)
                    << ActionMenuEntry(u8("Закрыть меню"), ActClose, row);
        } else if (inTrash) {
            if (selected) {
                if (m_path == m_trash)
                    entries << ActionMenuEntry(u8("Восстановить"), ActRestore, row)
                            << ActionMenuEntry(QString(), 0, separator, false);
                entries << ActionMenuEntry(u8("Удалить"), ActDelete, row)
                        << ActionMenuEntry(QString(), 0, separator, false);
            }
            entries << ActionMenuEntry(u8("Закрыть меню"), ActClose, row);
        } else {
            if (selected && m_marked.size() == 1) {
                const QString singleSel = *m_marked.begin();
                if (validHomeFolder(m_root, singleSel)) {
                    entries << ActionMenuEntry(u8("Сделать домашней"), ActHome, row)
                            << ActionMenuEntry(QString(), 0, separator, false);
                } else if (canOpenPathAsText(singleSel)) {
                    entries << ActionMenuEntry(u8("Открыть как текст"), ActOpenAsText, row)
                            << ActionMenuEntry(QString(), 0, separator, false);
                }
            }
            if (safeLocalPath(m_root, m_path) && writableLocalDirectory(m_root, m_path, ALLOW_ADDS, m_allowKobo))
                entries << ActionMenuEntry(u8("Создать папку"), ActMkdir, row)
                        << ActionMenuEntry(u8("Создать файл"), ActCreateText, row)
                        << ActionMenuEntry(QString(), 0, separator, false);
            if (selected) {
                entries << ActionMenuEntry(u8("Вырезать"), ActCut, row)
                        << ActionMenuEntry(u8("Копировать"), ActCopy, row);
            }
            if (!m_clip.isEmpty()) entries << ActionMenuEntry(u8("Вставить"), ActPaste, row);
            if (selected) {
                entries << ActionMenuEntry(QString(), 0, separator, false)
                        << ActionMenuEntry(u8("Архивировать"), ActZip, row)
                        << ActionMenuEntry(u8("Удалить"), ActDelete, row);
                if (m_marked.size() == 1)
                    entries << ActionMenuEntry(u8("Переименовать"), ActRename, row);
            }
            if (!entries.isEmpty() && entries.last().enabled)
                entries << ActionMenuEntry(QString(), 0, separator, false);
            entries << ActionMenuEntry(u8("Закрыть меню"), ActClose, row);
        }
        syncActionMenu(m_actions, entries);
        placeActionMenu();
        if (!m_actions->isVisible()) { m_actions->show(); m_actions->raise(); }
    }
    void runMenuAction(int action) {
        const QString pendingBook = m_pendingRescanBook;
        const QString pendingText = m_pendingOpenAsText;
        m_pendingRescanBook.clear();
        m_pendingOpenAsText.clear();
        m_menuRequested = false;
        m_actions->hide();
        switch (action) {
        case ActCopy: toClipboard(false); break;
        case ActCut: toClipboard(true); break;
        case ActDelete:
            if (TRASH_ENABLED && !pathWithin(m_path, m_trash)) moveToTrash();
            else requestDeletion(1);
            break;
        case ActZip: zipSelected(); break;
        case ActHome:
            if (m_marked.size() == 1 && writeHomeFolder(m_root, u8(KOBROWSE_HOME), *m_marked.begin())) {
                m_marked.clear(); m_selectionOrder.clear(); load();
                showMessage(u8("Домашняя папка сохранена"));
            } else { clearSelection(); showMessage(u8("Не удалось сохранить домашнюю папку")); }
            break;
        case ActRename: startRename(); break;
        case ActMkdir: startCreateFolder(); break;
        case ActCreateText: startCreateTextFile(); break;
        case ActOpenAsText: {
            const QString target = !pendingText.isEmpty()
                ? pendingText
                : (m_marked.size() == 1 ? *m_marked.begin() : QString());
            clearSelection();
            if (!target.isEmpty()) openTextFile(target, false);
            break;
        }
        case ActPaste: paste(); break;
        case ActRestore: restoreSelectedFromTrash(); break;
        case ActRestoreHere: restorePendingToCurrentFolder(); break;
        case ActCancelRestore: cancelRestoreFolderSelection(); break;
        case ActRescanOpen:
            if (!pendingBook.isEmpty()) rescanAndOpenBook(pendingBook);
            break;
        case ActClose:
            if (m_restoreFolderPicker) { m_menuRequested = true; updateActions(); }
            else if (pendingBook.isEmpty() && pendingText.isEmpty()) clearSelection();
            break;
        default: break;
        }
    }
    void startRename() {
        if (m_marked.size() != 1) return;
        const QString source = *m_marked.begin();
        if (!safeLocalPath(m_root, source) || isProtected(source)) {
            clearSelection(); showMessage(u8("Защищённый путь нельзя переименовать")); return;
        }
        QPointer<KobrowseWindow> self(this);
        const QFileInfo sourceInfo(source);
        const QString originalName = sourceInfo.fileName();
        const bool wasBook = !pathWithin(source, m_trash) && !trashSubtreePath(m_root, source)
            && pathContainsBookFiles(m_root, source);
        const int dot = originalName.lastIndexOf(QLatin1Char('.'));
        const int initialCursor = sourceInfo.isFile() && dot > 0 && dot < originalName.size() - 1
            ? dot : originalName.size();
        krename_open(originalName, [self, source, wasBook](const QString &name) -> QString {
            if (!self) return u8("Окно закрыто");
            QString error;
            if (!renameLocalEntry(self->m_root, source, name, error, ALLOW_ADDS, self->m_allowKobo)) {
                klog(u8("rename failed"));
                return error;
            }
            const QString dest = QFileInfo(source).absolutePath() + u8("/") + name;
            if (!self->m_booksModified && !pathWithin(dest, self->m_trash) && !trashSubtreePath(self->m_root, dest)
                && (wasBook || isBookFileName(name) || pathContainsBookFiles(self->m_root, dest))) {
                self->m_booksModified = true;
            }
            klog(u8("rename complete"));
            for (int i = 0; i < self->m_clip.size(); ++i)
                if (pathWithin(self->m_clip[i], source)) self->m_clip[i] = dest + self->m_clip[i].mid(source.size());
            self->m_marked.clear(); self->m_selectionOrder.clear(); self->load();
            self->showMessage(error.isEmpty() ? u8("Переименовано: ") + name : error);
            return QString();
        }, u8("Переименовать"), u8("Готово"), [self]() { if (self) self->clearSelection(); }, initialCursor);
    }

    void startCreateFolder() {
        const QString parent = m_path;
        if (!safeLocalPath(m_root, parent) || !writableLocalDirectory(m_root, parent, ALLOW_ADDS, m_allowKobo)) {
            clearSelection(); showMessage(u8("Папка недоступна для изменений")); return;
        }
        clearSelection();
        QPointer<KobrowseWindow> self(this);
        krename_open(QString(), [self, parent](const QString &name) -> QString {
            if (!self) return u8("Окно закрыто");
            QString error;
            if (!createLocalDirectory(self->m_root, parent, name, error, ALLOW_ADDS, self->m_allowKobo)) return error;
            self->load(); self->showMessage(u8("Папка создана: ") + name);
            return QString();
        }, u8("Создать папку"), u8("Создать"));
    }

    void startCreateTextFile() {
        const QString parent = m_path;
        if (!safeLocalPath(m_root, parent) || !writableLocalDirectory(m_root, parent, ALLOW_ADDS, m_allowKobo)) {
            clearSelection(); showMessage(u8("Папка недоступна для изменений")); return;
        }
        clearSelection();
        QPointer<KobrowseWindow> self(this);
        krename_open(u8(".txt"), [self, parent](const QString &name) -> QString {
            if (!self) return u8("Окно закрыто");
            QString createdPath, error;
            if (!createLocalTextFile(self->m_root, parent, name,
                                     createdPath, error, ALLOW_ADDS, self->m_allowKobo)) {
                return error;
            }
            ::sync();
            self->load();
            self->showMessage(u8("Файл создан: ") + QFileInfo(createdPath).fileName());
            return QString();
        }, u8("Создать файл"), u8("Создать"), std::function<void()>(), 0);
    }

    // Копировать / Вырезать: запомнить отмеченное, снять выбор
    void toClipboard(bool cut) {
        if (inTrashView()) {
            clearSelection();
            showMessage(u8("Копирование и вырезание из корзины недоступны"));
            return;
        }
        QStringList list;
        for (const QString &p : m_marked) {
            if (!safeLocalPath(m_root, p) || pathWithin(p, m_trash) || trashSubtreePath(m_root, p)
                || readOnlyLocalEntry(m_root, m_trash, p, ALLOW_ADDS, m_allowKobo)) continue;
            list << p;
        }
        const bool skipped = list.size() < m_marked.size();
        m_clip = list;
        m_clipCut = cut;
        m_marked.clear(); m_selectionOrder.clear();
        load();
        if (skipped) showMessage(u8("Ссылки и защищённые пути пропущены"));
    }

    void removeClipboardTree(const QString &path) {
        for (int i = m_clip.size() - 1; i >= 0; --i)
            if (pathWithin(m_clip[i], path)) m_clip.removeAt(i);
    }

    void showOperationDetail(const QString &text) {
        m_info->hide();
        m_operationInfo->setPlainText(text);
        const int available = qMax(1, width() - 2 * GAP - 40);
        const QRect bounds = QFontMetrics(m_operationInfo->font()).boundingRect(
            QRect(0, 0, available, 10000000), Qt::TextWordWrap | Qt::AlignLeft, text);
        const int minimum = QFontMetrics(m_operationInfo->font()).lineSpacing() + 28;
        const int maximum = qMax(minimum, height() / 2);
        m_operationInfo->setFixedHeight(qBound(minimum, bounds.height() + 28, maximum));
        m_operationInfo->verticalScrollBar()->setValue(0);
        m_operationInfo->show(); m_pageTimer.start(0);
    }

    void startWork(const QString &text, const std::function<void()> &work) {
        if (m_busy) return;
        m_operationInfo->hide();
        m_busy = true; m_work = work; m_operationDetail.clear(); m_holdTimer.stop();
        m_workText->setText(text);
        if (m_workCancel) m_workCancel->hide();
        m_workOverlay->setGeometry(rect());
        m_workOverlay->show(); m_workOverlay->raise(); m_workOverlay->repaint();
        // Allow the e-ink compositor to present the overlay before synchronous I/O.
        m_workTimer.start(600);
    }

    // Вставить буфер. Копирование идёт в отдельном потоке, поэтому кнопка
    // отмены успевает получить касание. Перемещение — это переименование в
    // пределах карты: оно завершается сразу, и экран работы ему не нужен.
    void paste() { startPaste(); }
    PasteRequest pasteRequest() const {
        PasteRequest request;
        request.root = m_root; request.trash = m_trash; request.directory = m_path;
        request.sources = m_clip; request.cut = m_clipCut;
        request.allowAdds = ALLOW_ADDS; request.allowKobo = m_allowKobo;
        request.hook = m_pasteHook;
        return request;
    }
    void startPaste() {
        if (m_busy || m_clip.isEmpty() || m_paste || m_zip || m_zipExtract) return;
        // Kobalt мог загрузиться позже нас и занять символ canSuspend.
        ensureStandbyHook();
        if (inTrashView() || !safeLocalPath(m_root, m_path)
            || !writableLocalDirectory(m_root, m_path, ALLOW_ADDS, m_allowKobo)) {
            clearSelection(); showMessage(u8("Сюда вставлять нельзя")); return;
        }
        if (m_clipCut) {
            // Перемещение внутри тома — один rename на элемент, поэтому это не
            // длительная операция: ни экрана работы, ни отмены, ни удержания
            // standby ему не нужно. Копии на другой том здесь нет: такой
            // перенос не поддерживается и отвергается как ошибка.
            applyPasteOutcome(runPaste(pasteRequest(), nullptr));
            // Экран работы не открывался, поэтому подробности отказа показываем
            // сразу — иначе причина осталась бы только в журнале.
            if (!m_operationDetail.isEmpty()) {
                showOperationDetail(m_operationDetail);
                m_operationDetail.clear();
            }
            return;
        }
        m_busy = true; m_busyTouches = 0; m_cancelTouch = false; m_overlayHidePending = false;
        m_work = std::function<void()>(); m_operationDetail.clear(); m_holdTimer.stop();
        m_operationInfo->hide();
        m_paste = new PasteRunner(pasteRequest());
        connect(m_paste, &QThread::finished, this, [this]() { pasteFinished(); }, Qt::QueuedConnection);
        m_workText->setText(u8("Копирование файлов…"));
        m_workCancel->setText(u8("Отменить"));
        m_workCancel->setEnabled(true); m_workCancel->setDown(false);
        m_workCancel->setVisible(true);
        m_workOverlay->setGeometry(rect());
        m_workOverlay->show(); m_workOverlay->raise(); m_workOverlay->repaint();
        m_paste->start();
    }
    // Единственное действие отмены активного фонового потока (копирование,
    // создание ZIP или распаковка ZIP). Токен принадлежит запуску: касание от
    // прошлой операции не может остановить новую.
    bool requestPasteCancel() {
        const bool accepted = (m_paste && m_paste->cancel()->request())
                           || (m_zip && m_zip->cancel()->request())
                           || (m_zipExtract && m_zipExtract->cancel()->request());
        if (!accepted) return false;
        m_workCancel->setText(u8("Останавливаю…"));
        m_workCancel->setEnabled(false); m_workCancel->setDown(false);
        m_workText->setText(u8("Останавливаю…"));
        m_workOverlay->repaint();
        return true;
    }
    void pasteFinished() {
        PasteRunner *runner = m_paste;
        if (!runner) return;
        const PasteOutcome out = runner->outcome();
        m_paste = nullptr;
        runner->deleteLater();
        m_busy = false;
        m_cancelTouch = false;
        m_workCancel->setDown(false); m_workCancel->setVisible(false);
        applyPasteOutcome(out);
        // Экран работы не убираем, пока палец на стекле: иначе TouchEnd попал
        // бы в строку под ещё не обновлённым изображением.
        m_workText->setText(out.summary);
        if (m_busyTouches > 0) m_overlayHidePending = true;
        else finishWorkUi();
    }
    void finishWorkUi() {
        m_workOverlay->hide();
        if (!m_operationDetail.isEmpty()) {
            showOperationDetail(m_operationDetail);
            m_operationDetail.clear();
        }
    }
    void applyPasteOutcome(const PasteOutcome &out) {
        if (m_clipCut) m_clip = out.remaining;
        if (out.affectedBooks) m_booksModified = true;
        klog(u8("paste %1: completed=%2 failed=%3 cancelled=%4 suspended=%5")
             .arg(m_clipCut ? u8("move") : u8("copy")).arg(out.done).arg(out.failed)
             .arg(out.cancelled ? 1 : 0).arg(out.suspended ? 1 : 0));
        // Общий журнал отладки хранит только агрегатные счётчики без имён,
        // а ошибки и срывы безусловно пишутся в отдельный errors.log.
        if (!out.errorLog.isEmpty()) errlog(out.errorLog);
        if (out.suspended)
            errlog(u8("paste %1 suspended during operation: completed=%2 failed=%3")
                   .arg(m_clipCut ? u8("move") : u8("copy")).arg(out.done).arg(out.failed));
        clearSelection(); load();
        if (!out.detail.isEmpty()) m_operationDetail = out.detail;
        if (out.suspended) {
            const QString note = u8("Устройство уходило в сон во время работы. Проверьте файлы.");
            m_operationDetail = m_operationDetail.isEmpty() ? note : note + u8("\n") + m_operationDetail;
            showMessage(u8("Сон во время работы: проверьте файлы"));
            return;
        }
        showMessage(out.summary);
    }
    // Синхронный вариант для тестов и для вызовов без окна.
    void pasteWork() {
        if (inTrashView() || !safeLocalPath(m_root, m_path)
            || !writableLocalDirectory(m_root, m_path, ALLOW_ADDS, m_allowKobo)) {
            clearSelection(); showMessage(u8("Сюда вставлять нельзя")); return;
        }
        applyPasteOutcome(runPaste(pasteRequest(), nullptr));
    }

    // Архив создаётся и проверяется в отдельном потоке, чтобы длительное сжатие
    // больших файлов не блокировало главный цикл Qt (sickel watchdog на Kobo)
    // и поддерживало отмену кнопкой, по сну и по USB.
    void zipSelected() { startZipCreate(); }
    void startZipCreate() {
        if (m_busy || m_paste || m_zip || m_zipExtract) return;
        QStringList sources;
        for (const QString &path : m_selectionOrder)
            if (m_marked.contains(path)) sources << path;
        if (sources.isEmpty()) return;
        ensureStandbyHook();
        if (!safeLocalPath(m_root, m_path) || !writableLocalDirectory(m_root, m_path, ALLOW_ADDS, m_allowKobo)) {
            clearSelection(); showMessage(u8("Недопустимое место или имя архива")); return;
        }
        ZipCreateRequest req;
        req.root = m_root;
        req.destination = archiveDestination(m_path, QFileInfo(sources.first()).fileName());
        req.sources = sources;
        req.allowAdds = ALLOW_ADDS;
        req.allowKobo = m_allowKobo;
        req.hook = m_zipHook;
        klog(u8("zip create start: count=%1").arg(sources.size()));
        m_busy = true; m_busyTouches = 0; m_cancelTouch = false; m_overlayHidePending = false;
        m_work = std::function<void()>(); m_operationDetail.clear(); m_holdTimer.stop();
        m_operationInfo->hide();
        m_zip = new ZipCreateRunner(req);
        connect(m_zip, &QThread::finished, this, [this]() { zipFinished(); }, Qt::QueuedConnection);
        m_workText->setText(u8("Создание архива…"));
        m_workCancel->setText(u8("Отменить"));
        m_workCancel->setEnabled(true); m_workCancel->setDown(false);
        m_workCancel->setVisible(true);
        m_workOverlay->setGeometry(rect());
        m_workOverlay->show(); m_workOverlay->raise(); m_workOverlay->repaint();
        m_zip->start();
    }
    void zipFinished() {
        ZipCreateRunner *runner = m_zip;
        if (!runner) return;
        const ZipCreateOutcome out = runner->outcome();
        m_zip = nullptr;
        runner->deleteLater();
        m_busy = false;
        m_cancelTouch = false;
        m_workCancel->setDown(false); m_workCancel->setVisible(false);
        applyZipOutcome(out);
        m_workText->setText(out.summary);
        if (m_busyTouches > 0) m_overlayHidePending = true;
        else finishWorkUi();
    }
    void applyZipOutcome(const ZipCreateOutcome &out) {
        if (out.published && isBookFileName(out.destination)) m_booksModified = true;
        if (out.published) {
            klog(u8("zip create complete: cancelled=%1 suspended=%2")
                 .arg(out.cancelled ? 1 : 0).arg(out.suspended ? 1 : 0));
        } else if (out.cancelled) {
            klog(u8("zip create cancelled: suspended=%1").arg(out.suspended ? 1 : 0));
        } else {
            klog(u8("zip create failed: suspended=%1").arg(out.suspended ? 1 : 0));
        }
        if (!out.errorLog.isEmpty()) errlog(out.errorLog);
        if (out.suspended && out.published)
            errlog(u8("zip create suspended during operation: %1").arg(QFileInfo(out.destination).fileName()));
        clearSelection(); load();
        if (!out.detail.isEmpty()) m_operationDetail = out.detail;
        if (out.suspended && out.published) {
            const QString note = u8("Устройство уходило в сон во время работы. Проверьте архив.");
            m_operationDetail = m_operationDetail.isEmpty() ? note : note + u8("\n") + m_operationDetail;
            showMessage(u8("Сон во время работы: проверьте архив"));
            return;
        }
        showMessage(out.summary);
    }

    QStringList selectedTrashPaths() const {
        QStringList paths = m_selectionOrder;
        for (const QString &path : m_marked) if (!paths.contains(path)) paths << path;
        for (int i = paths.size() - 1; i >= 0; --i)
            if (!m_marked.contains(paths.at(i))) paths.removeAt(i);
        return paths;
    }

    QString formatRestoreRelativePath(const QString &fullPath, bool asDirectory) const {
        const QString base = QDir::cleanPath(QFileInfo(m_root).absoluteFilePath());
        const QString clean = QDir::cleanPath(QFileInfo(fullPath).absoluteFilePath());
        if (clean == base) return u8("/");
        QString rel = clean.startsWith(base + QLatin1Char('/')) ? clean.mid(base.size()) : clean;
        if (asDirectory && !rel.endsWith(QLatin1Char('/'))) rel += QLatin1Char('/');
        return rel;
    }

    QString formatRestoreTargetHint(const QStringList &restoredPaths) const {
        if (restoredPaths.isEmpty()) return QString();
        if (restoredPaths.size() == 1) {
            const QString single = restoredPaths.first();
            return formatRestoreRelativePath(single, QFileInfo(single).isDir());
        }
        QStringList uniqueDirs;
        for (const QString &restored : restoredPaths) {
            const QString dirHint = formatRestoreRelativePath(QFileInfo(restored).absolutePath(), true);
            if (!uniqueDirs.contains(dirHint)) uniqueDirs << dirHint;
        }
        if (uniqueDirs.size() == 1) return uniqueDirs.first();
        if (uniqueDirs.size() == 2) return uniqueDirs.join(u8(", "));
        return u8("%1 и ещё %2").arg(uniqueDirs.first()).arg(uniqueDirs.size() - 1);
    }

    void beginRestoreFolderSelection(const QStringList &paths) {
        m_restorePendingPaths = paths;
        m_restoreFolderPicker = true;
        m_marked.clear(); m_selectionOrder.clear();
        m_path = m_root;
        m_menuRequested = true;
        load();
        showMessage(u8("Исходная папка недоступна. Перейдите в папку назначения и выберите «Восстановить сюда»."));
    }

    void cancelRestoreFolderSelection() {
        if (!m_restoreFolderPicker) return;
        const QStringList pending = m_restorePendingPaths;
        m_restorePendingPaths.clear(); m_restoreFolderPicker = false;
        m_path = m_trash;
        m_marked.clear(); m_selectionOrder.clear();
        for (const QString &path : pending) {
            QString entryName;
            if (directTrashEntryName(m_trash, path, entryName) && safeLocalPath(m_root, path)
                && QFileInfo(path).exists()) {
                m_marked.insert(path); m_selectionOrder << path;
            }
        }
        m_menuRequested = !m_marked.isEmpty();
        load();
        showMessage(u8("Выбор папки восстановления отменён"));
    }

    void restoreTrashPaths(const QStringList &paths, const QString &fallback) {
        QSet<QString> failed;
        QStringList restoredPaths;
        int restoredCount = 0;
        QString lastError, warnings;
        for (const QString &path : paths) {
            QString restoredPath, error, warning;
            if (!restoreTrashEntry(m_root, m_trash, path, fallback, ALLOW_ADDS, m_allowKobo,
                                  restoredPath, error, &warning)) {
                errlog(u8("trash restore failed: %1 -> %2").arg(path).arg(error));
                failed.insert(path); lastError = error;
                continue;
            }
            ++restoredCount;
            restoredPaths << restoredPath;
            if (!m_booksModified && pathContainsBookFiles(m_root, restoredPath))
                m_booksModified = true;
            removeClipboardTree(path);
            if (!warning.isEmpty()) warnings = warnings.isEmpty() ? warning : warnings + u8("; ") + warning;
        }
        m_restoreFolderPicker = false; m_restorePendingPaths.clear();
        m_path = m_trash;
        m_marked = failed; m_selectionOrder.clear();
        for (const QString &path : paths) if (failed.contains(path)) m_selectionOrder << path;
        m_menuRequested = !failed.isEmpty();
        ::sync();
        klog(u8("trash restore total=%1 failed=%2").arg(restoredCount).arg(failed.size()));
        load();
        const QString targetHint = formatRestoreTargetHint(restoredPaths);
        QString message;
        if (failed.isEmpty()) {
            message = targetHint.isEmpty()
                ? u8("Восстановлено: %1").arg(restoredCount)
                : u8("Восстановлено: %1 → %2").arg(restoredCount).arg(targetHint);
        } else {
            message = targetHint.isEmpty()
                ? u8("Восстановлено: %1; не удалось: %2. %3").arg(restoredCount).arg(failed.size()).arg(lastError)
                : u8("Восстановлено: %1; не удалось: %2 (→ %3). %4")
                      .arg(restoredCount).arg(failed.size()).arg(targetHint).arg(lastError);
        }
        if (!warnings.isEmpty()) message += u8(". ") + warnings;
        showMessage(message);
    }

    void restorePendingToCurrentFolder() {
        if (!m_restoreFolderPicker) return;
        const QString destination = QDir::cleanPath(QFileInfo(m_path).absoluteFilePath());
        if (!safeLocalPath(m_root, destination) || !QFileInfo(destination).isDir()
            || pathWithin(destination, m_trash) || trashSubtreePath(m_root, destination)
            || !writableLocalDirectory(m_root, destination, ALLOW_ADDS, m_allowKobo)) {
            showMessage(u8("Эту папку нельзя использовать для восстановления"));
            updateActions();
            return;
        }
        const QStringList paths = m_restorePendingPaths;
        restoreTrashPaths(paths, destination);
    }

    void restoreSelectedFromTrash() {
        if (m_path != m_trash || m_marked.isEmpty()) return;
        const QStringList paths = selectedTrashPaths();
        if (paths.isEmpty()) return;
        for (const QString &path : paths) {
            TrashEntryMetadata metadata; bool found = false; QString error;
            if (!loadTrashEntryMetadata(m_root, m_trash, path, metadata, found, error)) {
                showMessage(error); return;
            }
            bool originalFolderAvailable = false;
            if (found) {
                const QString originalDirectory = QFileInfo(metadata.originalPath).absolutePath();
                originalFolderAvailable = safeLocalPath(m_root, originalDirectory)
                    && QFileInfo(originalDirectory).isDir()
                    && !pathWithin(originalDirectory, m_trash)
                    && !trashSubtreePath(m_root, originalDirectory)
                    && writableLocalDirectory(m_root, originalDirectory, ALLOW_ADDS, m_allowKobo);
            }
            if (!originalFolderAvailable) {
                beginRestoreFolderSelection(paths);
                return;
            }
        }
        restoreTrashPaths(paths, QString());
    }

    void openTrash() {
        if (!ensureTrashDirectory(m_root, m_trash)) {
            showMessage(u8("Корзина недоступна")); return;
        }
        if (!pathWithin(m_path, m_trash)) m_trashReturn = m_path;
        m_pendingRescanBook.clear();
        m_menuRequested = false; m_actions->hide();
        m_path = m_trash;
        m_marked.clear(); m_selectionOrder.clear();
        load();
    }

    void leaveSettingsForTrash(bool empty) {
        if (m_setVals != m_initialSetVals || m_resetHomeDraft) {
            m_pendingDelete = empty ? 6 : 5;
            showConfirmation(u8("Несохранённые настройки будут потеряны. Продолжить?"), u8("Продолжить"));
            return;
        }
        showSettings(false);
        if (empty) requestDeletion(2); else openTrash();
    }

    void requestDeletion(int action) {
        if (action == 1 && m_marked.isEmpty()) return;
        m_pendingDelete = action;
        m_deleteSnapshot = m_selectionOrder;
        showConfirmation(action == 2
            ? u8("Очистить корзину? Все её элементы будут удалены безвозвратно.")
            : u8("Удалить выбранные элементы безвозвратно: %1?").arg(m_deleteSnapshot.size()),
            action == 2 ? u8("Очистить") : u8("Удалить"));
    }

    void confirmDeletion() {
        const int action = m_pendingDelete;
        m_pendingDelete = 0;
        m_confirm->hide(); m_pickerShade->hide();
        if (action == 13) {
            const QString path = m_pendingBookConfirmation;
            m_pendingBookConfirmation.clear();
            if (!path.isEmpty()) rescanAndOpenBook(path);
            return;
        }
        if (action == 12) {
            const int page = m_pageInput.toInt();
            if (page >= 1 && page < int(m_pageStarts.size())) { m_pageIndex = page - 1; applyPage(); }
            return;
        }
        if (action == 11) {
            m_booksModified = false;
            m_openHideImages = HIDE_KOBO_IMAGES;
            m_openHideText = HIDE_KOBO_TEXT;
            m_openHideDotfiles = HIDE_KOBO_DOTFILES;
            close();
            runLibraryRescan();
            return;
        }
        if (action == 10) {
            const QString path = m_pendingTextFile;
            m_pendingTextFile.clear();
            if (!path.isEmpty()) openTextEditorConfirmed(path, false);
            return;
        }
        if ((action == 1 || action == 2) && !m_busy) {
            m_pendingDelete = action;
            startWork(action == 2 ? u8("Очистка корзины…") : u8("Удаление файлов…"), [this]() { confirmDeletion(); });
            return;
        }
        if (action == 9) {
            const QString path = m_pendingZip; m_pendingZip.clear();
            if (!path.isEmpty()) extractSelectedZip(path);
            return;
        }
        if (action == 5 || action == 6) {
            showSettings(false);
            if (action == 6) requestDeletion(2); else openTrash();
            return;
        }
        if (action == 8) {
            if (m_confirmSetting >= 0 && m_confirmSetting < m_setVals.size()) {
                m_setVals[m_confirmSetting] = u8("1");
                refreshSettings(); saveSettings();
            }
            m_confirmSetting = -1;
            return;
        }
        if (action == 4 || action == 7) {
            QStringList keys, defaults;
            for (int i = 0; i < SET_COUNT; ++i) {
                keys << u8(SET_ITEMS[i].key);
                defaults << cfgDefault(u8(SET_ITEMS[i].key));
            }
            const int tab = action == 4 ? -1 : m_resetTabPending;
            resetSettingsDraft(keys, defaults, m_setVals, tab);
            if (tab == -1 || tab == 0) {
                m_resetHomeDraft = true;
                updateHomeDraft();
            }
            refreshSettings(); saveSettings();
            return;
        }
        if (action == 3) {
            QStringList logDirs;
            const QString generalDir = QFileInfo(u8(KOBROWSE_LOG)).absolutePath();
            const QString sleepDir = QFileInfo(u8(KOBROWSE_SLEEP_LOG)).absolutePath();
            const QString errorDir = QFileInfo(u8(KOBROWSE_ERROR_LOG)).absolutePath();
            logDirs << generalDir;
            if (!logDirs.contains(sleepDir)) logDirs << sleepDir;
            if (!logDirs.contains(errorDir)) logDirs << errorDir;
            const QString legacy = u8(KOBROWSE_ROOT) + u8("/.adds/kobrowse/kobrowse.log");
            bool ok = true;
            for (const QString &logs : logDirs)
                if (QFileInfo(logs).exists() || QFileInfo(logs).isSymLink())
                    ok = safeLocalPath(m_root, logs) && removeTreeNoFollow(m_root, logs) && ok;
            if (QFileInfo(legacy).exists() || QFileInfo(legacy).isSymLink())
                ok = safeLocalPath(m_root, legacy) && QFile::remove(legacy) && ok;
            showMessage(ok ? u8("Журналы очищены") : u8("Не удалось очистить журналы"));
            return;
        }
        if (action != 1 && action != 2) return;
        QStringList paths;
        if (action == 2) {
            if (!safeLocalPath(m_root, m_trash) || !QFileInfo(m_trash).isDir()) {
                showMessage(u8("Корзина недоступна или пуста")); return;
            }
            QFileInfoList entries;
            if (!operationEntries(m_trash, entries)) {
                errlog(u8("empty trash failed: unable to read %1").arg(m_trash));
                showMessage(u8("Ошибка чтения корзины")); return;
            }
            for (const QFileInfo &item : entries)
                if (!isTrashMetadataPath(m_trash, item.absoluteFilePath())) paths << item.absoluteFilePath();
        } else paths = m_deleteSnapshot;
        QSet<QString> failed;
        for (const QString &path : paths) {
            const bool affectsBooks = (action == 1) && !m_booksModified
                && !pathWithin(path, m_trash) && !trashSubtreePath(m_root, path)
                && pathContainsBookFiles(m_root, path);
            if (!mayDeleteLocalEntry(m_root, m_trash, path, ALLOW_ADDS, m_allowKobo) || !removeTreeNoFollow(m_root, path)) {
                failed.insert(path); continue;
            }
            if (affectsBooks) m_booksModified = true;
            if (QFileInfo(path).absolutePath() == m_trash) removeTrashEntryMetadata(m_root, m_trash, path);
            removeClipboardTree(path);
            m_marked.remove(path);
            m_selectionOrder.removeAll(path);
        }
        bool metadataClean = true;
        if (action == 2) metadataClean = purgeOrphanedTrashMetadata(m_root, m_trash);
        ::sync();
        klog(u8("delete action=%1 total=%2 failed=%3 meta_ok=%4").arg(action).arg(paths.size()).arg(failed.size()).arg(metadataClean ? 1 : 0));
        if (!failed.isEmpty() || !metadataClean)
            errlog(u8("delete error action=%1 total=%2 failed=%3 meta_ok=%4")
                   .arg(action).arg(paths.size()).arg(failed.size()).arg(metadataClean ? 1 : 0));
        if (action == 1) clearSelection();
        load();
        showMessage(!failed.isEmpty() ? u8("Не удалено: %1").arg(failed.size())
                    : !metadataClean  ? u8("Корзина очищена (остались метаданные)")
                                      : u8("Удалено: %1").arg(paths.size()));
    }

    // Удаление в корзину — отдельная операция, не обычное перемещение.
    void moveToTrash() { startWork(u8("Удаление в корзину…"), [this]() { moveToTrashWork(); }); }
    void moveToTrashWork() {
        if (!ensureTrashDirectory(m_root, m_trash)) {
            errlog(u8("trash move failed: trash unavailable (%1)").arg(m_trash));
            clearSelection(); showMessage(u8("Корзина недоступна")); return;
        }
        QSet<QString> remaining;
        QString warningSummary;
        QStringList errorDetails;
        const int total = m_marked.size();
        int wrappedCount = 0;
        for (const QString &src : m_marked) {
            if (isProtected(src) || !safeLocalPath(m_root, src)) {
                remaining.insert(src);
                errorDetails << (src + u8(": protected/unsafe"));
                continue;
            }
            const bool affectsBooks = !m_booksModified
                && !pathWithin(src, m_trash) && !trashSubtreePath(m_root, src)
                && pathContainsBookFiles(m_root, src);
            QString error, warning; bool wrapped = false;
            if (!moveEntryToTrash(m_root, m_trash, src, error, ALLOW_ADDS, m_allowKobo, nullptr, &wrapped, &warning)) {
                remaining.insert(src);
                errorDetails << (src + u8(": ") + error);
            } else {
                if (affectsBooks) m_booksModified = true;
                removeClipboardTree(src);
                if (wrapped) ++wrappedCount;
                if (!warning.isEmpty()) warningSummary = warningSummary.isEmpty() ? warning : warningSummary + u8("; ") + warning;
            }
        }
        ::sync();
        klog(u8("trash move total=%1 failed=%2").arg(m_marked.size()).arg(remaining.size()));
        if (!errorDetails.isEmpty())
            errlog(u8("trash move failed (%1/%2): %3").arg(remaining.size()).arg(total).arg(errorDetails.join(u8(" | "))));
        clearSelection();
        load();
        QString message = !remaining.isEmpty()
            ? u8("Не удалено в корзину: %1 из %2").arg(remaining.size()).arg(total)
            : wrappedCount ? u8("Удалено: %1 (Длинные имена в папках: %2)").arg(total).arg(wrappedCount)
                           : u8("Удалено в корзину: %1").arg(total);
        if (!warningSummary.isEmpty()) message += u8(". ") + warningSummary;
        showMessage(message);
    }

    void updateSortHeader() {
        const char *labels[] = { "Название", "Дата", "Размер" };
        for (int n = 0; n < m_sortButtons.size(); ++n)
            m_sortButtons[n]->setText((n == int(m_sort) ? (m_sortAscending ? u8("↑  ") : u8("↓  ")) : QString()) + u8(labels[n]));
    }
    void setSort(BrowserSort column) {
        if (column == m_sort) m_sortAscending = !m_sortAscending;
        else { m_sort = column; m_sortAscending = true; }
        updateSortHeader(); load();
    }

    // Прочитать текущую папку и заполнить список
    void load() {
        screenTrace("action", "browser", "reload-list");
        if (!m_pendingRescanBook.isEmpty() || !m_pendingOpenAsText.isEmpty()) {
            m_pendingRescanBook.clear();
            m_pendingOpenAsText.clear();
            m_menuRequested = false;
        }
        const TrashViewState viewState = trashViewState(m_root, m_trash, m_path,
                                                        TRASH_ENABLED, m_restoreFolderPicker);
        m_trashButton->setVisible(viewState.showTrashButton);
        m_emptyTrashButton->setVisible(viewState.showEmptyTrashButton);
        m_deviceStatus->refresh();
        m_pathLabel->setPath(m_root, m_path);
        m_fileCount = 0; m_dirCount = 0; m_pageIndex = 0; m_pageStarts.clear();
        m_list->clear();
        updateActions();

        QDir dir(m_path);
        if (!dir.isReadable()) {
            new QTreeWidgetItem(m_list, QStringList() << u8("Нет доступа к папке"));
            m_pageTimer.start(0);
            return;
        }

        // Папки сверху, по имени без учёта регистра; список читается разом,
        // дескрипторы на /mnt/onboard не удерживаются (важно для USB-режима)
        const QFileInfoList qtEntries = browserQtEntries(dir, m_showHidden);
        QFileInfoList entries = completeBrowserEntries(dir, qtEntries, m_showHidden);
        for (int i = entries.size() - 1; i >= 0; --i)
            if (hideRootBrowserDirectory(m_root, entries.at(i))
                || (m_path == m_trash && isTrashMetadataPath(m_trash, entries.at(i).absoluteFilePath())))
                entries.removeAt(i);
        sortBrowserEntries(entries, m_sort, m_sortAscending);
        if (m_path == m_root && !m_rootDiagLogged) {
            m_rootDiagLogged = true;
            bool qtAdds = false, qtDisabled = false, shownAdds = false, shownDisabled = false;
            bool fsAdds = false, fsDisabled = false;
            for (const QFileInfo &fi : qtEntries) {
                if (fi.fileName() == u8(".adds")) qtAdds = true;
                if (fi.fileName() == u8(".disabled")) qtDisabled = true;
            }
            for (const QFileInfo &fi : entries) {
                if (fi.fileName() == u8(".adds")) shownAdds = true;
                if (fi.fileName() == u8(".disabled")) shownDisabled = true;
            }
            int dirError = 0;
            DIR *raw = ::opendir(QFile::encodeName(m_root).constData());
            if (raw) {
                errno = 0;
                while (struct dirent *entry = ::readdir(raw)) {
                    if (strcmp(entry->d_name, ".adds") == 0) fsAdds = true;
                    if (strcmp(entry->d_name, ".disabled") == 0) fsDisabled = true;
                }
                dirError = errno;
                ::closedir(raw);
            } else dirError = errno;
            klog(u8("root listing hidden=%1 qt_adds=%2 fs_adds=%3 exists_adds=%4 "
                    "qt_disabled=%5 fs_disabled=%6 exists_disabled=%7 dir_errno=%8 shown_adds=%9 shown_disabled=%10")
                 .arg(m_showHidden).arg(qtAdds).arg(fsAdds).arg(QFileInfo(m_root + u8("/.adds")).exists())
                 .arg(qtDisabled).arg(fsDisabled).arg(QFileInfo(m_root + u8("/.disabled")).exists()).arg(dirError)
                 .arg(shownAdds).arg(shownDisabled));
        }

        if (viewState.showParentRow) {
            QTreeWidgetItem *parent = new QTreeWidgetItem(m_list);
            parent->setText(0, u8(".."));
            parent->setData(0, ROLE_DIR, true);
            parent->setData(0, ROLE_PARENT, true);
            parent->setData(0, ROLE_DETAIL, u8("Родительская папка"));
        }
        for (const QFileInfo &fi : entries) {
            if (fi.fileName().endsWith(u8(".kobrowse_tmp"))) continue; // недокопированные файлы не показываем
            auto *it = new QTreeWidgetItem(m_list);
            const bool isDir = fi.isDir();
            if (isDir) ++m_dirCount; else ++m_fileCount;
            const QString path = fi.absoluteFilePath();
            it->setText(0, fi.fileName()); // имя целиком, с расширением; папки — полужирным
            QDateTime displayedDate = fi.lastModified();
            if (m_path == m_trash) {
                const QDateTime legacyDate = legacyTrashDeletionTime(fi.fileName());
                if (legacyDate.isValid()) displayedDate = legacyDate;
            }
            QString detail = displayedDate.toString(u8("dd.MM.yyyy hh:mm"));
            if (!isDir && !fi.isSymLink()) detail += u8("  ·  ") + humanSize(fi.size());
            if (fi.isSymLink()) detail += u8("  ·  → ") + fi.symLinkTarget();
            const bool readOnly = readOnlyLocalEntry(m_root, m_trash, path, ALLOW_ADDS, m_allowKobo);
            if (readOnly) detail += u8("  ·  защищено");
            it->setData(0, ROLE_DETAIL, detail);
            it->setData(0, ROLE_DATE, displayedDate.toString(u8("dd.MM.yy\nhh:mm")));
            it->setData(0, ROLE_SIZE, isDir ? QString() : fi.isSymLink() ? u8("—") : humanSize(fi.size()));
            it->setData(0, ROLE_PATH, path);
            it->setData(0, ROLE_DIR, isDir);
            it->setData(0, ROLE_READONLY, readOnly);
            it->setData(0, ROLE_KIND, int(isDir ? FileGeneric : fileKind(fi.fileName())));
            if (m_marked.contains(path)) setMarkedLook(it, true);
        }
        m_list->scrollToTop();
        m_list->doItemsLayout();
        // Set the first page before Qt paints the newly loaded model, avoiding
        // an extra intermediate full-list repaint during navigation.
        m_pageTimer.stop();
        if (m_list->isVisible() && m_list->viewport()->height() > 1) recalculatePages();
        else m_pageTimer.start(0);
    }

    void recalculatePages() {
        if (!m_list || !m_list->isVisible() || m_list->viewport()->height() <= 1) return;
        const int anchor = m_pageStarts.empty() ? 0 : m_pageStarts[std::min(m_pageIndex, int(m_pageStarts.size()) - 2)];
        const int available = m_list->viewport()->height();
        m_fileDelegate->setMaxRowHeight(available);
        std::vector<int> heights;
        const QStyleOptionViewItem option;
        for (int i = 0; i < m_list->topLevelItemCount(); ++i)
            heights.push_back(m_fileDelegate->sizeHint(option, m_list->model()->index(i, 0)).height());
        m_pageStarts = pageBoundaries(heights, available);
        m_pageIndex = 0;
        for (int i = 0; i + 1 < int(m_pageStarts.size()); ++i)
            if (anchor >= m_pageStarts[i] && anchor < m_pageStarts[i + 1]) { m_pageIndex = i; break; }
        applyPage();
    }
    void applyPage() {
        if (m_pageStarts.size() < 2) return;
        if (isVisible() && !g_search && !g_editor && !g_imageViewer)
            screenTrace("action", "browser", "apply-page");
        m_pageIndex = qBound(0, m_pageIndex, int(m_pageStarts.size()) - 2);
        const int begin = m_pageStarts[m_pageIndex], end = m_pageStarts[m_pageIndex + 1];
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = m_list->topLevelItem(i);
            const bool hidden = i < begin || i >= end;
            if (item->isHidden() != hidden) item->setHidden(hidden);
        }
        m_list->doItemsLayout(); m_list->scrollToTop();
        updatePageInfo();
    }
    void turnPage(int direction, bool wrap = false) {
        if (m_pageStarts.size() < 2 || !direction) return;
        const int last = int(m_pageStarts.size()) - 2;
        int next = m_pageIndex + direction;
        if (wrap && next < 0) next = last;
        else if (wrap && next > last) next = 0;
        else next = qBound(0, next, last);
        if (next != m_pageIndex) { m_pageIndex = next; applyPage(); }
    }
    void updatePageInfo() {
        if (!m_pageLabel || !m_countLabel || !m_prev || !m_next) return;
        const int total = qMax(1, int(m_pageStarts.size()) - 1);
        m_prev->setEnabled(m_pageIndex > 0); m_next->setEnabled(m_pageIndex + 1 < total);
        const QFontMetrics pageFont(m_pageLabel->font());
        int digitWidth = 0;
        for (char digit = '0'; digit <= '9'; ++digit) digitWidth = qMax(digitWidth, pageFont.width(QLatin1Char(digit)));
        const int digits = QString::number(total).size();
        m_pageLabel->setFixedWidth(2 * digits * digitWidth + pageFont.width(u8(" / ")) + 2);
        m_pageLabel->setText(u8("%1 / %2").arg(m_pageIndex + 1).arg(total));
        m_countLabel->setCounts(m_fileCount, m_dirCount);
    }

    // Нажатие на строку: папка — войти; архив — распаковать; книга — открыть в читалке
    void onItem(QTreeWidgetItem *it) {
        if (!it) return;
        if (it->data(0, ROLE_PARENT).toBool()) { goUp(); return; }
        const QString path = it->data(0, ROLE_PATH).toString();
        if (path.isEmpty()) return;
        if (!safeLocalPath(m_root, path)) { showMessage(u8("Ссылка или путь вне накопителя недоступен")); return; }
        if (it->data(0, ROLE_DIR).toBool()) {
            if (path == m_trash && !pathWithin(m_path, m_trash)) m_trashReturn = m_path;
            m_path = path;
            m_marked.clear(); m_selectionOrder.clear();
            load();
            return;
        }
        if (inTrashView() || pathWithin(path, m_trash) || trashSubtreePath(m_root, path)) {
            showMessage(u8("Открытие и распаковка файлов в корзине недоступны"));
            return;
        }
        // The internal reader stages and verifies the entire archive; the ZIP
        // itself is always kept, whether extraction succeeds or fails.
        if (path.endsWith(u8(".zip"), Qt::CaseInsensitive)) {
            m_pendingZip = path; m_pendingDelete = 9;
            showConfirmation(u8("Распаковать архив «%1»?").arg(QFileInfo(path).fileName()), u8("Распаковать"));
            return;
        }
        if (isTextFileName(path)) {
            openTextFile(path);
            return;
        }
        if (isImageFileName(path)) {
            openImageFile(path);
            return;
        }
        // Файл — открыть читалкой, выбранной в Kobalt («Автоматически открывать книги в Kobalt»)
        openFile(path);
    }

    // Распаковка выполняется в отдельном потоке, чтобы длительная проверка и
    // запись архива не блокировали цикл событий Qt и поддерживали отмену, сон и USB.
    void extractSelectedZip(const QString &path) { startZipExtract(path); }
    void startZipExtract(const QString &path) {
        if (m_busy || m_paste || m_zip || m_zipExtract || path.isEmpty()) return;
        if (inTrashView() || pathWithin(path, m_trash) || trashSubtreePath(m_root, path)) {
            showMessage(u8("Открытие и распаковка файлов в корзине недоступны"));
            return;
        }
        ensureStandbyHook();
        ZipExtractRequest req;
        req.root = m_root;
        req.archive = path;
        req.allowAdds = ALLOW_ADDS;
        req.allowKobo = m_allowKobo;
        req.chunkHook = m_zipExtractHook;
        klog(u8("zip extract start"));
        m_busy = true; m_busyTouches = 0; m_cancelTouch = false; m_overlayHidePending = false;
        m_work = std::function<void()>(); m_operationDetail.clear(); m_holdTimer.stop();
        m_operationInfo->hide();
        m_zipExtract = new ZipExtractRunner(req);
        connect(m_zipExtract, &QThread::finished, this, [this]() { zipExtractFinished(); }, Qt::QueuedConnection);
        m_workText->setText(u8("Распаковка архива…"));
        m_workCancel->setText(u8("Отменить"));
        m_workCancel->setEnabled(true); m_workCancel->setDown(false);
        m_workCancel->setVisible(true);
        m_workOverlay->setGeometry(rect());
        m_workOverlay->show(); m_workOverlay->raise(); m_workOverlay->repaint();
        m_zipExtract->start();
    }
    void zipExtractFinished() {
        ZipExtractRunner *runner = m_zipExtract;
        if (!runner) return;
        const ZipExtractOutcome out = runner->outcome();
        m_zipExtract = nullptr;
        runner->deleteLater();
        m_busy = false;
        m_cancelTouch = false;
        m_workCancel->setDown(false); m_workCancel->setVisible(false);
        applyZipExtractOutcome(out);
        m_workText->setText(out.summary);
        if (m_busyTouches > 0) m_overlayHidePending = true;
        else finishWorkUi();
    }
    void applyZipExtractOutcome(const ZipExtractOutcome &out) {
        if (out.affectedBooks) m_booksModified = true;
        if (out.ok) {
            klog(u8("zip extract complete"));
        } else if (out.cancelled) {
            klog(u8("zip extract cancelled: published=%1 suspended=%2")
                 .arg(out.publishedCount).arg(out.suspended ? 1 : 0));
        } else {
            klog(u8("zip extract failed"));
        }
        if (!out.errorLog.isEmpty()) errlog(out.errorLog);
        if (out.suspended && (out.ok || out.publishedCount > 0))
            errlog(u8("zip extract suspended during operation: %1 (published=%2)")
                   .arg(QFileInfo(out.archive).fileName()).arg(out.publishedCount));
        load();
        if (!out.detail.isEmpty()) m_operationDetail = out.detail;
        if (out.suspended && (out.ok || out.publishedCount > 0)) {
            const QString note = u8("Устройство уходило в сон во время работы. Проверьте распакованные файлы.");
            m_operationDetail = m_operationDetail.isEmpty() ? note : note + u8("\n") + m_operationDetail;
            showMessage(u8("Сон во время работы: проверьте файлы"));
            return;
        }
        showMessage(out.summary);
    }
    // Синхронный вариант для изолированных проверок.
    void extractSelectedZipWork(const QString &path) {
        if (inTrashView() || pathWithin(path, m_trash) || trashSubtreePath(m_root, path)) {
            showMessage(u8("Открытие и распаковка файлов в корзине недоступны"));
            return;
        }
        QString output, error;
        bool affectedBooks = false;
        klog(u8("zip extract start"));
        if (!extractZipArchive(m_root, path, output, error, ALLOW_ADDS, nullptr, m_allowKobo,
                               nullptr, ZipExtractChunkHook(), nullptr, &affectedBooks)) {
            klog(u8("zip extract failed"));
            errlog(u8("zip extract failed (%1): %2").arg(QFileInfo(path).fileName(), error));
            const QString shortErr = error.section(QLatin1Char(';'), 0, 0).trimmed();
            load(); showMessage(u8("Ошибка распаковки: ") + (shortErr.isEmpty() ? u8("не удалось распаковать архив") : shortErr));
        } else {
            if (affectedBooks) m_booksModified = true;
            ::sync(); klog(u8("zip extract complete"));
            load(); showMessage(u8("Архив распакован в текущую папку"));
        }
    }

    // Просмотр и редактирование текстовых файлов (.txt, .log, .md) во встроенном окне.
    void openTextFile(const QString &path, bool startInEditMode = false) {
        if (inTrashView() || pathWithin(path, m_trash) || trashSubtreePath(m_root, path)) {
            showMessage(u8("Открытие и распаковка файлов в корзине недоступны"));
            return;
        }
        qint64 sizeBytes = 0;
        QString err;
        const TextInspectStatus status = inspectTextDocument(m_root, m_trash, path, sizeBytes, err);
        if (status == TextInspectError || status == TextInspectTooLarge) {
            showMessage(err);
            return;
        }
        if (status == TextInspectWarnLarge) {
            m_pendingTextFile = path;
            m_pendingDelete = 10;
            const QString kb = QString::number((sizeBytes + 1023) / 1024);
            showConfirmation(u8("Файл «%1» большой (%2 КБ).\nОткрытие может занять несколько секунд. Открыть?")
                             .arg(QFileInfo(path).fileName(), kb),
                             u8("Открыть"), u8("Отмена"));
            return;
        }
        openTextEditorConfirmed(path, startInEditMode);
    }

    void openTextEditorConfirmed(const QString &path, bool startInEditMode) {
        TextDocumentData doc;
        QString err;
        if (!loadTextDocument(m_root, m_trash, path, ALLOW_ADDS, m_allowKobo, doc, err)) {
            showMessage(err);
            return;
        }
        QPointer<KobrowseWindow> self(this);
        if (!ktext_open(this, m_root, m_trash, path, doc, ALLOW_ADDS, m_allowKobo, startInEditMode,
                        [self]() { if (self) self->load(); })) {
            showMessage(u8("Не удалось открыть текстовый редактор"));
        }
    }

    // Просмотр изображений стандартных форматов во встроенном полноэкранном окне.
    void openImageFile(const QString &path) {
        if (inTrashView() || pathWithin(path, m_trash) || trashSubtreePath(m_root, path)) {
            showMessage(u8("Открытие и распаковка файлов в корзине недоступны"));
            return;
        }
        QString err;
        if (!kimage_open(this, m_root, m_trash, path, &err)) {
            showMessage(err.isEmpty() ? u8("Не удалось открыть изображение") : err);
        }
    }

    // Открыть книгу. Окно менеджера сначала прячется (иначе останется поверх читалки);
    // при ошибке показывается снова с сообщением, при успехе — закрывается.
    void openFile(const QString &path) {
        if (inTrashView() || pathWithin(path, m_trash) || trashSubtreePath(m_root, path)) {
            showMessage(u8("Открытие и распаковка файлов в корзине недоступны"));
            return;
        }
        if (isTextFileName(path)) {
            openTextFile(path);
            return;
        }
        if (isImageFileName(path)) {
            openImageFile(path);
            return;
        }
        if (hasNoFileExtension(path)) {
            showMessage(KobrowseUi::extensionlessOpenHint());
            return;
        }
        if (!isBookFileName(path)) {
            showMessage(KobrowseUi::unsupportedFile());
            return;
        }
        const QString denial = bookOpenDenial();
        if (!denial.isEmpty()) { showMessage(denial); return; }
        hide();
        QString err;
        bool missingInLibrary = false;
        if (openBook(path, true, err, &missingInLibrary)) {
            close();
        } else {
            show();
            raise();
            showMessage(err);
            if (missingInLibrary && isBookFileName(path)) {
                m_pendingBookConfirmation = path;
                m_pendingDelete = 13;
                showConfirmation(err + u8("\nОбновить библиотеку и открыть книгу?"), u8("Обновить и открыть"));
            }
        }
    }
    void rescanAndOpenBook(const QString &path) {
        if (inTrashView() || pathWithin(path, m_trash) || trashSubtreePath(m_root, path)) {
            showMessage(u8("Открытие и распаковка файлов в корзине недоступны"));
            return;
        }
        const QString denial = bookOpenDenial();
        if (!denial.isEmpty()) { showMessage(denial); return; }
        hide();
        QPointer<KobrowseWindow> self(this);
        rescanLibraryAndOpenBook(path,
            [self]() {
                if (self) {
                    self->m_booksModified = false;
                    self->close();
                }
            },
            [self](const QString &err) {
                if (!self) return;
                self->show();
                self->raise();
                self->showMessage(err);
            });
    }

    // ----- экран «Настройки» -----
    QPushButton *makeButton(QHBoxLayout *row, const QFont &f, const char *text, int minH, int stretch) {
        auto *b = new QPushButton(this);
        b->setFocusPolicy(Qt::NoFocus);
        b->setMinimumHeight(minH);
        auto *bl = new QHBoxLayout(b);
        bl->setContentsMargins(0, 0, 0, 0);
        auto *face = new ButtonFace(I_NONE, u8(text), b);
        face->setFont(f);
        connect(b, &QPushButton::pressed, face, [face]() { face->update(); });
        connect(b, &QPushButton::released, face, [face]() { face->update(); });
        bl->addWidget(face);
        row->addWidget(b, stretch);
        return b;
    }

    // Кнопка «−»/«+» строки настроек. Номер строки и направление хранятся в свойствах:
    // их читает tapAt и вызывает stepSetting напрямую (сигнал clicked на e-ink не всегда доходит).
    QPushButton *makeStepButton(QHBoxLayout *row, const QFont &f, const char *text,
                                int h, int w, int idx, int dir) {
        auto *b = new SettingStepButton(u8(text), row->parentWidget());
        QFont sf = f;
        sf.setPixelSize(qMax(16, qMin(f.pixelSize() > 0 ? f.pixelSize() : 24, int(h * 0.55))));
        b->setFont(sf);
        b->setFocusPolicy(Qt::NoFocus);
        b->setMinimumHeight(h);
        b->setFixedWidth(w);
        b->setProperty("set_row", idx);
        b->setProperty("set_dir", dir);
        connect(b, &QPushButton::clicked, this, [this, idx, dir]() { stepSetting(idx, dir); });
        row->addWidget(b, 0);
        m_stepBtns << b;
        return b;
    }

    void buildSettings(const QFont &fText, const QFont &fBtn) {
        m_settings = new QWidget(this);
        QVBoxLayout *v = new QVBoxLayout(m_settings);
        v->setContentsMargins(0, 0, 0, 0); v->setSpacing(GAP);
        QHBoxLayout *header = new QHBoxLayout();
        QLabel *title = new QLabel(u8("Настройки"), m_settings);
        QFont titleFont = georgiaFont();
        titleFont.setPixelSize(fText.pixelSize());
        titleFont.setBold(true);
        QFont settingsTitleFont = titleFont;
        title->setObjectName(u8("settingsTitle")); title->setFont(settingsTitleFont);
        header->addWidget(title); header->addStretch(1);
        ChromeButton *closeSettings = new ChromeButton(I_CLOSE, QString(), m_settings);
        closeSettings->setIconScale(1.5);
        closeSettings->setObjectName(u8("closeSettings")); closeSettings->setAccessibleName(u8("Закрыть настройки"));
        const int headSize = qMax(48, qRound(72 * SCREEN_DPI / 300.0));
        closeSettings->setFixedSize(headSize, headSize); header->addWidget(closeSettings);
        connect(closeSettings, &QPushButton::clicked, [this]() { showSettings(false); });
        v->addLayout(header);
        QHBoxLayout *tabs = new QHBoxLayout();
        m_generalTab = makeButton(tabs, fBtn, "Общие", qMax(40, BTN_HEIGHT / 2), 1);
        m_fontTab = makeButton(tabs, fBtn, "Шрифты", qMax(40, BTN_HEIGHT / 2), 1);
        v->addLayout(tabs);
        connect(m_generalTab, &QPushButton::clicked, [this]() { setSettingsTab(0); });
        connect(m_fontTab, &QPushButton::clicked, [this]() { setSettingsTab(1); });

        m_settingsScroll = new QScrollArea(m_settings);
        m_settingsScroll->setWidgetResizable(true);
        m_settingsScroll->setFrameShape(QFrame::NoFrame);
        m_settingsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_settingsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QWidget *content = new QWidget(m_settingsScroll);
        QVBoxLayout *rows = new QVBoxLayout(content);
        const double sc = SCREEN_DPI / 300.0;
        const int controlInset = qMax(8, qRound(16 * sc));
        rows->setContentsMargins(controlInset, 0, controlInset, 0); rows->setSpacing(qMax(16, GAP * 2));
        const int rowH = qMax(48, qRound(80 * sc));
        m_fonts = filterSelectableListFonts(QFontDatabase().families());
        if (m_fonts.isEmpty()) m_fonts << QString();
        for (int i = 0; i < SET_COUNT; ++i) {
            m_setLabels << static_cast<QLabel *>(nullptr);
            m_switches << static_cast<SettingSwitch *>(nullptr);
            m_sliders << static_cast<SettingSlider *>(nullptr);
            m_settingRows << static_cast<QWidget *>(nullptr);
            m_settingLines << static_cast<QWidget *>(nullptr);
            m_minusBtns << static_cast<QPushButton *>(nullptr);
            m_plusBtns << static_cast<QPushButton *>(nullptr);
        }
        const char *headings[] = { "Файлы", "Корзина", "Поведение", "Открытие книг", "Индексация Kobo", "Отладка", "Список и текст" };
        for (int g = 0; g < GroupCount; ++g) {
            const SettingGroup group = static_cast<SettingGroup>(g);
            QWidget *block = new QWidget(content);
            QVBoxLayout *groupLayout = new QVBoxLayout(block);
            groupLayout->setContentsMargins(0, 0, 0, 0); groupLayout->setSpacing(qMax(2, GAP / 3));
            QWidget *body = new QWidget(block);
            QVBoxLayout *items = new QVBoxLayout(body);
            items->setContentsMargins(0, 0, 0, 0); items->setSpacing(qMax(4, qRound(6 * sc)));
            if (settingGroupAdvanced(group)) {
                QHBoxLayout *headingRow = new QHBoxLayout();
                QPushButton *expand = makeButton(headingRow, fBtn, headings[g], rowH, 1);
                m_advancedButtons[g] = expand;
                connect(expand, &QPushButton::clicked, [this, g]() {
                    m_groupExpanded[g] = !m_groupExpanded[g];
                    updateAdvancedGroup(static_cast<SettingGroup>(g));
                });
                groupLayout->addLayout(headingRow);
            } else {
                QLabel *heading = new QLabel(u8(headings[g]), block);
                heading->setWordWrap(true); heading->setFont(titleFont);
                heading->setMinimumHeight(rowH / 2);
                groupLayout->addWidget(heading);
            }
            for (int i = 0; i < SET_COUNT; ++i) {
                if (settingGroup(u8(SET_ITEMS[i].key)) != group) continue;
                QWidget *line = new QWidget(body);
                line->setMinimumHeight(rowH);
                QHBoxLayout *r = new QHBoxLayout(line);
                r->setContentsMargins(0, 0, 0, 0); r->setSpacing(qMax(4, qRound(10 * sc)));
                const QString settingLabel = u8(SET_ITEMS[i].key) == u8("archive_screenshots")
                    ? KobrowseUi::screenshotLabel() : u8(SET_ITEMS[i].label);
                QLabel *name = new QLabel(settingLabel, line);
                name->setFont(fText); name->setWordWrap(true); name->setMinimumWidth(0);
                name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                if (isFontSizeSetting(u8(SET_ITEMS[i].key))) {
                    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                    r->addWidget(name, 1);
                } else {
                    QVBoxLayout *textColumn = new QVBoxLayout(); textColumn->setContentsMargins(0, 0, 0, 0); textColumn->setSpacing(2);
                    textColumn->addWidget(name);
                    const QString key = u8(SET_ITEMS[i].key);
                    const QString hint = key == u8("allow_kobo_session") ? u8("Изменение системных файлов опасно; действует до выхода из Kobrowse.")
                        : key == u8("allow_adds_edit") ? u8("Изменение файлов приложений может нарушить их работу.")
                        : key == u8("show_hidden") ? u8("Показывать имена, начинающиеся с точки.")
                        : key == u8("trash_enabled") ? u8("При выключенной корзине файлы удаляются безвозвратно после подтверждения.")
                        : key == u8("archive_screenshots") ? KobrowseUi::screenshotHint()
                        : key == u8("use_native_keyboard") ? u8("Использовать клавиатуру Kobo в поиске и редакторе. Если выключено — клавиатура Kobrowse.")
                        : key == u8("open_books") ? u8("Открывать книги по нажатию в списке файлов и поиске.")
                        : key == u8("hide_kobo_images") ? u8("Не добавлять изображения (JPG, PNG, GIF, BMP, TIFF, WebP, SVG) в библиотеку Kobo; в Kobrowse они остаются видны.")
                        : key == u8("hide_kobo_text") ? u8("Не добавлять файлы .txt, .log, .md, .json, .ini и .conf в библиотеку Kobo; в Kobrowse они открываются редактором.")
                        : key == u8("hide_kobo_dotfiles") ? u8("Не сканировать скрытые папки и файлы .*, кроме .kobo, .kobo-* (включая .kobo-images) и .adobe-digital-editions; прямой доступ сохраняется.")
                        : key == u8("logging_enabled") ? u8("Журнал операций; старые записи могут содержать личные данные.")
                        : key == u8("screen_logging_enabled") ? u8("Записывает полные перерисовки областей Kobrowse и недавние действия в screen.log; системные окна не журналируются.")
                        : key == u8("sleep_logging_enabled") ? u8("Отдельный журнал сна; может содержать имена модулей. Включается независимо.") : QString();
                    if (!hint.isEmpty()) {
                        QLabel *description = new QLabel(hint, line); description->setWordWrap(true);
                        description->setMinimumWidth(0); description->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                        QFont descriptionFont = fText; descriptionFont.setPixelSize(qMax(12, FONT_MSG * 3 / 4 + ptToPx(2)));
                        description->setFont(descriptionFont); textColumn->addWidget(description);
                    }
                    r->addLayout(textColumn, 1);
                }
                QLabel *val = nullptr;
                SettingSwitch *toggle = nullptr;
                if (SET_ITEMS[i].type == S_BOOL) {
                    toggle = new SettingSwitch(line);
                    toggle->setFixedSize(qMax(55, qRound(120 * sc)), rowH);
                    toggle->setAccessibleName(settingLabel);
                    r->addWidget(toggle);
                    connect(toggle, &QPushButton::clicked, this, [this, i]() { stepSetting(i, 1); });
                } else if (isFontSizeSetting(u8(SET_ITEMS[i].key))) {
                    QHBoxLayout *controls = new QHBoxLayout();
                    controls->setContentsMargins(0, 0, 0, 0); controls->setSpacing(qMax(4, qRound(10 * sc)));
                    r->addLayout(controls, 2);
                    const int bw = qMax(48, qRound(72 * sc));
                    m_minusBtns[i] = makeStepButton(controls, fBtn, "−", rowH, bw, i, -1);
                    SettingSlider *slider = new SettingSlider(SET_ITEMS[i].lo, SET_ITEMS[i].hi, SET_ITEMS[i].step, line, sc);
                    slider->setAccessibleName(u8(SET_ITEMS[i].label)); m_sliders[i] = slider;
                    slider->changed = [this, i](double value) {
                        m_setVals[i] = QString::number(value, 'f', SET_ITEMS[i].dec); refreshSettings();
                    };
                    slider->finished = [this]() { saveSettings(); };
                    controls->addWidget(slider, 1);
                    m_plusBtns[i] = makeStepButton(controls, fBtn, "+", rowH, bw, i, +1);
                    val = name;
                }
                m_setLabels[i] = val; m_switches[i] = toggle;
                items->addWidget(line);
                if (SET_ITEMS[i].type == S_FONT) {
                    for (int n = 0; n < m_fonts.size(); ++n) {
                        const QString family = m_fonts[n];
                        QFont preview = family.isEmpty() ? font() : QFont(family);
                        preview.setPixelSize(fText.pixelSize());
                        SettingChoiceButton *button = new SettingChoiceButton(
                            family.isEmpty() ? u8("Kobo") : family, preview, true, body);
                        button->setObjectName(u8("fontChoice_%1").arg(n));
                        m_fontChoices << button;
                        items->addWidget(button);
                        connect(button, &QPushButton::clicked, [this, i, family]() {
                            if (m_setVals[i].compare(family, Qt::CaseInsensitive) == 0) return;
                            m_setVals[i] = family; refreshSettings(); saveSettings();
                        });
                    }
                }
                QFrame *separator = new QFrame(body); separator->setFrameShape(QFrame::HLine);
                separator->setFrameShape(QFrame::NoFrame);
                separator->setFixedHeight(qMax(1, qRound(1.5 * sc)));
                separator->setStyleSheet(u8("background:black;")); items->addWidget(separator);
                m_settingRows[i] = line; m_settingLines[i] = separator;
            }
            if (group == GroupFiles) {
                m_homeStatus = new QLabel(body);
                m_homeStatus->setFont(fText); m_homeStatus->setWordWrap(true);
                m_homeStatus->setTextFormat(Qt::PlainText); m_homeStatus->setMinimumWidth(0);
                m_homeStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                QHBoxLayout *actions = new QHBoxLayout(); actions->addWidget(m_homeStatus, 1);
                m_resetHomeButton = makeButton(actions, fBtn, "Сбросить домашнюю папку", rowH, 0);
                m_resetHomeButton->setMinimumWidth(QFontMetrics(fBtn).width(u8("Сбросить домашнюю папку")) + 2 * BTN_MARGIN + 8);
                connect(m_resetHomeButton, &QPushButton::clicked, [this]() {
                    m_resetHomeDraft = true; saveSettings(); updateHomeDraft();
                });
                items->addLayout(actions);
            } else if (group == GroupLogging) {
                QHBoxLayout *actions = new QHBoxLayout();
                QPushButton *clearLogs = makeButton(actions, fBtn, "Очистить журнал", rowH, 0);
                clearLogs->setObjectName(u8("settingsClearLog"));
                clearLogs->setFixedWidth(QFontMetrics(fBtn).width(u8("Очистить журнал")) + 2 * BTN_MARGIN + 8); actions->addStretch(1);
                connect(clearLogs, &QPushButton::clicked, [this]() {
                    m_pendingDelete = 3;
                    showConfirmation(u8("Очистить журналы Kobrowse? Это действие нельзя отменить."), u8("Очистить"));
                });
                items->addLayout(actions);
            }
            groupLayout->addWidget(body);
            m_groupBlocks[g] = block; m_groupBodies[g] = body;
            rows->addWidget(block);
            if (settingGroupAdvanced(group)) updateAdvancedGroup(group);
        }
        rows->addStretch(1);
        QHBoxLayout *resets = new QHBoxLayout();
        resets->setContentsMargins(controlInset, 0, controlInset, 0);
        m_resetTabButton = makeButton(resets, fBtn, "Сбросить общие настройки", rowH, 0);
        m_resetTabButton->setObjectName(u8("resetTab"));
        m_resetTabButton->setProperty("baseRowHeight", rowH);
        resets->addStretch(1);
        connect(m_resetTabButton, &QPushButton::clicked, [this]() {
            m_pendingDelete = 7; m_resetTabPending = m_currentSettingsTab;
            showConfirmation(m_currentSettingsTab == 0
                ? u8("Сбросить общие настройки? Редактирование .adds будет выключено.")
                : u8("Сбросить настройки шрифтов?"),
                u8("Сбросить"));
        });
        m_settingsScroll->setWidget(content); v->addWidget(m_settingsScroll, 1);
        m_settingsNotice = new FooterNotice(m_settings); m_settingsNotice->setFont(fText);
        m_settingsNotice->setFixedHeight(QFontMetrics(fText).lineSpacing() * 2 + 4);
        v->addWidget(m_settingsNotice); m_settingsNotice->hide();
        v->addLayout(resets);
        setSettingsTab(0);
        m_settings->hide();
    }

    void updateHomeDraft() {
        setButtonFace(m_resetHomeButton, I_NONE,
            m_resetHomeDraft ? u8("Сброс домашней: да") : u8("Сбросить домашнюю папку"));
        if (m_homeStatus) {
            const QString path = m_resetHomeDraft ? m_root : readHomeFolder(m_root, u8(KOBROWSE_HOME));
            m_homeStatus->setText((m_resetHomeDraft ? u8("После сохранения: ") : u8("Домашняя: ")) + path);
        }
    }

    void updateAdvancedGroup(SettingGroup group) {
        const int g = int(group);
        if (!settingGroupAdvanced(group) || !m_advancedButtons[g] || !m_groupBodies[g]) return;
        m_groupBodies[g]->setVisible(m_groupExpanded[g]);
        const QString title = u8("Дополнительно");
        setButtonFace(m_advancedButtons[g], I_NONE, (m_groupExpanded[g] ? u8("− ") : u8("+ ")) + title);
    }

    void updateResetGeometry() {
        if (!m_resetTabButton || !m_settingsScroll) return;
        ButtonFace *face = m_resetTabButton->findChild<ButtonFace *>();
        if (!face) return;
        const QFontMetrics fm(face->font());
        const int desired = qMax(fm.width(u8("Сбросить общие настройки")),
                                 fm.width(u8("Сбросить настройки шрифтов"))) + 2 * BTN_MARGIN + 8;
        const QMargins margins = m_settingsScroll->widget() && m_settingsScroll->widget()->layout()
            ? m_settingsScroll->widget()->layout()->contentsMargins() : QMargins();
        const int available = qMax(1, m_settingsScroll->viewport()->width() - margins.left() - margins.right());
        const int buttonWidth = qMin(desired, available);
        m_resetTabButton->setFixedWidth(buttonWidth);
        const int textHeight = fm.boundingRect(0, 0, qMax(1, buttonWidth - 2 * BTN_MARGIN), 10000,
                                               Qt::TextWordWrap | Qt::TextWrapAnywhere, face->text()).height();
        m_resetTabButton->setMinimumHeight(qMax(m_resetTabButton->property("baseRowHeight").toInt(), textHeight + 8));
    }

    void setSettingsTab(int tab) {
        m_currentSettingsTab = tab;
        if (m_resetTabButton) setButtonFace(m_resetTabButton, I_NONE, tab == 0
            ? u8("Сбросить общие настройки") : u8("Сбросить настройки шрифтов"));
        updateResetGeometry();
        for (int g = 0; g < GroupCount; ++g)
            m_groupBlocks[g]->setVisible(settingGroupTab(static_cast<SettingGroup>(g)) == tab);
        m_generalTab->setProperty("selectedTab", tab == 0); m_fontTab->setProperty("selectedTab", tab == 1);
        for (QWidget *face : m_generalTab->findChildren<QWidget *>()) face->update();
        for (QWidget *face : m_fontTab->findChildren<QWidget *>()) face->update();
        m_settingsScroll->verticalScrollBar()->setValue(0);
    }

    void showSettings(bool on) {
        screenTrace("action", "browser", on ? "open-settings" : "close-settings");
        if (on) {
            m_resetHomeDraft = false;
            updateHomeDraft();
            QJsonObject st;
            const bool configSafe = configRead(st, true);
            m_setVals.clear();
            for (int i = 0; i < SET_COUNT; ++i) {
                const QString key = u8(SET_ITEMS[i].key);
                QString v = key == u8("allow_kobo_session") ? (m_allowKobo ? u8("1") : u8("0")) : configSafe ? configValue(st, key, cfgDefault(key)).toString().trimmed()
                                       : cfgDefault(key);
                if (SET_ITEMS[i].type == S_BOOL && key != u8("allow_kobo_session")
                    && configSafe && configValue(st, key).type() == QVariant::Bool)
                    v = configValue(st, key).toBool() ? u8("1") : u8("0");
                if (key == u8("open_books") && configSafe)
                    v = bookOpenEnabledFor(configValue(st, key, cfgDefault(key))) ? u8("1") : u8("0");
                // Привести числовое значение к допустимым пределам
                if (SET_ITEMS[i].type == S_NUM) {
                    bool ok = false;
                    double x = QString(v).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
                    if (ok) {
                        const double c = qBound(SET_ITEMS[i].lo, x, SET_ITEMS[i].hi);
                        if (c != x) v = QString::number(c, 'f', SET_ITEMS[i].dec);
                    }
                }
                m_setVals << v;
            }
            m_initialSetVals = m_setVals;
            refreshSettings();
            setSettingsTab(false);
        }
        m_list->setVisible(!on);
        m_pathHeader->setVisible(!on);
        m_nav->setVisible(!on);
        m_toolbar->setVisible(!on);
        m_footerLine->setVisible(!on);
        m_info->hide(); m_operationInfo->hide();
        if (m_footerNotice) m_footerNotice->setMessage(QString());
        if (m_settingsNotice) { m_settingsNotice->setMessage(QString()); m_settingsNotice->hide(); }
        m_settings->setVisible(on);
        if (on) {
            if (m_menuRequested) {
                m_marked.clear(); m_selectionOrder.clear();
                m_deviceStatus->setSelectionCount(0);
                for (int i = 0; i < m_list->topLevelItemCount(); ++i)
                    setMarkedLook(m_list->topLevelItem(i), false);
                m_list->viewport()->update();
            }
            m_pendingRescanBook.clear();
            m_pendingOpenAsText.clear();
            m_menuRequested = false; m_actions->hide(); m_setGeom.start();
        } else {
            // A real viewport resize already schedules pagination in the event filter.
            updateActions();
        }
    }

    // Диагностика: геометрия строк настроек после раскладки (пишется в kobrowse.log).
    void logSettingsGeometry() {
        if (!m_settings || !m_settings->isVisible() || m_stepBtns.isEmpty()) return;
        klog(u8("settings geom: box %1x%2 at %3,%4, rows %5")
                 .arg(m_settings->width()).arg(m_settings->height())
                 .arg(m_settings->x()).arg(m_settings->y())
                 .arg(m_stepBtns.size() / 2));
        for (int i = 0; i + 1 < m_stepBtns.size(); i += 2) {
            const QRect a(m_stepBtns.at(i)->mapTo(this, QPoint(0, 0)), m_stepBtns.at(i)->size());
            const QRect b(m_stepBtns.at(i + 1)->mapTo(this, QPoint(0, 0)), m_stepBtns.at(i + 1)->size());
            klog(u8("settings row %1: - %2,%3 %4x%5 ; + %6,%7 %8x%9")
                     .arg(i / 2)
                     .arg(a.x()).arg(a.y()).arg(a.width()).arg(a.height())
                     .arg(b.x()).arg(b.y()).arg(b.width()).arg(b.height()));
        }
    }

    // Показать значения в читаемом виде
    void refreshSettings() {
        for (int i = 0; i < SET_COUNT; ++i) {
            const QString &v = m_setVals[i];
            QString shown = v;
            if (SET_ITEMS[i].type == S_BOOL) {
                const bool enabled = v.toDouble() != 0;
                const QString key = QString::fromLatin1(SET_ITEMS[i].key);
                shown = key == u8("trash_enabled")
                    ? (enabled ? u8("включена") : u8("отключена"))
                    : (key == u8("logging_enabled") || key == u8("sleep_logging_enabled") || key == u8("screen_logging_enabled"))
                        ? (enabled ? u8("включён") : u8("выключен"))
                        : key == u8("archive_screenshots")
                        ? KobrowseUi::screenshotState(enabled)
                    : key == u8("use_native_keyboard")
                            ? (enabled ? u8("системная") : u8("собственная"))
                        : key == u8("open_books")
                            ? (enabled ? u8("открывать") : u8("не открывать"))
                            : (key == u8("hide_kobo_images") || key == u8("hide_kobo_text") || key == u8("hide_kobo_dotfiles"))
                                ? (enabled ? u8("скрывать") : u8("не скрывать"))
                                : (enabled ? u8("показывать") : u8("скрывать"));
            }
            if (SET_ITEMS[i].type == S_FONT && v.isEmpty()) shown = u8("Kobo");
            if (SET_ITEMS[i].type == S_NUM) {
                const QString key = u8(SET_ITEMS[i].key);
                const bool autoZero = key == u8("key_font_pt") || key == u8("func_pt");
                const bool ptSetting = key == u8("list_pt") || key == u8("text_pt");
                shown = settingNumberDisplay(v, SET_ITEMS[i].lo, SET_ITEMS[i].hi, autoZero,
                                             ptSetting ? u8(" пт") : QString());
                bool valid = false;
                const double number = QString(v).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&valid);
                if (m_sliders[i]) m_sliders[i]->setValue(valid ? number : SET_ITEMS[i].lo);
                if (m_minusBtns[i]) m_minusBtns[i]->setEnabled(!valid || number > SET_ITEMS[i].lo);
                if (m_plusBtns[i]) m_plusBtns[i]->setEnabled(!valid || number < SET_ITEMS[i].hi);
            }
            if (m_setLabels[i]) {
                if (SET_ITEMS[i].type == S_NUM) {
                    const QString key = QString::fromLatin1(SET_ITEMS[i].key);
                    const QString suffix = (key == u8("list_pt") || key == u8("text_pt")) ? u8(" пт") : u8(" мс");
                    m_setLabels[i]->setText(u8(SET_ITEMS[i].label) + u8(": ") + v + suffix);
                } else m_setLabels[i]->setText(shown);

            }
            if (SET_ITEMS[i].type == S_FONT) {
                QString effectiveFont = v;
                if (effectiveFont.isEmpty() || effectiveFont.compare(u8("Kobo"), Qt::CaseInsensitive) == 0
                    || effectiveFont.compare(u8("Avenir"), Qt::CaseInsensitive) == 0) {
                    const QString def = defaultListFont();
                    if (!def.isEmpty() && (effectiveFont.isEmpty() || effectiveFont.compare(u8("Kobo"), Qt::CaseInsensitive) == 0
                                           || def.compare(u8("Avenir Next"), Qt::CaseInsensitive) == 0))
                        effectiveFont = def;
                }
                bool anySelected = false;
                for (int n = 0; n < m_fontChoices.size(); ++n) {
                    const bool match = m_fonts[n].compare(effectiveFont, Qt::CaseInsensitive) == 0;
                    m_fontChoices[n]->setSelected(match);
                    if (match) anySelected = true;
                }
                if (!anySelected && effectiveFont.isEmpty() && !m_fontChoices.isEmpty()) {
                    for (int n = 0; n < m_fontChoices.size(); ++n)
                        if (m_fonts[n].compare(font().family(), Qt::CaseInsensitive) == 0) {
                            m_fontChoices[n]->setSelected(true);
                            anySelected = true;
                            break;
                        }
                    if (!anySelected) m_fontChoices[0]->setSelected(true);
                }
            }
            if (m_switches[i]) m_switches[i]->setChecked(v.toDouble() != 0);
        }
    }

    // [−]/[+]: число на шаг в пределах; переключатель меняет логическое значение.
    void stepSetting(int i, int dir) {
        if (i < 0 || i >= SET_COUNT || i >= m_setVals.size()) return;
        const SetItem &it = SET_ITEMS[i];
        QString &v = m_setVals[i];
        const QString before = v;
        if (it.type == S_BOOL) {
            if ((QString::fromLatin1(it.key) == u8("allow_adds_edit") || QString::fromLatin1(it.key) == u8("allow_kobo_session")) && v.toDouble() == 0) {
                m_confirmSetting = i; m_pendingDelete = 8;
                refreshSettings(); // кнопка уже переключилась до сигнала clicked
                showConfirmation(QString::fromLatin1(it.key) == u8("allow_kobo_session")
                    ? u8("Разрешить изменение содержимого .kobo до выхода из Kobrowse? Это может повредить систему и библиотеку. Сначала создайте резервную копию.")
                    : u8("Разрешить изменение содержимого .adds? Это может повредить установленные приложения. Настройка применится сразу."),
                    u8("Разрешить"));
                return;
            }
            v = v.toDouble() != 0 ? u8("0") : u8("1");
        } else if (it.type == S_NUM) {
            bool ok = false;
            double x = QString(v).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
            if (!ok) x = cfgDefault(u8(it.key)).toDouble();
            x = qBound(it.lo, x + dir * it.step, it.hi);
            v = QString::number(x, 'f', it.dec);
        }
        klog(u8("settings step ") + u8(it.key));
        refreshSettings();
        if (v != before) saveSettings();
    }

    // Apply the saved draft in place, keeping navigation and clipboard.
    void saveSettings() {
        QStringList keys, values;
        for (int i = 0; i < SET_COUNT; ++i) {
            if (i >= m_initialSetVals.size() || m_setVals[i] != m_initialSetVals[i]) {
                if (u8(SET_ITEMS[i].key) != u8("allow_kobo_session")) {
                    keys << u8(SET_ITEMS[i].key); values << m_setVals[i];
                }
            }
        }
        const int screenshotChange = keys.indexOf(u8("archive_screenshots"));
        if (!keys.isEmpty() && !saveConfig(keys, values)) {
            errlog(u8("settings save failed"));
            m_setVals = m_initialSetVals; m_resetHomeDraft = false;
            refreshSettings(); updateHomeDraft(); showMessage(u8("Не удалось сохранить настройки")); return;
        }
        for (int i = 0; i < SET_COUNT; ++i)
            if (u8(SET_ITEMS[i].key) == u8("allow_kobo_session")) m_allowKobo = m_setVals[i] == u8("1");
        m_initialSetVals = m_setVals;
        const bool homeResetFailed = m_resetHomeDraft && !resetHomeFolder(m_root, u8(KOBROWSE_HOME));
        loadConfig();
        if (screenshotChange >= 0) {
            const bool enabled = g_screenshotsRequested;
            const bool applied = !usbPluggedInViewVisible() && (!enabled || g_originalScreenshotPath)
                && setNativeScreenshotsEnabled(enabled);
            g_redirectScreenshots.store(enabled && applied);
            g_screenshotRestorePending = !applied;
            if (!applied) {
                g_screenshotReadyTicks = g_screenshotRestoreAttempts = 0;
                g_screenshotRestoreDelay.restart();
            }
        }
        if (m_deviceStatus) m_deviceStatus->refresh();
        m_nativeBrightness.setLogger(isGeneralLoggingEnabled()
            ? std::function<void(const QString &)>([](const QString &message) { klog(message); })
            : std::function<void(const QString &)>());
        m_showHidden = SHOW_HIDDEN;
        m_holdTimer.setInterval(LONG_TAP_MS);
        QFont listFont = LIST_FONT.isEmpty() ? font() : QFont(LIST_FONT);
        listFont.setPixelSize(LIST_PX);
        m_list->setFont(listFont); m_fileDelegate->setListFont(listFont);
        m_columnHeader->setListFont(listFont);
        QFont actionFont = listFont; actionFont.setPixelSize(ptToPx(12));
        m_actions->setFont(actionFont);
        if (g_editor) g_editor->refreshConfiguredFont();
        m_resetHomeDraft = false; updateHomeDraft();
        clearSelection(); load();
        klog(u8("settings applied"));
        if (screenshotChange >= 0 && g_screenshotRestorePending)
            showMessage(KobrowseUi::screenshotUnavailable());
        if (homeResetFailed) {
            errlog(u8("settings home reset failed"));
            showMessage(u8("Настройки сохранены, но домашнюю папку сбросить не удалось"));
        }
    }

    void goUp() {
        if (m_path == m_root) return;
        QString parent = m_path == m_trash && safeLocalPath(m_root, m_trashReturn)
            && QFileInfo(m_trashReturn).isDir() ? m_trashReturn : QFileInfo(m_path).absolutePath();
        if (!parent.startsWith(m_root)) parent = m_root; // не выходим за корень
        m_path = parent;
        m_marked.clear(); m_selectionOrder.clear();
        load();
    }

    QString       m_root, m_trash, m_path, m_trashReturn, m_pendingZip, m_pendingRescanBook, m_pendingOpenAsText;
    std::vector<int> m_pageStarts;
    int m_pageIndex = 0;
    RowDelegate *m_fileDelegate = nullptr;
    QFrame *m_footerLine = nullptr;
    bool          m_showHidden;
    bool          m_allowKobo = false; // permission exists only for this window's lifetime
    NativeBrightness m_nativeBrightness;
    BrightnessBackend *m_brightnessBackend = nullptr;
    BrightnessGesture m_brightnessGesture;
    bool m_brightnessTracking = false, m_brightnessConsumed = false;
    int m_lastBrightness = -1;
    bool          m_rootDiagLogged = false;
    int           m_logLeft = LOG_EVENTS;
    QTimer        m_ensure, m_setGeom, m_holdTimer, m_pageTimer, m_workTimer;
    QWidget *m_workOverlay = nullptr;
    QWidget *m_workCard = nullptr;
    QLabel *m_workText = nullptr;
    QPushButton *m_workCancel = nullptr;
    bool m_busy = false;
    std::function<void()> m_work;
    QPointer<PasteRunner> m_paste;          // пакетное копирование/перенос в отдельном потоке
    QPointer<ZipCreateRunner> m_zip;        // создание и проверка ZIP в отдельном потоке
    QPointer<ZipExtractRunner> m_zipExtract; // проверка и распаковка ZIP в отдельном потоке
    int  m_busyTouches = 0;             // сколько пальцев на стекле во время работы
    bool m_cancelTouch = false;         // касание началось на кнопке отмены
    bool m_overlayHidePending = false;  // экран работы ждёт поднятия пальца
    CopyChunkHook m_pasteHook = nullptr; // тестовое замедление копирования
    ZipChunkHook  m_zipHook = nullptr;   // тестовое замедление создания ZIP
    ZipExtractChunkHook m_zipExtractHook = nullptr; // тестовое замедление распаковки ZIP
    QString       m_holdPath, m_operationDetail;
    QStringList   m_deleteSnapshot, m_restorePendingPaths;
    bool          m_restoreFolderPicker = false;
    bool          m_menuTouch = false;
    int           m_menuScrollStart = 0;
    QWidget *m_pickerShade = nullptr; // shared shade for confirmation dialogs
    bool          m_holdFired = false, m_holdBlank = false, m_menuRequested = false, m_swipeList = false;
    int           m_pendingDelete = 0, m_confirmSetting = -1;
    QPoint        m_pressPos;
    int           m_scrollStart = 0;
    bool          m_twoFinger = false, m_moved = false;
    QPointer<QPushButton> m_touchButton;
    bool m_buttonTouchCancelled = false;
    qreal         m_twoStartY = 0, m_twoCurrentY = 0;
    int           m_tapLog = LOG_TAPS;
    QString       m_lastMarked;
    QElapsedTimer m_press;
    QFont         m_bold;
    QSet<QString> m_marked;          // отмеченные пути (в текущей папке)
    QStringList m_selectionOrder;    // порядок выбора для имени архива
    QStringList   m_clip;            // буфер: пути для вставки
    bool          m_clipCut = false; // буфер «вырезан» (перенос) или «скопирован»
    QTreeWidget  *m_list = nullptr;
    QWidget *m_pathHeader = nullptr;
    BrowserColumnHeader *m_columnHeader = nullptr;
    QVector<QPushButton *> m_sortButtons;
    BrowserSort m_sort = SortName;
    bool m_sortAscending = true;
    QLabel       *m_info = nullptr;
    QTextEdit    *m_operationInfo = nullptr;
    bool          m_operationInfoTouch = false;
    int           m_operationInfoScrollStart = 0;
    BrowserPathLabel *m_pathLabel = nullptr;
    FooterNotice *m_footerNotice = nullptr, *m_settingsNotice = nullptr;
    DeviceStatusBar *m_deviceStatus = nullptr;
    QWidget      *m_settings = nullptr, *m_nav = nullptr, *m_toolbar = nullptr; // экран настроек; ряд навигации
    QList<QLabel *> m_setLabels;        // значения на экране настроек
    QList<QPushButton *> m_stepBtns;    // кнопки «−»/«+» по строкам: 0,1 — строка 0; 2,3 — строка 1 …
    QStringList   m_setVals, m_initialSetVals; // черновик и значения при открытии
    QStringList   m_fonts;              // гарнитуры для выбора
    QVector<SettingChoiceButton *> m_fontChoices;
    QTreeWidget  *m_actions = nullptr;
    QWidget      *m_confirm = nullptr;
    QLabel       *m_confirmText = nullptr;
    QPushButton  *m_confirmNo = nullptr;
    QPushButton  *m_confirmYes = nullptr;
    QString       m_pendingTextFile, m_pendingBookConfirmation;
    bool          m_booksModified = false;
    bool          m_openHideImages = true, m_openHideText = true, m_openHideDotfiles = true;
    ChromeButton *m_prev = nullptr, *m_next = nullptr;
    QPushButton *m_pageLabel = nullptr;
    QWidget *m_pagePad = nullptr;
    QString m_pageInput;
    FooterCountsButton *m_countLabel = nullptr;
    int m_fileCount = 0, m_dirCount = 0;
    QScrollArea *m_settingsScroll = nullptr;
    QWidget *m_groupBlocks[GroupCount] = {}, *m_groupBodies[GroupCount] = {};
    QPushButton *m_advancedButtons[GroupCount] = {};
    bool m_groupExpanded[GroupCount] = {};
    int m_currentSettingsTab = 0, m_resetTabPending = 0;
    QPushButton *m_generalTab = nullptr, *m_fontTab = nullptr;
    ChromeButton *m_trashButton = nullptr, *m_emptyTrashButton = nullptr;
    QPushButton *m_resetHomeButton = nullptr, *m_resetTabButton = nullptr;
    QLabel *m_homeStatus = nullptr;
    bool m_resetHomeDraft = false;
    QVector<QWidget *> m_settingRows, m_settingLines;
    QVector<QPushButton *> m_minusBtns, m_plusBtns;
    QVector<SettingSwitch *> m_switches;
    QVector<SettingSlider *> m_sliders;
    SettingSlider *m_activeSlider = nullptr;
    bool m_settingsTouch = false;
    int m_settingsScrollStart = 0;
};

// ---------- запуск окна ----------
static QPointer<KobrowseWindow> g_win;          // одно окно на всё время работы
static void browserClosed(QWidget *window) {
    if (g_win.data() != window) return;
    g_win.clear();
    if (g_editor) g_editor->close();
    if (g_imageViewer) g_imageViewer->close();
    if (g_search) g_search->close();
}
static void closeBrowserAfterBookOpen() {
    if (g_win) {
        g_win->close();
    }
}
static bool hideBrowserForBookRescan() {
    if (!g_win || !g_win->isVisible()) return false;
    g_win->hide();
    return true;
}
static void restoreBrowserAfterBookRescan(bool wasVisible) {
    if (wasVisible && g_win) { g_win->show(); g_win->raise(); }
}
static QFileSystemWatcher  *g_watch = nullptr;
static QTimer              *g_poll = nullptr;  // страховка: inotify на /tmp иногда молчит

// Signals and read-only queries do not replace Kobalt's NickelHook entries.
static QTimer *g_lifecycleClose = nullptr;
static QAction *g_usbPlugAction = nullptr;
static QAction *g_usbUnplugAction = nullptr;
static SleepLifecycle *g_sleepLifecycle = nullptr;
static QPointer<QObject> g_plugManager;
static QPointer<QObject> g_plugWorkflow;

static void closeForLifecycle(bool usbSignal = false);

static QTimer *ensureLifecycleCloseTimer() {
    if (!g_lifecycleClose) {
        g_lifecycleClose = new QTimer(QCoreApplication::instance());
        g_lifecycleClose->setSingleShot(true);
        g_lifecycleClose->setInterval(0);
        QObject::connect(g_lifecycleClose, &QTimer::timeout, []() { closeForLifecycle(true); });
    }
    return g_lifecycleClose;
}

static QAction *ensureUsbPlugAction() {
    if (!g_usbPlugAction && QCoreApplication::instance()) {
        g_usbPlugAction = new QAction(QCoreApplication::instance());
        QObject::connect(g_usbPlugAction, &QAction::triggered, []() {
            queueScreenshotRestore();
            closeForLifecycle(true);
        });
    }
    return g_usbPlugAction;
}

static void attachSleepWindow(QWidget *window) {
    if (!g_sleepLifecycle || !window) return;
    QObject *manager = nativePowerManager();
    const bool connected = g_sleepLifecycle->bind(manager);
    if (window == g_win.data()) {
        QPointer<KobrowseWindow> guarded = g_win;
        g_sleepLifecycle->attach(window, 0, [guarded]() { if (guarded) guarded->resumeDeferredWork(); });
    } else if (window == g_editor.data() || window == g_imageViewer.data()) {
        g_sleepLifecycle->attach(window, 2);
    } else {
        g_sleepLifecycle->attach(window, 1);
    }
    if (isSleepLoggingEnabled())
        sleeplog(connected ? u8("sleep: lifecycle connected")
                           : u8("sleep: lifecycle signals or native queries unavailable"));
}
static bool g_lifecycleStopLogged = false;
static void closeForLifecycle(bool usbSignal) {
    // При USB просим фоновые потоки остановиться в безопасной точке и закрываем
    // окна только после их выхода и очистки временных файлов. Сон обрабатывается
    // отдельно: сигнал лишь запрашивает отмену и не ждёт worker.
    const bool pasteActive = PasteRunner::activeJobs() > 0;
    const bool zipActive = ZipCreateRunner::activeJobs() > 0
                        || ZipExtractRunner::activeJobs() > 0;
    if (pasteActive || zipActive) {
        // Накопитель вот-вот будет передан: текущий неполный элемент или архив
        // не будет опубликован, уже завершённые элементы останутся. Записываем
        // в журнал только один раз за остановку, чтобы при включённом Авто USB
        // не переоткрывать файл на /mnt/onboard каждые 200 мс перед umount.
        PasteRunner::cancelAll();
        ZipCreateRunner::cancelAll();
        ZipExtractRunner::cancelAll();
        if (!usbSignal && !g_lifecycleStopLogged) {
            g_lifecycleStopLogged = true;
            klog(pasteActive ? u8("USB lifecycle: stopping paste before closing")
                             : u8("USB lifecycle: stopping zip before closing"));
        }
        QTimer *timer = ensureLifecycleCloseTimer();
        if (!timer->isActive()) timer->start(200);
        return;
    }
    g_lifecycleStopLogged = false;
    // Ждать больше нечего: снимаем взведённое ожидание и возвращаем нулевой
    // интервал для следующего вызова.
    if (g_lifecycleClose) {
        if (g_lifecycleClose->isActive()) g_lifecycleClose->stop();
        g_lifecycleClose->setInterval(0);
    }
    struct UsbLogSilenceGuard {
        bool active;
        explicit UsbLogSilenceGuard(bool enable) : active(enable) {
            if (active) g_usbClosingWindows.store(true);
        }
        ~UsbLogSilenceGuard() {
            if (active) g_usbClosingWindows.store(false);
        }
    } silenceLogs(usbSignal);
    if (!usbSignal && (g_editor || g_imageViewer || g_search || g_win)) klog(u8("USB lifecycle: closing windows"));
    if (g_editor) g_editor->close();
    if (g_imageViewer) g_imageViewer->close();
    if (g_search) g_search->close();
    if (g_win) g_win->close();
}
// Единственная точка создания службы сна. Тест вызывает её же, поэтому связка
// «сон → остановка пакета» проверяется без запуска всего плагина.
static void initSleepLifecycle() {
    if (g_sleepLifecycle) return;
    g_sleepLifecycle = new SleepLifecycle(queryNativeSleepView, QCoreApplication::instance());
    // Пробуждение отмечается даже без окон: иначе сон виден только началом, и
    // по журналу не сказать, сколько устройство проспало посреди работы Kobalt.
    g_sleepLifecycle->woke = []() {
        if (!g_redirectScreenshots.load()) queueScreenshotRestore();
        if (isSleepLoggingEnabled())
            sleeplog(u8("sleep: resumed; slots=%1; %2").arg(describeCanSuspendSlots()).arg(standbyState()));
    };
    g_sleepLifecycle->didRestore = []() {
        if (isSleepLoggingEnabled())
            sleeplog(u8("sleep: restored after native views closed; slots=%1").arg(describeCanSuspendSlots()));
    };
    g_sleepLifecycle->willSleep = []() {
        // Реальный уход в сон отмечается рядом с последним решением canSuspend:
        // так видно, спрашивал ли Nickel вообще и что ему ответили.
        if (isSleepLoggingEnabled()) {
            sleeplog(u8("sleep: aboutToSleep; slots=%1; %2")
                 .arg(describeCanSuspendSlots()).arg(standbyState()));
        }
        if (g_win) g_win->stopWorkForSleep();
    };
}
static bool g_sleepBindLogged = false;
static bool tryBindSleepLifecycle(bool logIfDeferred) {
    if (!g_logFlagsInitialized.load() && !usbPluggedInViewVisible())
        refreshCachedLogFlagsFromDisk();
    if (!g_sleepLifecycle) return false;
    if (g_sleepLifecycle->connected()) return true;
    const bool bound = g_sleepLifecycle->bind(nativePowerManager());
    if (bound || (logIfDeferred && !g_sleepBindLogged)) {
        if (bound) g_sleepBindLogged = true;
        if (isSleepLoggingEnabled()) {
            sleeplog(u8("standby: sleep signals=%1; build=%2; slots=%3")
                 .arg(bound ? u8("on") : u8("deferred"))
                 .arg(QString::fromLatin1(KOBROWSE_BUILD_NUMBER))
                 .arg(describeCanSuspendSlots()));
        }
    }
    return bound;
}
static void setupLifecycleSignals() {
    QAction *usbAction = ensureUsbPlugAction();
    typedef QObject *(*Manager)();
    Manager plug = nsym<Manager>("_ZN11PlugManager14sharedInstanceEv");
    QObject *p = plug ? plug() : nullptr;
    if (p && usbAction && p != g_plugManager) {
        g_plugManager = p;
        // AutoConnection вызывает слот синхронно на потоке GUI без постановки
        // в конец очереди событий, как делал QTimer::start().
        QObject::connect(p, SIGNAL(plugged()), usbAction, SLOT(trigger()), Qt::AutoConnection);
        if (!g_usbUnplugAction) {
            g_usbUnplugAction = new QAction(QCoreApplication::instance());
            QObject::connect(g_usbUnplugAction, &QAction::triggered, []() { queueScreenshotRestore(); });
        }
        if (p->metaObject()->indexOfSignal("unplugged()") >= 0)
            QObject::connect(p, SIGNAL(unplugged()), g_usbUnplugAction, SLOT(trigger()), Qt::AutoConnection);
    }
    // PlugWorkflowManager испускает aboutToConnect() перед передачей тома по USB
    // (и при диалоге, и при включённом Авто USB).
    Manager usbWorkflow = nsym<Manager>("_ZN19PlugWorkflowManager14sharedInstanceEv");
    QObject *usb = usbWorkflow ? usbWorkflow() : nullptr;
    if (usb && usbAction && usb != g_plugWorkflow) {
        g_plugWorkflow = usb;
        QObject::connect(usb, SIGNAL(aboutToConnect()), usbAction, SLOT(trigger()), Qt::AutoConnection);
    }
    // Fallback if a signal was missed, using the same optional Nickel queries as Kobalt.
    typedef bool (*Query)(const void *);
    Query usbVisible = nsym<Query>("_ZN19PlugWorkflowManager20pluggedInViewVisibleEv");
    if (usb && usbVisible && usbVisible(usb)) {
        if (!g_screenshotRestorePending) queueScreenshotRestore();
        closeForLifecycle(true);
    }
}

// Главное окно Nickel. MWC_currentView на главном экране может вернуть nullptr —
// тогда activeWindow() и, на крайний случай, любой видимый виджет верхнего уровня.
static QWidget *koboHostWindow() {
    QWidget *host = nullptr;
    if (MWC_sharedInstance && MWC_currentView) {
        if (MainWindowController *mwc = MWC_sharedInstance())
            if (QWidget *cv = MWC_currentView(mwc)) host = cv->window();
    }
    if (!host) host = QApplication::activeWindow();
    if (!host) {
        const QList<QWidget *> tops = QApplication::topLevelWidgets();
        for (int i = 0; i < tops.size(); ++i) {
            QWidget *w = tops.at(i);
            if (w->isVisible() && w->width() > 400 && w->height() > 300) { host = w; break; }
        }
    }
    return host;
}

static void kobrowse_open() {
    if (!enforceMinimumFirmware() || uninstallRequested(u8(KOBROWSE_ROOT))) return;
    if (g_win) {
        g_win->raise();
        if (g_editor) g_editor->raise();
        if (g_imageViewer) g_imageViewer->raise();
        if (g_search) g_search->raise();
        return;
    }

    // Главное окно Nickel: MWC → activeWindow → любой видимый виджет верхнего уровня
    QWidget *host = koboHostWindow();
    if (!host) { klog(u8("no host window")); return; }

    loadConfig();                     // kobrowse.json читается при каждом открытии
    setupLifecycleSignals();
    screenTrace("action", "browser", "open");
    g_win = new KobrowseWindow(host);
    // Hide without destroying the window; restore only after Nickel's sleep,
    // PIN and USB views are gone. Never replace Kobalt's lifecycle hooks.
    attachSleepWindow(g_win.data());
    g_win->setGeometry(host->rect()); // всё главное окно
    g_win->show();
    g_win->raise();
    klog(u8("window shown, host %1x%2, dpi %3").arg(host->width()).arg(host->height()).arg(SCREEN_DPI));
}

static void openNonBookSearchResult(QWidget *fallbackHost, const QString &path) {
    if (path.isEmpty()) return;
    KobrowseWindow *browser = g_win ? g_win.data()
        : (fallbackHost ? fallbackHost->findChild<KobrowseWindow *>() : nullptr);
    if (!browser) {
        kobrowse_open();
        browser = g_win.data();
    }
    if (browser) {
        browser->revealSearchResult(path);
        return;
    }
    const QFileInfo fi(path);
    if (fallbackHost && fi.isFile() && !fi.isSymLink()) {
        if (isTextFileName(path)) {
            TextDocumentData doc;
            QString err;
            if (loadTextDocument(u8(KOBROWSE_ROOT), u8(KOBROWSE_TRASH), path, ALLOW_ADDS, false, doc, err))
                ktext_open(fallbackHost, u8(KOBROWSE_ROOT), u8(KOBROWSE_TRASH), path, doc, ALLOW_ADDS, false, false);
        } else if (isImageFileName(path)) {
            QString err;
            kimage_open(fallbackHost, u8(KOBROWSE_ROOT), u8(KOBROWSE_TRASH), path, &err);
        }
    }
}

// Диагностика: раскладка строки по глифам — каким шрифтом на деле набран каждый кусок,
// позиция глифа (x), его шаг (a) и ширина рисунка (w). Шаг намного больше рисунка — «разрядка» в самом шрифте.
static QString diagRuns(const QString &text, const QFont &f) {
    QTextLayout tl(text, f);
    tl.beginLayout();
    QTextLine ln = tl.createLine();
    if (ln.isValid()) ln.setLineWidth(100000);
    tl.endLayout();
    QString s;
    const QList<QGlyphRun> runs = tl.glyphRuns();
    for (const QGlyphRun &r : runs) {
        const QRawFont rf = r.rawFont();
        if (!rf.isValid()) { s += u8("    run: (нет шрифта)\n"); continue; }
        const QVector<quint32> gi = r.glyphIndexes();
        const QVector<QPointF> pos = r.positions();
        const QVector<QPointF> adv = rf.advancesForGlyphIndexes(gi);
        s += u8("    run: ") + rf.familyName() + u8(" / ") + rf.styleName()
           + u8(" px=") + QString::number(rf.pixelSize()) + u8(" n=") + QString::number(gi.size()) + u8(" :");
        for (int i = 0; i < gi.size() && i < 24; ++i) {
            s += u8(" g") + QString::number(gi[i])
               + u8(" x") + QString::number(i < pos.size() ? qRound(pos[i].x()) : -1)
               + u8(" a") + QString::number(i < adv.size() ? qRound(adv[i].x()) : -1)
               + u8(" w") + QString::number(qRound(rf.boundingRect(gi[i]).width())) + u8(";");
        }
        s += u8("\n");
    }
    return s;
}

// Диагностика: та же строка, нарисованная обычным QPainter::drawText заданным шрифтом, — в PNG для сравнения
static void diagRender(const QString &path, const QString &text, const QFont &f) {
    const QFontMetrics fm(f);
    const int w = qMax(fm.width(text), fm.width(text.toUpper())) + 40;
    QImage img(qMax(w, 60), fm.height() + 20, QImage::Format_RGB32);
    img.fill(Qt::white);
    QPainter p(&img);
    p.setFont(f);
    p.setPen(Qt::black);
    p.drawText(20, 10 + fm.ascent(), text);
    p.end();
    img.save(path, "PNG");
}

// Диагностика шрифтов: какие гарнитуры знает Qt (и есть ли в них кириллица) и каким шрифтом
// на самом деле нарисованы видимые надписи Nickel с русским текстом.
// Запускается через DIAG_DELAY_MS после пункта меню — за это время можно открыть нужный экран
// (диалог, экран подключения USB). Результат — в /tmp/kobrowse_diag (на экране USB /mnt/onboard отключён);
// на диск его переносит пункт NickelMenu «Диагностика: сохранить».
static const int DIAG_DELAY_MS = 25000;
static QTimer *g_diagTimer = nullptr;
static void kobrowse_font_diag() {
    QString out;
    QFontDatabase db;
    out += u8("=== Гарнитуры (кириллица: + / -)\n");
    for (const QString &f : db.families()) {
        out += (db.writingSystems(f).contains(QFontDatabase::Cyrillic) ? u8("+ ") : u8("- ")) + f + u8("  [")
             + db.styles(f).join(u8(", ")) + u8("]\n");
    }
    out += u8("Подстановки для Avenir: ") + QFont::substitutes(u8("Avenir")).join(u8(", ")) + u8("\n");
    out += u8("\n=== Видимые надписи с кириллицей: класс | объект | запрошенный шрифт | фактический | px | разрядка | регистр | текст\n");
    QSet<QString> seen;
    // снимки надписей: .adds/kobrowse/diag/dNN_widget.png (как рисует Nickel), dNN_same.png (тот же шрифт, обычный
    // drawText), dNN_an.png («Avenir Next» напрямую)
    const QString shotDir = u8("/tmp/kobrowse_diag");
    QDir().mkpath(shotDir);
    {
        KobrowseDirBypassScope bypass;
        for (const QString &old : QDir(shotDir).entryList(QDir::Files)) QFile::remove(shotDir + u8("/") + old);
    }
    int shots = 0;
    for (QWidget *w : QApplication::allWidgets()) {
        if (!w->isVisible()) continue;
        QString text;
        const QVariant tv = w->property("text");
        if (tv.isValid()) text = tv.toString();
        if (text.isEmpty()) continue;
        bool cyr = false;
        for (const QChar &ch : text) if (ch.unicode() >= 0x400 && ch.unicode() < 0x500) { cyr = true; break; }
        if (!cyr) continue;
        const QFont f = w->font();
        const QFontInfo fi(f);
        const QString line = QString::fromLatin1(w->metaObject()->className()) + u8(" | ") + w->objectName()
            + u8(" | ") + f.family() + u8(" | ") + fi.family()
            + u8(" | ") + QString::number(f.pixelSize() > 0 ? f.pixelSize() : fi.pixelSize())
            + u8(" | ") + QString::number(f.letterSpacing()) + (f.letterSpacingType() == QFont::PercentageSpacing ? u8("%") : u8("px"))
            + u8(" | ") + QString::number(int(f.capitalization()))
            // каким шрифтом на деле набирается кириллица и латиница, ширины «Д» и «D»
            + u8(" | кир:") + QRawFont::fromFont(f, QFontDatabase::Cyrillic).familyName()
            + u8(" лат:") + QRawFont::fromFont(f, QFontDatabase::Latin).familyName()
            + u8(" wД=") + QString::number(QFontMetrics(f).width(QChar(0x0414)))
            + u8(" wD=") + QString::number(QFontMetrics(f).width(QLatin1Char('D')))
            // ширина всей строки (с шейпингом) против суммы ширин букв: если строка намного шире —
            // разрядку даёт набор строки, а не шрифт; плюс полное описание шрифта
            + [&]() -> QString {
                const QFontMetrics fm(f);
                const QString t = text.left(20);
                int sum = 0;
                for (const QChar &ch : t) sum += fm.width(ch);
                QFont an(u8("Avenir Next")); an.setPixelSize(f.pixelSize() > 0 ? f.pixelSize() : fi.pixelSize());
                return u8(" wStr=") + QString::number(fm.width(t)) + u8(" sum=") + QString::number(sum)
                     + u8(" wStr(AvenirNext)=") + QString::number(QFontMetrics(an).width(t))
                     + u8(" inFont(Д)=") + QString::number(fm.inFont(QChar(0x0414)))
                     + u8(" font=") + f.toString()
                     + u8(" strategy=") + QString::number(int(f.styleStrategy()))
                     + u8(" hinting=") + QString::number(int(f.hintingPreference()));
            }()
            + u8(" | ") + text.left(40).replace(QLatin1Char('\n'), QLatin1Char(' '));
        if (seen.contains(line)) continue;
        seen.insert(line);
        out += line + u8("\n");
        out += u8("    size=") + QString::number(w->width()) + u8("x") + QString::number(w->height())
             + u8(" kerning=") + QString::number(int(f.kerning())) + u8(" stretch=") + QString::number(f.stretch())
             + u8(" wordSp=") + QString::number(f.wordSpacing()) + u8(" exact=") + QString::number(int(fi.exactMatch()))
             + u8(" textFormat=") + w->property("textFormat").toString()
             + u8(" window=") + QString::fromLatin1(w->window()->metaObject()->className());
        if (text.size() > 40) out += u8("\n    text: ") + text.left(300).replace(QLatin1Char('\n'), QLatin1Char(' '));
        {
            QStringList props;
            for (const QByteArray &pn : w->dynamicPropertyNames())
                props << QString::fromLatin1(pn) + u8("=") + w->property(pn.constData()).toString();
            out += u8(" props: ") + props.join(u8(", ")) + u8("\n");
        }
        out += diagRuns(text.left(24), f);
        if (shots < 40) {
            const QString base = shotDir + u8("/d") + QString::number(shots).rightJustified(2, QLatin1Char('0'));
            w->grab().save(base + u8("_widget.png"), "PNG");
            diagRender(base + u8("_same.png"), text.left(40), f);
            out += u8("    png: ") + base + u8("_*.png\n");
            ++shots;
        }
        if (!w->styleSheet().isEmpty()) out += u8("    qss: ") + w->styleSheet().left(300).replace(QLatin1Char('\n'), QLatin1Char(' ')) + u8("\n");
    }
    const QString path = shotDir + u8("/fonts_diag.txt");
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        file.write(out.toUtf8());
        file.close();
    }
    ::sync();
    klog(u8("font diag written"));
}

// Проверка файлов-сигналов: вызывается из inotify и по таймеру-страховке,
// так как inotify на /tmp после долгого сна может не доставить событие.
static int g_sleepBindTicks = 0;
static void checkKobrowseTriggers() {
    if (g_win || g_search || g_editor || g_imageViewer
        || (g_screenshotsRequested && (!g_plugManager || !g_plugWorkflow))) setupLifecycleSignals();
    if (g_sleepLifecycle) {
        if (g_win || g_search || g_editor || g_imageViewer) {
            if (!g_sleepLifecycle->connected()) tryBindSleepLifecycle(false);
            g_sleepLifecycle->poll();
        } else if (!g_sleepLifecycle->connected() && ++g_sleepBindTicks >= 7) {
            g_sleepBindTicks = 0;
            if (!usbPluggedInViewVisible() && koboHostWindow())
                tryBindSleepLifecycle(false);
        }
    }
    if (QFile::exists(u8(KOBROWSE_TRIGGER))) { QFile::remove(u8(KOBROWSE_TRIGGER)); kobrowse_open(); }
    if (QFile::exists(u8(KSEARCH_TRIGGER))) { QFile::remove(u8(KSEARCH_TRIGGER)); ksearch_open(); }
    if (QFile::exists(u8(KOBROWSE_DIAG))) {
        QFile::remove(u8(KOBROWSE_DIAG));
        if (g_diagTimer) g_diagTimer->start();
    }
}

// Delay removal until NickelHook has restored its .failsafe library. Never
// treat an unavailable onboard directory as the user's uninstall request.
static QTimer *g_uninstallTimer = nullptr;
static void checkUninstallRequest() {
    const QString root = u8(KOBROWSE_ROOT);
    const QString plugin = u8("/usr/local/Kobo/imageformats/libkobrowse.so");
    struct stat onboard, parent;
    if (::stat(QFile::encodeName(root).constData(), &onboard) != 0
        || ::stat("/mnt", &parent) != 0 || onboard.st_dev == parent.st_dev
        || !uninstallRequested(root)) return;
    if (QFileInfo(plugin + u8(".failsafe")).exists() || !QFileInfo(plugin).exists()) return;
    if (g_uninstallTimer) g_uninstallTimer->stop();
    if (g_poll) g_poll->stop();
    if (g_watch) { delete g_watch; g_watch = nullptr; }
    closeForLifecycle(false);
    QString error;
    if (!cleanupAppInstall(root, plugin, error)) {
        nh_log("uninstall failed: %s", QFile::encodeName(error).constData());
        nh_dump_log();
    } else {
        ::sync();
        nh_log("uninstall complete; application data moved to trash");
    }
}

static void ensureUninstallTimerStarted(int intervalMs) {
    if (!QCoreApplication::instance()) return;
    if (!g_uninstallTimer) {
        g_uninstallTimer = new QTimer(QCoreApplication::instance());
        QObject::connect(g_uninstallTimer, &QTimer::timeout, []() { checkUninstallRequest(); });
    }
    if (!g_uninstallTimer->isActive() || g_uninstallTimer->interval() > intervalMs) {
        g_uninstallTimer->setInterval(intervalMs);
        g_uninstallTimer->start();
    }
}

static bool enforceMinimumFirmware() {
    const QString root = u8(KOBROWSE_ROOT);
    QByteArray rawVersion;
    const FirmwareStatus status = checkOnboardFirmware(root, &rawVersion);
    if (status != FirmwareUnsupported) return true;
    errlog(u8("unsupported firmware (%1); minimum supported is 4.38.21908 — scheduling automatic uninstall")
           .arg(QString::fromLatin1(rawVersion.trimmed())));
    nh_log("unsupported firmware (%s); minimum 4.38.21908 required; scheduling uninstall",
           rawVersion.trimmed().constData());
    nh_dump_log();
    QString reqErr;
    if (!requestAppUninstall(root, &reqErr)) {
        nh_log("failed to request auto-uninstall: %s", QFile::encodeName(reqErr).constData());
        nh_dump_log();
    }
    if (g_poll) g_poll->stop();
    if (g_watch) { delete g_watch; g_watch = nullptr; }
    closeForLifecycle(false);
    ensureUninstallTimerStarted(2000);
    checkUninstallRequest();
    return false;
}

// Вызывается один раз при загрузке плагина в Nickel
static int kobrowse_init() {
    if (!usbPluggedInViewVisible()) refreshCachedLogFlagsFromDisk();
    QFile::remove(u8(KOBROWSE_TRIGGER)); // убрать старый сигнал, если остался
    QFile::remove(u8(KSEARCH_TRIGGER));
    QFile::remove(u8(KOBROWSE_DIAG));
    if (!QCoreApplication::instance()) {
        nh_log("no QApplication at init, trigger disabled");
        return 0;
    }
    if (!enforceMinimumFirmware()) {
        return 0;
    }
    if (uninstallRequested(u8(KOBROWSE_ROOT))) {
        ensureUninstallTimerStarted(15000);
        nh_log("uninstall requested; waiting for library failsafe");
        return 0;
    }
    ensureStandbyHook();
    ensureNickelIndexFilterHooks();
    initSleepLifecycle();
    if (isSleepLoggingEnabled()) {
        sleeplog(u8("standby: plugin loaded; build=%1; slots=%2")
             .arg(QString::fromLatin1(KOBROWSE_BUILD_NUMBER))
             .arg(describeCanSuspendSlots()));
    }
    ensureLifecycleCloseTimer();
    ensureUsbPlugAction();
    QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, []() { closeForLifecycle(false); });
    // Не дёргаем ленивые синглтоны Nickel синхронно внутри dlopen imageformats:
    // привязываем сигналы сна и USB в цикле событий после завершения старта.
    QTimer *startupBind = new QTimer(QCoreApplication::instance());
    startupBind->setSingleShot(true);
    startupBind->setInterval(1500);
    QObject::connect(startupBind, &QTimer::timeout, [startupBind]() {
        startupBind->deleteLater();
        if (!enforceMinimumFirmware() || uninstallRequested(u8(KOBROWSE_ROOT))) return;
        setupLifecycleSignals();
        tryBindSleepLifecycle(true);
        g_screenshotConfigPending = true;
    });
    startupBind->start();
    // inotify на /tmp — основной путь; таймер раз в 700 мс — страховка от пропущенного сигнала
    g_watch = new QFileSystemWatcher(QStringList() << u8("/tmp"));
    QObject::connect(g_watch, &QFileSystemWatcher::directoryChanged,
                     [](const QString &) { checkKobrowseTriggers(); });
    g_poll = new QTimer();
    g_poll->setInterval(700);
    QObject::connect(g_poll, &QTimer::timeout, []() {
        checkKobrowseTriggers();
        if (g_screenshotConfigPending && !usbPluggedInViewVisible()) {
            g_screenshotConfigPending = false;
            QJsonObject config;
            if (!g_screenshotsRequested && configRead(config, true)
                && configOptionEnabledDefault(config, u8("archive_screenshots"), false)) {
                g_screenshotsRequested = true;
                queueScreenshotRestore();
            }
        }
        if (!g_screenshotRestorePending || (g_screenshotsRequested && !g_originalScreenshotPath)) return;
        if (usbPluggedInViewVisible()) { g_screenshotReadyTicks = 0; return; }
        // Wait for several consecutive polls after USB/startup, then retry
        // only on a bounded cadence if Nickel is not yet ready.
        if (++g_screenshotReadyTicks < 3 || g_screenshotRestoreDelay.elapsed() < 2000) return;
        g_screenshotReadyTicks = 0;
        g_screenshotRestoreDelay.restart();
        if (setNativeScreenshotsEnabled(g_screenshotsRequested)) {
            g_screenshotRestorePending = false;
            g_redirectScreenshots.store(g_screenshotsRequested);
            for (QWidget *widget : QApplication::allWidgets()) {
                if (widget->objectName() != QLatin1String("kobrowseDeviceStatus")) continue;
                if (auto status = dynamic_cast<DeviceStatusBar *>(widget)) status->refreshScreenshot();
            }
        } else if (++g_screenshotRestoreAttempts >= 8) {
            g_screenshotRestorePending = false;
            klog(KobrowseUi::screenshotUnavailable());
        }
    });
    g_poll->start();
    g_diagTimer = new QTimer();
    g_diagTimer->setSingleShot(true);
    g_diagTimer->setInterval(DIAG_DELAY_MS);
    QObject::connect(g_diagTimer, &QTimer::timeout, []() { kobrowse_font_diag(); });
    nh_log("watching %s", KOBROWSE_TRIGGER);
    return 0;
}

// ---------- запрет автоматического standby на время файловой операции ----------

// Kobalt перехватывает PowerManager::canSuspend тем же NickelHook, а тот не
// связывает хуки: nh_dlhook записывает в GOT-слот адрес перехватчика и отдаёт
// исходную функцию из dlsym, игнорируя того, кто стоял в слоте раньше. Чтобы
// не снимать чужую защиту, слот читается до патча (только чтение), и его
// прежний владелец вызывается из нашего хука — Kobalt или другой плагин,
// независимо от порядка загрузки и без привязки к именам его символов.
typedef bool (*CanSuspendFn)(void *);

// Кто именно позвал наш хук: Nickel напрямую (мы — голова цепочки) или Kobalt
// сверху (тогда его решение окончательное). Без этого по журналу не отличить
// «Kobalt в цепочке» от «Kobalt вообще не перехватил символ».
static ModuleRange g_nickelRange = { 0, 0 };
static ModuleRange g_kobaltRange = { 0, 0 };

static const char *callerModule(const void *address) {
    return callerModuleFromRanges(address, g_nickelRange, g_kobaltRange);
}

// Хук может быть вызван не из того потока, где ставился, поэтому указатель
// цепочки — атомарный: чтение в хуке не должно видеть полузаписанное значение.
static std::atomic<CanSuspendFn> canSuspendChain(nullptr); // кого зовёт наш хук дальше
static std::atomic<bool> canSuspendChainForeign(false);    // в цепочке чужой хук, а не Nickel
static bool standbyHookInstalled = false;
// Диагностика: решение хука нужно сопоставлять с реальным сном и с работой
// Kobalt. Без неё гонку «разрешение выдано до старта работы» не отличить от
// обхода проверки со стороны Nickel.
static std::atomic<int> canSuspendCalls(0);
static std::atomic<long long> canSuspendDecisionMs(-1);
static std::atomic<int> canSuspendDecision(-1);   // 1 — разрешено, 0 — запрещено
static std::atomic<int> canSuspendAnswer(-1);     // что ответила предыдущая функция
static std::atomic<int> canSuspendFrom(-1);       // 0 — Nickel, 1 — Kobalt, 2 — прочий

// Сводка последнего решения для строки о реальном уходе в сон.
static QString standbyState() {
    const int calls = canSuspendCalls.load();
    if (calls <= 0) return u8("canSuspend не вызывался ни разу");
    const long long at = canSuspendDecisionMs.load(), now = StandbyGuard::nowMs();
    const long long age = (at > 0 && now >= at) ? now - at : -1;
    const int fromKind = canSuspendFrom.load();
    const QString from = fromKind == 0 ? QString::fromLatin1("nickel")
                       : fromKind == 1 ? QString::fromLatin1("kobalt") : QString::fromLatin1("other");
    return u8("canSuspend: вызовов %1, последний %2 мс назад (вызвал %3): %4 (дальше по цепочке %5, держателей %6)")
        .arg(calls).arg(age).arg(from)
        .arg(canSuspendDecision.load() > 0 ? u8("разрешено") : u8("запрещено"))
        .arg(canSuspendAnswer.load() > 0 ? u8("разрешено") : u8("запрещено"))
        .arg(StandbyGuard::holders());
}

extern "C" __attribute__((visibility("default"))) bool kobrowse_can_suspend(void *manager) {
    const char *from = callerModule(__builtin_return_address(0));
    const CanSuspendFn chain = canSuspendChain.load();
    const bool previous = chain ? chain(manager) : true;
    const bool allow = StandbyGuard::allowSuspend(previous);
    // Наш собственный вердикт (без ответа цепочки): по журналу видно, кто из
    // двоих сказал «нельзя» — мы или чужой хук ниже по цепочке.
    const bool ours = StandbyGuard::allowSuspend(true);
    canSuspendDecisionMs.store(StandbyGuard::nowMs());
    canSuspendDecision.store(allow ? 1 : 0);
    canSuspendAnswer.store(previous ? 1 : 0);
    canSuspendFrom.store(!std::strcmp(from, "nickel") ? 0 : (!std::strcmp(from, "kobalt") ? 1 : 2));
    const int call = canSuspendCalls.fetch_add(1) + 1;
    // Не читаем /mnt/onboard из хука canSuspend: проверяем только кэш в памяти.
    if (isSleepLoggingEnabled(false)) {
        sleeplog(u8("standby: canSuspend #%1 -> %2; from=%3 chain=%4 ours=%5 answered %6; holders=%7 held=%8 ms")
             .arg(call).arg(allow ? u8("allow") : u8("deny")).arg(from)
             .arg(canSuspendChainForeign.load() ? u8("foreign hook") : u8("native"))
             .arg(ours ? u8("allow") : u8("deny"))
             .arg(previous ? u8("allow") : u8("deny"))
             .arg(StandbyGuard::holders()).arg(StandbyGuard::heldMs()));
    }
    return allow;
}

extern "C" void *nh_dlhook(void *, const char *, void *);

static const char *const kCanSuspendSymbol = "_ZN12PowerManager10canSuspendEv";
// Исходная функция Nickel: по ней отличаем «в слоте сам Nickel» от чужого хука.
static void *g_nativeCanSuspend = nullptr;

// Кто стоял в слоте до нас: без этого «chain=foreign hook» не отличить от
// собственной копии плагина, загруженной дважды, и от чужого плагина.
static QString describeOwner(void *owner) {
    const std::string text = describeSlotOwnerStd(owner, g_nativeCanSuspend);
    return QString::fromLatin1(text.c_str());
}

// Слот GOT модуля libnickel и его диапазон адресов — по адресу функции.
static void **canSuspendObjectSlot(void *nativeFunction) {
    const CanSuspendObjectQuery query = lookupCanSuspendSlot(nativeFunction, kCanSuspendSymbol);
    if (query.found) g_nickelRange = query.nickelRange;
    if (query.kobaltFound) g_kobaltRange = query.kobaltRange;
    return query.slot;
}

static QString describeCanSuspendSlots() {
#ifdef KOBROWSE_SETTINGS_TEST
    ++g_testSlotScans;
#endif
    const std::string text = describeCanSuspendSlotsStd(
        kCanSuspendSymbol, reinterpret_cast<void *>(kobrowse_can_suspend),
        g_nativeCanSuspend, &g_kobaltRange);
    return QString::fromLatin1(text.c_str());
}

// Резерв, если слот прочитать не удалось: экспортированные точки входа Kobalt
// (`kobalt_*`); его внутренние символы скрыты флагами видимости.
static CanSuspendFn findKobaltHook() {
    const char *paths[] = { "/usr/local/Kobo/imageformats/libkobalt.so", "libkobalt.so" };
    for (const char *path : paths) {
        void *handle = dlopen(path, RTLD_LAZY | RTLD_NOLOAD);
        if (!handle) continue;
        if (void *entry = dlsym(handle, "kobalt_can_suspend"))
            return reinterpret_cast<CanSuspendFn>(entry);
        dlclose(handle);
    }
    return nullptr;
}

// Ставится при загрузке и повторно перед каждой операцией: порядок загрузки
// плагинов не определён, и Kobalt мог перехватить символ после нас.
// Повторный вызов nh_dlhook безопасен: он снова пишет наш адрес в слот.
static void ensureStandbyHook() {
    // Имя файла на прошивке — libnickel.so.1; dlopen по soname тоже работает.
    const char *names[] = { "libnickel.so.1.0.0", "libnickel.so.1" };
    void *lib = nullptr;
    for (const char *name : names) {
        lib = dlopen(name, RTLD_LAZY | RTLD_NOLOAD);
        if (lib) break;
    }
    if (!lib) {
        if (!standbyHookInstalled && isSleepLoggingEnabled(false))
            sleeplog(u8("standby: libnickel not loaded; no hook"));
        return;
    }
    // Модуль и его GOT-слот ищем по адресу самой функции: имя файла ненадёжно.
    void *nativeFunction = dlsym(lib, kCanSuspendSymbol);
    if (nativeFunction) g_nativeCanSuspend = nativeFunction;
    void **slot = nativeFunction ? canSuspendObjectSlot(nativeFunction) : nullptr;
    if (!slot && !standbyHookInstalled && isSleepLoggingEnabled(false))
        sleeplog(u8("standby: canSuspend slot not found; only dlsym chaining"));
    void *owner = slot ? *slot : nullptr;  // кто владел слотом до нас
    if (owner == reinterpret_cast<void *>(kobrowse_can_suspend)) {
        // Слот уже наш. Повторный nh_dlhook ничего не добавляет, а раньше
        // сбрасывал собранную цепочку к исходной функции Nickel: следующий
        // вызов canSuspend обходил Kobalt, и его защита молча исчезала.
        dlclose(lib);
        return;
    }
    void *previous = nh_dlhook(lib, kCanSuspendSymbol,
                               reinterpret_cast<void *>(kobrowse_can_suspend));
    dlclose(lib);
    if (!previous) {
        if (!standbyHookInstalled && isSleepLoggingEnabled(false))
            sleeplog(u8("standby: canSuspend not found; no hook"));
        return;
    }
    CanSuspendFn native = reinterpret_cast<CanSuspendFn>(previous);
    g_nativeCanSuspend = previous;
    CanSuspendFn current = canSuspendChain.load();
    CanSuspendFn chain = reinterpret_cast<CanSuspendFn>(hookChainAfterPatch(
            owner, reinterpret_cast<void *>(kobrowse_can_suspend), previous,
            reinterpret_cast<void *>(current)));
    if (chain == native && !slot) {
        // Слот прочитать не удалось — не оставляем чужую защиту снятой.
        if (CanSuspendFn kobalt = findKobaltHook()) chain = kobalt;
    }
    canSuspendChain.store(chain);
    canSuspendChainForeign.store(chain != native);
    if (!standbyHookInstalled) {
        standbyHookInstalled = true;
        if (isSleepLoggingEnabled(false)) {
            sleeplog(u8("standby: hook installed; chain=%1; owner=%2; slots=%3")
                 .arg(chain == native ? u8("native") : u8("foreign hook"))
                 .arg(describeOwner(owner)).arg(describeCanSuspendSlots()));
        }
    } else if (chain != current && isSleepLoggingEnabled(false)) {
        sleeplog(u8("standby: chain changed -> %1; owner=%2; slots=%3")
             .arg(chain == native ? u8("native") : u8("foreign hook"))
             .arg(describeOwner(owner)).arg(describeCanSuspendSlots()));
    }
}

// Удаление инициируется отсутствием установленного маркера в kobrowse_init.
// NickelHook xflag не используется: он удаляет библиотеку до проверки данных.
// failsafe: если Nickel упадёт в первые 10 с после старта, плагин отключится сам.
static struct nh_info kobrowse_info = {
    .name           = "kobrowse",
    .desc           = "File manager for Kobo",
    .uninstall_flag = nullptr,
    .uninstall_xflag = nullptr,
    .failsafe_delay = 10,
};

// A C-linkage symbol with the same C++ QString return ABI and explicit this
// argument as ScreenshotMaker::fileName(). The native function still owns the
// counter; Nickel checks existence and saves using the returned path.
extern "C" __attribute__((visibility("default"))) QString kobrowse_screenshot_path(void *maker) {
    const QString original = g_originalScreenshotPath ? g_originalScreenshotPath(maker) : QString();
    return screenshotPathInFolder(original, u8(KOBROWSE_ROOT), g_redirectScreenshots.load());
}

static struct nh_hook kobrowse_hook[] = {
    { .sym = "_ZN15ScreenshotMaker8fileNameEv", .sym_new = "kobrowse_screenshot_path",
      .lib = "libnickel.so.1.0.0", .out = nh_symoutptr(g_originalScreenshotPath),
      .desc = "Optional native screenshot directory", .optional = true },
    {0},
};
static struct nh_dlsym kobrowse_dlsym[] = {
    { .name = "_ZN20MainWindowController14sharedInstanceEv",
      .out = nh_symoutptr(MWC_sharedInstance), .desc = "", .optional = true },
    { .name = "_ZNK20MainWindowController11currentViewEv",
      .out = nh_symoutptr(MWC_currentView), .desc = "", .optional = true },
    {0},
};

NickelHook(
    .init  = &kobrowse_init,
    .info  = &kobrowse_info,
    .hook  = kobrowse_hook,
    .dlsym = kobrowse_dlsym,
    .uninstall = nullptr,
)
