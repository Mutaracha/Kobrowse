#ifndef KOBROWSE_BUILTIN_KEYBOARD_VIEW_H
#define KOBROWSE_BUILTIN_KEYBOARD_VIEW_H

#include "builtin_keyboard_layout.h"
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QVariant>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>
#include <functional>

namespace BuiltinKeyboard {
inline QString roleLabel(const QString &role) {
    if (role == "Sft") return QString::fromUtf8("Shift");
    if (role == "Ret") return QString::fromUtf8("Return");
    if (role == "Symbols") return QString::fromUtf8("?123");
    if (role == "More") return QString::fromUtf8("=\\<");
    if (role == "Comma") return QString::fromUtf8(",");
    if (role == "Period") return QString::fromUtf8(".");
    if (role == "Alt") return QString::fromUtf8("Alt");
    if (role == "Cmb") return QString::fromUtf8("Cmb");
    if (role == "Spc") return QString::fromUtf8("Space");
    if (role == "DB")  return QString::fromUtf8("DelBwd");
    if (role == "DF")  return QString::fromUtf8("DelFwd");
    if (role == "MB")  return QString::fromUtf8("MoveBwd");
    if (role == "MF")  return QString::fromUtf8("MoveFwd");
    return role;
}

inline int shiftAfterPress(int state, bool held) {
    return held ? (state == 2 ? 0 : 2) : (state == 0 ? 1 : 0);
}

inline bool hasLongAction(const QString &role) {
    return role == "Sft" || role == "DB" || role == "DF" || role == "MB" || role == "MF";
}

inline bool isIconRole(const QString &role) {
    return role == "DB" || role == "DF" || role == "MB" || role == "MF" ||
           role == "Sft" || role == "Ret" || role == "Cls" || role == "Book" || role == "Lang" || role == "ClearInput";
}

// Клавиша с векторной иконкой вместо длинной подписи. Фон/рамку рисует QSS,
// иконку — QPainter в том же цвете, что и текст (жёсткая инверсия при pressed/locked).
class KeyButton : public QPushButton {
public:
    explicit KeyButton(QWidget *parent = nullptr) : QPushButton(parent) {}
protected:
    void paintEvent(QPaintEvent *e) override {
        QPushButton::paintEvent(e);
        const QString role = property("role").toString();
        const QString digit = property("holdDigit").toString();
        if (!digit.isEmpty()) {
            QPainter p(this);
            QFont hint(font());
            hint.setPixelSize(qMax(8, qRound(height() * .23)));
            p.setFont(hint);
            p.setPen(isDown() ? QColor(220, 220, 220) : QColor(95, 95, 95));
            const int inset = qMax(2, qRound(height() * .06));
            p.drawText(rect().adjusted(inset, inset, -inset, -inset), Qt::AlignTop | Qt::AlignRight, digit);
        }
        if (!isIconRole(role)) return;

        const bool inverted = isDown() || property("locked").toBool();
        const QColor ink = inverted || property("functionKey").toBool() ? QColor(Qt::white) : QColor(Qt::black);

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);
        QPen pen(ink);
        pen.setWidthF(qMax(2.5, height() * .055));
        pen.setJoinStyle(Qt::MiterJoin);
        pen.setCapStyle(Qt::SquareCap);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);

        const qreal w = qreal(width());
        const qreal h = qreal(height());
        const qreal cx = w / 2.0;
        const qreal cy = h / 2.0;

        if (role == "Lang") {
            const qreal r = qMin(w, h) * .29;
            p.drawEllipse(QPointF(cx, cy), r, r);
            p.drawEllipse(QPointF(cx, cy), r * .45, r);
            p.drawLine(QPointF(cx - r, cy), QPointF(cx + r, cy));
            return;
        }

        if (role == "ClearInput") {
            p.drawRoundedRect(QRectF(w * .24, h * .27, w * .52, h * .46), h * .07, h * .07);
            const qreal r = h * .12;
            p.drawLine(QPointF(cx-r, cy-r), QPointF(cx+r, cy+r));
            p.drawLine(QPointF(cx-r, cy+r), QPointF(cx+r, cy-r));
            return;
        }

