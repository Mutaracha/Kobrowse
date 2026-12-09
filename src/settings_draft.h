#ifndef KOBROWSE_SETTINGS_DRAFT_H
#define KOBROWSE_SETTINGS_DRAFT_H

#include <QStringList>

struct SettingsChanges {
    QStringList keys, values;
    bool sessionChanged = false;

    template <typename Write>
    bool persist(Write write) const { return keys.isEmpty() || write(keys, values); }
};

inline SettingsChanges settingsChanges(const QStringList &keys, const QStringList &before,
                                       const QStringList &draft) {
    SettingsChanges changes;
    for (int i = 0; i < qMin(keys.size(), draft.size()); ++i) {
        if (i < before.size() && before[i] == draft[i]) continue;
        if (keys[i] == QLatin1String("allow_kobo_session")) changes.sessionChanged = true;
        else { changes.keys << keys[i]; changes.values << draft[i]; }
    }
    return changes;
}
#endif
