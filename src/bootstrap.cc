#include "bootstrap_api.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QTimer>
#include <NickelHook.h>
#include <dlfcn.h>
#include <atomic>
#include <sys/stat.h>

extern "C" void *nh_dlhook(void *, const char *, void *);

static KobrowseScreenshotPath originalPath = nullptr;
static std::atomic<KobrowseScreenshotPath> activePath{nullptr};

extern "C" __attribute__((visibility("default"))) QString kobrowse_bootstrap_screenshot_path(void *maker) {
    if (auto path = activePath.load()) return path(maker);
    return originalPath ? originalPath(maker) : QString();
}

static void startPayload() {
    const QString path = QString::fromLatin1(KOBROWSE_CORE_PATH);
    QFile source(path);
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || !source.open(QIODevice::ReadOnly)) {
        nh_log("bootstrap: cannot open %s", KOBROWSE_CORE_PATH);
        return;
    }
    // Keep executable mappings off the exported USB volume. Publish updates
    // by renaming a complete file, not by overwriting the installed inode.
    struct stat st;
    if (fstat(source.handle(), &st) != 0 || !S_ISREG(st.st_mode)
        || st.st_size <= 0 || st.st_size > 32 * 1024 * 1024) {
        nh_log("bootstrap: invalid payload size or type");
        return;
    }
    QTemporaryFile stage(QStringLiteral("/tmp/kobrowse-core-XXXXXX"));
    if (!stage.open()) {
        nh_log("bootstrap: cannot stage payload");
        return;
    }
    qint64 remaining = st.st_size;
    while (remaining > 0) {
        const QByteArray chunk = source.read(qMin<qint64>(remaining, 128 * 1024));
        if (chunk.isEmpty() || stage.write(chunk) != chunk.size()) {
            nh_log("bootstrap: incomplete payload copy");
            return;
        }
        remaining -= chunk.size();
    }
    if (!source.read(1).isEmpty() || source.error() != QFile::NoError || !stage.flush()) {
        nh_log("bootstrap: failed to finish payload copy");
        return;
    }
    source.close();
    // glibc rejects opening executable mappings through a writable descriptor
    // on some filesystems; close the staging file before loading it.
    stage.close();
    void *handle = dlopen(QFile::encodeName(stage.fileName()).constData(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        nh_log("bootstrap: dlopen: %s", dlerror());
        return;
    }
    auto start = reinterpret_cast<KobrowseStartV1>(dlsym(handle, "kobrowse_start_v1"));
    if (!start) {
        nh_log("bootstrap: missing v1 entry point");
        dlclose(handle);
        return;
    }
    const KobrowseHostV1 host = { nh_log, nh_dump_log, nh_dlhook, originalPath };
    // Hooks and Qt callbacks may outlive this function. Never dlclose after
    // calling the entry point. QTemporaryFile unlinks the staged file.
    activePath.store(start(&host));
}

static int bootstrapInit() {
    if (auto *app = QCoreApplication::instance())
        QTimer::singleShot(0, app, [] { startPayload(); });
    else
        nh_log("bootstrap: no Qt application");
    return 0;
}

static struct nh_info kobrowse_info = {
    .name = "kobrowse",
    .desc = "Kobrowse bootstrap",
    .failsafe_delay = 10,
};
static struct nh_hook hooks[] = {
    { .sym = "_ZN15ScreenshotMaker8fileNameEv", .sym_new = "kobrowse_bootstrap_screenshot_path",
      .lib = "libnickel.so.1.0.0", .out = nh_symoutptr(originalPath), .optional = true },
    {0},
};
NickelHook(.init = &bootstrapInit, .info = &kobrowse_info, .hook = hooks)
