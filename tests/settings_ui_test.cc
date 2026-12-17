// Exercise the real settings window against an isolated temporary onboard tree.
#define KOBROWSE_SETTINGS_TEST
#define KOBROWSE_FILE_FAILURE_TEST
#include "../src/search_window.h"
#include "../src/text_editor_window.h"
#include "../src/image_viewer_window.h" // independent of the application translation unit
#include "../src/kobrowse.cc"
#include "../src/zip_validator.h"
#include <QTemporaryDir>
#include <QTextStream>
#include <QTouchDevice>
#include <QSemaphore>
#include <QStandardItemModel>
#include <csignal>
#include <cstdlib>
#include <execinfo.h>
#include <unistd.h>
#include <utime.h>

static char g_altSignalStack[65536];

static void crashHandler(int sig) {
    const char *hdr = "\nFAIL: CRASH SIGNAL\n";
    if (::write(STDERR_FILENO, hdr, std::strlen(hdr))) {}
    void *frames[32];
    const int n = ::backtrace(frames, 32);
    ::backtrace_symbols_fd(frames, n, STDERR_FILENO);
    ::_exit(128 + sig);
}

static void installCrashHandler() {
    stack_t ss;
    ss.ss_sp = g_altSignalStack;
    ss.ss_size = sizeof(g_altSignalStack);
    ss.ss_flags = 0;
    ::sigaltstack(&ss, nullptr);
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = crashHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_ONSTACK | SA_RESETHAND;
    ::sigaction(SIGSEGV, &sa, nullptr);
    ::sigaction(SIGABRT, &sa, nullptr);
    ::sigaction(SIGFPE, &sa, nullptr);
    ::sigaction(SIGBUS, &sa, nullptr);
    ::sigaction(SIGALRM, &sa, nullptr);
    ::alarm(60);
}

class FakeBrightness : public BrightnessBackend {
public:
    int level = 40, original = -1, begins = 0, saves = 0, cancels = 0;
    bool available = true, fail = false;
    bool begin() override { ++begins; if (!available) return false; original = level; return true; }
    int startLevel() const override { return original; }
    int setLevel(int value) override { if (fail) return -1; return level = qBound(0, value, 100); }
    bool finish(bool save) override {
        if (save) ++saves; else { ++cancels; level = original; }
        original = -1; return true;
    }
};

extern "C" void nh_log(const char *, ...) {}
extern "C" void nh_dump_log() {}
// NickelHook не линкуется в этот тест: хук standby в нём не устанавливается.
extern "C" void *nh_dlhook(void *, const char *, void *) { return nullptr; }

static void require(bool ok, const char *message) {
    if (!ok) {
        QTextStream out(stdout);
        out << "::error file=tests/settings_ui_test.cc,line=1::FAIL: " << message << '\n';
        out.flush();
        QTextStream err(stderr);
        err << "FAIL: " << message << '\n';
        err.flush();
        std::exit(1);
    }
}
static SleepViewState testWorkState;
static SleepViewState queryTestWorkState() { return testWorkState; }
static int row(const char *key) {
    for (int i = 0; i < SET_COUNT; ++i)
        if (QString::fromLatin1(SET_ITEMS[i].key) == QString::fromLatin1(key)) return i;
    require(false, "setting exists"); return -1;
}
class SettingsUiTest {
    static void testFolderIcons(KobrowseWindow &w) {
        QStandardItemModel model(1, 1);
        const QModelIndex index = model.index(0, 0);
        model.setData(index, QString::fromUtf8("folder"), Qt::DisplayRole);
        model.setData(index, true, ROLE_DIR);
        QStyleOptionViewItem option; option.rect = QRect(0, 0, 400, 90);
        const QPoint inside(6 + ICON_PX, 10 + ICON_PX);
        for (int mode = 0; mode < 3; ++mode) {
            model.setData(index, mode == 1, ROLE_READONLY);
            model.setData(index, mode == 2, ROLE_MARK);
            QImage image(400, 90, QImage::Format_RGB32); image.fill(Qt::white);
            QPainter painter(&image); w.m_fileDelegate->paint(&painter, option, index); painter.end();
            require(QColor(image.pixel(inside)) == itemIconColor(mode == 1, mode == 2), "folder icon has filled correct ink");
        }
    }
    static void testRowSeparators(KobrowseWindow &w) {
        QStandardItemModel model(1, 1); const QModelIndex index = model.index(0, 0);
        model.setData(index, QString::fromUtf8("Файл"), Qt::DisplayRole);
        QStyleOptionViewItem option; option.rect = QRect(0, 0, 400, 90);
        QImage normal(400, 90, QImage::Format_RGB32); normal.fill(Qt::white);
        QPainter normalPainter(&normal); w.m_fileDelegate->paint(&normalPainter, option, index); normalPainter.end();
        require(QColor(normal.pixel(200, 89)) == QColor(150, 150, 150)
                && QColor(normal.pixel(200, 88)) == QColor(Qt::white), "ordinary row separator is one gray pixel");
        model.setData(index, true, ROLE_DIR); model.setData(index, true, ROLE_PARENT);
        QImage parent(400, 90, QImage::Format_RGB32); parent.fill(Qt::white);
        QPainter parentPainter(&parent); w.m_fileDelegate->paint(&parentPainter, option, index); parentPainter.end();
        int dashed = 0, gap = 0, dark = 0;
        for (int x = 100; x < 390; ++x) {
            const QColor pixel(parent.pixel(x, 89));
            if (pixel == QColor(150, 150, 150)) ++dashed;
            if (pixel == QColor(Qt::white)) ++gap;
            if (pixel.red() < 100) ++dark;
        }
        require(dashed > 0 && gap > 0 && dark == 0,
                "parent row separator is a gray dashed line");
        model.setData(index, false, ROLE_PARENT); model.setData(index, false, ROLE_DIR);
        model.setData(index, QString::fromUtf8("01.01.26\n12:34"), ROLE_DATE);
        QImage date(400, 90, QImage::Format_RGB32); date.fill(Qt::white);
        QPainter datePainter(&date); w.m_fileDelegate->paint(&datePainter, option, index); datePainter.end();
        double dpi = 300;
        int iconPx = 32, detailPx = 20;
        const BrowserRowMetrics metrics{dpi, iconPx, detailPx};
        for (int width : {120, 400, 1024}) {
            const BrowserColumns c = browserColumns(width, w.m_list->font(), metrics);
            require(c.name > 0 && c.date > 0 && c.size > 0 && c.name + c.date + c.size == width,
                    "header and row can share positive column widths with no gaps");
        }
        const BrowserColumns before = browserColumns(1024, w.m_list->font(), metrics);
        detailPx = 60;
        const BrowserColumns after = browserColumns(1024, w.m_list->font(), metrics);
        require(after.date > before.date && after.name < before.name,
                "shared row metrics reflect live detail font changes");
        const BrowserColumns cols = browserColumns(400, w.m_list->font(), currentBrowserRowMetrics());
        bool darkGrayText = false;
        for (int y = 10; y < 80; ++y) for (int x = cols.name + 3; x < cols.name + cols.date - 3; ++x)
            if (QColor(date.pixel(x, y)) == QColor(80, 80, 80)) darkGrayText = true;
        require(darkGrayText, "date and time text is dark gray");
    }
    static void testNames(KobrowseWindow &w) {
        QStandardItemModel model(1, 1);
        const QModelIndex index = model.index(0, 0);
        const QString name = QString::fromUtf8("A very long book title with a lot of words and a recognizable ending.epub");
        model.setData(index, name, Qt::DisplayRole);
        for (int width : {320, 600, 768}) {
            w.resize(width, 1024); QApplication::processEvents();
            const QString shown = w.m_fileDelegate->displayedName(index);
            require(!shown.contains(QLatin1Char('\n')), "file name remains a single line");
            const int available = browserColumns(w.m_list->viewport()->width(), w.m_list->font(), currentBrowserRowMetrics()).name - qMax(32, 2 * ICON_PX) - 18;
            require(QFontMetrics(w.m_list->font()).width(shown) <= available, "elided name fits viewport");
            require(shown.startsWith(QLatin1Char('A')) && !shown.contains(QString::fromUtf8(".epub")), "known extensions hidden and beginning retained");
            if (shown.endsWith(QString::fromUtf8("…"))) require(!shown.contains(QString::fromUtf8("ending")), "name elides only at the end");
            require(index.data().toString() == name, "model keeps complete filename");
        }
        w.resize(768, 1024); QApplication::processEvents();
        const char *known[] = {"book.FB2", "book.epub", "image.png", "archive.zip", "backup.tgz", "book.mobi"};
        for (const char *n : known) {
            model.setData(index, QString::fromUtf8(n), Qt::DisplayRole);
            require(!w.m_fileDelegate->displayedName(index).contains(QLatin1Char('.')), "known file type hides extension");
        }
        model.setData(index, QString::fromUtf8("book.unknown"), Qt::DisplayRole);
        require(w.m_fileDelegate->displayedName(index) == QString::fromUtf8("book.unknown"), "unknown extension remains visible");
        for (const char *txtName : {"notes.txt", "README.md", "kobrowse_general.log"}) {
            model.setData(index, QString::fromUtf8(txtName), Qt::DisplayRole);
            require(w.m_fileDelegate->displayedName(index) == QString::fromUtf8(txtName),
                    "text document extensions (.txt, .md, .log) remain visible in list");
        }
        model.setData(index, QString::fromUtf8("book.epub"), Qt::DisplayRole);
        model.setData(index, true, ROLE_DIR);
        require(w.m_fileDelegate->displayedName(index) == QString::fromUtf8("book.epub"), "directory extension-like suffix remains visible");
        model.setData(index, false, ROLE_DIR); model.setData(index, QString::fromUtf8(".pdf"), Qt::DisplayRole);
        require(w.m_fileDelegate->displayedName(index) == QString::fromUtf8(".pdf"), "dot-only basename not made empty");
        model.setData(index, QString::fromUtf8(".."), Qt::DisplayRole); model.setData(index, true, ROLE_DIR);
        model.setData(index, true, ROLE_PARENT);
        QStyleOptionViewItem option;
        const int parentHeight = w.m_fileDelegate->sizeHint(option, index).height();
        model.setData(index, false, ROLE_PARENT); model.setData(index, QString::fromUtf8("folder"), Qt::DisplayRole);
        model.setData(index, QString::fromUtf8("01.01.26\n12:34"), ROLE_DATE);
        require(w.m_fileDelegate->sizeHint(option, index).height() == parentHeight, "parent and ordinary folder row heights match");
    }
    static void testPathLabel(KobrowseWindow &w) {
        const QFont font = w.m_pathLabel->font(); const QFontMetrics fm(font);
        require(displayBrowserPath("/mnt/onboard", "/mnt/onboard", font, 500) == "/", "root shown as slash");
        require(displayBrowserPath("/mnt/onboard", "/mnt/onboard/a/b", font, 500) == "/a/b/", "root prefix hidden and trailing slash shown");
        require(displayBrowserPath("/mnt/onboard", "/mnt/onboard/a/b/", font, 500) == "/a/b/", "trailing slash not doubled");
        const int width = fm.width(QString::fromUtf8("…/middle/last/")) + 1;
        const QString shortened = displayBrowserPath("/mnt/onboard", "/mnt/onboard/first/middle/last", font, width);
        require(shortened == QString::fromUtf8("…/middle/last/"), "path removes whole leading components and retains slash");
        const QString longLeaf = displayBrowserPath("/mnt/onboard", "/mnt/onboard/veryveryverylongleaf", font, fm.width("short"));
        require(fm.width(longLeaf) <= fm.width("short") && !longLeaf.contains('\n') && longLeaf.endsWith('/'), "long leaf fits one line and retains slash");
        require(displayBrowserPath("/mnt/onboard", "/mnt/onboard/leaf", font, fm.width("/")) == "/", "tiny width retains slash when possible");
        require(!w.m_pathLabel->wordWrap(), "address is single line");
        require(font.pixelSize() == qMax(12, qRound(FONT_MSG * 1.4) - ptToPx(1) - ptToPx(0.5))
                && w.m_pathLabel->styleSheet().contains("padding:5px 6px"), "address font and vertical padding reduced");
        if (!defaultListFont().isEmpty()) require(font.family() == defaultListFont(), "address uses Avenir when available");
        QImage address(w.m_pathLabel->size(), QImage::Format_RGB32); address.fill(Qt::white); w.m_pathLabel->render(&address);
        require(QColor(address.pixel(0, address.height() / 2)) == QColor(Qt::black)
                && QColor(address.pixel(3, address.height() / 2)) == QColor(80, 80, 80), "address has black outer and gray inner frame");
    }
    static void testOperationDetails(KobrowseWindow &w) {
        w.showOperationDetail(QString::fromUtf8("Короткое сообщение")); QApplication::processEvents();
        require(w.m_operationInfo->isVisible(), "operation report appears");
        const int shortHeight = w.m_operationInfo->height();
        const int footerY = w.m_footerLine->y(), navY = w.m_nav->y();
        const int gap = w.m_footerLine->y() - (w.m_operationInfo->y() + w.m_operationInfo->height());
        QStringList lines;
        for (int i = 0; i < 120; ++i) lines << QString::fromUtf8("Файл %1: длинная строка с результатом операции").arg(i);
        const QString report = lines.join("\n");
        w.showOperationDetail(report); QApplication::processEvents();
        require(w.m_operationInfo->toPlainText() == report, "long operation report is not truncated");
        require(w.m_operationInfo->height() > shortHeight && w.m_operationInfo->height() <= w.height() / 2,
                "long report grows upwards to bounded height");
        require(w.m_footerLine->y() == footerY && w.m_nav->y() == navY
                && w.m_footerLine->y() - (w.m_operationInfo->y() + w.m_operationInfo->height()) == gap,
                "report keeps footer and bottom spacing fixed");
        require(w.m_operationInfo->verticalScrollBar()->maximum() > 0, "long report can scroll");
        const QPoint p = w.m_operationInfo->viewport()->mapTo(&w, w.m_operationInfo->viewport()->rect().center());
        touch(w, QEvent::TouchBegin, p); touch(w, QEvent::TouchUpdate, p - QPoint(0, 100));
        touch(w, QEvent::TouchEnd, p - QPoint(0, 100));
        require(w.m_operationInfo->verticalScrollBar()->value() > 0 && w.m_operationInfo->isVisible(),
                "finger drag scrolls report without closing it");
        touch(w, QEvent::TouchBegin, p); touch(w, QEvent::TouchEnd, p);
        require(!w.m_operationInfo->isVisible(), "tap closes report");
    }
    static void testFooter(KobrowseWindow &w) {
        const BrowserPages originalPages = w.m_pages;
        const int oldFiles = w.m_fileCount, oldDirs = w.m_dirCount;
        w.m_pages = BrowserPages(std::vector<int>(13, 0)); w.m_fileCount = 1; w.m_dirCount = 9;
        w.updatePageInfo(); QApplication::processEvents();
        require(w.m_countLabel->height() >= QFontMetrics(w.m_countLabel->font()).lineSpacing() * 2,
                "footer counters have room for both lines");
        require(w.m_prev->geometry().center().y() == w.m_next->geometry().center().y(), "page controls aligned");
        require(w.m_nav->layout()->contentsMargins().left() == GAP, "page counter has an extra outer gap");
        require(w.m_prev->geometry().right() < w.m_pageLabel->geometry().left()
                && w.m_pageLabel->geometry().right() < w.m_next->geometry().left(),
                "page counter sits between previous and next navigation buttons");
        const int pageX = w.m_pageLabel->x(), pageWidth = w.m_pageLabel->width();
        const int countX = w.m_countLabel->x(), countWidth = w.m_countLabel->width();
        w.m_pages.select(9); w.m_fileCount = 999; w.m_dirCount = 99;
        w.updatePageInfo(); QApplication::processEvents();
        require(w.m_pageLabel->x() == pageX && w.m_pageLabel->width() == pageWidth, "page indicator stays fixed");
        require(w.m_countLabel->x() == countX && w.m_countLabel->width() == countWidth, "three-digit count table stays fixed");
        w.m_fileCount = 999999; w.updatePageInfo(); QApplication::processEvents();
        require(w.m_countLabel->width() > countWidth, "larger counts expand without clipping");
        const QPoint pageTap = w.m_pageLabel->mapTo(&w, w.m_pageLabel->rect().center());
        touch(w, QEvent::TouchBegin, pageTap);
        touch(w, QEvent::TouchEnd, pageTap);
        require(w.m_confirm->isVisible() && w.m_pagePad->isVisible() && w.m_confirmYes->isEnabled(),
                "page counter opens numeric card without changing Go button state");
        w.m_confirmYes->click();
        require(w.m_confirm->isVisible(), "confirming empty page input leaves the card open");
        const auto *grid = static_cast<QGridLayout *>(w.m_pagePad->layout());
        require(!grid->itemAtPosition(3, 0) && grid->itemAtPosition(3, 1) && grid->itemAtPosition(3, 2)
                && static_cast<QPushButton *>(grid->itemAtPosition(3, 1)->widget())->text() == "0",
                "zero is under eight and erase is under nine");
        for (QPushButton *key : w.m_pagePad->findChildren<QPushButton *>()) {
            if (key->text() == QString::fromLatin1("2")) { key->click(); break; }
        }
        require(w.m_confirmYes->isEnabled() && w.m_pageInput == QString::fromLatin1("2"),
                "numeric keypad accepts a valid page");
        w.m_confirmYes->click();
        require(!w.m_confirm->isVisible() && w.m_pages.index() == 1, "confirm jumps to page two");
        w.m_pages = BrowserPages(std::vector<int>(2, 0));
        w.updatePageInfo();
        w.m_pageLabel->click();
        require(!w.m_confirm->isVisible(), "single page counter does not open numeric card");
        w.m_pages = originalPages;
        w.m_fileCount = oldFiles; w.m_dirCount = oldDirs; w.updatePageInfo();
        // Сообщение не исчезает само: его снимает только новое касание.
        w.showMessage(QString::fromUtf8("Проверка колонтитула"));
        QApplication::processEvents();
        require(w.m_footerNotice->text() == QString::fromUtf8("Проверка колонтитула"),
                "footer message waits for the next touch");
        const QPoint blank = w.m_list->viewport()->mapTo(&w, QPoint(w.m_list->viewport()->width() - 8,
                                                                  w.m_list->viewport()->height() - 8));
        touch(w, QEvent::TouchBegin, blank); touch(w, QEvent::TouchEnd, blank);
        require(w.m_footerNotice->text().isEmpty(), "a new touch clears the footer message");
        w.clearSelection();
    }
    static void touch(KobrowseWindow &w, QEvent::Type type, const QPoint &point, int count = 1) {
        QTouchDevice device; device.setType(QTouchDevice::TouchScreen);
        Qt::TouchPointState state = type == QEvent::TouchBegin ? Qt::TouchPointPressed
            : type == QEvent::TouchEnd ? Qt::TouchPointReleased : Qt::TouchPointMoved;
        QList<QTouchEvent::TouchPoint> points;
        for (int i = 0; i < count; ++i) {
            QTouchEvent::TouchPoint pt(i); pt.setState(state);
            pt.setScreenPos(w.mapToGlobal(point + QPoint(i * 20, 0)));
            points << pt;
        }
        QTouchEvent event(type, &device, Qt::NoModifier, state, points);
        w.handleTouch(&event);
    }
    static void touchSearch(SearchWindow &w, QEvent::Type type, const QPoint &point) {
        QTouchDevice device; device.setType(QTouchDevice::TouchScreen);
        const Qt::TouchPointState state = type == QEvent::TouchBegin ? Qt::TouchPointPressed
            : (type == QEvent::TouchEnd ? Qt::TouchPointReleased : Qt::TouchPointMoved);
        QTouchEvent::TouchPoint pt(0); pt.setState(state); pt.setScreenPos(w.mapToGlobal(point));
        QTouchEvent event(type, &device, Qt::NoModifier, state, QList<QTouchEvent::TouchPoint>() << pt);
        w.handleTouch(&event);
    }
    static void dispatchTouch(QWidget *target, QEvent::Type type, const QPoint &globalPos) {
        QTouchDevice device; device.setType(QTouchDevice::TouchScreen);
        const Qt::TouchPointState state = type == QEvent::TouchBegin ? Qt::TouchPointPressed
            : (type == QEvent::TouchEnd ? Qt::TouchPointReleased : Qt::TouchPointMoved);
        QTouchEvent::TouchPoint pt(0); pt.setState(state); pt.setScreenPos(globalPos);
        QTouchEvent event(type, &device, Qt::NoModifier, state, QList<QTouchEvent::TouchPoint>() << pt);
        QApplication::sendEvent(target, &event);
    }
    static void testBrowserMenuModel() {
        BrowserMenu::Context context;
        context.selectionSize = 2;
        context.writable = true;
        context.clipboard = true;
        const auto commands = [](const QList<ActionMenuEntry> &rows) {
            QList<int> result;
            for (const auto &item : rows) if (item.enabled) result << item.action;
            return result;
        };
        require(commands(BrowserMenu::entries(context, 40, 5)) == (QList<int>() << BrowserMenu::ActMkdir
            << BrowserMenu::ActCreateText << BrowserMenu::ActCut << BrowserMenu::ActCopy << BrowserMenu::ActPaste
            << BrowserMenu::ActZip << BrowserMenu::ActDelete << BrowserMenu::ActClose),
            "multi-selection menu preserves enabled command order");
        context.trash = context.trashRoot = true;
        context.selectionSize = 1;
        require(commands(BrowserMenu::entries(context, 40, 5)) == (QList<int>() << BrowserMenu::ActTrashInfo
            << BrowserMenu::ActRestore << BrowserMenu::ActDelete << BrowserMenu::ActClose),
            "trash menu does not inherit ordinary filesystem commands");
        context.restorePicker = context.pendingRescan = true;
        context.writable = false;
        auto picker = BrowserMenu::entries(context, 40, 5);
        require(picker.first().action == BrowserMenu::ActRestoreHere && !picker.first().enabled
            && commands(picker) == (QList<int>() << BrowserMenu::ActCancelRestore),
            "restore picker takes priority and keeps unavailable target disabled");
    }
    static void testBrowserIoBudget(KobrowseWindow &w) {
        const QString path = w.m_path;
        const bool hidden = w.m_showHidden;
        const bool general = g_loggingEnabled.exchange(false);
        const bool screen = g_screenLoggingEnabled.exchange(false);
        auto &io = KobrowseIoTest::counts();
        w.m_path = w.m_root;
        for (const bool showHidden : {false, true}) {
            w.m_showHidden = showHidden;
            io = KobrowseIoTest::Counts();
            w.load();
            require(io.qtListings == 1 && io.rawFallbacks == unsigned(showHidden),
                    "directory load uses one Qt read and only the required hidden fallback");
            require(io.configReads == 0 && io.configWrites == 0 && io.logAppends == 0,
                    "directory load with logging disabled skips diagnostic scan and writes");
        }
        g_loggingEnabled.store(true);
        io = KobrowseIoTest::Counts();
        w.load();
        require(io.qtListings == 1 && io.rawFallbacks == unsigned(w.m_showHidden) && io.logAppends == 0,
                "general logging does not add a directory diagnostics pass or a log line");
        w.tapAt(QPoint(-1, -1), false);
        require(io.logAppends == 0, "a tap without a window launch does not append a log line");
        g_loggingEnabled.store(false);
        const BrowserSort sort = w.m_sort;
        const bool ascending = w.m_sortAscending;
        io = KobrowseIoTest::Counts();
        w.setSort(SortSize);
        require(io.qtListings == 1 && io.rawFallbacks == 1 && io.configWrites == 0,
                "sorting currently refreshes the directory once, without writing settings");
        w.m_sort = sort; w.m_sortAscending = ascending;
        w.showSettings(true);
        io = KobrowseIoTest::Counts();
        w.saveSettings();
        require(io.configReads == 0 && io.configWrites == 0 && io.qtListings == 0 && io.logAppends == 0,
                "unchanged draft does not save, reload the directory or append a log");
        w.showSettings(false);
        w.m_path = path; w.m_showHidden = hidden;
        g_loggingEnabled.store(general); g_screenLoggingEnabled.store(screen);
        w.load();
    }

