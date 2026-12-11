#ifndef KOBROWSE_SEARCH_WINDOW_H
#define KOBROWSE_SEARCH_WINDOW_H

#include <QCoreApplication>
#include "builtin_keyboard_view.h"
#include "edge_brightness.h"
#include "confirmation_card.h"
#include "device_status.h"
#include "file_kind.h"
#include "file_policy.h"
#include "file_search.h"
#include "footer_notice.h"
#include "native_keyboard.h"
#include "window_chrome.h"
#include "wrapped_text.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QInputMethod>
#include <QLineEdit>
#include <QMouseEvent>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTextBoundaryFinder>
#include <QTouchEvent>
#include <QTreeWidget>

struct SearchSettings {
    double dpi;
    int gap, messagePx, keyPx, functionPx, longTapMs, swipePx, resultPx;
    bool nativeKeyboard, keyFontSet, functionFontSet, showHidden;
    QString root, listFont, resultFont;
    ConfirmationMetrics confirmation;
};

struct SearchPlace {
    QString query;
    QVector<FileSearchResult> results;
    int cursor = 0, topRow = -1, pixelOffset = 0;
    bool searched = false, showHidden = false;
    SearchScope scope = SearchScope::All;
};

struct SearchHost {
    SearchSettings (*settings)();
    QFont (*bodyFont)();
    ChromeStyleProvider chromeStyle;
    BuiltinKeyboard::Session &keyboardSession;
    bool (*screenshots)(), (*usbClosing)(), (*traceEnabled)();
    void (*release)(QWidget *);
    void (*traceAction)(const char *, const char *);
    void (*tracePaint)(QObject *, QEvent *, const QWidget *, const char *);
    void (*log)(const QString &);
    std::function<void(const QString &)> (*keyboardLogger)();
    QString (*bookDenial)(), (*missingBookMessage)();
    bool (*openBook)(const QString &, QString &, bool *);
    void (*openLocalResult)(QWidget *, const QString &, bool revealOnly);
    void (*rescanBook)(const QString &, const std::function<void()> &, const std::function<void(const QString &)> &);
    bool (*hideBrowser)();
    void (*closeBrowser)(), (*restoreBrowser)(bool);
    void (*rememberPlace)(QWidget *, const SearchPlace &);
};

class QueryField : public QWidget {
public:
    QueryField(QWidget *parent, const QFont &f) : QWidget(parent), m_f(f), m_cursor(0) {
        setAttribute(Qt::WA_StyledBackground, true);
        setStyleSheet(QString::fromUtf8("background-color:#FFFFFF;border:none;border-radius:0px;"));
        setMinimumHeight(0);
    }
    void setHorizontalInset(int px) { m_inset = qMax(8, px); update(); }
    void setQueryFont(const QFont &f) { m_f = f; update(); }
    void setText(const QString &t) { m_text = t; m_cursor = qBound(0, m_cursor, m_text.length()); update(); }
    void setCursor(int c) { m_cursor = qBound(0, c, m_text.length()); update(); }
    QString text() const { return m_text; }
    int cursorAt(const QPoint &p) const {
        const int start = visibleStart(); const QFontMetrics fm(m_f);
        int x = m_inset;
        for (int i = start; i < m_text.length(); ++i) {
            const int w = fm.width(QString(m_text.at(i)));
            if (x + w / 2 > p.x()) return i;
            x += w;
        }
        return m_text.length();
    }
    std::function<void(const QPoint &)> onTap;
protected:
    void mousePressEvent(QMouseEvent *e) override {
        if (onTap) onTap(e->pos());
        QWidget::mousePressEvent(e);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setFont(m_f); p.setPen(Qt::black);
        const int start = visibleStart();
        const QString shown = m_text.mid(start);
        p.drawText(rect().adjusted(m_inset, 0, -m_inset, 0), Qt::AlignLeft | Qt::AlignVCenter, shown);
        const int cx = m_inset + QFontMetrics(m_f).width(shown.left(qMax(0, m_cursor - start)));
        const int cm = qMax(4, qRound(height() * 0.18));
        p.drawLine(cx, cm, cx, height() - cm);
        p.drawLine(cx + 1, cm, cx + 1, height() - cm);
    }
private:
    int visibleStart() const {
        const QFontMetrics fm(m_f); const int avail = qMax(width() - 2 * m_inset, 60);
        int s = 0; while (s < m_text.length() && fm.width(m_text.mid(s)) > avail) ++s;
        return s;
    }
    QFont m_f; QString m_text; int m_cursor; int m_inset = 12;
};

// ---- список результатов поиска ----

// Строка результата: имя целиком в 1–3+ строки, отступы сверху/снизу PAD_V,
// снизу чёрная разделительная линия. Только #FFFFFF / #000000, без выключки.
class ResultDelegate : public QStyledItemDelegate {
public:
    ResultDelegate(QWidget *view, const QFont &f, int padH = 16)
        : QStyledItemDelegate(view), m_view(view), m_f(f), m_padH(qMax(8, padH)) {
        m_sub = m_f;
        m_sub.setPixelSize(qMax(11, qRound(m_f.pixelSize() * 0.72)));
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &idx) const override {
        qreal h = layoutText(idx.data().toString(), m_f, nameWidth());
        const QString sub = idx.data(Qt::UserRole + 1).toString();
        if (!sub.isEmpty()) h += 3 + QFontMetrics(m_sub).lineSpacing();
        return QSize(m_view->width(), int(h) + 2 * PAD_V + 1);
    }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &idx) const override {
        p->save();
        p->fillRect(o.rect, QColor(0xFF, 0xFF, 0xFF));
        p->setPen(QColor(0x00, 0x00, 0x00));
        const qreal mainH = layoutText(idx.data().toString(), m_f, nameWidth(), p,
                                       QPointF(o.rect.left() + m_padH, o.rect.top() + PAD_V));
        const QString sub = idx.data(Qt::UserRole + 1).toString();
        if (!sub.isEmpty()) {
            p->setFont(m_sub);
            p->setPen(QColor(0x44, 0x44, 0x44));
            const QFontMetrics sfm(m_sub);
            p->drawText(QRect(o.rect.left() + m_padH, int(o.rect.top() + PAD_V + mainH + 3),
                              int(nameWidth()), sfm.lineSpacing()),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        sfm.elidedText(sub, Qt::ElideMiddle, int(nameWidth())));
            p->setPen(QColor(0x00, 0x00, 0x00));
        }
        p->setPen(QPen(QColor(150, 150, 150), 1, Qt::SolidLine, Qt::FlatCap));
        p->drawLine(o.rect.bottomLeft(), o.rect.bottomRight());
        p->restore();
    }
private:
    enum { PAD_V = 10 };
    qreal nameWidth() const { return qMax(100, m_view->width() - 2 * m_padH); }
    QWidget *m_view; QFont m_f, m_sub; int m_padH;
};

// Надпись, которую рисуем по символам: набор всей строки некоторыми гарнитурами добавляет
// разрядку, которой нет ни в letterSpacing, ни в ширинах отдельных букв.
// Посимвольный вывод даёт гарантированно плотный текст.

// Шрифт списка результатов поиска: кегль SEARCH_LIST_PX.
// Трекинг, межсловный интервал и растяжение сброшены явно: буквы и слова не раздвигаются.
inline QFont makeSearchListFont(const QFont &base, const QString &family, int pixelSize) {
    QFont f = family.isEmpty() ? base : QFont(family);
    f.setPixelSize(pixelSize);
    f.setBold(false);
    f.setLetterSpacing(QFont::AbsoluteSpacing, 0);
    f.setWordSpacing(0);
    f.setStretch(QFont::Unstretched);
    return f;
}

