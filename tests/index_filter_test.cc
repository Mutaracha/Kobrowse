// Тест фильтра индексации Nickel (readdir/readdir64/readdir_r/readdir64_r):
// 1. Чистые правила фильтрации (изображения, текстовые файлы редактора, элементы с точкой,
//    системные каталоги .kobo / .kobo-images / .adobe-digital-editions, папки вида notes.txt/).
// 2. Реальный ELF GOT-перехват в тестовом libQt5Core.so.5 (включая неразрешённые ленивые PLT-слоты
//    и цепочку поверх уже установленного хука libdfh.so).
// 3. Потокобезопасный обход фильтра через KobrowseDirBypassScope параллельно с фоновым сканером.

#undef _FILE_OFFSET_BITS
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _LARGEFILE64_SOURCE
#define _LARGEFILE64_SOURCE
#endif

#include "../src/index_filter.h"
#include "../src/can_suspend_elf.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <iostream>
#include <link.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern "C" void *nh_dlhook(void *handle, const char *symname, void *target) {
    if (!handle || !symname || !target) return nullptr;
    struct link_map *lm = nullptr;
    if (::dlinfo(handle, RTLD_DI_LINKMAP, &lm) != 0 || !lm) return nullptr;

    struct SlotSearch {
        uintptr_t base;
        const char *sym;
        void **slot;
    } search = { static_cast<uintptr_t>(lm->l_addr), symname, nullptr };

    ::dl_iterate_phdr([](struct dl_phdr_info *info, size_t, void *data) -> int {
        SlotSearch *s = static_cast<SlotSearch *>(data);
        if (static_cast<uintptr_t>(info->dlpi_addr) != s->base) return 0;
        s->slot = slotOfSymbol(info, s->sym);
        return 1;
    }, &search);

    if (!search.slot) return nullptr;
    void *orig = ::dlsym(handle, symname);
    if (!orig) return nullptr;

    const long pageSize = ::sysconf(_SC_PAGESIZE);
    if (pageSize <= 0) return nullptr;
    void *page = reinterpret_cast<void *>(
        reinterpret_cast<uintptr_t>(search.slot) & ~static_cast<uintptr_t>(pageSize - 1));
    if (::mprotect(page, static_cast<size_t>(pageSize), PROT_READ | PROT_WRITE) != 0)
        return nullptr;

    *search.slot = target;
    return orig;
}

