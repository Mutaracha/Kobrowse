#ifndef KOBROWSE_NATIVE_SCREENSHOT_SETTINGS_H
#define KOBROWSE_NATIVE_SCREENSHOT_SETTINGS_H

#include <QString>
#include <QVariant>
#include <dlfcn.h>
#include <cstddef>

// Narrow adapter to Nickel's persistent FeatureSettings section. Unlike a
// write to the INI file, the native setter also updates Nickel's cached value.
// No NickelMenu command, firmware offsets, or vtable replacement are needed.
inline bool setNativeScreenshotsEnabled(bool enabled) {
    using CurrentDevice = const void *(*)();
    using Construct = void (*)(void *, const void *, bool);
    using Destroy = void (*)(void *);
    using Save = void (*)(void *, const QLatin1String &, const QString &, const QVariant &, bool);
    const auto current = reinterpret_cast<CurrentDevice>(dlsym(RTLD_DEFAULT, "_ZN6Device16getCurrentDeviceEv"));
    const auto construct = reinterpret_cast<Construct>(dlsym(RTLD_DEFAULT, "_ZN8SettingsC1ERK6Deviceb"));
    const auto destroy = reinterpret_cast<Destroy>(dlsym(RTLD_DEFAULT, "_ZN8SettingsD1Ev"));
    const auto save = reinterpret_cast<Save>(dlsym(RTLD_DEFAULT,
        "_ZN8Settings20saveSettingInSectionERK13QLatin1StringRK7QStringRK8QVariantb"));
    if (!current || !construct || !destroy || !save) return false;
    const void *device = current();
    if (!device) return false;
    // Oversized aligned storage for the opaque Settings object. This is a
    // private ABI: the actual call must be checked on device.
    alignas(std::max_align_t) unsigned char storage[256] = {};
    construct(storage, device, false);
    save(storage, QLatin1String("FeatureSettings"), QStringLiteral("Screenshots"), QVariant(enabled), false);
    destroy(storage);
    return true;
}
#endif
