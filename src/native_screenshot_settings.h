#ifndef KOBROWSE_NATIVE_SCREENSHOT_SETTINGS_H
#define KOBROWSE_NATIVE_SCREENSHOT_SETTINGS_H

#include <QString>
#include <QVariant>
#include <dlfcn.h>
#include <cstddef>
#include <cstring>

// Use the same FeatureSettings dispatch as NickelMenu's nickel_setting action.
// Generic Settings dispatch can resolve sectionName() to InvalidSection.
inline bool setNativeScreenshotsEnabled(bool enabled) {
    using CurrentDevice = const void *(*)();
    using Construct = void (*)(void *, const void *, bool);
    using Destroy = void (*)(void *);
    using Save = void (*)(void *, const QString &, const QVariant &, bool);
    using Get = QVariant (*)(void *, const QString &, const QVariant &);
    const auto current = reinterpret_cast<CurrentDevice>(dlsym(RTLD_DEFAULT, "_ZN6Device16getCurrentDeviceEv"));
    const auto construct = reinterpret_cast<Construct>(dlsym(RTLD_DEFAULT, "_ZN8SettingsC1ERK6Deviceb"));
    const auto destroy = reinterpret_cast<Destroy>(dlsym(RTLD_DEFAULT, "_ZN8SettingsD1Ev"));
    const auto save = reinterpret_cast<Save>(dlsym(RTLD_DEFAULT,
        "_ZN8Settings11saveSettingERK7QStringRK8QVariantb"));
    const auto get = reinterpret_cast<Get>(dlsym(RTLD_DEFAULT, "_ZN8Settings10getSettingERK7QStringRK8QVariant"));
    const auto base = static_cast<const char *>(dlsym(RTLD_DEFAULT, "_ZTV8Settings"));
    const auto feature = static_cast<const char *>(dlsym(RTLD_DEFAULT, "_ZTV15FeatureSettings"));
    if (!current || !construct || !destroy || !save || !get || !base || !feature) return false;
    const void *device = current();
    if (!device) return false;
    // Oversized aligned storage for the opaque Settings object. This is a
    // private ABI: the actual call must be checked on device.
    alignas(std::max_align_t) unsigned char storage[256] = {};
    construct(storage, device, false);
    const char *original = nullptr;
    std::memcpy(&original, storage, sizeof(original));
    if (original != base + 2 * sizeof(void *)) {
        destroy(storage);
        return false;
    }
    const char *featureDispatch = feature + 2 * sizeof(void *);
    const auto selectFeature = [&]() { std::memcpy(storage, &featureDispatch, sizeof(featureDispatch)); };
    const QString key = QStringLiteral("Screenshots");
    selectFeature();
    bool active = get(storage, key, QVariant(false)).toBool();
    if (active != enabled) {
        selectFeature();
        save(storage, key, QVariant(enabled), false);
        selectFeature();
        active = get(storage, key, QVariant(false)).toBool();
    }
    std::memcpy(storage, &original, sizeof(original));
    destroy(storage);
    return active == enabled;
}
#endif
