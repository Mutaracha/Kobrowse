#ifndef KOBROWSE_CONFIRMATION_CARD_H
#define KOBROWSE_CONFIRMATION_CARD_H

#include "i18n/ui_text.h"
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>

struct ConfirmationMetrics {
    double dpi;
    int gap;
    int buttonHeight;
};

// The prompt and its numeric cells have independent, fixed positions and share a baseline.
class ConfirmationText : public QLabel {
public:
    explicit ConfirmationText(QWidget *parent) : QLabel(parent) {}
    void setText(const QString &text) {
        m_cells = 0;
        QLabel::setText(text);
        updateGeometry(); update();
    }
    void setPage(const QString &input, int total) {
        if (!m_cells || total != m_total) {
            m_total = total;
            m_cells = QString::number(qMax(1, total)).size();
            QLabel::setText(KobrowseUi::pagePrompt().arg(total));
            updateGeometry();
        }
        m_input = input;
        update();
    }
    QSize sizeHint() const override {
        if (!m_cells) return QLabel::sizeHint();
        return QSize(fontMetrics().width(text()) + gap() + m_cells * cellWidth(), fontMetrics().height() + 4);
    }
    int heightForWidth(int width) const override {
        return m_cells ? sizeHint().height() : QLabel::heightForWidth(width);
    }
    int cellWidth() const {
        int width = 1;
        for (char c = '0'; c <= '9'; ++c) width = qMax(width, fontMetrics().width(QLatin1Char(c)));
        return width + 2;
    }
protected:
    void paintEvent(QPaintEvent *event) override {
        if (!m_cells) { QLabel::paintEvent(event); return; }
        QPainter p(this);
        p.setPen(palette().color(QPalette::WindowText));
        const QFontMetrics fm(font());
        int x = (width() - sizeHint().width()) / 2;
        const int baseline = (height() - fm.height()) / 2 + fm.ascent();
        p.drawText(x, baseline, text());
        x += fm.width(text()) + gap();
        const int cell = cellWidth();
        for (int i = 0; i < m_cells; ++i, x += cell) {
            if (i < m_input.size()) {
                const QString digit = m_input.mid(i, 1);
                p.drawText(x + (cell - fm.width(digit)) / 2, baseline, digit);
            } else {
                p.drawLine(x + 1, baseline + 2, x + cell - 2, baseline + 2);
            }
        }
    }
private:
    int gap() const { return qMax(3, fontMetrics().width(QLatin1Char(' '))); }
    int m_cells = 0, m_total = 0;
    QString m_input;
};

struct ConfirmationCardUi {
    QWidget *card = nullptr;
    ConfirmationText *text = nullptr;
    QPushButton *noButton = nullptr;
    QPushButton *yesButton = nullptr;
};

// Карточка подтверждения в едином стиле с окном прогресса копирования (m_workCard / m_workCancel):
// слева — «Отмена» (confirmNo), справа — основное действие подтверждения (confirmYes).
inline ConfirmationCardUi buildConfirmationCard(QWidget *parent, const QFont &textFont, const QFont &buttonFont, ConfirmationMetrics metrics) {
    ConfirmationCardUi ui;
    ui.card = new QWidget(parent);
    ui.card->setObjectName(QString::fromUtf8("confirm"));
    ui.card->setAttribute(Qt::WA_StyledBackground, true);
    ui.card->setAutoFillBackground(true);
    ui.card->setStyleSheet(QString::fromUtf8("QWidget#confirm{background:white;border:2px solid black;}"));

    QVBoxLayout *cardLayout = new QVBoxLayout(ui.card);
    const int cardPadH = qMax(20, qRound(32 * metrics.dpi / 300.0));
    const int cardPadV = qMax(18, qRound(26 * metrics.dpi / 300.0));
    cardLayout->setContentsMargins(cardPadH, cardPadV, cardPadH, cardPadV);
    cardLayout->setSpacing(qMax(14, qRound(20 * metrics.dpi / 300.0)));

    ui.text = new ConfirmationText(ui.card);
    ui.text->setFont(textFont);
    ui.text->setAlignment(Qt::AlignCenter);
    ui.text->setWordWrap(true);
    ui.text->setStyleSheet(QString::fromUtf8("border:none;background:transparent;padding:0;"));
    cardLayout->addWidget(ui.text);

    QHBoxLayout *btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 0, 0, 0);
    btnRow->setSpacing(qMax(12, qRound(18 * metrics.dpi / 300.0)));

    QFont btnFont = buttonFont;
    btnFont.setBold(true);
    const int btnMinH = qMax(44, qRound(metrics.buttonHeight * 1.15));

    ui.noButton = new QPushButton(KobrowseUi::confirmationCancel(), ui.card);
    ui.noButton->setObjectName(QString::fromUtf8("confirmNo"));
    ui.noButton->setFont(btnFont);
    ui.noButton->setFocusPolicy(Qt::NoFocus);
    ui.noButton->setAutoDefault(false);
    ui.noButton->setMinimumHeight(btnMinH);
    ui.noButton->setStyleSheet(QString::fromUtf8(
        "QPushButton#confirmNo{background:white;color:black;border:2px solid black;border-radius:6px;padding:10px 18px;}"
        "QPushButton#confirmNo:pressed{background:black;color:white;}"));

    ui.yesButton = new QPushButton(KobrowseUi::confirmationYes(), ui.card);
    ui.yesButton->setObjectName(QString::fromUtf8("confirmYes"));
    ui.yesButton->setFont(btnFont);
    ui.yesButton->setFocusPolicy(Qt::NoFocus);
    ui.yesButton->setAutoDefault(false);
    ui.yesButton->setMinimumHeight(btnMinH);
    ui.yesButton->setStyleSheet(QString::fromUtf8(
        "QPushButton#confirmYes{background:black;color:white;border:2px solid black;border-radius:6px;padding:10px 18px;}"
        "QPushButton#confirmYes:pressed{background:white;color:black;}"
        "QPushButton#confirmYes:disabled{background:#eee;color:#666;border-color:#888;}"));

    btnRow->addWidget(ui.noButton, 1);
    btnRow->addWidget(ui.yesButton, 1);
    cardLayout->addLayout(btnRow);
    ui.card->hide();
    return ui;
}

