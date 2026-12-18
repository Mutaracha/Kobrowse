#define KOBROWSE_FILE_FAILURE_TEST
#include "../src/browser_commands.h"
#include "../src/browser_clipboard.h"
#include "../src/browser_pages.h"
#include "../src/browser_selection.h"
#include "../src/browser_listing.h"
#include "../src/screenshot_restore.h"
#include "../src/config_store.h"
#include "../src/file_search.h"
#include "../src/file_policy.h"
#include "../src/file_dates.h"
#include "../src/file_mutations.h"
#include "../src/pagination.h"
#include "../src/home_folder.h"
#include "../src/file_kind.h"
#include "../src/zip_path_manifest.h"
#include "../src/paste_batch.h"
#include "../src/trash_view_state.h"
#include "../src/text_document.h"
#include <QCoreApplication>
#include <QFile>
#include <QBuffer>
#include <QTemporaryDir>
#include <QTextStream>
#include <unistd.h>
#include <fcntl.h>
#include <utime.h>
#include <time.h>
#include <cstdlib>

static void require(bool condition, const char *message) {
    if (!condition) { QTextStream(stderr) << "FAIL: " << message << "\n"; ::exit(1); }
}
struct FakeRestoreClock {
    static qint64 now;
    qint64 started = 0;
    void start() { started = now; }
    void restart() { start(); }
    qint64 elapsed() const { return now - started; }
};
qint64 FakeRestoreClock::now = 0;

static void testScreenshotRestore() {
    using Restore = ScreenshotRestore<FakeRestoreClock>;
    Restore startup;
    startup.prepareStartup(true, true);
    require(startup.pending() && startup.routeEnabled() && !startup.redirecting(),
            "reboot routes already-enabled native screenshots before the native retry confirms the switch");
    startup.configure(true);
    require(startup.routeEnabled(), "opening Kobrowse does not clear startup routing");
    startup.queue();
    require(startup.routeEnabled(), "lifecycle requeue cannot discard prepared boot routing");
    for (int attempt = 0; attempt < 8; ++attempt) {
        FakeRestoreClock::now += 2000;
        for (int tick = 0; tick < 3; ++tick)
            startup.poll(true, [] { return false; }, [](bool) { return false; });
        require(startup.routeEnabled(), "native retry failure does not disable archive of existing captures");
    }
    require(!startup.pending(), "native retries still stop after exhaustion");
    startup.queue();
    startup.prepareStartup(true, false);
    require(!startup.routeEnabled() && startup.pending(), "unusable startup destination waits for recovery");
    startup.prepareStartup(true, true);
    startup.configure(false);
    require(!startup.routeEnabled() && !startup.pending(), "disabling cancels boot routing and retries");
    Restore restore;
    bool usb = false, success = true, lastEnabled = false;
    int calls = 0, usbChecks = 0;
    const auto tick = [&](int ms, bool hook = true) {
        FakeRestoreClock::now += ms;
        return restore.poll(hook, [&]() { ++usbChecks; return usb; }, [&](bool enabled) {
            ++calls; lastEnabled = enabled; return success;
        });
    };
    restore.queue();
    require(!restore.pending() && !restore.redirecting(), "disabled archive ignores a restore request");
    for (int i = 0; i < 20; ++i) require(tick(700) == Restore::Result::Idle, "disabled restore remains idle");
    require(usbChecks == 0 && calls == 0, "idle recovery does not query Nickel or apply settings");
    restore.configure(true);
    require(restore.pending() && !restore.redirecting(), "configured archive waits for native restoration");
    tick(3000, false);
    require(usbChecks == 0, "missing screenshot hook does not query Nickel");
    tick(1); tick(1);
    usb = true;
    tick(1);
    usb = false;
    tick(1); tick(1);
    require(calls == 0, "USB resets ready polls and missing hooks do not count");
    require(tick(1) == Restore::Result::Applied && calls == 1 && lastEnabled && restore.redirecting(),
            "third ready poll restores archive and enables redirect");
    restore.queue();
    require(!restore.redirecting(), "a new native lifecycle immediately suspends redirect");
    tick(100); tick(100); tick(100);
    require(calls == 1, "three fast polls do not bypass the minimum delay");
    success = false;
    for (int i = 0; i < 8; ++i) {
        auto result = tick(2000);
        require(result == (i == 7 ? Restore::Result::Exhausted : Restore::Result::Idle), "restore has a bounded retry budget");
        tick(0); tick(0);
    }
    require(calls == 9 && !restore.pending() && !restore.redirecting(), "exhausted retry stays stopped");
    restore.configure(false);
    restore.settingsApplied(false);
    restore.configure(false); // Reloading disabled settings must not cancel a pending native disable.
    success = true;
    tick(700, false); tick(700, false);
    require(tick(700, false) == Restore::Result::Applied && calls == 10 && !lastEnabled && !restore.redirecting(),
            "retry can disable native screenshots even without a path hook");
}

static void writeFile(const QString &path, const QByteArray &data) {
    QFile f(path);
    require(f.open(QIODevice::WriteOnly), "create fixture");
    require(f.write(data) == data.size(), "write fixture");
}
static void testBrowserCommands() {
    using namespace BrowserMenu;
    using namespace BrowserCommands;
    Context context{{}, {}, "/selected", true, false, false};
    require(resolve(ActDelete, context).kind == Kind::Trash, "enabled trash routes ordinary deletion to trash");
    context.insideTrashPath = true;
    require(resolve(ActDelete, context).kind == Kind::Delete, "deletion inside trash requests permanent confirmation");
    context.insideTrashPath = false;
    context.trashEnabled = false;
    require(resolve(ActDelete, context).kind == Kind::Delete, "disabled trash requests permanent confirmation");
    require(resolve(ActOpenAsText, context).path == "/selected", "text command uses single selection as fallback");
    context.pendingText = "/pending";
    require(resolve(ActOpenAsText, context).path == "/pending" && resolve(ActClose, context).kind == Kind::None,
            "pending text takes priority and closing its menu preserves selection");
    context.pendingText.clear();
    require(resolve(ActRescanOpen, context).kind == Kind::None && resolve(ActClose, context).kind == Kind::ClearSelection,
            "missing book cannot rescan and ordinary menu close clears marks");
    context.pendingBook = "/book.epub";
    require(resolve(ActRescanOpen, context).kind == Kind::RescanOpen && resolve(ActRescanOpen, context).path == context.pendingBook,
            "rescan retains the book path from the action snapshot");
    context.restorePicker = true;
    require(resolve(ActClose, context).kind == Kind::ReopenPickerMenu && resolve(-1, context).kind == Kind::None,
            "picker close reopens the menu and unknown actions are ignored");
}

static void testBrowserClipboard() {
    const QStringList source = QStringList() << "/root/old" << "/root/old/child" << "/root/older";
    BrowserClipboard clipboard;
    clipboard.replace(source, false);
    clipboard.finishPaste({});
    require(clipboard.paths() == source, "copy retains all clipboard paths after paste");
    clipboard.renameTree("/root/old", "/root/new");
    require(clipboard.paths() == (QStringList() << "/root/new" << "/root/new/child" << "/root/older"),
            "rename updates the subtree without matching sibling prefixes");
    clipboard.removeTree("/root/new");
    require(clipboard.paths() == (QStringList() << "/root/older"), "removing a subtree retains unrelated paths");
    clipboard.replace(source, true);
    clipboard.finishPaste(QStringList() << "/root/older");
    require(clipboard.isCut() && clipboard.paths() == (QStringList() << "/root/older"),
            "cut paste keeps only remaining paths for a retry");
}

static void testBrowserNavigationState() {
    BrowserPages pages;
    pages.rebuild({3, 3, 3, 3, 3}, 6);
    require(pages.count() == 3 && pages.reveal(3) && pages.beginRow() == 2 && pages.endRow() == 4,
            "reveal selects the whole page containing the row");
    pages.rebuild({3, 3, 3, 3, 3}, 9);
    require(pages.index() == 0 && pages.endRow() == 3, "reflow retains the previous first row on screen");
    require(!pages.turn(-1, false) && pages.turn(-1, true) && pages.index() == 1,
            "page buttons clamp while swipe can wrap");
    require(!pages.select(2) && pages.index() == 1, "invalid jump leaves the current page intact");

    BrowserSelection marks;
    require(marks.toggle("z") && marks.toggle("a") && !marks.toggle("z") && marks.toggle("z"),
            "marks toggle independently and reselect at the end");
    require(marks.ordered() == (QStringList() << "a" << "z"), "batch actions preserve selection order");
    marks.keepFailed(QSet<QString>() << "z", marks.withUnorderedPaths());
    require(marks.singlePath() == "z" && marks.ordered() == (QStringList() << "z"), "retry keeps failed marks only");
    marks.clear();
    require(marks.isEmpty() && marks.ordered().isEmpty(), "clearing selection resets both representations");
}

static void testBrowserListing() {
    QTemporaryDir fixture;
    require(fixture.isValid(), "browser listing fixture");
    const auto root = fixture.path();
    const auto trash = root + "/.kobrowse_trash";
    require(QDir().mkpath(root + "/Folder") && QDir().mkpath(trash + "/.kobrowse-meta-v1"), "create browser folders");
    writeFile(root + "/a.txt", "a");
    writeFile(root + "/z.txt", "zzz");
    writeFile(root + "/draft.kobrowse_tmp", "not a visible row");
    writeFile(trash + "/deleted.txt", "trash entry");
    BrowserListing::Options options{root, trash, true, false, false, SortSize, false};
    const auto listing = BrowserListing::read(root, options);
    require(listing.readable && listing.rows.size() == 3, "root model hides trash and incomplete file");
    require(listing.rows.at(0).file.fileName() == "Folder"
            && listing.rows.at(1).file.fileName() == "z.txt"
            && listing.rows.at(2).file.fileName() == "a.txt", "folders first, then size descending");
    const auto deleted = BrowserListing::read(trash, options);
    require(deleted.readable && deleted.rows.size() == 1 && deleted.rows.first().file.fileName() == "deleted.txt",
            "trash model excludes metadata even with hidden entries enabled");
    require(!BrowserListing::read(root + "/missing", options).readable, "missing directory is distinct from an empty one");
}

