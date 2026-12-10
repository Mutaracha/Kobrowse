#ifndef KOBROWSE_BOOTSTRAP_API_H
#define KOBROWSE_BOOTSTRAP_API_H

#include <QString>

// Shared only between the loader and payload built for the same Kobo Qt ABI.
// Change both the entry point and filename for an incompatible revision.
#define KOBROWSE_CORE_PATH "/mnt/onboard/.adds/kobrowse/lib/libkobrowse-core-v1.so"
using KobrowseScreenshotPath = QString (*)(void *);
struct KobrowseHostV1 {
    void (*log)(const char *, ...);
    void (*dumpLog)();
    void *(*hook)(void *, const char *, void *);
    KobrowseScreenshotPath originalScreenshot;
};
using KobrowseStartV1 = KobrowseScreenshotPath (*)(const KobrowseHostV1 *);

#endif