        if (role == "Cls") {
            const qreal m = qMin(w, h) * 0.28;
            p.drawLine(QPointF(m, m), QPointF(w - m, h - m));
            p.drawLine(QPointF(w - m, m), QPointF(m, h - m));
            return;
        }

        if (role == "MB" || role == "MF") {
            const bool left = (role == "MB");
            const qreal xa = w * 0.20;
            const qreal xb = w * 0.80;
            const qreal tipX = left ? xa : xb;
            const qreal tailX = left ? xb : xa;
            p.drawLine(QPointF(tailX, cy), QPointF(tipX, cy));
            const qreal wing = w * 0.15;
            const qreal dy = h * 0.17;
            const qreal bx = left ? (tipX + wing) : (tipX - wing);
            p.drawLine(QPointF(tipX, cy), QPointF(bx, cy - dy));
            p.drawLine(QPointF(tipX, cy), QPointF(bx, cy + dy));
            return;
        }

        if (role == "Book") {
            const qreal s = qMin(w, h) * 0.54;
            const qreal ox = (w - s) / 2.0;
            const qreal oy = (h - s) / 2.0;
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.translate(ox, oy);
            p.scale(s / 24.0, s / 24.0);
            p.setPen(QPen(ink, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPainterPath leftPage;
            leftPage.moveTo(3.5, 5.5);
            leftPage.quadTo(8.0, 4.7, 12.0, 6.8);
            leftPage.lineTo(12.0, 19.2);
            leftPage.quadTo(8.0, 17.1, 3.5, 17.9);
            leftPage.closeSubpath();
            p.drawPath(leftPage);
            QPainterPath rightPage;
            rightPage.moveTo(12.0, 6.8);
            rightPage.quadTo(16.0, 4.7, 20.5, 5.5);
            rightPage.lineTo(20.5, 17.9);
            rightPage.quadTo(16.0, 17.1, 12.0, 19.2);
            rightPage.closeSubpath();
            p.drawPath(rightPage);
            p.restore();
            return;
        }

        if (role == "DB" || role == "DF") {
            const bool back = (role == "DB");
            const bool barCell = property("barCell").toBool();
            const qreal boxW = barCell ? qMin(w, h) * 0.72 : w;
            const qreal boxH = barCell ? qMin(w, h) * 0.72 : h;
            const qreal ox = (w - boxW) / 2.0;
            const qreal oy = (h - boxH) / 2.0;
            const qreal midY = oy + boxH * 0.50;
            if (barCell) {
                p.setRenderHint(QPainter::Antialiasing, true);
                pen.setWidthF(qMax(2.5, qMin(w, h) * 0.055));
                pen.setJoinStyle(Qt::RoundJoin);
                pen.setCapStyle(Qt::RoundCap);
                p.setPen(pen);
            }
            QPolygonF poly;
            if (back) {
                poly << QPointF(ox + boxW * 0.80, oy + boxH * 0.24)
                     << QPointF(ox + boxW * 0.42, oy + boxH * 0.24)
                     << QPointF(ox + boxW * 0.16, midY)
                     << QPointF(ox + boxW * 0.42, oy + boxH * 0.76)
                     << QPointF(ox + boxW * 0.80, oy + boxH * 0.76);
            } else {
                poly << QPointF(ox + boxW * 0.20, oy + boxH * 0.24)
                     << QPointF(ox + boxW * 0.58, oy + boxH * 0.24)
                     << QPointF(ox + boxW * 0.84, midY)
                     << QPointF(ox + boxW * 0.58, oy + boxH * 0.76)
                     << QPointF(ox + boxW * 0.20, oy + boxH * 0.76);
            }
            p.drawPolygon(poly);
            const qreal xx = ox + (back ? boxW * 0.61 : boxW * 0.39);
            const qreal r = qMin(boxW * 0.095, boxH * 0.12);
            p.drawLine(QPointF(xx - r, midY - r), QPointF(xx + r, midY + r));
            p.drawLine(QPointF(xx + r, midY - r), QPointF(xx - r, midY + r));
            return;
        }

        if (role == "Sft") {
            QPolygonF arrow;
            arrow << QPointF(cx, h * 0.16)
                  << QPointF(w * 0.76, h * 0.48)
                  << QPointF(w * 0.62, h * 0.48)
                  << QPointF(w * 0.62, h * 0.80)
                  << QPointF(w * 0.38, h * 0.80)
                  << QPointF(w * 0.38, h * 0.48)
                  << QPointF(w * 0.24, h * 0.48);
            const QPointF center(cx, cy);
            for (int i = 0; i < arrow.size(); ++i)
                arrow[i] = center + (arrow.at(i) - center) * (2.0 / 3.0);
            const int shiftState = property("shiftState").toInt();
            pen.setColor(shiftState == 2 ? Qt::black : Qt::white);
            pen.setWidthF(pen.widthF() * (2.0 / 3.0));
            p.setPen(pen);
            if (shiftState != 0) p.setBrush(pen.color());
            p.drawPolygon(arrow);
            return;
        }

        if (role == "Ret") {
            const QString action = property("returnAction").toString();
            if (action == "search") {
                const qreal r = qMin(w, h) * .16;
                const QPointF center(cx - r * .3, cy - r * .3);
                p.drawEllipse(center, r, r);
                p.drawLine(center + QPointF(r * .71, r * .71), center + QPointF(r * 1.6, r * 1.6));
                return;
            }
            if (action == "confirm") {
                p.drawPolyline(QPolygonF() << QPointF(w * .27, h * .51) << QPointF(w * .44, h * .67)
                                          << QPointF(w * .73, h * .33));
                return;
            }

            p.drawLine(QPointF(w * 0.78, h * 0.28), QPointF(w * 0.78, h * 0.62));
            p.drawLine(QPointF(w * 0.78, h * 0.62), QPointF(w * 0.24, h * 0.62));
            p.drawLine(QPointF(w * 0.24, h * 0.62), QPointF(w * 0.38, h * 0.48));
            p.drawLine(QPointF(w * 0.24, h * 0.62), QPointF(w * 0.38, h * 0.76));
        }
    }
};

// Строка запроса: свой виджет, курсор виден, тап ставит курсор в позицию.
inline QString keyQss() {
    return QString::fromUtf8(
        "QPushButton{background-color:#FFFFFF;color:#000000;border:1px solid #000000;"
        "border-radius:0px;padding:0px;}"
        "QPushButton:pressed{background-color:#000000;color:#FFFFFF;}"
        "QPushButton[locked=\"true\"]{background-color:#000000;color:#FFFFFF;}"
    );
}

inline int keyRowHeight(int windowHeight) {
    return qRound(qMax(24, qRound(windowHeight * 0.069)) * 0.9);
}

inline QVector<int> alignedKeyWidths(const QVector<KeyDef> &defs, int available, int gap) {
    QVector<int> widths;
    const double unit = keyboardRowUnit(defs, available, gap);
    double boundary = 0;
    int previous = 0;
    for (const KeyDef &key : defs) {
        boundary += key.stretch * unit;
        const int next = qRound(boundary);
        widths << (next - previous);
        previous = next;
    }
    return widths;
}

inline QString rowKeyQss() {
    return QString::fromLatin1(
        "QPushButton{background:#fff;color:#000;border:0;border-radius:8px;padding:0;}"
        "QPushButton[functionKey=\"true\"]{background:#555;color:#fff;}"
        "QPushButton:pressed,QPushButton[locked=\"true\"]{background:#000;color:#fff;}"
        "QPushButton[role=\"Sft\"]:pressed,QPushButton[role=\"Sft\"][locked=\"true\"]{background:#555;color:#fff;}");
}

inline void clearKeyRows(QVBoxLayout *layout, QVector<QPushButton *> &buttons) {
    while (QLayoutItem *item = layout->takeAt(0)) delete item;
    for (QPushButton *button : buttons) delete button;
    buttons.clear();
}

inline void buildKeyRows(QWidget *box, QVBoxLayout *layout, QVector<QPushButton *> &buttons,
                         int index, int availW, int kh, int pad,
                         const QFont &keyFont, const QFont &functionFont,
                         QObject *owner, const std::function<void(QPushButton *)> &onClick) {
    const KbLayout &L = KB[index];
    layout->setSpacing(pad);
    for (int r = -1; r < 4; ++r) {
        if (r < 0 && index != 2) continue;
        const QVector<KeyDef> &defs = r < 0 ? KB_DIGITS : L.keys[r];
        if (defs.isEmpty()) continue;
        const QVector<int> widths = alignedKeyWidths(defs, availW, pad);
        QHBoxLayout *row = new QHBoxLayout();
        row->setContentsMargins(pad, 0, pad, 0);
        row->setSpacing(pad);
        int outIdx = 0;
        for (int i = 0; i < defs.size(); ++i) {
            const KeyDef &d = defs.at(i);
            QPushButton *b;
            const QString holdDigit = d.role == "out" ? keyboardHoldDigit(index, r, outIdx) : QString();
            if (isIconRole(d.role) || !holdDigit.isEmpty()) {
                KeyButton *ib = new KeyButton(box);
                ib->setText(QString());
                b = ib;
            } else {
                b = new QPushButton(box);
            }
            b->setFont(d.role == "out" || d.role == "Digit" ? keyFont : functionFont);
            b->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            b->setFixedSize(widths.at(i), kh);
            b->setFocusPolicy(Qt::NoFocus);
            b->setProperty("functionKey", d.role != "out" && d.role != "Digit");
            b->setProperty("role", d.role);
            b->setStyleSheet(rowKeyQss());
            b->setProperty("row", r);
            if (!holdDigit.isEmpty()) b->setProperty("holdDigit", holdDigit);
            if (r < 0) b->setProperty("digit", i);
            b->setProperty("out", outIdx);
            if (d.role == "out") ++outIdx;
            QObject::connect(b, &QPushButton::clicked, owner, [onClick, b]() { onClick(b); });
            row->addWidget(b);
            buttons << b;
        }
        layout->addLayout(row);
    }
}

inline void updateKeyFaces(const QVector<QPushButton *> &buttons, int index, int level,
                           int shift, int alt, bool combine, const char *returnAction = nullptr, const QString &returnName = QString()) {
    const KbLayout &L = KB[index];
    for (int i = 0; i < buttons.size(); ++i) {
        QPushButton *b = buttons.at(i);
        const QString role = b->property("role").toString();
        if (role == "out") {
            const int r = b->property("row").toInt();
            const int idx = b->property("out").toInt();
            if (b->property("holdDigit").isValid()) {
                const QString hint = keyboardHoldDigit(index, r, idx);
                b->setProperty("holdDigit", shift ? hint.toUpper() : hint);
                b->update();
            }
            const QString s = L.outputs[level][r];
            b->setText(idx < s.length() ? (s.at(idx) == QLatin1Char('&') ? QString::fromUtf8("&&") : QString(s.at(idx))) : QString());
        } else if (role == "Ret" && returnAction) {
            b->setProperty("returnAction", QLatin1String(returnAction));
            b->setAccessibleName(returnName);
            b->setText(QString());
        } else if (role == "Digit") {
            b->setText(keyboardDigit(b->property("digit").toInt()));
        } else if (role == "Spc" || isIconRole(role)) {
            b->setText(QString());
        } else {
            b->setText(roleLabel(role));
        }
        const bool locked = (role == "Sft" && shift == 2) ||
                            (role == "Alt" && alt == 2) ||
                            (role == "Cmb" && combine);
        b->setProperty("locked", locked);
        if (role == "Sft") b->setProperty("shiftState", shift);
        b->style()->unpolish(b);
        b->style()->polish(b);
    }
}
} // namespace BuiltinKeyboard

#endif