static void testTrashViewState() {
    const QString root = QString::fromLatin1("/mnt/onboard");
    const QString trash = root + QString::fromLatin1("/.kobrowse_trash");
    TrashViewState state = trashViewState(root, trash, root, true);
    require(state.showTrashButton && !state.showEmptyTrashButton && !state.showParentRow,
            "root view shows only the enabled trash button");
    state = trashViewState(root, trash, root, false);
    require(!state.showTrashButton && !state.showEmptyTrashButton && !state.showParentRow,
            "disabled trash button stays hidden at root");
    state = trashViewState(root, trash, trash, true);
    require(state.showTrashButton && state.showEmptyTrashButton && !state.showParentRow,
            "trash root has no duplicate close-trash row");
    state = trashViewState(root, trash, trash, false);
    require(!state.showTrashButton && state.showEmptyTrashButton && !state.showParentRow,
            "open trash keeps its empty control when trash movement is disabled");
    state = trashViewState(root, trash, trash + QString::fromLatin1("/nested"), true);
    require(state.showTrashButton && !state.showEmptyTrashButton && state.showParentRow,
            "nested trash folder keeps its ordinary parent row");
    state = trashViewState(root, trash, root + QString::fromLatin1("/Books"), true);
    require(state.showTrashButton && !state.showEmptyTrashButton && state.showParentRow,
            "ordinary folder keeps its parent row");
    state = trashViewState(root, trash, root, true, true);
    require(state.showTrashButton && !state.showEmptyTrashButton && !state.showParentRow,
            "restore destination picker hides empty-trash action");
}
static int cancelChunks = 0;
static int batchChunks = 0;
static void cancelAfterSecondBatchChunk(OperationCancel *cancel, qint64) {
    if (++batchChunks > 2) cancel->request();
}
static void cancelAfterChunk(OperationCancel *cancel, qint64 bytes) {
    if (bytes > 0) { ++cancelChunks; cancel->request(); }
}
static int copiesBeforeFailure = 0;
static bool copyWithFailure(const QString &src, const QString &dst) {
    if (copiesBeforeFailure-- <= 0) return false;
    return QFile::copy(src, dst);
}
static int collideAtRename(int fromFd, const char *from, int toFd, const char *to) {
    const int fd = ::openat(toFd, to, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return errno;
    if (::write(fd, "other", 5) != 5) { ::close(fd); return EIO; }
    ::close(fd);
    return kernelRenameNoReplace(fromFd, from, toFd, to);
}
static int unsupportedRename(int, const char *, int, const char *) { return ENOSYS; }
static int failedMove(int, const char *, int, const char *) { return EIO; }
static int crossDeviceMove(int, const char *, int, const char *) { return EXDEV; }
static void replaceReservation(int fd, const char *name) {
    ::unlinkat(fd, name, 0);
    const int replacement = ::openat(fd, name, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (replacement >= 0) { ::write(replacement, "other", 5); ::close(replacement); }
}
static QString swapParent, swapMoved, swapOutside;
static int swapDestinationParent(int fromFd, const char *from, int toFd, const char *to) {
    if (::rename(QFile::encodeName(swapParent).constData(), QFile::encodeName(swapMoved).constData()) != 0) return errno;
    if (::symlink(QFile::encodeName(swapOutside).constData(), QFile::encodeName(swapParent).constData()) != 0) return errno;
    return kernelRenameNoReplace(fromFd, from, toFd, to);
}
static int birthFixtureMode = 0;
static int fakeBirthTime(const QByteArray &, void *raw) {
    if (birthFixtureMode == 1) return -1;
    unsigned char *data = static_cast<unsigned char *>(raw);
    const quint32 mask = birthFixtureMode == 2 ? 0 : 0x800U;
    const qint64 seconds = birthFixtureMode == 4 ? std::numeric_limits<qint64>::max() : qint64(1600000000);
    const quint32 nsec = birthFixtureMode == 3 ? 1000000000U : 123000000U;
    std::memcpy(data, &mask, sizeof mask); std::memcpy(data + 0x50, &seconds, sizeof seconds);
    std::memcpy(data + 0x58, &nsec, sizeof nsec);
    return 0;
}
static bool contains(const QFileInfoList &entries, const QString &name) {
    for (const QFileInfo &item : entries) if (item.fileName() == name) return true;
    return false;
}
int main(int argc, char **argv) {
    testScreenshotRestore();
    testBrowserListing();
    testBrowserNavigationState();
    testBrowserClipboard();
    testBrowserCommands();
    QCoreApplication app(argc, argv);
    testTrashViewState();
    birthFixtureMode = 0;
    require(fileBirthTime("/fixture", fakeBirthTime).toMSecsSinceEpoch() == 1600000000123LL, "creation time reads statx birth timestamp");
    for (int mode = 1; mode <= 4; ++mode) {
        birthFixtureMode = mode;
        require(!fileBirthTime("/fixture", fakeBirthTime).isValid(), "unsupported, missing or invalid birth time stays unavailable");
    }
    require(!fileBirthTime(QString::fromLatin1("a\0b", 3), fakeBirthTime).isValid(), "NUL path rejected");
    QString zipError;
    ZipPathManifest manifest;
    require(manifest.add("books/book.epub", false, false, zipError), "zip normal nested name");
    require(manifest.add("books/", false, true, zipError), "zip explicit parent after child");
    require(!manifest.add("books/", false, true, zipError), "zip duplicate directory rejected");
    require(!manifest.add("Books/other", false, false, zipError), "zip case alias rejected");
    require(!manifest.add("books/book.epub/nested", false, false, zipError), "zip file as parent rejected");
    require(!manifest.add("books/book.epub", false, false, zipError), "zip duplicate file rejected");
    require(manifest.add(QString::fromUtf8("книги/текст.txt").toUtf8(), true, false, zipError), "zip UTF-8 supported");
    require(!manifest.add(QString::fromUtf8("другое.txt").toUtf8(), false, false, zipError), "zip unflagged non-ASCII rejected");
    const char *badNames[] = { "../escape", "/absolute", "dir/../bad", "a//b", "a\\\\b", "C:drive", ".kobo/file", ".ADDS/x", ".kobrowse_trash/x", "con.txt", "AUX", "lpt1.log", "trailing.", "trailing ", "wild?", "file/" };
    for (const char *name : badNames) {
        ZipPathManifest rejected;
        require(!rejected.add(QByteArray(name), true, false, zipError), "unsafe zip path rejected");
    }
    ZipPathManifest normalization;
    require(normalization.add(QString::fromUtf8("é.txt").toUtf8(), true, false, zipError), "zip composed unicode");
    require(!normalization.add(QString::fromUtf8("é.txt").toUtf8(), true, false, zipError), "zip canonical collision rejected");
    ZipPathManifest malformed;
    require(!malformed.add(QByteArray("\xff", 1), true, false, zipError), "invalid UTF-8 rejected");
    require(!malformed.add(QByteArray("a\0b", 3), true, false, zipError), "NUL rejected");
    require(fileKind("Книга.KEPUB.EPUB") == FileEpub && fileKind("read.PDF") == FilePdf
            && fileKind("novel.FB2") == FileFb2 && fileKind("book.mobi") == FileBook, "book format icons");
    require(fileKind("picture.TIFF") == FileImage && fileKind("photo.JPEG") == FileImage
            && fileKind("diagram.SVG") == FileImage && fileKind("poster.WEBP") == FileImage
            && isImageFileName("cover.png") && isImageFileName(".cover.jpg") && !isImageFileName(".png"),
            "image icons");
    require(fileKind("book.fb2.zip") == FileArchive && fileKind("comic.CBR") == FileArchive && fileKind("KoboRoot.TGZ") == FileTgz, "archive icons");
    require(fileKind("file.zip.txt") == FileText && fileKind("README.MD") == FileText
            && fileKind("kobrowse_general.log") == FileText && fileKind("config.json") == FileText
            && fileKind("Kobo eReader.ini") == FileText && fileKind("folder-epub") == FileGeneric,
            "file extension boundaries");
    require(isTextFileName("note.txt") && isTextFileName("README.MD") && isTextFileName("kobrowse_errors.log")
            && isTextFileName("kobrowse.JSON") && isTextFileName("settings.INI")
            && !isTextFileName("book.epub") && !isTextFileName(".txt") && !isTextFileName(".json"),
            "text file name classification");
    require(hasNoFileExtension("kobrowse") && hasNoFileExtension("/mnt/onboard/.adds/nm/kobrowse")
            && hasNoFileExtension("uninstall") && hasNoFileExtension(".hidden")
            && !hasNoFileExtension("note.txt") && !hasNoFileExtension(".hidden.txt")
            && !hasNoFileExtension("archive.tar.gz") && !hasNoFileExtension(""),
            "extensionless file detection");
    require(isBookFileName("book.epub") && isBookFileName("book.KEPUB.EPUB") && isBookFileName("novel.fb2")
            && isBookFileName("novel.FB2.ZIP") && isBookFileName("scan.pdf") && isBookFileName("comic.cbz")
            && !isBookFileName("archive.zip") && !isBookFileName("note.txt")
            && !isBookFileName("README.md") && !isBookFileName("kobrowse_general.log"),
            "book file name classification excludes text documents and plain archives");
    PageState p = pageState(0, 0, 100);
    require(p.current == 1 && p.total == 1 && !p.previous && !p.next, "single page");
    p = pageState(0, 220, 100);
    require(p.current == 1 && p.total == 4 && !p.previous && p.next, "first page");
    p = pageState(100, 220, 100);
    require(p.current == 2 && p.total == 4 && p.previous && p.next, "middle page");
    p = pageState(220, 220, 100);
    require(p.current == 4 && p.total == 4 && p.previous && !p.next, "short last page");
    const std::vector<int> rows = { 40, 40, 60, 40, 140, 30 };
    const std::vector<int> boundaries = pageBoundaries(rows, 100);
    require(boundaries == std::vector<int>({0, 2, 4, 5, 6}), "whole row page boundaries");
    require(pageBoundaries(std::vector<int>(), 100) == std::vector<int>({0, 0}), "empty page");
    require(pageBoundaries(std::vector<int>({50, 50}), 100) == std::vector<int>({0, 2}), "exact fit");
    require(pageBoundaries(std::vector<int>({1, 1, 1}), 0) == std::vector<int>({0, 1, 2, 3}), "zero viewport safe");
    require(pageSwipeDirection(1, -90, 40) == 1, "swipe up advances");
    require(pageSwipeDirection(1, 90, 40) == -1, "swipe down goes back");
    require(pageSwipeDirection(100, 60, 40) == 0 && pageSwipeDirection(0, 20, 40) == 0, "ignore horizontal and small gestures");
    QTemporaryDir tmp;
    require(tmp.isValid(), "temporary directory");
    const QString root = tmp.path() + "/onboard";
    require(QDir().mkpath(root + "/.kobo/Kobo"), "config folder");
    require(QDir().mkpath(root + "/.adds/app"), "hidden folder");
    require(QDir().mkpath(root + "/.disabled"), "second hidden folder");
    require(QDir().mkpath(root + "/Books/.private"), "nested hidden folder");
    require(QDir().mkpath(root + "/Excluded"), "excluded folder");
    const QByteArray config("[FeatureSettings]\nExcludeSyncFolders=Excluded\n");
    const QString configPath = root + "/.kobo/Kobo/Kobo eReader.conf";
    writeFile(configPath, config);
    writeFile(root + "/Books/book.epub", "book");
    writeFile(root + "/.adds/app/file", "hidden");
    {
        const QString searchRoot = tmp.path() + "/search-model";
        require(QDir().mkpath(searchRoot + "/Shelf") && QDir().mkpath(searchRoot + "/.kobrowse_trash"),
                "make search model fixtures");
        writeFile(searchRoot + "/Shelf/Alpha beta.epub", "book");
        writeFile(searchRoot + "/Shelf/.alpha beta.txt", "hidden");
        writeFile(searchRoot + "/Shelf/alpha beta.kobrowse_tmp", "partial");
        writeFile(searchRoot + "/.kobrowse_trash/alpha beta.epub", "deleted");
        const auto books = findLocalFiles(searchRoot, "BETA  alpha", SearchScope::Books, true);
        require(books.size() == 1 && books.first().name == "Alpha beta.epub" && books.first().relativeParent.isEmpty(),
                "search uses all tokens case-insensitively, skips trash and hides parent in book mode");
        const auto visible = findLocalFiles(searchRoot, "alpha beta", SearchScope::All, false);
        const auto all = findLocalFiles(searchRoot, "alpha beta", SearchScope::All, true);
        require(visible.size() == 1 && all.size() == 2 && visible.first().relativeParent == "/Shelf",
                "file search honors hidden scope and labels the parent without listing partial files");
        require(findLocalFiles(searchRoot, "  ", SearchScope::All, true).isEmpty(), "blank search does not scan all files");
        writeFile(searchRoot + "/Shelf/alpha beta.png", "image");
        writeFile(searchRoot + "/Shelf/alpha beta.tgz", "archive");
        const auto images = findLocalFiles(searchRoot, "alpha beta", SearchScope::Images, false);
        const auto archives = findLocalFiles(searchRoot, "alpha beta", SearchScope::Archives, false);
        const auto text = findLocalFiles(searchRoot, "alpha beta", SearchScope::Text, true);
        require(images.size() == 1 && images.first().name.endsWith(".png")
                && archives.size() == 1 && archives.first().name.endsWith(".tgz")
                && text.size() == 1 && text.first().name.endsWith(".txt"),
                "search selects images, archives and text before collecting results");
    }
    {
        const QString configPath = root + "/settings-store.json";
        const KobrowseConfig::Store store{root, configPath, []() { return QStringLiteral("Fixture Font"); }};
        QJsonObject config;
        require(!store.read(config, false) && !QFileInfo(configPath).exists(), "settings read-only mode does not create a file");
        const auto bytesOnDisk = [&]() {
            QFile file(configPath);
            require(file.open(QIODevice::ReadOnly), "settings fixture is readable");
            return file.readAll();
        };
        const QByteArray raw("{\"otherPlugin\":true,\"kobrowse\":{\"show_hidden\":true,\"files\":{\"show_hidden\":false,\"allow_kobo_session\":true},\"books\":{\"open_books\":\"auto\"},\"fonts\":{\"text_pt\":\"10,5\",\"icon_pt\":23,\"extension\":true},\"scale_pct\":77,\"list_pt\":19,\"unknown\":42}}");
        writeFile(configPath, raw);
        require(store.read(config, false) && bytesOnDisk() == raw
                && !KobrowseConfig::configOptionEnabled(config, "show_hidden"),
                "read-only settings lookup prefers grouped values without writing to disk");
        require(store.read(config, true) && KobrowseConfig::configValue(config, "open_books").toString() == "1"
                && KobrowseConfig::boundedNumber(config, "text_pt", 10, 4, 30) == 10.5
                && KobrowseConfig::configValue(config, "list_font").toString() == "Fixture Font"
                && !config.value("kobrowse").toObject().contains("scale_pct"),
                "settings keep active values and default obsolete book mode");
        const QJsonObject clean = config.value("kobrowse").toObject();
        require(!clean.contains("show_hidden") && !clean.contains("list_pt")
                && !clean.value("files").toObject().contains("allow_kobo_session")
                && !clean.value("fonts").toObject().contains("icon_pt")
                && clean.value("fonts").toObject().value("extension").toBool()
                && KobrowseConfig::configValue(config, "list_pt").toString() == "8.5",
                "cleanup drops unused keys, ignores flat overrides and preserves unknown grouped values");
        const QByteArray cleaned = bytesOnDisk();
        require(store.read(config, true) && bytesOnDisk() == cleaned, "settings cleanup is idempotent");
        require(store.save(QStringList() << "show_hidden", QStringList() << "1", config)
                && KobrowseConfig::configOptionEnabled(config, "show_hidden")
                && KobrowseConfig::configValue(config, "unknown").toInt() == 42 && config.value("otherPlugin").toBool(),
                "settings save retains unknown keys and other top-level groups");
        const QByteArray unchanged = QJsonDocument(config).toJson(QJsonDocument::Compact);
        writeFile(configPath, unchanged);
        require(store.save(QStringList() << "show_hidden", QStringList() << "1", config)
                && bytesOnDisk() == unchanged, "saving an unchanged setting does not rewrite JSON");
        writeFile(configPath, raw);
        require(store.save(QStringList() << "list_pt", QStringList() << "9", config)
                && KobrowseConfig::configValue(config, "list_pt").toString() == "9"
                && KobrowseConfig::configValue(config, "unknown").toInt() == 42
                && KobrowseConfig::configValue(config, "open_books").toString() == "1", "direct save combines cleanup and edit");
        const QByteArray invalid("{\"kobrowse\":{\"files\":false}}");
        writeFile(configPath, invalid);
        require(!store.read(config, true) && !store.save(QStringList() << "show_hidden", QStringList() << "0", config)
                && bytesOnDisk() == invalid, "invalid grouped settings are never replaced");
    }
    QString createError;
    require(createLocalDirectory(root, root + "/Books", QString::fromUtf8("Новая папка"), createError), "create folder in fixture");
    require(QFileInfo(root + QString::fromUtf8("/Books/Новая папка")).isDir(), "created folder exists");
    require(!createLocalDirectory(root, root + "/Books", QString::fromUtf8("Новая папка"), createError), "existing folder not replaced");
    require(!createLocalDirectory(root, root + "/Books", "../bad", createError), "folder traversal rejected");
    require(!createLocalDirectory(root, root + "/Books", QString::fromUtf8("НОВАЯ ПАПКА"), createError), "case aliases rejected");
    require(!createLocalDirectory(root, root + "/Books", "bad?name", createError), "FAT invalid names rejected");
    require(!createLocalDirectory(root, root + "/Books", "CON.txt", createError), "FAT reserved names rejected");
    require(!createLocalDirectory(root, root + "/.kobo", "bad", createError), "protected folder rejected");
    require(!createLocalDirectory(root, root, ".kobo", createError), "protected destination rejected");
    QFileInfoList sorted;
    sorted << QFileInfo(root + "/Books/book.epub") << QFileInfo(root + "/Books/Новая папка") << QFileInfo(root + "/.adds/app/file");
    struct utimbuf older = { 1000000000, 1000000000 }, newer = { 1100000000, 1100000000 };
    require(::utime(QFile::encodeName(root + "/Books/book.epub").constData(), &older) == 0
            && ::utime(QFile::encodeName(root + "/.adds/app/file").constData(), &newer) == 0, "set date fixtures");
    sorted.clear(); sorted << QFileInfo(root + "/Books/book.epub") << QFileInfo(root + "/Books/Новая папка") << QFileInfo(root + "/.adds/app/file");
    sortBrowserEntries(sorted, SortDate, true);
    require(sorted.first().isDir() && sorted.at(1).fileName() == "book.epub", "date sort ascending");
    sortBrowserEntries(sorted, SortDate, false);
    require(sorted.first().isDir() && sorted.at(1).fileName() == "file", "date sort descending");
    sortBrowserEntries(sorted, SortName, false);
    require(sorted.first().isDir(), "directories first even descending");
    sortBrowserEntries(sorted, SortSize, true);
    require(sorted.first().isDir() && sorted.at(1).size() <= sorted.at(2).size(), "sort sizes numerically ascending");
    sortBrowserEntries(sorted, SortSize, false);
    require(sorted.first().isDir() && sorted.at(1).size() >= sorted.at(2).size(), "sort sizes numerically descending");
    const QStringList expectedDirs = QStringList() << root + "/.adds" << root + "/Books" << root + "/Excluded";
    for (int direction = 0; direction < 2; ++direction) {
        QFileInfoList dirs;
        dirs << QFileInfo(root + "/Excluded") << QFileInfo(root + "/Books") << QFileInfo(root + "/.adds")
             << QFileInfo(root + "/Books/book.epub");
        sortBrowserEntries(dirs, SortSize, direction == 0);
        for (int i = 0; i < expectedDirs.size(); ++i)
            require(dirs.at(i).absoluteFilePath() == expectedDirs.at(i), "size sort keeps folders in ascending name order in either direction");
    }
    require(contains(browserEntries(QDir(root), true), ".adds"), "hidden folder visible");
    require(contains(browserEntries(QDir(root), true), "Excluded"), "excluded folder visible");
    require(!contains(browserEntries(QDir(root), false), ".adds"), "hidden folder disabled");
    // Reproduce the device log: raw readdir sees names that Qt omitted.
    QFileInfoList filtered = browserQtEntries(QDir(root), true);
    for (int i = filtered.size() - 1; i >= 0; --i)
        if (filtered.at(i).fileName() == ".adds" || filtered.at(i).fileName() == ".disabled") filtered.removeAt(i);
    const QFileInfoList recovered = completeBrowserEntries(QDir(root), filtered, true);
    require(contains(recovered, ".adds") && contains(recovered, ".disabled"), "recover omitted folders");
    require(!contains(completeBrowserEntries(QDir(root), filtered, false), ".adds"), "disabled means no fallback");
    int addsCount = 0;
    for (const QFileInfo &fi : recovered) if (fi.fileName() == ".adds") ++addsCount;
    require(addsCount == 1, "fallback does not duplicate entries");
    for (int i = 1; i < recovered.size(); ++i)
        require(!browserEntryLess(recovered.at(i), recovered.at(i - 1)), "fallback keeps sorted order");
    QFileInfoList nestedFiltered = browserQtEntries(QDir(root + "/Books"), false);
    require(contains(completeBrowserEntries(QDir(root + "/Books"), nestedFiltered, true), ".private"),
            "recover nested hidden folder");
    require(contains(browserEntries(QDir(root + "/Books"), true), ".private"), "nested hidden visible");
    QFile cfg(configPath);
    require(cfg.open(QIODevice::ReadOnly) && cfg.readAll() == config, "index config unmodified");
    require(safeLocalPath(root, root + "/Books/book.epub"), "normal file allowed");
    require(!safeLocalPath(root, tmp.path()), "outside root rejected");
    require(!safeLocalPath(root, root + "-other"), "prefix collision rejected");
    require(safeLocalPath(root, root + "/new", true), "missing leaf allowed for creation");
    require(!safeLocalPath(root, root + "/missing/nested", true), "missing parent rejected");
    require(protectedLocalPath(root, root + "/.kobo/Kobo"), "system subtree protected");
    require(protectedLocalPath(root, root + "/.adds/app/file"), "plugin subtree protected");
    require(protectedLocalPath(root, root + "/.adds", true), "adds root stays protected when enabled");
    require(!protectedLocalPath(root, root + "/.adds/app/file", true), "adds contents editable when enabled");
    require(!protectedLocalPath(root, root + "/.ADDS/app/file", true), "case insensitive adds contents policy");
    require(writableLocalDirectory(root, root + "/.adds", true), "adds root is a destination when enabled");
    require(!writableLocalDirectory(root, root + "/.adds", false), "adds root is read only when disabled");
    require(protectedLocalPath(root, root + "/.kobo/Kobo", true), "kobo remains protected");
    require(protectedLocalPath(root, root + "/.kobo", false, true), "kobo root remains protected with permission");
    require(!protectedLocalPath(root, root + "/.kobo/Kobo", false, true), "only kobo contents enabled");
    require(protectedLocalPath(root, root + "/.adds/app", false, true), "kobo permission does not enable adds");
    require(writableLocalDirectory(root, root + "/.kobo", false, true), "kobo root accepts destination with permission");
    QString koboError;
    require(!createLocalDirectory(root, root + "/.kobo", "session-dir", koboError), "kobo create requires permission");
    require(createLocalDirectory(root, root + "/.kobo", "session-dir", koboError, false, true), "kobo create permitted for session");
    require(renameLocalEntry(root, root + "/.kobo/session-dir", "session-renamed", koboError, false, true), "kobo rename permitted");
    require(!renameLocalEntry(root, root + "/.kobo", "system", koboError, false, true), "kobo root cannot be renamed");
    require(copyStagedTree(root, root + "/Books/book.epub", root + "/.kobo/session-renamed/copy", koboError, nullptr, false, true), "copy into kobo permitted");
    require(!mayDeleteLocalEntry(root, root + "/.kobrowse_trash", root + "/.kobo/session-renamed/copy"), "permission off denies deletion");
    require(mayDeleteLocalEntry(root, root + "/.kobrowse_trash", root + "/.kobo/session-renamed/copy", false, true), "permission allows content deletion");
    require(!mayDeleteLocalEntry(root, root + "/.kobrowse_trash", root + "/.kobo", false, true), "kobo root cannot be deleted");
    require(removeTreeNoFollow(root, root + "/.kobo/session-renamed"), "remove isolated session fixture");
    QString addsError;
    require(!renameLocalEntry(root, root + "/.adds/app/file", "renamed", addsError), "disabled adds rename denied");
    require(renameLocalEntry(root, root + "/.adds/app/file", "renamed", addsError, true), "enabled adds rename");
    require(copyStagedTree(root, root + "/Books/book.epub", root + "/.adds/copy.epub", addsError, nullptr, true), "enabled adds destination");
    require(!moveLocalEntry(root, root + "/.adds", root + "/moved", addsError, false, true), "adds root cannot move");
    require(!mayDeleteLocalEntry(root, root + "/.kobrowse_trash", root + "/.adds", true), "adds root cannot be deleted");
    require(mayDeleteLocalEntry(root, root + "/.kobrowse_trash", root + "/.adds/copy.epub", true), "adds contents can be deleted");
    require(protectedLocalPath(root, root + "/.kobrowse_trash/item"), "trash subtree protected");
    require(protectedLocalPath(root, root + "/.KOBO/Kobo"), "system subtree protected ignoring case");
    require(protectedLocalPath(root, root + "/.AddS/app"), "plugin subtree protected ignoring case");
    require(protectedLocalPath(root, root + "/.KOBROWSE_TRASH/item"), "trash subtree protected ignoring case");
    require(!protectedLocalPath(root, root + "/.kobo-images"), "prefix sibling not protected");
    require(!protectedLocalPath(root, root + "/Books/.kobo"), "nested same name not system root");
    require(!protectedLocalPath(root, root + "-other/.kobo"), "outside prefix not protected");
    // Hard-linked files model two names for the same inode on this test host.
    // Real FAT short-name aliases for directories also need a device test.
    const QString aliasRoot = tmp.path() + "/identity-root";
    require(QDir().mkpath(aliasRoot), "identity fixture root");
    writeFile(aliasRoot + "/.kobrowse_trash", "protected fixture");
    require(::link(QFile::encodeName(aliasRoot + "/.kobrowse_trash").constData(),
                   QFile::encodeName(aliasRoot + "/SHORT_ALIAS").constData()) == 0, "identity alias fixture");
    require(protectedLocalPath(aliasRoot, aliasRoot + "/SHORT_ALIAS"), "protected identity alias rejected");
    require(protectedLocalPath(aliasRoot, aliasRoot + "/SHORT_ALIAS/child"), "alias subtree rejected");
    QString aliasError;
    require(!renameLocalEntry(aliasRoot, aliasRoot + "/SHORT_ALIAS", "renamed", aliasError),
            "cannot rename a protected identity alias");
    require(QFileInfo(aliasRoot + "/SHORT_ALIAS").exists(), "identity alias preserved");
    require(::symlink(tmp.path().toLocal8Bit().constData(), (root + "/outside").toLocal8Bit().constData()) == 0, "outside link");
    require(::symlink((root + "/.kobo").toLocal8Bit().constData(), (root + "/alias").toLocal8Bit().constData()) == 0, "protected link");
    require(::symlink("missing", (root + "/dangling").toLocal8Bit().constData()) == 0, "dangling link");
    require(::symlink("book.epub", (root + "/Books/link").toLocal8Bit().constData()) == 0, "nested file link");
    require(!safeLocalPath(root, root + "/outside"), "outside link rejected");
    require(!safeLocalPath(root, root + "/alias/Kobo"), "link parent rejected");
    require(!safeLocalPath(root, root + "/dangling", true), "dangling link rejected");
    require(!safeCopyTree(root, root + "/Books"), "nested link prevents copy");
    require(safeCopyTree(root, root + "/Excluded"), "ordinary folder can be copied");
    const QString homeFile = root + "/.adds/app/home-test";
    require(readHomeFolder(root, homeFile) == root, "missing home falls back");
    require(writeHomeFolder(root, homeFile, root + "/Books"), "save home");
    require(readHomeFolder(root, homeFile) == root + "/Books", "load home");
    require(!writeHomeFolder(root, homeFile, root + "/outside"), "reject symlink home");
    require(!writeHomeFolder(root, homeFile, root + "/Books/book.epub"), "reject file home");
    require(!writeHomeFolder(root, homeFile, tmp.path()), "reject outside home");
    require(readHomeFolder(root, homeFile) == root + "/Books", "failed writes preserve home");
    writeFile(homeFile, (root + "/missing").toUtf8());
    require(readHomeFolder(root, homeFile) == root, "missing saved folder falls back");
    require(resetHomeFolder(root, homeFile) && readHomeFolder(root, homeFile) == root, "reset home");
    const QString externalHome = tmp.path() + "/external-home";
    writeFile(externalHome, (root + "/Books").toUtf8());
    require(::symlink(QFile::encodeName(externalHome).constData(), QFile::encodeName(homeFile).constData()) == 0,
            "home file symlink fixture");
    require(readHomeFolder(root, homeFile) == root, "home file link cannot be read");
    require(!writeHomeFolder(root, homeFile, root + "/Books"), "home file link cannot be written");
    require(!resetHomeFolder(root, homeFile), "home file link cannot be removed");
    require(QFileInfo(homeFile).isSymLink() && QFileInfo(externalHome).exists(), "home link and target preserved");
    require(QFile::remove(homeFile), "remove home test link");
    require(!writeHomeFolder(root, externalHome, root + "/Books") && !resetHomeFolder(root, externalHome),
            "home file outside root rejected");
    QString renameError;
    writeFile(root + "/Books/existing", "keep");
    require(!renameLocalEntry(root, root + "/Books/book.epub", "existing", renameError), "rename collision rejected");
    require(!renameLocalEntry(root, root + "/Books/book.epub", "../bad", renameError), "rename traversal rejected");
    require(!renameLocalEntry(root, root + "/.kobo", "system", renameError), "rename system rejected");
    require(!renameLocalEntry(root, root + "/alias", "link2", renameError), "rename symlink rejected");
    writeFile(root + "/Books/lower.txt", "case");
    require(renameLocalEntry(root, root + "/Books/lower.txt", "LOWER.TXT", renameError), "case-only rename on case-sensitive filesystem");
    require(QFileInfo(root + "/Books/LOWER.TXT").exists(), "case-only spelling preserved");
    require(::link(QFile::encodeName(root + "/Books/LOWER.TXT").constData(),
                   QFile::encodeName(root + "/Books/lower.txt").constData()) == 0, "hard link collision fixture");
    require(!renameLocalEntry(root, root + "/Books/LOWER.TXT", "lower.txt", renameError), "case-only hard link is an occupied name");
    require(QFileInfo(root + "/Books/LOWER.TXT").exists() && QFileInfo(root + "/Books/lower.txt").exists(), "both hard link names preserved");
    require(renameLocalEntry(root, root + "/Books/existing", "new name", renameError), "rename file");
    require(QFileInfo(root + "/Books/new name").exists(), "renamed file exists");
    require(renameLocalEntry(root, root + "/Excluded", "Renamed folder", renameError), "rename folder");
    require(QFileInfo(root + "/Renamed folder").isDir(), "renamed folder exists");
    OperationCancel tapRace;
    require(tapRace.beginPublication() && tapRace.request() && tapRace.state() == OperationCancel::PublishingRequested,
            "request during publication is deferred");
    tapRace.endPublication(); require(tapRace.requested(), "deferred request takes effect after publication");
    tapRace.finish(); require(!tapRace.request() && tapRace.state() == OperationCancel::Finished, "completed operation ignores stale request");
    OperationCancel cancelWins;
    require(cancelWins.request() && !cancelWins.beginPublication(), "requested cancellation prevents publication");
    const QString sourceDir = root + "/Copy source";
    const QString destDir = root + "/Copy destination";
    require(QDir().mkpath(sourceDir + "/sub") && QDir().mkpath(destDir), "copy fixtures");
    const QString moveSource = sourceDir + "/move-source", moveDest = destDir + "/moved";
    writeFile(moveSource, "move contents");
    QString injectedMoveError;
    require(!moveLocalEntry(root, moveSource, moveDest, injectedMoveError, false, false, false, failedMove)
            && QFileInfo(moveSource).isFile() && !QFileInfo(moveDest).exists(), "move failure preserves source without destination");
    require(!moveLocalEntry(root, moveSource, moveDest, injectedMoveError, false, false, false, crossDeviceMove)
            && QFileInfo(moveSource).isFile() && !QFileInfo(moveDest).exists(), "cross-device failure never deletes source");
    writeFile(moveDest, "other contents");
    require(!moveLocalEntry(root, moveSource, moveDest, injectedMoveError) && QFileInfo(moveSource).isFile(), "move collision preserves source");
    QFile collision(moveDest);
    require(collision.open(QIODevice::ReadOnly) && collision.readAll() == "other contents", "move collision preserves destination"); collision.close();
    require(QFile::remove(moveDest), "remove move collision fixture");
    require(moveLocalEntry(root, moveSource, moveDest, injectedMoveError) && !QFileInfo(moveSource).exists(), "rename move succeeds");
    QFile moved(moveDest);
    require(moved.open(QIODevice::ReadOnly) && moved.readAll() == "move contents", "renamed destination has original bytes"); moved.close();
    require(QFile::remove(moveDest), "remove moved fixture");
    writeFile(sourceDir + "/first", "first");
    writeFile(sourceDir + "/sub/.hidden", "hidden");
    writeFile(destDir + "/result.kobrowse_tmp", "user data");
    QString copyError;
    const QString bigCopy = root + "/big-copy-source";
    const QByteArray bigBytes(100000, 'x'); writeFile(bigCopy, bigBytes);
    OperationCancel cancelBefore; require(cancelBefore.request(), "cancel before copy");
    require(!copyStagedTree(root, bigCopy, destDir + "/cancel-before", copyError, nullptr, false, false, &cancelBefore)
            && copyError.contains(QString::fromUtf8("отменено")) && !QFileInfo(destDir + "/cancel-before").exists(),
            "cancel before copy leaves no result");
    OperationCancel cancelDuring; cancelChunks = 0;
    require(!copyStagedTree(root, bigCopy, destDir + "/cancel-during", copyError, nullptr, false, false, &cancelDuring, cancelAfterChunk)
            && cancelChunks == 1 && copyError.contains(QString::fromUtf8("отменено"))
            && !QFileInfo(destDir + "/cancel-during").exists(), "cancel during chunked copy prevents publication");
    OperationCancel cancelTree; cancelChunks = 0;
    require(!copyStagedTree(root, sourceDir, destDir + "/cancel-tree", copyError, nullptr, false, false, &cancelTree, cancelAfterChunk)
            && cancelChunks == 1 && !QFileInfo(destDir + "/cancel-tree").exists()
            && QFileInfo(sourceDir + "/first").exists() && QFileInfo(sourceDir + "/sub/.hidden").exists(),
            "cancel nested tree leaves sources and publishes no partial tree");
    QFile bigOriginal(bigCopy);
    require(bigOriginal.open(QIODevice::ReadOnly) && bigOriginal.readAll() == bigBytes, "cancelled copy preserves original"); bigOriginal.close();
    require(QDir(destDir).entryList(QStringList() << ".kobrowse-copy-*", QDir::Dirs | QDir::Hidden).isEmpty(), "cancelled stage cleaned");
    OperationCancel noCancel;
    require(copyStagedTree(root, bigCopy, destDir + "/chunk-success", copyError, nullptr, false, false, &noCancel)
            && !noCancel.requested() && QFileInfo(destDir + "/chunk-success").isFile(),
            "chunked copy publishes without cancellation");
    noCancel.finish(); require(!noCancel.request(), "finished batch rejects a stale request");
    // Права переносятся по пути: у QFile, открытого дескриптором, нет имени, и
    // Qt применяет chmod к пустой строке. Раньше это давало ENOENT и
    // предупреждение на каждой копии с битом исполнения.
    {
        const QString execSource = root + "/exec-source.sh";
        writeFile(execSource, "#!/bin/sh\ntrue\n");
        require(::chmod(QFile::encodeName(execSource).constData(), 0755) == 0, "exec source mode");
        const QString execCopy = destDir + "/exec-copy.sh";
        OperationCancel execCancel;
        QString execError;
        require(copyStagedTree(root, execSource, execCopy, execError, nullptr, false, false, &execCancel)
                && execError.isEmpty(), "executable copy reports no warning");
        struct stat copied;
        require(::stat(QFile::encodeName(execCopy).constData(), &copied) == 0
                && (copied.st_mode & 0111) == 0111, "executable copy keeps exec bits");
        execCancel.finish();
    }
    QFile bigResult(destDir + "/chunk-success");
    require(bigResult.open(QIODevice::ReadOnly) && bigResult.readAll() == bigBytes, "chunked copy preserves complete contents"); bigResult.close();
    {
        const QString first = root + "/write-good", second = root + "/write-enospc";
        const QByteArray payload(100000, 'd');
        writeFile(first, "complete"); writeFile(second, payload);
        PasteRequest batch;
        batch.root = root; batch.trash = root + "/.kobrowse_trash"; batch.directory = destDir;
        batch.sources << first << second;
        copyWriteFailureHook() = [](const QString &source, qint64 offset) {
            return source.endsWith("/write-enospc") && offset >= 32768;
        };
        OperationCancel active;
        const PasteOutcome result = runPaste(batch, &active);
        copyWriteFailureHook() = nullptr;
        QFile original(second), complete(destDir + "/write-good");
        require(result.done == 1 && result.failed == 1 && !result.cancelled
                && result.remaining == (QStringList() << second), "ENOSPC reports one completed and one failed item");
        require(original.open(QIODevice::ReadOnly) && original.readAll() == payload
                && complete.open(QIODevice::ReadOnly) && complete.readAll() == "complete"
                && !QFileInfo(destDir + "/write-enospc").exists()
                && QDir(destDir).entryList(QStringList() << ".kobrowse-copy-*", QDir::Dirs | QDir::Hidden).isEmpty(),
                "failed staged write preserves source and completed item, removes partial output");
    }
    {
        const QString source = root + "/late-conflict";
        const QString destination = destDir + "/late-conflict";
        writeFile(source, "source");
        PasteRequest batch;
        batch.root = root; batch.directory = destDir; batch.sources << source;
        require(PasteBatch::planDestinations(batch).isEmpty()
                && batch.destinations == (QStringList() << destination), "preflight fixes the exact destination");
        writeFile(destination, "keep");
        for (bool cut : {false, true}) {
            batch.cut = cut;
            const PasteOutcome result = runPaste(batch, nullptr);
            QFile existing(destination);
            require(result.done == 0 && result.failed == 1 && result.remaining == batch.sources
                    && QFileInfo(source).isFile() && !QFileInfo(destination + " (1)").exists()
                    && existing.open(QIODevice::ReadOnly) && existing.readAll() == "keep",
                    "a name taken after preflight neither overwrites nor silently replans");
        }
        batch.cut = false;
        require(PasteBatch::planDestinations(batch).size() == 1 && batch.destinations.first() == destination + " (1)",
                "retry previews a fresh safe name");
        require(runPaste(batch, nullptr).done == 1, "a confirmed new name can be used for retry");
    }
    // Пакет: отмена посреди второго элемента оставляет первый готовым,
    // недо-копированный элемент не публикуется, буфер сохраняет остаток.
    {
        PasteRequest batch;
        batch.root = root; batch.trash = root + "/.kobrowse_trash"; batch.directory = destDir;
        const QString batchFirst = root + "/batch-first", batchSecond = root + "/batch-second";
        writeFile(batchFirst, "batch first");
        writeFile(batchSecond, QByteArray(400000, 'b'));
        batch.sources << batchFirst << batchSecond;
        batch.hook = cancelAfterSecondBatchChunk;
        batchChunks = 0;
        OperationCancel batchCancel;
        const PasteOutcome stopped = runPaste(batch, &batchCancel);
        require(stopped.cancelled && stopped.done == 1 && stopped.failed == 0
                && stopped.remaining == (QStringList() << batchSecond),
                "batch stops after the completed element and keeps the rest");
        require(QFileInfo(destDir + "/batch-first").isFile() && !QFileInfo(destDir + "/batch-second").exists(),
                "cancelled batch publishes only completed elements");
        require(QDir(destDir).entryList(QStringList() << ".kobrowse-copy-*", QDir::Dirs | QDir::Hidden).isEmpty(),
                "cancelled batch leaves no staging directory");
        require(stopped.summary.contains(QString::fromUtf8("Отменено пользователем"))
                && stopped.detail.isEmpty(),
                "cancelled batch reports concise user cancellation without technical warnings");
        batchCancel.finish();
        require(!batchCancel.request(), "finished batch ignores a late tap");

        PasteRequest moveBatch;
        moveBatch.root = root; moveBatch.trash = root + "/.kobrowse_trash"; moveBatch.directory = destDir;
        moveBatch.cut = true;
        moveBatch.sources << batchFirst;
        OperationCancel moveCancel; moveCancel.request();
        const PasteOutcome moved = runPaste(moveBatch, &moveCancel);
        require(moved.cancelled && moved.done == 0 && QFileInfo(batchFirst).isFile()
                && !QFileInfo(destDir + "/batch-first (1)").exists(), "cancelled move leaves the source in place");
        require(moved.remaining == (QStringList() << batchFirst), "cancelled move keeps the clipboard entry");
    }
    copiesBeforeFailure = 1;
    require(!copyStagedTree(root, sourceDir, destDir + "/result", copyError, copyWithFailure), "failed copy reported");
    require(!QFileInfo(destDir + "/result").exists(), "failure leaves no partial destination");
    require(QFileInfo(destDir + "/result.kobrowse_tmp").exists(), "user temporary-name file preserved");
    require(QDir(destDir).entryList(QStringList() << ".kobrowse-copy-*", QDir::Dirs | QDir::Hidden).isEmpty(), "failed stage cleaned");
    require(copyStagedTree(root, sourceDir + "/first", destDir + "/single", copyError), "copy file");
    QFile copied(destDir + "/single");
    require(copied.open(QIODevice::ReadOnly) && copied.readAll() == "first", "copied file contents");
    copied.close();
    require(copyStagedTree(root, sourceDir, destDir + "/result", copyError), "copy folder");
    require(QFileInfo(destDir + "/result/sub/.hidden").exists(), "nested hidden copied");
    require(!copyStagedTree(root, sourceDir, destDir + "/result", copyError), "copy collision rejected");
    require(QFileInfo(destDir + "/result/first").exists(), "collision preserves destination");
    require(!copyStagedTree(root, sourceDir, sourceDir + "/sub/copy", copyError), "copy into self rejected");
    require(!copyStagedTree(root, root + "/Books", destDir + "/unsafe", copyError), "nested symlink copy rejected");
    require(!copyStagedTree(root, sourceDir, root + "/.kobo/copied", copyError), "copy into protected folder rejected");
    require(!copyStagedTree(root, root, destDir + "/root-copy", copyError), "copy root denied");
    require(!copyStagedTree(root, root + "/.kobo/Kobo", destDir + "/system-copy", copyError), "copy protected source denied");
    require(!copyStagedTree(root, root + "/.adds/app/renamed", destDir + "/adds-copy", copyError), "disabled adds source denied");
    require(copyStagedTree(root, root + "/.adds/app/renamed", destDir + "/adds-copy", copyError, nullptr, true), "enabled adds source allowed");
    require(QDir(destDir).entryList(QStringList() << ".kobrowse-copy-*", QDir::Dirs | QDir::Hidden).isEmpty(), "successful stage cleaned");
    const QString unreadableNameDir = root + "/unrepresentable";
    require(QDir().mkdir(unreadableNameDir), "invalid name directory fixture");
    writeFile(unreadableNameDir + "/keep", "keep");
    const QByteArray invalidName("\xff", 1);
    if (QFile::encodeName(QFile::decodeName(invalidName)) != invalidName) {
        const QByteArray rawPath = QFile::encodeName(unreadableNameDir) + "/" + invalidName;
        const int fd = ::open(rawPath.constData(), O_CREAT | O_WRONLY | O_EXCL, 0600);
        require(fd >= 0, "create unrepresentable name"); ::close(fd);
        QFileInfoList entries;
        require(!operationEntries(unreadableNameDir, entries) && entries.isEmpty(), "reject lossy directory names");
        require(!safeCopyTree(root, unreadableNameDir), "unrepresentable source rejected");
        require(!copyStagedTree(root, unreadableNameDir, destDir + "/bad-names", copyError), "no incomplete copy published");
        require(!removeTreeNoFollow(root, unreadableNameDir) && QFileInfo(unreadableNameDir + "/keep").exists(),
                "deletion does not proceed after failed listing");
        require(::unlink(rawPath.constData()) == 0, "remove unrepresentable test file");
    }
    QFileInfoList missingEntries;
    require(!operationEntries(root + "/missing-dir", missingEntries), "failed directory open is not an empty listing");
    const QString freshRoot = tmp.path() + "/fresh-trash-root";
    require(QDir().mkdir(freshRoot), "new trash test root");
    const QString freshTrash = freshRoot + "/.kobrowse_trash";
    require(ensureTrashDirectory(freshRoot, freshTrash) && QFileInfo(freshTrash).isDir(), "missing trash is created");
    require(ensureTrashDirectory(freshRoot, freshTrash), "existing directory is accepted");
    require(!ensureTrashDirectory(freshRoot, freshRoot + "/other"), "trash creation restricted to its root");
    QByteArray entropyBytes = QByteArray::fromHex("123456123456abcdef");
    QBuffer entropy(&entropyBytes); require(entropy.open(QIODevice::ReadOnly), "entropy fixture");
    QString target, trashError;
    require(trashDestination(freshTrash, "book.epub", false, target, trashError, &entropy)
            && target.endsWith("book_12345.epub"), "five hex tail before file extension");
    writeFile(target, "existing");
    require(trashDestination(freshTrash, "book.epub", false, target, trashError, &entropy)
            && target.endsWith("book_abcde.epub"), "collision is retried using fresh entropy");
    QByteArray noBytes; QBuffer noEntropy(&noBytes); noEntropy.open(QIODevice::ReadOnly);
    require(!trashDestination(freshTrash, "book", true, target, trashError, &noEntropy), "missing entropy fails safely");
    const QString metaDir = trashMetadataDirectoryPath(freshTrash);
    require(readOnlyLocalEntry(freshRoot, freshTrash, metaDir), "internal trash metadata is not user-selectable");
    require(!mayDeleteLocalEntry(freshRoot, freshTrash, metaDir), "internal trash metadata cannot be deleted by user actions");
    const QString deletedParentDir = freshRoot + "/deleted-parent";
    require(QDir().mkdir(deletedParentDir), "delete source directory fixture");
    const QString source = deletedParentDir + "/deleted.txt";
    writeFile(source, "deleted contents");
    struct utimbuf oldDate; oldDate.actime = oldDate.modtime = 1000000000;
    require(::utime(QFile::encodeName(source).constData(), &oldDate) == 0, "set old source modification date");
    QByteArray deletedBytes = QByteArray::fromHex("102030"); QBuffer deletedEntropy(&deletedBytes); deletedEntropy.open(QIODevice::ReadOnly);
    const time_t deleteStarted = ::time(nullptr);
    QString dateWarning;
    require(moveEntryToTrash(freshRoot, freshTrash, source, trashError, false, false,
                             &deletedEntropy, nullptr, &dateWarning), "file moves to trash with source metadata");
    const QString trashed = freshTrash + "/deleted_10203.txt";
    require(QFileInfo(trashed).isFile() && !QFileInfo(source).exists(), "trash entry has collision-safe name");
    struct stat trashedStat;
    require(::stat(QFile::encodeName(trashed).constData(), &trashedStat) == 0
            && trashedStat.st_mtime >= deleteStarted - 1, "trash mtime is set to deletion time");
    TrashEntryMetadata saved; bool metadataFound = false;
    require(loadTrashEntryMetadata(freshRoot, freshTrash, trashed, saved, metadataFound, trashError)
            && metadataFound && saved.originalPath == source && saved.originalName == "deleted.txt" && !saved.wrapped,
            "new trash entry remembers original path and name, not deletion date");
    writeFile(source, "collision must survive");
    QString restoredPath, restoreError;
    require(restoreTrashEntry(freshRoot, freshTrash, trashed, freshRoot, false, false,
                              restoredPath, restoreError), "restore uses saved source directory");
    require(restoredPath == deletedParentDir + "/deleted_1.txt" && QFileInfo(source).isFile(),
            "restore collision receives _1 suffix without overwrite");
    QFile restoredFile(restoredPath), collisionFile(source);
    require(restoredFile.open(QIODevice::ReadOnly) && restoredFile.readAll() == "deleted contents"
            && collisionFile.open(QIODevice::ReadOnly) && collisionFile.readAll() == "collision must survive",
            "restore preserves both file contents");
    struct stat restoredStat;
    require(::stat(QFile::encodeName(restoredPath).constData(), &restoredStat) == 0
            && restoredStat.st_mtime == trashedStat.st_mtime, "restored file keeps the chosen deletion timestamp");
    restoredFile.close(); collisionFile.close();
    require(loadTrashEntryMetadata(freshRoot, freshTrash, trashed, saved, metadataFound, trashError)
            && !metadataFound, "successful restore removes source metadata");
    require(QFile::remove(restoredPath) && QFile::remove(source) && QDir().rmdir(deletedParentDir), "clean restore collision fixtures");

    const QString corruptSource = freshRoot + "/corrupt-source.txt";
    writeFile(corruptSource, "preserve corrupted-metadata source");
    QByteArray corruptEntropyBytes = QByteArray::fromHex("aabbcc");
    QBuffer corruptEntropy(&corruptEntropyBytes); require(corruptEntropy.open(QIODevice::ReadOnly), "corrupt metadata entropy");
    require(moveEntryToTrash(freshRoot, freshTrash, corruptSource, trashError, false, false, &corruptEntropy),
            "corrupt metadata restore fixture");
    QFileInfoList corruptEntries; require(operationEntries(freshTrash, corruptEntries), "read corrupt metadata fixture");
    QString corruptEntry;
    for (const QFileInfo &entry : corruptEntries) {
        if (isTrashMetadataPath(freshTrash, entry.absoluteFilePath())) continue;
        TrashEntryMetadata metadata; bool found = false; QString metadataError;
        if (loadTrashEntryMetadata(freshRoot, freshTrash, entry.absoluteFilePath(), metadata, found, metadataError)
            && found && metadata.originalPath == corruptSource) corruptEntry = entry.absoluteFilePath();
    }
    require(!corruptEntry.isEmpty(), "find corrupt metadata restore entry");
    const QString corruptMetadataPath = QDir(metaDir).filePath(
        trashMetadataFileName(QFileInfo(corruptEntry).fileName()));
    QFile corruptMetadata(corruptMetadataPath);
    require(corruptMetadata.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && corruptMetadata.write("{broken") == 7, "corrupt source metadata fixture");
    corruptMetadata.close();
    require(!restoreTrashEntry(freshRoot, freshTrash, corruptEntry, freshRoot, false, false,
                               restoredPath, restoreError) && !restoreError.isEmpty(),
            "corrupt metadata fails closed instead of using a fallback folder");
    QFile preservedCorruptEntry(corruptEntry);
    require(preservedCorruptEntry.open(QIODevice::ReadOnly)
            && preservedCorruptEntry.readAll() == "preserve corrupted-metadata source"
            && !QFileInfo(corruptSource).exists(), "failed restore keeps the trash payload intact");
    preservedCorruptEntry.close();
    require(QFile::remove(corruptEntry) && QFile::remove(corruptMetadataPath),
            "clean corrupt metadata fixtures");

    const QString legacyTrashPath = freshTrash + "/20250102-030405_legacy.txt";
    writeFile(freshRoot + "/legacy.txt", "legacy entry");
    require(moveLocalEntry(freshRoot, freshRoot + "/legacy.txt", legacyTrashPath, trashError, true), "legacy timestamp entry fixture");
    require(legacyTrashDeletionTime(QFileInfo(legacyTrashPath).fileName()).isValid()
            && legacyTrashOriginalName(QFileInfo(legacyTrashPath).fileName(), false) == "legacy.txt",
            "legacy timestamp prefix yields deletion date and original name");
    require(restoreTrashEntry(freshRoot, freshTrash, legacyTrashPath, freshRoot, false, false,
                              restoredPath, restoreError) && restoredPath == freshRoot + "/legacy.txt",
            "legacy entry without source metadata falls back to the selected folder");
    require(QFile::remove(restoredPath), "clean legacy restore fixture");

    const QString randomLegacySource = freshRoot + "/random-suffix.txt";
    const QString randomLegacyTrash = freshTrash + "/random-suffix_abcde.txt";
    writeFile(randomLegacySource, "random suffix");
    require(moveLocalEntry(freshRoot, randomLegacySource, randomLegacyTrash, trashError, true),
            "legacy random-suffix entry fixture");
    require(legacyTrashOriginalName(QFileInfo(randomLegacyTrash).fileName(), false) == "random-suffix.txt"
            && restoreTrashEntry(freshRoot, freshTrash, randomLegacyTrash, freshRoot, false, false,
                                 restoredPath, restoreError)
            && restoredPath == randomLegacySource,
            "legacy random suffix is stripped when restoring to the selected folder");
    require(QFile::remove(restoredPath), "clean random-suffix restore fixture");

    const QString longName = QString(250, QLatin1Char('a')) + ".txt";
    writeFile(freshRoot + "/" + longName, "long filename content");
    QByteArray longBytes = QByteArray::fromHex("56789a"); QBuffer longEntropy(&longBytes); longEntropy.open(QIODevice::ReadOnly);
    require(moveEntryToTrash(freshRoot, freshTrash, freshRoot + "/" + longName, trashError, false, false, &longEntropy), "long name goes to trash");
    QFileInfoList wrapped = QDir(freshTrash).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (int i = wrapped.size() - 1; i >= 0; --i)
        if (isTrashMetadataPath(freshTrash, wrapped.at(i).absoluteFilePath())) wrapped.removeAt(i);
    require(wrapped.size() == 1 && wrapped.first().fileName().endsWith("_56789"), "long name wrapper has five hex suffix");
    const QString wrappedPath = wrapped.first().absoluteFilePath();
    QFile originalName(wrappedPath + "/" + longName);
    require(originalName.open(QIODevice::ReadOnly) && originalName.readAll() == "long filename content"
            && !QFileInfo(freshRoot + "/" + longName).exists(), "wrapper retains exact original name and content");
    originalName.close();
    QString legacyPayload, legacyWrappedName;
    require(removeTrashEntryMetadata(freshRoot, freshTrash, wrappedPath)
            && legacyTrashWrapperPayload(wrappedPath, legacyPayload, legacyWrappedName)
            && legacyWrappedName == longName && legacyPayload == originalName.fileName(),
            "legacy long-name wrapper is recognized without metadata");
    require(restoreTrashEntry(freshRoot, freshTrash, wrappedPath, freshRoot, false, false,
                              restoredPath, restoreError) && restoredPath == freshRoot + "/" + longName,
            "long-name wrapper restores the complete original filename");
    QFile restoredLong(restoredPath);
    require(restoredLong.open(QIODevice::ReadOnly) && restoredLong.readAll() == "long filename content",
            "long-name restore preserves contents");
    restoredLong.close(); require(QFile::remove(restoredPath), "clean long restore fixture");

    const QString orphanSource = freshRoot + "/orphan.txt";
    const QString survivorSource = freshRoot + "/survivor.txt";
    writeFile(orphanSource, "removed externally");
    writeFile(survivorSource, "still in trash");
    QByteArray orphanEntropyBytes = QByteArray::fromHex("cafeba");
    QByteArray survivorEntropyBytes = QByteArray::fromHex("beef01");
    QBuffer orphanEntropy(&orphanEntropyBytes), survivorEntropy(&survivorEntropyBytes);
    require(orphanEntropy.open(QIODevice::ReadOnly) && survivorEntropy.open(QIODevice::ReadOnly),
            "open orphan metadata test entropy");
    require(moveEntryToTrash(freshRoot, freshTrash, orphanSource, trashError, false, false, &orphanEntropy)
            && moveEntryToTrash(freshRoot, freshTrash, survivorSource, trashError, false, false, &survivorEntropy),
            "move orphan and survivor fixtures to trash");
    const QString orphanTrashPath = freshTrash + "/orphan_cafeb.txt";
    const QString survivorTrashPath = freshTrash + "/survivor_beef0.txt";
    const QString orphanMetaPath = QDir(metaDir).filePath(trashMetadataFileName("orphan_cafeb.txt"));
    const QString survivorMetaPath = QDir(metaDir).filePath(trashMetadataFileName("survivor_beef0.txt"));
    require(QFileInfo(orphanMetaPath).isFile() && QFileInfo(survivorMetaPath).isFile(),
            "both trash metadata records exist before external deletion");
    require(QFile::remove(orphanTrashPath), "simulate external USB removal of trash item");
    require(purgeOrphanedTrashMetadata(freshRoot, freshTrash),
            "purgeOrphanedTrashMetadata cleans orphaned metadata while keeping surviving entries");
    require(!QFileInfo(orphanMetaPath).exists() && QFileInfo(survivorMetaPath).isFile(),
            "orphaned record is removed while surviving entry metadata is preserved");
    require(loadTrashEntryMetadata(freshRoot, freshTrash, survivorTrashPath, saved, metadataFound, trashError)
            && metadataFound && saved.originalPath == survivorSource,
            "surviving trash item keeps restorable source metadata");
    require(QFile::remove(survivorTrashPath) && QFile::remove(freshTrash + "/book_12345.epub"),
            "remove remaining trash entries leaving stale metadata directory");
    require(purgeOrphanedTrashMetadata(freshRoot, freshTrash) && !QFileInfo(metaDir).exists(),
            "purgeOrphanedTrashMetadata removes .kobrowse-meta-v1 when trash is empty");
    require(QDir().rmdir(freshTrash), "remove empty trash directory after metadata purge");
    require(QFile::link(root + "/Books", freshTrash), "trash symlink fixture");
    require(!ensureTrashDirectory(freshRoot, freshTrash), "symlink trash rejected");
    require(QFile::remove(freshTrash), "remove trash symlink");
    writeFile(freshTrash, "do not replace");
    require(!ensureTrashDirectory(freshRoot, freshTrash), "regular file trash rejected");
    QFile preserved(freshTrash); require(preserved.open(QIODevice::ReadOnly) && preserved.readAll() == "do not replace", "trash blocker preserved"); preserved.close();
    const QString trash = root + "/.kobrowse_trash";
    require(QDir().mkpath(trash + "/nested"), "trash folder");
    writeFile(trash + "/nested/book", "trash");
    require(!copyStagedTree(root, trash + "/nested/book", destDir + "/trash-copy", copyError)
            && !QFileInfo(destDir + "/trash-copy").exists(),
            "copy out of trash denied");
    {
        const QString outsidePasteSrc = root + "/paste-outside-src.txt";
        writeFile(outsidePasteSrc, "outside");
        PasteRequest copyFromTrash;
        copyFromTrash.root = root; copyFromTrash.trash = trash; copyFromTrash.directory = destDir;
        copyFromTrash.sources << (trash + "/nested/book");
        const PasteOutcome copyOut = runPaste(copyFromTrash, nullptr);
        require(copyOut.done == 0 && copyOut.failed == 1 && !QFileInfo(destDir + "/book").exists(),
                "batch copy from trash denied");

        PasteRequest cutFromTrash = copyFromTrash;
        cutFromTrash.cut = true;
        const PasteOutcome cutOut = runPaste(cutFromTrash, nullptr);
        require(cutOut.done == 0 && cutOut.failed == 1 && QFileInfo(trash + "/nested/book").isFile(),
                "batch move from trash denied");

        PasteRequest pasteIntoTrash;
        pasteIntoTrash.root = root; pasteIntoTrash.trash = trash; pasteIntoTrash.directory = trash;
        pasteIntoTrash.sources << outsidePasteSrc;
        const PasteOutcome intoRootOut = runPaste(pasteIntoTrash, nullptr);
        require(intoRootOut.done == 0 && intoRootOut.failed == 1
                && !QFileInfo(trash + "/paste-outside-src.txt").exists(),
                "batch copy into trash root denied");

        pasteIntoTrash.directory = trash + "/nested";
        pasteIntoTrash.cut = true;
        const PasteOutcome intoNestedOut = runPaste(pasteIntoTrash, nullptr);
        require(intoNestedOut.done == 0 && intoNestedOut.failed == 1
                && QFileInfo(outsidePasteSrc).isFile()
                && !QFileInfo(trash + "/nested/paste-outside-src.txt").exists(),
                "batch move into nested trash folder denied");
        require(QFile::remove(outsidePasteSrc), "remove outside paste source fixture");
    }
    require(::symlink((root + "/Books/book.epub").toLocal8Bit().constData(),
                      (trash + "/nested/link").toLocal8Bit().constData()) == 0, "trash link");
    require(!mayDeleteLocalEntry(root, trash, trash), "trash root cannot be deleted");
    require(!mayDeleteLocalEntry(root, trash, root + "/.kobo/Kobo"), "system folder cannot be deleted");
    require(!mayDeleteLocalEntry(root, trash, trash + "/../.kobo"), "trash traversal cannot bypass system protection");
    require(!mayDeleteLocalEntry(root, trash, trash + "/nested/../.."), "trash traversal cannot delete root");
    require(readOnlyLocalEntry(root, trash, root + "/.kobo"), "system folder shown as read-only");
    require(readOnlyLocalEntry(root, trash, root + "/.adds/app"), "system contents shown as read-only");
    require(readOnlyLocalEntry(root, trash, trash), "trash root shown as read-only");
    require(!readOnlyLocalEntry(root, trash, trash + "/nested"), "trash contents remain selectable");
    const QStringList protectedEntries = QStringList() << root + "/.kobo" << root + "/.adds" << trash;
    for (const QString &protectedEntry : protectedEntries) {
        QString error;
        require(!mayDeleteLocalEntry(root, trash, protectedEntry), "protected folder deletion denied");
        require(!renameLocalEntry(root, protectedEntry, "renamed-system", error), "protected folder rename denied");
        require(!moveLocalEntry(root, protectedEntry, root + "/moved-system", error), "protected folder move denied");
        require(!moveLocalEntry(root, protectedEntry, trash + "/protected", error, true), "protected folder trash move denied");
        require(QFileInfo(protectedEntry).isDir(), "protected folder preserved");
    }
    QString moveError;
    writeFile(root + "/race-source", "source");
    require(renameNoReplaceInRoot(root, root + "/race-source", root + "/race-dest", collideAtRename) == EEXIST,
            "destination created after preflight is never overwritten");
    QFile raceDest(root + "/race-dest");
    require(raceDest.open(QIODevice::ReadOnly) && raceDest.readAll() == "other" && QFileInfo(root + "/race-source").exists(),
            "concurrent collision preserves both files"); raceDest.close();
    require(renameNoReplaceInRoot(root, root + "/race-source", root + "/fallback-target", unsupportedRename, replaceReservation) == ESTALE
            && QFileInfo(root + "/race-source").exists(), "fallback detects substituted reservation");
    QFile replacement(root + "/fallback-target"); require(replacement.open(QIODevice::ReadOnly) && replacement.readAll() == "other",
            "fallback keeps substituted file"); replacement.close();
    writeFile(root + "/fallback-source", "fallback");
    require(renameNoReplaceInRoot(root, root + "/fallback-source", root + "/unsupported-dest", unsupportedRename) == 0
            && !QFileInfo(root + "/fallback-source").exists() && QFileInfo(root + "/unsupported-dest").exists(),
            "old-kernel fallback reserves and moves file");
    require(QDir().mkdir(root + "/fallback-dir"), "fallback directory fixture");
    require(renameNoReplaceInRoot(root, root + "/fallback-dir", root + "/fallback-moved", unsupportedRename) == 0
            && QFileInfo(root + "/fallback-moved").isDir(), "old-kernel fallback reserves and moves directory");
    require(::symlink(QFile::encodeName(root + "/race-source").constData(), QFile::encodeName(root + "/race-link").constData()) == 0,
            "leaf link race fixture");
    require(renameNoReplaceInRoot(root, root + "/race-link", root + "/race-target") == EPERM,
            "no-replace rename rejects a substituted symlink leaf");
    require(renameNoReplaceInRoot(root, root + "/race-source", root + "/alias/escape") != 0,
            "descriptor traversal rejects symlink in destination parent");
    swapParent = root + "/race-parent"; swapMoved = root + "/race-parent-moved"; swapOutside = tmp.path() + "/race-outside";
    require(QDir().mkdir(swapParent) && QDir().mkdir(swapOutside), "parent swap directories");
    writeFile(root + "/race-parent-source", "pinned");
    require(renameNoReplaceInRoot(root, root + "/race-parent-source", swapParent + "/result", swapDestinationParent) == 0,
            "rename uses opened parent despite pathname replacement");
    require(QFileInfo(swapMoved + "/result").isFile() && !QFileInfo(swapOutside + "/result").exists(),
            "swapped parent symlink cannot redirect destination");
    writeFile(root + "/to-move", "move");
    require(moveLocalEntry(root, root + "/to-move", root + "/moved", moveError), "normal move");
    require(moveLocalEntry(root, root + "/moved", trash + "/moved", moveError, true), "normal move to trash");
    require(QFileInfo(trash + "/moved").exists(), "trash move retained data");
    writeFile(root + "/collision", "existing");
    require(!moveLocalEntry(root, trash + "/moved", root + "/collision", moveError), "trash move cannot overwrite");
    require(!moveLocalEntry(root, trash + "/moved", root + "/.kobo/restored", moveError), "trash move cannot target protected folder");
    require(QFileInfo(trash + "/moved").exists(), "failed trash moves keep source");
    require(moveLocalEntry(root, trash + "/moved", root + "/restored", moveError), "move trash contents to normal folder");
    require(QFileInfo(root + "/restored").exists() && !QFileInfo(trash + "/moved").exists(), "restored move preserves data");
    require(!moveLocalEntry(root, trash + "/nested/link", root + "/bad-link", moveError), "trash symlink cannot be moved");
    const QString spareRoot = tmp.path() + "/spare-root";
    require(QDir().mkpath(spareRoot), "spare root");
    writeFile(spareRoot + "/user", "keep");
    require(!renameLocalEntry(spareRoot, spareRoot + "/user", ".KoBo", moveError), "rename to reserved name denied");
    require(!moveLocalEntry(spareRoot, spareRoot + "/user", spareRoot + "/.AdDs", moveError), "move to reserved name denied");
    require(!copyStagedTree(spareRoot, spareRoot + "/user", spareRoot + "/.KOBROWSE_TRASH", moveError), "copy to reserved name denied");
    require(QFileInfo(spareRoot + "/user").exists(), "reserved destinations preserve source");
    require(!mayDeleteLocalEntry(root, trash, root + "/alias"), "link outside trash cannot be deleted");
    require(mayDeleteLocalEntry(root, trash, trash + "/nested"), "trash entry can be deleted");
    require(removeTreeNoFollow(root, trash + "/nested"), "remove trash tree without following links");
    require(QFileInfo(root + "/Books/book.epub").exists() && QFileInfo(trash).isDir(),
            "link target and trash root survive");
    const QString folder = root + "/Archives";
    require(QDir().mkpath(folder), "archive folder");
    require(archiveDestination(folder, "book.fb2") == folder + "/book.fb2.zip", "first archive name");
    writeFile(folder + "/book.fb2.zip", "keep");
    writeFile(folder + "/book.fb2_1.zip", "keep");
    require(archiveDestination(folder, "book.fb2") == folder + "/book.fb2_2.zip", "archive counter");
    require(QDir().mkpath(root + "/.adds/kobrowse/sub"), "app data");
    require(QDir().mkpath(root + "/.adds/nm"), "menu directory");
    writeFile(root + "/.adds/kobrowse/.ini", "config");
    writeFile(root + "/.adds/nm/kobrowse", "menu");
    writeFile(root + "/.adds/nm/other", "other");
    writeFile(root + "/outside.txt", "retain");
    require(::symlink((root + "/outside.txt").toLocal8Bit().constData(),
                      (root + "/.adds/kobrowse/sub/link").toLocal8Bit().constData()) == 0, "cleanup symlink");
    const QString marker = root + "/.adds/kobrowse/uninstall";
    const QString plugin = root + "/plugin.so";
    writeFile(marker, "marker");
    writeFile(plugin, "plugin");
    QString uninstallError;
    require(!uninstallRequested(root) && !cleanupAppInstall(root, plugin, uninstallError), "marker prevents removal");
    require(QFile::remove(marker) && uninstallRequested(root), "marker removal requests uninstall");
    require(!cleanupAppInstall(root, root + "/missing.so", uninstallError), "missing plugin aborts uninstall");
    require(QFileInfo(root + "/.adds/kobrowse/.ini").exists(), "failure preserves data");
    require(cleanupAppInstall(root, plugin, uninstallError), "uninstall cleanup");
    require(!QFileInfo(plugin).exists() && !QFileInfo(root + "/.adds/kobrowse").exists(), "plugin removed and app data moved");
    const QStringList backups = QDir(trash).entryList(QStringList() << "kobrowse-uninstall-*", QDir::Dirs | QDir::NoDotAndDotDot);
    require(backups.size() == 1 && QFileInfo(trash + "/" + backups.first() + "/.ini").exists(), "config preserved in trash");
    require(!QFileInfo(root + "/.adds/nm/kobrowse").exists(), "app menu removed");
    require(QFileInfo(root + "/.adds/nm/other").exists() && QFileInfo(root + "/outside.txt").exists(),
            "other data and link target retained");
    const QString brokenRoot = tmp.path() + "/broken";
    require(QDir().mkpath(brokenRoot + "/.adds/kobrowse"), "uninstall error fixture");
    writeFile(brokenRoot + "/.adds/kobrowse/config.json", "{\"kobrowse\":{}}\n");
    writeFile(brokenRoot + "/.kobrowse_trash", "not a directory");
    writeFile(brokenRoot + "/plugin.so", "plugin");
    require(!cleanupAppInstall(brokenRoot, brokenRoot + "/plugin.so", uninstallError), "invalid trash aborts uninstall");
    require(QFileInfo(brokenRoot + "/.adds/kobrowse/config.json").exists()
            && QFileInfo(brokenRoot + "/plugin.so").exists(), "invalid trash preserves plugin and settings");
    require(::symlink("missing-target", (brokenRoot + "/.adds/kobrowse/uninstall").toLocal8Bit().constData()) == 0,
            "dangling marker fixture");
    require(!uninstallRequested(brokenRoot), "dangling marker is not absent");
    require(!uninstallRequested(tmp.path() + "/not-mounted"), "missing root is not uninstall request");

    require(minimumFirmwareSupported("serial,kernel,4.38.21908")
            && minimumFirmwareSupported("serial,kernel,4.38.23852")
            && minimumFirmwareSupported("serial,kernel,4.39.0")
            && minimumFirmwareSupported("serial,kernel,5.0.0")
            && minimumFirmwareSupported("00000000000,4.38.0,4.38.21908,4.38.0,4.38.0,00000000-0000-0000-0000-000000000386\n"),
            "minimum firmware 4.38.21908 and newer accepted");
    require(!minimumFirmwareSupported("serial,kernel,4.38.21907")
            && !minimumFirmwareSupported("serial,kernel,4.38.19086")
            && !minimumFirmwareSupported("serial,kernel,4.37.21586")
            && !minimumFirmwareSupported("serial,kernel,3.19.5761")
            && !minimumFirmwareSupported("4.38.21908")
            && !minimumFirmwareSupported("")
            && !minimumFirmwareSupported("invalid")
            && !minimumFirmwareSupported("00000000000,4.37.0,4.37.21586,4.37.0,4.37.0,00000000-0000-0000-0000-000000000384\n"),
            "older or malformed firmware rejected");

    const QString fwRoot = tmp.path() + "/fw-check";
    require(QDir().mkpath(fwRoot + "/.adds/kobrowse") && QDir().mkpath(fwRoot + "/.adds/nm")
            && QDir().mkpath(fwRoot + "/.kobo"), "firmware check fixture");
    writeFile(fwRoot + "/.adds/kobrowse/uninstall", "marker");
    writeFile(fwRoot + "/.adds/kobrowse/config.json", "{\"kobrowse\":{}}\n");
    writeFile(fwRoot + "/.adds/nm/kobrowse", "menu");
    writeFile(fwRoot + "/libkobrowse.so", "plugin");
    require(checkOnboardFirmware(fwRoot) == FirmwareUnavailable, "missing version file is unavailable, not unsupported");
    writeFile(fwRoot + "/outside-version", "00000000000,4.37.0,4.37.21586,4.37.0,4.37.0,id\n");
    require(::symlink((fwRoot + "/outside-version").toLocal8Bit().constData(),
                      (fwRoot + "/.kobo/version").toLocal8Bit().constData()) == 0, "version symlink fixture");
    require(checkOnboardFirmware(fwRoot) == FirmwareUnavailable, "symlinked version file is treated as unavailable");
    require(QFile::remove(fwRoot + "/.kobo/version"), "remove symlinked version");
    writeFile(fwRoot + "/.kobo/version", "truncated-or-corrupt\n");
    require(checkOnboardFirmware(fwRoot) == FirmwareUnavailable, "malformed version file does not force auto-uninstall");
    writeFile(fwRoot + "/.kobo/version", "00000000000,4.38.0,4.38.21908,4.38.0,4.38.0,id\n");
    require(checkOnboardFirmware(fwRoot) == FirmwareSupported, "supported onboard firmware detected");
    writeFile(fwRoot + "/.kobo/version", "00000000000,4.37.0,4.37.21586,4.37.0,4.37.0,id\n");
    QByteArray detectedVersion;
    require(checkOnboardFirmware(fwRoot, &detectedVersion) == FirmwareUnsupported
            && detectedVersion.contains("4.37.21586"), "unsupported onboard firmware detected");
    require(requestAppUninstall(fwRoot, &uninstallError) && uninstallRequested(fwRoot),
            "automatic uninstall removes uninstall marker");
    require(cleanupAppInstall(fwRoot, fwRoot + "/libkobrowse.so", uninstallError)
            && !QFileInfo(fwRoot + "/libkobrowse.so").exists()
            && !QFileInfo(fwRoot + "/.adds/kobrowse").exists()
            && !QFileInfo(fwRoot + "/.adds/nm/kobrowse").exists(),
            "auto-uninstall cleans up plugin, menu and moves app dir to trash");

    // Text document codec, safety, atomic save, Markdown rendering & book-tracking checks.
    const QString textRoot = tmp.path() + "/text-onboard";
    const QString textTrash = textRoot + "/.kobrowse_trash";
    require(QDir().mkpath(textRoot + "/Notes") && QDir().mkpath(textRoot + "/Books/Sub")
            && QDir().mkpath(textRoot + "/.adds/kobrowse/logs"), "text root fixtures");
    writeFile(textRoot + "/Notes/only-text.txt", "hello\n");
    writeFile(textRoot + "/Notes/readme.md", "# Title\n");
    writeFile(textRoot + "/Books/Sub/novel.fb2.zip", "fb2zip");
    require(!pathContainsBookFiles(textRoot, textRoot + "/Notes")
            && !pathContainsBookFiles(textRoot, textRoot + "/Notes/only-text.txt")
            && pathContainsBookFiles(textRoot, textRoot + "/Books")
            && pathContainsBookFiles(textRoot, textRoot + "/Books/Sub/novel.fb2.zip"),
            "pathContainsBookFiles distinguishes book trees from text-only trees");
    require(::symlink((textRoot + "/Books").toLocal8Bit().constData(),
                      (textRoot + "/Notes/book-link").toLocal8Bit().constData()) == 0,
            "create symlink to book dir");
    require(!pathContainsBookFiles(textRoot, textRoot + "/Notes"),
            "pathContainsBookFiles does not traverse symlinks");
    require(QFile::remove(textRoot + "/Notes/book-link"), "remove book-link fixture");

    {
        require(QDir().mkpath(textRoot + "/PasteDest"), "paste dest");
        PasteRequest textPaste;
        textPaste.root = textRoot;
        textPaste.trash = textTrash;
        textPaste.directory = textRoot + "/PasteDest";
        textPaste.sources = QStringList() << (textRoot + "/Notes/only-text.txt");
        const PasteOutcome textOut = runPaste(textPaste, nullptr);
        require(textOut.done == 1 && !textOut.affectedBooks, "copying .txt does not flag affectedBooks");

        PasteRequest bookPaste = textPaste;
        bookPaste.sources = QStringList() << (textRoot + "/Books");
        const PasteOutcome bookOut = runPaste(bookPaste, nullptr);
        require(bookOut.done == 1 && bookOut.affectedBooks, "copying folder with books flags affectedBooks");
    }

    {
        QString createdPath, err;
        require(createLocalTextFile(textRoot, textRoot + "/Notes", QString::fromUtf8("заметка"),
                                    createdPath, err, false, false)
                && createdPath == textRoot + QString::fromUtf8("/Notes/заметка.txt")
                && QFileInfo(createdPath).isFile(),
                "createLocalTextFile appends .txt when extension omitted");
        require(!createLocalTextFile(textRoot, textRoot + "/Notes", QString::fromUtf8("заметка"),
                                     createdPath, err, false, false),
                "createLocalTextFile refuses overwriting existing file");
        require(createLocalTextFile(textRoot, textRoot + "/Notes", QString::fromUtf8("описание.md"),
                                    createdPath, err, false, false)
                && createdPath.endsWith(QString::fromUtf8("/описание.md")),
                "createLocalTextFile preserves .md extension");
        require(createLocalTextFile(textRoot, textRoot + "/Notes", QString::fromUtf8("cfg.json"),
                                    createdPath, err, false, false)
                && createdPath.endsWith(QString::fromUtf8("/cfg.json"))
                && createLocalTextFile(textRoot, textRoot + "/Notes", QString::fromUtf8("reader.ini"),
                                       createdPath, err, false, false)
                && createdPath.endsWith(QString::fromUtf8("/reader.ini")),
                "createLocalTextFile preserves .json and .ini extensions");
        require(!createLocalTextFile(textRoot, textRoot + "/Notes", QString::fromUtf8("книга.epub"),
                                     createdPath, err, false, false)
                && !createLocalTextFile(textRoot, textRoot + "/Notes", QString::fromUtf8("../escape.txt"),
                                        createdPath, err, false, false),
                "createLocalTextFile rejects non-text extensions and path traversal");

        // Protected .adds log: readable as read-only when allowAdds=false, editable when allowAdds=true.
        const QString logPath = textRoot + "/.adds/kobrowse/logs/kobrowse_general.log";
        writeFile(logPath, "2026-12-04 boot ok\r\nline 2\r\n");
        TextDocumentData logDoc;
        require(loadTextDocument(textRoot, textTrash, logPath, false, false, logDoc, err)
                && logDoc.readOnly && logDoc.crlf && logDoc.encoding == TextUtf8
                && logDoc.text == QString::fromUtf8("2026-12-04 boot ok\nline 2\n"),
                "protected .adds log loads read-only with normalized LF and CRLF flag");
        TextDocumentEncoding logEnc = logDoc.encoding;
        require(!saveTextDocument(textRoot, textTrash, logPath, QString::fromUtf8("tampered\n"),
                                  logEnc, logDoc.crlf, false, false, err),
                "saving into protected .adds is rejected when allowAdds is false");
        require(saveTextDocument(textRoot, textTrash, logPath, QString::fromUtf8("updated\nsecond"),
                                 logEnc, logDoc.crlf, true, false, err),
                "saving into .adds succeeds when allowAdds is true");
        QFile rawLog(logPath);
        require(rawLog.open(QIODevice::ReadOnly) && rawLog.readAll() == QByteArray("updated\r\nsecond"),
                "saving preserves CRLF line endings atomically");
        rawLog.close();

        // CP1251 Cyrillic decode + round-trip save + automatic UTF-8 upgrade for non-CP1251 symbols.
        const QString cpPath = textRoot + "/Notes/legacy-cp1251.txt";
        // "Привет, ёжик!" in Windows-1251
        const QByteArray cpBytes("\xCF\xf0\xe8\xe2\xe5\xf2, \xb8\xe6\xe8\xea!", 13);
        writeFile(cpPath, cpBytes);
        TextDocumentData cpDoc;
        require(loadTextDocument(textRoot, textTrash, cpPath, false, false, cpDoc, err)
                && cpDoc.encoding == TextCp1251
                && cpDoc.text == QString::fromUtf8("Привет, ёжик!"),
                "Windows-1251 Cyrillic text auto-detected and decoded");
        TextDocumentEncoding usedEnc = cpDoc.encoding;
        require(saveTextDocument(textRoot, textTrash, cpPath, QString::fromUtf8("Привет, мир!"),
                                 usedEnc, false, false, false, err)
                && usedEnc == TextCp1251,
                "pure Cyrillic edit preserves CP1251 encoding");
        usedEnc = cpDoc.encoding;
        require(saveTextDocument(textRoot, textTrash, cpPath, QString::fromUtf8("Привет ✓"),
                                 usedEnc, false, false, false, err)
                && usedEnc == TextUtf8,
                "characters outside CP1251 upgrade cleanly to UTF-8 without data loss");

        // UTF-16LE with BOM round-trip.
        const QString u16Path = textRoot + "/Notes/utf16.txt";
        const QByteArray u16Bytes("\xFF\xFE\x1F\x04\x40\x04\x38\x04", 8); // "При"
        writeFile(u16Path, u16Bytes);
        TextDocumentData u16Doc;
        require(loadTextDocument(textRoot, textTrash, u16Path, false, false, u16Doc, err)
                && u16Doc.encoding == TextUtf16Le
                && u16Doc.text == QString::fromUtf8("При"),
                "UTF-16LE BOM decoded");
        usedEnc = u16Doc.encoding;
        require(saveTextDocument(textRoot, textTrash, u16Path, QString::fromUtf8("При!"),
                                 usedEnc, false, false, false, err)
                && usedEnc == TextUtf16Le,
                "UTF-16LE BOM preserved on save");

        {
            const QString path = textRoot + "/Notes/roundtrip.txt";
            const QString sample = QString::fromUtf8("Привет\r\nмир\nстрока\r");
            for (TextDocumentEncoding encoding : {TextUtf8, TextUtf8Bom, TextUtf16Le, TextUtf16Be, TextCp1251}) {
                const QByteArray endings("DLR");
                auto chosen = encoding;
                const QByteArray bytes = encodeTextBytes(sample, chosen, false, &endings);
                writeFile(path, bytes);
                TextDocumentData doc;
                require(loadTextDocument(textRoot, textTrash, path, false, false, doc, err)
                        && doc.encoding == encoding && doc.lineEndings == endings,
                        "all supported encodings preserve LF, CRLF and CR in the decoded format");
                QByteArray digest;
                TextSaveOptions options;
                options.expectedDigest = &doc.diskDigest;
                options.savedDigest = &digest;
                options.lineEndings = &doc.lineEndings;
                options.preserveEncoding = true;
                require(saveTextDocument(textRoot, textTrash, path, doc.text, chosen, false, false, false, err, options)
                        && digest == doc.diskDigest, "save round-trips encoding, BOM and mixed line endings byte for byte");
                QFile actual(path);
                require(actual.open(QIODevice::ReadOnly) && actual.readAll() == bytes, "round-trip bytes verified");
                if (encoding == TextCp1251) {
                    require(!saveTextDocument(textRoot, textTrash, path, doc.text + QString::fromUtf8("✓"),
                                              chosen, false, false, false, err, options)
                            && chosen == TextCp1251 && actual.seek(0) && actual.readAll() == bytes,
                            "editor save refuses unrepresentable symbols without changing the source");
                }
                options.expectedDigest = nullptr;
                options.createOnly = true;
                require(!saveTextDocument(textRoot, textTrash, path, doc.text, chosen, false, false, false, err, options),
                        "save-copy target cannot overwrite an existing file");
            }
        }

        // Binary NUL rejection, symlink rejection, >200 KB inspect size, >1 MB cap.
        const QString binPath = textRoot + "/Notes/binary.txt";
        writeFile(binPath, QByteArray("abc\0def", 7));
        require(!loadTextDocument(textRoot, textTrash, binPath, false, false, cpDoc, err),
                "binary file with NUL bytes rejected");

        const QString symTxt = textRoot + "/Notes/link.txt";
        require(::symlink(cpPath.toLocal8Bit().constData(), symTxt.toLocal8Bit().constData()) == 0, "text symlink");
        qint64 inspectedSize = 0;
        usedEnc = TextUtf8;
        require(inspectTextDocument(textRoot, textTrash, symTxt, inspectedSize, err) == TextInspectError
                && !loadTextDocument(textRoot, textTrash, symTxt, false, false, cpDoc, err)
                && !saveTextDocument(textRoot, textTrash, symTxt, QString::fromUtf8("x"), usedEnc, false, false, false, err),
                "symlink text file rejected on inspect, load, and save");

        const QString largePath = textRoot + "/Notes/large.log";
        writeFile(largePath, QByteArray(520 * 1024, 'a'));
        TextDocumentData largeDoc;
        require(inspectTextDocument(textRoot, textTrash, largePath, inspectedSize, err) == TextInspectOk
                && inspectedSize == 520 * 1024
                && loadTextDocument(textRoot, textTrash, largePath, false, false, largeDoc, err),
                "files over 512 KiB can load without a warning below the 1 MiB cap");
        writeFile(largePath, QByteArray(int(kTextEditorMaxBytes), 'a'));
        require(inspectTextDocument(textRoot, textTrash, largePath, inspectedSize, err) == TextInspectOk,
                "the 1 MiB input limit is inclusive");

        const QString hugePath = textRoot + "/Notes/huge.log";
        writeFile(hugePath, QByteArray(int(kTextEditorMaxBytes) + 64, 'a'));
        require(inspectTextDocument(textRoot, textTrash, hugePath, inspectedSize, err) == TextInspectTooLarge,
                "files exceeding 1 MB cap rejected before loading into RAM");

        const QString html = renderMarkdownToHtml(QString::fromUtf8(
            "# Заголовок\n\nТекст с **жирным**, *курсивом* и `<script>`.\n\n- Пункт 1\n- Пункт 2\n\n```sh\necho <ok>\n```\n"));
        require(html.contains("</h1>") && html.contains("<b>") && html.contains("<i>")
                && html.contains("kobrowse-md:bullet") && html.contains(QString::fromUtf8("Пункт 1")) && html.contains("</pre>")
                && html.contains("&lt;script&gt;") && html.contains("&lt;ok&gt;")
                && !html.contains("<script>"),
                "renderMarkdownToHtml formats Markdown and escapes raw HTML");

        const QString plan = renderMarkdownToHtml(QString::fromUtf8(
            "## Порядок\n\n_Один заход — три измерения._\n\n"
            "2. Книги:\n   - Подпункт с именем snake_case_name\n\n"
            "**`kobalt-system-crc:<size>:<crc>`**\n\n"
            "```\nA → B\n    └→ C\n```\n"), 16, 40);
        require(plan.contains(QString::fromUtf8("<i>Один заход — три измерения.</i>"))
                && plan.contains("font-family:'IBM Plex Mono';font-size:40px;")
                && plan.contains("</h2><hr/>") && plan.contains("snake_case_name")
                && plan.contains("<b><code ") && plan.contains("&lt;size&gt;:&lt;crc&gt;</code></b>")
                && plan.contains(QString::fromUtf8("A → B\n    └→ C</code></pre>")) && plan.contains("text-indent:-"),
                "Markdown plan keeps emphasis, code whitespace, heading rules and nested list indentation");

        const QString fitted = renderMarkdownToHtml(QStringLiteral("`inline`\n\n```\nA -> B\n    C\n```"), 16, 40,
            [](const QStringList &lines) { return lines.size() == 2 ? 28 : 40; });
        require(fitted.contains("font-size:40px;") && fitted.contains("<code style=\"font-size:28px;\">A -&gt; B\n    C</code>"),
                "code block fitting keeps source columns and does not resize inline code");

        const QString table = renderMarkdownToHtml(QString::fromUtf8(
            "| Name | Value |\n\n| --- | ---: |\n\n| **Bold** | <raw> |\n\n- [x] Done\n- [ ] Later"));
        require(table.contains("<th>Name</th>") && table.contains("<td>&lt;raw&gt;</td>")
                && table.contains("kobrowse-md:checked") && table.contains("kobrowse-md:unchecked"),
                "Markdown preview renders spaced pipe tables and task lists safely");

        const QString orderedMd = renderMarkdownToHtml(QString::fromUtf8(
            "5. **Повторные проверки в одном окне / режиме**\n"
            "   вторая строка описания пятого пункта\n"
            "6. **Рефакторинг**\n"));
        require(orderedMd.contains(QString::fromUtf8("<b>5.</b> "))
                && orderedMd.contains(QString::fromUtf8("<b>6.</b> "))
                && orderedMd.contains(QString::fromUtf8("вторая строка описания пятого пункта"))
                && !orderedMd.contains("margin-left:-"),
                "renderMarkdownToHtml preserves explicit ordered item numbers across continuations without negative margins");
    }

    QTextStream(stdout) << "Filesystem tests passed\n";
    return 0;
}