// Одинаковая настройка QTreeWidget для списков как в kobrowse.
inline void setupResultList(QTreeWidget *list, const QFont &f, int padH = 16) {
    list->setFont(f);
    list->setColumnCount(1);
    list->setHeaderHidden(true);
    list->setRootIsDecorated(false);
    list->setIndentation(0);
    list->setUniformRowHeights(false);                  // высота строки по содержимому
    list->setItemDelegate(new ResultDelegate(list, f, padH));
    list->setSelectionMode(QAbstractItemView::NoSelection);
    list->setFocusPolicy(Qt::NoFocus);
    list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);   // для перетаскивания пальцем
    list->setStyleSheet(QString::fromUtf8("QTreeWidget{background-color:#FFFFFF;border:none;}"));
}

class SearchWindow : public QWidget {
#ifdef KOBROWSE_SETTINGS_TEST
    friend class SettingsUiTest;
#endif
public:
    explicit SearchWindow(QWidget *parent, const SearchHost &host) : QWidget(parent), m_host(host), m_layout(m_host.keyboardSession.layout()), m_shift(0), m_alt(0), m_combine(false) {
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAutoFillBackground(true);
        setStyleSheet(QString::fromUtf8("QWidget{background-color:#FFFFFF;color:#000000;}"));
        const QString face = m_host.bodyFont().family();
        const double uiScale = m_host.settings().dpi / 300.0;
        const int textInset = qMax(14, m_host.settings().gap + qRound(20 * uiScale));

        QFont f(QString::fromUtf8("Georgia")); f.setStyleHint(QFont::Serif);
        f.setPixelSize(qMax(20, qRound(m_host.settings().messagePx * 1.45)));
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        f.setWordSpacing(0);
        f.setStretch(QFont::Unstretched);
        f.setBold(false);

        const QFont fList = makeSearchListFont(QFont(face), m_host.settings().resultFont, m_host.settings().resultPx);
        QFont fKey(face);   fKey.setPixelSize(qMax(8, m_host.settings().keyPx));   fKey.setBold(false);
        QFont inputFont = m_host.settings().listFont.isEmpty() ? font() : QFont(m_host.settings().listFont);
        inputFont.setPixelSize(qRound(12 * m_host.settings().dpi / 72.0));
        QFont fFunc(face);  fFunc.setPixelSize(qMax(8, m_host.settings().functionPx));      fFunc.setBold(false);

        QVBoxLayout *lay = new QVBoxLayout(this);
        lay->setContentsMargins(0, qMax(4, qRound(8 * uiScale)), 0, qMax(6, m_host.settings().gap / 2));
        lay->setSpacing(0);

        m_deviceStatusBox = new QWidget(this);
        QHBoxLayout *statusLay = new QHBoxLayout(m_deviceStatusBox);
        statusLay->setContentsMargins(m_host.settings().gap, 0, m_host.settings().gap, 0);
        statusLay->setSpacing(0);
        m_deviceStatus = new DeviceStatusBar(m_deviceStatusBox, QString::fromUtf8("/sys/class/power_supply"), m_host.settings().root);
        m_deviceStatus->setScreenshotProvider(m_host.screenshots);
        QFont statusFont = m_host.bodyFont();
        statusFont.setPixelSize(qMax(12, qRound(26 * uiScale)));
        m_deviceStatus->setStatusFont(statusFont);
        m_deviceStatus->setScale(uiScale);
        statusLay->addWidget(m_deviceStatus);
        lay->addWidget(m_deviceStatusBox);

        m_entryPanel = new QWidget(this);
        m_entryPanel->setObjectName(QString::fromUtf8("nameEntryPanel"));
        QVBoxLayout *panelLayout = new QVBoxLayout(m_entryPanel);
        panelLayout->setContentsMargins(0, qMax(6, qRound(10 * uiScale)), 0, 0);
        panelLayout->setSpacing(qMax(6, qRound(10 * uiScale)));

        m_titleRow = new QHBoxLayout();
        m_titleRow->setContentsMargins(textInset, 0, qMax(8, m_host.settings().gap), 0);
        m_titleRow->setSpacing(8);
        m_title = new PlainLabel(QCoreApplication::translate("SearchWindow", "Поиск"), m_entryPanel);
        m_title->setObjectName(QString::fromUtf8("searchTitle"));
        m_title->setFont(f);
        m_titleRow->addWidget(m_title, 1);

        ChromeControl *closeBtn = new ChromeControl(I_CLOSE, QString(), m_entryPanel, m_host.chromeStyle);
        closeBtn->setObjectName(QString::fromUtf8("closeSearch"));
        closeBtn->setAccessibleName(QCoreApplication::translate("SearchWindow", "Закрыть"));
        closeBtn->setIconScale(1.45);
        const int closeSize = qMax(56, qRound(72 * uiScale));
        closeBtn->setFixedSize(closeSize, closeSize);
        connect(closeBtn, &QPushButton::clicked, [this]() { close(); });
        m_closeBtn = closeBtn;
        m_titleRow->addWidget(m_closeBtn, 0, Qt::AlignRight | Qt::AlignVCenter);
        panelLayout->addLayout(m_titleRow);

        const int barH = qMax(56, qMax(QFontMetrics(inputFont).height() + 24, qRound(84 * uiScale)));
        const int cellW = qMax(56, qRound(barH * 1.18));

        m_inputBar = new QWidget(m_entryPanel);
        m_inputBar->setObjectName(QString::fromUtf8("searchInputBar"));
        m_inputBar->setAttribute(Qt::WA_StyledBackground, true);
        m_inputBar->setStyleSheet(QString::fromUtf8("QWidget#searchInputBar{background:#fff;border-top:1px solid #000;border-bottom:2px solid #000;}"));
        QHBoxLayout *top = new QHBoxLayout(m_inputBar);
        m_inputRow = top;
        top->setContentsMargins(0, 1, 0, 2);
        top->setSpacing(0);

        m_field = new QueryField(m_inputBar, inputFont);
        m_field->setHorizontalInset(textInset);
        m_field->setFixedHeight(barH);
        m_field->onTap = [this](const QPoint &pos) {
            setCursorPos(m_field->cursorAt(pos));
            if (!isSearchKeyboardVisible()) beginInputProbe();
        };
        top->addWidget(m_field, 1);

        m_nativeField = new QLineEdit(m_inputBar);
        m_nativeField->setObjectName(QString::fromUtf8("systemInputField"));
        m_nativeField->setFont(inputFont);
        m_nativeField->setFixedHeight(barH);
        m_nativeField->setStyleSheet(QString::fromUtf8("QLineEdit{background:#fff;color:#000;border:none;border-radius:0px;padding:0 %1px;}").arg(textInset));
        m_nativeField->hide();
        top->addWidget(m_nativeField, 1);
        connect(m_nativeField, &QLineEdit::textChanged, [this](const QString &text) {
            m_field->setText(text); setCursorPos(m_nativeField->cursorPosition());
        });
        connect(m_nativeField, &QLineEdit::cursorPositionChanged, [this](int, int pos) { setCursorPos(pos); });
        connect(m_nativeField, &QLineEdit::returnPressed, [this]() { submitInput(); });

        const QString barCellQss = QString::fromUtf8(
            "QPushButton{background-color:#FFFFFF;color:#000000;border:none;border-left:1px solid #000000;"
            "border-radius:0px;padding:0px;}"
            "QPushButton:pressed{background-color:#000000;color:#FFFFFF;}"
            "QPushButton[locked=\"true\"]{background-color:#000000;color:#FFFFFF;}");

        m_backspaceBtn = new BuiltinKeyboard::KeyButton(m_inputBar);
        m_backspaceBtn->setObjectName(QString::fromUtf8("nameBackspace"));
        m_backspaceBtn->setAccessibleName(QCoreApplication::translate("SearchWindow", "Очистить поле"));
        m_backspaceBtn->setProperty("role", "ClearInput");
        m_backspaceBtn->setProperty("barCell", true);
        m_backspaceBtn->setFocusPolicy(Qt::NoFocus);
        m_backspaceBtn->setStyleSheet(barCellQss);
        m_backspaceBtn->setFixedSize(cellW, barH);
        connect(m_backspaceBtn, &QPushButton::clicked, this, [this]() {
            m_nativeField->clear();
            m_field->setText(QString());
            setCursorPos(0);
            if (!m_rename && !isSearchKeyboardVisible()) beginInputProbe();
        });
        top->addWidget(m_backspaceBtn);

        m_filterBtn = new BuiltinKeyboard::KeyButton(m_inputBar);
        m_filterBtn->setObjectName(QString::fromUtf8("searchTypeFilter"));
        m_filterBtn->setAccessibleName(QCoreApplication::translate("SearchWindow", "Фильтр по типу файла"));
        m_filterBtn->setProperty("role", "Filter");
        m_filterBtn->setProperty("barCell", true);
        m_filterBtn->setFocusPolicy(Qt::NoFocus);
        m_filterBtn->setStyleSheet(barCellQss);
        m_filterBtn->setFixedSize(cellW, barH);
        connect(m_filterBtn, &QPushButton::clicked, this, [this]() {
            const bool show = m_scopeChoices->isHidden();
            m_scopeChoices->setVisible(show);
            m_scopeLabel->setVisible(!show);
        });
        top->addWidget(m_filterBtn);

        panelLayout->addWidget(m_inputBar);
        lay->addWidget(m_entryPanel);

        m_scopeBar = new QWidget(this);
        m_scopeBar->setObjectName(QString::fromUtf8("searchScopeBar"));
        m_scopeBar->setAttribute(Qt::WA_StyledBackground, true);
        m_scopeBar->setStyleSheet(QString::fromUtf8("QWidget#searchScopeBar{background:#fff;border-bottom:1px solid #000;}"));
        QHBoxLayout *scopeLay = new QHBoxLayout(m_scopeBar);
        scopeLay->setContentsMargins(textInset, qMax(6, qRound(10 * uiScale)), textInset, qMax(6, qRound(10 * uiScale)));
        scopeLay->setSpacing(0);
        m_scopeLabel = new QLabel(m_scopeBar);
        m_scopeLabel->setObjectName(QString::fromUtf8("searchScopeLabel"));
        QFont scopeFont(face);
        scopeFont.setPixelSize(qMax(12, qRound(25 * uiScale)));
        scopeFont.setLetterSpacing(QFont::AbsoluteSpacing, qMax(0.5, 0.8 * uiScale));
        m_scopeLabel->setFont(scopeFont);
        scopeLay->addWidget(m_scopeLabel, 1);
        m_scopeChoices = new QWidget(m_scopeBar);
        auto *choices = new QHBoxLayout(m_scopeChoices);
        choices->setContentsMargins(0, 0, 0, 0);
        choices->setSpacing(qMax(4, qRound(6 * uiScale)));
        const QString labels[] = {
            QCoreApplication::translate("SearchWindow", "Все"),
            QCoreApplication::translate("SearchWindow", "Книги"),
            QCoreApplication::translate("SearchWindow", "Текст"),
            QCoreApplication::translate("SearchWindow", "Изображения"),
            QCoreApplication::translate("SearchWindow", "Архивы")
        };
        for (int i = 0; i < int(SearchScope::Count); ++i) {
            auto *button = new QPushButton(labels[i], m_scopeChoices);
            button->setFont(scopeFont);
            button->setFocusPolicy(Qt::NoFocus);
            button->setMinimumHeight(qMax(32, qRound(44 * uiScale)));
            button->setCheckable(true);
            button->setStyleSheet(QStringLiteral("QPushButton{border:1px solid black;background:white;color:black;}"
                "QPushButton:checked,QPushButton:pressed{background:black;color:white;}"));
            choices->addWidget(button, 1);
            m_scopeButtons.append(button);
            connect(button, &QPushButton::clicked, this, [this, i]() { setSearchScope(SearchScope(i)); });
        }
        m_scopeLabel->hide();
        m_scopeBar->setFixedHeight(qMax(32, qRound(44 * uiScale)) + 2 * qMax(6, qRound(10 * uiScale)) + 1);
        scopeLay->addWidget(m_scopeChoices, 1);
        lay->addWidget(m_scopeBar);

        m_hintBox = new QWidget(this);
        QHBoxLayout *hintLay = new QHBoxLayout(m_hintBox);
        hintLay->setContentsMargins(textInset, qMax(10, qRound(18 * uiScale)), textInset, qMax(6, qRound(10 * uiScale)));
        hintLay->setSpacing(0);
        m_hintLabel = new QLabel(
            QCoreApplication::translate("SearchWindow", "Поиск не учитывает регистр. Нажмите «Поиск» на клавиатуре, чтобы начать."),
            m_hintBox);
        m_hintLabel->setObjectName(QString::fromUtf8("searchHintLabel"));
        QFont hintFont(face);
        hintFont.setPixelSize(qMax(13, qRound(m_host.settings().messagePx * 0.92)));
        m_hintLabel->setFont(hintFont);
        m_hintLabel->setStyleSheet(QString::fromUtf8("QLabel#searchHintLabel{color:#505050;background:transparent;}"));
        m_hintLabel->setWordWrap(true);
        hintLay->addWidget(m_hintLabel, 1);
        lay->addWidget(m_hintBox);

        // Клавиатура в стиле Plato: 4 ряда, геометрия считается от ширины окна.
        m_fKey = fKey; m_fFunc = fFunc;
        m_kbBox = new QWidget(this);
        m_kbLay = new QVBoxLayout(m_kbBox);
        m_kbLay->setContentsMargins(12, 6, 12, 0);
        m_kbLay->setSpacing(6);

        // Меню раскладок открывается долгим нажатием на Space.
        m_menu = new QFrame(this);
        m_menu->setFrameShape(QFrame::NoFrame);
        m_menu->setStyleSheet(QString::fromUtf8("QFrame{background-color:#FFFFFF;border:1px solid #000000;}"));
        QVBoxLayout *mv = new QVBoxLayout(m_menu);
        mv->setContentsMargins(4, 4, 4, 4);
        mv->setSpacing(4);
        for (int i = 0; i < BuiltinKeyboard::KB.size(); ++i) {
            QPushButton *b = new QPushButton(BuiltinKeyboard::layoutName(i), m_menu);
            b->setFont(m_fFunc);
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet(BuiltinKeyboard::keyQss());
            connect(b, &QPushButton::clicked, this, [this, i]() { setLayoutIndex(i); });
            mv->addWidget(b);
        }
        QPushButton *bCloseMenu = new QPushButton(QCoreApplication::translate("SearchWindow", "Закрыть"), m_menu);
        bCloseMenu->setFont(m_fFunc);
        bCloseMenu->setFocusPolicy(Qt::NoFocus);
        bCloseMenu->setStyleSheet(BuiltinKeyboard::keyQss());
        connect(bCloseMenu, &QPushButton::clicked, this, [this]() { m_menu->hide(); });
        mv->addWidget(bCloseMenu);
        m_menu->hide();

        m_longTimer.setSingleShot(true);
        m_longTimer.setInterval(m_host.settings().longTapMs);
        connect(&m_longTimer, &QTimer::timeout, this, [this]() {
            if (m_longBtn) { m_longFired = true; onLongPress(m_longBtn); }
        });

        m_list = new QTreeWidget(this);
        setupResultList(m_list, fList, textInset);
        lay->addWidget(m_list, 1);

        m_rescanShade = new QWidget(this);
        m_rescanShade->setStyleSheet(QString::fromUtf8("background-color:rgba(0,0,0,50);"));
        m_rescanShade->hide();
        m_rescanCard = buildConfirmationCard(this, fList, fList, m_host.settings().confirmation);
        m_rescanCard.yesButton->setText(QCoreApplication::translate("SearchWindow", "Обновить и открыть"));
        connect(m_rescanCard.noButton, &QPushButton::clicked, this, [this]() { hideRescanMenu(); });
        connect(m_rescanCard.yesButton, &QPushButton::clicked, this,
                [this]() { runRescanMenuAction(SearchActRescanOpen); });

        m_msg = new FooterNotice(this);
        QFont messageFont(face);
        messageFont.setPixelSize(m_host.settings().messagePx);
        m_msg->setFont(messageFont);
        m_msg->setFixedHeight(QFontMetrics(messageFont).lineSpacing() * 2 + 4);
        m_msg->hide();
        lay->addWidget(m_msg);
        lay->addWidget(m_kbBox);
        m_nativeSpace = new QWidget(this); m_nativeSpace->setFixedHeight(0); m_nativeSpace->hide();
        lay->addWidget(m_nativeSpace);
        m_nativeKeyboard = new NativeKeyboard(this, m_nativeField);
        m_nativeKeyboard->setLogger(m_host.keyboardLogger());
        m_nativeKeyboard->submitted = [this]() { submitInput(); };
        m_nativeKeyboard->heightChanged = [this](int h) {
            if (!m_nativeActive) return;
            if (h <= 0) { m_nativeActive = false; useFallbackInput(); return; }
            m_nativeSpace->setFixedHeight(qMin(h, height())); m_nativeSpace->show();
            placeRescanMenu();
        };
        m_submitTimer.setSingleShot(true);
        connect(&m_submitTimer, &QTimer::timeout, [this]() { m_submitting = false; });
        m_inputTimer.setSingleShot(true); m_inputTimer.setInterval(800);
        connect(&m_inputTimer, &QTimer::timeout, [this]() { finishInputProbe(); });
        if (QGuiApplication::inputMethod())
            connect(QGuiApplication::inputMethod(), &QInputMethod::visibleChanged, this, [this]() { updateSystemInput(); });
        m_msgTimer.setSingleShot(true); m_msgTimer.setInterval(5000);
        connect(&m_msgTimer, &QTimer::timeout, this, [this]() { m_msg->setMessage(QString()); });

        updateScopeUi();
        qApp->installEventFilter(this);
    }

