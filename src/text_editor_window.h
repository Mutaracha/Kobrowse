#ifndef KOBROWSE_TEXT_EDITOR_WINDOW_H
#define KOBROWSE_TEXT_EDITOR_WINDOW_H

#include <QCoreApplication>
#include <QFontDatabase>
#include "builtin_keyboard_view.h"
#include "code_text_edit.h"
#include "confirmation_card.h"
#include "device_status.h"
#include "edge_brightness.h"
#include "footer_notice.h"
#include "native_keyboard.h"
#include "text_document.h"
#include "window_chrome.h"
#include <QApplication>
#include <QClipboard>
#include <QMimeData>
#include <QLineEdit>
#include <QRegularExpression>
#include <QInputMethod>
#include <QTouchEvent>
#include <QUrl>

struct TextEditorSettings {
    double dpi;
    int buttonPx, messagePx, textPx, gap, buttonHeight, longTapMs, swipePx, keyPx, functionPx;
    bool keyFontSet, functionFontSet;
    QString listFont;
    ConfirmationMetrics confirmation;
    int codePx;
};

struct TextEditorHost {
    TextEditorSettings (*settings)();
    QFont (*bodyFont)(), (*buttonFont)(), (*titleFont)();
    ChromeStyleProvider chromeStyle;
    BuiltinKeyboard::Session &keyboardSession;
    bool (*screenshots)(), (*usbClosing)(), (*traceEnabled)();
    void (*release)(QWidget *);
    void (*traceAction)(const char *);
    void (*tracePaint)(QObject *, QEvent *, const QWidget *, const char *);
    void (*error)(const QString &);
    std::function<void(const QString &)> (*keyboardLogger)();
    void (*profile)(const QString &);
    void (*batterySample)(const QString &, qint64);
};

// Встроенное окно просмотра и редактирования текстовых файлов (.txt, .log, .md, .json, .ini и др.).

class TextEditorWindow : public QWidget {
#ifdef KOBROWSE_SETTINGS_TEST
    friend class SettingsUiTest;
#endif
public:
    TextEditorWindow(QWidget *parent, const QString &root, const QString &trash, const QString &path,
                     const TextDocumentData &doc, bool allowAdds, bool allowKobo, bool startInEditMode,
                     const TextEditorHost &host, const std::function<void()> &onSaved = std::function<void()>(),
                     const QElapsedTimer &openClock = QElapsedTimer(), bool staged = false)
        : QWidget(parent), m_host(host), m_openClock(openClock),
          m_root(root), m_trash(trash), m_path(path),
          m_rawText(doc.text), m_savedText(doc.text),
          m_encoding(doc.encoding), m_diskDigest(doc.diskDigest), m_lineEndings(doc.lineEndings),
          m_crlf(doc.crlf), m_readOnly(doc.readOnly),
          m_isMarkdown(path.endsWith(QString::fromUtf8(".md"), Qt::CaseInsensitive)),
          m_renderMarkdown(m_isMarkdown),
          m_allowAdds(allowAdds), m_allowKobo(allowKobo),
          m_startInEditMode(startInEditMode && !doc.readOnly),
          m_onSaved(onSaved)
    {
        if (m_openClock.isValid()) { static unsigned nextId = 0; m_profileId = ++nextId; }
        setObjectName(QString::fromUtf8("textEditorWindow"));
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_AcceptTouchEvents);
        setAutoFillBackground(true);
        setStyleSheet(QString::fromUtf8("QWidget{background:white;color:black;}"
                         "QPushButton{border:none;background:transparent;padding:0;}"));

        const QString face = m_host.bodyFont().family();
        const double uiScale = m_host.settings().dpi / 300.0;
        m_fKey = QFont(face);
        m_fFunc = QFont(face);
        QFont fBtn = m_host.buttonFont();
        fBtn.setPixelSize(qMax(14, qRound(m_host.settings().buttonPx * 0.88)));
        QFont fSmall = m_host.bodyFont();
        fSmall.setPixelSize(qMax(12, qRound(m_host.settings().messagePx * 0.85)));
        m_docPx = qMax(12, m_host.settings().textPx > 0 ? m_host.settings().textPx : qRound(m_host.settings().dpi * 10 / 72.0));

        QVBoxLayout *lay = new QVBoxLayout(this);
        lay->setContentsMargins(m_host.settings().gap, qMax(4, qRound(8 * uiScale)), m_host.settings().gap, m_host.settings().gap);
        lay->setSpacing(qMax(6, m_host.settings().gap / 2));

        m_deviceStatus = new DeviceStatusBar(this, QString::fromUtf8("/sys/class/power_supply"), m_root);
        m_deviceStatus->setScreenshotProvider(m_host.screenshots);
        QFont statusFont = m_host.bodyFont();
        statusFont.setPixelSize(qMax(12, qRound(26 * uiScale)));
        m_deviceStatus->setStatusFont(statusFont);
        m_deviceStatus->setScale(uiScale);
        lay->addWidget(m_deviceStatus);

        const int headSize = qMax(56, qRound(72 * uiScale));
        m_header = new QWidget(this);
        QHBoxLayout *head = new QHBoxLayout(m_header);
        head->setContentsMargins(qRound(20 * uiScale), 0, 0, 0);
        head->setSpacing(qMax(8, m_host.settings().gap / 2));

        m_titleLabel = new QLabel(m_header);
        m_titleLabel->setObjectName(QString::fromUtf8("textEditorTitle"));
        QFont titleFont = m_host.titleFont();
        titleFont.setPixelSize(qMax(20, qRound(m_host.settings().messagePx * 1.45)));
        titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        titleFont.setWordSpacing(0);
        titleFont.setStretch(QFont::Unstretched);
        titleFont.setBold(false);
        m_titleLabel->setFont(titleFont);
        m_titleLabel->setTextFormat(Qt::PlainText);
        m_titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_titleBaseFont = titleFont;
        m_dirtyMark = new QLabel(m_header);
        m_dirtyMark->setFont(titleFont);
        m_dirtyMark->setFixedWidth(QFontMetrics(titleFont).width(QLatin1Char('*')));
        head->addWidget(m_dirtyMark);
        head->addWidget(m_titleLabel, 1);

        QFont pillFont = fBtn;
        pillFont.setBold(true);
        const int pillH = qMax(40, qRound(m_host.settings().buttonHeight * 0.78));
        const QString outlinePillQss = QString::fromUtf8(
            "QPushButton{background:white;color:black;border:2px solid black;border-radius:6px;padding:6px 14px;}"
            "QPushButton:pressed{background:black;color:white;}"
            "QPushButton:disabled{background:#f2f2f2;color:#777777;border:2px solid #888888;}");
        const QString primaryPillQss = QString::fromUtf8(
            "QPushButton{background:black;color:white;border:2px solid black;border-radius:6px;padding:6px 14px;}"
            "QPushButton:pressed{background:white;color:black;}"
            "QPushButton:disabled{background:#eeeeee;color:#666666;border:2px solid #888888;}");

        m_mdToggleBtn = new QPushButton(m_header);
        m_mdToggleBtn->setObjectName(QString::fromUtf8("textEditorMdToggle"));
        m_mdToggleBtn->setFont(pillFont);
        m_mdToggleBtn->setFocusPolicy(Qt::NoFocus);
        m_mdToggleBtn->setMinimumHeight(pillH);
        m_mdToggleBtn->setStyleSheet(outlinePillQss);
        connect(m_mdToggleBtn, &QPushButton::clicked, this, [this]() {
            if (m_editMode || !m_isMarkdown) return;
            closeTextNavigation(false);
            m_renderMarkdown = !m_renderMarkdown;
            refreshDocumentContent(true);
            updateHeaderAndFooter();
        });
        head->addWidget(m_mdToggleBtn);

        m_editBtn = new QPushButton(m_header);
        m_editBtn->setObjectName(QString::fromUtf8("textEditorEdit"));
        m_editBtn->setFont(pillFont);
        m_editBtn->setFocusPolicy(Qt::NoFocus);
        m_editBtn->setMinimumHeight(pillH);
        m_editBtn->setStyleSheet(outlinePillQss);
        connect(m_editBtn, &QPushButton::clicked, this, [this]() {
            if (!m_readOnly) setEditMode(!m_editMode);
        });
        m_editBtn->setText(QCoreApplication::translate("TextEditor", "Просмотр"));
        const int viewWidth = m_editBtn->sizeHint().width();
        m_editBtn->setText(QCoreApplication::translate("TextEditor", "Править"));
        m_editBtn->setFixedWidth(qMax(viewWidth, m_editBtn->sizeHint().width()));

        m_saveBtn = new QPushButton(QCoreApplication::translate("TextEditor", "Сохранить"), m_header);
        m_saveBtn->setObjectName(QString::fromUtf8("textEditorSave"));
        m_saveBtn->setFont(pillFont);
        m_saveBtn->setFocusPolicy(Qt::NoFocus);
        m_saveBtn->setMinimumHeight(pillH);
        m_saveBtn->setStyleSheet(primaryPillQss);
        connect(m_saveBtn, &QPushButton::clicked, this, [this]() { saveDocument(); });
        head->addWidget(m_saveBtn);
        head->addWidget(m_editBtn);

        m_closeBtn = new ChromeControl(I_CLOSE, QString(), m_header, m_host.chromeStyle);
        m_closeBtn->setObjectName(QString::fromUtf8("closeTextEditor"));
        m_closeBtn->setAccessibleName(QCoreApplication::translate("TextEditor", "Закрыть текстовый файл"));
        m_closeBtn->setIconScale(1.45);
        m_closeBtn->setFixedSize(headSize, headSize);
        connect(m_closeBtn, &QPushButton::clicked, this, [this]() { requestClose(); });
        head->addWidget(m_closeBtn);

