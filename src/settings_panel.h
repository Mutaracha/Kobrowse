#ifndef KOBROWSE_SETTINGS_PANEL_H
#define KOBROWSE_SETTINGS_PANEL_H

#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QVector>
#include <functional>
#include "footer_notice.h"
#include "i18n/ui_text.h"
#include "setting_slider.h"
#include "settings_model.h"
#include "ui_fonts.h"
#include "window_chrome.h"

// Labels pass mouse events to their row; touch is routed by the browser.
class SettingToggleRow : public QWidget {
public:
    explicit SettingToggleRow(QWidget *parent) : QWidget(parent) {}
    QPushButton *toggle = nullptr;
protected:
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) event->accept();
        else QWidget::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->pos()) && toggle && toggle->isEnabled())
            toggle->click();
        else QWidget::mouseReleaseEvent(event);
    }
};

// Рисованный переключатель: одинаково виден на Qt 5 и e-ink.
class SettingSwitch : public QPushButton {
public:
    explicit SettingSwitch(QWidget *parent) : QPushButton(parent) { setCheckable(true); setFocusPolicy(Qt::NoFocus); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing, true);
        const qreal h = qMax(12.0, qMin(height() - 12, width() - 12) * .85);
        const QRectF box((width()-h)/2, (height()-h)/2, h, h);
        const QColor ink = Qt::black;
        p.setPen(QPen(ink, qMax(1.5, h / 20.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(isChecked() ? Qt::black : Qt::white); p.drawRect(box);
        if (isChecked()) {
            p.setPen(QPen(Qt::white, qMax(1.5, h / 20.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPolygonF check; check << QPointF(box.left()+h*.18, box.top()+h*.52)
                << QPointF(box.left()+h*.42, box.top()+h*.75) << QPointF(box.left()+h*.84, box.top()+h*.24);
            p.drawPolyline(check);
        }
    }
};

// Пункты экрана «Настройки»: ключ config.json, подпись, тип, шаг, пределы, знаков после запятой
enum SetType { S_NUM, S_FONT, S_BOOL, S_LANGUAGE, S_KEYBOARD_LANGUAGE };
struct SetItem { const char *key, *label; SetType type; double step, lo, hi; int dec; };
static const SetItem SET_ITEMS[] = {
    { "list_pt",       QT_TRANSLATE_NOOP("KobrowseSettings", "Размер шрифта списка"),    S_NUM,  0.5, 7,   14,   1 },
    { "text_pt",       QT_TRANSLATE_NOOP("KobrowseSettings", "Размер шрифта текста"),    S_NUM,  0.5, 7,   18,   1 },
    { "list_font",     QT_TRANSLATE_NOOP("KobrowseSettings", "Шрифт списка файлов"),    S_FONT, 0,   0,   0,    0 },
    { "long_tap_ms",   QT_TRANSLATE_NOOP("KobrowseSettings", "Долгое нажатие"),         S_NUM,  50,  350, 700,  0 },
    { "allow_adds_edit", QT_TRANSLATE_NOOP("KobrowseSettings", "Разрешить изменение .adds"), S_BOOL, 0, 0, 1, 0 },
    { "allow_kobo_session", QT_TRANSLATE_NOOP("KobrowseSettings", "Разрешить изменение .kobo"), S_BOOL, 0, 0, 1, 0 },
    { "trash_enabled", QT_TRANSLATE_NOOP("KobrowseSettings", "Перемещать удалённое в корзину"), S_BOOL, 0, 0, 1, 0 },
    { "logging_enabled", QT_TRANSLATE_NOOP("KobrowseSettings", "Записывать журнал отладки"), S_BOOL, 0, 0, 1, 0 },
    { "screen_logging_enabled", QT_TRANSLATE_NOOP("KobrowseSettings", "Записывать журнал экрана"), S_BOOL, 0, 0, 1, 0 },
    { "sleep_logging_enabled", QT_TRANSLATE_NOOP("KobrowseSettings", "Записывать журнал сна"), S_BOOL, 0, 0, 1, 0 },
    { "show_hidden",   QT_TRANSLATE_NOOP("KobrowseSettings", "Показывать скрытые файлы"), S_BOOL, 0, 0, 1, 0 },
    { "open_books",    QT_TRANSLATE_NOOP("KobrowseSettings", "Открывать книги в читалке"), S_BOOL, 0, 0, 1, 0 },
    { "hide_kobo_images",   QT_TRANSLATE_NOOP("KobrowseSettings", "Скрывать изображения"),              S_BOOL, 0, 0, 1, 0 },
    { "hide_kobo_text",     QT_TRANSLATE_NOOP("KobrowseSettings", "Скрывать текстовые файлы редактора"), S_BOOL, 0, 0, 1, 0 },
    { "archive_screenshots", QT_TRANSLATE_NOOP("KobrowseSettings", "Скриншоты кнопкой питания"), S_BOOL, 0, 0, 1, 0 },
    { "keyboard_default_language", QT_TRANSLATE_NOOP("KobrowseSettings", "Язык клавиатуры по умолчанию"), S_KEYBOARD_LANGUAGE, 0, 0, 0, 0 },
    { "hide_kobo_dotfiles", QT_TRANSLATE_NOOP("KobrowseSettings", "Скрывать папки и файлы с точкой"),    S_BOOL, 0, 0, 1, 0 },
    { "ui_language", QT_TRANSLATE_NOOP("KobrowseSettings", "Язык"), S_LANGUAGE, 0, 0, 0, 0 },
};
static const int SET_COUNT = int(sizeof(SET_ITEMS) / sizeof(SET_ITEMS[0]));
inline bool isFontSizeSetting(const QString &key) {
    return key == QString::fromUtf8("list_pt") || key == QString::fromUtf8("text_pt") || key == QString::fromUtf8("long_tap_ms");
}
// Inline choices share the same black/white selection feedback as Kobo controls.
class SettingChoiceButton : public QPushButton {
public:
    SettingChoiceButton(const QString &label, const QFont &face, bool preview, QWidget *parent, const int &margin, const qreal &pen)
        : QPushButton(label, parent), m_face(face), m_preview(preview), m_margin(margin), m_pen(pen) {
        setFocusPolicy(Qt::NoFocus);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        const int lines = preview ? 2 : 1;
        setMinimumHeight(qMax(48, QFontMetrics(face).lineSpacing() * lines + 20));
        setAccessibleName(label);
    }
    void setSelected(bool selected) { m_selected = selected; update(); }
    bool isSelected() const { return m_selected; }
    QFont previewFont() const { return m_face; }
    static QString sampleText() { return QCoreApplication::translate("Browser", "Съешь ещё этих мягких булок."); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        const bool selected = m_selected || isDown();
        p.fillRect(rect(), selected ? Qt::black : Qt::white);
        p.setPen(selected ? Qt::white : Qt::black);
        p.setFont(m_face);
        const QFontMetrics fm(m_face);
        if (m_preview) {
            const int left = qMax(8, m_margin);
            const int available = qMax(1, width() - 2 * left);
            const int lineHeight = fm.lineSpacing();
            const int top = (height() - 2 * lineHeight) / 2;
            p.drawText(QRect(left, top, available, lineHeight), Qt::AlignLeft | Qt::AlignVCenter,
                       fm.elidedText(text(), Qt::ElideRight, available));
            p.drawText(QRect(left, top + lineHeight, available, lineHeight), Qt::AlignLeft | Qt::AlignVCenter,
                       fm.elidedText(sampleText(), Qt::ElideRight, available));
        } else {
            p.drawText(rect().adjusted(4, 0, -4, 0), Qt::AlignCenter,
                       fm.elidedText(text(), Qt::ElideRight, qMax(1, width() - 8)));
        }
        p.setPen(QPen(Qt::black, qMax(1.0, m_pen)));
        p.drawRect(QRectF(rect()).adjusted(m_pen/2, m_pen/2, -m_pen/2, -m_pen/2));
    }
private:
    QFont m_face;
    bool m_preview, m_selected = false;
    const int &m_margin;
    const qreal &m_pen;
};

struct SettingsPanelMetrics {
    double dpi;
    int gap, buttonHeight;
    const int &buttonMargin;
    const qreal &buttonPen;
    int descriptionPx;
};

struct SettingsPanelActions {
    std::function<ChromeControl *(QWidget *)> makeClose;
    std::function<QPushButton *(QHBoxLayout *, const QFont &, const QString &, int, int)> makeButton;
    std::function<QPushButton *(QHBoxLayout *, const QFont &, const char *, int, int, int, int)> makeStepButton;
    std::function<void()> close, finishNumber, resetHome, clearLogs, resetTab, showAbout;
    std::function<void(int)> selectTab;
    std::function<void(SettingGroup)> toggleGroup, refreshGroup;
    std::function<void(int, int)> step;
    std::function<void(int, double)> previewNumber;
    std::function<void(int, const QString &)> chooseLanguage, chooseFont;
};

// Widgets are owned by Qt's parent hierarchy. The browser owns the draft and effects.
struct SettingsPanel {
    QWidget *m_settings = nullptr;
    FooterNotice *m_settingsNotice = nullptr;
    QList<QLabel *> m_setLabels;
    QStringList m_fonts;
    QVector<SettingChoiceButton *> m_fontChoices, m_languageChoices, m_keyboardLanguageChoices;
    QScrollArea *m_settingsScroll = nullptr;
    QWidget *m_groupBlocks[GroupCount] = {}, *m_groupBodies[GroupCount] = {};
    QPushButton *m_advancedButtons[GroupCount] = {};
    QPushButton *m_generalTab = nullptr, *m_fontTab = nullptr;
    QPushButton *m_resetHomeButton = nullptr, *m_resetTabButton = nullptr;
    QLabel *m_homeStatus = nullptr;
    QVector<QWidget *> m_settingRows, m_settingLines;
    QVector<QPushButton *> m_minusBtns, m_plusBtns;
    QVector<SettingSwitch *> m_switches;
    QVector<SettingSlider *> m_sliders;

    void build(QWidget *owner, const QFont &fText, const QFont &fBtn,
               const SettingsPanelMetrics &metrics, const SettingsPanelActions &actions) {
        const auto selectTab = actions.selectTab;
        const auto toggleGroup = actions.toggleGroup;
        const auto step = actions.step;
        const auto chooseLanguage = actions.chooseLanguage;
        const auto previewNumber = actions.previewNumber;
        const auto chooseFont = actions.chooseFont;
        m_settings = new QWidget(owner);
        QVBoxLayout *v = new QVBoxLayout(m_settings);
        v->setContentsMargins(0, 0, 0, 0); v->setSpacing(metrics.gap);
        QHBoxLayout *header = new QHBoxLayout();
        QLabel *title = new QLabel(QCoreApplication::translate("KobrowseSettings", "Настройки"), m_settings);
        QFont titleFont = KobrowseFonts::georgiaFont();
        titleFont.setPixelSize(fText.pixelSize());
        titleFont.setBold(true);
        QFont settingsTitleFont = titleFont;
        title->setObjectName(QString::fromUtf8("settingsTitle")); title->setFont(settingsTitleFont);
        header->addWidget(title); header->addStretch(1);
        ChromeControl *closeSettings = actions.makeClose(m_settings);
        closeSettings->setIconScale(1.5);
        closeSettings->setObjectName(QString::fromUtf8("closeSettings")); closeSettings->setAccessibleName(QCoreApplication::translate("KobrowseSettings", "Закрыть настройки"));
        const int headSize = qMax(48, qRound(72 * metrics.dpi / 300.0));
        ChromeControl *about = actions.makeClose(m_settings);
        about->setChromeIcon(I_INFO);
        about->setObjectName(QStringLiteral("settingsAbout"));
        about->setAccessibleName(QCoreApplication::translate("KobrowseSettings", "О программе"));
        about->setFixedSize(headSize, headSize);
        about->setIconScale(1.5);
        header->addWidget(about);
        QObject::connect(about, &QPushButton::clicked, owner, actions.showAbout);
        closeSettings->setFixedSize(headSize, headSize); header->addWidget(closeSettings);
        QObject::connect(closeSettings, &QPushButton::clicked, owner, actions.close);
        v->addLayout(header);
        QHBoxLayout *tabs = new QHBoxLayout();
        m_generalTab = actions.makeButton(tabs, fBtn, QCoreApplication::translate("KobrowseSettings", "Общие"), qMax(40, metrics.buttonHeight / 2), 1);
        m_fontTab = actions.makeButton(tabs, fBtn, QCoreApplication::translate("KobrowseSettings", "Текст"), qMax(40, metrics.buttonHeight / 2), 1);
        v->addLayout(tabs);
        QObject::connect(m_generalTab, &QPushButton::clicked, owner, [selectTab]() { selectTab(0); });
        QObject::connect(m_fontTab, &QPushButton::clicked, owner, [selectTab]() { selectTab(1); });

        m_settingsScroll = new QScrollArea(m_settings);
        m_settingsScroll->setWidgetResizable(true);
        m_settingsScroll->setFrameShape(QFrame::NoFrame);
        m_settingsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_settingsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QWidget *content = new QWidget(m_settingsScroll);
        QVBoxLayout *rows = new QVBoxLayout(content);
        const double sc = metrics.dpi / 300.0;
        const int controlInset = qMax(8, qRound(16 * sc));
        rows->setContentsMargins(controlInset, 0, controlInset, 0); rows->setSpacing(qMax(16, metrics.gap * 2));
        const int rowH = qMax(48, qRound(80 * sc));
        m_fonts = KobrowseFonts::filterSelectableListFonts(QFontDatabase().families());
        if (m_fonts.isEmpty()) m_fonts << QString();
        for (int i = 0; i < SET_COUNT; ++i) {
            m_setLabels << static_cast<QLabel *>(nullptr);
            m_switches << static_cast<SettingSwitch *>(nullptr);
            m_sliders << static_cast<SettingSlider *>(nullptr);
            m_settingRows << static_cast<QWidget *>(nullptr);
            m_settingLines << static_cast<QWidget *>(nullptr);
            m_minusBtns << static_cast<QPushButton *>(nullptr);
            m_plusBtns << static_cast<QPushButton *>(nullptr);
        }
        const QString headings[] = {
            QCoreApplication::translate("KobrowseSettings", "Файлы"),
            QCoreApplication::translate("KobrowseSettings", "Корзина"),
            QCoreApplication::translate("KobrowseSettings", "Поведение"),
            QCoreApplication::translate("KobrowseSettings", "Открытие книг"),
            QCoreApplication::translate("KobrowseSettings", "Индексация Kobo"),
            QCoreApplication::translate("KobrowseSettings", "Отладка"),
            QCoreApplication::translate("KobrowseSettings", "Список и текст")
        };
        for (int g = 0; g < GroupCount; ++g) {
            const SettingGroup group = static_cast<SettingGroup>(g);
            QWidget *block = new QWidget(content);
            QVBoxLayout *groupLayout = new QVBoxLayout(block);
            groupLayout->setContentsMargins(0, 0, 0, 0); groupLayout->setSpacing(qMax(2, metrics.gap / 3));
            QWidget *body = new QWidget(block);
            QVBoxLayout *items = new QVBoxLayout(body);
            items->setContentsMargins(0, 0, 0, 0); items->setSpacing(qMax(4, qRound(6 * sc)));
            if (settingGroupAdvanced(group)) {
                QHBoxLayout *headingRow = new QHBoxLayout();
                QPushButton *expand = actions.makeButton(headingRow, fBtn, headings[g], rowH, 1);
                m_advancedButtons[g] = expand;
                QObject::connect(expand, &QPushButton::clicked, owner, [toggleGroup, group]() { toggleGroup(group); });
                groupLayout->addLayout(headingRow);
            } else {
                QLabel *heading = new QLabel(headings[g], block);
                heading->setWordWrap(true); heading->setFont(titleFont);
                heading->setMinimumHeight(rowH / 2);
                groupLayout->addWidget(heading);
            }
            for (int n = 0; n < SET_COUNT; ++n) {
                const int i = group == GroupListFont ? (n + SET_COUNT - 1) % SET_COUNT : n;
                if (settingGroup(QString::fromUtf8(SET_ITEMS[i].key)) != group) continue;
                auto *toggleRow = SET_ITEMS[i].type == S_BOOL ? new SettingToggleRow(body) : nullptr;
                QWidget *line = toggleRow ? static_cast<QWidget *>(toggleRow) : new QWidget(body);
                line->setMinimumHeight(rowH);
                QHBoxLayout *r = new QHBoxLayout(line);
                r->setContentsMargins(0, 0, 0, 0); r->setSpacing(qMax(4, qRound(10 * sc)));
                const QString settingLabel = QCoreApplication::translate("KobrowseSettings", SET_ITEMS[i].label);
                QLabel *name = new QLabel(settingLabel, line);
                name->setFont(fText); name->setWordWrap(true); name->setMinimumWidth(0);
                name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                if (isFontSizeSetting(QString::fromUtf8(SET_ITEMS[i].key))) {
                    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                    r->addWidget(name, 1);
                } else {
                    QVBoxLayout *textColumn = new QVBoxLayout(); textColumn->setContentsMargins(0, 0, 0, 0); textColumn->setSpacing(2);
                    textColumn->addWidget(name);
                    const QString key = QString::fromUtf8(SET_ITEMS[i].key);
                    const QString hint = key == QString::fromUtf8("ui_language") ? QCoreApplication::translate("KobrowseSettings", "Авто использует язык Kobo.")
                        : key == QString::fromUtf8("allow_kobo_session") ? QCoreApplication::translate("KobrowseSettings", "Доступ действует до выхода из Kobrowse. Изменения могут повредить систему и библиотеку.")
                        : key == QString::fromUtf8("allow_adds_edit") ? QCoreApplication::translate("KobrowseSettings", "Изменения могут нарушить работу установленных приложений.")
                        : key == QString::fromUtf8("show_hidden") ? QCoreApplication::translate("KobrowseSettings", "Включает файлы и папки с точкой в начале имени.")
                        : key == QString::fromUtf8("trash_enabled") ? QCoreApplication::translate("KobrowseSettings", "Без корзины удаление необратимо и требует подтверждения.")
                        : key == QString::fromUtf8("archive_screenshots") ? KobrowseUi::screenshotHint()
                        : key == QString::fromUtf8("keyboard_default_language") ? QCoreApplication::translate("KobrowseSettings", "Только для клавиатуры Kobrowse; язык интерфейса не меняется.")
                        : key == QString::fromUtf8("open_books") ? QCoreApplication::translate("KobrowseSettings", "Действует в списке файлов и в поиске.")
                        : key == QString::fromUtf8("hide_kobo_images") ? QCoreApplication::translate("KobrowseSettings", "Исключает изображения из библиотеки Kobo. В Kobrowse они остаются доступны.")
                        : key == QString::fromUtf8("hide_kobo_text") ? QCoreApplication::translate("KobrowseSettings", "Исключает .txt, .log, .md, .json, .ini и .conf из библиотеки Kobo. В Kobrowse они остаются доступны.")
                        : key == QString::fromUtf8("hide_kobo_dotfiles") ? QCoreApplication::translate("KobrowseSettings", "Сканер пропускает имена с точкой, кроме .kobo, .kobo-* и .adobe-digital-editions. Доступ по пути сохраняется.")
                        : key == QString::fromUtf8("logging_enabled") ? QCoreApplication::translate("KobrowseSettings", "В старых журналах могут быть имена файлов.")
                        : key == QString::fromUtf8("screen_logging_enabled") ? QCoreApplication::translate("KobrowseSettings", "В kobrowse_screen.log попадают полные перерисовки областей Kobrowse и недавние действия. Окна Nickel не учитываются.")
                        : key == QString::fromUtf8("sleep_logging_enabled") ? QCoreApplication::translate("KobrowseSettings", "В отдельном журнале отмечаются сон и пробуждение; возможны имена модулей.") : QString();
                    if (!hint.isEmpty()) {
                        QLabel *description = new QLabel(hint, line); description->setWordWrap(true);
                        description->setMinimumWidth(0); description->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                        QFont descriptionFont = fText; descriptionFont.setPixelSize(qMax(12, metrics.descriptionPx));
                        description->setFont(descriptionFont); textColumn->addWidget(description);
                    }
                    r->addLayout(textColumn, 1);
                }
                QLabel *val = nullptr;
                SettingSwitch *toggle = nullptr;
                if (SET_ITEMS[i].type == S_BOOL) {
                    toggle = new SettingSwitch(line);
                    toggleRow->toggle = toggle;
                    line->setProperty("settingToggleRow", i);
                    toggle->setFixedSize(qMax(55, qRound(120 * sc)), rowH);
                    toggle->setAccessibleName(settingLabel);
                    r->addWidget(toggle);
                    QObject::connect(toggle, &QPushButton::clicked, owner, [step, i]() { step(i, 1); });
                } else if (SET_ITEMS[i].type == S_LANGUAGE || SET_ITEMS[i].type == S_KEYBOARD_LANGUAGE) {
                    const bool keyboard = SET_ITEMS[i].type == S_KEYBOARD_LANGUAGE;
                    const char *labels[] = {keyboard ? QT_TRANSLATE_NOOP("KobrowseSettings", "Системный") : QT_TRANSLATE_NOOP("KobrowseSettings", "Авто"),
                        QT_TRANSLATE_NOOP("KobrowseSettings", "Русский"), QT_TRANSLATE_NOOP("KobrowseSettings", "Английский")};
                    const char *values[] = {"auto", "ru", "en"};
                    for (int option = 0; option < 3; ++option) {
                        auto *button = new SettingChoiceButton(QCoreApplication::translate("KobrowseSettings", labels[option]), fBtn, false, line, metrics.buttonMargin, metrics.buttonPen);
                        const QString mode = QString::fromLatin1(values[option]);
                        button->setObjectName(QString::fromLatin1(keyboard ? "keyboardLanguageChoice_" : "languageChoice_") + mode);
                        (keyboard ? m_keyboardLanguageChoices : m_languageChoices) << button;
                        r->addWidget(button, 1);
                        QObject::connect(button, &QPushButton::clicked, owner, [chooseLanguage, i, mode]() { chooseLanguage(i, mode); });
                    }
                } else if (isFontSizeSetting(QString::fromUtf8(SET_ITEMS[i].key))) {
                    QHBoxLayout *controls = new QHBoxLayout();
                    controls->setContentsMargins(0, 0, 0, 0); controls->setSpacing(qMax(4, qRound(10 * sc)));
                    r->addLayout(controls, 2);
                    const int bw = qMax(48, qRound(72 * sc));
                    m_minusBtns[i] = actions.makeStepButton(controls, fBtn, "−", rowH, bw, i, -1);
                    SettingSlider *slider = new SettingSlider(SET_ITEMS[i].lo, SET_ITEMS[i].hi, SET_ITEMS[i].step, line, sc);
                    slider->setAccessibleName(QCoreApplication::translate("KobrowseSettings", SET_ITEMS[i].label)); m_sliders[i] = slider;
                    slider->changed = [previewNumber, i](double value) { previewNumber(i, value); };
                    slider->finished = actions.finishNumber;
                    controls->addWidget(slider, 1);
                    m_plusBtns[i] = actions.makeStepButton(controls, fBtn, "+", rowH, bw, i, +1);
                    val = name;
                }
                m_setLabels[i] = val; m_switches[i] = toggle;
                items->addWidget(line);
                if (SET_ITEMS[i].type == S_FONT) {
                    for (int n = 0; n < m_fonts.size(); ++n) {
                        const QString family = m_fonts[n];
                        QFont preview = family.isEmpty() ? owner->font() : QFont(family);
                        preview.setPixelSize(fText.pixelSize());
                        SettingChoiceButton *button = new SettingChoiceButton(
                            family.isEmpty() ? QString::fromUtf8("Kobo") : family, preview, true, body, metrics.buttonMargin, metrics.buttonPen);
                        button->setObjectName(QString::fromUtf8("fontChoice_%1").arg(n));
                        m_fontChoices << button;
                        items->addWidget(button);
                        QObject::connect(button, &QPushButton::clicked, owner, [chooseFont, i, family]() { chooseFont(i, family); });
                    }
                }
                QFrame *separator = new QFrame(body); separator->setFrameShape(QFrame::HLine);
                separator->setFrameShape(QFrame::NoFrame);
                separator->setFixedHeight(qMax(1, qRound(1.5 * sc)));
                separator->setStyleSheet(QString::fromUtf8("background:black;")); items->addWidget(separator);
                m_settingRows[i] = line; m_settingLines[i] = separator;
            }
            if (group == GroupFiles) {
                m_homeStatus = new QLabel(body);
                m_homeStatus->setFont(fText); m_homeStatus->setWordWrap(true);
                m_homeStatus->setTextFormat(Qt::PlainText); m_homeStatus->setMinimumWidth(0);
                m_homeStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                QHBoxLayout *actionRow = new QHBoxLayout(); actionRow->addWidget(m_homeStatus, 1);
                m_resetHomeButton = actions.makeButton(actionRow, fBtn, QCoreApplication::translate("KobrowseSettings", "Сбросить домашнюю папку"), rowH, 0);
                m_resetHomeButton->setMinimumWidth(QFontMetrics(fBtn).width(QCoreApplication::translate("KobrowseSettings", "Сбросить домашнюю папку")) + 2 * metrics.buttonMargin + 8);
                QObject::connect(m_resetHomeButton, &QPushButton::clicked, owner, actions.resetHome);
                items->addLayout(actionRow);
            } else if (group == GroupLogging) {
                QHBoxLayout *actionRow = new QHBoxLayout();
                QPushButton *clearLogs = actions.makeButton(actionRow, fBtn, QCoreApplication::translate("KobrowseSettings", "Очистить журнал"), rowH, 0);
                clearLogs->setObjectName(QString::fromUtf8("settingsClearLog"));
                clearLogs->setFixedWidth(QFontMetrics(fBtn).width(QCoreApplication::translate("KobrowseSettings", "Очистить журнал")) + 2 * metrics.buttonMargin + 8); actionRow->addStretch(1);
                QObject::connect(clearLogs, &QPushButton::clicked, owner, actions.clearLogs);
                items->addLayout(actionRow);

            }
            groupLayout->addWidget(body);
            m_groupBlocks[g] = block; m_groupBodies[g] = body;
            rows->addWidget(block);
            if (settingGroupAdvanced(group)) actions.refreshGroup(group);
        }
        rows->addStretch(1);
        QHBoxLayout *resets = new QHBoxLayout();
        resets->setContentsMargins(controlInset, 0, controlInset, 0);
        m_resetTabButton = actions.makeButton(resets, fBtn, QCoreApplication::translate("KobrowseSettings", "Сбросить общие настройки"), rowH, 0);
        m_resetTabButton->setObjectName(QString::fromUtf8("resetTab"));
        m_resetTabButton->setProperty("baseRowHeight", rowH);
        resets->addStretch(1);
        QObject::connect(m_resetTabButton, &QPushButton::clicked, owner, actions.resetTab);
        m_settingsScroll->setWidget(content); v->addWidget(m_settingsScroll, 1);
        m_settingsNotice = new FooterNotice(m_settings); m_settingsNotice->setFont(fText);
        m_settingsNotice->setFixedHeight(QFontMetrics(fText).lineSpacing() * 2 + 4);
        v->addWidget(m_settingsNotice); m_settingsNotice->hide();
        v->addLayout(resets);
        actions.selectTab(0);
        m_settings->hide();
    }

};

#endif