    void setSearchScope(SearchScope scope) {
        m_scopeChoices->hide();
        m_scopeLabel->show();
        const bool changed = m_scope != scope;
        m_scope = scope;
        updateScopeUi();
        if (!changed || !m_hasSearched) return;
        if (!m_field->text().trimmed().isEmpty()) doSearch();
        else {
            m_list->clear(); m_paths.clear(); m_results.clear();
            m_hasSearched = false;
            m_hintBox->show();
            showMsg(QString());
        }
    }

    void startRename(const QString &name, const std::function<QString(const QString &)> &submit, const QString &title,
                     const QString &action = QCoreApplication::translate("SearchWindow", "Готово"), const std::function<void()> &cancelled = std::function<void()>(),
                     int initialCursor = -1) {
        m_rename = submit; m_cancelled = cancelled; m_title->setText(title); m_actionText = action;
        if (m_deviceStatusBox) m_deviceStatusBox->hide();
        if (m_filterBtn) m_filterBtn->hide();
        if (m_scopeBar) m_scopeBar->hide();
        if (m_hintBox) m_hintBox->hide();
        m_backspaceBtn->show();
        // Keep every gap and the error message inside a single opaque form.
        layout()->removeWidget(m_msg);
        layout()->setContentsMargins(0, 0, 0, qMax(6, m_host.settings().gap / 2));
        layout()->setSpacing(0);
        QVBoxLayout *panel = static_cast<QVBoxLayout *>(m_entryPanel->layout());
        panel->setContentsMargins(12, 10, 12, 8);
        if (m_titleRow) m_titleRow->setContentsMargins(0, 0, 0, 0);
        panel->addWidget(m_msg);
        m_msg->show();
        m_entryPanel->setAttribute(Qt::WA_StyledBackground, true);
        m_entryPanel->setAutoFillBackground(true);
        m_entryPanel->setStyleSheet(QString::fromUtf8("QWidget#nameEntryPanel{background:#fff;border:2px solid #000;}"));
        m_inputBar->setStyleSheet(QString::fromUtf8("QWidget#searchInputBar{background:#fff;border:1px solid #000;}"));
        m_inputRow->setContentsMargins(1, 1, 1, 1);
        m_nativeKeyboard->setActionText(action);
        QFont nameFont = m_host.settings().listFont.isEmpty() ? font() : QFont(m_host.settings().listFont);
        nameFont.setPixelSize(qRound(12 * m_host.settings().dpi / 72.0));
        m_field->setFont(nameFont); m_field->setQueryFont(nameFont); m_nativeField->setFont(nameFont);
        const int controlSize = qMax(56, qMax(QFontMetrics(nameFont).height() + 24, m_field->height()));
        m_field->setFixedHeight(controlSize); m_nativeField->setFixedHeight(controlSize);
        m_backspaceBtn->setFixedSize(qMax(56, qRound(controlSize * 1.18)), controlSize);
        m_field->setText(name); setCursorPos(initialCursor < 0 ? name.size() : initialCursor);
        m_list->hide();
        setObjectName(QString::fromUtf8("nameInputOverlay"));
        setAutoFillBackground(false);
        setAttribute(Qt::WA_StyledBackground, true);
        setStyleSheet(QString::fromUtf8("QWidget#nameInputOverlay{background-color:rgba(0,0,0,120);color:#000;} QWidget{background-color:#fff;color:#000;}"));
        static_cast<QVBoxLayout *>(layout())->insertStretch(0, 1);
        updateKeys();
    }
    void restorePlace(const SearchPlace &place) {
        m_field->setText(place.query);
        setCursorPos(place.cursor);
        m_scope = place.scope;
        if (!place.searched || place.showHidden != m_host.settings().showHidden) return;
        setSearchResults(place.results);
        m_keyboardDismissed = true;
        m_kbBox->hide();
        m_restoreRow = place.topRow;
        m_restoreOffset = place.pixelOffset;
    }