        lay->addWidget(m_header);

        m_editor = new CodeTextEdit(this, m_host.settings().dpi);
        m_editor->typingPaintTrace = [this](const char *reason) { m_host.traceAction(!std::strcmp(reason, "line") ? "typing-paint-line" :
                !std::strcmp(reason, "wrap") ? "typing-paint-full-wrap" :
                !std::strcmp(reason, "block-change") ? "typing-paint-full-block" :
                !std::strcmp(reason, "scroll") ? "typing-paint-full-scroll" : "typing-paint-full-other"); };
        m_editor->setPaginationProfiling(m_profileId != 0);
        preferPartialEink(this);
        preferPartialEink(m_editor);
        preferPartialEink(m_editor->viewport());
        m_editor->setObjectName(QString::fromUtf8("textEditorView"));
        m_editor->setAcceptRichText(false);
        m_editor->setAttribute(Qt::WA_InputMethodEnabled, false);
        m_editor->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        m_editor->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_editor->setFrameShape(QFrame::NoFrame);
        m_editor->setStyleSheet(QString::fromUtf8(
            "QTextEdit#textEditorView{background:white;color:black;border-top:2px solid black;"
            "border-bottom:1px solid black;padding:0px;}"));
        applyDocumentFont();
        connect(m_editor, &QTextEdit::textChanged, this, [this]() {
            if (m_syncingEditor || !m_editMode) return;
            if (m_selectText && m_selectText->isChecked()) m_selectText->setChecked(false);
            m_rawText = m_editor->toPlainText();
            const bool nowDirty = (m_rawText != m_savedText);
            if (m_dirty != nowDirty) {
                m_dirty = nowDirty;
                updateHeaderAndFooter();
            } else {
                if (m_saveBtn) m_saveBtn->setEnabled(m_dirty);
                updateStatusLine();
            }
        });
        connect(m_editor->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int) { updatePagination(); });
        connect(m_editor->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int) { updatePagination(); });
        lay->addWidget(m_editor, 1);

        m_textActions = new QWidget(this);
        auto *textActions = new QHBoxLayout(m_textActions);
        textActions->setContentsMargins(0, 0, 0, 0);
        textActions->setSpacing(qMax(4, m_host.settings().gap / 2));
        const auto actionButton = [&](Icon icon, const QString &label, const char *name) {
            auto *button = new ChromeControl(icon, QString(), m_textActions, m_host.chromeStyle);
            button->setFunctionKeyStyle();
            button->setIconScale(1.45);
            button->setAccessibleName(label);
            button->setToolTip(label);
            button->setObjectName(QString::fromLatin1(name));
            button->setMinimumHeight(pillH);
            textActions->addWidget(button, 1);
            return button;
        };
        m_selectText = actionButton(I_TEXT_SELECT, QCoreApplication::translate("TextEditor", "Выделить"), "textSelect");
        m_selectText->setCheckable(true);
        m_copyText = actionButton(I_COPY, QCoreApplication::translate("TextEditor", "Копировать"), "textCopy");
        m_cutText = actionButton(I_CUT, QCoreApplication::translate("TextEditor", "Вырезать"), "textCut");
        m_pasteText = actionButton(I_CLIPBOARD, QCoreApplication::translate("TextEditor", "Вставить"), "textPaste");
        m_undoText = actionButton(I_UNDO, QCoreApplication::translate("TextEditor", "Отменить"), "textUndo");
        m_redoText = actionButton(I_REDO, QCoreApplication::translate("TextEditor", "Вернуть"), "textRedo");
        connect(m_selectText, &QPushButton::toggled, this, [this](bool on) {
            QTextCursor cursor = m_editor->textCursor();
            cursor.clearSelection();
            m_editor->setTextCursor(cursor);
            if (on) showNotice(QCoreApplication::translate("TextEditor", "Коснитесь конца выделения"));
        });
        connect(m_copyText, &QPushButton::clicked, this, [this]() {
            m_editor->copy();
            if (m_selectText->isChecked()) m_selectText->setChecked(false);
            else { QTextCursor cursor = m_editor->textCursor(); cursor.clearSelection(); m_editor->setTextCursor(cursor); }
        });
        connect(m_cutText, &QPushButton::clicked, this, [this]() { m_editor->cut(); });
        connect(m_pasteText, &QPushButton::clicked, this, [this]() { m_editor->paste(); });
        connect(m_undoText, &QPushButton::clicked, this, [this]() { m_editor->undo(); });
        connect(m_redoText, &QPushButton::clicked, this, [this]() { m_editor->redo(); });
        connect(m_editor, &QTextEdit::selectionChanged, this, [this]() { updateTextActions(); });
        connect(m_editor, &QTextEdit::undoAvailable, this, [this](bool) { updateTextActions(); });
        connect(m_editor, &QTextEdit::redoAvailable, this, [this](bool) { updateTextActions(); });
        connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this]() { updateTextActions(); });
        m_findEdit = actionButton(I_SEARCH, QCoreApplication::translate("TextEditor", "Найти"), "textFindEdit");
        m_findEdit->setCheckable(true);
        connect(m_findEdit, &QPushButton::clicked, this, [this]() { toggleNavigation(); });
        m_textActions->hide();
        lay->addWidget(m_textActions);

        m_footer = new QWidget(this);
        QHBoxLayout *foot = new QHBoxLayout(m_footer);
        foot->setContentsMargins(0, 0, 0, 0);
        foot->setSpacing(qMax(8, m_host.settings().gap / 2));

        const int navBtnSize = qMax(44, qRound(m_host.settings().buttonHeight * 0.85));
        m_prevPage = new ChromeControl(I_CHEV_UP, QString(), m_footer, m_host.chromeStyle);
        m_prevPage->setObjectName(QString::fromUtf8("textEditorPrevPage"));
        m_prevPage->setAccessibleName(QCoreApplication::translate("TextEditor", "Предыдущая страница"));
        m_prevPage->setFixedSize(navBtnSize, navBtnSize);
        connect(m_prevPage, &QPushButton::clicked, this, [this]() { turnPage(-1); });
        foot->addWidget(m_prevPage);

        m_pageLabel = new QPushButton(QString::fromUtf8("1 / 1"), m_footer);
        m_pageLabel->setFocusPolicy(Qt::NoFocus);
        m_pageLabel->setFixedHeight(navBtnSize);
        m_pageLabel->setAttribute(Qt::WA_AcceptTouchEvents);
        m_pageLabel->setStyleSheet(QString::fromUtf8("QPushButton{border:0;background:white;color:black;padding:0;}"));
        connect(m_pageLabel, &QPushButton::clicked, this, [this]() { openPageJump(); });
        m_pageLabel->setObjectName(QString::fromUtf8("textEditorPage"));
        m_pageLabel->setFont(fSmall);
        foot->addWidget(m_pageLabel);

        m_nextPage = new ChromeControl(I_CHEV_DOWN, QString(), m_footer, m_host.chromeStyle);
        m_nextPage->setObjectName(QString::fromUtf8("textEditorNextPage"));
        m_nextPage->setAccessibleName(QCoreApplication::translate("TextEditor", "Следующая страница"));
        m_nextPage->setFixedSize(navBtnSize, navBtnSize);
        connect(m_nextPage, &QPushButton::clicked, this, [this]() { turnPage(1); });
        foot->addWidget(m_nextPage);

        m_findView = new QPushButton(QCoreApplication::translate("TextEditor", "Найти"), m_footer);
        m_findView->setObjectName(QStringLiteral("textFindView"));
        m_findView->setFont(fSmall);
        m_findView->setFocusPolicy(Qt::NoFocus);
        m_findView->setMinimumHeight(navBtnSize);
        connect(m_findView, &QPushButton::clicked, this, [this]() { toggleNavigation(); });
        foot->addWidget(m_findView);
        foot->addStretch(1);

        m_encodingLabel = new QLabel(m_footer);
        m_encodingLabel->setObjectName(QString::fromUtf8("textEditorEncoding"));
        m_encodingLabel->setFont(fSmall);
        m_encodingLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        foot->addWidget(m_encodingLabel);

        lay->addWidget(m_footer);

        m_navigation = new QWidget(this);
        auto *nav = new QHBoxLayout(m_navigation);
        nav->setContentsMargins(0, 0, 0, 0);
        m_navigationInput = new QLineEdit(m_navigation);
        m_navigationInput->setObjectName(QStringLiteral("textNavigationInput"));
        m_navigationInput->setFont(fBtn);
        m_navigationInput->setMaxLength(256);
        m_navigationInput->setPlaceholderText(QCoreApplication::translate("TextEditor", "Найти в тексте"));
        m_navigationInput->setMinimumHeight(navBtnSize);
        m_navigationInput->setAttribute(Qt::WA_InputMethodEnabled, false);
        nav->addWidget(m_navigationInput, 1);
        const auto navButton = [&](const QString &text) {
            auto *button = new QPushButton(text, m_navigation);
            button->setFont(fBtn);
            button->setMinimumSize(navBtnSize, navBtnSize);
            button->setStyleSheet(outlinePillQss);
            button->setFocusPolicy(Qt::NoFocus);
            nav->addWidget(button);
            return button;
        };
        m_navigationPrev = navButton(QString::fromUtf8("↑"));
        m_navigationPrev->setAccessibleName(QCoreApplication::translate("TextEditor", "Предыдущее совпадение"));
        m_navigationNext = navButton(QString::fromUtf8("↓"));
        m_navigationNext->setAccessibleName(QCoreApplication::translate("TextEditor", "Следующее совпадение"));
        connect(m_navigationPrev, &QPushButton::clicked, this, [this]() { submitNavigation(true); });
        connect(m_navigationNext, &QPushButton::clicked, this, [this]() { submitNavigation(); });
        connect(m_navigationInput, &QLineEdit::returnPressed, this, [this]() { submitNavigation(); });
        m_navigation->hide();
        lay->insertWidget(lay->indexOf(m_textActions), m_navigation);

        // Встроенная клавиатура Nickel (многострочный QTextEdit) + резервная раскладка.
        m_nativeSpace = new QWidget(this);
        m_nativeSpace->setFixedHeight(0);
        m_nativeSpace->hide();
        lay->addWidget(m_nativeSpace);

        m_nativeKeyboard = new NativeKeyboard(this, m_editor);
        m_nativeKeyboard->setActionText(QCoreApplication::translate("TextEditor", "Готово"));
        m_nativeKeyboard->setLogger(m_host.keyboardLogger());
        m_nativeKeyboard->heightChanged = [this](int height) {
            m_nativeSpace->setFixedHeight(qMax(0, height));
            m_nativeSpace->setVisible(height > 0);
        };
        m_nativeKeyboard->submitted = [this]() {
            QTimer::singleShot(0, this, [this]() {
                if (m_editMode && !m_navigationOpen) setEditMode(false);
            });
        };

        m_kbBox = new QWidget(this);
        m_kbBox->setObjectName(QString::fromUtf8("textEditorFallbackKb"));
        preferPartialEink(m_kbBox);
        m_kbLay = new QVBoxLayout(m_kbBox);
        m_kbLay->setContentsMargins(0, 0, 0, 0);
        m_kbBox->hide();
        lay->addWidget(m_kbBox);

        m_layoutMenu = new QWidget(this);
        m_layoutMenu->setStyleSheet(QString::fromUtf8("background-color:#FFFFFF;border:1px solid #000000;"));
        QVBoxLayout *ml = new QVBoxLayout(m_layoutMenu);
        ml->setContentsMargins(4, 4, 4, 4);
        ml->setSpacing(4);
        for (int i = 0; i < BuiltinKeyboard::KB.size(); ++i) {
            QPushButton *b = new QPushButton(BuiltinKeyboard::layoutName(i), m_layoutMenu);
            b->setFocusPolicy(Qt::NoFocus);
            b->setStyleSheet(BuiltinKeyboard::keyQss());
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
            connect(b, &QPushButton::clicked, this, [this, i]() { setLayoutIndex(i); });
            ml->addWidget(b);
        }
        m_layoutMenu->hide();

        m_confirmShade = new QWidget(this);
        m_confirmShade->setObjectName(QString::fromUtf8("pickerShade"));
        // Keep a modal input shield without dirtying the entire background.
        m_confirmShade->setAttribute(Qt::WA_NoSystemBackground);
        preferPartialEink(m_confirmShade);
        m_confirmShade->hide();

        QFont confirmTextFont = m_host.bodyFont();
        confirmTextFont.setPixelSize(m_host.settings().buttonPx);
        QFont confirmBtnFont = confirmTextFont;
        confirmBtnFont.setPixelSize(m_host.settings().buttonPx + qRound(m_host.settings().dpi * 2 / 72.0));
        const ConfirmationCardUi confirmUi = buildConfirmationCard(this, confirmTextFont, confirmBtnFont, m_host.settings().confirmation);
        m_confirm = confirmUi.card;
        preferPartialEink(m_confirm);
        m_confirmText = confirmUi.text;
        m_confirmNo = confirmUi.noButton;
        m_confirmYes = confirmUi.yesButton;
        connect(m_confirmNo, &QPushButton::clicked, this, [this]() {
            m_confirm->hide();
            m_confirmShade->hide();
            m_pageJumpOpen = false;
            m_saveCopyOffer = false;
        });
        connect(m_confirmYes, &QPushButton::clicked, this, [this]() {
            const int page = m_pageInput.toInt();
            if (m_pageJumpOpen && (page < 1 || page > m_editor->pageCount())) return;
            m_confirm->hide();
            m_confirmShade->hide();
            if (m_pageJumpOpen) {
                m_pageJumpOpen = false;
                m_editor->goToPage(page - 1);
                updatePagination();
                return;
            }
            if (m_saveCopyOffer) {
                m_saveCopyOffer = false;
                saveDocument(true);
                return;
            }
            m_dirty = false;
            close();
        });

        m_longTimer.setSingleShot(true);
        m_longTimer.setInterval(m_host.settings().longTapMs);
        connect(&m_longTimer, &QTimer::timeout, this, [this]() {
            if (!m_longBtn) {
                if (m_editorDrag && m_editMode && !m_navigationOpen) selectAtHold(m_pressPos);
                return;
            }
            m_longFired = true;
            m_longBtn->setDown(false);
            onLongPress(m_longBtn);
        });

        m_noticeTimer.setSingleShot(true);
        m_noticeTimer.setInterval(4000);
        connect(&m_noticeTimer, &QTimer::timeout, this, [this]() {
            if (m_deviceStatus) m_deviceStatus->setStatusText(QString());
        });

        m_editor->setReadOnly(true);
        if (staged) {
            m_prepareOpeningText = true;
            m_editor->beginOpeningLayout();
        }
        // Opening directly into edit mode creates only the editable document.
        if (!m_startInEditMode && !staged) refreshDocumentContent(false);
        updateHeaderAndFooter();
        qApp->installEventFilter(this);
    }

    ~TextEditorWindow() override {
        qApp->removeEventFilter(this);
        m_host.release(this);
    }

    void requestClose() {
        if (m_editMode && m_editor) {
            m_rawText = m_editor->toPlainText();
            m_dirty = (m_rawText != m_savedText);
        }
        if (m_dirty) {
            m_saveCopyOffer = false;
            m_pageJumpOpen = false;
            if (m_pagePad) m_pagePad->hide();
            m_confirmYes->setEnabled(true);
            m_confirmText->setText(QCoreApplication::translate("TextEditor", "В файле «%1» есть несохранённые изменения.\nЗакрыть без сохранения?")
                                   .arg(QFileInfo(m_path).fileName()));
            m_confirmNo->setText(QCoreApplication::translate("TextEditor", "Отмена"));
            m_confirmYes->setText(QCoreApplication::translate("TextEditor", "Закрыть"));
            m_confirmShade->setGeometry(rect());
            m_confirmShade->show();
            m_confirmShade->raise();
            placeConfirmationCard(this, m_confirm, m_host.settings().confirmation);
            m_confirm->show();
            m_confirm->raise();
            return;
        }
        close();
    }

    bool saveDocument(bool copy = false) {
        if (m_host.usbClosing()) return false;
        if (m_readOnly) {
            showNotice(QCoreApplication::translate("TextEditor", "Файл открыт только для чтения"));
            return false;
        }
        if (m_editMode && m_editor) m_rawText = m_editor->toPlainText();
        QString destination = m_path;
        if (copy) {
            const QFileInfo original(m_path);
            const QString name = original.fileName();
            const int dot = name.lastIndexOf(QLatin1Char('.'));
            const QString stem = dot > 0 ? name.left(dot) : name;
            const QString suffix = dot > 0 ? name.mid(dot) : QString();
            const QDir directory(original.absolutePath());
            for (int n = 1; ; ++n) {
                destination = directory.filePath(stem + QString::fromLatin1(" (%1)").arg(n) + suffix);
                const QFileInfo candidate(destination);
                if (!candidate.exists() && !candidate.isSymLink()) break;
            }
        }
        QString error;
        bool conflict = false;
        TextDocumentEncoding usedEncoding = m_encoding;
        QByteArray savedDigest;
        TextSaveOptions options;
        if (!copy && !m_diskDigest.isEmpty()) options.expectedDigest = &m_diskDigest;
        options.conflict = &conflict;
        options.lineEndings = &m_lineEndings;
        options.savedDigest = &savedDigest;
        options.createOnly = copy;
        options.preserveEncoding = true;
        if (!saveTextDocument(m_root, m_trash, destination, m_rawText, usedEncoding, m_crlf,
                              m_allowAdds, m_allowKobo, error, options)) {
            if (conflict) {
                m_pageJumpOpen = false;
                m_saveCopyOffer = true;
                if (m_pagePad) m_pagePad->hide();
                m_confirmText->setText(QCoreApplication::translate("TextEditor", "Файл изменился вне редактора. Сохранить правки отдельной копией?"));
                m_confirmYes->setText(QCoreApplication::translate("TextEditor", "Сохранить копию"));
                m_confirmYes->setEnabled(true);
                m_confirmNo->setText(QCoreApplication::translate("TextEditor", "Отмена"));
                m_confirmShade->setGeometry(rect());
                m_confirmShade->show(); m_confirmShade->raise();
                placeConfirmationCard(this, m_confirm, m_host.settings().confirmation);
                m_confirm->show(); m_confirm->raise();
                return false;
            }
            m_host.error(QString::fromUtf8("text save failed (%1): %2").arg(destination, error));
            showNotice(error.isEmpty() ? QCoreApplication::translate("TextEditor", "Не удалось сохранить файл") : error);
            return false;
        }
        m_path = destination;
        m_savedText = m_rawText;
        m_diskDigest = savedDigest;
        m_lineEndings = textLineEndingsForSave(m_lineEndings, m_rawText.count(QLatin1Char('\n')), m_crlf);
        m_encoding = usedEncoding;
        m_dirty = false;
        updateHeaderAndFooter();
        showNotice(copy ? QCoreApplication::translate("TextEditor", "Копия сохранена: %1").arg(QFileInfo(destination).fileName())
                        : QCoreApplication::translate("TextEditor", "Сохранено"));
        if (m_onSaved) m_onSaved();
        return true;
    }

    unsigned profileId() const { return m_profileId; }
    QString openingShowProfile() const {
        return QStringLiteral("show_event_ms=%1 visible_paginate_ms=%2 qt_layout_ms=%3 line_scan_ms=%4")
            .arg(m_showEventMs).arg(m_visiblePaginateMs).arg(m_editor->qtLayoutMs()).arg(m_editor->lineScanMs());
    }

    void setEditMode(bool enable) {
        m_editor->flushTypingPaint("mode-change");
        if (m_readOnly) enable = false;
        if (m_editMode == enable) return;
        QElapsedTimer phase;
        const bool profile = m_profileId && m_host.profile;
        if (profile) {
            phase.start();
            if (enable) { m_editClock = phase; m_editPaintPending = true; }
            else { m_editClock.invalidate(); m_editPaintPending = false; }
        }
        const int beforeLayout = m_editor->layoutPasses();
        qint64 setupMs = 0, cursorMs = 0, keyboardMs = 0, relayoutMs = 0;
        // Raw view and editor share character offsets, including wrapped lines.
        const int sourceAnchor = m_editor->lineNumbersVisible()
            ? m_editor->cursorForPosition(QPoint(0, qRound(m_editor->document()->documentMargin()) + 2)).position() : 0;
        const int editedPosition = enable ? -1 : m_editor->textCursor().position();
        if (!enable && m_editor) {
            m_rawText = m_editor->toPlainText();
            m_dirty = (m_rawText != m_savedText);
        }
        m_host.traceAction(enable ? "edit-mode" : "view-mode");
        closeTextNavigation(false);
        sampleBattery(enable ? QStringLiteral("edit") : QStringLiteral("view"));
        m_editMode = enable;
        m_layoutMenu->hide();
        m_footer->setVisible(!m_editMode);
        m_selectText->setChecked(false);
        m_textActions->setVisible(m_editMode);
        updateTextActions();
        if (profile) setupMs = phase.elapsed();
        if (m_editMode) {
            m_editor->setReadOnly(false);
            m_editor->setAttribute(Qt::WA_InputMethodEnabled, false);
            refreshDocumentContent(false, true);
            if (profile) phase.restart();
            QTextCursor cur = m_editor->textCursor();
            cur.setPosition(qBound(0, sourceAnchor, m_editor->document()->characterCount() - 1));
            m_editor->setTextCursor(cur);
            if (profile) cursorMs = phase.restart();
            activateEditorKeyboard();
            if (profile) keyboardMs = phase.restart();
            m_editor->rebuildPagination(true);
            layout()->activate();
            QScrollBar *scroll = m_editor->verticalScrollBar();
            const int topInset = qRound(m_editor->document()->documentMargin());
            scroll->setValue(scroll->value() + m_editor->cursorRect(cur).top() - topInset);
            if (profile) relayoutMs = phase.restart();
        } else {
            deactivateEditorKeyboard();
            m_editor->setReadOnly(true);
            // Rendered Markdown does not share the source's character offsets.
            // Return to its paginated source; the MD preview remains a toggle.
            if (m_isMarkdown) m_renderMarkdown = false;
            updateHeaderAndFooter();
            layout()->activate();
            refreshDocumentContent(false, true);
            m_editor->goToPageContainingPosition(editedPosition);
        }
        updateHeaderAndFooter();
        updatePagination();
        if (profile && enable && m_editClock.isValid()) {
            const qint64 totalMs = m_editClock.elapsed();
            queueProfile(QStringLiteral("edit transition: setup_ms=%1 prepare_ms=%2 paginate_ms=%3 cursor_ms=%4 keyboard_ms=%5 relayout_ms=%6 finish_ms=%7 total_ms=%8")
                .arg(setupMs).arg(m_prepareMs).arg(m_documentPaginateMs).arg(cursorMs)
                .arg(keyboardMs).arg(relayoutMs).arg(phase.elapsed()).arg(totalMs));
        } else if (profile && !enable) {
            queueProfile(QStringLiteral("view transition: total_ms=%1 prepare_ms=%2 paginate_ms=%3 layout_passes=%4")
                .arg(phase.elapsed() + setupMs)
                .arg(m_prepareMs).arg(m_documentPaginateMs).arg(m_editor->layoutPasses() - beforeLayout));
        }
    }

    bool stepOpeningLayout() {
        if (m_prepareOpeningText) {
            // Insert large documents only after the covered editor has its
            // final viewport; avoid starting a layout at constructor width.
            m_prepareOpeningText = false;
            layout()->activate();
            refreshDocumentContent(false);
        }
        if (!m_editor->stepOpeningLayout()) return false;
        updatePagination();
        queueProfile(QStringLiteral("opening layout complete: from_open_ms=%1 qt_layout_ms=%2 line_scan_ms=%3 prepare_ms=%4 slices=%5")
            .arg(m_openClock.isValid() ? m_openClock.elapsed() : 0)
            .arg(m_editor->qtLayoutMs()).arg(m_editor->lineScanMs()).arg(m_prepareMs).arg(m_editor->openingSlices()));
        return true;
    }

    void refreshConfiguredFont() {
        m_docPx = qMax(12, m_host.settings().textPx > 0 ? m_host.settings().textPx : qRound(m_host.settings().dpi * 10 / 72.0));
        applyDocumentFont();
        refreshDocumentContent(true);
        updatePagination();
    }