static void require(bool ok, const char *message) {
    if (!ok) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

static void makeFile(const std::string &path) {
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    require(fd >= 0, ("create file " + path).c_str());
    ::close(fd);
}

static void makeDir(const std::string &path) {
    require(::mkdir(path.c_str(), 0755) == 0 || errno == EEXIST,
            ("create dir " + path).c_str());
}

static bool contains(const std::vector<std::string> &items, const std::string &name) {
    return std::find(items.begin(), items.end(), name) != items.end();
}

typedef int (*EnumerateDirFn)(const char *path, char outNames[][256], int maxNames);

static std::vector<std::string> callEnumerate(EnumerateDirFn fn, const std::string &path) {
    char raw[64][256];
    const int n = fn(path.c_str(), raw, 64);
    require(n >= 0, ("enumerate " + path).c_str());
    std::vector<std::string> names;
    for (int i = 0; i < n; ++i) {
        if (std::strcmp(raw[i], ".") == 0 || std::strcmp(raw[i], "..") == 0) continue;
        names.push_back(raw[i]);
    }
    std::sort(names.begin(), names.end());
    return names;
}

int main(int argc, char **argv) {
    require(argc == 4, "expected tempRoot, fakeQtCoreSo, fakeDfhSo");
    const std::string root = argv[1];
    const char *fakeQtPath = argv[2];
    const char *fakeDfhPath = argv[3];

    // 1. Базовые предикаты имён и системных путей
    require(indexFilterIsImageName("cover.JPG") && indexFilterIsImageName(".hidden.png")
            && indexFilterIsImageName("scan.tiff") && indexFilterIsImageName("diagram.svg")
            && indexFilterIsImageName("art.webp") && !indexFilterIsImageName(".jpg")
            && !indexFilterIsImageName("novel.epub"),
            "image extension classifier");
    require(indexFilterIsEditorTextName("notes.TXT") && indexFilterIsEditorTextName("README.md")
            && indexFilterIsEditorTextName("kobrowse.json") && indexFilterIsEditorTextName("app.log")
            && indexFilterIsEditorTextName("Kobo.ini") && indexFilterIsEditorTextName("app.CONF") && !indexFilterIsEditorTextName(".txt")
            && !indexFilterIsEditorTextName("book.fb2"),
            "editor text extension classifier");
    require(indexFilterPathInProtectedSystemDir("/mnt/onboard/.kobo")
            && indexFilterPathInProtectedSystemDir("/mnt/onboard/.kobo/kepub")
            && indexFilterPathInProtectedSystemDir("/mnt/onboard/.kobo-images/12/34")
            && indexFilterPathInProtectedSystemDir("/mnt/onboard/.adobe-digital-editions/Books")
            && !indexFilterPathInProtectedSystemDir("/mnt/onboard/.kobrowse_trash")
            && !indexFilterPathInProtectedSystemDir("/mnt/onboard/.adds/kobrowse"),
            "protected Kobo/ADE directory detection");

    // 2. Создаём структуру каталогов на диске
    makeDir(root + "/Books");
    makeFile(root + "/Books/novel.epub");
    makeFile(root + "/Books/story.kepub.epub");
    makeFile(root + "/Books/manual.pdf");
    makeFile(root + "/Books/classic.fb2");
    makeFile(root + "/Books/manga.cbz");
    makeFile(root + "/Books/cover.jpg");
    makeFile(root + "/Books/illustration.PNG");
    makeFile(root + "/Books/notes.txt");
    makeFile(root + "/Books/readme.MD");
    makeFile(root + "/Books/debug.log");
    makeFile(root + "/Books/meta.json");
    makeFile(root + "/Books/config.ini");
    makeFile(root + "/Books/.dotnote");
    makeDir(root + "/Books/.dotfolder");
    makeDir(root + "/Books/folder-ending.txt");
    makeFile(root + "/Books/folder-ending.txt/inside.epub");

    makeDir(root + "/.adds");
    makeFile(root + "/.adds/icon.png");
    makeFile(root + "/.adds/kobrowse.json");
    makeDir(root + "/.kobrowse_trash");
    makeFile(root + "/.kobrowse_trash/trashed.jpg");

    makeDir(root + "/.kobo");
    makeFile(root + "/.kobo/KoboReader.sqlite");
    makeFile(root + "/.kobo/splash.png");
    makeFile(root + "/.kobo/notes.txt");
    makeDir(root + "/.kobo-images");
    makeFile(root + "/.kobo-images/thumb.jpg");
    makeDir(root + "/.adobe-digital-editions");
    makeFile(root + "/.adobe-digital-editions/license.json");

    // Вне целевого префикса фильтрация не должна срабатывать вовсе.
    const std::string outsideDir = root + "_outside";
    makeDir(outsideDir);
    makeFile(outsideDir + "/sysicon.png");
    makeFile(outsideDir + "/syslog.log");
    makeFile(outsideDir + "/.sysdot");

    setNickelIndexFilterCustomRoot(root.c_str());
    setNickelIndexFilterOptions(true, true, true);

    // 3. Загружаем fake libQt5Core.so.5 и устанавливаем хук ДО первого вызова readdir64/readdir_r
    //    (проверяет корректную обработку неразрешённых ленивых PLT-трамплинов!).
    void *qtLib = ::dlopen(fakeQtPath, RTLD_LAZY | RTLD_GLOBAL);
    require(qtLib != nullptr, "dlopen fake libQt5Core.so.5");

    auto enumReaddir = reinterpret_cast<EnumerateDirFn>(::dlsym(qtLib, "qt_enum_readdir"));
    auto enumReaddir64 = reinterpret_cast<EnumerateDirFn>(::dlsym(qtLib, "qt_enum_readdir64"));
    auto enumReaddirR = reinterpret_cast<EnumerateDirFn>(::dlsym(qtLib, "qt_enum_readdir_r"));
    auto enumReaddir64R = reinterpret_cast<EnumerateDirFn>(::dlsym(qtLib, "qt_enum_readdir64_r"));
    require(enumReaddir && enumReaddir64 && enumReaddirR && enumReaddir64R,
            "resolve fake libQt5Core enumeration functions");

    const int hooked = installNickelIndexFilterHooks("libQt5Core.so.5", &nh_dlhook);
    require(hooked == 4, "all 4 readdir symbols hooked in fake libQt5Core.so.5");

    // Проверяем все 4 варианта (readdir, readdir64, readdir_r, readdir64_r) с настройками по умолчанию (1, 1, 1).
    EnumerateDirFn allVariants[] = { enumReaddir, enumReaddir64, enumReaddirR, enumReaddir64R };
    for (EnumerateDirFn fn : allVariants) {
        const auto rootItems = callEnumerate(fn, root);
        require(contains(rootItems, "Books")
                && contains(rootItems, ".kobo")
                && contains(rootItems, ".kobo-images")
                && contains(rootItems, ".adobe-digital-editions")
                && !contains(rootItems, ".adds")
                && !contains(rootItems, ".kobrowse_trash"),
                "root listing keeps Books, .kobo*, .adobe-digital-editions and hides .adds/.kobrowse_trash");

        const auto bookItems = callEnumerate(fn, root + "/Books");
        require(contains(bookItems, "novel.epub")
                && contains(bookItems, "story.kepub.epub")
                && contains(bookItems, "manual.pdf")
                && contains(bookItems, "classic.fb2")
                && contains(bookItems, "manga.cbz")
                && contains(bookItems, "folder-ending.txt")
                && !contains(bookItems, "cover.jpg")
                && !contains(bookItems, "illustration.PNG")
                && !contains(bookItems, "notes.txt")
                && !contains(bookItems, "readme.MD")
                && !contains(bookItems, "debug.log")
                && !contains(bookItems, "meta.json")
                && !contains(bookItems, "config.ini")
                && !contains(bookItems, ".dotnote")
                && !contains(bookItems, ".dotfolder"),
                "Books listing keeps all e-books and folder-ending.txt directory while hiding images, text, and dotfiles");

        // Системные папки .kobo, .kobo-images и .adobe-digital-editions не фильтруются.
        const auto koboItems = callEnumerate(fn, root + "/.kobo");
        require(contains(koboItems, "KoboReader.sqlite")
                && contains(koboItems, "splash.png")
                && contains(koboItems, "notes.txt"),
                ".kobo contents remain completely visible");
        const auto koboImgItems = callEnumerate(fn, root + "/.kobo-images");
        require(contains(koboImgItems, "thumb.jpg"), ".kobo-images contents remain visible");
        const auto adeItems = callEnumerate(fn, root + "/.adobe-digital-editions");
        require(contains(adeItems, "license.json"), ".adobe-digital-editions contents remain visible");

        // Папка вне целевого префикса не фильтруется.
        const auto outItems = callEnumerate(fn, outsideDir);
        require(contains(outItems, "sysicon.png")
                && contains(outItems, "syslog.log")
                && contains(outItems, ".sysdot"),
                "directories outside target mount are never filtered");
    }

    // 4. Проверяем независимую работу каждого из 3 переключателей в реальном времени!
    // Только изображения (1, 0, 0):
    setNickelIndexFilterOptions(true, false, false);
    {
        const auto items = callEnumerate(enumReaddir64, root + "/Books");
        require(!contains(items, "cover.jpg") && !contains(items, "illustration.PNG")
                && contains(items, "notes.txt") && contains(items, "readme.MD")
                && contains(items, ".dotnote") && contains(items, ".dotfolder"),
                "images-only toggle hides images and shows text + dotfiles");
    }
    // Только текстовые файлы редактора (0, 1, 0):
    setNickelIndexFilterOptions(false, true, false);
    {
        const auto items = callEnumerate(enumReaddir64, root + "/Books");
        require(contains(items, "cover.jpg") && contains(items, "illustration.PNG")
                && !contains(items, "notes.txt") && !contains(items, "readme.MD")
                && !contains(items, "debug.log") && !contains(items, "meta.json")
                && !contains(items, "config.ini")
                && contains(items, ".dotnote") && contains(items, "folder-ending.txt"),
                "text-only toggle hides .txt/.md/.log/.json/.ini and shows images + dotfiles");
    }
    // Только элементы с точкой (0, 0, 1):
    setNickelIndexFilterOptions(false, false, true);
    {
        const auto items = callEnumerate(enumReaddir64, root + "/Books");
        require(contains(items, "cover.jpg") && contains(items, "notes.txt")
                && !contains(items, ".dotnote") && !contains(items, ".dotfolder"),
                "dotfiles-only toggle hides .* and shows images + text");
    }
    // Все выключены (0, 0, 0):
    setNickelIndexFilterOptions(false, false, false);
    {
        const auto items = callEnumerate(enumReaddir64, root + "/Books");
        require(contains(items, "cover.jpg") && contains(items, "notes.txt")
                && contains(items, ".dotnote") && contains(items, ".dotfolder"),
                "all toggles disabled restores full visibility to Nickel");
    }

    // 5. Многопоточная проверка KobrowseDirBypassScope: в потоке Kobrowse видны ВСЕ файлы,
    //    а в параллельном потоке сканера Nickel они одновременно скрыты!
    setNickelIndexFilterOptions(true, true, true);
    {
        bool scannerOk = true;
        bool kobrowseOk = true;
        std::thread scannerThread([&]() {
            for (int iter = 0; iter < 50; ++iter) {
                const auto items = callEnumerate(enumReaddir64, root + "/Books");
                if (contains(items, "cover.jpg") || contains(items, "notes.txt")
                    || contains(items, ".dotnote") || !contains(items, "novel.epub")) {
                    scannerOk = false;
                    break;
                }
            }
        });
        std::thread kobrowseThread([&]() {
            for (int iter = 0; iter < 50; ++iter) {
                KobrowseDirBypassScope bypass;
                const auto items = callEnumerate(enumReaddir64, root + "/Books");
                if (!contains(items, "cover.jpg") || !contains(items, "notes.txt")
                    || !contains(items, "readme.MD") || !contains(items, ".dotnote")
                    || !contains(items, "novel.epub")) {
                    kobrowseOk = false;
                    break;
                }
            }
        });
        scannerThread.join();
        kobrowseThread.join();
        require(scannerOk && kobrowseOk,
                "thread-local KobrowseDirBypassScope keeps all files visible in Kobrowse while hiding them on Nickel scanner thread");
    }

    // 6. Проверка цепочки поверх стороннего плагина (имитация libdfh.so, установленного до нас).
    void *dfhLib = ::dlopen(fakeDfhPath, RTLD_NOW | RTLD_GLOBAL);
    require(dfhLib != nullptr, "dlopen fake libdfh.so");
    auto dfhInstall = reinterpret_cast<void (*)(void *, IndexFilterDlHookFn)>(
        ::dlsym(dfhLib, "fake_dfh_install"));
    auto dfhCalls = reinterpret_cast<int (*)()>(::dlsym(dfhLib, "fake_dfh_calls"));
    require(dfhInstall && dfhCalls, "resolve fake libdfh.so symbols");

    dfhInstall(qtLib, &nh_dlhook);
    // Повторная установка нашего хука должна обнаружить чужой адрес в слоте и сохранить его в цепочке!
    require(installNickelIndexFilterHooks("libQt5Core.so.5", &nh_dlhook) == 4,
            "re-installing Kobrowse index hooks succeeds over foreign hook");
    const int beforeCalls = dfhCalls();
    const auto chainedItems = callEnumerate(enumReaddir, root + "/Books");
    require(dfhCalls() > beforeCalls && !contains(chainedItems, "cover.jpg")
            && contains(chainedItems, "novel.epub"),
            "foreign readdir hook stays in call chain alongside Kobrowse index filter");

    std::cout << "Nickel index filter tests passed\n";
    return 0;
}