    static void testSwipeWrap(KobrowseWindow &w) {
        testBrowserMenuModel();
        const QString folder = w.m_root + "/pages-fixture";
        require(QDir().mkpath(folder), "page fixture folder");
        for (int i = 0; i < 50; ++i) {
            QFile file(folder + "/file-" + QString::number(i));
            require(file.open(QIODevice::WriteOnly), "page fixture file"); file.close();
        }
        const QString originalPath = w.m_path;
        w.m_path = folder; w.load(); QApplication::processEvents();
        const auto beforePage = KobrowseIoTest::counts();
        const int last = w.m_pages.count() - 1;
        require(last > 0 && w.m_pages.index() == 0 && !w.m_prev->isEnabled(), "fixture has multiple pages");
        w.turnPage(-1); require(w.m_pages.index() == 0, "previous button does not wrap");
        const QPoint start = w.m_list->viewport()->mapTo(&w, w.m_list->viewport()->rect().center());
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start + QPoint(0, 100));
        touch(w, QEvent::TouchEnd, start + QPoint(0, 100));
        require(w.m_pages.index() == last && !w.m_next->isEnabled(), "downward swipe wraps first to last");
        w.turnPage(1); require(w.m_pages.index() == last, "next button does not wrap");
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start - QPoint(0, 100));
        touch(w, QEvent::TouchEnd, start - QPoint(0, 100));
        require(w.m_pages.index() == 0, "upward swipe wraps last to first");
        touch(w, QEvent::TouchBegin, start, 2);
        touch(w, QEvent::TouchUpdate, start + QPoint(0, 100), 2);
        touch(w, QEvent::TouchEnd, start + QPoint(0, 100), 2);
        require(w.m_pages.index() == last, "two-finger swipe wraps");
        w.m_selection.add(folder + "/file-0");
        w.m_menuRequested = true;
        w.updateActions();
        require(w.m_actions->isVisible(), "selected entries open the action menu");
        const QPoint exposedList = w.m_list->viewport()->mapTo(&w, QPoint(20, w.m_list->viewport()->height() / 2));
        touch(w, QEvent::TouchBegin, exposedList);
        touch(w, QEvent::TouchUpdate, exposedList - QPoint(0, 100));
        touch(w, QEvent::TouchEnd, exposedList - QPoint(0, 100));
        require(w.m_pages.index() == 0 && w.m_selection.contains(folder + "/file-0") && w.m_actions->isVisible(),
                "swipe over the list wraps while keeping marks and menu");
        const auto afterPage = KobrowseIoTest::counts();
        require(afterPage.qtListings == beforePage.qtListings && afterPage.rawFallbacks == beforePage.rawFallbacks
                && afterPage.configWrites == beforePage.configWrites,
                "page turns with or without marks do not rescan or write settings");
        w.clearSelection();
        w.turnPage(1);
        auto *parentRow = w.m_list->topLevelItem(0);
        require(w.m_pages.index() > 0 && parentRow && parentRow->data(0, ROLE_PARENT).toBool()
                && !parentRow->isHidden() && w.m_list->itemAt(QPoint(1, 2)) == parentRow,
                "nested folder pins its parent row above the entries on a later page");
        const BrowserPlace place{w.m_path, w.currentPageAnchor()};
        require(!place.anchor.isEmpty(), "later page has a stable file anchor");
        const auto visible = [&w](const QString &path) {
            for (int i = w.m_pages.beginRow(); i < w.m_pages.endRow(); ++i)
                if (w.m_list->topLevelItem(i)->data(0, ROLE_PATH).toString() == path) return true;
            return false;
        };
        QFile inserted(folder + "/000-before-anchor");
        require(inserted.open(QIODevice::WriteOnly), "insert a file before the saved anchor");
        inserted.close();
        w.load();
        require(visible(place.anchor), "refresh follows the anchored file rather than its old row index");
        w.onItem(w.m_list->topLevelItem(0));
        require(w.m_path == w.m_root, "parent row on a later page navigates up");
        require(w.restoreBrowserPlace(place) && w.m_path == folder && visible(place.anchor),
                "restoring a place opens the folder and reveals the saved file");
        require(QFile::remove(place.anchor) && w.restoreBrowserPlace(place) && w.m_pages.index() == 0,
                "missing anchor falls back to the first page");
        require(!w.restoreBrowserPlace(BrowserPlace{folder + "/missing", QString()}) && w.m_path == folder,
                "unavailable saved folder is ignored");
        w.clearSelection();
        w.m_path = originalPath; w.load(); QApplication::processEvents();
        require(removeTreeNoFollow(w.m_root, folder), "remove isolated page fixtures");
    }
    static void testTouchFeedback(KobrowseWindow &w) {
        QPushButton *button = w.m_countLabel;
        if (w.m_next->isEnabled()) button = w.m_next;
        const QPoint point = button->mapTo(&w, button->rect().center());
        touch(w, QEvent::TouchBegin, point);
        require(button->isDown(), "touch starts pressed feedback");
        touch(w, QEvent::TouchCancel, point, 0);
        require(!button->isDown(), "cancel clears pressed feedback");
        touch(w, QEvent::TouchBegin, point);
        touch(w, QEvent::TouchUpdate, point + QPoint(SWIPE_PX + 10, 0));
        require(!button->isDown(), "drag clears pressed feedback");
        touch(w, QEvent::TouchCancel, point, 0);
        touch(w, QEvent::TouchBegin, point);
        touch(w, QEvent::TouchUpdate, point, 2);
        require(!button->isDown(), "second finger clears pressed feedback");
        touch(w, QEvent::TouchCancel, point, 0);
    }
    static void testSelection(KobrowseWindow &w) {
        const QString first = w.m_root + "/selection-fixture-one.txt";
        const QString second = w.m_root + "/selection-fixture-two.txt";
        QFile a(first), b(second);
        require(a.open(QIODevice::WriteOnly), "first selection fixture"); a.close();
        require(b.open(QIODevice::WriteOnly), "second selection fixture"); b.close();
        w.load(); QApplication::processEvents();
        QTreeWidgetItem *firstItem = nullptr, *secondItem = nullptr, *protectedItem = nullptr;
        for (int i = 0; i < w.m_list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = w.m_list->topLevelItem(i);
            const QString path = item->data(0, ROLE_PATH).toString();
            if (path == first) firstItem = item;
            else if (path == second) secondItem = item;
            else if (path == w.m_root + "/.adds") protectedItem = item;
        }
        require(firstItem && secondItem && protectedItem, "selection fixtures and protected entry exist");
        QLabel *center = w.m_deviceStatus->findChild<QLabel *>("statusBuild");
        QLabel *free = w.m_deviceStatus->findChild<QLabel *>("statusFree");
        w.m_menuRequested = true; w.toggleMark(firstItem);
        require(w.m_selection.contains(first) && w.m_actions->isVisible()
                && center->text() == QString::fromUtf8("Выделено: 1") && free->isHidden(), "selection count replaces build and free space");
        const QRect protectedRect = w.m_list->visualItemRect(protectedItem);
        require(!protectedRect.isEmpty(), "protected row is on current page");
        const QPoint protectedTap = w.m_list->viewport()->mapTo(&w, QPoint(8, protectedRect.center().y()));
        w.tapAt(protectedTap, false);
        require(w.m_selection.size() == 1 && w.m_selection.contains(first) && !w.m_selection.contains(w.m_root + "/.adds")
                && firstItem->data(0, ROLE_MARK).toBool() && !protectedItem->data(0, ROLE_MARK).toBool()
                && w.m_menuRequested && w.m_actions->isVisible(), "protected tap leaves previous selection and menu intact");
        w.toggleMark(secondItem);
        require(w.m_selection.size() == 2 && center->text() == QString::fromUtf8("Выделено: 2"), "multiple selection count updated");
        w.m_deviceStatus->refresh();
        require(center->text() == QString::fromUtf8("Выделено: 2") && free->isHidden(), "refresh retains selection indicator");
        w.m_deviceStatus->showBrightness(55);
        require(center->text() == QString::fromUtf8("Яркость: 55%"), "brightness notice takes temporary priority");
        w.m_deviceStatus->clearBrightness();
        require(center->text() == QString::fromUtf8("Выделено: 2") && free->isHidden(), "selection count returns after brightness notice");
        w.toggleMark(secondItem);
        require(center->text() == QString::fromUtf8("Выделено: 1"), "deselection updates count");
        w.clearSelection();
        require(center->text().contains("local") && !free->isHidden(), "clearing selection restores build and free space");
        QFile::remove(first); QFile::remove(second); w.load();
    }
    static void testFileDates(KobrowseWindow &w) {
        const QString file = w.m_root + "/date-file.txt", folder = w.m_root + "/date-folder";
        QFile f(file); require(f.open(QIODevice::WriteOnly) && f.write("date") == 4, "date file fixture"); f.close();
        require(QDir().mkdir(folder), "date folder fixture");
        struct utimbuf times; times.actime = 946728000; times.modtime = 946728000;
        require(::utime(QFile::encodeName(file).constData(), &times) == 0
                && ::utime(QFile::encodeName(folder).constData(), &times) == 0, "set known modification dates");
        w.m_path = w.m_root; w.clearSelection(); w.load();
        const QStringList paths = QStringList() << file << folder;
        for (const QString &path : paths) {
            QTreeWidgetItem *row = nullptr;
            for (int i = 0; i < w.m_list->topLevelItemCount(); ++i)
                if (w.m_list->topLevelItem(i)->data(0, ROLE_PATH).toString() == path) row = w.m_list->topLevelItem(i);
            const QDateTime modified = QFileInfo(path).lastModified();
            require(row && modified.isValid()
                    && row->data(0, ROLE_DATE).toString() == modified.toString("dd.MM.yy\nhh:mm")
                    && row->data(0, ROLE_DETAIL).toString().startsWith(modified.toString("dd.MM.yyyy hh:mm")),
                    "list and row details show modification time, not creation time");
        }
        w.m_info->hide(); w.m_selection.add(folder);  w.showInfo();
        const QString folderInfo = w.m_info->text();
        const QDateTime created = fileBirthTime(folder);
        require(folderInfo.contains(QString::fromUtf8("Создана: ") + (created.isValid()
                    ? created.toString("dd.MM.yyyy hh:mm") : QString::fromUtf8("недоступна")))
                && folderInfo.contains(QString::fromUtf8("Изменена: ") + QFileInfo(folder).lastModified().toString("dd.MM.yyyy hh:mm")),
                "folder info displays creation if available and actual modification separately");
        w.clearSelection(); w.m_info->hide(); w.m_selection.add(file);  w.showInfo();
        require(w.m_info->text().contains(QString::fromUtf8("Изменён: ") + QFileInfo(file).lastModified().toString("dd.MM.yyyy hh:mm"))
                && !w.m_info->text().contains(QString::fromUtf8("Создана:")), "file information shows modification");
        w.clearSelection(); require(QFile::remove(file) && QDir().rmdir(folder), "clean date fixtures"); w.load();
    }
    static void testBookOpening(KobrowseWindow &w) {
        require(!bookOpenEnabledFor(QString::fromLatin1("0"))
                && !bookOpenEnabledFor(QString::fromLatin1("false"))
                && !bookOpenEnabledFor(QVariant(false))
                && !bookOpenEnabledFor(QString::fromLatin1("bogus"))
                && bookOpenEnabledFor(QString::fromLatin1("1"))
                && bookOpenEnabledFor(QString::fromLatin1("true"))
                && bookOpenEnabledFor(QVariant(true))
                && !bookOpenEnabledFor(QString::fromLatin1("auto")),
                "two-state open_books policy parses booleans and rejects unsupported values");
        const QString filePath = w.m_root + "/book-policy-fixture.epub";
        QFile file(filePath); require(file.open(QIODevice::WriteOnly), "book policy fixture"); file.close();
        int calls = 0;
        testBookOpener = [&calls](const QString &, bool, QString &err) { ++calls; err = QString::fromUtf8("Тестовая ошибка"); return false; };
        w.showSettings(false); QApplication::processEvents(); loadConfig();
        require(!OPEN_BOOKS, "disabled book opening persists after leaving settings and reload");
        QTreeWidgetItem item; item.setData(0, ROLE_PATH, filePath); item.setData(0, ROLE_DIR, false);
        w.onItem(&item);
        require(calls == 0 && w.isVisible() && w.m_footerNotice->text().contains(QString::fromUtf8("выключено")),
                "disabled open_books blocks direct file click before opening backend");
        QString error;
        require(!openBook(filePath, true, error) && calls == 0 && error.contains(QString::fromUtf8("выключено")),
                "central open gateway cannot bypass disabled open_books");
        SearchWindow *search = new SearchWindow(&w, searchHost()); search->resize(768, 1024); search->show(); QApplication::processEvents();
        search->m_scope = SearchScope::Books;
        search->m_paths << filePath;
        QTreeWidgetItem *result = new QTreeWidgetItem(search->m_list, QStringList() << "book-policy-fixture");
        search->openResult(result);
        require(calls == 0 && search->isVisible() && search->m_msg->text().contains(QString::fromUtf8("выключено")),
                "disabled open_books blocks search result before opening backend");
        OPEN_BOOKS = true;
        w.onItem(&item); require(calls == 1 && w.isVisible() && !w.m_actions->isVisible(), "enabled open_books reaches direct opening backend");
        search->openResult(result); require(calls == 2 && search->isVisible() && !search->m_rescanCard.card->isVisible(), "enabled open_books reaches search opening backend");
        delete search; testBookOpener = std::function<bool(const QString &, bool, QString &)>();
        QFile::remove(filePath); loadConfig(); w.showSettings(true); QApplication::processEvents();
    }
    static void testSuccessfulBookHandoff() {
        QWidget host; host.resize(768, 1024); host.show();
        const QString path = QString::fromUtf8(KOBROWSE_ROOT) + "/handoff.epub";
        QFile book(path); require(book.open(QIODevice::WriteOnly), "book handoff fixture"); book.close();
        const bool savedMode = OPEN_BOOKS; OPEN_BOOKS = true;
        testBookOpener = [](const QString &, bool, QString &) { return true; };
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        SearchWindow *search = new SearchWindow(&host, searchHost()); g_search = search; search->show();
        QPointer<KobrowseWindow> browserGuard(browser); QPointer<SearchWindow> searchGuard(search);
        search->m_scope = SearchScope::Books;
        search->m_paths << path;
        QTreeWidgetItem *item = new QTreeWidgetItem(search->m_list, QStringList() << "handoff");
        search->openResult(item);
        require(!browser->isVisible() && !search->isVisible() && !g_win && !g_search, "successful search handoff closes both overlays");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(browserGuard.isNull() && searchGuard.isNull(), "closed overlays are deleted");
        g_win.clear(); g_search = nullptr;
        KobrowseWindow *direct = new KobrowseWindow(&host); g_win = direct; direct->show();
        QPointer<KobrowseWindow> directGuard(direct);
        QTreeWidgetItem directItem; directItem.setData(0, ROLE_PATH, path); directItem.setData(0, ROLE_DIR, false);
        direct->onItem(&directItem); require(!direct->isVisible(), "direct handoff closes browser");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(directGuard.isNull(), "direct browser destroyed after handoff");
        g_win.clear(); testBookOpener = std::function<bool(const QString &, bool, QString &)>();
        OPEN_BOOKS = savedMode; QFile::remove(path);
    }
    static void testShiftPaint() {
        require(BuiltinKeyboard::hasLongAction(QString::fromLatin1("Sft")), "Shift participates in hold handling");
        const int expected[2][3] = {{1, 0, 0}, {2, 2, 0}};
        for (int held = 0; held < 2; ++held)
            for (int state = 0; state < 3; ++state)
                require(BuiltinKeyboard::shiftAfterPress(state, held != 0) == expected[held][state],
                        "Only holding Shift can enable Caps Lock");
        BuiltinKeyboard::KeyButton key;
        key.resize(96, 96);
        key.setProperty("role", "Sft");
        key.setProperty("functionKey", true);
        key.setStyleSheet(BuiltinKeyboard::rowKeyQss());
        QVector<QPushButton *> keys; keys << &key;
        for (int shift = 0; shift <= 2; ++shift) {
            BuiltinKeyboard::updateKeyFaces(keys, 0, 0, shift, 0, false);
            QImage image(key.size(), QImage::Format_RGB32);
            image.fill(Qt::white); key.render(&image);
            require(QColor::fromRgb(image.pixel(12, 48)) == QColor(85, 85, 85), "Shift background stays dark grey in every state");
            require(QColor::fromRgb(image.pixel(48, 56)) == (shift == 0 ? QColor(85, 85, 85) : shift == 1 ? QColor(Qt::white) : QColor(Qt::black)),
                    "Shift arrow is outline, filled white, or filled black for Caps Lock");
        }
    }
    static void testAlignedKeyboardRows() {
        require(BuiltinKeyboard::keyRowHeight(1000) == 62, "keyboard keys are ten percent shorter");
        for (int width : {240, 768, 1138}) {
            const int gap = 5;
            const auto check = [=](const QVector<BuiltinKeyboard::KeyDef> &row) {
                if (row.isEmpty()) return;
                const auto keys = BuiltinKeyboard::alignedKeyWidths(row, width, gap);
                int used = (keys.size() + 1) * gap;
                for (const int key : keys) { require(key > 0, "every key has positive width"); used += key; }
                require(used == width, "all keyboard rows share exact bottom-row edges");
            };
            for (const auto &layout : BuiltinKeyboard::KB)
                for (const auto &row : layout.keys) check(row);
            check(BuiltinKeyboard::KB_DIGITS);
        }
    }
    static void testScreenshotPath() {
        QTemporaryDir dir;
        require(dir.isValid(), "screenshot fixture root");
        const QString original = dir.filePath("screen_001.png");
        const QString target = dir.filePath(".kobrowse_scr/screen_001.png");
        require(screenshotPathInFolder(original, dir.path(), false) == original
                && !QFileInfo::exists(dir.filePath(".kobrowse_scr")), "disabled hook leaves original path and volume alone");
        const QString other = dir.filePath("other.png");
        require(screenshotPathInFolder(other, dir.path(), true) == other, "unexpected template is not redirected");
        QFile obstruction(dir.filePath(".kobrowse_scr"));
        require(obstruction.open(QIODevice::WriteOnly), "create directory obstruction");
        obstruction.close();
        require(!screenshotFolderReady(dir.path(), true) && screenshotPathInFolder(original, dir.path(), true) == original,
                "blocked destination is not replaced");
        require(obstruction.remove(), "remove directory obstruction");
        require(screenshotPathInFolder(original, dir.path(), true) == original
                && !QFileInfo::exists(dir.filePath(".kobrowse_scr")), "hook does not create a missing directory");
        require(screenshotFolderReady(dir.path(), true) && QFileInfo(dir.filePath(".kobrowse_scr")).isDir(),
                "enable prepares destination before the first capture");
        require(screenshotPathInFolder(original, dir.path(), true) == target, "redirect preserves index");
        QFile occupied(target);
        require(occupied.open(QIODevice::WriteOnly), "create occupied index");
        occupied.close();
        require(screenshotPathInFolder(original, dir.path(), false) == original && QFileInfo(target).isFile(),
                "disabled path leaves existing captures intact");
        require(screenshotPathInFolder(original, dir.path(), true) == target,
                "the existing path is still returned so Nickel can check its occupancy");
    }
    static void testLibraryRescanAndOpenBook() {
        QWidget host; host.resize(768, 1024); host.show();
        const QString path = QString::fromUtf8(KOBROWSE_ROOT) + "/unindexed-book.epub";
        QFile book(path); require(book.open(QIODevice::WriteOnly), "unindexed book fixture"); book.close();
        const bool savedMode = OPEN_BOOKS; OPEN_BOOKS = true;

        bool indexed = false;
        std::function<void()> pendingDone;
        int rescanCount = 0;
        testBookOpener = [&indexed](const QString &, bool, QString &err) {
            if (indexed) return true;
            err = bookNotInLibraryMessage();
            return false;
        };
        testLibraryRescanner = [&pendingDone, &rescanCount](const std::function<void()> &done, QString &) {
            ++rescanCount;
            pendingDone = done;
            return true;
        };

        const QString hiddenDir = QFileInfo(path).absolutePath() + "/.hidden-book-fixture/subfolder";
        require(QDir().mkpath(hiddenDir), "hidden book folder fixture");
        QFile hiddenBook(hiddenDir + "/book.epub");
        require(hiddenBook.open(QIODevice::WriteOnly), "hidden book fixture"); hiddenBook.close();
        const bool savedHide = HIDE_KOBO_DOTFILES;
        QString openError;
        bool offerRescan = true;
        HIDE_KOBO_DOTFILES = true;
        require(!openBook(hiddenBook.fileName(), true, openError, &offerRescan)
                && !offerRescan && openError != bookNotInLibraryMessage(), "excluded hidden book does not offer rescan");
        HIDE_KOBO_DOTFILES = false;
        require(!openBook(hiddenBook.fileName(), true, openError, &offerRescan)
                && offerRescan && openError == bookNotInLibraryMessage(), "allowed hidden book still offers rescan");
        HIDE_KOBO_DOTFILES = savedHide;
        require(hiddenBook.remove() && QDir().rmpath(hiddenDir), "remove hidden book fixture");

        // 1. Direct file list: missing book shows notice + single-book rescan menu.
        KobrowseWindow *browser = new KobrowseWindow(&host);
        g_win = browser; browser->resize(768, 1024); browser->show(); QApplication::processEvents();
        QPointer<KobrowseWindow> browserGuard(browser);
        QTreeWidgetItem *bookRow = nullptr;
        for (int i = 0; i < browser->m_list->topLevelItemCount(); ++i) {
            if (browser->m_list->topLevelItem(i)->data(0, ROLE_PATH).toString() == path) {
                bookRow = browser->m_list->topLevelItem(i);
                break;
            }
        }
        require(bookRow != nullptr, "unindexed book visible in browser list");
        browser->onItem(bookRow);
        require(browser->isVisible()
                && browser->m_selection.isEmpty()
                && browser->m_footerNotice->text() == bookNotInLibraryMessage()
                && browser->m_confirm->isVisible() && !browser->m_actions->isVisible()
                && browser->m_confirmYes->text() == QString::fromUtf8("Обновить и открыть"),
                "browser uses a confirmation card for an unindexed book");
        browser->m_confirmNo->click();
        require(!browser->m_confirm->isVisible() && browser->m_pendingBookConfirmation.isEmpty(),
                "cancel dismisses confirmation without starting rescan");
        browser->onItem(bookRow);
        browser->m_confirmYes->click();
        require(rescanCount == 1 && !browser->isVisible() && static_cast<bool>(pendingDone),
                "browser hides while Nickel library rescan is running");
        pendingDone(); pendingDone = std::function<void()>();
        require(browser->isVisible() && !browser->m_actions->isVisible()
                && browser->m_footerNotice->text() == bookNotInLibraryMessage(),
                "failed reopen after rescan restores browser with notice and without reopening menu");

        // Reopen menu, index book during rescan -> browser closes and deletes after rescan finishes.
        browser->onItem(bookRow);
        const QPoint browserRescanTap = browser->m_confirmYes->mapTo(browser, browser->m_confirmYes->rect().center());
        touch(*browser, QEvent::TouchBegin, browserRescanTap);
        touch(*browser, QEvent::TouchEnd, browserRescanTap);
        require(rescanCount == 2 && !browser->isVisible() && static_cast<bool>(pendingDone),
                "touching rescan menu action starts library rescan");
        indexed = true;
        pendingDone(); pendingDone = std::function<void()>();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(browserGuard.isNull() && !g_win, "successful reopen after rescan closes browser");

        // 2. SearchWindow stacked above KobrowseWindow: hides both during rescan, restores or closes both.
        indexed = false;
        browser = new KobrowseWindow(&host); g_win = browser; browser->resize(768, 1024); browser->show();
        SearchWindow *search = new SearchWindow(&host, searchHost()); g_search = search; search->resize(768, 1024); search->show();
        QApplication::processEvents();
        browserGuard = browser;
        QPointer<SearchWindow> searchGuard(search);
        search->m_scope = SearchScope::Books;
        search->m_paths << path;
        QTreeWidgetItem *searchRow = new QTreeWidgetItem(search->m_list, QStringList() << "unindexed-book.epub");
        search->openResult(searchRow);
        require(search->isVisible() && browser->isVisible()
                && !search->m_msg->isVisible()
                && search->m_deviceStatus->statusText() == bookNotInLibraryMessage()
                && search->m_rescanCard.card->isVisible()
                && search->m_rescanCard.yesButton->text() == QString::fromUtf8("Обновить и открыть"),
                "search uses the same confirmation card for an unindexed book");
        const QPoint searchRescanTap = search->m_rescanCard.yesButton->mapTo(search, search->m_rescanCard.yesButton->rect().center());
        touchSearch(*search, QEvent::TouchBegin, searchRescanTap);
        touchSearch(*search, QEvent::TouchEnd, searchRescanTap);
        require(rescanCount == 3 && !search->isVisible() && !browser->isVisible() && static_cast<bool>(pendingDone),
                "search rescan hides both SearchWindow and underlying KobrowseWindow");
        pendingDone(); pendingDone = std::function<void()>();
        require(browser->isVisible() && search->isVisible() && !search->m_rescanCard.card->isVisible()
                && search->m_msg->text() == bookNotInLibraryMessage(),
                "failed search rescan restores both windows and displays error");

        // Successful reopen after rescan closes both SearchWindow and KobrowseWindow.
        search->openResult(searchRow);
        require(search->m_rescanCard.card->isVisible(), "search rescan menu reopens");
        search->runRescanMenuAction(SearchWindow::SearchActRescanOpen);
        require(rescanCount == 4 && !search->isVisible() && !browser->isVisible() && static_cast<bool>(pendingDone),
                "search rescan hides both windows again");
        indexed = true;
        pendingDone(); pendingDone = std::function<void()>();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(browserGuard.isNull() && searchGuard.isNull() && !g_win && !g_search,
                "successful search rescan closes and deletes both SearchWindow and KobrowseWindow");

        testBookOpener = std::function<bool(const QString &, bool, QString &)>();
        testLibraryRescanner = std::function<bool(const std::function<void()> &, QString &)>();
        OPEN_BOOKS = savedMode;
        QFile::remove(path);
    }
    static void testMinimumFirmwareEnforcement() {
        const QString root = QString::fromUtf8(KOBROWSE_ROOT);
        const QString koboDir = root + "/.kobo";
        const QString versionPath = koboDir + "/version";
        const QString markerPath = root + "/.adds/kobrowse/uninstall";
        require(QDir().mkpath(koboDir) && QDir().mkpath(root + "/.adds/kobrowse"), "firmware enforcement dirs");
        QFile marker(markerPath);
        require(marker.open(QIODevice::WriteOnly), "create uninstall marker"); marker.write("marker"); marker.close();
        QFile ver(versionPath);
        require(ver.open(QIODevice::WriteOnly | QIODevice::Truncate), "write old firmware version");
        ver.write("00000000000,4.37.0,4.37.21586,4.37.0,4.37.0,00000000-0000-0000-0000-000000000384\n");
        ver.close();
        QWidget host; host.resize(768, 1024); host.show();
        require(!enforceMinimumFirmware() && uninstallRequested(root),
                "unsupported firmware schedules automatic uninstall by removing marker");
        if (g_uninstallTimer) g_uninstallTimer->stop();
        QFile errFile(QString::fromUtf8(KOBROWSE_ERROR_LOG));
        require(errFile.open(QIODevice::ReadOnly) && errFile.readAll().contains("4.38.21908"),
                "unsupported firmware records reason in error log");
        errFile.close();
        kobrowse_open();
        ksearch_open();
        require(!g_win && !g_search, "kobrowse_open and ksearch_open refuse to open on unsupported firmware");

        require(marker.open(QIODevice::WriteOnly), "restore uninstall marker"); marker.write("marker"); marker.close();
        require(ver.open(QIODevice::WriteOnly | QIODevice::Truncate), "write supported firmware version");
        ver.write("00000000000,4.38.0,4.38.21908,4.38.0,4.38.0,00000000-0000-0000-0000-000000000386\n");
        ver.close();
        require(enforceMinimumFirmware() && !uninstallRequested(root),
                "supported firmware 4.38.21908 keeps uninstall marker intact");
        QFile::remove(versionPath);
        QFile::remove(markerPath);
    }
    static void testSearchPlace() {
        const SearchPlace saved = g_searchPlace;
        QWidget host; host.resize(768, 1024); host.show();
        auto *search = new SearchWindow(&host, searchHost());
        g_search = search;
        search->setGeometry(host.rect());
        SearchPlace place;
        place.query = QStringLiteral("sample draft");
        place.cursor = 6;
        place.scope = SearchScope::Images;
        place.searched = true;
        place.showHidden = SHOW_HIDDEN;
        for (int i = 0; i < 50; ++i) {
            const auto name = QStringLiteral("sample-%1.png").arg(i);
            place.results.append(FileSearchResult{QStringLiteral("/saved/") + name, name, QString()});
        }
        search->restorePlace(place);
        search->show(); QApplication::processEvents();
        search->m_list->scrollToItem(search->m_list->topLevelItem(12), QAbstractItemView::PositionAtTop);
        auto *scroll = search->m_list->verticalScrollBar();
        scroll->setValue(scroll->value() + 7);
        const int scrollPosition = scroll->value();
        require(scrollPosition > 0, "search snapshot starts below first result");
        search->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(!g_search && g_searchPlace.topRow == 12 && g_searchPlace.pixelOffset == 7,
                "closing search captures the visible result and its pixel offset");
        search = new SearchWindow(&host, searchHost());
        g_search = search;
        search->setGeometry(host.rect());
        const auto before = KobrowseIoTest::counts().qtListings;
        search->restorePlace(g_searchPlace);
        search->show(); QApplication::processEvents();
        require(search->m_field->text() == place.query && search->cursorPos() == 6 && search->m_scope == SearchScope::Images
                && search->m_paths.size() == 50 && !search->isSearchKeyboardVisible()
                && search->m_list->verticalScrollBar()->value() == scrollPosition
                && KobrowseIoTest::counts().qtListings == before,
                "reopening search restores query, scope and scroll without rescanning");
        search->close(); QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        g_searchPlace = saved;
    }

    static void testEditorProfile() {
        static QStringList records;
        records.clear();
        TextEditorHost services = textEditorHost();
        services.profile = [](const QString &line) { records << line; };
        QWidget host;
        host.resize(768, 1024); host.show();
        TextDocumentData doc; doc.text = QStringLiteral("profile\nfixture");
        const QString root = QString::fromUtf8(KOBROWSE_ROOT);
        QElapsedTimer open; open.start();
        TextEditorWindow editor(&host, root, QString(), root + "/profile.txt", doc, false, false, false, services, {}, open);
        editor.resize(host.size()); editor.show();
        QApplication::processEvents();
        QPaintEvent paint(editor.m_editor->viewport()->rect());
        editor.eventFilter(editor.m_editor->viewport(), &paint);
        editor.eventFilter(editor.m_editor->viewport(), &paint);
        editor.setEditMode(true);
        editor.eventFilter(editor.m_editor->viewport(), &paint);
        editor.eventFilter(editor.m_editor->viewport(), &paint);
        const auto count = [](const QString &part) { return records.filter(part).size(); };
        for (int i = 0; i < 3; ++i) QApplication::processEvents();
        require(editor.profileId() != 0 && count(QStringLiteral("view document:")) == 1
                && count(QStringLiteral("deferred paginate:")) == 1
                && count(QStringLiteral("first viewport paint:")) == 1
                && count(QStringLiteral("first edit viewport paint:")) == 1
                && count(QStringLiteral("edit transition:")) == 1 && count(QStringLiteral("keyboard_ms=")) == 1,
                "editor profile records the open and edit phases and only the first paint of each");
        require(count(QStringLiteral(" id=%1 ").arg(editor.profileId())) == records.size(),
                "editor profile groups all phases under one id");
        require(editor.m_textActions->isVisible() && !editor.m_copyText->isEnabled()
                && !editor.m_undoText->isEnabled(), "editor starts with no selection or undo history");
        QTextCursor start(editor.m_editor->document());
        editor.m_editor->setTextCursor(start);
        editor.m_selectText->click();
        QTextCursor end = start;
        end.setPosition(7);
        QApplication::processEvents();
        const QPoint tap = editor.m_editor->viewport()->mapToGlobal(editor.m_editor->cursorRect(end).center());
        dispatchTouch(editor.m_editor->viewport(), QEvent::TouchBegin, tap);
        dispatchTouch(editor.m_editor->viewport(), QEvent::TouchEnd, tap);
        require(editor.m_editor->textCursor().selectedText() == "profile" && editor.m_copyText->isEnabled(),
                "edit selection extends to tapped character");
        editor.m_copyText->click();
        require(QApplication::clipboard()->text() == "profile" && !editor.m_selectText->isChecked()
                && !editor.m_editor->textCursor().hasSelection(), "copy writes text and ends selection mode");
        QTextCursor inside = start; inside.setPosition(3);
        editor.selectAtHold(editor.m_editor->viewport()->mapTo(&editor, editor.m_editor->cursorRect(inside).center()));
        require(editor.m_editor->textCursor().selectedText() == "profile" && !editor.m_selectText->isChecked(),
                "holding a word selects it without toggling selection mode");
        editor.m_cutText->click();
        require(editor.m_editor->toPlainText() == "\nfixture", "cut copies and removes the selected word");
        editor.m_undoText->click();
        editor.m_redoText->click();
        require(editor.m_editor->toPlainText() == "\nfixture", "redo repeats the cut");
        editor.m_undoText->click();
        editor.selectAtHold(editor.m_editor->viewport()->mapTo(&editor, editor.m_editor->cursorRect(inside).center()));
        QApplication::clipboard()->setText(QStringLiteral("changed"));
        editor.m_pasteText->click();
        require(editor.m_editor->toPlainText() == "changed\nfixture" && editor.m_undoText->isEnabled()
                && editor.m_dirty, "paste replaces selection and enables undo");
        editor.m_undoText->click();
        require(editor.m_editor->toPlainText() == doc.text && !editor.m_dirty,
                "undo restores original text and clears dirty marker");
        editor.setEditMode(false);
        require(!editor.m_textActions->isVisible() && !editor.m_selectText->isChecked(),
                "view mode hides editing tools and exits selection mode");
        editor.toggleNavigation();
        require(editor.m_navigation->isVisible() && editor.m_kbBox->isVisible(), "search works in view mode with the built-in keyboard");
        require(editor.layout()->indexOf(editor.m_navigation) < editor.layout()->indexOf(editor.m_textActions),
                "editor search row sits above action buttons");
        editor.insertEditorText(QStringLiteral("file"));
        editor.submitNavigation();
        require(editor.m_findMatch.selectedText() == "file" && editor.m_editor->extraSelections().size() == 1
                && editor.m_editor->toPlainText() == doc.text, "search highlights text without editing it");
        const int match = editor.m_findMatch.selectionStart();
        editor.submitNavigation(true);
        require(editor.m_findMatch.selectionStart() == match, "search wraps backwards to the only match");
        editor.m_navigationInput->setText(QStringLiteral("absent"));
        editor.submitNavigation();
        require(editor.m_findMatch.isNull() && editor.m_editor->extraSelections().isEmpty(), "missing query clears highlight");
        editor.setEditMode(true);
        editor.toggleNavigation();
        editor.m_navigationInput->setText(QStringLiteral("fixture"));
        editor.submitNavigation();
        require(editor.m_findMatch.selectedText() == "fixture" && editor.m_editor->textCursor().blockNumber() == 1
                && editor.m_editor->toPlainText() == doc.text && !editor.m_dirty,
                "finding text in edit mode moves to the match without changing the document");
    }

    static void testTextEditorAndCreateTextFile() {
        QWidget host; host.resize(768, 1024); host.show();
        const QString root = QString::fromUtf8(KOBROWSE_ROOT);
        const QString workDir = root + "/text-editor-suite";
        require(QDir().mkpath(workDir) && QDir().mkpath(root + "/.adds/kobrowse/logs"), "text editor suite dirs");

        const bool savedOpenBooks = OPEN_BOOKS;
        const bool savedAllowAdds = ALLOW_ADDS;
        OPEN_BOOKS = false; // Even when book opening is disabled, .txt/.md/.log open in built-in editor!
        ALLOW_ADDS = false;

        int bookOpenerCalls = 0;
        testBookOpener = [&bookOpenerCalls](const QString &, bool, QString &) {
            ++bookOpenerCalls;
            return true;
        };

        KobrowseWindow *browser = new KobrowseWindow(&host);
        g_win = browser;
        browser->m_path = workDir;
        browser->resize(768, 1024);
        browser->load();
        browser->show();
        QApplication::processEvents();

        // 1. Writable folder context menu offers «Создать файл» alongside «Создать папку» and stays in browser on create.
        browser->m_menuRequested = true;
        browser->updateActions();
        bool foundCreateFolder = false, foundCreateText = false, foundLegacyCreateText = false;
        for (int i = 0; i < browser->m_actions->topLevelItemCount(); ++i) {
            const QString label = browser->m_actions->topLevelItem(i)->text(0);
            if (label == QString::fromUtf8("Создать папку")) foundCreateFolder = true;
            if (label == QString::fromUtf8("Создать файл")) foundCreateText = true;
            if (label == QString::fromUtf8("Создать текстовый файл")) foundLegacyCreateText = true;
        }
        require(foundCreateFolder && foundCreateText && !foundLegacyCreateText,
                "writable folder context menu includes Создать файл alongside Создать папку");

        browser->runMenuAction(BrowserMenu::ActCreateText);
        require(g_search != nullptr && g_search->m_title->text() == QString::fromUtf8("Создать файл"),
                "ActCreateText opens NameInputWindow with Создать файл title");
        g_search->m_field->setText(QString::fromUtf8("заметка.txt"));
        g_search->submitInput();
        QApplication::processEvents();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QApplication::processEvents();

        const QString createdTxt = workDir + QString::fromUtf8("/заметка.txt");
        require(QFileInfo(createdTxt).isFile() && g_editor.isNull() && browser->isVisible() && bookOpenerCalls == 0,
                "creating text file writes empty .txt and stays in KobrowseWindow without auto-opening editor");

        browser->openFile(createdTxt);
        QApplication::processEvents();
        require(!g_editor.isNull() && g_editor->isVisible() && !g_editor->m_editMode && !g_editor->m_readOnly
                && g_editor->m_deviceStatus != nullptr && g_editor->m_deviceStatus->isVisible()
                && g_editor->m_closeBtn != nullptr && g_editor->m_closeBtn->objectName() == "closeTextEditor"
                && g_editor->m_titleLabel->font().family() == "Georgia"
                && g_editor->m_titleLabel->mapTo(g_editor.data(), QPoint()).x()
                   < g_editor->m_closeBtn->mapTo(g_editor.data(), QPoint()).x()
                && !g_editor->findChild<QPushButton *>("textEditorFontMinus")
                && !g_editor->findChild<QPushButton *>("textEditorFontPlus")
                && g_editor->m_footer->isVisible()
                && g_editor->m_encodingLabel->text().contains(QString::fromUtf8("симв.: 0 · строк: 0 · UTF-8")),
                "TextEditorWindow shows DeviceStatusBar, Georgia title left, close X right, and char/line/encoding status");
        const int modeButtonWidth = g_editor->m_editBtn->width();
        const int filenameX = g_editor->m_titleLabel->x();
        require(!g_editor->m_saveBtn->isVisible(), "save is hidden in view mode");
        g_editor->m_editBtn->click();
        require(g_editor->m_editMode && !g_editor->m_footer->isVisible()
                && !g_editor->m_prevPage->isVisible() && !g_editor->m_pageLabel->isVisible()
                && !g_editor->m_nextPage->isVisible() && !g_editor->m_encodingLabel->isVisible(),
                "edit mode hides the entire document status footer");

        QApplication::processEvents();
        require(g_editor->m_saveBtn->isVisible() && g_editor->m_saveBtn->x() < g_editor->m_editBtn->x()
                && g_editor->m_editBtn->width() == modeButtonWidth && g_editor->m_titleLabel->x() == filenameX,
                "save is left of the fixed-width mode control and filename starts in the same place");
        const QSize editorViewport = g_editor->m_editor->viewport()->size();
        const int keyboardHeight = g_editor->m_kbBox->height();
        for (int layout : {1, 2, 3, 0}) {
            require(!g_editor->m_btns.isEmpty(), "fallback keyboard has keys before switching");
            QPointer<QPushButton> oldKey = g_editor->m_btns.first();
            g_editor->setLayoutIndex(layout);
            require(oldKey.isNull(), "rebuilding shared keyboard destroys old keys immediately");
            QApplication::processEvents();
            require(g_editor->m_kbBox->height() == keyboardHeight
                    && g_editor->m_editor->viewport()->size() == editorViewport,
                    "switching fallback layouts does not resize the document viewport");
        }

        const auto keyRowBounds = [&](int row) {
            QRect bounds;
            for (QPushButton *button : g_editor->m_btns)
                if (button->property("row").toInt() == row)
                    bounds = bounds.united(button->geometry());
            return bounds;
        };
        const QRect russianBottom = keyRowBounds(3);
        require(keyRowBounds(2).left() == keyRowBounds(0).left()
                && keyRowBounds(2).right() == keyRowBounds(0).right(), "RU shift and backspace stay inside letter-row edges");
        g_editor->setLayoutIndex(1); QApplication::processEvents();
        require(keyRowBounds(3) == russianBottom, "RU and EN bottom rows share the same geometry");
        g_editor->setLayoutIndex(0); QApplication::processEvents();

        // Multi-line input via fallback keyboard (including Ret -> newline) and atomic save.
        QPushButton *retBtn = nullptr;
        for (QPushButton *b : g_editor->m_btns) {
            if (b->property("role").toString() == QString::fromLatin1("Ret")) { retBtn = b; break; }
        }
        g_editor->insertEditorText(QString::fromUtf8("Первая строка"));
        if (retBtn) g_editor->onKeyClick(retBtn);
        else g_editor->insertEditorText(QString::fromUtf8("\n"));
        g_editor->insertEditorText(QString::fromUtf8("Вторая строка"));
        require(g_editor->m_dirty && g_editor->m_saveBtn->isEnabled()
                && g_editor->m_encodingLabel->text().contains(QString::fromUtf8("симв.: 27 · строк: 2 · UTF-8")),
                "editing marks document dirty, enables Save, and updates char/line count live");

        // Tap-to-place cursor in edit mode (including when m_nativeActive is true on Kobo hardware).
        {
            QApplication::processEvents();
            const int targetPos = 21; // right before "строка" on line 2 ("Первая строка\nВторая " = 21 chars)
            QTextCursor targetCur = g_editor->m_editor->textCursor();
            targetCur.setPosition(targetPos);
            const QRect curRect = g_editor->m_editor->cursorRect(targetCur);
            const QPoint tapGlobal = g_editor->m_editor->viewport()->mapToGlobal(
                QPoint(curRect.right() + 1, curRect.center().y()));
            const bool savedNativeActive = g_editor->m_nativeActive;
            g_editor->m_nativeActive = true;
            // Orphaned TouchEnd without TouchBegin must NOT move cursor.
            dispatchTouch(g_editor->m_editor->viewport(), QEvent::TouchEnd,
                          g_editor->m_editor->viewport()->mapToGlobal(QPoint(2, 2)));
            require(g_editor->m_editor->textCursor().position() == 27,
                    "orphaned TouchEnd on editor viewport does not jump cursor");
            // Genuine tap on line 2 with m_nativeActive=true places cursor at tapped character.
            dispatchTouch(g_editor->m_editor->viewport(), QEvent::TouchBegin, tapGlobal);
            dispatchTouch(g_editor->m_editor->viewport(), QEvent::TouchEnd, tapGlobal);
            g_editor->m_nativeActive = savedNativeActive;
            require(g_editor->m_editor->textCursor().position() == targetPos,
                    "tapping text in edit mode with NativeKeyboard active places cursor at tapped character");
            g_editor->insertEditorText(QString::fromUtf8("новая "));
            require(g_editor->m_editor->toPlainText()
                        == QString::fromUtf8("Первая строка\nВторая новая строка"),
                    "typing after tap-to-cursor inserts text at the tapped cursor position");
            // Restore original text before saving so downstream assertions stay intact.
            g_editor->m_editor->setPlainText(QString::fromUtf8("Первая строка\nВторая строка"));
            require(g_editor->m_editor->toPlainText() == QString::fromUtf8("Первая строка\nВторая строка"),
                    "restored original two-line text after tap-to-cursor check");
        }

        require(g_editor->saveDocument() && !g_editor->m_dirty && !g_editor->m_saveBtn->isEnabled(),
                "saving text document clears dirty flag");
        QFile savedTxt(createdTxt);
        require(savedTxt.open(QIODevice::ReadOnly)
                && QString::fromUtf8(savedTxt.readAll()) == QString::fromUtf8("Первая строка\nВторая строка"),
                "saved multi-line text matches disk content");
        savedTxt.close();
        g_editor->requestClose();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(g_editor.isNull() && browser->isVisible() && !browser->m_booksModified,
                "closing clean text editor returns to browser without marking books modified");

        {
            const QString path = workDir + "/changed-text.txt";
            const auto write = [&](const QByteArray &bytes) {
                QFile file(path);
                require(file.open(QIODevice::WriteOnly | QIODevice::Truncate)
                        && file.write(bytes) == bytes.size(), "write conflict fixture");
            };
            write("old\r\nsecond\nthird\rfourth");
            browser->openTextFile(path, true);
            require(g_editor && g_editor->m_editMode, "conflict fixture opens directly in edit mode");
            g_editor->m_editor->setPlainText(QStringLiteral("new\nsecond\nthird\nfourth"));
            write("ext\r\nsecond\nthird\rfourth"); // same byte length, potentially same FAT timestamp
            require(!g_editor->saveDocument() && g_editor->m_dirty && g_editor->m_saveCopyOffer,
                    "a same-size external edit prompts for a copy and leaves edits dirty");
            g_editor->m_confirmNo->click();
            require(g_editor->m_dirty && !g_editor->m_saveCopyOffer && !g_editor->m_confirm->isVisible(),
                    "declining the copy leaves edits and original intact");
            require(!g_editor->saveDocument() && g_editor->m_saveCopyOffer, "retry still detects conflict");
            g_editor->m_confirmYes->click();
            const QString copy = workDir + "/changed-text (1).txt";
            QFile original(path), savedCopy(copy);
            require(g_editor->m_path == copy && !g_editor->m_dirty
                    && original.open(QIODevice::ReadOnly) && original.readAll() == "ext\r\nsecond\nthird\rfourth"
                    && savedCopy.open(QIODevice::ReadOnly) && savedCopy.readAll() == "new\r\nsecond\nthird\rfourth",
                    "save copy preserves external bytes and original line endings and switches the editor to the copy");
            original.close(); savedCopy.close();
            g_editor->m_editor->setPlainText(QStringLiteral("next\nsecond\nthird\nfourth"));
            require(g_editor->saveDocument() && !g_editor->m_saveCopyOffer, "copy has its own save baseline");
            g_editor->requestClose(); QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            require(QFile::remove(path) && QFile::remove(copy), "remove conflict fixtures");
        }

        // 2. Markdown (.md) rendered view (including explicit ordered 5./6. numbering without left clipping),
        // raw toggle with line-number gutter, and unsaved-changes confirmation (Cancel left, Confirm right).
        const QString mdPath = workDir + "/readme.md";
        QFile mdFile(mdPath);
        require(mdFile.open(QIODevice::WriteOnly | QIODevice::Truncate), "create md fixture");
        mdFile.write("# Заголовок MD\n\n"
                     "5. **Повторные проверки в одном окне**\n"
                     "   дополнительная строка пятого пункта\n"
                     "6. **Рефакторинг**\n\n- bullet\n- [x] done\n- [ ] todo\n");
        mdFile.close();
        browser->load();
        browser->openFile(mdPath);
        QApplication::processEvents();
        require(!g_editor.isNull() && g_editor->isVisible() && !g_editor->m_editMode
                && g_editor->m_mdToggleBtn->isVisible() && g_editor->m_renderMarkdown
                && !g_editor->m_editor->lineNumbersVisible()
                && !g_editor->m_editor->gutterWidget()->isVisible()
                && g_editor->m_editor->toPlainText().contains(QString::fromUtf8("5. Повторные проверки"))
                && g_editor->m_editor->toPlainText().contains(QString::fromUtf8("6. Рефакторинг"))
                && bookOpenerCalls == 0,
                "opening .md renders explicit 5./6. ordered numbers without line-number gutter or invoking book reader");
        int markerCount = 0;
        const auto *mdDoc = g_editor->m_editor->document();
        for (QTextBlock block = mdDoc->begin(); block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                const QTextCharFormat format = it.fragment().charFormat();
                if (!format.isImageFormat()) continue;
                ++markerCount;
                const QUrl name(format.toImageFormat().name());
                require(!mdDoc->resource(QTextDocument::ImageResource, name).value<QImage>().isNull(),
                        "Markdown marker resolves to an image without a font glyph");
            }
        }
        require(markerCount == 3, "Markdown includes images for bullet and both checkbox states");
        for (QTextBlock blk = g_editor->m_editor->document()->begin(); blk.isValid(); blk = blk.next()) {
            const QRectF br = g_editor->m_editor->document()->documentLayout()->blockBoundingRect(blk);
            if (const QTextLayout *tl = blk.layout()) {
                for (int li = 0; li < tl->lineCount(); ++li) {
                    require(tl->lineAt(li).rect().translated(br.topLeft()).left() >= -0.5,
                            "rendered Markdown lines never extend into negative left margin where numbers clip");
                }
            }
        }
        g_editor->m_mdToggleBtn->click();
        require(!g_editor->m_renderMarkdown && g_editor->m_editor->toPlainText().contains("# Заголовок MD")
                && g_editor->m_editor->lineNumbersVisible()
                && g_editor->m_editor->gutterWidget()->isVisible(),
                "Markdown toggle switches to raw source view and shows line-number gutter");
        g_editor->m_editBtn->click();
        require(g_editor->m_editMode && g_editor->m_editor->lineNumbersVisible(),
                "Edit button enters edit mode and keeps line-number gutter visible");
        g_editor->insertEditorText(QString::fromUtf8("Дополнение\n"));
        require(g_editor->m_dirty, "unsaved edit sets dirty state");
        {
            QPointer<TextEditorWindow> beforeSleep = g_editor;
            const QString draft = beforeSleep->m_rawText;
            SleepViewState state(true);
            SleepLifecycle life([&state]() { return state; });
            life.attach(beforeSleep.data(), 0);
            require(QMetaObject::invokeMethod(&life, "aboutToSleep", Qt::DirectConnection)
                    && beforeSleep->isHidden() && !beforeSleep->m_nativeActive,
                    "sleep hides editing overlay and deactivates native input");
            state.usb = true;
            require(QMetaObject::invokeMethod(&life, "tryRestore", Qt::DirectConnection)
                    && beforeSleep->isHidden(), "USB blocks editor wake restoration");
            state.usb = false;
            require(QMetaObject::invokeMethod(&life, "tryRestore", Qt::DirectConnection)
                    && g_editor == beforeSleep && beforeSleep->isVisible() && beforeSleep->m_editMode
                    && beforeSleep->m_dirty && beforeSleep->m_rawText == draft,
                    "resume restores the same editor and its unsaved draft");
        }

        g_editor->requestClose();
        require(g_editor->m_confirm->isVisible()
                && g_editor->m_confirmNo->text() == QString::fromUtf8("Отмена")
                && g_editor->m_confirmYes->text() == QString::fromUtf8("Закрыть")
                && g_editor->m_confirmNo->mapTo(g_editor.data(), QPoint()).x()
                   < g_editor->m_confirmYes->mapTo(g_editor.data(), QPoint()).x(),
                "unsaved close shows confirmation with Отмена on left and Закрыть on right");
        g_editor->m_confirmNo->click();
        require(!g_editor->m_confirm->isVisible() && g_editor->isVisible() && g_editor->m_dirty,
                "left Отмена button keeps editor open with unsaved edits intact");
        g_editor->requestClose();
        g_editor->m_confirmYes->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(g_editor.isNull(), "right Закрыть button discards unsaved changes and closes editor");

        // 3. Protected .adds log opens in read-only mode when ALLOW_ADDS is false.
        const QString addsLog = root + "/.adds/kobrowse/logs/sample.log";
        QFile logFixture(addsLog);
        require(logFixture.open(QIODevice::WriteOnly | QIODevice::Truncate), "create .adds log fixture");
        logFixture.write("log line 1\nlog line 2\n");
        logFixture.close();
        browser->openFile(addsLog);
        QApplication::processEvents();
        require(!g_editor.isNull() && g_editor->m_readOnly
                && !g_editor->m_editBtn->isVisible() && !g_editor->m_saveBtn->isVisible()
                && !g_editor->saveDocument(),
                "protected .adds log opens strictly read-only when allow_adds_edit is off");
        g_editor->requestClose();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // 3b. Line-number gutter (logical lines across soft wraps + 1px grey divider + compact gap)
        // and unclipped whole-line pagination at top and bottom of viewport.
        const QString pagedLog = workDir + "/wrapped-paged.log";
        QFile pagedFixture(pagedLog);
        require(pagedFixture.open(QIODevice::WriteOnly | QIODevice::Truncate), "create wrapped-paged log fixture");
        QByteArray pagedBytes;
        pagedBytes += QString::fromUtf8(
            "Первая очень длинная логическая строка лога для проверки мягкого переноса слов без повторной нумерации продолжений в колонке слева ").repeated(3).toUtf8() + "\n";
        pagedBytes += "\n"; // empty line 2
        for (int ln = 3; ln <= 55; ++ln) {
            pagedBytes += QString::fromUtf8("Строка журнала номер %1 с данными проверки целых строк на странице\n").arg(ln).toUtf8();
        }
        pagedFixture.write(pagedBytes);
        pagedFixture.close();
        browser->load();
        browser->openFile(pagedLog);
        QApplication::processEvents();
        require(!g_editor.isNull() && g_editor->isVisible()
                && g_editor->m_editor->lineNumbersVisible()
                && g_editor->m_editor->gutterWidget()->isVisible(),
                "plain .log opens with visible line-number gutter");
        {
            CodeTextEdit *ce = g_editor->m_editor;
            ce->rebuildPagination(false);
            const QVector<CodeTextEdit::VisualLineSpan> spans = ce->collectVisualLines();
            require(spans.size() > 56 && spans.at(0).blockNum == 1 && spans.at(1).blockNum == 0,
                    "first wrapped paragraph assigns line number 1 only to first visual line and 0 to wrapped continuations");
            bool sawEmptyLine2 = false, sawLine3 = false;
            for (const CodeTextEdit::VisualLineSpan &sp : spans) {
                if (sp.blockNum == 2) sawEmptyLine2 = true;
                if (sp.blockNum == 3) sawLine3 = true;
            }
            require(sawEmptyLine2 && sawLine3, "empty newline block and subsequent line receive sequential logical numbers");

            QWidget *gutter = ce->gutterWidget();
            const int textGap = ce->viewport()->geometry().left() - gutter->geometry().right() - 1;
            require(gutter->width() > 20 && textGap >= 3 && textGap <= 16,
                    "gutter leaves a compact gap before document text");
            QImage gutterImg(gutter->size(), QImage::Format_ARGB32);
            gutterImg.fill(Qt::white);
            gutter->render(&gutterImg);
            const QColor sepColor = QColor::fromRgba(gutterImg.pixel(gutter->width() - 1, gutter->height() / 2));
            require(sepColor.red() == 150 && sepColor.green() == 150 && sepColor.blue() == 150,
                    "gutter draws thin grey (150,150,150) vertical separator on its right edge");

            require(ce->pageCount() >= 2, "multi-line fixture spans multiple whole-line pages");
            for (int pg = 0; pg < ce->pageCount(); ++pg) {
                ce->goToPage(pg);
                QApplication::processEvents();
                require(ce->currentPageIndex() == pg, "page jump reaches even the short final page without frame padding");
                const int vpW = ce->viewport()->width();
                const int vpH = ce->viewport()->height();
                const int scrollY = ce->verticalScrollBar()->value();
                const QVector<CodeTextEdit::VisualLineSpan> pageSpans = ce->collectVisualLines();
                int firstIdx = -1, lastIdx = -1;
                ce->computeVisibleLineWindow(pageSpans, scrollY, vpH, firstIdx, lastIdx);
                require(firstIdx >= 0 && lastIdx >= firstIdx
                        && pageSpans.at(firstIdx).top >= scrollY - 1
                        && pageSpans.at(lastIdx).bottom <= scrollY + vpH + 1,
                        "every page aligns cleanly to whole visual lines without top or bottom overhang");
                const int clipBottom = qMin(vpH, pageSpans.at(lastIdx).bottom - scrollY);
                if (clipBottom < vpH) {
                    QImage edImg(ce->size(), QImage::Format_ARGB32);
                    edImg.fill(Qt::white);
                    ce->render(&edImg);
                    const QPoint vpOrigin = ce->viewport()->mapTo(ce, QPoint(0, 0));
                    for (int y = clipBottom + 1; y < vpH; ++y) {
                        for (int x = 4; x < vpW - 4; x += 12) {
                            const QColor px = QColor::fromRgba(edImg.pixel(vpOrigin.x() + x, vpOrigin.y() + y));
                            require(px.red() == 255 && px.green() == 255 && px.blue() == 255,
                                    "bottom margin below last complete line contains zero clipped glyph pixels");
                        }
                    }
                }
            }
        }
        {
            CodeTextEdit *ce = g_editor->m_editor;
            const QPoint counter = g_editor->m_pageLabel->mapToGlobal(g_editor->m_pageLabel->rect().center());
            dispatchTouch(g_editor->m_pageLabel, QEvent::TouchBegin, counter);
            dispatchTouch(g_editor->m_pageLabel, QEvent::TouchEnd, counter);
            require(g_editor->m_pageJumpOpen && g_editor->m_confirm->isVisible(), "editor counter opens compact numeric card on tap");
            const QString pageCaption = g_editor->m_confirmText->text();
            const QSize pagePromptSize = g_editor->m_confirmText->sizeHint();
            require(pageCaption.endsWith(QLatin1Char(':')), "page prompt contains only the caption");
            require(g_editor->m_confirmNo->width() >= g_editor->m_confirmNo->sizeHint().width()
                    && g_editor->m_confirmYes->width() >= g_editor->m_confirmYes->sizeHint().width(),
                    "compact keypad can fit both translated button captions");
            QPushButton *two = nullptr, *erase = nullptr;
            for (QPushButton *key : g_editor->m_pagePad->findChildren<QPushButton *>()) {
                if (key->text() == QString::fromLatin1("2")) two = key;
                if (key->text() == QString::fromUtf8("⌫")) erase = key;
            }
            require(two && erase, "fixture has digit and erase keys");
            require(g_editor->m_confirmYes->isEnabled(), "empty page field leaves Go enabled and reserves digit space");
            const int digits = QString::number(ce->pageCount()).size();
            for (int i = 0; i <= digits; ++i) two->click();
            require(g_editor->m_confirmText->text() == pageCaption && g_editor->m_confirmText->sizeHint() == pagePromptSize,
                    "page input does not change caption or layout width");
            require(g_editor->m_pageInput.size() == digits, "input is capped by the page counter digit count");
            for (int i = 1; i < digits; ++i) erase->click();
            g_editor->m_confirmYes->click();
            require(ce->currentPageIndex() == 1 && !g_editor->m_confirm->isVisible(), "editor jumps to requested page");
            const int anchor = ce->cursorForPosition(QPoint(0, qRound(ce->document()->documentMargin()) + 2)).position();
            require(anchor > 0, "page two starts after the beginning of the source");
            QTextCursor firstLine(ce->document());
            firstLine.setPosition(anchor);
            const int viewTop = ce->cursorRect(firstLine).top();
            const int layoutPasses = ce->layoutPasses();
            g_editor->setEditMode(true);
            QApplication::processEvents();
            require(ce->textCursor().position() == anchor && ce->cursorRect().intersects(ce->viewport()->rect()),
                    "edit mode anchors the visible source page instead of resetting to the start");
            require(qAbs(ce->cursorRect().top() - viewTop) <= 1,
                    "the first visible line shares its vertical inset in both modes");
            const auto editLines = ce->collectVisualLines();
            require(editLines.size() > 5, "scrolled edit fixture has multiple lines");
            const int inset = qRound(ce->document()->documentMargin());
            ce->verticalScrollBar()->setValue(editLines.at(5).top);
            require(ce->verticalScrollBar()->value() == editLines.at(5).top - inset,
                    "snapping to a scrolled line preserves the editor top inset");
            QTextCursor atEnd(ce->document());
            atEnd.movePosition(QTextCursor::End);
            const int position = atEnd.position();
            ce->setTextCursor(atEnd);
            g_editor->setEditMode(false);
            QApplication::processEvents();
            require(ce->layoutPasses() == layoutPasses, "unchanged source reuses the viewer layout across edit mode");
            QTextCursor viewPosition(ce->document());
            viewPosition.setPosition(position);
            const int y = ce->cursorRect(viewPosition).top();
            require(ce->currentPageIndex() > 0
                    && y >= -1 && y < ce->viewport()->height(),
                    QString("returning from edit: page %1/%2, cursor y %3, height %4")
                        .arg(ce->currentPageIndex() + 1).arg(ce->pageCount()).arg(y)
                        .arg(ce->viewport()->height()).toUtf8().constData());
        }

        g_editor->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // 4. Files over 512 KiB open without confirmation.
        const QString bigLog = workDir + "/big.log";
        QFile bigFile(bigLog);
        require(bigFile.open(QIODevice::WriteOnly | QIODevice::Truncate), "create big log");
        bigFile.write(QByteArray(520 * 1024, 'x'));
        bigFile.close();
        browser->openFile(bigLog);
        require(browser->m_workOverlay->isVisible() && browser->m_workCancel->isEnabled() && !g_editor,
                "large text shows a cancellable opening card before preparing the editor");
        QApplication::processEvents();
        require(browser->m_pendingTextEditor && browser->m_pendingTextEditor->m_editor->layoutPasses() == 0
                && browser->m_pendingTextEditor->m_editor->document()->isEmpty(),
                "large open yields before finishing the first pagination pass");
        browser->m_workCancel->click();
        for (int i = 0; i < 4; ++i) QApplication::processEvents();
        require(!browser->m_workOverlay->isVisible() && !g_editor,
                "cancel returns to the browser without opening the editor");
        browser->openFile(bigLog);
        for (int i = 0; i < 500 && browser->m_busy; ++i) QApplication::processEvents();
        require(!browser->m_workOverlay->isVisible() && !browser->m_confirm->isVisible() && g_editor && g_editor->isVisible(),
                "opening a 520 KiB file starts the viewer without a size prompt");
        g_editor->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // 5. .json and .ini open directly on tap; extensionless files offer «Открыть как текст» in context menu.
        const QString subDir = workDir + "/nested";
        require(QDir().mkpath(subDir), "create nested search subdir");
        const QString jsonPath = subDir + "/searchable-config.json";
        QFile jsonFixture(jsonPath);
        require(jsonFixture.open(QIODevice::WriteOnly | QIODevice::Truncate), "create json fixture");
        jsonFixture.write("{\"ok\":true}\n");
        jsonFixture.close();
        const QString iniPath = subDir + "/searchable-reader.ini";
        QFile iniFixture(iniPath);
        require(iniFixture.open(QIODevice::WriteOnly | QIODevice::Truncate), "create ini fixture");
        iniFixture.write("[Reading]\nfontSize=24\n");
        iniFixture.close();
        browser->openFile(jsonPath);
        QApplication::processEvents();
        require(!g_editor.isNull() && g_editor->isVisible() && !g_editor->m_readOnly && bookOpenerCalls == 0,
                "tapping .json opens TextEditorWindow directly");
        g_editor->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        browser->openFile(iniPath);
        QApplication::processEvents();
        require(!g_editor.isNull() && g_editor->isVisible() && !g_editor->m_readOnly && bookOpenerCalls == 0,
                "tapping .ini opens TextEditorWindow directly");
        g_editor->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        const QString noExtPath = workDir + "/LICENSE";
        QFile noExtFixture(noExtPath);
        require(noExtFixture.open(QIODevice::WriteOnly | QIODevice::Truncate), "create extensionless fixture");
        noExtFixture.write("MIT License\nLine 2\n");
        noExtFixture.close();
        browser->m_path = workDir;
        browser->load();
        browser->openFile(noExtPath);
        require(browser->isVisible() && !browser->m_confirm->isVisible(),
                "opening an extensionless file never prompts for a library rescan");
        browser->m_selection.add(noExtPath);

        browser->m_menuRequested = true;
        browser->updateActions();
        require(browser->m_actions->isVisible()
                && browser->m_actions->topLevelItem(0)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActOpenAsText
                && browser->m_actions->topLevelItem(0)->text(0) == QString::fromUtf8("Открыть как текст")
                && !(browser->m_actions->topLevelItem(1)->flags() & Qt::ItemIsEnabled),
                "extensionless file offers Открыть как текст at the top of context menu with separator");
        browser->runMenuAction(BrowserMenu::ActOpenAsText);
        QApplication::processEvents();
        require(!g_editor.isNull() && g_editor->isVisible() && !g_editor->m_readOnly
                && g_editor->m_editor->toPlainText().contains("MIT License"),
                "Открыть как текст opens extensionless file in TextEditorWindow");
        g_editor->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // Protected .adds extensionless file (e.g. NickelMenu config) also offers read-only Открыть как текст.
        const QString nmDir = root + "/.adds/nm";
        require(QDir().mkpath(nmDir), "create .adds/nm fixture dir");
        const QString nmCfg = nmDir + "/kobrowse";
        QFile nmFile(nmCfg);
        require(nmFile.open(QIODevice::WriteOnly | QIODevice::Truncate), "create .adds/nm/kobrowse fixture");
        nmFile.write("menu_item :main :Kobrowse :nickel_misc :home\n");
        nmFile.close();
        browser->m_path = nmDir;
        browser->load();
        QTreeWidgetItem *nmItem = nullptr;
        for (int i = 0; i < browser->m_list->topLevelItemCount(); ++i) {
            if (browser->m_list->topLevelItem(i)->data(0, ROLE_PATH).toString() == nmCfg) {
                nmItem = browser->m_list->topLevelItem(i);
                break;
            }
        }
        require(nmItem != nullptr, "protected extensionless file listed in .adds/nm");
        browser->m_menuRequested = true;
        browser->toggleMark(nmItem);
        require(browser->m_actions->isVisible()
                && browser->m_actions->topLevelItemCount() == 3
                && browser->m_actions->topLevelItem(0)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActOpenAsText,
                "long-press on protected .adds extensionless file offers read-only Открыть как текст");
        browser->runMenuAction(BrowserMenu::ActOpenAsText);
        QApplication::processEvents();
        require(!g_editor.isNull() && g_editor->isVisible() && g_editor->m_readOnly,
                "protected .adds extensionless file opens strictly read-only in TextEditorWindow");
        g_editor->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // Files with extensions do not show Открыть как текст.
        const QString epubInDir = workDir + "/searchable-book.epub";
        QFile epubFixture(epubInDir);
        require(epubFixture.open(QIODevice::WriteOnly), "create searchable epub");
        epubFixture.close();
        const QString imgInSub = subDir + "/searchable-cover.png";
        {
            QImage alphaImg(120, 80, QImage::Format_ARGB32);
            alphaImg.fill(QColor(30, 60, 90, 128));
            require(alphaImg.save(imgInSub, "PNG"), "create valid searchable png with alpha");
        }
        const QString binInSub = subDir + "/searchable-archive.bin";
        {
            QFile binFixture(binInSub);
            require(binFixture.open(QIODevice::WriteOnly), "create searchable bin");
            binFixture.write("binary-payload");
            binFixture.close();
        }

        // Built-in fullscreen ImageViewerWindow: opens fullscreen by default (top bar hidden),
        // tapping toggles Search-styled top bar with filename + close X, and tapping X closes.
        {
            const QString nextImage = subDir + "/zzz-neighbor.png";
            QFile brokenImage(subDir + "/z-broken.png");
            require(brokenImage.open(QIODevice::WriteOnly), "create unreadable image between valid images");
            brokenImage.write("not an image"); brokenImage.close();
            require(QFile::copy(imgInSub, nextImage), "create neighboring image for swipe navigation");
            QStringList pageFillers;
            for (int i = 0; i < 24; ++i) {
                QFile filler(subDir + "/t-page-filler-" + QString::number(i));
                require(filler.open(QIODevice::WriteOnly), "create page spacer for viewer return");
                pageFillers << filler.fileName();
            }
            browser->m_path = subDir;
            browser->load();
            browser->openFile(imgInSub);
            QApplication::processEvents();
            require(!g_imageViewer.isNull() && g_imageViewer->isVisible()
                    && g_imageViewer->geometry() == host.rect()
                    && !g_imageViewer->isTopBarVisible()
                    && g_imageViewer->m_titleLabel != nullptr
                    && g_imageViewer->m_titleLabel->font().family() == QString::fromUtf8("Georgia")
                    && g_imageViewer->m_counterLabel->text().startsWith(QString::fromUtf8("1 / 3"))
                    && g_imageViewer->m_counterLabel->font().family() == KobrowseFonts::avenirFont().family()
                    && g_imageViewer->m_counterLabel->font().pixelSize() == g_imageViewer->m_titleLabel->font().pixelSize() - ptToPx(1)
                    && g_imageViewer->m_fileName == QString::fromUtf8("searchable-cover.png")
                    && g_imageViewer->m_closeBtn != nullptr
                    && g_imageViewer->m_closeBtn->objectName() == QString::fromUtf8("closeImageViewer")
                    && !g_imageViewer->m_image.hasAlphaChannel()
                    && bookOpenerCalls == 0,
                    "ImageViewerWindow opens fullscreen with top bar hidden by default, Georgia title, close X, and white-composited alpha");

            const QPoint centerGlobal = g_imageViewer->mapToGlobal(g_imageViewer->rect().center());
            const QPoint chromeGlobal = g_imageViewer->mapToGlobal(QPoint(g_imageViewer->width()/2, g_imageViewer->height()/5));
            const auto tapViewer = [&](const QPoint &pos) {
                dispatchTouch(g_imageViewer.data(), QEvent::TouchBegin, pos);
                dispatchTouch(g_imageViewer.data(), QEvent::TouchEnd, pos);
                QApplication::processEvents();
            };
            tapViewer(centerGlobal);
            require(g_imageViewer->isTopBarVisible(), "center tap reveals menu");
            const auto baselineY = [](PlainLabel *label) {
                return label->mapToGlobal(QPoint(0, label->textBaseline())).y();
            };
            require(baselineY(g_imageViewer->m_counterLabel) == baselineY(g_imageViewer->m_titleLabel),
                    "Avenir counter and filename share a baseline in the visible top bar");
            tapViewer(centerGlobal);
            require(!g_imageViewer->isTopBarVisible() && qFuzzyCompare(g_imageViewer->m_zoom, 1.0), "second center tap hides menu without zooming");
            tapViewer(chromeGlobal);
            require(g_imageViewer->isTopBarVisible() && g_imageViewer->m_topBar->geometry().top() == 0,
                    "upper-quarter tap reveals menu");

            const auto swipeImage = [&](int dx, bool emptyRelease = false) {
                const QPoint end = centerGlobal + QPoint(dx, 0);
                dispatchTouch(g_imageViewer.data(), QEvent::TouchBegin, centerGlobal);
                dispatchTouch(g_imageViewer.data(), QEvent::TouchUpdate, end);
                if (emptyRelease) {
                    QTouchEvent release(QEvent::TouchEnd, nullptr, Qt::NoModifier, Qt::TouchPointReleased);
                    g_imageViewer->handleTouch(&release);
                } else dispatchTouch(g_imageViewer.data(), QEvent::TouchEnd, end);
            };
            swipeImage(-(SWIPE_PX + 10), true);
            require(g_imageViewer->m_path == nextImage && g_imageViewer->isTopBarVisible()
                    && g_imageViewer->m_counterLabel->text().startsWith(QString::fromUtf8("3 / 3")),
                    "left swipe loads neighbor and updates counter without toggling the top bar");
            swipeImage(-(SWIPE_PX + 10));
            require(g_imageViewer->m_path == nextImage, "last image does not wrap");
            swipeImage(SWIPE_PX + 10);
            require(g_imageViewer->m_path == imgInSub, "right swipe returns to the original image");

            // Tapping inside top bar outside the close X keeps the bar open (prevents accidental hide when aiming for X).
            const QPoint barTitleGlobal = g_imageViewer->m_topBar->mapToGlobal(QPoint(24, g_imageViewer->m_topBar->height() / 2));
            dispatchTouch(g_imageViewer->m_topBar, QEvent::TouchBegin, barTitleGlobal);
            require(g_imageViewer->m_touchActive, "TouchBegin on top bar reaches ImageViewerWindow::handleTouch");
            dispatchTouch(g_imageViewer->m_topBar, QEvent::TouchEnd, barTitleGlobal);
            QApplication::processEvents();
            require(!g_imageViewer->m_touchActive && g_imageViewer->isTopBarVisible(),
                    "tapping top bar title area keeps top bar visible");

            // Tapping image below top bar hides top bar back to pure fullscreen.
            tapViewer(chromeGlobal);
            require(!g_imageViewer->isTopBarVisible(), "upper-quarter tap hides menu");
            tapViewer(chromeGlobal);
            require(g_imageViewer->isTopBarVisible(), "top bar revealed before tapping close X");
            swipeImage(-(SWIPE_PX + 10), true);
            require(g_imageViewer->m_path == nextImage, "close viewer on the neighboring image");
            const QPoint closeGlobal = g_imageViewer->m_closeBtn->mapToGlobal(g_imageViewer->m_closeBtn->rect().center());
            dispatchTouch(g_imageViewer->m_closeBtn, QEvent::TouchBegin, closeGlobal);
            dispatchTouch(g_imageViewer->m_closeBtn, QEvent::TouchEnd, closeGlobal);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QApplication::processEvents();
            bool neighborVisible = false;
            for (int i = browser->m_pages.beginRow(); i < browser->m_pages.endRow(); ++i)
                neighborVisible |= browser->m_list->topLevelItem(i)->data(0, ROLE_PATH).toString() == nextImage;
            require(browser->m_pages.index() > 0 && neighborVisible,
                    "viewer return reveals the last image on its own browser page");
            for (const auto &filler : pageFillers) require(QFile::remove(filler), "remove page spacer");
            QFile::remove(brokenImage.fileName());
            require(g_imageViewer.isNull() && browser->isVisible(),
                    "tapping close X closes ImageViewerWindow and returns to KobrowseWindow");
            require(QFile::remove(nextImage), "remove temporary neighboring image");
            browser->openFile(imgInSub);
            QApplication::processEvents();
            require(!g_imageViewer.isNull(), "reopen viewer for gestures");
            QTouchDevice twistDevice; twistDevice.setType(QTouchDevice::TouchScreen);
            const auto twist = [&](QEvent::Type type, Qt::TouchPointState state, const QPoint &offset) {
                QTouchEvent::TouchPoint a(0), b(1);
                a.setState(state); b.setState(state);
                a.setScreenPos(centerGlobal - offset); b.setScreenPos(centerGlobal + offset);
                QTouchEvent event(type, &twistDevice, Qt::NoModifier, state, QList<QTouchEvent::TouchPoint>() << a << b);
                g_imageViewer->handleTouch(&event);
            };
            g_imageViewer->setTopBarVisible(true);
            g_imageViewer->m_rotateRight->click();
            require(g_imageViewer->m_rotation == 90, "clockwise button rotates 90 degrees");
            g_imageViewer->m_rotateLeft->click();
            require(g_imageViewer->m_rotation == 0, "counterclockwise button reverses rotation");
            twist(QEvent::TouchBegin, Qt::TouchPointPressed, QPoint(40, 0));
            twist(QEvent::TouchUpdate, Qt::TouchPointMoved, QPoint(0, 40));
            twist(QEvent::TouchEnd, Qt::TouchPointReleased, QPoint(0, 40));
            require(g_imageViewer->m_rotation == 0 && !g_imageViewer->isZoomed(),
                    "rotating two fingers at a constant distance does not rotate or zoom the image");
            twist(QEvent::TouchBegin, Qt::TouchPointPressed, QPoint(40, 0));
            twist(QEvent::TouchUpdate, Qt::TouchPointMoved, QPoint(100, 0));
            twist(QEvent::TouchEnd, Qt::TouchPointReleased, QPoint(100, 0));
            require(qFuzzyCompare(g_imageViewer->m_zoom, 2.5) && g_imageViewer->isTopBarVisible(),
                    "pinch out zooms in and shows title");
            tapViewer(chromeGlobal);
            require(g_imageViewer->isTopBarVisible(), "upper-quarter tap cannot hide title while zoomed");
            dispatchTouch(g_imageViewer.data(), QEvent::TouchBegin, centerGlobal);
            dispatchTouch(g_imageViewer.data(), QEvent::TouchUpdate, centerGlobal + QPoint(90, 90));
            dispatchTouch(g_imageViewer.data(), QEvent::TouchEnd, centerGlobal + QPoint(90, 90));
            require(g_imageViewer && !g_imageViewer->m_pan.isNull(), "drag pans zoomed image");
            twist(QEvent::TouchBegin, Qt::TouchPointPressed, QPoint(100, 0));
            twist(QEvent::TouchUpdate, Qt::TouchPointMoved, QPoint(40, 0));
            twist(QEvent::TouchEnd, Qt::TouchPointReleased, QPoint(40, 0));
            require(qFuzzyCompare(g_imageViewer->m_zoom, 1.0) && g_imageViewer->m_pan.isNull(), "pinch in restores fit");
            require(g_imageViewer->isTopBarVisible(), "returning to fit leaves title visible until tapped");
            const auto tapZoomButton = [&]() {
                auto *button = g_imageViewer->m_zoomBtn;
                const QPoint pos = button->mapToGlobal(button->rect().center());
                dispatchTouch(button, QEvent::TouchBegin, pos);
                dispatchTouch(button, QEvent::TouchEnd, pos);
            };
            tapZoomButton();
            require(g_imageViewer->m_actualSize && g_imageViewer->imageDisplaySize() == QSizeF(g_imageViewer->m_image.size()),
                    "zoom button shows image at actual pixel size");
            tapZoomButton();
            require(!g_imageViewer->isZoomed() && g_imageViewer->isTopBarVisible(), "zoom button restores fit and keeps title");
            tapViewer(chromeGlobal);
            require(!g_imageViewer->isTopBarVisible(), "upper-quarter tap hides title after fit is restored");
            {
                QPointer<ImageViewerWindow> beforeSleep = g_imageViewer;
                SleepViewState state(true);
                SleepLifecycle life([&state]() { return state; });
                life.attach(beforeSleep.data(), 0);
                dispatchTouch(beforeSleep.data(), QEvent::TouchBegin, centerGlobal);
                require(beforeSleep->m_touchActive, "image touch begins before sleep");
                require(QMetaObject::invokeMethod(&life, "aboutToSleep", Qt::DirectConnection)
                        && beforeSleep->isHidden() && !beforeSleep->m_touchActive,
                        "sleep hides image and cancels the active gesture");
                state.usb = true;
                require(QMetaObject::invokeMethod(&life, "tryRestore", Qt::DirectConnection)
                        && beforeSleep->isHidden(), "USB blocks image wake restoration");
                state.usb = false;
                require(QMetaObject::invokeMethod(&life, "tryRestore", Qt::DirectConnection)
                        && beforeSleep->isVisible() && g_imageViewer == beforeSleep,
                        "wake restores the same image window");
            }
            dispatchTouch(g_imageViewer.data(), QEvent::TouchBegin, centerGlobal);
            dispatchTouch(g_imageViewer.data(), QEvent::TouchUpdate, centerGlobal - QPoint(0, 150));
            dispatchTouch(g_imageViewer.data(), QEvent::TouchEnd, centerGlobal - QPoint(0, 150));
            require(g_imageViewer.isNull(), "upward swipe closes viewer");
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        }
        browser->m_path = workDir;
        browser->load();
        browser->m_selection.clear();
        browser->m_selection.add(epubInDir);
        browser->m_menuRequested = true;
        browser->updateActions();
        require(browser->m_actions->topLevelItem(0)->data(0, Qt::UserRole).toInt() != BrowserMenu::ActOpenAsText,
                "files with extensions do not offer Открыть как текст");
        browser->clearSelection();

        require(isTextFileName("app.CONF") && !isBookFileName("app.CONF"), ".conf belongs to editor, not books");
        require(isImageFileName("cover.WebP") && !isViewerImageFileName("cover.WebP"),
                "WebP remains classified as image but is not a viewer format");

        // 6. SearchWindow: header/scope UI, all-files vs books-only filtering, hidden respect, and non-book handoff.
        require(!SearchWindow::isBook(createdTxt) && !SearchWindow::isBook(mdPath)
                && !SearchWindow::isBook(bigLog) && !SearchWindow::isBook(jsonPath)
                && !SearchWindow::isBook(iniPath) && SearchWindow::isBook(epubInDir),
                "SearchWindow::isBook excludes .txt, .md, .log, .json, and .ini");

        const QString hiddenSearchFile = root + "/.adds/kobrowse/searchable-hidden.log";
        QFile hiddenFixture(hiddenSearchFile);
        require(hiddenFixture.open(QIODevice::WriteOnly | QIODevice::Truncate), "create hidden search fixture");
        hiddenFixture.write("hidden\n");
        hiddenFixture.close();

        const bool savedShowHidden = SHOW_HIDDEN;
        SHOW_HIDDEN = true;
        SearchWindow *search = new SearchWindow(&host, searchHost());
        g_search = search;
        search->resize(768, 1024);
        search->show();
        QApplication::processEvents();
        const QString initialHint = search->m_hintLabel->text();
        require(search->m_deviceStatus != nullptr && search->m_deviceStatus->isVisible()
                && !search->m_msg->isVisible()
                && search->m_title->text() == QString::fromUtf8("Поиск")
                && search->m_closeBtn != nullptr && search->m_closeBtn->objectName() == "closeSearch"
                && search->m_backspaceBtn != nullptr && search->m_backspaceBtn->property("role").toString() == "ClearInput"
                && search->m_filterBtn != nullptr && search->m_filterBtn->property("role").toString() == "Filter"
                && search->m_scope == SearchScope::All && search->m_scopeChoices->isVisible()
                && search->m_scopeLabel->text() == QString::fromUtf8("ОБЛАСТЬ ПОИСКА: ВСЕ ФАЙЛЫ")
                && !initialHint.isEmpty()
                && search->m_hintLabel->styleSheet().contains("#505050"),
                "SearchWindow starts with DeviceStatusBar, hidden bottom m_msg, dark-grey static hint, and all-files scope");

        // Force fallback keyboard visible, then verify search auto-hides keyboard and tapping field reopens it.
        search->finishInputProbe();
        QApplication::processEvents();
        require(search->m_kbBox->isVisible() && search->isSearchKeyboardVisible(),
                "fallback keyboard visible before running search");

        search->m_field->setText(QString::fromUtf8("searchable"));
        search->doSearch();
        QApplication::processEvents();
        require(search->m_paths.contains(epubInDir) && search->m_paths.contains(jsonPath)
                && search->m_paths.contains(iniPath) && search->m_paths.contains(imgInSub)
                && search->m_paths.contains(hiddenSearchFile)
                && !search->m_hintBox->isVisible()
                && !search->m_msg->isVisible()
                && search->m_deviceStatus->statusText() == QString::fromUtf8("Найдено: %1").arg(search->m_paths.size())
                && !search->m_kbBox->isVisible() && !search->isSearchKeyboardVisible(),
                "all-files search reports Найдено: N in top DeviceStatusBar, hides bottom m_msg, and auto-hides keyboard");

        // Verify search result rows draw grey (150,150,150) horizontal divider matching KobrowseWindow.
        {
            require(search->m_list->topLevelItemCount() >= 2, "at least two search rows to verify divider");
            QStyleOptionViewItem opt;
            opt.rect = QRect(0, 0, 400, 90);
            QImage rowImg(400, 90, QImage::Format_RGB32);
            rowImg.fill(Qt::white);
            QPainter rowPainter(&rowImg);
            search->m_list->itemDelegate()->paint(&rowPainter, opt, search->m_list->model()->index(0, 0));
            rowPainter.end();
            require(QColor(rowImg.pixel(200, 89)) == QColor(150, 150, 150)
                    && QColor(rowImg.pixel(200, 88)) == QColor(Qt::white),
                    "search result rows draw 1px grey (150,150,150) bottom divider instead of black");
        }

        // Tapping query field reopens dismissed keyboard.
        const QPoint fieldTap = search->m_field->mapTo(search, search->m_field->rect().center());
        touchSearch(*search, QEvent::TouchBegin, fieldTap);
        touchSearch(*search, QEvent::TouchEnd, fieldTap);
        if (search->m_inputPending) search->finishInputProbe();
        QApplication::processEvents();
        require(search->m_kbBox->isVisible() && search->isSearchKeyboardVisible(),
                "tapping search input field reopens dismissed keyboard");

        SHOW_HIDDEN = false;
        search->updateScopeUi();
        require(search->m_hintLabel->text() == initialHint,
                "search hint remains static when SHOW_HIDDEN changes");
        search->doSearch();
        require(search->m_paths.contains(epubInDir) && search->m_paths.contains(jsonPath)
                && !search->m_paths.contains(hiddenSearchFile)
                && !search->m_kbBox->isVisible(),
                "all-files search with SHOW_HIDDEN=false omits hidden paths and auto-hides keyboard again");

        search->m_backspaceBtn->click();
        require(search->m_scopeChoices->isVisible() && search->m_paths.isEmpty() && search->m_field->text().isEmpty()
                && search->m_kbBox->isVisible() && search->findChild<QLabel *>("searchHintGlyph"),
                "clear opens filters and the built-in keyboard, and clears stale results");
        search->m_field->setText(QStringLiteral("searchable"));
        search->doSearch();
        const int scopeHeight = search->m_scopeBar->height();
        require(search->m_scopeLabel->isVisible(), "results show the scope label");
        search->m_filterBtn->click();
        require(search->m_scopeBar->height() == scopeHeight && search->m_scopeChoices->isVisible() && search->m_scope == SearchScope::All,
                "filter button displays choices without changing scope");
        search->m_scopeButtons.at(int(SearchScope::Books))->click();
        require(search->m_scope == SearchScope::Books
                && search->m_filterBtn->property("locked").toBool()
                && search->m_scopeLabel->text() == QString::fromUtf8("ОБЛАСТЬ ПОИСКА: ТОЛЬКО КНИГИ")
                && search->m_hintLabel->text() == initialHint
                && search->m_deviceStatus->statusText() == QString::fromUtf8("Найдено: 1")
                && search->m_paths.size() == 1 && search->m_paths.at(0) == epubInDir,
                "toggling book mode keeps hint static, updates header count, and filters results to books only");

        // All-files reveals supported files without launching them; a typed scope still opens its viewer.
        search->m_filterBtn->click();
        search->m_scopeButtons.at(int(SearchScope::Images))->click();
        require(search->m_scope == SearchScope::Images && !search->m_paths.contains(jsonPath)
                && search->m_paths.contains(imgInSub) && !search->m_paths.contains(epubInDir),
                "image filter keeps images and excludes books and text");
        search->m_filterBtn->click();
        search->m_scopeButtons.at(int(SearchScope::All))->click();
        require(search->m_scope == SearchScope::All && search->m_paths.contains(jsonPath)
                && search->m_paths.contains(imgInSub) && search->m_paths.contains(binInSub),
                "toggling book mode off restores all-files search results");
        const int jsonIdx = search->m_paths.indexOf(jsonPath);
        require(jsonIdx >= 0, "json result present in all-files search");
        search->openResult(search->m_list->topLevelItem(jsonIdx));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QApplication::processEvents();
        require(g_search == nullptr && browser->isVisible() && browser->m_path == subDir
                && g_editor.isNull() && browser->m_lastMarked == jsonPath && bookOpenerCalls == 0,
                "all-files .json result reveals the marked file without opening the editor");

        browser->m_path = root;
        browser->load();
        search = new SearchWindow(&host, searchHost());
        g_search = search;
        search->resize(768, 1024);
        search->show();
        search->m_scope = SearchScope::Images;
        search->m_field->setText(QString::fromUtf8("searchable-cover"));
        search->doSearch();
        require(search->m_paths.size() == 1 && search->m_paths.at(0) == imgInSub, "png result found in search");
        search->openResult(search->m_list->topLevelItem(0));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QApplication::processEvents();
        require(g_search == nullptr && browser->isVisible() && browser->m_path == subDir
                && !g_imageViewer.isNull() && g_imageViewer->isVisible()
                && !g_imageViewer->isTopBarVisible()
                && g_editor.isNull() && bookOpenerCalls == 0,
                "opening .png from search closes SearchWindow, navigates browser to parent folder, and opens fullscreen ImageViewerWindow");
        g_imageViewer->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        browser->m_path = root;
        browser->load();
        search = new SearchWindow(&host, searchHost());
        g_search = search;
        search->resize(768, 1024);
        search->show();
        search->m_field->setText(QString::fromUtf8("searchable-archive"));
        search->doSearch();
        require(search->m_paths.size() == 1 && search->m_paths.at(0) == binInSub, "bin result found in search");
        search->openResult(search->m_list->topLevelItem(0));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QApplication::processEvents();
        require(g_search == nullptr && browser->isVisible() && browser->m_path == subDir
                && g_editor.isNull() && g_imageViewer.isNull() && bookOpenerCalls == 0,
                "opening non-image non-text non-book file from search reveals its parent folder in KobrowseWindow");

        // Regression test: pressing "Поиск" on NativeKeyboard in all-files mode hides the
        // keyboard on key-down while the user's finger is still on the bottom-right key;
        // the trailing TouchUpdate/TouchEnd (and any immediate bounce touch in the former
        // keyboard rect) must NOT open the newly exposed result row underneath the key.
        {
            const QString manyDir = subDir + "/many-hits";
            require(QDir().mkpath(manyDir), "many-hits directory created");
            for (int i = 0; i < 24; ++i) {
                QFile hitFile(manyDir + QString::fromLatin1("/allfiles-hit-%1.bin").arg(i, 2, 10, QLatin1Char('0')));
                require(hitFile.open(QIODevice::WriteOnly), "allfiles-hit created");
                hitFile.write("x");
                hitFile.close();
            }
            browser->m_path = root;
            browser->load();
            search = new SearchWindow(&host, searchHost());
            g_search = search;
            search->resize(768, 1024);
            search->show();
            QApplication::processEvents();
            // Simulate NativeKeyboard active at bottom half of screen before "Поиск" press.
            search->m_nativeActive = true;
            search->m_nativeSpace->setFixedHeight(420);
            search->m_nativeSpace->show();
            search->m_field->setText(QString::fromUtf8("allfiles-hit-"));
            QApplication::processEvents();
            // Key-down on NativeKeyboard emits submitted -> submitInput -> doSearch -> dismissSearchKeyboard.
            search->submitInput();
            QApplication::processEvents();
            require(search->m_paths.size() == 24 && !search->isSearchKeyboardVisible(),
                    "all-files search submit hides keyboard and populates full screen of results");
            const QPoint searchKeySpot(700, 940);
            const QPoint vpKeySpot = search->m_list->viewport()->mapFrom(search, searchKeySpot);
            require(search->m_list->viewport()->rect().contains(vpKeySpot)
                    && search->m_list->itemAt(vpKeySpot) != nullptr,
                    "all-files results expand under former bottom-right Search key position");
            // Trailing finger lift (TouchUpdate + TouchEnd without TouchBegin on SearchWindow):
            touchSearch(*search, QEvent::TouchUpdate, searchKeySpot);
            touchSearch(*search, QEvent::TouchEnd, searchKeySpot);
            // Immediate post-dismissal bounce TouchBegin + TouchEnd inside dismissed keyboard area:
            touchSearch(*search, QEvent::TouchBegin, searchKeySpot);
            touchSearch(*search, QEvent::TouchEnd, searchKeySpot);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QApplication::processEvents();
            require(g_search == search && search->isVisible() && browser->m_path == root && g_editor.isNull(),
                    "lifting finger from Search key in all-files mode stays in SearchWindow showing results");
            // Subsequent intentional tap on top result row (outside dismissed keyboard area) opens it normally:
            const QRect firstItemRect = search->m_list->visualItemRect(search->m_list->topLevelItem(0));
            const QPoint firstRowTap = search->m_list->viewport()->mapTo(search, firstItemRect.center());
            touchSearch(*search, QEvent::TouchBegin, firstRowTap);
            touchSearch(*search, QEvent::TouchEnd, firstRowTap);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QApplication::processEvents();
            require(g_search == nullptr && browser->isVisible() && browser->m_path == manyDir,
                    "subsequent intentional tap on an all-files search result opens its location");
        }

        SHOW_HIDDEN = savedShowHidden;
        browser->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        g_win.clear();
        testBookOpener = std::function<bool(const QString &, bool, QString &)>();
        OPEN_BOOKS = savedOpenBooks;
        ALLOW_ADDS = savedAllowAdds;
        removeTreeNoFollow(root, workDir);
        QFile::remove(addsLog);
        QFile::remove(hiddenSearchFile);
        QFile::remove(nmCfg);
    }
    static void testCloseBrowserLibraryRescanPrompt() {
        QWidget host; host.resize(768, 1024); host.show();
        const QString root = QString::fromUtf8(KOBROWSE_ROOT);
        const QString workDir = root + "/close-rescan-suite";
        const QString destDir = workDir + "/dest";
        require(QDir().mkpath(destDir), "close rescan fixture dirs");

        int rescanTriggers = 0;
        testLibraryRescanner = [&rescanTriggers](const std::function<void()> &done, QString &) {
            ++rescanTriggers;
            if (done) done();
            return true;
        };

        // 1. Modifying only text files does NOT prompt on exitKobrowse.
        KobrowseWindow *browser1 = new KobrowseWindow(&host);
        g_win = browser1;
        browser1->m_path = workDir;
        browser1->resize(768, 1024);
        browser1->show();
        QApplication::processEvents();
        const QString txtPath = workDir + "/plain-note.txt";
        QFile txtFile(txtPath);
        require(txtFile.open(QIODevice::WriteOnly), "create plain txt"); txtFile.write("hi"); txtFile.close();
        browser1->m_clipboard.replace(QStringList() << txtPath, false);
        browser1->m_path = destDir;
        browser1->pasteWork();
        require(!browser1->m_booksModified, "copying .txt leaves m_booksModified false");
        QPointer<KobrowseWindow> guard1(browser1);
        browser1->findChild<QPushButton *>("exitKobrowse")->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard1.isNull() && rescanTriggers == 0,
                "closing browser after text-only operations exits immediately without rescan prompt");

        // 2. Book operation sets m_booksModified; left button «Отмена» closes WITHOUT rescanning.
        const QString bookPath = workDir + "/novel.epub";
        QFile bookFile(bookPath);
        require(bookFile.open(QIODevice::WriteOnly), "create novel.epub"); bookFile.write("epub"); bookFile.close();

        KobrowseWindow *browser2 = new KobrowseWindow(&host);
        g_win = browser2;
        browser2->m_path = destDir;
        browser2->resize(768, 1024);
        browser2->show();
        QApplication::processEvents();
        browser2->m_clipboard.replace(QStringList() << bookPath, false);
        browser2->pasteWork();
        require(browser2->m_booksModified, "copying .epub sets m_booksModified true");
        QPointer<KobrowseWindow> guard2(browser2);
        browser2->findChild<QPushButton *>("exitKobrowse")->click();
        require(browser2->isVisible() && browser2->m_confirm->isVisible()
                && browser2->m_confirmNo->text() == QString::fromUtf8("Отмена")
                && browser2->m_confirmYes->text() == QString::fromUtf8("Обновить")
                && browser2->m_confirmNo->mapTo(browser2, QPoint()).x()
                   < browser2->m_confirmYes->mapTo(browser2, QPoint()).x(),
                "closing after book operation shows rescan confirmation with Отмена on left and Обновить on right");
        browser2->m_confirmNo->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard2.isNull() && rescanTriggers == 0,
                "tapping left Отмена closes Kobrowse without starting library rescan");

        // 3. Moving book to trash sets m_booksModified; right button «Обновить» closes AND triggers rescan.
        KobrowseWindow *browser3 = new KobrowseWindow(&host);
        g_win = browser3;
        browser3->m_path = destDir;
        browser3->resize(768, 1024);
        browser3->show();
        QApplication::processEvents();
        browser3->m_selection.add(destDir + "/novel.epub");

        browser3->moveToTrashWork();
        require(browser3->m_booksModified, "moving book to trash sets m_booksModified true");
        QPointer<KobrowseWindow> guard3(browser3);
        browser3->findChild<QPushButton *>("exitKobrowse")->click();
        require(browser3->m_confirm->isVisible(), "close prompt shown after trashing book");
        browser3->m_confirmYes->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard3.isNull() && rescanTriggers == 1,
                "tapping right Обновить closes Kobrowse and triggers library rescan");

        const QString previewFixture = workDir + "/image-lifecycle.png";
        QImage previewImage(120, 80, QImage::Format_RGB32);
        previewImage.fill(Qt::black);
        require(previewImage.save(previewFixture, "PNG"), "create viewer lifecycle image");
        // Real trash preview entry point: adjacent images use the same explicit read-only scope.
        {
            const QString trash = root + "/.kobrowse_trash";
            require(QDir().mkpath(trash), "create trash for image preview fixtures");
            QTemporaryDir previews(trash + "/image-preview-XXXXXX");
            require(previews.isValid(), "create isolated trash image directory");
            const QString first = previews.filePath("a.png"), second = previews.filePath("b.png");
            require(QFile::copy(previewFixture, first) && QFile::copy(previewFixture, second), "create trash images");
            QWidget previewHost; previewHost.resize(768, 1024); previewHost.show();
            KobrowseWindow previewBrowser(&previewHost);
            previewBrowser.m_path = previews.path();
            previewBrowser.show();
            QString error;
            require(!kimage_open(&previewBrowser, root, trash, first, &error),
                    "normal image entry point refuses a trash path");
            previewBrowser.openFile(first);
            require(g_imageViewer && g_imageViewer->m_path == first, "browser opens an image inside trash");
            QPointer<ImageViewerWindow> replaced = g_imageViewer;
            g_imageViewer->stepImage(1);
            require(g_imageViewer->m_path == second, "trash image paging retains the preview scope");
            previewBrowser.openFile(first);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            require(replaced.isNull() && g_imageViewer && g_imageViewer->m_path == first,
                    "deleting a replaced viewer does not clear the new active viewer");
            g_imageViewer->close();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }

        // 4. USB lifecycle close bypasses the prompt immediately even when m_booksModified is true.
        KobrowseWindow *browser4 = new KobrowseWindow(&host);
        g_win = browser4;
        browser4->m_booksModified = true;
        browser4->resize(768, 1024);
        browser4->show();
        QPointer<KobrowseWindow> guard4(browser4);
        browser4->openFile(previewFixture);
        QPointer<ImageViewerWindow> imageAtUsb = g_imageViewer;
        require(imageAtUsb && imageAtUsb->isVisible(), "image is open before USB close");
        closeForLifecycle(true);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard4.isNull() && imageAtUsb.isNull() && g_imageViewer.isNull() && rescanTriggers == 1,
                "USB closeForLifecycle closes browser immediately without blocking on rescan prompt");

        testLibraryRescanner = std::function<bool(const std::function<void()> &, QString &)>();
        if (QFileInfo(root + "/.kobrowse_trash").exists())
            removeTreeNoFollow(root, root + "/.kobrowse_trash");
        removeTreeNoFollow(root, workDir);
    }
    static void testExitCleanup() {
        QWidget host; host.resize(768, 1024); host.show();
        SleepViewState state(true, false, false, false, false);
        SleepLifecycle life([&state]() { return state; });
        int work = 0, cancelled = 0;
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        SearchWindow *search = new SearchWindow(&host, searchHost()); g_search = search;
        search->startRename("test", [](const QString &) { return QString(); }, "Rename", "OK", [&cancelled]() { ++cancelled; });
        search->resize(768, 1024); search->show();
        life.attach(browser, 0); life.attach(search, 1);
        QPointer<KobrowseWindow> browserGuard(browser); QPointer<SearchWindow> searchGuard(search);
        browser->startWork("working", [&work]() { ++work; });
        require(browser->m_workTimer.isActive(), "deferred operation fixture");
        QPushButton *exitButton = browser->findChild<QPushButton *>("exitKobrowse");
        require(exitButton, "exit control exists"); exitButton->click();
        require(!g_win && !g_search && !browser->m_workTimer.isActive() && !browser->m_busy && cancelled == 1,
                "browser exit closes overlays and cancels deferred work immediately");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(browserGuard.isNull() && searchGuard.isNull(), "exit destroys browser and input windows");
        QApplication::processEvents(); require(work == 0, "cancelled work does not execute after exit");
        require(QMetaObject::invokeMethod(&life, "aboutToSleep", Qt::DirectConnection), "simulate sleep after exit");
        require(!life.pending(), "closed windows are not resurrected by sleep lifecycle");

        browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        search = new SearchWindow(&host, searchHost()); g_search = search; search->show();
        life.attach(browser, 0); life.attach(search, 1);
        browserGuard = browser; searchGuard = search;
        require(QMetaObject::invokeMethod(&life, "aboutToSleep", Qt::DirectConnection), "simulate sleep before USB closure");
        require(life.pending(), "sleep captures windows before exit");
        closeForLifecycle();
        require(!g_win && !g_search, "lifecycle closure closes both even while sleeping");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(browserGuard.isNull() && searchGuard.isNull(), "lifecycle closure destroys sleeping windows");
        require(QMetaObject::invokeMethod(&life, "tryRestore", Qt::DirectConnection) && !life.pending(),
                "resume cannot restore closed windows");
    }
    static void testRepeatedWindowCleanup() {
        QWidget host; host.resize(768, 1024); host.show();
        const int baseline = host.findChildren<QWidget *>().size();
        for (int cycle = 0; cycle < 8; ++cycle) {
            auto *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
            auto *search = new SearchWindow(&host, searchHost()); g_search = search; search->show();
            QPointer<KobrowseWindow> browserGuard(browser);
            QPointer<SearchWindow> searchGuard(search);
            if (cycle % 2) closeForLifecycle(true);
            else browser->close();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QApplication::processEvents();
            require(!g_win && !g_search && !browserGuard && !searchGuard
                    && host.findChildren<QWidget *>().size() == baseline,
                    "repeated normal and USB close release browser, search, and child widgets");
        }
    }

    static void testBookSurfaceTrace() {
        int reports = 0;
        auto *timer = new QTimer(qApp);
        g_bookViewProbe = timer;
        auto *trace = new BookSurfaceTrace(timer, [&reports](const QString &, qint64) { ++reports; });
        g_bookSurfaceTrace = trace;
        QPointer<BookSurfaceTrace> guard(trace);
        qApp->installEventFilter(trace);
        QWidget unrelated;
        unrelated.show();
        require(reports == 0, "book probe ignores unrelated widget show events");
        stopBookViewProbe();
        stopBookViewProbe();
        require(!g_bookViewProbe && !g_bookSurfaceTrace, "book probe detaches synchronously");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(!guard, "book event filter is released with its timer");
    }

    static void testSettingsChanges() {
        const QStringList keys = QStringList() << "ui_language" << "allow_kobo_session";
        const QStringList before = QStringList() << "auto" << "0";
        int calls = 0;
        const auto write = [&calls](const QStringList &names, const QStringList &values) {
            ++calls;
            require(names == (QStringList() << "ui_language") && values == (QStringList() << "en"),
                    "only persistent changes reach the writer");
            return false;
        };
        require(settingsChanges(keys, before, before).persist(write) && calls == 0, "unchanged draft skips writer");
        const auto session = settingsChanges(keys, before, QStringList() << "auto" << "1");
        require(session.sessionChanged && session.persist(write) && calls == 0, "session change skips writer");
        require(!settingsChanges(keys, before, QStringList() << "en" << "1").persist(write) && calls == 1,
                "failed durable change is reported before application");
    }

    static void testTriggerShutdown() {
        g_poll = new QTimer(qApp);
        g_diagTimer = new QTimer(qApp);
        g_watch = new QFileSystemWatcher(qApp);
        QPointer<QFileSystemWatcher> watcher(g_watch);
        g_poll->start(1000);
        g_diagTimer->start(1000);
        stopApplicationTriggers();
        stopApplicationTriggers();
        require(!g_poll->isActive() && !g_diagTimer->isActive() && !g_watch,
                "shutdown stops both timers and detaches the watcher synchronously");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(watcher.isNull(), "detached watcher is released after event delivery");
        delete g_poll.data();
        delete g_diagTimer.data();
    }

    static void testPendingWorkLifecycle() {
        QWidget host; host.resize(768, 1024); host.show();
        workLifecycleState = queryTestWorkState;
        int completed = 0;
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        browser->startWork("working", [&completed]() { ++completed; });
        const auto runTimeout = [browser]() {
            browser->m_workTimer.stop();
            require(QMetaObject::invokeMethod(&browser->m_workTimer, "timeout", Qt::DirectConnection), "invoke pending timeout");
        };
        testWorkState = SleepViewState(true, true, false, false, false); runTimeout();
        require(completed == 0 && browser->m_busy && browser->m_workTimer.isActive(), "sleep delays pending work");
        testWorkState = SleepViewState(true, false, true, false, false); runTimeout();
        require(completed == 0 && browser->m_busy && browser->m_workTimer.isActive(), "sleep view delays pending work");
        testWorkState = SleepViewState(true, false, false, true, false); runTimeout();
        require(completed == 0 && browser->m_busy && browser->m_workTimer.isActive(), "PIN delays pending work");
        testWorkState = SleepViewState(true, false, false, false, false);
        browser->setProperty("kobrowseSleepHidden", true); runTimeout();
        require(completed == 0 && browser->m_busy && !browser->m_workTimer.isActive(), "sleep-hidden work awaits restore callback");
        browser->setProperty("kobrowseSleepHidden", false); browser->resumeDeferredWork();
        require(browser->m_workTimer.isActive(), "restore rearms pending work"); runTimeout();
        require(completed == 1 && !browser->m_busy, "pending work starts once native views clear");
        browser->startWork("working", [&completed]() { ++completed; });
        testWorkState = SleepViewState(); runTimeout();
        require(completed == 2 && !browser->m_busy, "unavailable native queries preserve existing behavior");
        browser->startWork("working", [&completed]() { ++completed; });
        browser->setProperty("kobrowseSleepHidden", true);
        testWorkState = SleepViewState(true, false, false, false, true); runTimeout();
        require(completed == 2 && !g_win && !browser->m_busy && !browser->m_workTimer.isActive(),
                "USB cancels pending work and closes even when sleep-hidden");
        QPointer<KobrowseWindow> guard(browser);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard.isNull(), "USB closes pending work owner");
        testWorkState = SleepViewState(); workLifecycleState = queryNativeSleepView;
    }
    static void testRunningWorkLifecycleOrdering() {
        QWidget host; host.resize(768, 1024); host.show();
        SleepViewState state(true, false, false, false, false);
        SleepLifecycle life([&state]() { return state; });
        int phase = 0; bool sleepDelivered = false, usbDelivered = false;
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        QPointer<KobrowseWindow> guard(browser);
        life.attach(browser, 0);
        browser->startWork("working", [&]() {
            phase = 1;
            QTimer::singleShot(0, &host, [&]() {
                require(phase == 2, "queued sleep runs after synchronous operation returns");
                sleepDelivered = true;
                require(QMetaObject::invokeMethod(&life, "aboutToSleep", Qt::DirectConnection), "deliver simulated sleep");
            });
            require(!sleepDelivered && browser->m_busy, "queued sleep not processed during operation");
            phase = 2;
        });
        browser->m_workTimer.stop(); QMetaObject::invokeMethod(&browser->m_workTimer, "timeout", Qt::DirectConnection);
        require(phase == 2 && !sleepDelivered && !browser->m_busy, "operation completes before queued sleep");
        QApplication::processEvents();
        require(sleepDelivered && life.pending() && browser->isHidden(), "queued sleep delivered after work");
        require(QMetaObject::invokeMethod(&life, "tryRestore", Qt::DirectConnection) && browser->isVisible(),
                "browser restores after simulated sleep");
        phase = 0;
        browser->startWork("working", [&]() {
            phase = 1;
            QTimer::singleShot(0, &host, [&]() {
                require(phase == 2, "queued USB closure runs after synchronous operation returns");
                usbDelivered = true; closeForLifecycle();
            });
            require(!usbDelivered && browser->m_busy, "queued USB closure not processed during operation");
            phase = 2;
        });
        browser->m_workTimer.stop(); QMetaObject::invokeMethod(&browser->m_workTimer, "timeout", Qt::DirectConnection);
        require(phase == 2 && !usbDelivered && !browser->m_busy, "operation completes before queued USB closure");
        QApplication::processEvents();
        require(usbDelivered && !g_win, "queued USB closure closes browser after work");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard.isNull(), "browser destroyed after queued USB closure");
    }
    static void finishWork(KobrowseWindow &w) {
        require(w.m_workTimer.isActive() || w.m_busy, "operation scheduled");
        if (w.m_workTimer.isActive()) {
            w.m_workTimer.stop(); QMetaObject::invokeMethod(&w.m_workTimer, "timeout", Qt::DirectConnection);
        }
        // Пакетная вставка и создание ZIP выполняются в отдельном потоке: ждём
        // его завершения, не блокируя главный поток.
        for (int i = 0; i < 6000 && w.m_busy; ++i) { QThread::msleep(2); QCoreApplication::processEvents(); }
        require(!w.m_busy && w.m_paste.isNull() && w.m_zip.isNull() && w.m_zipExtract.isNull(), "operation completed");
    }
    static void testHiddenSystemDirectories(KobrowseWindow &w) {
        const QString system = w.m_root + "/System Volume Information";
        const QString nested = w.m_root + "/visible/System Volume Information";
        require(QDir().mkpath(system) && QDir().mkpath(nested) && QDir().mkpath(w.m_trash), "hidden system directory fixtures");
        QFile stored(w.m_trash + "/recover.txt");
        require(stored.open(QIODevice::WriteOnly) && stored.write("data") == 4, "trash content fixture"); stored.close();
        const bool oldHidden = w.m_showHidden;
        for (int hidden = 0; hidden < 2; ++hidden) {
            w.m_showHidden = hidden; w.m_path = w.m_root; w.load();
            for (int i = 0; i < w.m_list->topLevelItemCount(); ++i) {
                const QString name = w.m_list->topLevelItem(i)->text(0);
                require(name != "System Volume Information" && name != ".kobrowse_trash", "system folders never in root listing");
            }
        }
        w.m_path = w.m_root + "/visible"; w.load();
        bool found = false;
        for (int i = 0; i < w.m_list->topLevelItemCount(); ++i)
            if (w.m_list->topLevelItem(i)->text(0) == "System Volume Information") found = true;
        require(found, "similarly named nested user folder remains visible");
        w.m_path = w.m_root; w.openTrash();
        require(w.m_trashSort == SortDate && !w.m_trashSortAscending
                && w.m_sortButtons[1]->text().contains(QString::fromUtf8("↓")) && w.m_sort == SortName,
                "trash defaults to newest first without changing browser sort");
        found = false;
        for (int i = 0; i < w.m_list->topLevelItemCount(); ++i)
            if (w.m_list->topLevelItem(i)->text(0) == "recover.txt") found = true;
        require(found && QFileInfo(stored.fileName()).exists(), "trash button opens preserved contents");
        w.m_path = w.m_root; w.m_showHidden = oldHidden; w.load();
        require(QFile::remove(stored.fileName()) && QDir().rmdir(w.m_trash)
                && QDir().rmdir(system) && QDir().rmdir(nested) && QDir().rmdir(w.m_root + "/visible"), "remove isolated fixtures");
    }
    static void testTrashRestore(KobrowseWindow &w) {
        const QString sourceDir = w.m_root + "/restore-source";
        const QString source = sourceDir + "/restore.txt";
        require(QDir().mkdir(sourceDir), "restore source directory fixture");
        QFile original(source); require(original.open(QIODevice::WriteOnly) && original.write("restore me") == 10,
                                        "restore source file fixture"); original.close();
        struct utimbuf oldDate; oldDate.actime = oldDate.modtime = 1000000000;
        require(::utime(QFile::encodeName(source).constData(), &oldDate) == 0, "set original modification date");
        QString error, warning; bool wrapped = false;
        require(moveEntryToTrash(w.m_root, w.m_trash, source, error, false, false, nullptr, &wrapped, &warning)
                && !wrapped, "move restore fixture to trash");
        QFileInfoList entries; require(operationEntries(w.m_trash, entries), "read trash restore fixture");
        QString trashed;
        for (const QFileInfo &entry : entries) {
            if (isTrashMetadataPath(w.m_trash, entry.absoluteFilePath())) continue;
            TrashEntryMetadata metadata; bool found = false; QString metadataError;
            if (loadTrashEntryMetadata(w.m_root, w.m_trash, entry.absoluteFilePath(), metadata, found, metadataError)
                && found && metadata.originalPath == source) trashed = entry.absoluteFilePath();
        }
        require(!trashed.isEmpty() && QFileInfo(trashed).lastModified().toTime_t() > uint(oldDate.modtime),
                "trash entry modification time is the deletion time");
        QFile collision(source); require(collision.open(QIODevice::WriteOnly) && collision.write("keep") == 4,
                                         "restore collision fixture"); collision.close();
        w.m_path = sourceDir; w.openTrash();
        for (int i = 0; i < w.m_list->topLevelItemCount(); ++i)
            require(!w.m_list->topLevelItem(i)->data(0, ROLE_PARENT).toBool(),
                    "trash root does not add a duplicate close-trash row");
        QTreeWidgetItem *trashRow = nullptr;
        for (int i = 0; i < w.m_list->topLevelItemCount(); ++i)
            if (w.m_list->topLevelItem(i)->data(0, ROLE_PATH).toString() == trashed) trashRow = w.m_list->topLevelItem(i);
        require(trashRow && trashRow->data(0, ROLE_DATE).toString()
                == QFileInfo(trashed).lastModified().toString("dd.MM.yy\nhh:mm"),
                "trash date column shows the changed mtime");
        require(trashRow->data(0, ROLE_RESTORE_PATH).toString() == w.formatRestoreRelativePath(sourceDir, true),
                "trash row displays original path from metadata");
        w.m_selection.add(trashed);  w.m_menuRequested = true; w.updateActions();
        w.runMenuAction(BrowserMenu::ActTrashInfo);
        require(w.m_info->isVisible() && w.m_info->text().contains(sourceDir) && !w.m_info->text().contains(source),
                "trash info shows original directory without original entry name");
        require(w.m_selection.isEmpty() && !w.m_actions->isVisible(), "trash information clears marks and closes menu");
        w.m_selection.add(trashed);
        w.m_menuRequested = true; w.updateActions();
        bool restoreAction = false;
        for (int i = 0; i < w.m_actions->topLevelItemCount(); ++i)
            if (w.m_actions->topLevelItem(i)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActRestore) restoreAction = true;
        require(restoreAction, "trash selection offers a restore action");
        w.runMenuAction(BrowserMenu::ActRestore);
        const QString restoredPath = sourceDir + "/restore_1.txt";
        QFile restored(restoredPath); QFile kept(source);
        require(restored.open(QIODevice::ReadOnly) && restored.readAll() == "restore me"
                && kept.open(QIODevice::ReadOnly) && kept.readAll() == "keep"
                && !QFileInfo(trashed).exists(), "restore action returns file and resolves conflicts without overwrite");
        restored.close(); kept.close();
        require(w.m_footerNotice->text().contains(QString::fromUtf8("Восстановлено: 1"))
                && w.m_footerNotice->text().contains(QString::fromUtf8("/restore-source/restore_1.txt")),
                "restore result reports count and destination path");
        require(QFile::remove(restoredPath) && QFile::remove(source) && QDir().rmdir(sourceDir), "remove restore fixtures");
        require(QDir().rmdir(trashMetadataDirectoryPath(w.m_trash)), "remove empty metadata directory fixture");
        w.m_path = w.m_root; w.m_trashReturn.clear(); w.clearSelection(); w.load();
    }

    static void testTrashRestorePartialFailure(KobrowseWindow &w) {
        const QString destination = w.m_root + "/partial-restore-destination";
        const QString goodSource = destination + "/good.txt";
        const QString badSource = w.m_root + "/partial-restore-bad.txt";
        require(QDir().mkdir(destination), "partial restore destination fixture");
        QFile good(goodSource), bad(badSource);
        require(good.open(QIODevice::WriteOnly) && good.write("good data") == 9, "partial restore success source");
        good.close();
        require(bad.open(QIODevice::WriteOnly) && bad.write("bad data") == 8, "partial restore failure source");
        bad.close();
        QString error;
        require(moveEntryToTrash(w.m_root, w.m_trash, goodSource, error), "partial restore successful trash entry");
        require(moveEntryToTrash(w.m_root, w.m_trash, badSource, error), "partial restore failing trash entry");
        QFileInfoList entries; require(operationEntries(w.m_trash, entries), "read partial restore entries");
        QString goodEntry, badEntry;
        for (const QFileInfo &entry : entries) {
            if (isTrashMetadataPath(w.m_trash, entry.absoluteFilePath())) continue;
            TrashEntryMetadata metadata; bool found = false; QString metadataError;
            if (loadTrashEntryMetadata(w.m_root, w.m_trash, entry.absoluteFilePath(), metadata, found, metadataError)
                && found) {
                if (metadata.originalPath == goodSource) goodEntry = entry.absoluteFilePath();
                if (metadata.originalPath == badSource) badEntry = entry.absoluteFilePath();
            }
        }
        require(!goodEntry.isEmpty() && !badEntry.isEmpty(), "find both partial restore entries");
        const QString badMetadataPath = QDir(trashMetadataDirectoryPath(w.m_trash)).filePath(
            trashMetadataFileName(QFileInfo(badEntry).fileName()));
        QFile badMetadata(badMetadataPath);
        require(badMetadata.open(QIODevice::WriteOnly | QIODevice::Truncate)
                && badMetadata.write("{broken") == 7, "partial restore corrupt metadata fixture");
        badMetadata.close();

        w.restoreTrashPaths(QStringList() << goodEntry << badEntry, destination);
        QFile restoredGood(goodSource), retainedBad(badEntry);
        require(restoredGood.open(QIODevice::ReadOnly) && restoredGood.readAll() == "good data"
                && !QFileInfo(goodEntry).exists(), "batch restore keeps successful entry");
        require(retainedBad.open(QIODevice::ReadOnly) && retainedBad.readAll() == "bad data"
                && QFileInfo(badMetadataPath).exists() && w.m_selection.contains(badEntry),
                "batch restore retains failed entry and its metadata");
        require(w.m_footerNotice->text().contains(QString::fromUtf8("Восстановлено: 1; не удалось: 1"))
                && w.m_footerNotice->text().contains(QString::fromUtf8("/partial-restore-destination/good.txt")),
                "batch restore reports partial success and destination path");
        restoredGood.close(); retainedBad.close();
        require(QFile::remove(goodSource) && QFile::remove(badEntry) && QFile::remove(badMetadataPath)
                && QDir().rmdir(destination) && QDir().rmdir(trashMetadataDirectoryPath(w.m_trash))
                && QDir().rmdir(w.m_trash), "remove partial restore fixtures");
        w.m_path = w.m_root; w.m_trashReturn.clear(); w.clearSelection(); w.load();
    }

    static void testLegacyTrashPicker(KobrowseWindow &w) {
        const QString destination = w.m_root + "/picked-restore-folder";
        const QString source = w.m_root + "/legacy-picker-source.txt";
        require(ensureTrashDirectory(w.m_root, w.m_trash), "legacy restore trash root fixture");
        const QString trashed = w.m_trash + "/20250102-030405_picker-item.txt";
        require(QDir().mkdir(destination), "legacy restore destination fixture");
        QFile original(source); require(original.open(QIODevice::WriteOnly) && original.write("legacy data") == 11,
                                        "legacy restore source fixture"); original.close();
        QString error;
        require(moveLocalEntry(w.m_root, source, trashed, error, true), "legacy entry without metadata fixture");
        w.m_path = w.m_trash; w.m_trashReturn.clear(); w.clearSelection(); w.load();
        w.m_selection.add(trashed);  w.m_menuRequested = true; w.updateActions();
        w.runMenuAction(BrowserMenu::ActRestore);
        require(w.m_restoreFolderPicker && w.m_path == w.m_root
                && w.m_restorePendingPaths == (QStringList() << trashed),
                "missing legacy restore location enters folder selection");
        bool chooseHere = false, cancel = false;
        for (int i = 0; i < w.m_actions->topLevelItemCount(); ++i) {
            const int action = w.m_actions->topLevelItem(i)->data(0, Qt::UserRole).toInt();
            if (action == BrowserMenu::ActRestoreHere) chooseHere = true;
            if (action == BrowserMenu::ActCancelRestore) cancel = true;
        }
        require(chooseHere && cancel, "folder selection offers destination and cancel actions");
        w.m_path = destination; w.load();
        w.runMenuAction(BrowserMenu::ActRestoreHere);
        const QString restoredPath = destination + "/picker-item.txt";
        QFile restored(restoredPath);
        require(!w.m_restoreFolderPicker && QFileInfo(restoredPath).exists()
                && restored.open(QIODevice::ReadOnly) && restored.readAll() == "legacy data"
                && !QFileInfo(trashed).exists(), "selected destination receives a legacy entry");
        restored.close(); require(QFile::remove(restoredPath), "remove picker restore result");

        const QString fallbackSource = w.m_root + "/legacy-fallback-source.txt";
        const QString fallbackEntry = w.m_trash + "/20250102-030407_fallback-item.txt";
        QFile fallbackFile(fallbackSource);
        require(fallbackFile.open(QIODevice::WriteOnly) && fallbackFile.write("fallback data") == 13,
                "legacy fallback source fixture");
        fallbackFile.close();
        require(moveLocalEntry(w.m_root, fallbackSource, fallbackEntry, error, true),
                "legacy entry when trash opened from a live folder");
        w.m_path = destination; w.openTrash();
        require(w.m_trashReturn == destination, "opening trash remembers the return folder");
        w.m_selection.add(fallbackEntry);
        w.m_menuRequested = true; w.updateActions();
        w.runMenuAction(BrowserMenu::ActRestore);
        require(w.m_restoreFolderPicker && w.m_path == w.m_root
                && !QFileInfo(destination + "/fallback-item.txt").exists()
                && QFileInfo(fallbackEntry).exists(),
                "legacy entry with unknown origin enters folder selection instead of using m_trashReturn");
        w.m_path = destination; w.load();
        w.runMenuAction(BrowserMenu::ActRestoreHere);
        QFile restoredFallback(destination + "/fallback-item.txt");
        require(!w.m_restoreFolderPicker && restoredFallback.open(QIODevice::ReadOnly)
                && restoredFallback.readAll() == "fallback data" && !QFileInfo(fallbackEntry).exists()
                && w.m_footerNotice->text().contains(QString::fromUtf8("/picked-restore-folder/fallback-item.txt")),
                "legacy entry restores to the chosen folder and reports destination path");
        restoredFallback.close();
        require(QFile::remove(restoredFallback.fileName()), "remove chosen-folder restore result");

        const QString cancelSource = w.m_root + "/legacy-cancel-source.txt";
        const QString cancelEntry = w.m_trash + "/20250102-030406_cancel-item.txt";
        QFile cancelFile(cancelSource); require(cancelFile.open(QIODevice::WriteOnly) && cancelFile.write("keep") == 4,
                                                "legacy cancel source fixture"); cancelFile.close();
        require(moveLocalEntry(w.m_root, cancelSource, cancelEntry, error, true), "legacy cancel entry fixture");
        w.m_path = w.m_trash; w.m_trashReturn.clear(); w.clearSelection(); w.load();
        w.m_selection.add(cancelEntry);  w.m_menuRequested = true; w.updateActions();
        w.runMenuAction(BrowserMenu::ActRestore);
        require(w.m_restoreFolderPicker, "cancel case requests a restore folder");
        w.cancelRestoreFolderSelection();
        require(!w.m_restoreFolderPicker && w.m_path == w.m_trash && QFileInfo(cancelEntry).exists()
                && w.m_selection.contains(cancelEntry), "cancel keeps the legacy entry selected in trash");

        const QString missingSourceDir = w.m_root + "/missing-original-folder";
        const QString missingSource = missingSourceDir + "/new-record.txt";
        require(QDir().mkdir(missingSourceDir), "missing original folder fixture");
        QFile missingOriginal(missingSource);
        require(missingOriginal.open(QIODevice::WriteOnly) && missingOriginal.write("new record") == 10,
                "new record source fixture");
        missingOriginal.close();
        bool wrapped = false;
        require(moveEntryToTrash(w.m_root, w.m_trash, missingSource, error, false, false,
                                 nullptr, &wrapped) && !wrapped,
                "new record with saved source metadata fixture");
        require(QDir().rmdir(missingSourceDir), "make saved original folder unavailable");
        QFileInfoList entries; require(operationEntries(w.m_trash, entries), "read unavailable-source trash entry");
        QString unavailableSourceEntry;
        for (const QFileInfo &entry : entries) {
            if (isTrashMetadataPath(w.m_trash, entry.absoluteFilePath())) continue;
            TrashEntryMetadata metadata; bool found = false; QString metadataError;
            if (loadTrashEntryMetadata(w.m_root, w.m_trash, entry.absoluteFilePath(), metadata, found, metadataError)
                && found && metadata.originalPath == missingSource) unavailableSourceEntry = entry.absoluteFilePath();
        }
        require(!unavailableSourceEntry.isEmpty(), "find entry with unavailable saved source");
        // Реальный сценарий пользователя: корзина открыта из родительской папки (w.m_root),
        // поэтому m_trashReturn заполнен, но конечная исходная папка удалена.
        w.m_path = w.m_root; w.openTrash();
        require(w.m_trashReturn == w.m_root, "opening trash from parent sets m_trashReturn");
        w.m_selection.add(unavailableSourceEntry);
        w.m_menuRequested = true; w.updateActions();
        w.runMenuAction(BrowserMenu::ActRestore);
        require(w.m_restoreFolderPicker && w.m_path == w.m_root
                && !QFileInfo(w.m_root + "/new-record.txt").exists()
                && w.m_restorePendingPaths == (QStringList() << unavailableSourceEntry),
                "unavailable saved source enters folder picker even when m_trashReturn is non-empty");
        w.m_path = destination; w.load();
        w.runMenuAction(BrowserMenu::ActRestoreHere);
        QFile restoredNewRecord(destination + "/new-record.txt");
        require(!w.m_restoreFolderPicker && restoredNewRecord.open(QIODevice::ReadOnly)
                && restoredNewRecord.readAll() == "new record" && !QFileInfo(unavailableSourceEntry).exists()
                && w.m_footerNotice->text().contains(QString::fromUtf8("/picked-restore-folder/new-record.txt")),
                "new metadata entry restores to the user-selected destination and reports path");
        restoredNewRecord.close();
        require(QFile::remove(restoredNewRecord.fileName()), "remove unavailable-source restore result");
        QString orphanMetaError;
        require(writeTrashEntryMetadataRecord(w.m_root, w.m_trash,
                                              QString::fromLatin1("usb-deleted_99999.txt"),
                                              QString::fromLatin1("usb-deleted.txt"),
                                              QString::fromLatin1("usb-deleted.txt"),
                                              false, orphanMetaError),
                "seed orphaned trash metadata record before emptying trash");
        w.requestDeletion(2);
        w.confirmDeletion();
        finishWork(w);
        require(!QFileInfo(cancelEntry).exists()
                && !QFileInfo(trashMetadataDirectoryPath(w.m_trash)).exists(),
                "emptying trash purges both entries and orphaned .kobrowse-meta-v1 records");
        require(QDir().rmdir(destination) && QDir().rmdir(w.m_trash),
                "remove legacy restore picker fixtures");
        w.clearSelection(); w.m_trashReturn.clear(); w.m_path = w.m_root; w.load();
    }

    static void testMoveConflictChoices(KobrowseWindow &w) {
        const QString source = w.m_root + "/move-source";
        const QString target = w.m_root + "/move-target";
        require(QDir().mkpath(source) && QDir().mkpath(target), "move conflict fixture directories");
        for (const QString &path : {source + "/same.txt", source + "/free.txt", target + "/same.txt"}) {
            QFile file(path);
            require(file.open(QIODevice::WriteOnly) && file.write(path.toUtf8()) > 0, "write move fixture");
        }
        w.m_path = target; w.load();
        w.m_clipboard.replace(QStringList() << source + "/same.txt" << source + "/free.txt", true);
        w.startPaste();
        require(w.m_pendingDelete == ConfirmPasteConflicts && w.m_confirm->isVisible(), "mixed move asks how to resolve conflicts");
        QApplication::processEvents();
        const QStringList lines = w.m_confirmText->text().split(QLatin1Char('\n'));
        require(lines.size() == 2 && lines.front() == QString::fromUtf8("Конфликты имён: 1")
                && lines.last().contains(QStringLiteral("same (1).txt"))
                && w.m_confirmText->fontMetrics().width(lines.front()) <= w.m_confirmText->contentsRect().width(),
                "move conflict heading fits one line before the file names");
        for (const auto *button : {w.m_confirmNo, w.m_confirmYes})
            require(button->width() >= button->fontMetrics().width(button->text()) + 40,
                    QString("move conflict caption %1: button %2, text %3, owner %4")
                        .arg(button->text()).arg(button->width()).arg(button->fontMetrics().width(button->text()))
                        .arg(w.width()).toUtf8().constData());
        require(w.m_confirmReplace->isVisible() && w.m_confirmReplace->isEnabled(), "regular files can be replaced");
        w.m_confirmNo->click();
        QFile existing(target + "/same.txt");
        require(existing.open(QIODevice::ReadOnly) && existing.readAll() == (target + "/same.txt").toUtf8()
                && !QFileInfo::exists(target + "/same (1).txt") && !QFileInfo::exists(target + "/free.txt")
                && QFileInfo::exists(source + "/same.txt") && QFileInfo::exists(source + "/free.txt"),
                "cancelling leaves both the destination and the entire move batch untouched");
        existing.close();
        w.startPaste();
        w.m_confirmReplace->click(); // Cut publishes synchronously.
        require(existing.open(QIODevice::ReadOnly) && existing.readAll() == (source + "/same.txt").toUtf8()
                && !QFileInfo::exists(target + "/same (1).txt") && QFileInfo::exists(target + "/free.txt")
                && !QFileInfo::exists(source + "/same.txt") && !QFileInfo::exists(source + "/free.txt"),
                "replace moves the source over the approved file without a numbered copy");
        existing.close();
        QFile copySource(source + "/same.txt");
        require(copySource.open(QIODevice::WriteOnly) && copySource.write("replacement") == 11, "write replacement copy fixture");
        copySource.close();
        w.m_clipboard.replace(QStringList() << copySource.fileName(), false);
        w.startPaste();
        w.m_confirmReplace->click();
        finishWork(w);
        require(existing.open(QIODevice::ReadOnly) && existing.readAll() == "replacement" && copySource.exists(),
                "copy replacement publishes new contents and preserves the source");
        existing.close();
        require(QDir(source).removeRecursively() && QDir(target).removeRecursively(), "remove move fixtures");
        w.m_clipboard.replace(QStringList(), false);
        w.m_path = w.m_root; w.load();
    }

    static void slowChunkHook(OperationCancel *, qint64) { QThread::msleep(60); }

    // Отмена пакета: кнопка видна сразу, токен принадлежит запуску, уже готовые
    // элементы сохраняются, недокопированный элемент не публикуется, а
    // завершающее касание не попадает в список под ещё не обновлённым экраном.
    static void testCancellablePaste(KobrowseWindow &w) {
        const QString folder = w.m_root + "/cancel-destination";
        const QString source = w.m_root + "/cancel-source.bin";
        require(QDir().mkpath(folder), "cancel fixture folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(512 * 1024, 'c')) == 512 * 1024, "cancel source fixture");
        big.close();
        w.m_path = folder; w.load();
        w.show(); QApplication::processEvents();
        w.m_clipboard.replace(QStringList() << source, false);
        w.m_pasteHook = slowChunkHook;
        w.startPaste();
        require(w.m_busy && w.m_paste && !w.m_workTimer.isActive(), "paste starts without a ten-second delay");
        for (int i = 0; i < 500 && StandbyGuard::holders() == 0; ++i) QThread::msleep(1);
        require(StandbyGuard::holders() == 1 && !kobrowse_can_suspend(nullptr),
                "running paste keeps automatic standby off");
        require(w.m_workCard && w.m_workCard->isAncestorOf(w.m_workText) && w.m_workCard->isAncestorOf(w.m_workCancel)
                && w.m_workText->font().italic() && w.m_workText->styleSheet().contains("border:none")
                && w.m_workCancel->styleSheet().contains("background:black"),
                "work overlay groups italic status text and distinct inverted cancel button inside a single card");
        require(w.m_workCancel->isVisible() && w.m_workCancel->isEnabled(), "cancel button is available immediately");
        const QRect cardBefore = w.m_workCard->geometry();
        const QRect buttonBefore = w.m_workCancel->geometry();
        require(buttonBefore.bottom() < w.m_workCard->height() - 10, "cancel button has visible bottom padding");
        const QLayout *progressLayout = w.m_workCard->layout();
        const QMargins progressMargins = progressLayout->contentsMargins();
        require(cardBefore.height() <= progressMargins.top() + progressMargins.bottom()
                    + progressLayout->spacing() + buttonBefore.height()
                    + QFontMetrics(w.m_workText->font()).lineSpacing() + 4,
                "single-line progress title does not reserve a blank second line");
        const QPoint cancelPoint = w.m_workCancel->mapTo(&w, w.m_workCancel->rect().center());
        touch(w, QEvent::TouchBegin, cancelPoint);
        require(w.m_busy, "touch during work does not reach the list");
        touch(w, QEvent::TouchEnd, cancelPoint);
        require(w.m_paste && w.m_paste->cancel()->requested(), "confirmed tap requests cancellation");
        w.m_workCard->layout()->activate();
        w.m_workOverlay->layout()->activate();
        require(w.m_workCancel->text() == QString::fromUtf8("Отмена…")
                && w.m_workText->text() == QString::fromUtf8("Копирование файлов…")
                && !w.m_workCancel->isEnabled()
                && w.m_workCard->geometry() == cardBefore && w.m_workCancel->geometry() == buttonBefore,
                "cancellation preserves operation title and card and button geometry");
        finishWork(w);
        require(!w.m_workCancel->isVisible(), "cancel button disappears after the run");
        require(StandbyGuard::holders() == 0 && kobrowse_can_suspend(nullptr),
                "standby is allowed again once the paste finished");
        require(!QFileInfo(folder + "/cancel-source.bin").exists()
                && QDir(folder).entryList(QStringList() << ".kobrowse-copy-*", QDir::Dirs | QDir::Hidden).isEmpty(),
                "cancelled copy publishes nothing and leaves no staging");
        require(w.m_footerNotice->text() == QString::fromUtf8("Отменено пользователем"),
                "user cancellation reports concise message");
        require(!w.m_operationInfo->isVisible(),
                "user cancellation does not pop up technical path warnings");
        require(w.m_clipboard.paths() == (QStringList() << source), "cancelled copy keeps the clipboard");
        w.requestPasteCancel();
        require(!w.m_busy && w.m_paste.isNull(), "cancel request after completion does nothing");

        // Запоздалое касание под уже убранной кнопкой не должно открыть строку:
        // палец опускается во время работы, пакет завершается, палец поднимается.
        w.m_clipboard.replace(QStringList() << source, false);
        w.m_pasteHook = slowChunkHook;
        w.startPaste();
        QApplication::processEvents();
        touch(w, QEvent::TouchBegin, cancelPoint);
        require(w.m_busyTouches == 1, "finger is tracked while working");
        for (int i = 0; i < 6000 && w.m_busy; ++i) { QThread::msleep(2); QCoreApplication::processEvents(); }
        require(!w.m_busy && w.m_overlayHidePending && w.m_workOverlay->isVisible(),
                "work screen stays while the finger is still down");
        touch(w, QEvent::TouchEnd, cancelPoint);
        require(!w.m_overlayHidePending && !w.m_workOverlay->isVisible(), "ending touch is consumed and hides the screen");
        require(QFileInfo(folder + "/cancel-source.bin").isFile(), "completed copy is kept after the stale touch");
        w.m_pasteHook = nullptr;
        QFile::remove(folder + "/cancel-source.bin");
        QFile::remove(folder + "/cancel-source (1).bin");
        QFile::remove(source);
        require(QDir().rmdir(folder), "cancel fixtures removed");
        w.m_path = w.m_root; w.m_clipboard.replace({}, false); w.clearSelection(); w.load();
        require(w.m_pasteHook == nullptr && !w.m_busy && w.m_paste.isNull(), "cancel test leaves no running work");
    }
    // USB не должен ждать окончания записи: пакет просят остановиться в первой
    // безопасной точке, и только после остановки окна закрываются.
    static void testUsbStopsPaste() {
        QWidget host; host.resize(768, 1024); host.show();
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        QPointer<KobrowseWindow> guard(browser);
        const QString folder = browser->m_root + "/usb-destination";
        const QString source = browser->m_root + "/usb-source.bin";
        require(QDir().mkpath(folder), "usb fixture folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(512 * 1024, 'u')) == 512 * 1024,
                "usb source fixture");
        big.close();
        browser->m_path = folder; browser->load();
        browser->m_clipboard.replace(QStringList() << source, false);
        QSemaphore entered, release;
        chunkEnteredSlot() = &entered; chunkReleaseSlot() = &release;
        browser->m_pasteHook = gatedChunkHook;
        browser->startPaste();
        // Поток держится внутри копирования, поэтому запрос отмены виден
        // обязательно: проверка не зависит от того, успел ли поток завершиться.
        require(entered.tryAcquire(1, 10000), "paste reaches the first chunk before USB");
        require(browser->m_paste && !browser->m_paste->cancel()->requested(), "paste runs before USB");
        closeForLifecycle();
        require(g_win == browser && browser->m_paste && browser->m_paste->cancel()->requested(),
                "USB asks the running paste to stop instead of closing at once");
        release.release();
        chunkEnteredSlot() = nullptr; chunkReleaseSlot() = nullptr;
        finishWork(*browser);
        require(!QFileInfo(folder + "/usb-source.bin").exists()
                && QDir(folder).entryList(QStringList() << ".kobrowse-copy-*", QDir::Dirs | QDir::Hidden).isEmpty(),
                "USB stop publishes nothing and leaves no staging");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(PasteRunner::activeJobs() == 0, "stopped paste is released");
        closeForLifecycle();
        require(!g_win, "USB closes the browser once the paste stopped");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard.isNull(), "browser destroyed after the USB closure");
        QFile::remove(source);
        require(QDir().rmdir(folder), "usb fixtures removed");
    }

    // Замедление, которое держит поток внутри копирования, пока тест не отпустит.
    // Так проверка отмены не зависит от того, успел ли поток завершиться.
    static QSemaphore *&chunkEnteredSlot() { static QSemaphore *slot = nullptr; return slot; }
    static QSemaphore *&chunkReleaseSlot() { static QSemaphore *slot = nullptr; return slot; }
    static void gatedChunkHook(OperationCancel *, qint64) {
        if (QSemaphore *entered = chunkEnteredSlot()) entered->release();
        if (QSemaphore *release = chunkReleaseSlot()) release->tryAcquire(1, 10000);
    }

    // Сигнал сна запрашивает отмену; тест отдельно отпускает заблокированный worker.
    static void testSleepStopsPaste() {
        QWidget host; host.resize(768, 1024); host.show();
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        QPointer<KobrowseWindow> guard(browser);
        const QString folder = browser->m_root + "/sleep-destination";
        const QString source = browser->m_root + "/sleep-source.bin";
        require(QDir().mkpath(folder), "sleep fixture folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(2 * 1024 * 1024, 's')) == 2 * 1024 * 1024,
                "sleep source fixture");
        big.close();
        browser->m_path = folder; browser->load();
        browser->m_clipboard.replace(QStringList() << source, false);
        QSemaphore entered, release;
        chunkEnteredSlot() = &entered; chunkReleaseSlot() = &release;
        browser->m_pasteHook = gatedChunkHook;
        browser->startPaste();
        // Поток гарантированно внутри копирования: он ждёт в замедлении.
        require(entered.tryAcquire(1, 10000), "paste reaches the first chunk");
        // Служба сна создаётся той же функцией, что и в плагине: так проверяется
        // настоящая связка «сон → остановка пакета», а не локальная заглушка.
        initSleepLifecycle();
        require(g_sleepLifecycle != nullptr, "sleep lifecycle is created");
        require(QMetaObject::invokeMethod(g_sleepLifecycle, "aboutToSleep", Qt::DirectConnection),
                "simulate sleep during paste");
        require(browser->m_paste && browser->m_paste->cancel()->requested(),
                "sleep asks the paste to stop before standby");
        release.release();
        finishWork(*browser);
        require(!QFileInfo(folder + "/sleep-source.bin").exists()
                && QDir(folder).entryList(QStringList() << ".kobrowse-copy-*", QDir::Dirs | QDir::Hidden).isEmpty(),
                "stopped-by-sleep paste publishes nothing and leaves no staging");
        require(QFileInfo(source).isFile(), "sleep stop keeps the source");
        require(QMetaObject::invokeMethod(g_sleepLifecycle, "tryRestore", Qt::DirectConnection),
                "restore after simulated sleep");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(PasteRunner::activeJobs() == 0, "stopped paste is released after sleep");
        chunkEnteredSlot() = nullptr; chunkReleaseSlot() = nullptr;
        QFile::remove(source);
        require(QDir().rmdir(folder), "sleep fixtures removed");
        delete browser; g_win = nullptr;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard.isNull(), "sleep test window destroyed");
    }

    // Закрытие по USB не должно тянуться в следующую операцию: новый пакет
    // после него копируется целиком, как обычный.
    static void testPasteAfterUsbClosure() {
        QWidget host; host.resize(768, 1024); host.show();
        KobrowseWindow *first = new KobrowseWindow(&host); g_win = first; first->show();
        QPointer<KobrowseWindow> firstGuard(first);
        const QString folder = first->m_root + "/after-usb-destination";
        const QString source = first->m_root + "/after-usb-source.bin";
        require(QDir().mkpath(folder), "after-usb folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(1024 * 1024, 'a')) == 1024 * 1024,
                "after-usb fixture");
        big.close();
        first->m_path = folder; first->load();
        first->m_clipboard.replace(QStringList() << source, false);
        first->m_pasteHook = slowChunkHook;
        first->startPaste();
        for (int i = 0; i < 500 && PasteRunner::activeJobs() == 0; ++i) QThread::msleep(1);
        require(first->m_paste && !first->m_paste->cancel()->requested(), "paste runs before USB");
        closeForLifecycle();
        require(firstGuard && first->m_paste && first->m_paste->cancel()->requested(),
                "USB asks the running paste to stop");
        finishWork(*first);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(PasteRunner::activeJobs() == 0, "stopped paste is released before closing");
        closeForLifecycle();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(!g_win && firstGuard.isNull(), "USB closure completes once the paste stopped");
        require(g_usbLifecycle && g_usbLifecycle->retryTimer().isSingleShot() && g_usbLifecycle->retryTimer().interval() == 0,
                "USB closure resets timer interval to 0 for immediate next plugged() signal");
        KobrowseWindow *second = new KobrowseWindow(&host); g_win = second; second->show();
        QPointer<KobrowseWindow> secondGuard(second);
        second->m_path = folder; second->load();
        second->m_clipboard.replace(QStringList() << source, false);
        second->startPaste();
        finishWork(*second);
        require(QFileInfo(folder + "/after-usb-source.bin").isFile(), "later paste copies normally");
        QFile::remove(folder + "/after-usb-source.bin");
        QFile::remove(source);
        require(QDir().rmdir(folder), "after-usb fixtures removed");
        delete second; g_win = nullptr;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(secondGuard.isNull(), "after-usb window destroyed");
    }

    static void testCancellableZipCreate(KobrowseWindow &w) {
        const QString folder = w.m_root + "/zip-cancel-folder";
        const QString source = folder + "/zip-cancel-secret-source.bin";
        const QString archive = folder + "/zip-cancel-secret-source.bin.zip";
        require(QDir().mkpath(folder), "zip cancel fixture folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(512 * 1024, 'z')) == 512 * 1024,
                "zip cancel source fixture");
        big.close();
        w.m_path = folder; w.load();
        w.show(); QApplication::processEvents();
        w.m_selection.add(source);
        w.m_zipHook = slowChunkHook;
        w.runMenuAction(BrowserMenu::ActZip);
        require(w.m_busy && w.m_zip && !w.m_workTimer.isActive(),
                "zip creation runs in background thread without main-thread timer stall");
        for (int i = 0; i < 500 && StandbyGuard::holders() == 0; ++i) QThread::msleep(1);
        require(StandbyGuard::holders() == 1 && !kobrowse_can_suspend(nullptr),
                "running zip creation holds StandbyGuard and denies automatic suspend");
        require(w.m_workCancel->isVisible() && w.m_workCancel->isEnabled(),
                "zip creation exposes cancel button immediately");
        const QRect cardBefore = w.m_workCard->geometry();
        const QRect buttonBefore = w.m_workCancel->geometry();
        require(buttonBefore.bottom() < w.m_workCard->height() - 10, "cancel button has visible bottom padding");
        const QLayout *progressLayout = w.m_workCard->layout();
        const QMargins progressMargins = progressLayout->contentsMargins();
        require(cardBefore.height() <= progressMargins.top() + progressMargins.bottom()
                    + progressLayout->spacing() + buttonBefore.height()
                    + QFontMetrics(w.m_workText->font()).lineSpacing() + 4,
                "single-line progress title does not reserve a blank second line");
        const QPoint cancelPoint = w.m_workCancel->mapTo(&w, w.m_workCancel->rect().center());
        touch(w, QEvent::TouchBegin, cancelPoint);
        touch(w, QEvent::TouchEnd, cancelPoint);
        require(w.m_zip && w.m_zip->cancel()->requested(),
                "tapping cancel requests cooperative cancellation of zip creation");
        w.m_workCard->layout()->activate();
        w.m_workOverlay->layout()->activate();
        require(w.m_workCancel->text() == QString::fromUtf8("Отмена…")
                && w.m_workText->text() == QString::fromUtf8("Создание архива…")
                && !w.m_workCancel->isEnabled()
                && w.m_workCard->geometry() == cardBefore && w.m_workCancel->geometry() == buttonBefore,
                "cancellation preserves operation title and card and button geometry");
        finishWork(w);
        require(!w.m_workCancel->isVisible(), "zip cancel button hides after completion");
        require(StandbyGuard::holders() == 0 && kobrowse_can_suspend(nullptr),
                "StandbyGuard is released once cancelled zip finishes");
        require(!QFileInfo(archive).exists()
                && QDir(folder).entryList(QStringList() << ".kobrowse_zip_*", QDir::Files | QDir::Hidden).isEmpty(),
                "cancelled zip publishes nothing and leaves no .kobrowse_zip_* temp file");
        require(QFileInfo(source).isFile() && QFileInfo(source).size() == 512 * 1024,
                "cancelled zip leaves source file untouched");
        require(w.m_footerNotice->text() == QString::fromUtf8("Отменено пользователем")
                && !w.m_operationInfo->isVisible(),
                "zip cancellation reports concise message without technical details");

        // Завершающее касание удерживаемого пальца не должно попадать в список.
        w.m_selection.add(source);
        w.m_zipHook = slowChunkHook;
        w.runMenuAction(BrowserMenu::ActZip);
        QApplication::processEvents();
        touch(w, QEvent::TouchBegin, cancelPoint);
        require(w.m_busyTouches == 1, "finger tracked during zip creation");
        for (int i = 0; i < 6000 && w.m_busy; ++i) { QThread::msleep(2); QCoreApplication::processEvents(); }
        require(!w.m_busy && w.m_overlayHidePending && w.m_workOverlay->isVisible(),
                "zip work overlay stays until held finger is lifted");
        touch(w, QEvent::TouchEnd, cancelPoint);
        require(!w.m_overlayHidePending && !w.m_workOverlay->isVisible(),
                "lifting finger dismisses completed zip overlay cleanly");
        require(QFileInfo(archive).isFile(), "completed background zip archive is published");

        // Проверка отмены на этапе валидации ZIP.
        {
            QFile validZip(archive);
            require(validZip.open(QIODevice::ReadOnly), "open created archive for cancel-validation check");
            OperationCancel preCancelled;
            preCancelled.request();
            QString valErr;
            require(!validateZipArchive(validZip, valErr, &preCancelled)
                    && valErr.contains(QString::fromUtf8("остановлена")),
                    "validateZipArchive honors OperationCancel immediately");
        }

        // Журнал содержит агрегатный итог без пользовательских имён и путей.
        QFile log(QString::fromUtf8(KOBROWSE_LOG));
        if (log.open(QIODevice::ReadOnly)) {
            const QByteArray text = log.readAll();
            require(text.contains("zip create cancelled") && text.contains("zip create complete")
                    && !text.contains("zip-cancel-secret-source"),
                    "zip diagnostic log records outcome without private filenames");
        }

        w.m_zipHook = ZipChunkHook();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(ZipCreateRunner::activeJobs() == 0, "zip runner released");
        require(QFile::remove(archive) && QFile::remove(source) && QDir().rmdir(folder),
                "clean zip cancel fixtures");
        w.m_path = w.m_root; w.clearSelection(); w.load();
    }

    static void testUsbStopsZipCreate() {
        QWidget host; host.resize(768, 1024); host.show();
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        QPointer<KobrowseWindow> guard(browser);
        const QString folder = browser->m_root + "/usb-zip-folder";
        const QString source = folder + "/usb-zip-source.bin";
        require(QDir().mkpath(folder), "usb zip fixture folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(512 * 1024, 'u')) == 512 * 1024,
                "usb zip source fixture");
        big.close();
        browser->m_path = folder; browser->load();
        browser->m_selection.add(source);
        QSemaphore entered, release;
        chunkEnteredSlot() = &entered; chunkReleaseSlot() = &release;
        browser->m_zipHook = gatedChunkHook;
        browser->runMenuAction(BrowserMenu::ActZip);
        require(entered.tryAcquire(1, 10000), "zip reaches first chunk before USB");
        require(browser->m_zip && !browser->m_zip->cancel()->requested(), "zip runs before USB");
        closeForLifecycle();
        require(g_win == browser && browser->m_zip && browser->m_zip->cancel()->requested(),
                "USB requests running zip to stop before closing windows");
        release.release();
        chunkEnteredSlot() = nullptr; chunkReleaseSlot() = nullptr;
        finishWork(*browser);
        require(!QFileInfo(source + ".zip").exists()
                && QDir(folder).entryList(QStringList() << ".kobrowse_zip_*", QDir::Files | QDir::Hidden).isEmpty(),
                "USB-stopped zip publishes nothing and cleans staging file");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(ZipCreateRunner::activeJobs() == 0, "USB-stopped zip runner released");
        closeForLifecycle();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(!g_win && guard.isNull(), "USB closes browser after zip worker exits");
        require(QFile::remove(source) && QDir().rmdir(folder), "clean usb zip fixtures");
    }

    static void testSleepStopsZipCreate() {
        QWidget host; host.resize(768, 1024); host.show();
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        QPointer<KobrowseWindow> guard(browser);
        const QString folder = browser->m_root + "/sleep-zip-folder";
        const QString source = folder + "/sleep-zip-source.bin";
        require(QDir().mkpath(folder), "sleep zip fixture folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(512 * 1024, 's')) == 512 * 1024,
                "sleep zip source fixture");
        big.close();
        browser->m_path = folder; browser->load();
        browser->m_selection.add(source);
        QSemaphore entered, release;
        chunkEnteredSlot() = &entered; chunkReleaseSlot() = &release;
        browser->m_zipHook = gatedChunkHook;
        browser->runMenuAction(BrowserMenu::ActZip);
        require(entered.tryAcquire(1, 10000), "zip reaches first chunk before sleep");
        initSleepLifecycle();
        require(QMetaObject::invokeMethod(g_sleepLifecycle, "aboutToSleep", Qt::DirectConnection),
                "simulate sleep during zip creation");
        require(browser->m_zip && browser->m_zip->cancel()->requested(),
                "sleep requests running zip creation to stop");
        release.release();
        chunkEnteredSlot() = nullptr; chunkReleaseSlot() = nullptr;
        finishWork(*browser);
        require(!QFileInfo(source + ".zip").exists()
                && QDir(folder).entryList(QStringList() << ".kobrowse_zip_*", QDir::Files | QDir::Hidden).isEmpty(),
                "sleep-stopped zip publishes nothing and cleans staging file");
        require(QFileInfo(source).isFile(), "sleep-stopped zip preserves source");
        require(QMetaObject::invokeMethod(g_sleepLifecycle, "tryRestore", Qt::DirectConnection),
                "restore after simulated sleep during zip");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(ZipCreateRunner::activeJobs() == 0, "sleep-stopped zip runner released");
        delete browser; g_win = nullptr;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(guard.isNull(), "sleep zip test window destroyed");
        require(QFile::remove(source) && QDir().rmdir(folder), "clean sleep zip fixtures");
    }

    static void slowExtractChunkHook(int, OperationCancel *) { QThread::msleep(60); }
    static void gatedExtractChunkHook(int, OperationCancel *) {
        if (QSemaphore *entered = chunkEnteredSlot()) {
            chunkEnteredSlot() = nullptr;
            entered->release();
        }
        if (QSemaphore *release = chunkReleaseSlot()) release->acquire();
    }

    static void testCancellableZipExtract(KobrowseWindow &w) {
        const QString folder = w.m_root + "/zip-extract-cancel-folder";
        const QString source = folder + "/extract-cancel-payload.bin";
        const QString archive = folder + "/extract-cancel.zip";
        require(QDir().mkpath(folder), "zip extract cancel fixture folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(512 * 1024, 'e')) == 512 * 1024,
                "zip extract cancel payload");
        big.close();
        QString zipErr;
        require(createZipArchive(w.m_root, archive, QStringList() << source, zipErr), "create archive for extract cancel");
        require(QFile::remove(source), "remove original before background extract cancel");

        w.m_path = folder; w.load();
        w.show(); QApplication::processEvents();
        w.m_zipExtractHook = slowExtractChunkHook;
        QTreeWidgetItem item; item.setData(0, ROLE_PATH, archive); item.setData(0, ROLE_DIR, false);
        w.onItem(&item);
        finishWork(w);
        require(w.m_confirm->isVisible(), "extract asks confirmation");
        w.findChild<QPushButton *>("confirmYes")->click();
        require(w.m_busy && w.m_zipExtract && !w.m_workTimer.isActive(),
                "zip extraction starts in background thread without synchronous timer stall");
        for (int i = 0; i < 500 && StandbyGuard::holders() == 0; ++i) QThread::msleep(1);
        require(StandbyGuard::holders() == 1 && !kobrowse_can_suspend(nullptr),
                "running zip extraction holds StandbyGuard");
        require(w.m_workCancel->isVisible() && w.m_workCancel->isEnabled(),
                "zip extraction exposes cancel button immediately");
        const QPoint cancelPoint = w.m_workCancel->mapTo(&w, w.m_workCancel->rect().center());
        touch(w, QEvent::TouchBegin, cancelPoint);
        touch(w, QEvent::TouchEnd, cancelPoint);
        require(w.m_zipExtract && w.m_zipExtract->cancel()->requested(),
                "tapping cancel requests cooperative cancellation of zip extraction");
        finishWork(w);
        require(!w.m_workCancel->isVisible(), "zip extract cancel button hides after completion");
        require(StandbyGuard::holders() == 0 && kobrowse_can_suspend(nullptr),
                "StandbyGuard is released once cancelled zip extract finishes");
        require(!QFileInfo(source).exists()
                && QDir(folder).entryList(QStringList() << ".kobrowse-extract-*", QDir::Dirs | QDir::Hidden).isEmpty(),
                "cancelled zip extract publishes nothing and leaves no .kobrowse-extract-* stage");
        require(QFileInfo(archive).isFile(), "cancelled zip extract preserves archive");
        require(w.m_footerNotice->text() == QString::fromUtf8("Отменено пользователем")
                && !w.m_operationInfo->isVisible(),
                "cancelled zip extract shows concise user cancellation without technical popup");

        w.m_zipExtractHook = ZipExtractChunkHook();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(ZipExtractRunner::activeJobs() == 0, "zip extract runner released");
        require(QFile::remove(archive) && QDir().rmdir(folder), "clean zip extract cancel fixtures");
        w.m_path = w.m_root; w.clearSelection(); w.load();
    }

    static void testLifecycleStopsZipExtract(bool sleep) {
        QWidget host; host.resize(768, 1024); host.show();
        KobrowseWindow *browser = new KobrowseWindow(&host); g_win = browser; browser->show();
        QPointer<KobrowseWindow> guard(browser);
        const QString folder = browser->m_root + "/usb-extract-folder";
        const QString source = folder + "/usb-extract-payload.bin";
        const QString archive = folder + "/usb-extract.zip";
        require(QDir().mkpath(folder), "usb extract fixture folder");
        QFile big(source);
        require(big.open(QIODevice::WriteOnly) && big.write(QByteArray(512 * 1024, 'x')) == 512 * 1024,
                "usb extract source fixture");
        big.close();
        QString zipErr;
        require(createZipArchive(browser->m_root, archive, QStringList() << source, zipErr),
                "create archive for USB extract stop");
        QFile before(archive);
        require(before.open(QIODevice::ReadOnly), "read original archive");
        const QByteArray archiveBytes = before.readAll(); before.close();
        require(QFile::remove(source), "remove original before USB extract stop");
        browser->m_path = folder; browser->load();
        if (sleep) { initSleepLifecycle(); attachSleepWindow(browser); }
        QSemaphore entered, release;
        chunkEnteredSlot() = &entered; chunkReleaseSlot() = &release;
        browser->m_zipExtractHook = gatedExtractChunkHook;
        browser->startZipExtract(archive);
        require(entered.tryAcquire(1, 10000), "zip extract reaches first chunk before USB");
        require(browser->m_zipExtract && !browser->m_zipExtract->cancel()->requested(),
                "zip extract runs before USB");
        if (sleep) {
            require(QMetaObject::invokeMethod(g_sleepLifecycle, "aboutToSleep", Qt::DirectConnection),
                    "simulate sleep during staged extraction");
        } else closeForLifecycle();
        require(g_win == browser && browser->m_zipExtract && browser->m_zipExtract->cancel()->requested(),
                "lifecycle requests running zip extract to stop");
        release.release();
        chunkEnteredSlot() = nullptr; chunkReleaseSlot() = nullptr;
        finishWork(*browser);
        require(!QFileInfo(source).exists()
                && QDir(folder).entryList(QStringList() << ".kobrowse-extract-*", QDir::Dirs | QDir::Hidden).isEmpty(),
                "stopped zip extract publishes nothing and cleans stage");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(ZipExtractRunner::activeJobs() == 0, "interrupted zip extract runner released");
        if (sleep) {
            require(QMetaObject::invokeMethod(g_sleepLifecycle, "tryRestore", Qt::DirectConnection),
                    "restore after interrupted extraction");
            QApplication::processEvents();
            require(!browser->m_busy && !browser->m_zipExtract && ZipExtractRunner::activeJobs() == 0
                    && !QFileInfo(source).exists(), "resume does not restart cancelled extraction");
        }
        QFile after(archive);
        require(after.open(QIODevice::ReadOnly) && after.readAll() == archiveBytes, "interruption preserves archive bytes");
        after.close();
        closeForLifecycle();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(!g_win && guard.isNull(), "USB closes browser after zip extract worker exits");
        require(QFile::remove(archive) && QDir().rmdir(folder), "clean usb extract fixtures");
    }

    static void testFileOperations(KobrowseWindow &w) {
        const QString source = w.m_root + "/operation-source.txt", selected = w.m_root + "/operation-selected.txt";
        QFile sourceFile(source); require(sourceFile.open(QIODevice::WriteOnly) && sourceFile.write("source") == 6, "operation source"); sourceFile.close();
        QFile selectedFile(selected); require(selectedFile.open(QIODevice::WriteOnly), "operation selection"); selectedFile.close();
        w.m_path = w.m_root; w.load();
        w.m_clipboard.replace(QStringList() << source, false);
        w.m_selection.add(selected);
        w.runMenuAction(BrowserMenu::ActPaste);
        require(w.m_confirm->isVisible() && w.m_confirmText->text().contains("operation-source (1).txt")
                && !w.m_paste && !QFileInfo(w.m_root + "/operation-source (1).txt").exists(),
                "conflict preview lists the proposed name before writing anything");
        w.findChild<QPushButton *>("confirmNo")->click();
        require(w.m_clipboard.paths() == (QStringList() << source) && !w.m_paste,
                "declining a conflict preview leaves the original clipboard untouched");
        w.runMenuAction(BrowserMenu::ActPaste);
        w.findChild<QPushButton *>("confirmYes")->click();
        require(w.m_workText->text().contains(QString::fromUtf8("Копирование")), "copy progress distinguished");
        finishWork(w);
        require(w.m_selection.isEmpty() && w.m_selection.ordered().isEmpty(), "paste from selected item clears selection");
        require(QFileInfo(w.m_root + "/operation-source (1).txt").isFile() && QFileInfo(source).isFile()
                && w.m_clipboard.paths() == (QStringList() << source), "copy preserves source and clipboard");
        require(w.m_footerNotice->text().contains(QString::fromUtf8("Скопировано")), "copy success reported");
        w.m_clipboard.replace(QStringList() << (w.m_root + "/missing-source") << source, w.m_clipboard.isCut());
        w.m_selection.add(selected);
        w.runMenuAction(BrowserMenu::ActPaste);
        w.findChild<QPushButton *>("confirmYes")->click();
        finishWork(w);
        require(w.m_clipboard.paths() == (QStringList() << (w.m_root + "/missing-source")),
                "retry clipboard excludes the successfully copied item");
        require(w.m_selection.isEmpty() && QFileInfo(w.m_root + "/operation-source (2).txt").isFile()
                && w.m_footerNotice->text().contains(QString::fromUtf8("Не выполнено: 1 из 2")),
                "partial copy failure survives later success and clears selection");
        require(w.m_operationInfo->isVisible() && w.m_operationInfo->toPlainText().contains("missing-source")
                && w.m_operationInfo->toPlainText().contains("operation-source (2).txt"),
                "partial report includes failed and completed entries");
        // Завершённый ранее поток копирования освобождается отложенно.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        const int runnersBeforeMove = PasteRunner::activeJobs();
        w.m_clipboard.replace(QStringList() << source, true);
        w.m_selection.add(selected);
        w.runMenuAction(BrowserMenu::ActPaste);
        // Перемещение — это переименование: экрана работы, отмены и потока нет.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(!w.m_busy && !w.m_workOverlay->isVisible() && w.m_paste.isNull()
                && PasteRunner::activeJobs() == runnersBeforeMove,
                "move completes at once without cancel UI");
        require(w.m_selection.isEmpty() && w.m_clipboard.isEmpty() && QFileInfo(source).exists()
                && w.m_footerNotice->text().contains(QString::fromUtf8("Уже в этой папке")), "cut to same directory is safe and reports no-op");
        const QString missing = w.m_root + "/unavailable-cut";
        w.m_clipboard.replace(QStringList() << missing, true);
        w.m_selection.add(selected);
        w.runMenuAction(BrowserMenu::ActPaste);
        require(!w.m_busy && w.m_paste.isNull() && PasteRunner::activeJobs() == runnersBeforeMove,
                "failed move also stays synchronous");
        require(w.m_selection.isEmpty() && w.m_clipboard.paths() == (QStringList() << missing)
                && w.m_footerNotice->text().contains(QString::fromUtf8("Не выполнено")), "failed move retains clipboard for retry and clears selection");

        const bool previousTrash = TRASH_ENABLED; TRASH_ENABLED = true;
        require(!QFileInfo(w.m_trash).exists(), "trash initially absent in fixture");
        QFile failedSource(selected);
        require(failedSource.open(QIODevice::WriteOnly) && failedSource.write("unique") == 6, "trash failure fixture");
        failedSource.close();
        // First write makes a real partial metadata record; the next one fails.
        static int metadataWrites = 0;
        metadataWrites = 0;
        trashMetadataWriteHook() = [](int fd, const void *data, size_t size) -> ssize_t {
            if (++metadataWrites == 1) return ::write(fd, data, qMin(size, size_t(4)));
            errno = ENOSPC;
            return -1;
        };
        w.m_selection.add(selected); w.runMenuAction(BrowserMenu::ActDelete); finishWork(w);
        trashMetadataWriteHook() = nullptr;
        require(metadataWrites == 2 && failedSource.open(QIODevice::ReadOnly) && failedSource.readAll() == "unique"
                && QDir(w.m_trash).entryList(QDir::Files | QDir::NoDotAndDotDot).isEmpty()
                && QDir(trashMetadataDirectoryPath(w.m_trash)).entryList(QDir::Files | QDir::Hidden).isEmpty()
                && w.m_footerNotice->text().contains(QString::fromUtf8("Не удалено в корзину: 1 из 1")),
                "metadata write failure retains source, removes partial metadata and reports failure");
        failedSource.close();
        w.m_clipboard.replace(QStringList() << selected, w.m_clipboard.isCut());
        w.m_selection.add(selected);
        w.runMenuAction(BrowserMenu::ActDelete);
        require(w.m_busy && !w.m_workOverlay->isVisible(), "moving to trash does not show a progress overlay");
        finishWork(w);
        const QStringList contents = QDir(w.m_trash).entryList(QDir::Files | QDir::NoDotAndDotDot);
        require(contents.size() == 1 && QRegExp("operation-selected_[0-9a-f]{5}\\.txt").exactMatch(contents.first()), "missing trash created and cryptographic tail stored");
        require(!QFileInfo(selected).exists() && w.m_clipboard.isEmpty() && w.m_selection.isEmpty()
                && w.m_footerNotice->text().contains(QString::fromUtf8("Удалено в корзину")), "trash success and clipboard cleanup");
        const QString regularTrashPath = w.m_trash + "/" + contents.first();
        require(QFile::remove(regularTrashPath)
                && removeTrashEntryMetadata(w.m_root, w.m_trash, regularTrashPath)
                && QDir().rmdir(trashMetadataDirectoryPath(w.m_trash)) && QDir().rmdir(w.m_trash),
                "clear temporary trash fixture");
        const QString longName = QString(250, QLatin1Char('z')) + ".txt";
        const QString longPath = w.m_root + "/" + longName;
        QFile longFile(longPath); require(longFile.open(QIODevice::WriteOnly) && longFile.write("long") == 4, "UI long name fixture"); longFile.close();
        w.m_selection.add(longPath);  w.runMenuAction(BrowserMenu::ActDelete); finishWork(w);
        QFileInfoList wrappers = QDir(w.m_trash).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (int i = wrappers.size() - 1; i >= 0; --i)
            if (isTrashMetadataPath(w.m_trash, wrappers.at(i).absoluteFilePath())) wrappers.removeAt(i);
        require(wrappers.size() == 1 && QFileInfo(wrappers.first().absoluteFilePath() + "/" + longName).isFile()
                && !QFileInfo(longPath).exists() && w.m_footerNotice->text().contains(QString::fromUtf8("Длинные имена")),
                "UI long name is kept inside wrapper and explained");
        const QString longWrapperPath = wrappers.first().absoluteFilePath();
        require(removeTreeNoFollow(w.m_root, longWrapperPath)
                && removeTrashEntryMetadata(w.m_root, w.m_trash, longWrapperPath)
                && QDir().rmdir(trashMetadataDirectoryPath(w.m_trash)) && QDir().rmdir(w.m_trash),
                "clean long UI fixture");
        QFile blockedTrash(w.m_trash); require(blockedTrash.open(QIODevice::WriteOnly), "trash blocker fixture"); blockedTrash.write("preserve"); blockedTrash.close();
        QFile recreate(selected); require(recreate.open(QIODevice::WriteOnly), "blocked trash source"); recreate.write("keep"); recreate.close();
        w.m_selection.add(selected);
        w.runMenuAction(BrowserMenu::ActDelete); finishWork(w);
        require(QFileInfo(selected).exists() && w.m_selection.isEmpty()
                && w.m_footerNotice->text().contains(QString::fromUtf8("Корзина недоступна")), "blocked trash leaves source intact and reports error");
        require(blockedTrash.open(QIODevice::ReadOnly) && blockedTrash.readAll() == "preserve", "trash blocker not overwritten"); blockedTrash.close();
        require(QFile::remove(w.m_trash), "remove trash blocker");

        const QString dir = w.m_root + "/delete-dir";
        require(QDir().mkdir(dir), "delete directory fixture");
        QFile child(dir + "/child"); require(child.open(QIODevice::WriteOnly), "delete child fixture"); child.close();
        w.m_clipboard.replace(QStringList() << (dir + "/child"), false);
        TRASH_ENABLED = false; w.m_selection.add(dir);
        w.runMenuAction(BrowserMenu::ActDelete); require(w.m_confirm->isVisible(), "permanent delete asks confirmation");
        w.findChild<QPushButton *>("confirmNo")->click();
        require(QFileInfo(dir).isDir() && w.m_selection.isEmpty(), "cancelled deletion keeps data and deselects");
        w.m_selection.add(dir);  w.runMenuAction(BrowserMenu::ActDelete);
        w.findChild<QPushButton *>("confirmYes")->click();
        require(w.m_busy && !w.m_workOverlay->isVisible(), "permanent deletion does not show a progress overlay");
        finishWork(w);
        require(!QFileInfo(dir).exists() && w.m_clipboard.isEmpty() && w.m_selection.isEmpty(), "delete removes stale clipboard descendants");

        w.m_selection.add(source);
        w.runMenuAction(BrowserMenu::ActZip);
        require(w.m_workText->text().contains(QString::fromUtf8("Создание архива")), "zip progress distinguished");
        finishWork(w);
        require(w.m_selection.isEmpty() && QFileInfo(source + ".zip").isFile() && QFileInfo(source).exists()
                && w.m_footerNotice->text().contains(QString::fromUtf8("Создан архив")), "zip preserves source and clears selection");
        require(QFile::remove(source + ".zip") && QFile::remove(selected), "remove operation archive and selection fixture");
        TRASH_ENABLED = previousTrash;
        require(QFile::remove(source) && QFile::remove(w.m_root + "/operation-source (1).txt")
                && QFile::remove(w.m_root + "/operation-source (2).txt"), "remove operation fixtures");
        w.m_clipboard.replace({}, w.m_clipboard.isCut()); w.clearSelection(); w.load();
    }
    static void testExtractAndLogging(KobrowseWindow &w) {
        const QString system = w.m_root + "/.kobo";
        require(QDir().mkpath(system), "isolated kobo fixture");
        const QString systemSource = system + "/test-system-entry";
        QFile systemFile(systemSource);
        require(systemFile.open(QIODevice::WriteOnly) && systemFile.write("fixture") == 7, "isolated kobo archive source");
        systemFile.close();
        QString systemError, published;
        const QString systemArchive = system + "/test-system.zip";
        require(!createZipArchive(w.m_root, systemArchive, QStringList() << systemSource, systemError), "protected kobo archive denied");
        require(createZipArchive(w.m_root, systemArchive, QStringList() << systemSource, systemError, false, true), "session allows archive in kobo");
        require(!extractZipArchive(w.m_root, systemArchive, published, systemError), "protected kobo extraction denied");
        require(extractZipArchive(w.m_root, systemArchive, published, systemError, false, nullptr, true), "session allows extraction in kobo");
        require(QFileInfo(system + "/test-system-entry_1").exists(), "kobo extraction does not overwrite existing file");
        const QString source = w.m_root + "/fixture-book.txt";
        QFile file(source); require(file.open(QIODevice::WriteOnly) && file.write("fixture") == 7, "extract source fixture"); file.close();
        const QString archive = w.m_root + "/fixture-book.zip";
        QString error;
        require(createZipArchive(w.m_root, archive, QStringList() << source, error), "create UI extract fixture");
        QTreeWidgetItem item; item.setData(0, ROLE_PATH, archive); item.setData(0, ROLE_DIR, false);
        w.onItem(&item);
        finishWork(w);
        require(w.m_confirm->isVisible() && w.m_zipPreviewList->isVisible()
                && w.m_zipPreviewList->item(1)->text().contains(QStringLiteral("fixture-book.txt"))
                && w.m_confirmText->text().contains(QString::fromUtf8("7 Б")),
                "ZIP preview shows names and expanded bytes before writing");
        require(!QFileInfo(w.m_root + "/fixture-book_1.txt").exists(), "no extraction before confirmation");
        w.findChild<QPushButton *>("confirmNo")->click();
        require(!QFileInfo(w.m_root + "/fixture-book_1.txt").exists(), "cancel leaves archive untouched");
        w.onItem(&item);
        finishWork(w);
        require(w.m_confirm->geometry() == w.rect(), "ZIP preview occupies browser window");
        require(w.findChild<QPushButton *>("zipSelectNone")->x() < w.findChild<QPushButton *>("zipSelectAll")->x(),
                "ZIP clear-all is on the left and select-all is on the right");
        w.findChild<QPushButton *>("zipSelectNone")->click();
        require(!w.m_confirmYes->isEnabled(), "empty ZIP selection cannot be extracted");
        w.findChild<QPushButton *>("zipSelectAll")->click();
        require(w.m_confirmYes->isEnabled(), "selecting a ZIP entry enables extraction");
        w.findChild<QPushButton *>("confirmYes")->click();
        require(w.m_busy && w.m_zipExtract && !w.m_workTimer.isActive() && w.m_workOverlay->isVisible(),
                "extract starts in background worker and shows busy overlay immediately");
        touch(w, QEvent::TouchBegin, QPoint(1, 1)); touch(w, QEvent::TouchEnd, QPoint(1, 1));
        finishWork(w);
        require(!w.m_busy && !w.m_workOverlay->isVisible(), "extract closes busy message");
        require(QFileInfo(archive).exists(), "UI extraction preserves archive");
        require(QFileInfo(w.m_root + "/fixture-book_1.txt").exists(),
                "UI extraction publishes contents");
        QFile log(QString::fromUtf8(KOBROWSE_LOG));
        require(log.open(QIODevice::ReadOnly), "diagnostic log created");
        const QByteArray before = log.readAll(); log.close();
        require(before.contains("zip extract start") && before.contains("zip extract complete"), "extraction start and result logged");
        require(!before.contains("fixture-book"), "archive paths and filenames are not logged");
        require(saveConfig(QStringList() << "logging_enabled", QStringList() << "0"), "disable log fixture");
        klog(QString::fromUtf8("not-logged-marker"));
        require(log.open(QIODevice::ReadOnly) && log.readAll() == before, "disabled logging does not write");
        log.close();

        // Ошибки операций пишутся в отдельный kobrowse_errors.log даже при выключенном
        // логировании, а в UI показывается только краткое имя без полного пути.
        QFile::remove(QString::fromUtf8(KOBROWSE_ERROR_LOG));
        const QString brokenZip = w.m_root + "/broken-extract-fixture.zip";
        QFile broken(brokenZip);
        require(broken.open(QIODevice::WriteOnly) && broken.write("not-a-zip") == 9, "create broken zip fixture");
        broken.close();
        w.startZipExtract(brokenZip);
        finishWork(w);
        QFile errLogFile(QString::fromUtf8(KOBROWSE_ERROR_LOG));
        require(errLogFile.open(QIODevice::ReadOnly), "error log written even with logging_enabled=0");
        const QByteArray errLogAfterZip = errLogFile.readAll();
        errLogFile.close();
        require(errLogAfterZip.contains("zip extract failed") && errLogAfterZip.contains("broken-extract-fixture.zip"),
                "error log records zip extraction failure details unconditionally");
        require(log.open(QIODevice::ReadOnly) && log.readAll() == before,
                "disabled general log stays untouched during zip error");
        log.close();
        require(QFile::remove(brokenZip), "remove broken zip fixture");

        require(saveConfig(QStringList() << "logging_enabled", QStringList() << "1"), "restore log fixture");

        // При ошибке вставки UI показывает краткое имя файла без префикса /mnt/onboard,
        // kobrowse_general.log хранит только агрегат без личных имён, а kobrowse_errors.log — полный путь.
        const QString privateName = QString::fromUtf8("sensitive-name-marker-72e39.txt");
        const QString privatePath = w.m_root + "/" + privateName;
        w.m_path = w.m_root; w.load();
        w.m_clipboard.replace(QStringList() << privatePath, true);
        w.startPaste();
        require(w.m_operationInfo->isVisible()
                && w.m_operationInfo->toPlainText().contains(privateName)
                && !w.m_operationInfo->toPlainText().contains(w.m_root),
                "paste failure UI shows concise filename without raw mount path");
        require(log.open(QIODevice::ReadOnly), "read log after failed paste");
        const QByteArray afterFailedPaste = log.readAll(); log.close();
        require(afterFailedPaste.contains("paste move: completed=0 failed=1")
                && !afterFailedPaste.contains(privateName.toUtf8())
                && !afterFailedPaste.contains(privatePath.toUtf8()),
                "paste log keeps aggregate result without source name or path");
        require(errLogFile.open(QIODevice::ReadOnly)
                && errLogFile.readAll().contains(privatePath.toUtf8()),
                "separate error log records full technical path");
        errLogFile.close();
        w.m_clipboard.replace({}, false); w.m_operationInfo->hide(); w.load();
    }
    static void testSearchBrightness() {
        FakeBrightness fake;
        QWidget host; host.resize(768, 1024); host.show();
        auto *search = new SearchWindow(&host, searchHost());
        search->resize(host.size()); search->show(); QApplication::processEvents();
        search->m_edgeBrightness.setBackend(&fake);
        const QPoint edge = search->m_list->viewport()->mapTo(search, QPoint(2, 120));
        require(search->inList(edge) && edge.x() < search->width() * .13, "search gesture starts inside the left edge of results");
        const int scroll = search->m_list->verticalScrollBar()->value();
        touchSearch(*search, QEvent::TouchBegin, edge);
        touchSearch(*search, QEvent::TouchUpdate, edge - QPoint(0, 100));
        touchSearch(*search, QEvent::TouchEnd, edge - QPoint(0, 100));
        require(fake.begins == 1 && fake.saves == 1 && fake.level > 40
                && search->m_list->verticalScrollBar()->value() == scroll,
                "search edge swipe commits brightness without scrolling");
        require(search->m_deviceStatus->findChild<QLabel *>("statusBuild")->text().contains(QString::fromUtf8("Яркость:")),
                "search displays brightness feedback after release");
        touchSearch(*search, QEvent::TouchBegin, edge);
        touchSearch(*search, QEvent::TouchUpdate, edge + QPoint(0, 100));
        search->hide();
        require(fake.cancels == 1 && fake.saves == 1, "hiding search cancels an unfinished brightness gesture");
        delete search;
    }

    static void testBrightness(KobrowseWindow &w) {
        FakeBrightness fake; w.m_brightnessBackend = &fake;
        QPoint start = w.m_list->viewport()->mapTo(&w, QPoint(5, w.m_list->viewport()->height() / 2));
        start.setX(1);
        require(start.x() < w.width() * .13, "test starts at physical left edge");
        const int page = w.m_pages.index();
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start - QPoint(0, 100));
        require(fake.begins == 1 && fake.level > 40 && w.m_brightnessTracking, "edge drag adjusts brightness");
        require(w.m_deviceStatus->findChild<QLabel *>("statusBuild")->text().startsWith("#"),
                "brightness status does not change during drag");
        touch(w, QEvent::TouchEnd, start - QPoint(0, 100));
        require(fake.saves == 1 && w.m_pages.index() == page && !w.m_brightnessTracking, "release saves without turning page");
        require(w.m_deviceStatus->findChild<QLabel *>("statusBuild")->text().contains(QString::fromUtf8("Яркость:")),
                "brightness appears in top status instead of build");
        const int saved = fake.level;
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start + QPoint(0, 100));
        touch(w, QEvent::TouchCancel, start, 0);
        require(fake.cancels == 1 && fake.level == saved, "touch cancel restores brightness");
        require(w.m_deviceStatus->findChild<QLabel *>("statusBuild")->text().startsWith("#"),
                "cancel restores build status");
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start - QPoint(0, 100));
        touch(w, QEvent::TouchUpdate, start - QPoint(0, 100), 2);
        touch(w, QEvent::TouchEnd, start - QPoint(0, 100));
        require(fake.cancels == 2 && fake.level == saved && fake.saves == 1 && w.m_pages.index() == page,
                "second finger cancels without page turn or save");
        const int begins = fake.begins;
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start + QPoint(80, 0));
        touch(w, QEvent::TouchUpdate, start - QPoint(0, 120));
        touch(w, QEvent::TouchCancel, start, 0);
        require(fake.begins == begins, "horizontal intent does not alter brightness");
        fake.available = false;
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start - QPoint(0, 100));
        touch(w, QEvent::TouchEnd, start - QPoint(0, 100));
        require(fake.saves == 1 && w.m_pages.index() == page, "unavailable light does not turn page");
        fake.available = true; fake.fail = true;
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start - QPoint(0, 100));
        touch(w, QEvent::TouchEnd, start - QPoint(0, 100));
        require(fake.cancels == 3 && fake.saves == 1 && fake.level == saved, "write failure cancels");
        fake.fail = false;
        const int beforeToolbar = fake.begins;
        const QPoint toolbarPoint(1, w.m_toolbar->mapTo(&w, QPoint(0, 0)).y() + 5);
        touch(w, QEvent::TouchBegin, toolbarPoint);
        touch(w, QEvent::TouchUpdate, toolbarPoint + QPoint(0, 100));
        touch(w, QEvent::TouchCancel, toolbarPoint, 0);
        require(fake.begins == beforeToolbar, "toolbar drag does not control brightness");
        touch(w, QEvent::TouchBegin, start);
        touch(w, QEvent::TouchUpdate, start - QPoint(0, 100));
        QEvent deactivate(QEvent::ApplicationDeactivate); w.eventFilter(qApp, &deactivate);
        touch(w, QEvent::TouchEnd, start - QPoint(0, 100));
        require(fake.cancels == 4 && fake.saves == 1 && fake.level == saved, "deactivation cancels");
        w.m_brightnessBackend = &w.m_nativeBrightness;
    }
