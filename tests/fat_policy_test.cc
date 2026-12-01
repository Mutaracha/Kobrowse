#include "../src/file_mutations.h"
#include <QCoreApplication>
#include <QFile>
#include <QMap>
#include <QTextStream>
#include <cstdlib>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/msdos_fs.h>
#include <unistd.h>

static int oldKernel(int, const char *, int, const char *) { return ENOSYS; }
static int renameCalls = 0;
static bool failRollback = false;
static int failCaseRename(const QString &root, const QString &source, const QString &destination) {
    ++renameCalls;
    if (renameCalls == 2 || (renameCalls == 3 && failRollback)) return EIO;
    return renameNoReplaceInRoot(root, source, destination, oldKernel);
}
static void require(bool ok, const char *message) {
    if (!ok) { QTextStream(stderr) << "FAIL: " << message << '\n'; std::exit(1); }
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    require(argc == 2, "mounted FAT test directory required");
    const QString root = QString::fromLocal8Bit(argv[1]) + "/onboard";
    const QString trash = root + "/.kobrowse_trash";
    require(QDir().mkpath(root + "/.kobo/Kobo") && QDir().mkpath(root + "/.adds/app")
            && QDir().mkpath(trash + "/nested"), "create FAT fixture");
    QFile sentinel(root + "/.kobo/Kobo/keep");
    require(sentinel.open(QIODevice::WriteOnly) && sentinel.write("keep") == 4, "write sentinel");
    sentinel.close();
    // Linux's FAT ioctl provides the actual 8.3 alias, not an inferred name.
    QMap<QString, QString> shortNames;
    int fd = ::open(QFile::encodeName(root).constData(), O_RDONLY | O_DIRECTORY);
    require(fd >= 0, "open FAT directory");
    for (;;) {
        struct __fat_dirent names[2] = {};
        const int result = ::ioctl(fd, VFAT_IOCTL_READDIR_BOTH, names);
        require(result >= 0, "read FAT short names");
        if (result == 0) break;
        if (names[1].d_reclen) shortNames.insert(QFile::decodeName(names[1].d_name), QFile::decodeName(names[0].d_name));
    }
    ::close(fd);
    require(shortNames.contains(".kobrowse_trash"), "trash has actual FAT short alias");
    QStringList paths = QStringList() << root + "/.kobo" << root + "/.KOBO"
        << root + "/.adds" << root + "/.ADDS" << trash;
    const char *const protectedNames[] = { ".kobo", ".adds", ".kobrowse_trash" };
    for (const char *name : protectedNames)
        if (shortNames.contains(QLatin1String(name))) paths << root + "/" + shortNames.value(QLatin1String(name));
    for (const QString &path : paths) {
        QString error;
        require(QFileInfo(path).isDir(), "protected spelling resolves on FAT");
        require(protectedLocalPath(root, path), "protected spelling recognized");
        require(readOnlyLocalEntry(root, trash, path), "protected spelling cannot be selected");
        require(!mayDeleteLocalEntry(root, trash, path), "protected deletion denied");
        require(!renameLocalEntry(root, path, "renamed", error), "protected rename denied");
        require(!moveLocalEntry(root, path, root + "/moved", error), "protected move denied");
        require(!moveLocalEntry(root, path, trash + "/moved", error, true), "protected trash move denied");
        require(!copyStagedTree(root, path, root + "/protected-copy", error), "protected copy source denied");
        require(QFileInfo(path).isDir(), "protected directory still exists");
    }
    const QString koboAlias = shortNames.contains(".kobo") ? root + "/" + shortNames.value(".kobo") : root + "/.KOBO";
    require(protectedLocalPath(root, koboAlias, false, true), "kobo alias root stays protected with permission");
    require(!protectedLocalPath(root, koboAlias + "/Kobo", false, true), "kobo alias contents follow session permission");
    require(protectedLocalPath(root, root + "/.adds/app", false, true), "kobo permission does not grant adds");
    require(!mayDeleteLocalEntry(root, trash, trash + "/../.kobo"), "trash traversal denied");
    require(!readOnlyLocalEntry(root, trash, trash + "/nested"), "trash contents remain selectable");
    require(mayDeleteLocalEntry(root, trash, trash + "/nested"), "trash contents can be deleted");
    const QString longName = QString(250, QLatin1Char('x')) + ".txt";
    QFile longFile(root + "/" + longName); require(longFile.open(QIODevice::WriteOnly) && longFile.write("long") == 4, "long FAT name fixture"); longFile.close();
    QString error;
    require(moveEntryToTrash(root, trash, longFile.fileName(), error), "FAT long name goes to trash without truncation");
    const QFileInfoList wrappers = QDir(trash).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    QString fullPath;
    for (const QFileInfo &wrapper : wrappers)
        if (QFileInfo(wrapper.absoluteFilePath() + "/" + longName).isFile()) fullPath = wrapper.absoluteFilePath() + "/" + longName;
    QFile stored(fullPath);
    require(!fullPath.isEmpty() && stored.open(QIODevice::ReadOnly) && stored.readAll() == "long", "FAT preserves exact long filename and content"); stored.close();
    const QString unicodeName = QString(125, QChar(0x044f)) + ".txt";
    QFile unicodeFile(root + "/" + unicodeName);
    require(unicodeFile.open(QIODevice::WriteOnly) && unicodeFile.write("utf8") == 4, "FAT unicode long name fixture"); unicodeFile.close();
    require(moveEntryToTrash(root, trash, unicodeFile.fileName(), error), "FAT unicode long name goes to trash");
    const QFileInfoList unicodeWrappers = QDir(trash).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    QString unicodePath;
    for (const QFileInfo &wrapper : unicodeWrappers)
        if (QFileInfo(wrapper.absoluteFilePath() + "/" + unicodeName).isFile()) unicodePath = wrapper.absoluteFilePath() + "/" + unicodeName;
    QFile unicodeStored(unicodePath);
    require(!unicodePath.isEmpty() && unicodeStored.open(QIODevice::ReadOnly) && unicodeStored.readAll() == "utf8",
            "FAT keeps unicode long filename and content"); unicodeStored.close();
    QFile caseFile(root + "/two.txt");
    require(caseFile.open(QIODevice::WriteOnly) && caseFile.write("two") == 3, "case-only FAT fixture"); caseFile.close();
    error = QString::fromUtf8("stale error");
    require(renameLocalEntry(root, root + "/two.txt", "TWO.TXT", error) && error.isEmpty(), "case-only rename on FAT clears stale error");
    require(QDir(root).entryList(QDir::Files | QDir::Hidden).contains("TWO.TXT"), "case-only spelling changes on disk");
    QFile upper(root + "/TWO.TXT"); require(upper.open(QIODevice::ReadOnly) && upper.readAll() == "two", "case-only rename preserves contents"); upper.close();
    QFile collision(root + "/other.txt"); require(collision.open(QIODevice::WriteOnly) && collision.write("other") == 5, "collision fixture"); collision.close();
    require(!renameLocalEntry(root, root + "/TWO.TXT", "OTHER.TXT", error), "case rename does not replace another file");
    require(collision.open(QIODevice::ReadOnly) && collision.readAll() == "other", "case collision preserves destination"); collision.close();
    require(QDir().mkdir(root + "/MixedDir") && renameLocalEntry(root, root + "/MixedDir", "MIXEDDIR", error)
            && QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot).contains("MIXEDDIR"), "case-only directory rename on FAT");
    QFile rollbackFile(root + "/rollback.txt");
    require(rollbackFile.open(QIODevice::WriteOnly) && rollbackFile.write("rollback") == 8, "rollback fixture"); rollbackFile.close();
    renameCalls = 0; failRollback = false;
    require(!renameLocalEntry(root, rollbackFile.fileName(), "ROLLBACK.TXT", error, false, false, failCaseRename)
            && renameCalls == 3, "failed final rename invokes rollback");
    require(rollbackFile.open(QIODevice::ReadOnly) && rollbackFile.readAll() == "rollback", "rollback restores original data"); rollbackFile.close();
    require(QDir(root).entryList(QStringList() << ".kobrowse-rename-*", QDir::Dirs | QDir::Hidden).isEmpty(), "successful rollback removes empty stage");
    QFile retainedFile(root + "/retain.txt");
    require(retainedFile.open(QIODevice::WriteOnly) && retainedFile.write("important") == 9, "retained fixture"); retainedFile.close();
    renameCalls = 0; failRollback = true;
    require(!renameLocalEntry(root, retainedFile.fileName(), "RETAIN.TXT", error, false, false, failCaseRename)
            && renameCalls == 3, "failed rollback reported");
    const QStringList retainedDirs = QDir(root).entryList(QStringList() << ".kobrowse-rename-*", QDir::Dirs | QDir::Hidden);
    require(retainedDirs.size() == 1, "failed rollback keeps stage directory");
    const QString retainedPath = root + QLatin1Char('/') + retainedDirs.first() + QLatin1String("/retain.txt");
    QFile retained(retainedPath);
    require(error.contains(retainedPath) && retained.open(QIODevice::ReadOnly) && retained.readAll() == "important",
            "failed rollback reports original name and retains data"); retained.close();
    QFile raceFile(root + "/atomic-source"); require(raceFile.open(QIODevice::WriteOnly) && raceFile.write("source") == 6, "FAT atomic source"); raceFile.close();
    QFile raceDest(root + "/atomic-dest"); require(raceDest.open(QIODevice::WriteOnly) && raceDest.write("keep") == 4, "FAT atomic target"); raceDest.close();
    require(renameNoReplaceInRoot(root, raceFile.fileName(), raceDest.fileName()) == EEXIST, "FAT no-overwrite primitive supported");
    require(renameNoReplaceInRoot(root, raceFile.fileName(), raceDest.fileName(), oldKernel) == EEXIST,
            "FAT old-kernel reservation refuses existing file");
    require(raceDest.open(QIODevice::ReadOnly) && raceDest.readAll() == "keep" && QFileInfo(raceFile.fileName()).exists(), "FAT collision preserves both"); raceDest.close();
    QFile fallback(root + "/old-kernel-source"); require(fallback.open(QIODevice::WriteOnly) && fallback.write("keep") == 4, "FAT fallback fixture"); fallback.close();
    require(renameNoReplaceInRoot(root, fallback.fileName(), root + "/old-kernel-dest", oldKernel) == 0,
            "FAT old-kernel reservation fallback works");
    require(QDir().mkdir(root + "/old-kernel-dir")
            && renameNoReplaceInRoot(root, root + "/old-kernel-dir", root + "/old-kernel-dir-dest", oldKernel) == 0,
            "FAT old-kernel directory fallback works");
    // Вставка на FAT: блочное копирование с токеном отмены — тот же путь, что
    // и на устройстве: временный файл, сброс на диск, перенос прав, публикация.
    {
        require(QDir().mkpath(root + "/Books"), "copy destination on FAT");
        QByteArray payload(1024 * 1024, 'c');
        QFile copySource(root + "/copy-source.fb2");
        require(copySource.open(QIODevice::WriteOnly) && copySource.write(payload) == payload.size(),
                "chunked copy source on FAT");
        copySource.close();
        OperationCancel token;
        QString copyError;
        const bool copied = copyStagedTree(root, copySource.fileName(), root + "/Books/copied.fb2", copyError,
                                           nullptr, false, false, &token, nullptr);
        require(copied, copyError.toUtf8().constData());
        // На FAT режим синтезируется из опций монтирования, терять нечего:
        // предупреждение о правах здесь было бы ложным на каждой копии.
        require(copyError.isEmpty(), "chunked copy on FAT reports no permission warning");
        QFile copyResult(root + "/Books/copied.fb2");
        require(copyResult.open(QIODevice::ReadOnly) && copyResult.readAll() == payload,
                "chunked copy keeps content on FAT");
        copyResult.close();
        require(QFile::remove(copyResult.fileName()) && QFile::remove(copySource.fileName()),
                "chunked copy fixtures removed");
    }
    require(sentinel.open(QIODevice::ReadOnly) && sentinel.readAll() == "keep", "sentinel unchanged");
    QTextStream(stdout) << "FAT protected-folder tests passed\n";
}