inline void placeConfirmationCard(QWidget *owner, QWidget *card, ConfirmationMetrics metrics, bool compact = false, bool fitButtons = false) {
    if (!owner || !card) return;
    const int margin = qMax(16, metrics.gap * 2);
    const int availableW = qMax(1, owner->width() - 2 * margin);
    int preferredW = compact ? qMax(240, qRound(400 * metrics.dpi / 300.0))
                                   : qMax(qRound(380 * metrics.dpi / 300.0), qRound(owner->width() * 0.78));
    if (compact || fitButtons) {
        const auto *cancel = card->findChild<QPushButton *>(QString::fromUtf8("confirmNo"));
        const auto *go = card->findChild<QPushButton *>(QString::fromUtf8("confirmYes"));
        if (cancel && go && card->layout()) {
            const auto margins = card->layout()->contentsMargins();
            preferredW = qMax(preferredW, margins.left() + margins.right() + qMax(12, qRound(18 * metrics.dpi / 300.0))
                              + 2 * qMax(cancel->sizeHint().width(), go->sizeHint().width()));
        }
    }
    const int w = qMin(availableW, qMax(240, preferredW));
    card->setFixedWidth(w);
    card->adjustSize();
    const int h = qMin(qMax(1, owner->height() - 2 * margin),
                       card->layout() && card->layout()->hasHeightForWidth()
                           ? card->layout()->heightForWidth(w)
                           : card->sizeHint().height());
    card->setGeometry((owner->width() - w) / 2, (owner->height() - h) / 2, w, h);
}

inline QFont pageDigitFont(QFont font) {
    if (font.pixelSize() > 0) font.setPixelSize(qRound(font.pixelSize() * 1.12));
    return font;
}

inline QWidget *buildPageKeypad(QWidget *card, const QFont &font, QString &input,
                                const std::function<void()> &changed, const std::function<int()> &pageCount,
                                ConfirmationMetrics metrics) {
    QWidget *pad = new QWidget(card);
    QGridLayout *keys = new QGridLayout(pad);
    keys->setContentsMargins(0, 0, 0, 0);
    keys->setSpacing(qMax(3, metrics.gap / 2));
    for (int i = 0; i < 11; ++i) {
        const QString label = i == 10 ? QString::fromUtf8("⌫") : QString::number((i + 1) % 10);
        QPushButton *key = new QPushButton(label, pad);
        key->setFont(pageDigitFont(font));
        key->setMinimumHeight(qMax(38, metrics.buttonHeight));
        key->setFocusPolicy(Qt::NoFocus);
        const int cell = i < 9 ? i : i + 1;
        keys->addWidget(key, cell / 3, cell % 3);
        QObject::connect(key, &QPushButton::clicked, pad, [&input, changed, pageCount, i, label]() {
            if (i == 10) input.chop(1);
            else if (input.size() < QString::number(qMax(1, pageCount())).size()) input += label;
            changed();
        });
    }
    static_cast<QVBoxLayout *>(card->layout())->insertWidget(1, pad);
    return pad;
}

#endif