protected:
    void showEvent(QShowEvent *e) override {
        const bool initialProfile = m_profileId && !m_showProfileCaptured;
        QElapsedTimer phase;
        if (initialProfile) phase.start();
        QWidget::showEvent(e);
        if (!m_batteryClockStarted) {
            m_batteryElapsed.start();
            m_batteryClockStarted = true;
            sampleBattery(QStringLiteral("open"));
        }
        if (m_deviceStatus) m_deviceStatus->refresh();
        updateHeaderAndFooter();
        if (m_startInEditMode) {
            m_startInEditMode = false;
            setEditMode(true);
        } else if (m_editMode) {
            activateEditorKeyboard();
        } else if (m_editor) {
            const qint64 before = initialProfile ? phase.elapsed() : 0;
            m_editor->rebuildPagination(false);
            updatePagination();
            if (initialProfile) m_visiblePaginateMs = phase.elapsed() - before;
        }
        if (initialProfile) {
            m_showEventMs = phase.elapsed();
            m_showProfileCaptured = true;
        }
        QTimer::singleShot(0, this, [this, initialProfile]() {
            const qint64 sinceOpen = initialProfile ? m_openClock.elapsed() : 0;
            if (m_editor && !m_editMode && m_isMarkdown && m_renderMarkdown
            && m_markdownFitWidth != markdownFitWidth() && !m_editor->document()->isEmpty())
            refreshDocumentContent(true);
        else if (m_editor) m_editor->rebuildPagination(m_editMode);
            updatePagination();
            if (initialProfile) queueProfile(QStringLiteral("deferred paginate: from_open_ms=%1 work_ms=%2 mode=%3")
                .arg(sinceOpen).arg(m_openClock.elapsed() - sinceOpen)
                .arg(m_editMode ? QStringLiteral("edit") : QStringLiteral("view")));
        });
    }

    void hideEvent(QHideEvent *e) override {
        m_edgeBrightness.cancel();
        m_touchActive = false;
        m_editorDrag = false;
        m_moved = false;
        m_longTimer.stop();
        m_longBtn = nullptr;
        if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
        m_layoutMenu->hide();
        deactivateEditorKeyboard();
        QWidget::hideEvent(e);
    }

    void closeEvent(QCloseEvent *e) override {
        sampleBattery(QStringLiteral("close"));
        m_longTimer.stop();
        m_noticeTimer.stop();
        qApp->removeEventFilter(this);
        if (QGuiApplication::inputMethod()) QGuiApplication::inputMethod()->hide();
        if (m_host.usbClosing()) {
            if (m_editor && m_editor->hasFocus()) m_editor->clearFocus();
            if (m_nativeKeyboard) {
                m_nativeKeyboard->setLogger(std::function<void(const QString &)>());
                m_nativeKeyboard->reset();
            }
        } else if (m_nativeKeyboard) {
            m_nativeKeyboard->hideKeyboard();
        }
        m_nativeActive = false;
        m_host.release(this);
        QWidget::closeEvent(e);
    }

    void resizeEvent(QResizeEvent *e) override {
        const bool profile = m_profileId && !m_openPaintSeen;
        QElapsedTimer phase;
        if (profile) phase.start();
        QWidget::resizeEvent(e);
        if (m_confirm && m_confirm->isVisible()) {
            m_confirmShade->setGeometry(rect());
            placeConfirmationCard(this, m_confirm, m_host.settings().confirmation, m_pageJumpOpen);
        }
        if (m_editMode || m_navigationOpen) {
            if (m_nativeActive && m_nativeKeyboard) {
                m_nativeKeyboard->place();
            } else if (m_kbBox && m_kbBox->isVisible()) {
                const int w = qMax(240, width() - 2 * m_host.settings().gap);
                if (w != m_lastKbWidth) buildFallbackKeyboard();
            }
        }
        const qint64 beforePagination = profile ? phase.elapsed() : 0;
        if (m_editor && !m_editMode && m_isMarkdown && m_renderMarkdown
            && m_markdownFitWidth != markdownFitWidth() && !m_editor->document()->isEmpty())
            refreshDocumentContent(true);
        else if (m_editor) m_editor->rebuildPagination(m_editMode);
        if (profile) m_resizePaginateMs += phase.elapsed() - beforePagination;
        updateHeaderAndFooter();
        updatePagination();
        if (profile) { m_resizeMs += phase.elapsed(); ++m_resizeCount; }
    }

    bool event(QEvent *e) override {
        if (handleTouch(e)) return true;
        return QWidget::event(e);
    }

    bool eventFilter(QObject *obj, QEvent *e) override {
        if (!isVisible()) return false;
        if (e->type() == QEvent::Paint && m_profileId && obj == m_editor->viewport()) {
            if (!m_openPaintSeen) {
                m_openPaintSeen = true;
                queueProfile(QStringLiteral("first viewport paint: from_open_ms=%1 resize_ms=%2 resize_paginate_ms=%3 resize_count=%4")
                    .arg(m_openClock.elapsed()).arg(m_resizeMs).arg(m_resizePaginateMs).arg(m_resizeCount));
            }
            if (m_editPaintPending) {
                m_editPaintPending = false;
                queueProfile(QStringLiteral("first edit viewport paint: from_edit_ms=%1").arg(m_editClock.elapsed()));
            }
        }
        if (e->type() == QEvent::Paint && m_host.traceEnabled()) {
            m_host.tracePaint(obj, e, this, "text-editor");
            m_host.tracePaint(obj, e, m_editor->viewport(), "editor-viewport");
            m_host.tracePaint(obj, e, m_editor->gutterWidget(), "editor-gutter");
            m_host.tracePaint(obj, e, m_kbBox, "editor-keyboard");
            m_host.tracePaint(obj, e, m_confirm, "editor-confirmation");
        }
        const QEvent::Type t = e->type();
        if (!(t == QEvent::TouchBegin || t == QEvent::TouchUpdate || t == QEvent::TouchEnd
              || t == QEvent::TouchCancel) || obj == this || !obj->isWidgetType())
            return false;
        QWidget *w = static_cast<QWidget *>(obj);
        if (!m_confirm->isVisible()) {
            if (m_nativeActive && m_nativeKeyboard && m_nativeKeyboard->owns(w)) return false;
        }
        if (isAncestorOf(w)) return handleTouch(e);
        if (w == window() || w->isAncestorOf(this)) {
            const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
            if (!pts.isEmpty()) {
                const QPoint localPos = mapFromGlobal(pts.first().screenPos().toPoint());
                if (!m_confirm->isVisible() && m_nativeActive && m_nativeSpace
                    && m_nativeSpace->isVisible() && m_nativeSpace->geometry().contains(localPos))
                    return false;
                if (rect().contains(localPos))
                    return handleTouch(e);
            }
        }
        return false;
    }

