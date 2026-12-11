#ifndef KOBROWSE_SETTINGS_MODEL_H
#define KOBROWSE_SETTINGS_MODEL_H
#include <QCoreApplication>
#include <QString>
#include <QStringList>
#include <QtGlobal>

enum SettingGroup {
    GroupFiles, GroupTrash, GroupBehavior, GroupBooks, GroupIndexing, GroupLogging, GroupListFont,
    GroupCount, GroupUnknown = -1
};
inline const char *settingGroupJsonName(SettingGroup group) {
    switch (group) {
    case GroupFiles:    return "files";
    case GroupTrash:    return "trash";
    case GroupBehavior: return "behavior";
    case GroupBooks:    return "books";
    case GroupIndexing: return "indexing";
    case GroupLogging:  return "logging";
    case GroupListFont: return "fonts";
    default:            return nullptr;
    }
}
inline SettingGroup settingGroup(const QString &key) {
    struct Mapping { const char *key; SettingGroup group; };
    static const Mapping map[] = {
        {"show_hidden", GroupFiles}, {"allow_adds_edit", GroupFiles}, {"allow_kobo_session", GroupFiles}, {"trash_enabled", GroupTrash},
        {"long_tap_ms", GroupBehavior}, {"use_native_keyboard", GroupBehavior}, {"keyboard_default_language", GroupBehavior}, {"archive_screenshots", GroupBehavior},
        {"open_books", GroupBooks},
        {"hide_kobo_images", GroupIndexing}, {"hide_kobo_text", GroupIndexing}, {"hide_kobo_dotfiles", GroupIndexing},
        {"logging_enabled", GroupLogging},
        {"sleep_logging_enabled", GroupLogging}, {"screen_logging_enabled", GroupLogging},
        {"ui_language", GroupListFont}, {"list_pt", GroupListFont}, {"text_pt", GroupListFont}, {"list_font", GroupListFont}
    };
    for (const Mapping &m : map) if (key == QLatin1String(m.key)) return m.group;
    return GroupUnknown;
}
inline int settingGroupTab(SettingGroup group) {
    if (group >= GroupFiles && group <= GroupLogging) return 0;
    if (group == GroupListFont) return 1;
    return -1;
}
inline bool settingGroupAdvanced(SettingGroup) { return false; }
inline QString settingNumberDisplay(const QString &value, double lo, double hi, bool autoZero, const QString &suffix = QString()) {
    bool ok = false;
    const double number = QString(value).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
    const QString shown = autoZero && ok && number == 0 ? QCoreApplication::translate("KobrowseSettings", "Авто") : value;
    return shown + suffix + QLatin1Char('\n') + QString::number(lo, 'g', 6)
        + QChar(0x2013) + QString::number(hi, 'g', 6);
}
inline void resetSettingsDraft(const QStringList &keys, const QStringList &defaults,
                               QStringList &values, int tab) {
    const int count = qMin(keys.size(), qMin(defaults.size(), values.size()));
    for (int i = 0; i < count; ++i) {
        const int itemTab = settingGroupTab(settingGroup(keys[i]));
        if (itemTab >= 0 && (tab == -1 || itemTab == tab)) values[i] = defaults[i];
    }
}
#endif