    ~SearchWindow() { qApp->removeEventFilter(this); m_host.release(this); }

protected:
    void closeEvent(QCloseEvent *event) override {
        if (!m_rename && !m_host.usbClosing() && m_host.rememberPlace) {
            const QModelIndex top = m_list->indexAt(QPoint(1, 0));
            SearchPlace place;
            place.query = m_field->text();
            place.results = m_results;
            place.cursor = cursorPos();
            place.topRow = top.isValid() ? top.row() : -1;
            place.pixelOffset = top.isValid() ? -m_list->visualRect(top).top() : 0;
            place.searched = m_hasSearched;
            place.scope = m_scope;
            place.showHidden = m_resultsShowHidden;
            m_host.rememberPlace(this, place);
        }
        m_edgeBrightness.cancel();
        m_longTimer.stop(); m_inputTimer.stop(); m_submitTimer.stop(); m_msgTimer.stop();
        qApp->removeEventFilter(this);
        if ((m_inputPending || m_systemInput) && QGuiApplication::inputMethod())
            QGuiApplication::inputMethod()->hide();
        if (m_host.usbClosing()) {
            if (m_nativeField && m_nativeField->hasFocus()) m_nativeField->clearFocus();
            if (m_nativeKeyboard) {
                m_nativeKeyboard->setLogger(std::function<void(const QString &)>());
                // Освобождаем KeyboardFrame и контроллер Nickel синхронно только при
                // внешнем закрытии по сигналу USB, чтобы не удерживать ресурсы клавиатуры
                // перед umount /mnt/onboard. При обычном интерактивном close() (например,
                // из submitInput() по клавише «Готово» при создании папки/переименовании,
                // пока VirtualKeyboard::virtualKeyPress и KeyboardController::keyPress ещё
                // находятся на стеке вызовов) синхронное удаление контроллера приводит к
                // обращению к освобождённому объекту после возврата из сигнала; в штатном
                // пути KeyboardFrame скрывается, а уничтожается в ~SearchWindow() на DeferredDelete.
                m_nativeKeyboard->reset();
            }
        } else if (m_nativeKeyboard) {
            m_nativeKeyboard->hideKeyboard();
        }
        m_nativeActive = false; m_inputPending = false; m_systemInput = false;
        m_host.release(this);
        if (!m_completed && m_cancelled) { const std::function<void()> cancel = m_cancelled; m_cancelled = std::function<void()>(); cancel(); }
        QWidget::closeEvent(event);
    }
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        if (m_deviceStatus && !m_rename) m_deviceStatus->refresh();
        if (!m_rename) updateScopeUi();
        const int w = qMax(240, this->width() - 24);
        if (m_kbBox && m_kbLay->count() && w != m_lastKbWidth) buildKeyboard();
        if (!m_keyboardDismissed || m_rename) beginInputProbe();
        if (m_restoreRow >= 0) {
            layout()->activate();
            m_list->doItemsLayout();
            if (auto *item = m_list->topLevelItem(m_restoreRow)) {
                m_list->scrollToItem(item, QAbstractItemView::PositionAtTop);
                auto *scroll = m_list->verticalScrollBar();
                scroll->setValue(scroll->value() + m_restoreOffset);
            }
            m_restoreRow = -1;
        }
    }
    void hideEvent(QHideEvent *e) override {
        m_edgeBrightness.cancel();
        m_inputTimer.stop();
        m_longTimer.stop();
        m_touchActive = false;
        m_dismissGuardActive = false;
        hideRescanMenu();
        if ((m_inputPending || m_systemInput) && QGuiApplication::inputMethod()) QGuiApplication::inputMethod()->hide();
        if (m_nativeKeyboard) m_nativeKeyboard->hideKeyboard();
        m_nativeActive = false; m_inputPending = false; m_systemInput = false;
        QWidget::hideEvent(e);
    }
    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        const int w = qMax(240, this->width() - 24);
        if (m_kbBox && m_kbLay->count() && w != m_lastKbWidth) buildKeyboard();
        if (m_nativeActive && m_nativeKeyboard) m_nativeKeyboard->place();
        placeRescanMenu();
    }
    bool event(QEvent *e) override { if (handleTouch(e)) return true; return QWidget::event(e); }
    bool eventFilter(QObject *obj, QEvent *e) override {
        if (!isVisible()) return false;
        if (e->type() == QEvent::Paint && m_host.traceEnabled()) {
            m_host.tracePaint(obj, e, this, m_rename ? "name-input" : "search");
            m_host.tracePaint(obj, e, m_entryPanel, "name-input-card");
            m_host.tracePaint(obj, e, m_list->viewport(), "search-results");
            m_host.tracePaint(obj, e, m_kbBox, "search-keyboard");
            m_host.tracePaint(obj, e, m_rescanCard.card, "search-confirmation");
        }
        const QEvent::Type t = e->type();
        if (!(t == QEvent::TouchBegin || t == QEvent::TouchUpdate || t == QEvent::TouchEnd
              || t == QEvent::TouchCancel) || obj == this || !obj->isWidgetType()) return false;
        QWidget *w = static_cast<QWidget *>(obj);
        if ((m_inputPending || m_systemInput || m_nativeActive) && (w == m_nativeField || m_nativeField->isAncestorOf(w))) return false;
        if (m_nativeActive && m_nativeKeyboard->owns(w)) return false;
        if (isAncestorOf(w)) return handleTouch(e);
        if (w == window() || w->isAncestorOf(this)) {
            const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
            if (!pts.isEmpty() && rect().contains(mapFromGlobal(pts.first().screenPos().toPoint())))
                return handleTouch(e);
        }
        return false;
    }