private:
    void applyDocumentFont() {
        QFont docFont = m_host.settings().listFont.isEmpty() ? m_host.bodyFont() : QFont(m_host.settings().listFont);
        docFont.setPixelSize(m_docPx);
        docFont.setLetterSpacing(QFont::AbsoluteSpacing, 0);
        docFont.setWordSpacing(0);
        docFont.setStretch(QFont::Unstretched);
        m_editor->setFont(docFont);
        m_editor->document()->setDefaultFont(docFont);
        m_editor->setCursorWidth(0);
        m_editor->updateGutterMetrics();
    }

    static bool hasLongUnbrokenRun(const QString &s) {
        int run = 0;
        for (int i = 0; i < s.size(); ++i) {
            const QChar ch = s.at(i);
            if (ch.isSpace()) run = 0;
            else if (++run > 4096) return true;
        }
        return false;
    }

    void queueProfile(const QString &line) {
        if (!m_profileId || !m_host.profile) return;
        const auto logger = m_host.profile;
        const unsigned id = m_profileId;
        QTimer::singleShot(0, this, [logger, id, line]() {
            logger(QStringLiteral("text profile: id=%1 %2").arg(id).arg(line));
        });
    }

    int markdownFitWidth() const {
        // Reserve the editor's two viewport insets, document margins and
        // code padding. Use window width even before the viewport is shown.
        const int inset = qMax(8, qRound(10 * m_host.settings().dpi / 300.0));
        return qMax(1, width() - 2 * inset - qCeil(2 * m_editor->document()->documentMargin()) - 20);
    }

    void refreshDocumentContent(bool keepScrollRatio, bool keepSource = false) {
        QElapsedTimer phase;
        if (m_profileId) phase.start();
        const int prevPage = m_editor ? m_editor->currentPageIndex() : 0;
        const int prevCount = m_editor ? m_editor->pageCount() : 1;
        const bool renderedMd = (!m_editMode && m_isMarkdown && m_renderMarkdown);
        m_syncingEditor = true;
        m_editor->setLineNumbersVisible(!renderedMd);
        const auto wrap = hasLongUnbrokenRun(m_rawText)
            ? QTextOption::WrapAnywhere : QTextOption::WrapAtWordBoundaryOrAnywhere;
        if (m_editor->wordWrapMode() != wrap) m_editor->setWordWrapMode(wrap);
        if (renderedMd) {
            const int markerSize = qMax(8, m_editor->fontMetrics().xHeight());
            static const bool monoRegistered = []() {
                QFontDatabase::addApplicationFont(QStringLiteral(":/kobrowse/markdown-fonts/IBMPlexMono-Bold.ttf"));
                return QFontDatabase::addApplicationFont(QStringLiteral(":/kobrowse/markdown-fonts/IBMPlexMono-Regular.ttf")) >= 0;
            }();
            Q_UNUSED(monoRegistered);
            const int codePx = m_host.settings().codePx;
            m_markdownFitWidth = markdownFitWidth();
            m_editor->setHtml(renderMarkdownToHtml(m_rawText, markerSize, codePx, [this, codePx](const QStringList &lines) {
                if (codePx <= 0) return codePx;
                QFont font(QStringLiteral("IBM Plex Mono"));
                font.setPixelSize(codePx);
                const QFontMetrics metrics(font);
                int widest = 0;
                for (const QString &line : lines) {
                    QString measured(line);
                    measured.replace(QLatin1Char('\t'), QStringLiteral("        "));
                    widest = qMax(widest, metrics.width(measured));
                }
                if (widest <= m_markdownFitWidth) return codePx;
                // Fit moderate overflow without shrinking arbitrary long
                // source lines into unreadable text; those still wrap.
                return qMax(qCeil(codePx * 0.50), int(qint64(codePx) * m_markdownFitWidth / widest));
            }));
            QTextDocument *doc = m_editor->document();
            for (const char *name : {"bullet", "unchecked", "checked"}) {
                QImage image(32, 32, QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::transparent);
                QPainter p(&image);
                p.setRenderHint(QPainter::Antialiasing);
                p.setPen(QPen(Qt::black, 2.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                const QLatin1String kind(name);
                if (kind == QLatin1String("bullet")) {
                    p.setBrush(Qt::black);
                    p.drawEllipse(QPointF(16, 19), 4, 4);
                } else {
                    p.drawRoundedRect(QRectF(3, 3, 26, 26), 2, 2);
                    if (kind == QLatin1String("checked"))
                        p.drawPolyline(QPolygonF() << QPointF(8, 16) << QPointF(14, 22) << QPointF(24, 10));
                }
                p.end();
                doc->addResource(QTextDocument::ImageResource, QUrl(QString::fromUtf8("kobrowse-md:") + kind), image);
            }
            doc->markContentsDirty(0, doc->characterCount());
        } else if (!keepSource || !m_documentIsSource) {
            m_editor->setPlainText(m_rawText);
        }
        m_documentIsSource = !renderedMd;
        m_syncingEditor = false;
        if (m_profileId) m_prepareMs = phase.restart();
        m_editor->rebuildPagination(m_editMode);
        if (keepScrollRatio && prevCount > 1 && m_editor->pageCount() > 1) {
            const int targetPage = qRound(double(prevPage) * double(m_editor->pageCount() - 1) / double(prevCount - 1));
            m_editor->goToPage(targetPage);
        } else {
            m_editor->goToPage(0);
        }
        updatePagination();
        if (m_profileId) {
            m_documentPaginateMs = phase.elapsed();
            if (!m_editMode && !m_showProfileCaptured)
                queueProfile(QStringLiteral("view document: chars=%1 prepare_ms=%2 paginate_ms=%3")
                    .arg(m_rawText.size()).arg(m_prepareMs).arg(m_documentPaginateMs));
        }
    }

    void updateStatusLine() {
        if (!m_encodingLabel) return;
        const int charCount = m_rawText.size();
        const int lineCount = m_rawText.isEmpty()
            ? 0
            : (m_rawText.count(QLatin1Char('\n')) + (m_rawText.endsWith(QLatin1Char('\n')) ? 0 : 1));
        QString enc = textEncodingLabel(m_encoding);
        if (m_lineEndings.contains('D') && !m_lineEndings.contains('L') && !m_lineEndings.contains('R'))
            enc += QStringLiteral(" (CRLF)");
        else if (m_lineEndings.contains('R') && !m_lineEndings.contains('L') && !m_lineEndings.contains('D'))
            enc += QStringLiteral(" (CR)");
        m_encodingLabel->setText(QCoreApplication::translate("TextEditor", "симв.: %1 · строк: %2 · %3")
                                 .arg(charCount).arg(lineCount).arg(enc));
    }

    void updateTextActions() {
        const bool editing = m_editMode && !m_navigationOpen;
        m_selectText->setEnabled(editing);
        m_copyText->setEnabled(editing && m_editor->textCursor().hasSelection());
        m_cutText->setEnabled(m_copyText->isEnabled());
        const QMimeData *clipboard = editing ? QApplication::clipboard()->mimeData() : nullptr;
        m_pasteText->setEnabled(clipboard && clipboard->hasText());
        m_undoText->setEnabled(editing && m_editor->document()->isUndoAvailable());
        m_redoText->setEnabled(editing && m_editor->document()->isRedoAvailable());
    }

    void updateHeaderAndFooter() {
        QString baseTitle = QFileInfo(m_path).fileName();
        m_dirtyMark->setText(m_dirty ? QStringLiteral("*") : QString());
        if (m_readOnly) baseTitle += QCoreApplication::translate("TextEditor", " [чтение]");
        m_mdToggleBtn->setVisible(m_isMarkdown && !m_editMode);
        if (m_isMarkdown)
            m_mdToggleBtn->setText(m_renderMarkdown ? QCoreApplication::translate("TextEditor", "Исходник") : QCoreApplication::translate("TextEditor", "Чтение MD"));

        m_editBtn->setVisible(!m_readOnly);
        m_editBtn->setText(m_editMode ? QCoreApplication::translate("TextEditor", "Просмотр") : QCoreApplication::translate("TextEditor", "Править"));

        m_saveBtn->setVisible(!m_readOnly && m_editMode);
        m_saveBtn->setEnabled(m_dirty);

        // Measure the actual space after the visible buttons have been laid out.
        m_header->layout()->activate();
        const int titleWidth = qMax(1, m_titleLabel->contentsRect().width());
        QFont titleFont = m_titleBaseFont;
        const int minimumPx = qMax(18, qRound(titleFont.pixelSize() * .72));
        while (titleFont.pixelSize() > minimumPx && QFontMetrics(titleFont).width(baseTitle) > titleWidth)
            titleFont.setPixelSize(titleFont.pixelSize() - 1);
        if (m_titleLabel->font() != titleFont) m_titleLabel->setFont(titleFont);
        m_titleLabel->setText(QFontMetrics(titleFont).elidedText(baseTitle, Qt::ElideMiddle, titleWidth));
        m_titleLabel->setToolTip(baseTitle);

        updateStatusLine();
    }

    void updatePagination() {
        if (!m_pageLabel || !m_prevPage || !m_nextPage || !m_editor) return;
        const int totalPages = m_editor->pageCount();
        const int curIdx = qBound(0, m_editor->currentPageIndex(), totalPages - 1);
        const QFontMetrics pfm(m_pageLabel->font());
        int digitW = 0;
        for (char d = '0'; d <= '9'; ++d) digitW = qMax(digitW, pfm.width(QLatin1Char(d)));
        const int digits = QString::number(totalPages).size();
        const int pageW = 2 * digits * digitW + pfm.width(QString::fromUtf8(" / ")) + 4;
        if (m_pageLabel->width() != pageW) m_pageLabel->setFixedWidth(pageW);
        m_pageLabel->setText(QString::fromUtf8("%1 / %2").arg(curIdx + 1).arg(totalPages));
        m_prevPage->setEnabled(curIdx > 0);
        m_nextPage->setEnabled(curIdx + 1 < totalPages);
    }

    void toggleNavigation() {
        if (m_navigationOpen) { closeTextNavigation(); return; }
        m_selectText->setChecked(false);
        deactivateEditorKeyboard();
        m_navigationOpen = true;
        m_findEdit->setChecked(true);
        updateTextActions();
        m_findMatch = QTextCursor();
        m_navigation->show();
        buildFallbackKeyboard();
        m_kbBox->show();
        m_navigationInput->setFocus(Qt::OtherFocusReason);
    }

    void closeTextNavigation(bool restoreKeyboard = true) {
        if (!m_navigationOpen) return;
        m_navigationOpen = false;
        m_findEdit->setChecked(false);
        updateTextActions();
        m_navigation->hide();
        m_layoutMenu->hide();
        m_kbBox->hide();
        m_findMatch = QTextCursor();
        m_editor->setExtraSelections(QList<QTextEdit::ExtraSelection>());
        if (restoreKeyboard && m_editMode) activateEditorKeyboard();
    }

    void revealNavigationCursor(const QTextCursor &cursor) {
        if (m_editMode) {
            QTextCursor insertion = cursor;
            insertion.setPosition(cursor.selectionStart());
            m_editor->setTextCursor(insertion);
            m_editor->ensureWholeCursorLineVisible();
        } else {
            m_editor->rebuildPagination(false);
            m_editor->goToPageContainingPosition(cursor.selectionStart());
        }
    }

    void submitNavigation(bool backwards = false) {
        if (!m_navigationOpen) return;
        const QString input = m_navigationInput->text();
        if (input.isEmpty()) return;
        auto *doc = m_editor->document();
        const auto flags = backwards ? QTextDocument::FindFlags(QTextDocument::FindBackward) : QTextDocument::FindFlags();
        const bool continuing = input == m_findQuery && !m_findMatch.isNull();
        m_findQuery = input;
        QTextCursor origin(doc);
        if (continuing) origin.setPosition(backwards ? m_findMatch.selectionStart() : m_findMatch.selectionEnd());
        else if (backwards) origin.movePosition(QTextCursor::End);
        m_findMatch = doc->find(input, origin, flags);
        if (m_findMatch.isNull() && continuing) {
            origin.movePosition(backwards ? QTextCursor::End : QTextCursor::Start);
            m_findMatch = doc->find(input, origin, flags);
        }
        QList<QTextEdit::ExtraSelection> highlights;
        if (!m_findMatch.isNull()) {
            QTextEdit::ExtraSelection hit;
            hit.cursor = m_findMatch;
            hit.format.setForeground(Qt::white); hit.format.setBackground(Qt::black);
            highlights << hit;
            revealNavigationCursor(m_findMatch);
        } else showNotice(QCoreApplication::translate("TextEditor", "Совпадений нет"));
        m_editor->setExtraSelections(highlights);
    }

    void openPageJump() {
        if (m_navigationOpen || m_editMode || m_editor->pageCount() <= 1 || m_confirm->isVisible()) return;
        const auto update = [this]() {
            m_confirmText->setPage(m_pageInput, m_editor->pageCount());
        };
        if (!m_pagePad) m_pagePad = buildPageKeypad(m_confirm, m_confirmYes->font(), m_pageInput, update,
                                                      [this]() { return m_editor->pageCount(); }, m_host.settings().confirmation);
        m_pageInput.clear();
        m_pageJumpOpen = true;
        m_host.traceAction("open-page-keypad");
        m_pagePad->show();
        m_confirmYes->setText(KobrowseUi::pageGo());
        update();
        m_confirmShade->setGeometry(rect());
        m_confirmShade->show(); m_confirmShade->raise();
        placeConfirmationCard(this, m_confirm, m_host.settings().confirmation, true);
        m_confirm->show(); m_confirm->raise();
    }

    void turnPage(int direction) {
        if (!m_editor || !direction) return;
        m_editor->rebuildPagination(m_editMode);
        const int totalPages = m_editor->pageCount();
        const int nextIdx = qBound(0, m_editor->currentPageIndex() + (direction > 0 ? 1 : -1), totalPages - 1);
        if (nextIdx != m_editor->currentPageIndex()) m_host.traceAction("turn-page");
        m_editor->goToPage(nextIdx);
        updatePagination();
    }

    void sampleBattery(const QString &phase) {
        if (!m_host.batterySample || !m_batteryClockStarted || m_host.usbClosing()) return;
        const qint64 elapsed = phase == QLatin1String("open") ? 0 : m_batteryElapsed.elapsed();
        if (elapsed >= 0) m_host.batterySample(phase, elapsed);
    }

    void showNotice(const QString &msg) {
        if (!m_deviceStatus) return;
        m_deviceStatus->setStatusText(msg);
        m_noticeTimer.start();
    }

    void activateEditorKeyboard() {
        if (!m_editMode) return;
        m_nativeActive = false;
        m_nativeSpace->setFixedHeight(0);
        m_nativeSpace->hide();
        buildFallbackKeyboard();
        m_kbBox->show();
        m_editor->setFocus(Qt::OtherFocusReason);
    }

    void deactivateEditorKeyboard() {
        if (m_nativeKeyboard) m_nativeKeyboard->hideKeyboard();
        m_nativeActive = false;
        m_nativeSpace->setFixedHeight(0);
        m_nativeSpace->hide();
        if (m_kbBox) m_kbBox->hide();
    }

    int level() const { return (m_shift > 0 ? 1 : 0) + (m_alt > 0 ? 2 : 0); }
    void releaseModifiers() {
        bool ch = false;
        if (m_shift == 1) { m_shift = 0; ch = true; }
        if (m_alt == 1) { m_alt = 0; ch = true; }
        if (ch) updateFallbackKeys();
    }
    void insertEditorText(const QString &s) {
        if (m_navigationOpen) { m_navigationInput->insert(s); return; }
        if (!m_editMode || m_readOnly || !m_editor) return;
        m_editor->typingEdit([this, &s]() {
            m_editor->insertPlainText(s);
            m_editor->ensureCursorVisible();
        });
    }
    void onOutputChar(const QString &s) {
        if (s.length() != 1) return;
        const QChar ch = s.at(0);
        if (m_combine) {
            m_combineBuf += ch;
            if (m_combineBuf.length() > 1) {
                const QHash<QString, QString> &cm = BuiltinKeyboard::combinations();
                if (cm.contains(m_combineBuf)) insertEditorText(cm.value(m_combineBuf));
                m_combineBuf.clear();
                m_combine = false;
                updateFallbackKeys();
            }
        } else {
            insertEditorText(QString(ch));
        }
        if (ch != QLatin1Char(' ')) releaseModifiers();
    }
    void onKeyClick(QPushButton *b) {
        if (!b || (!m_navigationOpen && (!m_editMode || m_readOnly))) return;
        m_host.traceAction("keyboard-key");
        const QString role = b->property("role").toString();
        if (role == QString::fromUtf8("out")) { onOutputChar(b->text() == "&&" ? QString::fromUtf8("&") : b->text()); return; }
        if (role == QString::fromUtf8("Sft")) { m_shift = BuiltinKeyboard::shiftAfterPress(m_shift, false); updateFallbackKeys(); return; }
        if (role == QString::fromUtf8("Alt")) { m_alt = (m_alt + 1) % 3; updateFallbackKeys(); return; }
        if (role == QString::fromUtf8("Cmb")) { m_combine = !m_combine; m_combineBuf.clear(); updateFallbackKeys(); return; }
        if (role == QString::fromUtf8("Digit")) { insertEditorText(b->text()); return; }
        if (role == "Comma" || role == "Period") { insertEditorText(BuiltinKeyboard::roleLabel(role)); return; }
        const int nextLayout = m_host.keyboardSession.destination(m_layout, role);
        if (nextLayout >= 0) { QTimer::singleShot(0, this, [this, nextLayout]() { setLayoutIndex(nextLayout); }); return; }
        if (role == QString::fromUtf8("Spc")) { insertEditorText(QString::fromUtf8(" ")); return; }
        if (m_navigationOpen && role == "Ret") { submitNavigation(); return; }
        if (m_navigationOpen && role == "DB") { m_navigationInput->backspace(); return; }
        if (m_navigationOpen && role == "DF") { m_navigationInput->del(); return; }
        if (m_navigationOpen && (role == "MB" || role == "MF")) {
            m_navigationInput->setCursorPosition(qBound(0, m_navigationInput->cursorPosition() + (role == "MB" ? -1 : 1),
                                                       m_navigationInput->text().size())); return;
        }
        if (role == QString::fromUtf8("Ret")) { insertEditorText(QString::fromUtf8("\n")); return; }
        QTextCursor cur = m_editor->textCursor();
        if (role == QString::fromUtf8("DB")) { m_editor->typingEdit([&]() { cur.deletePreviousChar(); m_editor->setTextCursor(cur); }); return; }
        if (role == QString::fromUtf8("DF")) { m_editor->typingEdit([&]() { cur.deleteChar(); m_editor->setTextCursor(cur); }); return; }
        if (role == QString::fromUtf8("MB")) { cur.movePosition(QTextCursor::Left); m_editor->setTextCursor(cur); return; }
        if (role == QString::fromUtf8("MF")) { cur.movePosition(QTextCursor::Right); m_editor->setTextCursor(cur); }
    }
    void onLongPress(QPushButton *b) {
        if (!b || (!m_navigationOpen && (!m_editMode || m_readOnly))) return;
        const QString digit = b->property("holdDigit").toString();
        if (!digit.isEmpty()) { insertEditorText(m_shift ? digit.toUpper() : digit); return; }
        const QString role = b->property("role").toString();
        if (role == "Sft") { m_shift = BuiltinKeyboard::shiftAfterPress(m_shift, true); updateFallbackKeys(); return; }
        if (role == QString::fromUtf8("Spc")) {
            const int h = BuiltinKeyboard::KB.size() * (m_kh + 4) + 8;
            const int w = qMin(width() - 40, 700);
            int y = m_kbBox->mapTo(this, QPoint(0, 0)).y() - h - 8;
            if (y < 8) y = 8;
            m_layoutMenu->setGeometry((width() - w) / 2, y, w, h);
            m_layoutMenu->raise();
            m_layoutMenu->show();
            return;
        }
        if (m_navigationOpen) return;
        QTextCursor cur = m_editor->textCursor();
        if (role == QString::fromUtf8("DB")) { cur.movePosition(QTextCursor::PreviousWord, QTextCursor::KeepAnchor); cur.removeSelectedText(); m_editor->setTextCursor(cur); return; }
        if (role == QString::fromUtf8("DF")) { cur.movePosition(QTextCursor::NextWord, QTextCursor::KeepAnchor); cur.removeSelectedText(); m_editor->setTextCursor(cur); return; }
        if (role == QString::fromUtf8("MB")) { cur.movePosition(QTextCursor::PreviousWord); m_editor->setTextCursor(cur); return; }
        if (role == QString::fromUtf8("MF")) { cur.movePosition(QTextCursor::NextWord); m_editor->setTextCursor(cur); }
    }
    void setLayoutIndex(int i) {
        m_layout = m_host.keyboardSession.select(i);
        m_shift = 0; m_alt = 0; m_combine = false; m_combineBuf.clear();
        m_layoutMenu->hide();
        buildFallbackKeyboard();
    }
    void buildFallbackKeyboard() {
        m_host.traceAction("build-keyboard");
        const bool updatesEnabled = m_kbBox->updatesEnabled();
        if (updatesEnabled) m_kbBox->setUpdatesEnabled(false);
        m_longTimer.stop(); m_longBtn = nullptr; m_longFired = false;
        BuiltinKeyboard::clearKeyRows(m_kbLay, m_btns);

        const int availW = qMax(240, width() - 2 * m_host.settings().gap);
        const int kh = BuiltinKeyboard::keyRowHeight(height());
        // All four layouts have four rows; keep the editor viewport fixed.
        // Spacing is based on the viewport width, not the selected layout.
        const int pad = qMax(2, qRound(availW * BuiltinKeyboard::PADDING_RATIO / BuiltinKeyboard::maxLayoutWidth(BuiltinKeyboard::KB[0])));
        const int keyboardHeight = 4 * kh + 3 * pad;
        if (m_kbBox->height() != keyboardHeight || m_kbBox->minimumHeight() != keyboardHeight)
            m_kbBox->setFixedHeight(keyboardHeight);
        m_lastKbWidth = availW;
        m_kh = kh;

        const int symPx = m_host.settings().keyFontSet ? m_host.settings().keyPx : qMax(10, qRound(kh * 0.52));
        const int funcPx = m_host.settings().functionFontSet ? m_host.settings().functionPx : qMax(8, qRound(kh * 0.34));
        m_fKey.setPixelSize(symPx);   m_fKey.setBold(false);
        m_fFunc.setPixelSize(funcPx); m_fFunc.setBold(false);

        const QList<QPushButton *> mbs = m_layoutMenu->findChildren<QPushButton *>();
        for (int i = 0; i < mbs.size(); ++i) {
            QFont mf = mbs.at(i)->font();
            mf.setPixelSize(funcPx);
            mf.setBold(false);
            mbs.at(i)->setFont(mf);
        }

        m_kbLay->setAlignment(Qt::AlignBottom);
        BuiltinKeyboard::buildKeyRows(m_kbBox, m_kbLay, m_btns, m_layout, availW, kh, pad, m_fKey, m_fFunc,
                     this, [this](QPushButton *button) { onKeyClick(button); });
        updateFallbackKeys();
        if (updatesEnabled) m_kbBox->setUpdatesEnabled(true);
    }
    void updateFallbackKeys() {
        BuiltinKeyboard::updateKeyFaces(m_btns, m_layout, level(), m_shift, m_alt, m_combine);
    }

    QPushButton *buttonAt(const QPoint &p) const {
        for (QWidget *cur = childAt(p); cur && cur != this; cur = cur->parentWidget())
            if (QPushButton *b = qobject_cast<QPushButton *>(cur)) return b;
        return nullptr;
    }
    bool inEditorArea(const QPoint &p) const {
        if (!m_editor || !m_editor->isVisible()) return false;
        return m_editor->rect().contains(m_editor->mapFrom(this, p));
    }

    void selectAtHold(const QPoint &pos) {
        auto *viewport = m_editor->viewport();
        const QPoint vp = viewport->mapFrom(this, pos);
        auto *gutter = m_editor->gutterWidget();
        const bool inGutter = gutter->isVisible() && gutter->rect().contains(gutter->mapFrom(this, pos));
        if (!inGutter && !viewport->rect().contains(vp)) return;
        m_longFired = true;
        QTextCursor cursor = m_editor->cursorForPosition(inGutter ? QPoint(0, vp.y()) : vp);
        const QTextBlock block = cursor.block();
        if (!block.isValid()) return;
        const QString text = block.text();
        if (inGutter) {
            cursor.setPosition(block.position());
            cursor.setPosition(block.position() + text.size(), QTextCursor::KeepAnchor);
        } else {
            static const QRegularExpression words(QStringLiteral("[\\p{L}\\p{M}\\p{N}]+"));
            auto it = words.globalMatch(text);
            bool found = false;
            while (it.hasNext()) {
                const auto match = it.next();
                if (cursor.positionInBlock() < match.capturedStart() || cursor.positionInBlock() > match.capturedEnd()) continue;
                cursor.setPosition(block.position() + match.capturedStart());
                cursor.setPosition(block.position() + match.capturedEnd(), QTextCursor::KeepAnchor);
                found = true;
                break;
            }
            if (!found) return;
        }
        m_editor->setTextCursor(cursor);
        m_editor->setFocus(Qt::OtherFocusReason);
        m_editor->viewport()->update();
    }

    bool handleTouch(QEvent *e) {
        const QEvent::Type t = e->type();
        if (t != QEvent::TouchBegin && t != QEvent::TouchUpdate
            && t != QEvent::TouchEnd && t != QEvent::TouchCancel) return false;
        const QList<QTouchEvent::TouchPoint> pts = static_cast<QTouchEvent *>(e)->touchPoints();
        const QPoint p = pts.isEmpty() ? QPoint() : mapFromGlobal(pts.first().screenPos().toPoint());
        if (m_navigationOpen && !m_confirm->isVisible() && t == QEvent::TouchEnd
            && m_navigationInput->rect().contains(m_navigationInput->mapFrom(this, p))) {
            m_navigationInput->setFocus(Qt::OtherFocusReason);
            m_navigationInput->setCursorPosition(m_navigationInput->cursorPositionAt(m_navigationInput->mapFrom(this, p)));
        }
        if (t == QEvent::TouchBegin && m_deviceStatus) m_deviceStatus->setStatusText(QString());

        if (m_confirm && m_confirm->isVisible()) {
            if (t == QEvent::TouchBegin) {
                QPushButton *b = buttonAt(p);
                m_touchBtn = (b && b->isEnabled() && m_confirm->isAncestorOf(b)) ? b : nullptr;
                if (m_touchBtn) m_touchBtn->setDown(true);
            } else if (t == QEvent::TouchUpdate && m_touchBtn) {
                if (!m_touchBtn->rect().contains(m_touchBtn->mapFrom(this, p))) {
                    m_touchBtn->setDown(false);
                    m_touchBtn = nullptr;
                }
            } else if (t == QEvent::TouchEnd || t == QEvent::TouchCancel) {
                QPushButton *b = m_touchBtn;
                m_touchBtn = nullptr;
                if (b) {
                    b->setDown(false);
                    if (t == QEvent::TouchEnd && b->isEnabled() && b->rect().contains(b->mapFrom(this, p)))
                        b->click();
                }
            }
            e->accept();
            return true;
        }

        if (m_edgeBrightness.touch(t, p, pts.size(), size(), inEditorArea(p) && !m_layoutMenu->isVisible(),
                [this](int level) { m_deviceStatus->showBrightness(level); m_deviceStatus->hideBrightnessSoon(); })) {
            m_touchActive = false;
            m_editorDrag = false;
            m_longTimer.stop();
            m_longBtn = nullptr;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            e->accept();
            return true;
        }

        switch (t) {
        case QEvent::TouchBegin: {
            m_touchActive = true;
            m_pressPos = p;
            m_moved = false;
            m_editorDrag = inEditorArea(p);
            m_scrollStart = m_editor->verticalScrollBar() ? m_editor->verticalScrollBar()->value() : 0;
            m_longTimer.stop();
            m_longFired = false;
            m_longBtn = nullptr;
            QPushButton *b = buttonAt(p);
            m_touchBtn = (b && b->isEnabled()) ? b : nullptr;
            if (m_touchBtn) {
                if (!m_kbBox->isAncestorOf(m_touchBtn)) m_touchBtn->setDown(true);
                if (m_kbBox && m_kbBox->isVisible() && m_kbBox->isAncestorOf(m_touchBtn)
                    && (BuiltinKeyboard::hasLongAction(m_touchBtn->property("role").toString()) || m_touchBtn->property("holdDigit").isValid())) {
                    m_longBtn = m_touchBtn;
                    m_longTimer.start();
                }
            } else if (m_editorDrag && m_editMode && !m_navigationOpen) m_longTimer.start();
            break;
        }
        case QEvent::TouchUpdate:
            if (!m_touchActive) break;
            if (!pts.isEmpty() && (p - m_pressPos).manhattanLength() > m_host.settings().swipePx) {
                m_moved = true;
                m_longTimer.stop();
                m_longBtn = nullptr;
                if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            }
            if (m_moved && m_editorDrag && m_editMode && m_editor->verticalScrollBar()) {
                m_editor->verticalScrollBar()->setValue(m_scrollStart - (p.y() - m_pressPos.y()));
            }
            break;
        case QEvent::TouchEnd:
            if (!m_touchActive) break;
            m_touchActive = false;
            m_longTimer.stop();
            m_longBtn = nullptr;
            if (m_touchBtn) {
                QPushButton *b = m_touchBtn;
                m_touchBtn = nullptr;
                b->setDown(false);
                if (!m_longFired && !m_moved && b->isEnabled() && b->rect().contains(b->mapFrom(this, p)))
                    b->click();
                break;
            }
            if (m_layoutMenu->isVisible()) {
                m_layoutMenu->hide();
                break;
            }
            if (m_editorDrag) {
                m_editorDrag = false;
                if (m_moved && !m_editMode) {
                    const int dy = p.y() - m_pressPos.y();
                    if (qAbs(dy) > m_host.settings().swipePx) turnPage(dy < 0 ? 1 : -1);
                } else if (!m_moved && !m_longFired && m_editMode && !m_navigationOpen) {
                    QPoint vp = m_editor->viewport()->mapFrom(this, p);
                    vp.setX(qBound(0, vp.x(), qMax(0, m_editor->viewport()->width() - 1)));
                    vp.setY(qBound(0, vp.y(), qMax(0, m_editor->viewport()->height() - 1)));
                    const QTextCursor target = m_editor->cursorForPosition(vp);
                    if (m_selectText->isChecked()) {
                        QTextCursor selection = m_editor->textCursor();
                        selection.setPosition(target.position(), QTextCursor::KeepAnchor);
                        m_editor->setTextCursor(selection);
                    } else m_editor->setTextCursor(target);
                    m_editor->setFocus(Qt::OtherFocusReason);
                    m_editor->ensureWholeCursorLineVisible();
                    m_editor->viewport()->update();
                }
            }
            break;
        case QEvent::TouchCancel:
            m_touchActive = false;
            m_editorDrag = false;
            m_longTimer.stop();
            m_longBtn = nullptr;
            if (m_touchBtn) { m_touchBtn->setDown(false); m_touchBtn = nullptr; }
            break;
        default:
            break;
        }
        e->accept();
        return true;
    }

    const TextEditorHost m_host;
    QElapsedTimer m_openClock, m_editClock, m_batteryElapsed;
    bool m_batteryClockStarted = false;
    unsigned m_profileId = 0;
    bool m_openPaintSeen = false, m_editPaintPending = false, m_showProfileCaptured = false;
    int m_resizeCount = 0;
    qint64 m_resizeMs = 0, m_resizePaginateMs = 0, m_showEventMs = 0, m_visiblePaginateMs = 0;
    qint64 m_prepareMs = 0, m_documentPaginateMs = 0;
    EdgeBrightness m_edgeBrightness{this};
    QString m_root, m_trash, m_path;
    QString m_rawText, m_savedText;
    TextDocumentEncoding m_encoding = TextUtf8;
    QByteArray m_diskDigest, m_lineEndings;
    bool m_crlf = false;
    bool m_readOnly = false;
    bool m_isMarkdown = false;
    bool m_renderMarkdown = false;
    bool m_allowAdds = false;
    bool m_allowKobo = false;
    bool m_startInEditMode = false;
    bool m_editMode = false;
    bool m_dirty = false;
    bool m_documentIsSource = false;
    bool m_syncingEditor = false;
    bool m_nativeActive = false;
    std::function<void()> m_onSaved;

    int m_docPx = 24;
    int m_markdownFitWidth = -1;
    DeviceStatusBar *m_deviceStatus = nullptr;
    QWidget *m_header = nullptr;
    ChromeControl *m_closeBtn = nullptr;
    QLabel *m_titleLabel = nullptr, *m_dirtyMark = nullptr;
    QFont m_titleBaseFont;
    QPushButton *m_mdToggleBtn = nullptr;
    QPushButton *m_editBtn = nullptr;
    QPushButton *m_saveBtn = nullptr;
    CodeTextEdit *m_editor = nullptr;
    QPushButton *m_findEdit = nullptr, *m_findView = nullptr;
    QWidget *m_navigation = nullptr;
    QLineEdit *m_navigationInput = nullptr;
    QPushButton *m_navigationPrev = nullptr, *m_navigationNext = nullptr;
    bool m_navigationOpen = false, m_prepareOpeningText = false;
    QTextCursor m_findMatch;
    QString m_findQuery;
    QWidget *m_textActions = nullptr;
    QPushButton *m_selectText = nullptr, *m_copyText = nullptr, *m_pasteText = nullptr, *m_undoText = nullptr;
    QPushButton *m_cutText = nullptr, *m_redoText = nullptr;
    QWidget *m_footer = nullptr;
    ChromeControl *m_prevPage = nullptr;
    ChromeControl *m_nextPage = nullptr;
    QPushButton *m_pageLabel = nullptr;
    QWidget *m_pagePad = nullptr;
    QString m_pageInput;
    bool m_pageJumpOpen = false, m_saveCopyOffer = false;
    QLabel *m_encodingLabel = nullptr;
    QWidget *m_nativeSpace = nullptr;
    NativeKeyboard *m_nativeKeyboard = nullptr;

    QWidget *m_kbBox = nullptr;
    QVBoxLayout *m_kbLay = nullptr;
    QWidget *m_layoutMenu = nullptr;
    QVector<QPushButton *> m_btns;
    QFont m_fKey, m_fFunc;
    int m_layout = m_host.keyboardSession.layout(), m_shift = 0, m_alt = 0;
    bool m_combine = false;
    QString m_combineBuf;
    int m_lastKbWidth = 0, m_kh = 40;

    QWidget *m_confirmShade = nullptr;
    QWidget *m_confirm = nullptr;
    ConfirmationText *m_confirmText = nullptr;
    QPushButton *m_confirmNo = nullptr;
    QPushButton *m_confirmYes = nullptr;

    QPoint m_pressPos;
    bool m_touchActive = false;
    bool m_moved = false;
    bool m_editorDrag = false;
    int m_scrollStart = 0;
    QPushButton *m_touchBtn = nullptr;
    QPushButton *m_longBtn = nullptr;
    bool m_longFired = false;
    QTimer m_longTimer;
    QTimer m_noticeTimer;
};

#endif
