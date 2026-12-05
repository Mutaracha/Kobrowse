#ifndef KOBROWSE_FIRMWARE_VERSION_H
#define KOBROWSE_FIRMWARE_VERSION_H

#include <QByteArray>
#include <QList>
#include <QtGlobal>

inline bool parseKoboFirmwareVersion(const QByteArray &version, qulonglong (&part)[3]) {
    const QList<QByteArray> fields = version.trimmed().split(',');
    if (fields.size() < 3) return false;
    const QList<QByteArray> numbers = fields.at(2).trimmed().split('.');
    if (numbers.size() != 3) return false;

    for (int i = 0; i < 3; ++i) {
        const QByteArray &text = numbers.at(i);
        if (text.isEmpty()) return false;
        for (char c : text) if (c < '0' || c > '9') return false;
        bool ok = false;
        part[i] = text.toULongLong(&ok);
        if (!ok) return false;
    }
    return true;
}

// Minimum supported Kobo firmware version: 4.38.21908 (3rd field of /.kobo/version).
inline bool minimumFirmwareSupported(const QByteArray &version) {
    qulonglong part[3] = { 0, 0, 0 };
    if (!parseKoboFirmwareVersion(version, part)) return false;
    return part[0] > 4 || (part[0] == 4
        && (part[1] > 38 || (part[1] == 38 && part[2] >= 21908)));
}

#endif
