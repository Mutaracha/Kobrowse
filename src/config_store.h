#ifndef KOBROWSE_CONFIG_STORE_H
#define KOBROWSE_CONFIG_STORE_H

#include "file_policy.h"
#include "settings_model.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QVariant>

namespace KobrowseConfig {

struct KeyDefault { const char *key, *def; };

inline const KeyDefault *knownKeys(int &count) {
    static const KeyDefault keys[] = {
        {"ui_language", "auto"}, {"list_pt", "8.5"},
        {"text_pt", "10.0"},
        {"list_font", "Avenir"},
        {"long_tap_ms", "450"},
        {"allow_adds_edit", "0"},
        {"trash_enabled", "1"},
        {"logging_enabled", "0"},
        {"screen_logging_enabled", "0"},
        {"sleep_logging_enabled", "0"},
        {"show_hidden", "1"},
        {"archive_screenshots", "0"},
        {"use_native_keyboard", "1"},
        {"open_books", "1"},
        {"hide_kobo_images", "1"},
        {"hide_kobo_text", "1"},
        {"hide_kobo_dotfiles", "1"},
    };
    count = int(sizeof keys / sizeof *keys);
    return keys;
}

inline QString defaultValue(const QString &key, const QString &listFont) {
    if (key == QLatin1String("list_font")) return listFont;
    int count = 0;
    const KeyDefault *keys = knownKeys(count);
    for (int i = 0; i < count; ++i)
        if (key == QLatin1String(keys[i].key)) return QString::fromLatin1(keys[i].def);
    return QString();
}

struct Store {
    QString root, json;
    QString (*listFont)();
    bool read(QJsonObject &out, bool initialize) const;
    bool save(const QStringList &keys, const QStringList &values, QJsonObject &saved) const;

private:
    bool readDocument(QJsonObject &out, bool allowMissing) const;
};

inline bool validKobrowseConfigObject(const QJsonObject &root) {
    if (!root.contains(QString::fromLatin1("kobrowse"))) return true;
    if (!root.value(QString::fromLatin1("kobrowse")).isObject()) return false;
    const QJsonObject kb = root.value(QString::fromLatin1("kobrowse")).toObject();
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
inline bool normalizeGroupedKobrowseSettings(QJsonObject &kb, QString (*listFont)()) {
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
    int count = 0;
    const KeyDefault *keys = knownKeys(count);
    for (int i = 0; i < count; ++i) {
        const QString k = QString::fromLatin1(keys[i].key);
        const char *gName = settingGroupJsonName(settingGroup(k));
        if (!gName) continue;
        const QString gKey = QString::fromLatin1(gName);
        QJsonObject gObj = kb.value(gKey).toObject();
        if (!gObj.contains(k)) {
            if (kb.contains(k) && !kb.value(k).isObject()) {
                QJsonValue migratedVal = kb.value(k);
                if (k == QString::fromLatin1("open_books") && migratedVal.isString()
                    && migratedVal.toString().trimmed().toLower() == QString::fromLatin1("auto"))
                    migratedVal = QString::fromLatin1("1");
                gObj.insert(k, migratedVal);
            } else {
                gObj.insert(k, defaultValue(k, k == QLatin1String("list_font") ? listFont() : QString()));
            }
            changed = true;
        } else if (k == QString::fromLatin1("open_books") && gObj.value(k).isString()
                   && gObj.value(k).toString().trimmed().toLower() == QString::fromLatin1("auto")) {
            gObj.insert(k, QString::fromLatin1("1"));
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

inline bool writeConfigDocument(const QString &jsonPath, const QJsonObject &config) {
    QSaveFile output(jsonPath);
    if (!output.open(QIODevice::WriteOnly)) return false;
    const QByteArray bytes = QJsonDocument(config).toJson(QJsonDocument::Indented);
    return output.write(bytes) == bytes.size() && output.commit();
}

inline QVariant configValue(const QJsonObject &config, const QString &key, const QVariant &fallback = QVariant()) {
    const QJsonObject kb = config.value(QString::fromLatin1("kobrowse")).toObject();
    if (const char *gName = settingGroupJsonName(settingGroup(key))) {
        const QJsonObject gObj = kb.value(QString::fromLatin1(gName)).toObject();
        if (gObj.contains(key)) return gObj.value(key).toVariant();
    }
    return (kb.contains(key) && !kb.value(key).isObject()) ? kb.value(key).toVariant() : fallback;
}

// Only a genuinely absent file may be initialized; invalid JSON stays intact.
inline bool Store::readDocument(QJsonObject &out, bool allowMissing) const {
    if (!safeLocalPath(root, json, true)) return false;
    QFile f(json);
    if (!f.open(QIODevice::ReadOnly)) {
        if (!allowMissing || QFileInfo(json).exists() || QFileInfo(json).isSymLink()) return false;
        out = QJsonObject();
        return true;
    }
    const QByteArray data = f.readAll();
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &error);
    if (f.error() != QFile::NoError || error.error != QJsonParseError::NoError || !doc.isObject()
        || !validKobrowseConfigObject(doc.object())) return false;
    out = doc.object();
    return true;
}

inline bool Store::read(QJsonObject &out, bool initialize) const {
    if (!readDocument(out, initialize)) return false;
    if (!initialize) return true;
    QJsonObject kb = out.value(QString::fromLatin1("kobrowse")).toObject();
    if (!normalizeGroupedKobrowseSettings(kb, listFont)) return true;
    out.insert(QString::fromLatin1("kobrowse"), kb);
    return writeConfigDocument(json, out);
}

inline bool Store::save(const QStringList &keys, const QStringList &vals, QJsonObject &saved) const {
    if (keys.size() != vals.size()) return false;
    QJsonObject config;
    if (!readDocument(config, true)) return false;
    const QJsonObject original = config;
    QJsonObject kb = config.value(QString::fromLatin1("kobrowse")).toObject();
    normalizeGroupedKobrowseSettings(kb, listFont);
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
    config.insert(QString::fromLatin1("kobrowse"), kb);
    if (!safeLocalPath(root, json, true)) return false;
    if (config != original && !writeConfigDocument(json, config)) return false;
    saved = config;
    return true;
}
inline bool configOptionEnabled(const QJsonObject &config, const QString &key) {
    const QVariant val = configValue(config, key, 0);
    if (val.type() == QVariant::Bool) return val.toBool();
    bool ok = false;
    const double num = val.toString().trimmed().toDouble(&ok);
    return ok ? (num != 0.0) : val.toBool();
}
inline bool configOptionEnabledDefault(const QJsonObject &config, const QString &key, bool defaultValue) {
    const QVariant val = configValue(config, key);
    if (!val.isValid()) return defaultValue;
    if (val.type() == QVariant::Bool) return val.toBool();
    bool ok = false;
    const double num = val.toString().trimmed().toDouble(&ok);
    return ok ? (num != 0.0) : defaultValue;
}
inline double boundedNumber(const QJsonObject &config, const char *key, double fallback, double lo, double hi) {
    bool ok = false;
    const QVariant value = configValue(config, QString::fromLatin1(key));
    const double v = value.type() == QVariant::Bool ? (ok = true, value.toBool() ? 1.0 : 0.0)
        : value.toString().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
    return (ok && v >= lo && v <= hi) ? v : fallback;
}

} // namespace KobrowseConfig
#endif