private:
    bool isSearchKeyboardVisible() const {
        return m_nativeActive || m_systemInput || m_inputPending
            || (m_kbBox && m_kbBox->isVisible() && m_kbLay && m_kbLay->count() > 0);
    }
    void dismissSearchKeyboard() {
        m_host.traceAction(m_rename ? "name-input" : "search", "hide-keyboard");
        if (m_rename) return;
        QRect dismissedRect;
        if ((m_nativeActive || m_systemInput || m_inputPending) && height() > 0 && width() > 0) {
            const int spaceH = (m_nativeSpace && m_nativeSpace->height() > 0)
                             ? m_nativeSpace->height()
                             : height() / 2;
            dismissedRect = QRect(0, qMax(0, height() - spaceH), width(), spaceH);
        } else if (m_kbBox && m_kbBox->isVisible() && m_kbLay && m_kbLay->count() > 0) {
            dismissedRect = m_kbBox->geometry();
        }
        m_touchActive = false;
        m_longTimer.stop();
        m_longBtn = nullptr;
        m_longFired = false;
        m_moved = false;
        m_twoFinger = false;
        if (!dismissedRect.isEmpty()) {
            m_dismissedKbRect = dismissedRect;
            m_dismissGuardTimer.restart();
            m_dismissGuardActive = true;
        }
        m_keyboardDismissed = true;
        m_inputTimer.stop();
        if (m_nativeField && m_nativeField->isVisible() && m_nativeField->text() == m_field->text()) {
            setCursorPos(m_nativeField->cursorPosition());
        }
        if ((m_inputPending || m_systemInput) && QGuiApplication::inputMethod())
            QGuiApplication::inputMethod()->hide();
        if (m_nativeKeyboard)
            m_nativeKeyboard->hideKeyboard();
        m_nativeActive = false;
        m_inputPending = false;
        m_systemInput = false;
        if (m_nativeField) m_nativeField->hide();
        if (m_nativeSpace) { m_nativeSpace->setFixedHeight(0); m_nativeSpace->hide(); }
        if (m_menu) m_menu->hide();
        if (m_kbBox) m_kbBox->hide();
        if (m_field) m_field->show();
        placeRescanMenu();
    }
    void beginInputProbe() {
        m_keyboardDismissed = false;
        m_dismissGuardActive = false;
        m_touchActive = false;
        if (m_inputPending || m_systemInput || m_nativeActive) return;
        const int initialCursor = m_cur;
        m_nativeField->setText(m_field->text()); m_nativeField->setCursorPosition(initialCursor);
        m_nativeActive = true;
        if (m_host.settings().nativeKeyboard && m_nativeKeyboard && m_nativeKeyboard->showKeyboard()) {
            m_field->hide(); m_nativeField->show(); m_kbBox->hide();
            m_nativeKeyboard->place(); m_nativeField->setFocus(Qt::OtherFocusReason);
            return;
        }
        m_nativeActive = false;
        if (!m_host.settings().nativeKeyboard || !QGuiApplication::inputMethod() || m_inputMethodUnavailable) { useFallbackInput(); return; }
        m_inputPending = true;
        m_nativeField->setText(m_field->text()); m_nativeField->setCursorPosition(initialCursor);
        m_field->hide(); m_nativeField->show(); m_nativeField->setFocus(Qt::OtherFocusReason);
        m_inputTimer.start(); QGuiApplication::inputMethod()->show();
        updateSystemInput();
    }
    void updateSystemInput() {
        QInputMethod *im = QGuiApplication::inputMethod();
        if (!im || (!m_inputPending && !m_systemInput)) return;
        if (im->isVisible() && isVisible()) {
            m_inputTimer.stop(); m_inputPending = false; m_systemInput = true;
            m_field->hide(); m_nativeField->show(); m_kbBox->hide();
            const int keyboardHeight = qBound(0, qRound(im->keyboardRectangle().height()), height() / 2);
            m_nativeSpace->setFixedHeight(keyboardHeight); m_nativeSpace->setVisible(keyboardHeight > 0);
        } else if (m_systemInput) {
            m_systemInput = false; useFallbackInput();
        }
    }
    void finishInputProbe() {
        if (!m_inputPending) return;
        if (QGuiApplication::inputMethod() && QGuiApplication::inputMethod()->isVisible()) updateSystemInput();
        else { m_inputPending = false; m_inputMethodUnavailable = true; useFallbackInput(); }
    }
    void useFallbackInput() {
        if (!m_kbLay->count()) buildKeyboard();
        m_field->setText(m_nativeField->text()); setCursorPos(m_nativeField->cursorPosition());
        m_nativeField->hide(); m_nativeSpace->hide(); m_field->show(); m_kbBox->show();
    }
    void submitInput() {
        if (m_submitting) return;
        m_submitting = true; m_submitTimer.start(0);
        releaseCombine();
        if (m_rename) { const QString error = m_rename(m_field->text()); if (error.isEmpty()) { m_completed = true; close(); } else showMsg(error); }
        else doSearch();
    }
    void insertText(const QString &s) {
        if (s.isEmpty()) return;
        const int c = cursorPos();
        m_field->setText(m_field->text().left(c) + s + m_field->text().mid(c));
        setCursorPos(c + s.length());
    }
    void insertChar(QChar ch) { insertText(QString(ch)); }
    void backspace() {
        const int c = cursorPos();
        if (c <= 0) return;
        const QString t = m_field->text();
        QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme, t);
        boundaries.setPosition(c); const int previous = boundaries.toPreviousBoundary();
        if (previous < 0) return;
        m_field->setText(t.left(previous) + t.mid(c)); setCursorPos(previous);
    }
    void deleteForward() {
        const int c = cursorPos(); const QString t = m_field->text();
        if (c >= t.length()) return;
        m_field->setText(t.left(c) + t.mid(c + 1));
    }
    void moveCursor(int d) { setCursorPos(cursorPos() + d); }
    int cursorPos() const { return m_cur; }
    void setCursorPos(int c) {
        m_cur = qBound(0, c, m_field->text().length());
        m_field->setCursor(m_cur);
    }
    static int wordStart(const QString &t, int pos) {
        int i = pos;
        while (i > 0 && t.at(i - 1).isSpace()) --i;
        while (i > 0 && !t.at(i - 1).isSpace()) --i;
        return i;
    }
    static int wordEnd(const QString &t, int pos) {
        const int n = t.length(); int i = pos;
        while (i < n && t.at(i).isSpace()) ++i;
        while (i < n && !t.at(i).isSpace()) ++i;
        return i;
    }
    void deleteWord(int dir) {
        const QString t = m_field->text(); const int c = cursorPos();
        if (dir < 0) {
            const int s = wordStart(t, c);
            if (s < c) { m_field->setText(t.left(s) + t.mid(c)); setCursorPos(s); }
        } else {
            const int e = wordEnd(t, c);
            if (e > c) m_field->setText(t.left(c) + t.mid(e));
        }
    }
    void moveWord(int dir) {
        const QString t = m_field->text();
        setCursorPos(dir < 0 ? wordStart(t, cursorPos()) : wordEnd(t, cursorPos()));
    }
    int level() const { return (m_shift > 0 ? 1 : 0) + (m_alt > 0 ? 2 : 0); }
    void releaseModifiers() {
        bool ch = false;
        if (m_shift == 1) { m_shift = 0; ch = true; }
        if (m_alt == 1) { m_alt = 0; ch = true; }
        if (ch) updateKeys();
    }
    void onOutputChar(const QString &s) {
        if (s.length() != 1) return;
        const QChar ch = s.at(0);
        if (m_combine) {
            m_combineBuf += ch;
            if (m_combineBuf.length() > 1) {
                const QHash<QString, QString> &cm = BuiltinKeyboard::combinations();
                if (cm.contains(m_combineBuf)) insertText(cm.value(m_combineBuf));
                m_combineBuf.clear(); m_combine = false; updateKeys();
            }
        } else {
            insertChar(ch);
        }
        if (ch != QLatin1Char(' ')) releaseModifiers();
    }
    void releaseCombine() { m_combine = false; m_combineBuf.clear(); updateKeys(); }
    void onKeyClick(QPushButton *b) {
        m_host.traceAction(m_rename ? "name-input" : "search", "keyboard-key");
        const QString role = b->property("role").toString();
        if (role == "out") { onOutputChar(b->text() == "&&" ? QString::fromUtf8("&") : b->text()); return; }
        if (role == "Sft") { m_shift = BuiltinKeyboard::shiftAfterPress(m_shift, false); updateKeys(); return; }
        if (role == "Alt") { m_alt = (m_alt + 1) % 3; updateKeys(); return; }
        if (role == "Cmb") { m_combine = !m_combine; m_combineBuf.clear(); updateKeys(); return; }
        if (role == "Digit") { insertText(b->text()); return; }
        if (role == "Comma" || role == "Period") { insertText(BuiltinKeyboard::roleLabel(role)); return; }
        const int nextLayout = m_host.keyboardSession.destination(m_layout, role);
        if (nextLayout >= 0) { QTimer::singleShot(0, this, [this, nextLayout]() { setLayoutIndex(nextLayout); }); return; }
        if (role == "Spc") { insertChar(QLatin1Char(' ')); return; }
        if (role == "Ret") {
            submitInput(); return;
        }
        if (role == "DB") { backspace(); return; }
        if (role == "DF") { deleteForward(); return; }
        if (role == "MB") { moveCursor(-1); return; }
        if (role == "MF") { moveCursor(1); }
    }
    void onLongPress(QPushButton *b) {
        const QString digit = b->property("holdDigit").toString();
        if (!digit.isEmpty()) { insertText(m_shift ? digit.toUpper() : digit); return; }
        const QString role = b->property("role").toString();
        if (role == "Sft") { m_shift = BuiltinKeyboard::shiftAfterPress(m_shift, true); updateKeys(); return; }
        if (role == "Spc") { showLayoutMenu(); return; }
        if (role == "DB") { deleteWord(-1); return; }
        if (role == "DF") { deleteWord(1); return; }
        if (role == "MB") { moveWord(-1); return; }
        if (role == "MF") { moveWord(1); }
    }
    QPushButton *buttonAt(const QPoint &p) const {
        for (QWidget *cur = childAt(p); cur && cur != this; cur = cur->parentWidget())
            if (QPushButton *b = qobject_cast<QPushButton *>(cur)) return b;
        return nullptr;
    }

    void buildKeyboard() {
        m_host.traceAction(m_rename ? "name-input" : "search", "build-keyboard");
        // Удаляем старые ряды и кнопки, чтобы не оставалось дублей.
        m_longTimer.stop(); m_longBtn = nullptr; m_longFired = false;
        BuiltinKeyboard::clearKeyRows(m_kbLay, m_btns);

        const int availW = qMax(240, this->width() - 24);
        const int kh = BuiltinKeyboard::keyRowHeight(height());
        const int pad = qMax(2, qRound(availW * BuiltinKeyboard::PADDING_RATIO / BuiltinKeyboard::maxLayoutWidth(BuiltinKeyboard::KB[0])));
        m_lastKbWidth = availW;
        m_kh = kh;

        // Шрифты клавиш рассчитываются от высоты клавиши.
        const int symPx = m_host.settings().keyFontSet ? m_host.settings().keyPx : qMax(10, qRound(kh * 0.52));
        const int funcPx = m_host.settings().functionFontSet ? m_host.settings().functionPx : qMax(8, qRound(kh * 0.34));
        m_fKey.setPixelSize(symPx);   m_fKey.setBold(false);
        m_fFunc.setPixelSize(funcPx); m_fFunc.setBold(false);

        if (m_menu) {
            const QList<QPushButton *> mbs = m_menu->findChildren<QPushButton *>();
            for (int i = 0; i < mbs.size(); ++i) {
                QFont mf = mbs.at(i)->font();
                mf.setPixelSize(funcPx);
                mf.setBold(false);
                mbs.at(i)->setFont(mf);
            }
        }

        BuiltinKeyboard::buildKeyRows(m_kbBox, m_kbLay, m_btns, m_layout, availW, kh, pad, m_fKey, m_fFunc,
                     this, [this](QPushButton *button) { onKeyClick(button); });
        updateKeys();
    }

    void updateKeys() {
        BuiltinKeyboard::updateKeyFaces(m_btns, m_layout, level(), m_shift, m_alt, m_combine, m_rename ? "confirm" : "search",
                       m_rename ? m_actionText : QCoreApplication::translate("SearchWindow", "Поиск"));
    }
    void setLayoutIndex(int i) {
        m_layout = m_host.keyboardSession.select(i);
        m_shift = 0; m_alt = 0; m_combine = false; m_combineBuf.clear();
        m_menu->hide();
        buildKeyboard();
    }
    void showLayoutMenu() {
        const int h = 3 * (m_kh + 4) + 8;
        const int w = qMin(width() - 40, 700);
        int y = m_kbBox->mapTo(this, QPoint(0, 0)).y() - h - 8;
        if (y < 8) y = 8;
        m_menu->setGeometry((width() - w) / 2, y, w, h);
        m_menu->raise();
        m_menu->show();
    }
    void showMsg(const QString &s) {
        m_msg->setMessage(s);
        if (m_rename) {
            m_msgTimer.start();
        } else {
            m_msgTimer.stop();
            if (m_deviceStatus) m_deviceStatus->setStatusText(s);
        }
    }

    static bool isBook(const QString &path) {
        return isBookFileName(path);
    }
    void updateScopeUi() {
        if (m_rename) return;
        if (m_filterBtn) {
            m_filterBtn->setProperty("locked", m_scope != SearchScope::All);
            m_filterBtn->style()->unpolish(m_filterBtn);
            m_filterBtn->style()->polish(m_filterBtn);
            m_filterBtn->update();
        }
        const QString scopes[] = {
            QCoreApplication::translate("SearchWindow", "ОБЛАСТЬ ПОИСКА: ВСЕ ФАЙЛЫ"),
            QCoreApplication::translate("SearchWindow", "ОБЛАСТЬ ПОИСКА: ТОЛЬКО КНИГИ"),
            QCoreApplication::translate("SearchWindow", "ОБЛАСТЬ ПОИСКА: ТЕКСТ"),
            QCoreApplication::translate("SearchWindow", "ОБЛАСТЬ ПОИСКА: ИЗОБРАЖЕНИЯ"),
            QCoreApplication::translate("SearchWindow", "ОБЛАСТЬ ПОИСКА: АРХИВЫ")
        };
        m_scopeLabel->setText(scopes[int(m_scope)]);
        for (int i = 0; i < m_scopeButtons.size(); ++i) m_scopeButtons.at(i)->setChecked(i == int(m_scope));
    }
    void doSearch() {
        m_host.traceAction(m_rename ? "name-input" : "search", "submit-search");
        hideRescanMenu();
        const QString q = m_field->text().trimmed();
        if (q.isEmpty()) { showMsg(QCoreApplication::translate("SearchWindow", "Введите часть названия")); return; }
        const SearchSettings settings = m_host.settings();
        setSearchResults(findLocalFiles(settings.root, q, m_scope, settings.showHidden));
        dismissSearchKeyboard();
        m_host.log(QString::fromUtf8("ksearch results: %1").arg(m_paths.size()));
    }
    void setSearchResults(const QVector<FileSearchResult> &results) {
        m_scopeChoices->hide();
        m_scopeLabel->show();
        m_list->clear(); m_paths.clear();
        m_results = results;
        m_hasSearched = true;
        m_resultsShowHidden = m_host.settings().showHidden;
        for (const FileSearchResult &result : results) {
            m_paths << result.path;
            QTreeWidgetItem *item = new QTreeWidgetItem(m_list);
            item->setText(0, result.name);
            if (!result.relativeParent.isEmpty()) item->setData(0, Qt::UserRole + 1, result.relativeParent);
        }
        if (m_hintBox && !m_rename) m_hintBox->setVisible(m_paths.isEmpty());
        if (m_paths.isEmpty()) showMsg(QCoreApplication::translate("SearchWindow", "Ничего не найдено"));
        else showMsg(QCoreApplication::translate("SearchWindow", "Найдено: %n", nullptr, m_paths.size()));
    }
    enum SearchMenuAction { SearchActClose = 0, SearchActRescanOpen = 1 };
    void placeRescanMenu() {
        if (m_rescanCard.card->isHidden()) return;
        m_rescanShade->setGeometry(rect());
        placeConfirmationCard(this, m_rescanCard.card, m_host.settings().confirmation);
    }
    void hideRescanMenu() {
        m_pendingRescanBook.clear();
        m_rescanCard.card->hide();
        m_rescanShade->hide();
    }
    void showMissingBookMenu(const QString &path) {
        m_pendingRescanBook = path;
        m_rescanCard.text->setText(m_host.missingBookMessage() + QCoreApplication::translate("SearchWindow", "\nОбновить библиотеку и открыть книгу?"));
        m_rescanShade->show(); m_rescanShade->raise();
        m_rescanCard.card->show();
        placeRescanMenu();
        m_rescanCard.card->raise();
    }
    void runRescanMenuAction(int action) {
        const QString bookPath = m_pendingRescanBook;
        hideRescanMenu();
        if (action == SearchActRescanOpen && !bookPath.isEmpty()) rescanAndOpenBook(bookPath);
    }
    void rescanAndOpenBook(const QString &path) {
        if (!safeLocalPath(m_host.settings().root, path) || !QFileInfo(path).isFile()) {
            showMsg(QCoreApplication::translate("SearchWindow", "Ссылка или файл вне накопителя недоступен"));
            return;
        }
        const QString denial = m_host.bookDenial();
        if (!denial.isEmpty()) { showMsg(denial); return; }
        const bool browserWasVisible = m_host.hideBrowser();
        hide();
        QPointer<SearchWindow> self(this);
        const auto closeBrowser = m_host.closeBrowser;
        const auto restoreBrowser = m_host.restoreBrowser;
        m_host.rescanBook(path,
            [self, closeBrowser]() {
                if (self) self->close();
                closeBrowser();
            },
            [self, browserWasVisible, restoreBrowser](const QString &err) {
                restoreBrowser(browserWasVisible);
                if (!self) return;
                self->show();
                self->raise();
                self->showMsg(err);
            });
    }
    void openResult(QTreeWidgetItem *it) {
        hideRescanMenu();
        const int row = m_list->indexOfTopLevelItem(it);
        if (row < 0 || row >= m_paths.size()) return;
        const QString path = m_paths.at(row);
        if (!safeLocalPath(m_host.settings().root, path) || trashSubtreePath(m_host.settings().root, path)) {
            showMsg(QCoreApplication::translate("SearchWindow", "Ссылка недоступна"));
            return;
        }
        if (m_scope == SearchScope::All || !isBook(path)) {
            QWidget *fallbackHost = parentWidget();
            close();
            m_host.openLocalResult(fallbackHost, path, m_scope == SearchScope::All);
            return;
        }
        const QString denial = m_host.bookDenial();
        if (!denial.isEmpty()) { showMsg(denial); return; }
        hide();
        QString err;
        bool missingInLibrary = false;
        if (m_host.openBook(path, err, &missingInLibrary)) {
            close();
            m_host.closeBrowser();
        } else {
            show();
            raise();
            showMsg(err);
            if (missingInLibrary) showMissingBookMenu(path);
        }
    }

    bool handleTouch(QEvent *e) {
        const QEvent::Type t = e->type();
        if (t != QEvent::TouchBegin && t != QEvent::TouchUpdate && t != QEvent::TouchEnd
            && t != QEvent::TouchCancel) return false;
        const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
        const QPoint p = pts.isEmpty() ? QPoint() : mapFromGlobal(pts.first().screenPos().toPoint());
        if (m_edgeBrightness.touch(t, p, pts.size(), size(), !m_rename && m_deviceStatus && inList(p)
                && !m_menu->isVisible() && !m_rescanCard.card->isVisible(), [this](int level) {
                    m_deviceStatus->showBrightness(level);
                    m_deviceStatus->hideBrightnessSoon();
                })) {
            m_touchActive = false;
            m_longTimer.stop(); m_longBtn = nullptr; m_longFired = false; m_twoFinger = false;
            e->accept(); return true;
        }
        switch (t) {
        case QEvent::TouchBegin: {
            if (m_dismissGuardActive) {
                if (m_dismissGuardTimer.isValid() && m_dismissGuardTimer.elapsed() < 250
                    && m_dismissedKbRect.contains(p)) {
                    m_touchActive = false;
                    e->accept();
                    return true;
                }
                m_dismissGuardActive = false;
            }
            m_touchActive = true;
            m_press.restart(); m_pressPos = p; m_moved = false; m_twoFinger = false;
            m_longBtn = buttonAt(p); m_longFired = false; m_longTimer.stop();
            if (m_longBtn && m_longBtn != m_backspaceBtn && m_longBtn != m_filterBtn
                && (BuiltinKeyboard::hasLongAction(m_longBtn->property("role").toString()) || m_longBtn->property("holdDigit").isValid()))
                m_longTimer.start();
            else m_longBtn = nullptr;
            break;
        }
        case QEvent::TouchUpdate:
            if (!m_touchActive) {
                e->accept();
                return true;
            }
            if (pts.size() >= 2) {
                // Два пальца — перетаскивание списка по среднему положению (как в kobrowse)
                m_longTimer.stop(); m_longBtn = nullptr;
                const qreal y = (mapFromGlobal(pts.at(0).screenPos().toPoint()).y()
                                 + mapFromGlobal(pts.at(1).screenPos().toPoint()).y()) / 2.0;
                if (!m_twoFinger) {
                    m_twoFinger = true;
                    m_twoStartY = y;
                    m_scrollStart = m_list->verticalScrollBar()->value();
                } else if (inList(m_pressPos)) {
                    m_list->verticalScrollBar()->setValue(m_scrollStart - int(y - m_twoStartY));
                }
            } else if (!pts.isEmpty() && (p - m_pressPos).manhattanLength() > m_host.settings().swipePx) {
                m_moved = true; m_longTimer.stop(); m_longBtn = nullptr;
            }
            break;
        case QEvent::TouchEnd:
            m_longTimer.stop();
            if (!m_touchActive) {
                m_longBtn = nullptr; m_longFired = false; m_twoFinger = false;
                e->accept();
                return true;
            }
            m_touchActive = false;
            if (!pts.isEmpty() && !m_twoFinger && !m_longFired) {
                if (!m_moved) {
                    tapAt(p);
                } else if (inList(m_pressPos) && m_list && m_list->verticalScrollBar()) {
                    const int dy = p.y() - m_pressPos.y();
                    if (qAbs(dy) > m_host.settings().swipePx) {
                        QScrollBar *sb = m_list->verticalScrollBar();
                        const int step = qMax(80, m_list->viewport()->height() - 40);
                        sb->setValue(qBound(0, sb->value() + (dy < 0 ? step : -step), sb->maximum()));
                    }
                }
            }
            m_longBtn = nullptr; m_longFired = false; m_twoFinger = false;
            break;
        default:
            m_touchActive = false;
            m_longTimer.stop(); m_longBtn = nullptr; m_longFired = false; m_twoFinger = false;
            break;
        }
        e->accept(); return true;
    }
    bool inList(const QPoint &p) const {
        QWidget *w = childAt(p);
        return w && (w == m_list->viewport() || m_list->viewport()->isAncestorOf(w));
    }
    void tapAt(const QPoint &p) {
        if (m_rescanCard.card->isVisible()) {
            QPushButton *button = buttonAt(p);
            if (button && m_rescanCard.card->isAncestorOf(button)) button->click();
            return;
        }
        if (m_menu && m_menu->isVisible() && !m_menu->geometry().contains(p)) m_menu->hide();
        if (m_nativeField->isVisible()) {
            const QPoint nativePoint = m_nativeField->mapFrom(this, p);
            if (m_nativeField->rect().contains(nativePoint)) {
                m_nativeField->setFocus(Qt::MouseFocusReason);
                m_nativeField->setCursorPosition(m_nativeField->cursorPositionAt(nativePoint)); return;
            }
        }
        const QPoint fp = m_field->mapFrom(this, p);
        if (m_field->isVisible() && m_field->rect().contains(fp)) {
            setCursorPos(m_field->cursorAt(fp));
            if (!isSearchKeyboardVisible()) beginInputProbe();
            return;
        }
        if (m_list->isVisible()) {
            const QPoint vp = m_list->viewport()->mapFrom(this, p);
            if (m_list->viewport()->rect().contains(vp)) {
                QTreeWidgetItem *it = m_list->itemAt(vp);
                if (it) openResult(it);
                return;
            }
        }
        QWidget *w = childAt(p);
        for (QWidget *cur = w; cur && cur != this; cur = cur->parentWidget())
            if (QPushButton *b = qobject_cast<QPushButton *>(cur)) {
                if (b->isEnabled() && b->isVisible()) b->click();
                return;
            }
    }

    QWidget *m_deviceStatusBox = nullptr;
    DeviceStatusBar *m_deviceStatus = nullptr;
    EdgeBrightness m_edgeBrightness{this};
    QLabel *m_title;
    FooterNotice *m_msg;
    const SearchHost m_host;
    QueryField *m_field;
    QLineEdit *m_nativeField = nullptr;
    QWidget *m_nativeSpace = nullptr;
    NativeKeyboard *m_nativeKeyboard = nullptr;
    bool m_nativeActive = false, m_submitting = false;
    QTimer m_submitTimer;
    QTimer m_inputTimer;
    bool m_inputPending = false, m_systemInput = false;
    QTreeWidget *m_list;
    ConfirmationCardUi m_rescanCard;
    QWidget *m_rescanShade = nullptr;
    QString m_pendingRescanBook;
    QPushButton *m_closeBtn = nullptr, *m_backspaceBtn = nullptr, *m_filterBtn = nullptr;
    QWidget *m_entryPanel = nullptr, *m_inputBar = nullptr, *m_scopeBar = nullptr, *m_hintBox = nullptr;
    QLabel *m_scopeLabel = nullptr, *m_hintLabel = nullptr;
    QWidget *m_scopeChoices = nullptr;
    QVector<QPushButton *> m_scopeButtons;
    SearchScope m_scope = SearchScope::All;
    bool m_hasSearched = false, m_keyboardDismissed = false, m_inputMethodUnavailable = false;
    QHBoxLayout *m_titleRow = nullptr, *m_inputRow = nullptr;
    QWidget *m_kbBox = nullptr;
    QVBoxLayout *m_kbLay = nullptr;
    QFrame *m_menu = nullptr;
    QVector<QPushButton *> m_btns;
    QFont m_fKey, m_fFunc;
    QStringList m_paths;
    QVector<FileSearchResult> m_results;
    bool m_resultsShowHidden = false;
    int m_restoreRow = -1, m_restoreOffset = 0;
    std::function<QString(const QString &)> m_rename;
    std::function<void()> m_cancelled;
    bool m_completed = false;
    QString m_actionText;
    int m_layout, m_cur = 0;
    int m_shift, m_alt;
    bool m_combine;
    QString m_combineBuf;
    QPushButton *m_longBtn = nullptr;
    bool m_longFired = false;
    QTimer m_longTimer;
    int m_lastKbWidth = 0;
    int m_kh = 40;
    QElapsedTimer m_press;
    QPoint m_pressPos;
    bool m_moved = false;
    bool m_twoFinger = false;
    bool m_touchActive = false;
    bool m_dismissGuardActive = false;
    QRect m_dismissedKbRect;
    QElapsedTimer m_dismissGuardTimer;
    qreal m_twoStartY = 0;
    int m_scrollStart = 0;
    QTimer m_msgTimer;
};

class NameInputWindow : public SearchWindow {
public:
    explicit NameInputWindow(QWidget *parent, const SearchHost &host) : SearchWindow(parent, host) {}
};

#endif