public:
    static void run(KobrowseWindow &w, const QString &homeFile) {
        w.resize(768, 1024); w.show(); QApplication::processEvents();
        ScreenTrace fixture;
        QWidget traceWidget; traceWidget.resize(40, 30);
        QPaintEvent partial(QRect(0, 0, 20, 30)), full(traceWidget.rect());
        fixture.action("action", "browser", "test-paint");
        require(fixture.fullPaint("browser-list", traceWidget, partial).isEmpty()
                && fixture.fullPaint("browser-list", traceWidget, full).contains("recent_action=test-paint")
                && fixture.fullPaint("editor-viewport", traceWidget, full).contains("recent_action=none"),
                "trace emits only full Qt coverage and attributes the right window family");
        const bool previousScreenLog = g_screenLoggingEnabled.exchange(true);
        screenTrace("action", "browser", "test-browser-action");
        const quint64 browserActionId = g_screenTrace.stamp("browser-list").id;
        screenTrace("action", "text-editor", "test-editor-action");
        require(browserActionId > 0 && g_screenTrace.stamp("settings-viewport").id == browserActionId
                && g_screenTrace.stamp("editor-viewport").id > browserActionId,
                "screen correlation shares an action within each window but not across windows");
        g_screenLoggingEnabled.store(false);
        screenTrace("action", "browser", "test-disabled-action");
        require(g_screenTrace.stamp("browser-list").id == browserActionId, "disabled screen logging does not stamp actions");
        g_screenLoggingEnabled.store(previousScreenLog);
        require(w.m_deviceStatus->height() < 50, "compact status row");
        QLabel *clock = w.m_deviceStatus->findChild<QLabel *>("statusClock");
        QLabel *batteryLabel = w.m_deviceStatus->findChild<QLabel *>("statusBattery");
        require(clock && batteryLabel && clock->font().pixelSize() == 26 && batteryLabel->font().pixelSize() == 26,
                "status labels use explicit compact font");
        QLabel *build = w.m_deviceStatus->findChild<QLabel *>("statusBuild");
        require(build && build->text().contains("local") && build->font().pixelSize() == clock->font().pixelSize(), "build identity in status row");
        QLabel *free = w.m_deviceStatus->findChild<QLabel *>("statusFree");
        require(free && !free->text().contains("--") && free->font().pixelSize() == clock->font().pixelSize(), "available storage in status row");
        DeviceStatusBar missing(nullptr, w.m_root + "/missing-power", w.m_root + "/missing-storage");
        QWidget *screenshotIcon = missing.findChild<QWidget *>("statusScreenshotIcon");
        require(screenshotIcon && screenshotIcon->isHidden(), "screenshot icon is hidden by default");
        missing.resize(768, 50); missing.show(); missing.layout()->activate();
        QLabel *testBuild = missing.findChild<QLabel *>("statusBuild");
        const QRect hiddenBuild = testBuild->geometry();
        bool screenshotMode = true;
        missing.setScreenshotProvider([&]() { return screenshotMode; });
        require(!screenshotIcon->isHidden(), "screenshot icon appears when mode is active");
        missing.layout()->activate();
        require(testBuild->geometry() == hiddenBuild, "screenshot icon does not shift status text");
        require(screenshotIcon->parentWidget()->layout()->contentsMargins().left() == 12,
                "screenshot icon has a dedicated gap from the clock");
        screenshotMode = false;
        missing.refreshScreenshot();
        require(screenshotIcon->isHidden(), "screenshot icon disappears when mode is disabled");
        require(missing.findChild<QLabel *>("statusFree")->text().contains("--"), "unavailable storage reported without bogus value");
        require(clock->font().family() == batteryLabel->font().family() && build->font().family() == clock->font().family() && !clock->styleSheet().isEmpty(),
                "status labels use the same explicit sans font and override inherited stylesheet");
        require(w.m_actions->font().pixelSize() == ptToPx(12)
                && w.m_actions->font().family() == w.m_list->font().family(), "context menu uses fixed 12pt size");
        require(w.m_deviceStatus->layout()->contentsMargins().left() == 32
                && w.m_deviceStatus->layout()->contentsMargins().right() == 32, "status edges have extra margins");
        require(w.m_pathLabel->geometry().bottom() + 1 == w.m_columnHeader->geometry().top(), "path and columns touch");
        QWidget *batteryIcon = w.m_deviceStatus->findChild<QWidget *>("statusBatteryIcon");
        require(batteryIcon && batteryIcon->size() == QSize(40, 25), "battery icon enlarged without increasing status row beyond its labels");
        QImage statusImage(w.m_deviceStatus->size(), QImage::Format_RGB32); statusImage.fill(Qt::white);
        w.m_deviceStatus->render(&statusImage);
        require(QColor(statusImage.pixel(2, statusImage.height() - 1)) == QColor(150, 150, 150), "status row has a gray separator");
        QImage header(w.m_columnHeader->size(), QImage::Format_RGB32); header.fill(Qt::white);
        w.m_columnHeader->render(&header);
        require(QColor(header.pixel(2, header.height()-1)) == QColor(150, 150, 150)
                && QColor(header.pixel(2, header.height()-2)) == QColor(150, 150, 150)
                && QColor(header.pixel(2, header.height()-3)) == QColor(Qt::white), "header ends with one 2px gray line");
        for (QPushButton *button : w.m_sortButtons)
            require(button->focusPolicy() == Qt::NoFocus && button->styleSheet().contains("border:none"), "sort buttons do not acquire focus or draw borders");
        require(w.m_sortButtons[0]->text() == QString::fromUtf8("↑  Название")
                && w.m_sortButtons[1]->text() == QString::fromUtf8("Дата")
                && w.m_sortButtons[2]->text() == QString::fromUtf8("Размер"), "headers show labels and left-aligned active arrow");
        require(w.m_sortButtons[0]->font().pixelSize() == qRound(qMax(10, clock->font().pixelSize() * 3 / 4) * 1.5)
                && w.m_sortButtons[0]->styleSheet().contains("text-align:left")
                && w.m_sortButtons[0]->styleSheet().contains("padding-right:8px"), "header font enlarged 1.5 times with larger side padding");
        require(w.m_sortButtons[1]->styleSheet().contains("text-align:left")
                && w.m_sortButtons[1]->styleSheet().contains("padding-left:3px")
                && w.m_sortButtons[2]->styleSheet().contains("text-align:right")
                && w.m_sortButtons[2]->styleSheet().contains("padding-right:3px"),
                "date and size headers stand exactly over their values");
        require(LIST_DETAIL_PX == ptToPx(8.5 * .75 - .5), "date and size use three quarters of the default list size minus half a point");
        require(w.m_pages.count() > 0 && !w.m_pageTimer.isActive(), "visible load paginates before a deferred repaint");
        for (int n = 1; n < 3; ++n) {
            const QString widest = QString::fromUtf8("↓  ") + (n == 1 ? QString::fromUtf8("Дата") : QString::fromUtf8("Размер"));
            require(QFontMetrics(w.m_sortButtons[n]->font()).width(widest) + 18 <= w.m_sortButtons[n]->width(),
                    "active column label and arrow fit with padding");
        }
        require(w.m_footerLine->styleSheet().contains("background:black"), "footer separator is black");
        require(w.m_pageLabel->font().family() == clock->font().family()
                && w.m_countLabel->font().family() == clock->font().family(), "footer uses status Avenir family");
        const QStringList iconNames = QStringList() << QString::fromUtf8("Домашняя папка")
            << QString::fromUtf8("Открыть корзину") << QString::fromUtf8("Поиск") << QString::fromUtf8("Настройки");
        for (const QString &name : iconNames) {
            QPushButton *control = nullptr;
            for (QPushButton *candidate : w.m_toolbar->findChildren<QPushButton *>())
                if (candidate->accessibleName() == name) { control = candidate; break; }
            require(control, "toolbar icon exists");
            QImage before(control->size(), QImage::Format_RGB32); before.fill(Qt::white); control->render(&before);
            control->setDown(true);
            QImage pressed(control->size(), QImage::Format_RGB32); pressed.fill(Qt::white); control->render(&pressed);
            control->setDown(false);
            require(before == pressed, "toolbar icon does not invert background on press");
        }
        QPushButton *homeButton = nullptr;
        for (QPushButton *candidate : w.m_toolbar->findChildren<QPushButton *>())
            if (candidate->accessibleName() == QString::fromUtf8("Домашняя папка")) homeButton = candidate;
        require(homeButton, "home button exists");
        QImage homeIcon(homeButton->size(), QImage::Format_RGB32); homeIcon.fill(Qt::white); homeButton->render(&homeIcon);
        QImage trashIcon(w.m_trashButton->size(), QImage::Format_RGB32); trashIcon.fill(Qt::white); w.m_trashButton->render(&trashIcon);
        int homeTop = homeIcon.height(), homeBottom = -1, trashTop = trashIcon.height(), trashBottom = -1;
        for (int y = 0; y < homeIcon.height(); ++y) for (int x = 0; x < homeIcon.width(); ++x) {
            if (QColor(homeIcon.pixel(x, y)).lightness() < 100) { homeTop = qMin(homeTop, y); homeBottom = qMax(homeBottom, y); }
            if (QColor(trashIcon.pixel(x, y)).lightness() < 100) { trashTop = qMin(trashTop, y); trashBottom = qMax(trashBottom, y); }
        }
        require(trashBottom - trashTop >= (homeBottom - homeTop) * 9 / 10, "trash icon height matches other toolbar icons");
        require(qAbs((trashTop + trashBottom) - (homeTop + homeBottom)) <= 6, "trash icon vertically aligned");
        const int baseIconSize = qRound(w.m_trashButton->width() * 1.08);
        const int enlargedIconSize = qRound(w.m_trashButton->width() * 1.08 * 1.18);
        const qreal referenceWidth = chromeOutlineWidth() * baseIconSize / 24.0;
        const qreal enlargedWidth = chromeOutlineWidth(baseIconSize / qreal(enlargedIconSize)) * enlargedIconSize / 24.0;
        require(qAbs(referenceWidth - enlargedWidth) < 0.001, "enlarged trash outline matches search outline in screen pixels");
        require(sleepRecoveryAllowed(true, false, false, false, false), "restore only when native views clear");
        require(!sleepRecoveryAllowed(false, false, false, false, false)
            && !sleepRecoveryAllowed(true, true, false, false, false)
            && !sleepRecoveryAllowed(true, false, true, false, false)
            && !sleepRecoveryAllowed(true, false, false, true, false)
            && !sleepRecoveryAllowed(true, false, false, false, true), "sleep, PIN, USB and missing APIs block restore");
        QLabel *settingsTitle = w.findChild<QLabel *>("settingsTitle");
        QPushButton *exitButton = w.findChild<QPushButton *>("exitKobrowse");
        require(settingsTitle && settingsTitle->font().family() == "Georgia", "settings title requests Georgia");
        require(exitButton && exitButton->font().family() == "Georgia", "exit button requests Georgia");
        require(w.m_emptyTrashButton && w.m_emptyTrashButton->font().family() == KobrowseFonts::avenirFont().family()
                && w.m_emptyTrashButton->font().family() == clock->font().family(),
                "empty trash button uses Avenir UI font instead of CJK fallback");
        {
            const QStringList koboFamilies = QStringList()
                << QString::fromUtf8("Kobo")
                << QString::fromUtf8("AR UDJingxihei")
                << QString::fromUtf8("Avenir")
                << QString::fromUtf8("Avenir Next")
                << QString::fromUtf8("Georgia")
                << QString::fromUtf8("IBM Plex Sans")
                << QString::fromUtf8("KBJ-UDKakugo Pr6N M")
                << QString::fromUtf8("KBJ-TsukuMin Pr6N RB")
                << QString::fromUtf8("Kobo Nickel")
                << QString::fromUtf8("OpenDyslexic")
                << QString::fromUtf8("Rakuten Sans UI App")
                << QString::fromUtf8("Rakuten Serif App")
                << QString::fromUtf8("Amasis")
                << QString::fromUtf8("Gothic MB101")
                << QString::fromUtf8("Ryumin");
            require(KobrowseFonts::preferredAvenirFamily(QStringList() << "Avenir" << "avenir next") == "avenir next"
                    && KobrowseFonts::preferredAvenirFamily(QStringList() << "Avenir") == "Avenir"
                    && KobrowseFonts::preferredAvenirFamily(QStringList() << "Georgia").isEmpty(),
                    "font preference is independent of enumeration order and falls back to the UI font");
            const QStringList filtered = KobrowseFonts::filterSelectableListFonts(
                koboFamilies, [](const QString &) { return false; });
            const QStringList expected = QStringList()
                << QString::fromUtf8("Avenir Next")
                << QString::fromUtf8("Georgia")
                << QString::fromUtf8("IBM Plex Sans");
            require(filtered == expected,
                    "Kobo font list hides duplicates, CJK fallbacks and non-Cyrillic system fonts");
        }
        const QString pathBeforeSleep = w.m_path; w.hide(); w.show();
        require(w.m_path == pathBeforeSleep, "hide and restore preserves browsing state");
        // The public input-method probe must retain the built-in keyboard when
        // offscreen Qt has no visible input method, without losing text/cursor.
        SearchWindow *input = new SearchWindow(&w, searchHost());
        int submits = 0;
        input->startRename(QString::fromUtf8("Имя"), [&submits](const QString &value) -> QString {
            ++submits; return value == QString::fromUtf8("Тест") ? QString::fromUtf8("Проверка") : QString::fromUtf8("Ошибка");
        }, QString::fromUtf8("Создать папку"));
        input->resize(768, 1024); input->show(); QApplication::processEvents();
        require(input->objectName() == "nameInputOverlay" && input->m_list->isHidden(), "name entry is a separate shaded mode without search results");
        require(input->m_title->mapTo(input, QPoint()).y() > input->height() / 4, "name entry controls sit above keyboard, not at top");
        require(input->m_closeBtn->mapTo(input, QPoint()).y() < input->m_nativeField->mapTo(input, QPoint()).y(),
                "close button is in the form header above the input");
        require(input->m_backspaceBtn->property("role").toString() == "ClearInput" && input->m_backspaceBtn->isVisible()
                && input->m_backspaceBtn->mapTo(input, QPoint()).y() >= input->m_nativeField->mapTo(input, QPoint()).y(),
                "backspace with fallback keyboard icon is beside the field");
        require(input->m_entryPanel->testAttribute(Qt::WA_StyledBackground)
                && input->m_entryPanel->styleSheet().contains("background:#fff")
                && input->m_nativeField->styleSheet().contains("background:#fff"),
                "name panel and input have opaque backgrounds");
        require(input->m_msg->parentWidget() == input->m_entryPanel
                && input->layout()->spacing() == 0 && input->m_entryPanel->layout()->contentsMargins().left() >= 10
                && input->m_entryPanel->styleSheet().contains("border:2px solid"),
                "error message and margins are inside bordered opaque form");
        require(input->m_nativeField->font().pixelSize() == ptToPx(12) && input->m_nativeField->height() >= 56
                && input->m_backspaceBtn->width() >= 56 && input->m_closeBtn->width() >= 56,
                "name field uses twelve points and enlarged controls");
        QImage panelImage(input->m_entryPanel->size(), QImage::Format_ARGB32); panelImage.fill(Qt::transparent);
        input->m_entryPanel->render(&panelImage);
        require(QColor::fromRgba(panelImage.pixel(5, 5)).alpha() == 255
                && QColor::fromRgba(panelImage.pixel(5, 5)).lightness() > 240, "form margin renders opaque white");
        require(!input->m_inputPending && !input->m_systemInput && input->m_kbBox->isVisible()
                && !input->m_nativeField->isVisible(), "name input opens directly with the built-in keyboard");
        input->m_field->setText(QString::fromUtf8("Тест")); input->setCursorPos(2);
        input->beginInputProbe(); QApplication::processEvents();
        bool hasAction = false;
        for (QPushButton *button : input->m_btns)
            if (button->property("role").toString() == "Ret" && button->property("returnAction").toString() == "confirm"
                && button->accessibleName() == QString::fromUtf8("Готово")) hasAction = true;
        require(hasAction, "fallback name input uses action label");
        require(input->m_field->font().pixelSize() == ptToPx(12) && input->m_field->height() >= 56
                && input->m_backspaceBtn->height() == input->m_field->height(), "fallback keeps name font and enlarged controls");
        require(input->m_title->font().family() == "Georgia", "name title uses Georgia");
        require(input->m_nativeField->font().family() == (LIST_FONT.isEmpty() ? input->font().family() : LIST_FONT), "name field uses selected list font");
        require(!input->m_inputPending && !input->m_systemInput && input->m_kbBox->isVisible()
                && input->m_field->text() == QString::fromUtf8("Тест") && input->cursorPos() == 2,
                "reopening the built-in keyboard preserves text and cursor");
        input->m_backspaceBtn->click();
        require(input->m_field->text().isEmpty() && input->cursorPos() == 0,
                "clear empties fallback field");
        for (int language : {0, 1}) {
            input->setLayoutIndex(language);
            QApplication::processEvents();
            input->m_field->setText(QString()); input->setCursorPos(0);
            int hints = 0;
            QPushButton *zero = nullptr;
            for (QPushButton *button : input->m_btns) {
                require(button->property("role").toString() != "Digit", "language layout has no separate digit row");
                const QString digit = button->property("holdDigit").toString();
                if (digit.size() == 1 && digit.at(0).isDigit()) ++hints;
                if (digit == "0") zero = button;
            }
            require(hints == 10 && zero && zero->text() == (language ? QStringLiteral("p") : QString::fromUtf8("х")),
                    "zero belongs to P or Х, with exactly ten digit hints");
            const QPoint key = zero->mapTo(input, zero->rect().center());
            touchSearch(*input, QEvent::TouchBegin, key);
            require(input->m_longTimer.isActive(), "digit shortcut arms long press");
            QMetaObject::invokeMethod(&input->m_longTimer, "timeout", Qt::DirectConnection);
            touchSearch(*input, QEvent::TouchEnd, key);
            require(input->m_field->text() == "0", "held key types just the digit, not the letter on release");
        }
        input->setLayoutIndex(0);
        QApplication::processEvents();
        QPushButton *softSign = nullptr;
        for (QPushButton *button : input->m_btns) {
            if (button->text() == QString::fromUtf8("ь")) softSign = button;
            if (button->text() == QString::fromUtf8("т"))
                require(!button->property("holdDigit").isValid(), "т has no hard-sign shortcut");
        }
        require(softSign && softSign->property("holdDigit").toString() == QString::fromUtf8("ъ"),
                "Ъ shortcut belongs to ь, not to the adjacent key");
        for (int shift : {0, 1, 2}) {
            input->m_shift = shift;
            input->updateKeys();
            input->m_field->setText(QString()); input->setCursorPos(0);
            input->onLongPress(softSign);
            const QString expected = QString::fromUtf8(shift ? "Ъ" : "ъ");
            require(softSign->property("holdDigit").toString() == expected && input->m_field->text() == expected,
                    "hard sign hint and long press follow the shift state");
        }
        input->m_shift = 0;
        input->updateKeys();
        const auto tapLayoutKey = [&](const QString &role) {
            for (QPushButton *button : input->m_btns) {
                if (button->property("role").toString() != role) continue;
                input->onKeyClick(button);
                QApplication::processEvents();
                return;
            }
            require(false, "expected keyboard layout key");
        };
        input->setLayoutIndex(0);
        tapLayoutKey("Lang"); require(input->m_layout == 1, "globe switches RU to EN");
        tapLayoutKey("Symbols"); require(input->m_layout == 2, "?123 opens first symbol page");
        tapLayoutKey("More"); require(input->m_layout == 3, "more opens second symbol page");
        tapLayoutKey("Symbols"); require(input->m_layout == 2, "?123 returns to first symbol page");
        tapLayoutKey("ABC"); require(input->m_layout == 1 && g_keyboardSession.layout() == 1, "ABC restores last language in session");
        input->setLayoutIndex(0);
        input->m_field->setText(QString::fromUtf8("A😀B")); input->setCursorPos(3); input->backspace();
        require(input->m_field->text() == "AB" && input->cursorPos() == 1, "fallback backspace removes full Unicode grapheme");
        input->insertText(QString::fromUtf8("private-input-marker"));
        input->m_field->setText(QString::fromUtf8("private-query-marker")); input->doSearch();
        QFile privateLog(QString::fromUtf8(KOBROWSE_LOG));
        require(privateLog.open(QIODevice::ReadOnly), "read privacy log fixture");
        const QByteArray logData = privateLog.readAll(); privateLog.close();
        require(!logData.contains("nickel-keyboard: API symbols missing")
                && !logData.contains("private-input-marker") && !logData.contains("private-query-marker"),
                "built-in keyboard does not probe Nickel or log typed input or queries");
        input->m_field->setText(QString::fromUtf8("Тест"));
        input->submitInput(); input->submitInput();
        require(submits == 1 && input->isVisible(), "duplicate submit in one event is suppressed");
        QApplication::processEvents(); input->submitInput();
        require(submits == 2 && input->isVisible(), "subsequent submit is allowed");

        // Exercise the SearchWindow hide/show path used by sleep while its
        // built-in keyboard is active. PIN and USB must keep the window hidden;
        // once clear, the input probe may run again without losing text/cursor.
        input->m_field->setText(QString::fromUtf8("sleep-keyboard-fixture"));
        input->setCursorPos(6);
        require(input->m_kbBox->isVisible() && !input->m_inputPending
                && !input->m_systemInput && !input->m_nativeActive,
                "fallback keyboard is active before simulated sleep");
        SleepViewState keyboardState(true, false, false, false, false);
        SleepLifecycle keyboardLife([&keyboardState]() { return keyboardState; });
        keyboardLife.attach(input, 1);
        require(QMetaObject::invokeMethod(&keyboardLife, "aboutToSleep", Qt::DirectConnection)
                && keyboardLife.pending() && input->isHidden(),
                "sleep hides search with fallback keyboard");
        keyboardState.pin = true;
        require(QMetaObject::invokeMethod(&keyboardLife, "tryRestore", Qt::DirectConnection)
                && keyboardLife.pending() && input->isHidden(),
                "PIN keeps keyboard search hidden");
        keyboardState.pin = false; keyboardState.usb = true;
        require(QMetaObject::invokeMethod(&keyboardLife, "tryRestore", Qt::DirectConnection)
                && keyboardLife.pending() && input->isHidden(),
                "USB keeps keyboard search hidden");
        keyboardState.usb = false;
        require(QMetaObject::invokeMethod(&keyboardLife, "tryRestore", Qt::DirectConnection)
                && !keyboardLife.pending() && input->isVisible(),
                "search restores after simulated sleep, PIN and USB clear");
        if (input->m_inputPending) input->finishInputProbe();
        require(input->m_kbBox->isVisible() && input->m_field->text() == QString::fromUtf8("sleep-keyboard-fixture")
                && input->cursorPos() == 6,
                "reopened fallback keyboard preserves text and cursor");
        delete input;
        const QString renamePath = w.m_root + "/cancel-rename-fixture.epub";
        QFile renameFixture(renamePath); require(renameFixture.open(QIODevice::WriteOnly), "rename cancellation fixture"); renameFixture.close();
        w.m_selection.add(renamePath);
        w.startRename();
        require(g_search && !w.m_selection.isEmpty(), "rename form opened for marked entry");
        require(g_search->cursorPos() == QString("cancel-rename-fixture").size()
                && g_search->m_kbBox->isVisible() && !g_search->m_nativeField->isVisible(),
                "rename cursor starts before extension in the built-in input");
        QPointer<SearchWindow> cancelledForm(g_search); g_search->m_closeBtn->click();
        require(w.m_selection.isEmpty() && w.m_selection.ordered().isEmpty() && QFileInfo(renamePath).exists(),
                "closing rename cancels selection without changing file");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        require(cancelledForm.isNull(), "cancelled form destroyed"); QFile::remove(renamePath);
        testFolderIcons(w); testRowSeparators(w); testNames(w); testPathLabel(w); testFooter(w); testOperationDetails(w); testMoveConflictChoices(w); testCancellablePaste(w); testUsbStopsPaste(); testSleepStopsPaste(); testPasteAfterUsbClosure(); testCancellableZipCreate(w); testUsbStopsZipCreate(); testSleepStopsZipCreate(); testCancellableZipExtract(w); testLifecycleStopsZipExtract(false); testLifecycleStopsZipExtract(true); testTouchFeedback(w);
        require(w.m_sortButtons.size() == 3 && w.m_sortButtons[0]->text().contains(QString::fromUtf8("↑")), "default sort header");
        const QPoint sortTap = w.m_sortButtons[1]->mapTo(&w, w.m_sortButtons[1]->rect().center());
        touch(w, QEvent::TouchBegin, sortTap); touch(w, QEvent::TouchEnd, sortTap); QApplication::processEvents();
        require(w.m_sort == SortDate && w.m_sortAscending && w.m_sortButtons[1]->text().contains(QString::fromUtf8("↑")), "touch sorts by date");
        w.m_sortButtons[1]->click(); require(!w.m_sortAscending && w.m_sortButtons[1]->text().contains(QString::fromUtf8("↓")), "sort direction reversed");
        QStringList previousDirs;
        for (int i = 0; i < w.m_list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = w.m_list->topLevelItem(i);
            if (item->data(0, ROLE_DIR).toBool() && !item->data(0, ROLE_PARENT).toBool())
                previousDirs << item->data(0, ROLE_PATH).toString();
        }
        std::sort(previousDirs.begin(), previousDirs.end(), [](const QString &a, const QString &b) {
            return browserEntryLess(QFileInfo(a), QFileInfo(b));
        });
        w.m_sortButtons[2]->click(); require(w.m_sort == SortSize && w.m_sortAscending, "size column sorts");
        for (int direction = 0; direction < 2; ++direction) {
            QStringList dirs;
            for (int i = 0; i < w.m_list->topLevelItemCount(); ++i) {
                QTreeWidgetItem *item = w.m_list->topLevelItem(i);
                if (item->data(0, ROLE_DIR).toBool() && !item->data(0, ROLE_PARENT).toBool()) {
                    dirs << item->data(0, ROLE_PATH).toString();
                    require(item->data(0, ROLE_SIZE).toString().isEmpty(), "directory size blank");
                }
            }
            require(dirs == previousDirs, "size sort always uses ascending directory names");
            w.m_sortButtons[2]->click();
        }
        w.m_sortButtons[0]->click(); require(w.m_sort == SortName && w.m_sortAscending, "name column sorts");
        w.m_menuRequested = true; w.updateActions();
        const int compactMenuWidth = w.m_actions->width();
        w.m_restoreFolderPicker = true; w.updateActions();
        const int restorePickerWidth = w.m_actions->width();
        w.m_restoreFolderPicker = false; w.updateActions();
        require(compactMenuWidth < restorePickerWidth,
                "context menu width adapts dynamically to its actual visible items");
        {
            const QFont savedMenuFont = w.m_actions->font();
            QFont widerMenuFont = savedMenuFont;
            widerMenuFont.setPixelSize(savedMenuFont.pixelSize() + 14);
            w.m_actions->setFont(widerMenuFont);
            w.updateActions();
            require(w.m_actions->width() > compactMenuWidth,
                    "context menu width adapts dynamically to font metrics");
            w.m_actions->setFont(savedMenuFont);
            w.updateActions();
        }
        bool mkdirShown = false;
        for (int n = 0; n < w.m_actions->topLevelItemCount(); ++n)
            if (w.m_actions->topLevelItem(n)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActMkdir
                && (w.m_actions->topLevelItem(n)->flags() & Qt::ItemIsEnabled)) mkdirShown = true;
        require(mkdirShown, "empty selection menu offers create folder"); w.clearSelection();
        const QPoint blank = w.m_list->viewport()->mapTo(&w, QPoint(w.m_list->viewport()->width() - 8, w.m_list->viewport()->height() - 8));
        if (!w.m_list->itemAt(w.m_list->viewport()->mapFrom(&w, blank))) {
            touch(w, QEvent::TouchBegin, blank);
            require(w.m_holdBlank && w.m_holdTimer.isActive(), "long press on blank works without clipboard");
            w.m_holdTimer.stop(); QMetaObject::invokeMethod(&w.m_holdTimer, "timeout", Qt::DirectConnection);
            require(w.m_actions->isVisible(), "blank long press opens action menu");
            require(w.m_actions->y() >= w.m_pathLabel->mapTo(&w, QPoint(0, w.m_pathLabel->height())).y(), "action menu starts below address");
            QTreeWidgetItem folderProbe;
            folderProbe.setData(0, ROLE_DIR, true);
            folderProbe.setData(0, ROLE_PATH, w.m_root + "/.adds");
            const QString before = w.m_path;
            w.onItem(&folderProbe);
            require(w.m_path == before && w.m_actions->isVisible(), "empty context menu blocks folder navigation");
            touch(w, QEvent::TouchEnd, blank); w.clearSelection();
        }
        const QString folder = w.m_root + "/.adds";
        w.m_selection.add(folder); w.m_menuRequested = true; w.updateActions();
        require(w.m_actions->topLevelItemCount() >= 10, "folder actions shown");
        require(w.m_actions->topLevelItem(0)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActHome
            && w.m_actions->topLevelItem(0)->text(0) == QString::fromUtf8("Сделать домашней")
            && !(w.m_actions->topLevelItem(1)->flags() & Qt::ItemIsEnabled)
            && w.m_actions->topLevelItem(2)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActMkdir
            && w.m_actions->topLevelItem(3)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActCreateText
            && w.m_actions->topLevelItem(3)->text(0) == QString::fromUtf8("Создать файл")
            && !(w.m_actions->topLevelItem(4)->flags() & Qt::ItemIsEnabled)
            && w.m_actions->topLevelItem(5)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActCut
            && w.m_actions->topLevelItem(6)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActCopy
            && !(w.m_actions->topLevelItem(7)->flags() & Qt::ItemIsEnabled)
            && w.m_actions->topLevelItem(8)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActZip,
            "Сделать домашней sits at very top with separator, followed by create folder/file and selected actions");
        w.m_clipboard.replace(QStringList() << (w.m_root + "/.adds/archive-source"), w.m_clipboard.isCut()); w.updateActions();
        require(w.m_actions->topLevelItem(0)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActHome
            && !(w.m_actions->topLevelItem(1)->flags() & Qt::ItemIsEnabled)
            && w.m_actions->topLevelItem(2)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActMkdir
            && w.m_actions->topLevelItem(3)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActCreateText
            && w.m_actions->topLevelItem(7)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActPaste
            && !(w.m_actions->topLevelItem(8)->flags() & Qt::ItemIsEnabled),
            "Сделать домашней remains at very top with clipboard");
        w.m_selection.add(w.m_root + "/.adds/archive-source"); w.updateActions();
        require(w.m_actions->topLevelItem(0)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActMkdir
            && w.m_actions->topLevelItem(1)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActCreateText
            && w.m_actions->topLevelItem(3)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActCut,
            "create folder and create file are first for multiple selections");
        w.m_path = w.m_root + "/.adds"; w.updateActions();
        require(w.m_actions->topLevelItem(0)->data(0, Qt::UserRole).toInt() == BrowserMenu::ActCut,
            "protected current directory does not offer create folder or create text file");
        w.m_path = w.m_root;
        w.m_clipboard.replace({}, w.m_clipboard.isCut()); w.clearSelection();
        testSelection(w);
        testFileDates(w);
        testBrowserIoBudget(w); testSwipeWrap(w);
        testBrightness(w); testSearchBrightness();
        testExtractAndLogging(w);
        testHiddenSystemDirectories(w);
        testTrashRestore(w);
        testTrashRestorePartialFailure(w);
        testLegacyTrashPicker(w);
        testFileOperations(w);
        const QString outsideClipFile = w.m_root + "/outside-clip-source.txt";
        QFile outsideClip(outsideClipFile);
        require(outsideClip.open(QIODevice::WriteOnly) && outsideClip.write("outside") == 7,
                "outside clipboard fixture");
        outsideClip.close();
        w.m_clipboard.replace(QStringList() << outsideClipFile, false);
        w.openTrash(); QApplication::processEvents();
        require(w.m_emptyTrashButton->isVisible(), "empty trash button appears in trash");
        const QString trashBook = w.m_trash + "/trashed-book.epub";
        const QString trashZip = w.m_trash + "/trashed-archive.zip";
        const QString trashNestedDir = w.m_trash + "/trashed-folder";
        const QString trashNestedBook = trashNestedDir + "/inside.epub";
        QFile tb(trashBook), tz(trashZip), tnb(trashNestedBook);
        require(QDir().mkpath(trashNestedDir)
                && tb.open(QIODevice::WriteOnly) && tb.write("epub") == 4
                && tz.open(QIODevice::WriteOnly) && tz.write("PK\x05\x06" + QByteArray(18, '\0')) == 22
                && tnb.open(QIODevice::WriteOnly) && tnb.write("nested") == 6,
                "trash isolation fixtures");
        tb.close(); tz.close(); tnb.close();
        w.load();
        QTreeWidgetItem *bookRow = nullptr, *zipRow = nullptr, *dirRow = nullptr;
        for (int i = 0; i < w.m_list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *it = w.m_list->topLevelItem(i);
            const QString p = it->data(0, ROLE_PATH).toString();
            if (p == trashBook) bookRow = it;
            else if (p == trashZip) zipRow = it;
            else if (p == trashNestedDir) dirRow = it;
        }
        require(bookRow && zipRow && dirRow, "trash rows loaded");
        w.onItem(bookRow);
        require(w.isVisible() && w.m_path == w.m_trash
                && w.m_footerNotice->text().contains(QString::fromUtf8("недоступны")),
                "opening book inside trash is blocked");
        w.onItem(zipRow);
        require(!w.m_confirm->isVisible() && w.m_pendingZip.isEmpty()
                && w.m_footerNotice->text().contains(QString::fromUtf8("недоступны")),
                "extracting zip inside trash is blocked without confirmation dialog");
        const QString previewPath = w.m_trash + "/trash-preview.txt";
        QFile previewFile(previewPath);
        require(previewFile.open(QIODevice::WriteOnly) && previewFile.write("read only") == 9,
                "create trash text preview fixture");
        previewFile.close();
        w.openFile(previewPath);
        require(g_editor && g_editor->m_readOnly && !g_editor->m_editBtn->isVisible(),
                "trash text opens read-only with no edit button");
        g_editor->close();
        require(QFile::remove(previewPath), "remove trash text fixture");
        w.m_selection.add(trashBook);
        w.m_menuRequested = true; w.updateActions();
        bool hasRestore = false, hasDelete = false, hasInfo = false, hasForbiddenInTrash = false;
        for (int i = 0; i < w.m_actions->topLevelItemCount(); ++i) {
            const int act = w.m_actions->topLevelItem(i)->data(0, Qt::UserRole).toInt();
            if (!(w.m_actions->topLevelItem(i)->flags() & Qt::ItemIsEnabled)) continue;
            if (act == BrowserMenu::ActRestore) hasRestore = true;
            else if (act == BrowserMenu::ActDelete) hasDelete = true;
            else if (act == BrowserMenu::ActTrashInfo) hasInfo = true;
            else if (act != BrowserMenu::ActClose) hasForbiddenInTrash = true;
        }
        require(hasRestore && hasDelete && hasInfo && !hasForbiddenInTrash,
                "trash context menu hides cut, copy, paste, zip, rename, mkdir, and home");
        w.toClipboard(false);
        require(w.m_clipboard.paths() == (QStringList() << outsideClipFile),
                "copy from trash is refused and preserves existing clipboard");
        w.m_selection.add(trashBook);
        w.toClipboard(true);
        require(w.m_clipboard.paths() == (QStringList() << outsideClipFile),
                "cut from trash is refused and preserves existing clipboard");
        w.pasteWork();
        require(!QFileInfo(w.m_trash + "/outside-clip-source.txt").exists()
                && w.m_footerNotice->text().contains(QString::fromUtf8("Сюда вставлять нельзя")),
                "pasting into trash root is blocked");
        // Вход в удалённую папку внутри корзины сохраняется, но операции с файлами там тоже запрещены.
        w.onItem(dirRow);
        require(w.m_path == trashNestedDir, "entering subfolder inside trash still works");
        QTreeWidgetItem *nestedBookRow = nullptr, *parentRow = nullptr;
        for (int i = 0; i < w.m_list->topLevelItemCount(); ++i) {
            QTreeWidgetItem *it = w.m_list->topLevelItem(i);
            if (it->data(0, ROLE_PARENT).toBool()) parentRow = it;
            else if (it->data(0, ROLE_PATH).toString() == trashNestedBook) nestedBookRow = it;
        }
        require(parentRow && nestedBookRow, "nested trash folder shows parent row and child file");
        w.onItem(nestedBookRow);
        require(w.isVisible() && w.m_path == trashNestedDir
                && w.m_footerNotice->text().contains(QString::fromUtf8("недоступны")),
                "opening book inside nested trash folder is blocked");
        w.pasteWork();
        require(!QFileInfo(trashNestedDir + "/outside-clip-source.txt").exists(),
                "pasting into nested trash folder is blocked");
        w.onItem(parentRow);
        require(w.m_path == w.m_trash, "parent row inside nested trash folder navigates back to trash root");
        w.m_clipboard.replace({}, w.m_clipboard.isCut());
        require(QFile::remove(outsideClipFile) && QFile::remove(trashBook) && QFile::remove(trashZip)
                && removeTreeNoFollow(w.m_root, trashNestedDir),
                "remove trash isolation fixtures");
        {
            // Открытое окно поиска при сигнале USB синхронно сбрасывает нативную
            // клавиатуру до DeferredDelete и не пишет в kobrowse_general.log во время umount.
            QWidget usbHost; usbHost.resize(768, 1024); usbHost.show();
            SearchWindow *usbSearch = new SearchWindow(&usbHost, searchHost());
            g_search = usbSearch;
            usbSearch->show(); QApplication::processEvents();
            QPointer<SearchWindow> searchGuard(usbSearch);
            require(saveConfig(QStringList() << "logging_enabled", QStringList() << "1"),
                    "enable general logging before USB search teardown test");
            QFile::remove(QString::fromUtf8(KOBROWSE_LOG));
            closeForLifecycle(true);
            require(!g_search && (!searchGuard || !usbSearch->m_nativeActive),
                    "USB signal closes SearchWindow and tears down keyboard synchronously before DeferredDelete");
            require(!QFileInfo(QString::fromUtf8(KOBROWSE_LOG)).exists(),
                    "USB signal teardown suppresses disk log writes while /mnt/onboard unmounts");
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            require(searchGuard.isNull(), "SearchWindow destroyed cleanly after USB closure");
            require(saveConfig(QStringList() << "logging_enabled", QStringList() << "0"),
                    "restore general logging flag after USB search teardown test");
        }
        w.startCreateFolder();
        require(g_search == nullptr, "startCreateFolder inside trash is refused");
        w.openTrash(); QApplication::processEvents();
        const QString trashFixture = w.m_trash + "/only-fixture";
        QFile trashFile(trashFixture); require(trashFile.open(QIODevice::WriteOnly), "trash fixture"); trashFile.close();
        w.m_emptyTrashButton->click(); require(w.m_confirm->isVisible(), "empty trash asks for confirmation");
        w.findChild<QPushButton *>("confirmNo")->click(); require(QFileInfo(trashFixture).exists(), "cancel keeps trash");
        w.m_emptyTrashButton->click(); w.findChild<QPushButton *>("confirmYes")->click();
        require(w.m_busy && !w.m_workOverlay->isVisible(), "empty trash does not show a progress overlay");
        w.m_workTimer.stop(); QMetaObject::invokeMethod(&w.m_workTimer, "timeout", Qt::DirectConnection);
        require(!QFileInfo(trashFixture).exists(), "confirmed empty trash removes fixture");
        require(w.m_footerNotice->text().contains(QString::fromUtf8("Удалено:")), "deletion result is reported in footer");
        w.m_trashButton->click(); QApplication::processEvents();
        require(w.m_path == w.m_root && !w.m_emptyTrashButton->isVisible(), "trash icon closes trash and returns to folder");
        {
            // Интерактивное создание папки через submitInput() закрывает форму без
            // синхронного reset() нативной клавиатуры (объект уничтожается на DeferredDelete).
            const QString createdDir = w.m_root + "/mkdir-submit-fixture";
            removeTreeNoFollow(w.m_root, createdDir);
            w.startCreateFolder();
            require(g_search != nullptr, "startCreateFolder opens NameInputWindow");
            QPointer<SearchWindow> mkdirForm(g_search);
            QPointer<NativeKeyboard> mkdirKeyboard(g_search->m_nativeKeyboard);
            g_search->m_field->setText("mkdir-submit-fixture");
            g_search->m_nativeKeyboard->submitted();
            require(QFileInfo(createdDir).isDir() && g_search == nullptr
                    && !mkdirForm.isNull() && !mkdirForm->isVisible() && !mkdirKeyboard.isNull(),
                    "folder creation hides NameInputWindow without destroying keyboard before DeferredDelete");
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            require(mkdirForm.isNull() && mkdirKeyboard.isNull(),
                    "NameInputWindow and NativeKeyboard destroyed cleanly on DeferredDelete");
            require(removeTreeNoFollow(w.m_root, createdDir), "remove mkdir-submit-fixture");
        }
        require(saveConfig(QStringList() << "list_pt" << "long_tap_ms", QStringList() << "20" << "1200"), "legacy settings fixture");
        loadConfig(); require(LIST_PX == ptToPx(14) && LIST_DETAIL_PX == ptToPx(14 * .75 - .5)
                              && LONG_TAP_MS == 700, "legacy settings bounded and detail font scales");
        w.showSettings(true); QApplication::processEvents();
        w.stepSetting(row("show_hidden"), 1);
        QJsonObject preserved; require(configRead(preserved, false), "read json settings");
        require(configValue(preserved, "list_pt").toString() == "20"
                && configValue(preserved, "long_tap_ms").toString() == "1200", "unrelated edit preserves legacy values");
        w.stepSetting(row("show_hidden"), 1); w.showSettings(false);
        require(saveConfig(QStringList() << "list_pt" << "long_tap_ms", QStringList() << "8.5" << "450"), "restore default fixture");
        loadConfig();
        require(saveConfig(QStringList() << "logging_enabled" << "sleep_logging_enabled",
                           QStringList() << "1" << "0"), "seed independent logging UI fixture");
        w.showSettings(true); QApplication::processEvents();
        require(w.m_panel.m_settingsScroll->horizontalScrollBar()->maximum() == 0, "settings fit screen");
        const int font = row("list_pt"), family = row("list_font"), hold = row("long_tap_ms");
        const int hidden = row("show_hidden"), adds = row("allow_adds_edit"), books = row("open_books");
        const int logging = row("logging_enabled"), sleepLogging = row("sleep_logging_enabled");
        const int kobo = row("allow_kobo_session");
        QPushButton *yes = w.findChild<QPushButton *>("confirmYes");
        QPushButton *no = w.findChild<QPushButton *>("confirmNo");
        QPushButton *reset = w.findChild<QPushButton *>("resetTab");
        QPushButton *close = w.findChild<QPushButton *>("closeSettings");
        QPushButton *clearLogs = w.findChild<QPushButton *>("settingsClearLog");
        require(yes && no && reset && close && clearLogs && kobo >= 0
                && logging >= 0 && sleepLogging >= 0, "settings controls exist");
        auto *about = w.findChild<QPushButton *>("settingsAbout");
        require(about, "settings About control exists");
        const auto draftBeforeAbout = w.m_setVals;
        about->click();
        const QString info = w.m_confirmText->text();
        require(w.m_confirm->isVisible() && yes->isVisible() && !no->isVisible()
                && info.contains(QString::fromLatin1(KOBROWSE_BUILD_NUMBER))
                && info.contains(QString::fromLatin1(KOBROWSE_BUILD_COMMIT))
                && info.contains(".adds/kobrowse/config.json") && info.contains(".adds/kobrowse/logs/")
                && info.contains(".adds/kobrowse/crash-reports/") && !info.contains("kobrowse_errors.log") && !info.contains("/mnt/onboard"),
                "About identifies the running build and storage paths");
        yes->click();
        require(!w.m_confirm->isVisible() && w.m_panel.m_settings->isVisible() && w.m_setVals == draftBeforeAbout,
                "closing About returns to the same settings without changes");
        require(QString::fromUtf8(SET_ITEMS[logging].label) == QString::fromUtf8("Записывать журнал отладки")
                && QString::fromUtf8(SET_ITEMS[sleepLogging].label) == QString::fromUtf8("Записывать журнал сна")
                && w.m_panel.m_switches[logging]->isChecked() && !w.m_panel.m_switches[sleepLogging]->isChecked()
                && w.m_setVals[logging] == "1" && w.m_setVals[sleepLogging] == "0",
                "independent log settings display their saved switch states");
        w.stepSetting(sleepLogging, 1);
        QJsonObject logSettings;
        require(configRead(logSettings, false)
                && configValue(logSettings, "logging_enabled").toString() == "1"
                && configValue(logSettings, "sleep_logging_enabled").toString() == "1",
                "enabling sleep logging leaves general logging enabled");
        w.stepSetting(logging, 1);
        require(configRead(logSettings, false)
                && configValue(logSettings, "logging_enabled").toString() == "0"
                && configValue(logSettings, "sleep_logging_enabled").toString() == "1",
                "disabling general logging leaves sleep logging enabled");
        w.stepSetting(sleepLogging, 1); w.stepSetting(logging, 1);
        require(configRead(logSettings, false)
                && configValue(logSettings, "logging_enabled").toString() == "1"
                && configValue(logSettings, "sleep_logging_enabled").toString() == "0",
                "restore independent logging fixture values");

        const QString logsDirectory = QFileInfo(QString::fromUtf8(KOBROWSE_LOG)).absolutePath();
        const QString generalPath = QString::fromUtf8(KOBROWSE_LOG);
        const QString sleepPath = QString::fromUtf8(KOBROWSE_SLEEP_LOG);
        const QString errorPath = QString::fromUtf8(KOBROWSE_ERROR_LOG);
        const QString legacyPath = w.m_root + "/.adds/kobrowse/kobrowse.log";
        require(QDir().mkpath(logsDirectory), "create separate log fixtures");
        QFile generalFixture(generalPath); require(generalFixture.open(QIODevice::WriteOnly), "create general log fixture");
        generalFixture.write("general fixture"); generalFixture.close();
        QFile sleepFixture(sleepPath); require(sleepFixture.open(QIODevice::WriteOnly), "create sleep log fixture");
        sleepFixture.write("sleep fixture"); sleepFixture.close();
        require(QDir().mkpath(QFileInfo(errorPath).absolutePath()), "create crash reports directory");
        QFile errorFixture(errorPath); require(errorFixture.open(QIODevice::WriteOnly), "create error log fixture");
        errorFixture.write("error fixture"); errorFixture.close();
        QFile legacyFixture(legacyPath); require(legacyFixture.open(QIODevice::WriteOnly), "create legacy log fixture");
        legacyFixture.write("legacy fixture"); legacyFixture.close();
        clearLogs->click(); require(w.m_confirm->isVisible(), "clearing diagnostic logs asks for confirmation");
        yes->click();
        require(!QFileInfo(generalPath).exists() && !QFileInfo(sleepPath).exists()
                && QFileInfo(errorPath).isFile()
                && !QFileInfo(legacyPath).exists() && !QFileInfo(logsDirectory).exists(),
                "confirmed log cleanup removes general, sleep and legacy logs but preserves crash reports");

        require(!w.m_allowKobo && w.m_setVals[kobo] == "0", "kobo editing disabled initially");
        w.stepSetting(kobo, 1);
        require(w.m_confirm->isVisible() && !w.m_allowKobo, "kobo editing requires confirmation");
        no->click(); require(!w.m_allowKobo, "cancel does not grant kobo permission");
        w.stepSetting(kobo, 1); yes->click();
        require(w.m_allowKobo && !ALLOW_ADDS && w.m_setVals[kobo] == "1", "confirmation grants separate session permission");
        QJsonObject sessionConfig; require(configRead(sessionConfig, false) && !sessionConfig.value("kobrowse").toObject().contains("allow_kobo_session"), "session permission is not persisted");
        w.showSettings(false); w.showSettings(true);
        require(w.m_setVals[kobo] == "1", "permission survives reopening settings in session");
        w.stepSetting(kobo, 1); require(!w.m_allowKobo, "permission can be revoked");
        require(!w.findChild<QPushButton *>("resetAll"), "no global reset");
        require(SET_ITEMS[hold].lo == 350 && SET_ITEMS[hold].hi == 700 && SET_ITEMS[hold].step == 50
                && cfgDefault("long_tap_ms") == "450", "hold limits and default");
        require(SET_ITEMS[font].lo == 7 && SET_ITEMS[font].hi == 14 && SET_ITEMS[font].step == .5
                && cfgDefault("list_pt") == "8.5", "font limits and default");
        require(!w.m_panel.m_settingsNotice->isVisible(), "empty notice does not cover settings");
        require(!w.findChild<QPushButton *>("settingsEmptyTrash"), "no empty trash action in settings");
        SettingSwitch *box = w.m_panel.m_switches[hidden]; box->setChecked(true);
        QImage checkImage(box->size(), QImage::Format_RGB32); checkImage.fill(Qt::white); box->render(&checkImage);
        const int boxSize = qRound(qMin(box->height() - 12, box->width() - 12) * .85);
        const int left = (box->width() - boxSize) / 2, top = (box->height() - boxSize) / 2;
        require(qGray(checkImage.pixel(left + boxSize / 2, top + boxSize / 5)) < 80,
                "checked box has black interior");
        box->setDown(true); QImage pressed(box->size(), QImage::Format_RGB32); pressed.fill(Qt::white); box->render(&pressed); box->setDown(false);
        require(qGray(pressed.pixel(0, 0)) > 200, "checkbox press does not blacken surrounding area");
        w.refreshSettings();
        require(w.m_panel.m_homeStatus->parentWidget() == w.m_panel.m_resetHomeButton->parentWidget(), "home path and reset share a row");
        require(w.m_panel.m_resetHomeButton->width() >= QFontMetrics(w.m_panel.m_resetHomeButton->findChild<ButtonFace *>()->font()).width(QString::fromUtf8("Сбросить домашнюю папку")),
                "home reset text is not clipped");
        require(w.m_panel.m_sliders[hold] && w.m_panel.m_minusBtns[hold] && w.m_panel.m_plusBtns[hold], "hold time uses slider and buttons");
        require(w.m_panel.m_sliders[font] && w.m_panel.m_minusBtns[font] && w.m_panel.m_plusBtns[font], "font slider has buttons");
        for (int screenWidth : {600, 768, 1180}) {
            w.resize(screenWidth, 1024); QApplication::processEvents();
            if (w.m_panel.m_settingsScroll->horizontalScrollBar()->maximum() != 0) {
                QTextStream(stderr) << "FAIL: settings overflow screen=" << screenWidth << " viewport="
                    << w.m_panel.m_settingsScroll->viewport()->width() << " content=" << w.m_panel.m_settingsScroll->widget()->width()
                    << " minimum=" << w.m_panel.m_settingsScroll->widget()->minimumSizeHint().width() << '\n';
                for (int g = 0; g < GroupCount; ++g)
                    if (w.m_panel.m_groupBlocks[g]->isVisible()) QTextStream(stderr) << "FAIL: group=" << g << " minimum="
                        << w.m_panel.m_groupBlocks[g]->minimumSizeHint().width() << '\n';
            }
            require(w.m_panel.m_settingsScroll->horizontalScrollBar()->maximum() == 0, "settings never overflow horizontally");
            require(!w.findChild<QLabel *>(QString("rangeLow_%1").arg(hold))
                    && !w.findChild<QLabel *>(QString("rangeHigh_%1").arg(hold)), "no endpoint labels");
            require(w.m_panel.m_setLabels[hold]->mapTo(&w, QPoint()).x() < w.m_panel.m_sliders[hold]->mapTo(&w, QPoint()).x(),
                    "slider title is left of controls");
            require(w.m_panel.m_setLabels[hold]->text().contains(QString::number(LONG_TAP_MS) + QString::fromUtf8(" мс")), "slider value appears next to title");
            const ButtonFace *face = reset->findChild<ButtonFace *>();
            require(face && face->width() >= QFontMetrics(face->font()).width(face->text()) + 2 * BTN_MARGIN,
                    "reset button label fits without clipping");
        }
        for (int screenWidth : {600, 768, 1180}) {
            w.resize(screenWidth, 1024);
            for (int tab = 0; tab < 2; ++tab) {
                w.setSettingsTab(tab); QApplication::processEvents();
                const int i = tab == 0 ? hold : font;
                QWidget *widgets[] = { w.m_panel.m_setLabels[i], w.m_panel.m_minusBtns[i], w.m_panel.m_sliders[i], w.m_panel.m_plusBtns[i] };
                for (int a = 0; a < 4; ++a) {
                    require(widgets[a]->parentWidget() == w.m_panel.m_settingRows[i], "slider controls share row parent");
                    const QRect first(widgets[a]->mapTo(&w, QPoint()), widgets[a]->size());
                    for (int b = a + 1; b < 4; ++b) {
                        const QRect second(widgets[b]->mapTo(&w, QPoint()), widgets[b]->size());
                        require(!first.intersects(second), "slider label and controls never overlap");
                    }
                }
                QLabel *label = w.m_panel.m_setLabels[i];
                require(label->heightForWidth(label->width()) <= label->height(), "slider caption is fully visible");
                require(qAbs(label->width() * 3 - w.m_panel.m_settingRows[i]->width()) < 30, "slider caption occupies a third of row");
                require(label->text().contains(": ") && !label->text().contains(QString::fromUtf8("Сейчас")), "slider caption uses colon");
            }
        }
        w.setSettingsTab(0); w.resize(768, 1024); QApplication::processEvents();
        const int oldHold = LONG_TAP_MS; w.m_panel.m_plusBtns[hold]->click();
        require(LONG_TAP_MS == oldHold + 50 && w.m_panel.m_settings->isVisible(), "hold setting saved immediately");
        w.stepSetting(adds, 1); QApplication::processEvents();
        require(w.m_confirm->isVisible() && !ALLOW_ADDS, "adds asks confirmation");
        require(w.m_pickerShade->isVisible() && w.m_pickerShade->testAttribute(Qt::WA_NoSystemBackground)
                && no->text() == QString::fromUtf8("Отмена")
                && no->mapTo(&w, QPoint()).x() < yes->mapTo(&w, QPoint()).x()
                && w.m_confirm->styleSheet().contains("border:2px solid black")
                && yes->styleSheet().contains("border-radius:6px"),
                "confirmation card matches copy overlay style with Отмена on left and confirm on right");
        require(qAbs(w.m_confirm->geometry().center().x() - w.rect().center().x()) < 3
                && qAbs(w.m_confirm->geometry().center().y() - w.rect().center().y()) < 3, "confirmation centered");
        no->click(); require(!ALLOW_ADDS, "declining leaves adds protected");
        w.stepSetting(adds, 1); yes->click(); require(ALLOW_ADDS, "confirmation persists adds");
        require(!w.findChild<QWidget *>("pickerDialog"), "settings have no choice popup");
        require(w.m_panel.m_switches[books] != nullptr && w.m_panel.m_switches[books]->isChecked() && OPEN_BOOKS,
                "open_books switch enabled by default");
        w.m_panel.m_switches[books]->click();
        require(!OPEN_BOOKS && !w.m_panel.m_switches[books]->isChecked() && w.m_setVals[books] == "0",
                "open_books two-state switch applies immediately");
        require(!w.m_pickerShade->isVisible() && !w.m_confirm->isVisible(), "open_books switch opens no popup");
        {
            const int hideImages = row("hide_kobo_images");
            const int hideText = row("hide_kobo_text");
            const int hideDotfiles = row("hide_kobo_dotfiles");
            require(hideImages >= 0 && hideText >= 0 && hideDotfiles >= 0
                    && settingGroup("hide_kobo_images") == GroupIndexing
                    && settingGroup("hide_kobo_text") == GroupIndexing
                    && settingGroup("hide_kobo_dotfiles") == GroupIndexing
                    && cfgDefault("hide_kobo_images") == "1"
                    && cfgDefault("hide_kobo_text") == "1"
                    && cfgDefault("hide_kobo_dotfiles") == "1",
                    "three Kobo index filter toggles exist in GroupIndexing and default to enabled");
            bool foundIndexingHeading = false;
            for (QLabel *lbl : w.m_panel.m_groupBlocks[GroupIndexing]->findChildren<QLabel *>()) {
                if (lbl->text() == QString::fromUtf8("Индексация Kobo")) foundIndexingHeading = true;
            }
            require(foundIndexingHeading, "GroupIndexing heading rendered as Индексация Kobo");
            require(w.m_panel.m_switches[hideImages]->isChecked()
                    && w.m_panel.m_switches[hideText]->isChecked()
                    && w.m_panel.m_switches[hideDotfiles]->isChecked()
                    && HIDE_KOBO_IMAGES && HIDE_KOBO_TEXT && HIDE_KOBO_DOTFILES
                    && nickelIndexFilterState().hideImages.load()
                    && nickelIndexFilterState().hideText.load()
                    && nickelIndexFilterState().hideDotfiles.load(),
                    "all three Kobo index switches checked and active in memory by default");
            w.m_panel.m_switches[hideImages]->click();
            require(!HIDE_KOBO_IMAGES && !nickelIndexFilterState().hideImages.load()
                    && HIDE_KOBO_TEXT && HIDE_KOBO_DOTFILES,
                    "toggling hide_kobo_images immediately updates atomic filter state");
            w.m_panel.m_switches[hideText]->click();
            require(!HIDE_KOBO_TEXT && !nickelIndexFilterState().hideText.load()
                    && HIDE_KOBO_DOTFILES,
                    "toggling hide_kobo_text immediately updates atomic filter state");
            w.m_panel.m_switches[hideDotfiles]->click();
            require(!HIDE_KOBO_DOTFILES && !nickelIndexFilterState().hideDotfiles.load(),
                    "toggling hide_kobo_dotfiles immediately updates atomic filter state");
            // Restore defaults so w's open-state matches current state:
            w.m_panel.m_switches[hideImages]->click();
            w.m_panel.m_switches[hideText]->click();
            w.m_panel.m_switches[hideDotfiles]->click();
            require(HIDE_KOBO_IMAGES && HIDE_KOBO_TEXT && HIDE_KOBO_DOTFILES
                    && !w.indexFilterSettingsModified(),
                    "restoring initial index switches clears modified state");

            // Verify close-browser rescan prompt when an index filter toggle was changed:
            int indexRescanCount = 0;
            testLibraryRescanner = [&indexRescanCount](const std::function<void()> &done, QString &) {
                ++indexRescanCount;
                if (done) done();
                return true;
            };
            QWidget rescanHost; rescanHost.resize(768, 1024); rescanHost.show();
            KobrowseWindow *idxWin = new KobrowseWindow(&rescanHost);
            idxWin->resize(768, 1024); idxWin->show(); QApplication::processEvents();
            idxWin->showSettings(true); QApplication::processEvents();
            idxWin->m_panel.m_switches[hideText]->click(); QApplication::processEvents();
            idxWin->showSettings(false); QApplication::processEvents();
            idxWin->requestCloseBrowser();
            require(idxWin->m_confirm->isVisible()
                    && idxWin->m_confirmText->text().contains(QString::fromUtf8("Правила индексации библиотеки изменены")),
                    "closing browser after changing index filter prompts for library rescan");
            idxWin->findChild<QPushButton *>("confirmYes")->click();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QApplication::processEvents();
            require(indexRescanCount == 1, "confirming index filter rescan triggers library rescan");
            testLibraryRescanner = std::function<bool(const std::function<void()> &, QString &)>();
            require(saveConfig(QStringList() << "hide_kobo_text", QStringList() << "1"), "restore hide_kobo_text=1");
            loadConfig();
        }
        testBookOpening(w);
        w.setSettingsTab(1); QApplication::processEvents();
        require(w.m_panel.m_settingsScroll->horizontalScrollBar()->maximum() == 0, "font tab fits screen");
        require(w.m_panel.m_fontChoices.size() == w.m_panel.m_fonts.size() && !w.m_panel.m_fontChoices.isEmpty(), "inline font list contains filtered choices");
        require(!w.m_panel.m_fonts.contains(QString::fromUtf8("Kobo"))
                && !w.m_panel.m_fonts.contains(QString::fromUtf8("AR UDJingxihei"))
                && !w.m_panel.m_fonts.contains(QString::fromUtf8("KBJ-UDKakugo Pr6N M")),
                "duplicate Kobo entry and CJK fallbacks are excluded from font choices");
        require(w.m_panel.m_fontChoices[0]->mapTo(&w, QPoint()).y() > w.m_panel.m_settingRows[font]->mapTo(&w, QPoint()).y(),
                "font choices follow size control");
        require(!SettingChoiceButton::sampleText().isEmpty()
                && !SettingChoiceButton::sampleText().contains(QString::fromUtf8("Пример русского текста"))
                && SettingChoiceButton::sampleText().contains(QString::fromUtf8("Съешь")),
                "font choices preview Cyrillic without the unwanted caption");
        for (int n = 0; n < w.m_panel.m_fontChoices.size(); ++n)
            if (!w.m_panel.m_fonts[n].isEmpty())
                require(w.m_panel.m_fontChoices[n]->previewFont().family() == w.m_panel.m_fonts[n], "each sample uses its own font");
        ButtonFace *fontResetFace = reset->findChild<ButtonFace *>();
        require(fontResetFace && fontResetFace->width() >= QFontMetrics(fontResetFace->font()).width(fontResetFace->text()) + 2 * BTN_MARGIN,
                "font reset label fits");
        // A drag over an inline choice scrolls the settings, not a selection.
        w.resize(768, 600); QApplication::processEvents();
        SettingChoiceButton *first = w.m_panel.m_fontChoices[0];
        w.m_panel.m_settingsScroll->ensureWidgetVisible(first); QApplication::processEvents();
        const int beforeScroll = w.m_panel.m_settingsScroll->verticalScrollBar()->value();
        const int maxScroll = w.m_panel.m_settingsScroll->verticalScrollBar()->maximum();
        const QPoint firstPoint = first->mapTo(&w, first->rect().center());
        const QPoint dragDelta = (beforeScroll < maxScroll || beforeScroll == 0)
            ? QPoint(0, -(SWIPE_PX + 20))
            : QPoint(0, SWIPE_PX + 20);
        const QString oldFamily = w.m_setVals[family];
        touch(w, QEvent::TouchBegin, firstPoint);
        touch(w, QEvent::TouchUpdate, firstPoint + dragDelta);
        touch(w, QEvent::TouchEnd, firstPoint + dragDelta);
        require(w.m_setVals[family] == oldFamily
                && (w.m_panel.m_settingsScroll->verticalScrollBar()->maximum() == 0
                    || w.m_panel.m_settingsScroll->verticalScrollBar()->value() != beforeScroll),
                "drag scrolls font list without changing font");
        w.resize(768, 1024); QApplication::processEvents();
        if (w.m_panel.m_fonts.size() > 1) {
            SettingChoiceButton *second = w.m_panel.m_fontChoices[1];
            w.m_panel.m_settingsScroll->ensureWidgetVisible(second); QApplication::processEvents();
            const QPoint point = second->mapTo(&w, second->rect().center());
            touch(w, QEvent::TouchBegin, point); touch(w, QEvent::TouchEnd, point);
            require(w.m_setVals[family] == w.m_panel.m_fonts[1] && second->isSelected(), "touch selects font immediately");
            require(w.m_actions->font().family() == w.m_list->font().family()
                    && w.m_actions->font().pixelSize() == ptToPx(12), "font family applies without changing menu size");
            require(!w.m_pickerShade->isVisible() && !w.m_confirm->isVisible(), "font choice opens no popup");
        }
        const int textFont = row("text_pt");
        require(textFont >= 0 && settingGroup("text_pt") == GroupListFont
                && SET_ITEMS[textFont].lo == 7 && SET_ITEMS[textFont].hi == 18 && SET_ITEMS[textFont].step == .5
                && cfgDefault("text_pt") == "10.0"
                && w.m_panel.m_sliders[textFont] && w.m_panel.m_minusBtns[textFont] && w.m_panel.m_plusBtns[textFont]
                && w.m_panel.m_setLabels[textFont]->text().contains(QString::fromUtf8(" пт")),
                "text_pt font size setting exists in fonts tab with points suffix");
        bool foundFontsHeading = false;
        for (QLabel *lbl : w.m_panel.m_groupBlocks[GroupListFont]->findChildren<QLabel *>()) {
            if (lbl->text() == QString::fromUtf8("Список и текст")) foundFontsHeading = true;
        }
        require(foundFontsHeading, "GroupListFont heading renamed to Список и текст");
        const int keyboardLanguage = row("keyboard_default_language");
        require(keyboardLanguage >= 0 && w.m_panel.m_keyboardLanguageChoices.size() == 3,
                "keyboard has a separate system/Russian/English preference");
        w.m_panel.m_keyboardLanguageChoices[1]->click();
        QJsonObject keyboardSettings;
        require(configRead(keyboardSettings, false)
                && configValue(keyboardSettings, "keyboard_default_language").toString() == "ru"
                && g_keyboardSession.layout() == 0, "Russian keyboard preference applies without UI language restart");
        w.m_panel.m_keyboardLanguageChoices[0]->click();
        require(w.m_panel.m_keyboardLanguageChoices[0]->isSelected(), "keyboard can fall back to system language");
        const int language = row("ui_language");
        require(language >= 0 && w.m_panel.m_languageChoices.size() == 3
                && w.m_panel.m_settingRows[language]->y() < w.m_panel.m_settingRows[font]->y(), "language is first in the Text tab");
        w.m_panel.m_languageChoices[2]->click();
        QJsonObject savedLanguage;
        require(configRead(savedLanguage, false) && configValue(savedLanguage, "ui_language").toString() == "en"
                && w.m_panel.m_languageChoices[2]->isSelected(), "English selection saves to settings and highlights immediately");
        require(w.m_confirm->isVisible() && w.m_pendingDelete == ConfirmLanguageRestart,
                "saving a new language offers an application restart");
        w.m_confirmNo->click();
        require(w.isVisible() && !w.m_confirm->isVisible() && configRead(savedLanguage, false)
                && configValue(savedLanguage, "ui_language").toString() == "en",
                "Later keeps the current window open and the new language saved");
        w.m_panel.m_languageChoices[0]->click();
        require(w.m_panel.m_languageChoices[0]->isSelected(), "Auto can be restored without affecting font settings");
        w.m_confirmNo->click();
        require(w.m_panel.m_setLabels[font]->text().contains(QString::fromUtf8(" пт")), "font size includes points");
        w.m_panel.m_settingsScroll->ensureWidgetVisible(first); QApplication::processEvents();
        first->click(); require(w.m_setVals[family] == w.m_panel.m_fonts[0] && first->isSelected(), "first filtered font applies immediately");
        const int beforeFont = LIST_PX; w.m_panel.m_plusBtns[font]->click();
        require(LIST_PX > beforeFont && w.m_list->font().pixelSize() == LIST_PX, "font applies immediately");
        const int beforeTextFont = TEXT_PX;
        {
            TextDocumentData liveDoc;
            liveDoc.text = QString::fromUtf8("живой предпросмотр");
            TextEditorWindow *liveEditor = new TextEditorWindow(&w, w.m_root, w.m_trash,
                                                                w.m_root + "/live.txt", liveDoc, false, false, false, textEditorHost());
            g_editor = liveEditor;
            const int oldDocPx = liveEditor->m_docPx;
            w.m_panel.m_plusBtns[textFont]->click();
            require(TEXT_PX > beforeTextFont && liveEditor->m_docPx == TEXT_PX && liveEditor->m_docPx > oldDocPx,
                    "stepping text_pt updates TEXT_PX and live-refreshes open TextEditorWindow");
            liveEditor->close();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            g_editor.clear();
        }
        require(LIST_DETAIL_PX == ptToPx(9.0 * .75 - .5), "detail font grows proportionally with list setting");
        require(w.m_actions->font().pixelSize() == ptToPx(12) && w.m_actions->font().family() == w.m_list->font().family(),
                "context menu size remains fixed as list size changes");
        reset->click(); no->click(); require(LIST_PX > beforeFont && TEXT_PX > beforeTextFont, "reset cancellation preserves setting");
        reset->click(); yes->click(); require(LIST_PX == ptToPx(8.5) && TEXT_PX == ptToPx(10.0), "font reset applies immediately to both list_pt and text_pt");
        require(QFileInfo(homeFile).exists(), "font reset preserves home");
        w.setSettingsTab(0); w.stepSetting(hidden, 1); require(!SHOW_HIDDEN, "hidden toggle applied");
        const QString path = w.m_root + "/.adds"; w.m_path = path;
        w.m_clipboard.replace(QStringList() << (w.m_root + "/.adds/archive-source"), w.m_clipboard.isCut());
        close->click(); QApplication::processEvents();
        require(w.isVisible() && !w.m_panel.m_settings->isVisible() && w.m_path == path && w.m_clipboard.paths().size() == 1, "close retains folder and clipboard");
        w.showSettings(true); require(w.m_setVals[adds] == "1" && w.m_setVals[hidden] == "0" && w.m_setVals[books] == "0"
                && !w.m_panel.m_switches[books]->isChecked(), "saved values and open_books switch state persist");
        const char *savedIni = KOBROWSE_JSON; const QByteArray badIni = (w.m_root + "/.adds/no-such/config").toUtf8();
        KOBROWSE_JSON = badIni.constData(); w.stepSetting(hidden, 1);
        require(!SHOW_HIDDEN && w.m_setVals[hidden] == "0" && !w.m_panel.m_settingsNotice->text().isEmpty(), "write error rolls back");
        KOBROWSE_JSON = savedIni;
        w.m_pendingDelete = 7; w.m_resetTabPending = 0; w.confirmDeletion();
        require(!ALLOW_ADDS && SHOW_HIDDEN && OPEN_BOOKS && !QFileInfo(homeFile).exists(), "general reset applied");
        w.stepSetting(kobo, 1); yes->click(); require(w.m_allowKobo, "permission enabled before exit");
        w.close(); require(!w.m_allowKobo, "exit immediately revokes permission");
        KobrowseWindow fresh(nullptr);
        require(!fresh.m_allowKobo, "new browser starts without kobo permission");
        testAlignedKeyboardRows(); testShiftPaint(); testScreenshotPath(); testSuccessfulBookHandoff(); testLibraryRescanAndOpenBook(); testMinimumFirmwareEnforcement();
        testSearchPlace(); testEditorProfile(); testTextEditorAndCreateTextFile(); testCloseBrowserLibraryRescanPrompt();
        testExitCleanup(); testRepeatedWindowCleanup(); testBookSurfaceTrace(); testSettingsChanges(); testTriggerShutdown(); testPendingWorkLifecycle(); testRunningWorkLifecycleOrdering();
    }
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    installCrashHandler();
    for (qreal scale : {167.0 / 300, 212.0 / 300, 1.0}) {
        SettingSlider slider(0, 100, 1, nullptr, scale);
        require(slider.minimumHeight() >= 48 && slider.minimumWidth() >= 90, "slider touch target at different densities");
        slider.resize(240, slider.minimumHeight()); slider.setValue(20);
        slider.begin(220); require(slider.value() > 20, "slider geometry follows touch");
        slider.cancel(); require(slider.value() == 20, "slider cancel restores value");
    }
    QTemporaryDir tmp; require(tmp.isValid(), "temporary root");
    const QString power = tmp.path() + "/power";
    require(QDir().mkpath(power + "/battery"), "battery fixture directory");
    QFile type(power + "/battery/type"); require(type.open(QIODevice::WriteOnly), "battery type"); type.write("Battery\n"); type.close();
    QFile capacity(power + "/battery/capacity"); require(capacity.open(QIODevice::WriteOnly), "battery capacity"); capacity.write("72\n"); capacity.close();
    QFile status(power + "/battery/status"); require(status.open(QIODevice::WriteOnly), "battery status"); status.write("Charging\n"); status.close();
    BatteryStatus battery = readBatteryStatus(power);
    require(battery.percent == 72 && battery.charging, "battery fixture read");
    require(readBatteryStatus(power + "/missing").percent == -1, "missing battery is unknown");
    require(batterySessionFields(battery).contains("charging_or_full=yes")
            && batterySessionFields(readBatteryStatus(power + "/missing")) == "battery_pct=unknown charging_or_full=unknown",
            "battery session distinguishes missing readings from discharging");
    const QByteArray root = (tmp.path() + "/onboard").toUtf8();
    const QByteArray json = root + "/.adds/kobrowse/config.json";
    const QByteArray home = root + "/.adds/kobrowse/home_path";
    const QByteArray log = root + "/.adds/kobrowse/logs/kobrowse_general.log";
    const QByteArray sleepLog = root + "/.adds/kobrowse/logs/kobrowse_sleep.log";
    const QByteArray errorLog = root + "/.adds/kobrowse/crash-reports/kobrowse_errors.log";
    const QByteArray trash = root + "/.kobrowse_trash";
    KOBROWSE_ROOT = root.constData(); KOBROWSE_JSON = json.constData();
    KOBROWSE_HOME = home.constData(); KOBROWSE_LOG = log.constData(); KOBROWSE_SLEEP_LOG = sleepLog.constData();
    KOBROWSE_ERROR_LOG = errorLog.constData();
    KOBROWSE_TRASH = trash.constData();
    require(QDir().mkpath(QFileInfo(QString::fromUtf8(json)).absolutePath()), "create application directory");
    const QString archiveSource = QString::fromUtf8(root) + "/.adds/archive-source";
    QFile archiveFile(archiveSource); require(archiveFile.open(QIODevice::WriteOnly), "archive fixture"); archiveFile.write("data"); archiveFile.close();
    QString archiveError;
    const QString archive = QString::fromUtf8(root) + "/.adds/fixture.zip";
    require(!createZipArchive(QString::fromUtf8(root), archive, QStringList() << archiveSource, archiveError), "adds archive denied when disabled");
    require(createZipArchive(QString::fromUtf8(root), archive, QStringList() << archiveSource, archiveError, true), "adds archive allowed when enabled");
    QFile jsonFile(QString::fromUtf8(json));
    require(jsonFile.open(QIODevice::WriteOnly | QIODevice::Truncate), "create flat json fixture");
    jsonFile.write("{\"other\":{\"scale_pct\":\"777\"},\"kobrowse\":{\"long_tap_ms\":\"450\",\"open_books\":\"auto\",\"scale_pct\":\"125\",\"icon_pt\":\"22\",\"btn_radius_pt\":\"19\",\"unknown\":\"keep\"}}\n");
    jsonFile.close();
    QFile homeFile(QString::fromUtf8(home)); require(homeFile.open(QIODevice::WriteOnly), "create home");
    homeFile.write(root); homeFile.close();
    loadConfig();
    QJsonObject migrated; require(configRead(migrated, false), "JSON cleaned and initialized");
    const QJsonObject groupedKobrowse = migrated.value("kobrowse").toObject();
    require(groupedKobrowse.value("files").isObject()
            && groupedKobrowse.value("trash").isObject()
            && groupedKobrowse.value("behavior").isObject()
            && groupedKobrowse.value("books").isObject()
            && groupedKobrowse.value("indexing").isObject()
            && groupedKobrowse.value("logging").isObject()
            && groupedKobrowse.value("fonts").isObject(),
            "config.json organized into structured setting groups");
    require(groupedKobrowse.value("indexing").toObject().value("hide_kobo_images").toString() == "1"
            && groupedKobrowse.value("indexing").toObject().value("hide_kobo_text").toString() == "1"
            && groupedKobrowse.value("indexing").toObject().value("hide_kobo_dotfiles").toString() == "1",
            "indexing group initialized with all three hide_kobo_* settings enabled by default");
    require(groupedKobrowse.value("behavior").toObject().value("long_tap_ms").toString() == "450"
            && groupedKobrowse.value("books").toObject().value("open_books").toString() == "1"
            && !groupedKobrowse.contains("scale_pct")
            && groupedKobrowse.value("unknown").toString() == "keep",
            "defaults inserted, obsolete keys dropped and unknown preserved");
    require(configValue(migrated, "logging_enabled").toString() == "0"
            && configValue(migrated, "sleep_logging_enabled").toString() == "0",
            "general and sleep logging default off");
    require(settingGroup(QString::fromLatin1("logging_enabled")) == GroupLogging
            && settingGroup(QString::fromLatin1("sleep_logging_enabled")) == GroupLogging,
            "both logging controls belong to the logging settings group");
    require(configValue(migrated, "long_tap_ms").toString() == "450" && configValue(migrated, "unknown").toString() == "keep", "current values readable via configValue");
    require(migrated.value("other").toObject().value("scale_pct").toString() == "777", "other top-level JSON objects preserved");
    require(jsonFile.open(QIODevice::ReadOnly), "read cleaned JSON");
    const QByteArray encoded = jsonFile.readAll(); jsonFile.close();
    const QJsonObject persistedKobrowse = QJsonDocument::fromJson(encoded).object().value("kobrowse").toObject();
    require(persistedKobrowse.value("behavior").toObject().value("long_tap_ms").toString() == "450"
            && persistedKobrowse.value("books").toObject().value("open_books").toString() == "1",
            "grouped JSON persisted on disk");
    g_testLogConfigReads = 0;
    g_testSlotScans = 0;
    initSleepLifecycle();
    klog(QString::fromUtf8("default-disabled-marker"));
    sleeplog(QString::fromUtf8("default-sleep-disabled-marker"));
    for (int i = 0; i < 5; ++i) require(kobrowse_can_suspend(nullptr), "idle canSuspend hook allows standby");
    if (g_sleepLifecycle->willSleep) g_sleepLifecycle->willSleep();
    if (g_sleepLifecycle->woke) g_sleepLifecycle->woke();
    if (g_sleepLifecycle->didRestore) g_sleepLifecycle->didRestore();
    require(g_testLogConfigReads == 0 && g_testSlotScans == 0,
            "disabled logs neither re-read config.json nor scan ELF GOT slots");
    require(!QFileInfo(QString::fromUtf8(log)).exists()
            && !QFileInfo(QString::fromUtf8(sleepLog)).exists(),
            "both diagnostic logs are disabled by default");
    require(saveConfig(QStringList() << "logging_enabled", QStringList() << "1"), "explicitly enable test logging");
    klog(QString::fromUtf8("general-only-marker"));
    sleeplog(QString::fromUtf8("sleep-disabled-with-general-enabled"));
    require(QFileInfo(QString::fromUtf8(log)).exists()
            && !QFileInfo(QString::fromUtf8(sleepLog)).exists(),
            "general logging does not enable the separate sleep log");
    QFile generalLogFile(QString::fromUtf8(log));
    require(generalLogFile.open(QIODevice::ReadOnly), "read general-only logging fixture");
    const QByteArray generalOnly = generalLogFile.readAll(); generalLogFile.close();
    require(saveConfig(QStringList() << "logging_enabled" << "sleep_logging_enabled",
                       QStringList() << "0" << "1"), "enable sleep logging without general logging");
    g_testLogConfigReads = 0;
    g_testSlotScans = 0;
    klog(QString::fromUtf8("general-disabled-marker"));
    sleeplog(QString::fromUtf8("sleep-only-marker"));
    require(kobrowse_can_suspend(nullptr), "canSuspend hook writes to kobrowse_sleep.log when enabled");
    if (g_sleepLifecycle->woke) g_sleepLifecycle->woke();
    require(g_testLogConfigReads == 0 && g_testSlotScans == 1,
            "enabled sleep log uses in-memory cached flag and scans GOT slots on wake");
    QFile sleepLogFile(QString::fromUtf8(sleepLog));
    require(sleepLogFile.open(QIODevice::ReadOnly), "sleep logging creates its own file");
    const QByteArray sleepOnly = sleepLogFile.readAll(); sleepLogFile.close();
    require(generalLogFile.open(QIODevice::ReadOnly), "read general log while only sleep logging is enabled");
    const QByteArray generalStillDisabled = generalLogFile.readAll(); generalLogFile.close();
    require(sleepOnly.contains("sleep-only-marker")
            && sleepOnly.contains("standby: canSuspend")
            && sleepOnly.contains("sleep: resumed")
            && !sleepOnly.contains("general-only-marker")
            && generalStillDisabled == generalOnly,
            "sleep logging is independent and writes to a distinct file");
    require(saveConfig(QStringList() << "logging_enabled" << "sleep_logging_enabled",
                       QStringList() << "1" << "0"), "restore general logging defaults for remaining UI tests");
    require(qAbs(SCREEN_DPI - 300) < 0.01 && FONT_BTN == 32 && ICON_PX == 32, "legacy scale ignored");
    require(configRead(migrated, false), "reload grouped JSON before typed boolean test");
    QJsonObject typed = migrated.value("kobrowse").toObject();
    QJsonObject typedFiles = typed.value("files").toObject();
    typedFiles.insert("show_hidden", false); typedFiles.insert("allow_adds_edit", true);
    typed.insert("files", typedFiles);
    QJsonObject typedBooks = typed.value("books").toObject();
    typedBooks.insert("open_books", false);
    typed.insert("books", typedBooks);
    migrated.insert("kobrowse", typed);
    require(jsonFile.open(QIODevice::WriteOnly | QIODevice::Truncate), "open typed JSON fixture");
    require(jsonFile.write(QJsonDocument(migrated).toJson()) > 0, "write typed JSON fixture"); jsonFile.close();
    loadConfig(); require(!SHOW_HIDDEN && ALLOW_ADDS && !OPEN_BOOKS, "grouped JSON boolean settings are supported");
    require(saveConfig(QStringList() << "show_hidden" << "allow_adds_edit" << "open_books" << "logging_enabled",
                       QStringList() << "1" << "0" << "1" << "1"), "save json config");
    loadConfig();
    require(configRead(migrated, false) && configValue(migrated, "unknown").toString() == "keep" && OPEN_BOOKS,
            "save preserves unknown json keys and updates grouped settings");
    const QByteArray outside = (tmp.path() + "/outside.json").toUtf8();
    QFile external(QString::fromUtf8(outside)); require(external.open(QIODevice::WriteOnly), "create external fixture");
    const QByteArray outsideData("{\"kobrowse\":{\"files\":{\"allow_adds_edit\":1}}}\n");
    external.write(outsideData); external.close();
    const QByteArray link = root + "/.adds/kobrowse/config-link";
    require(::symlink(outside.constData(), link.constData()) == 0, "create config symlink");
    KOBROWSE_JSON = link.constData();
    require(!saveConfig(QStringList() << "show_hidden", QStringList() << "0"), "symlink json save rejected");
    loadConfig(); require(!ALLOW_ADDS && SHOW_HIDDEN && OPEN_BOOKS, "unsafe config uses safe defaults");
    require(external.open(QIODevice::ReadOnly) && external.readAll() == outsideData, "symlink target untouched"); external.close();
    const QByteArray invalidPath = root + "/.adds/kobrowse/invalid.json";
    const QByteArray invalidData("{broken json");
    QFile invalid(QString::fromUtf8(invalidPath));
    require(invalid.open(QIODevice::WriteOnly) && invalid.write(invalidData) == invalidData.size(), "invalid json fixture");
    invalid.close(); KOBROWSE_JSON = invalidPath.constData();
    loadConfig(); require(SHOW_HIDDEN && !ALLOW_ADDS && OPEN_BOOKS, "invalid json uses safe defaults");
    require(!saveConfig(QStringList() << "show_hidden", QStringList() << "1"), "invalid json not overwritten");
    require(invalid.open(QIODevice::ReadOnly) && invalid.readAll() == invalidData, "invalid json bytes preserved");
    invalid.close();
    KOBROWSE_JSON = json.constData();
    loadConfig();
    KobrowseWindow *window = new KobrowseWindow(nullptr);
    SettingsUiTest::run(*window, QString::fromUtf8(home));
    QTextStream(stdout) << "Settings UI tests passed\n";
}
