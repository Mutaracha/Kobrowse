#ifndef KOBROWSE_CONFIRMATION_CARD_H
#define KOBROWSE_CONFIRMATION_CARD_H

#include "i18n/ui_text.h"
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>

struct ConfirmationMetrics {
    double dpi;
    int gap;
    int buttonHeight;
};

struct ConfirmationCardUi {
    QWidget *card = nullptr;
    QLabel *text = nullptr;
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

    ui.text = new QLabel(ui.card);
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

inline void placeConfirmationCard(QWidget *owner, QWidget *card, ConfirmationMetrics metrics, bool compact = false) {
    if (!owner || !card) return;
    const int margin = qMax(16, metrics.gap * 2);
    const int availableW = qMax(1, owner->width() - 2 * margin);
    int preferredW = compact ? qMax(240, qRound(400 * metrics.dpi / 300.0))
                                   : qMax(qRound(380 * metrics.dpi / 300.0), qRound(owner->width() * 0.78));
    if (compact) {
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
        QFont digitFont = font;
        if (font.pixelSize() > 0) digitFont.setPixelSize(qRound(font.pixelSize() * 1.12));
        key->setFont(digitFont);
        key->setMinimumHeight(qMax(38, metrics.buttonHeight));
        key->setFocusPolicy(Qt::NoFocus);
        keys->addWidget(key, i / 3, i % 3);
        QObject::connect(key, &QPushButton::clicked, pad, [&input, changed, pageCount, i, label]() {
            if (i == 10) input.chop(1);
            else if (input.size() < QString::number(qMax(1, pageCount())).size()) input += label;
            changed();
        });
    }
    static_cast<QVBoxLayout *>(card->layout())->insertWidget(1, pad);
    return pad;
}

inline void updatePageKeypad(QLabel *text, QPushButton *go, const QString &input, int total) {
    const int page = input.toInt();
    // Only fixed text and numeric key input are inserted into this markup.
    const int fieldWidth = QString::number(qMax(1, total)).size();
    QString field = input;
    for (int i = input.size(); i < fieldWidth; ++i) field += QStringLiteral("&nbsp;");
    text->setText(KobrowseUi::pagePrompt()
                  .arg(total).arg(QStringLiteral("<span style='font-family:monospace'>%1</span>").arg(field)));
    go->setEnabled(page >= 1 && page <= total);
}

#endif
