#ifndef KOBROWSE_WINDOW_CHROME_H
#define KOBROWSE_WINDOW_CHROME_H

#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QtMath>

// Иконки кнопок — рисуются линиями (QPainter), без файлов и шрифтов
enum Icon { I_NONE, I_COPY, I_CUT, I_TRASH, I_INFO, I_DESELECT, I_FOLDER_UP, I_CHEV_UP, I_CHEV_DOWN,
            I_EYE, I_EYE_OFF, I_CLOSE, I_CLIPBOARD, I_CLIPBOARD_X, I_GEAR, I_BACK, I_SEARCH, I_MORE, I_HOME, I_ACTUAL_SIZE, I_FIT_IMAGE, I_ROTATE_LEFT, I_ROTATE_RIGHT, I_TEXT_SELECT, I_UNDO, I_REDO };

// Рисует иконку в квадрате r; координаты в сетке 24×24 (как у Tabler Icons)
inline qreal chromeOutlineWidth(qreal scale = 1.0) { return 0.9 * scale; }
inline void drawIcon(QPainter *p, Icon ic, const QRectF &r, const QColor &c, qreal outlineScale = 1.0) {
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    p->translate(r.topLeft());
    p->scale(r.width() / 24.0, r.height() / 24.0);
    QPen pen(c, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p->setPen(pen);
    p->setBrush(Qt::NoBrush);
    switch (ic) {
    case I_BACK:
        p->setPen(QPen(c, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawLine(QPointF(20, 12), QPointF(4, 12));
        p->drawLine(QPointF(4, 12), QPointF(10, 6));
        p->drawLine(QPointF(4, 12), QPointF(10, 18));
        break;
    case I_HOME: { // Continuous roof and walls, open doorway like the reference.
        p->setPen(QPen(c, chromeOutlineWidth(outlineScale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath house; house.moveTo(1.8, 11); house.lineTo(12, 1.8); house.lineTo(22.2, 11);
        house.lineTo(20, 11); house.lineTo(20, 22); house.lineTo(14, 22);
        house.lineTo(14, 15.5); house.lineTo(10, 15.5); house.lineTo(10, 22);
        house.lineTo(4, 22); house.lineTo(4, 11); house.closeSubpath(); p->drawPath(house);
        break;
    }
    case I_SEARCH: { // Lens with a curved inner reflection and outlined grip.
        p->setPen(QPen(c, chromeOutlineWidth(outlineScale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath lens;
        lens.moveTo(16.2, 13.9);
        lens.cubicTo(18.7, 10.7, 17.8, 5.9, 14.9, 3.5);
        lens.cubicTo(11.8, .9, 7.4, 1.1, 4.6, 3.9);
        lens.cubicTo(1.7, 6.7, 1.7, 11.5, 4.6, 14.4);
        lens.cubicTo(7.1, 17, 11.4, 17.5, 14.3, 15.5);
        lens.lineTo(17.1, 18.2);
        lens.quadTo(16.8, 18.9, 17.4, 19.5);
        lens.lineTo(21.0, 23.0); lens.quadTo(21.6, 23.6, 22.2, 23.0);
        lens.lineTo(23.0, 22.2); lens.quadTo(23.6, 21.6, 23.0, 21.0);
        lens.lineTo(19.4, 17.4); lens.quadTo(18.9, 16.9, 18.2, 17.1);
        lens.closeSubpath(); p->drawPath(lens);
        QPainterPath reflection; reflection.moveTo(4.9, 7.4);
        reflection.cubicTo(4.4, 10.7, 6.8, 14.4, 11.0, 14.3);
        p->drawPath(reflection);
        break;
    }
    case I_MORE:
        p->setBrush(c);
        p->drawEllipse(QPointF(12, 5), 1.5, 1.5);
        p->drawEllipse(QPointF(12, 12), 1.5, 1.5);
        p->drawEllipse(QPointF(12, 19), 1.5, 1.5);
        break;
    case I_TEXT_SELECT:
        p->drawLine(QPointF(5, 6), QPointF(19, 6));
        p->drawLine(QPointF(12, 6), QPointF(12, 19));
        p->drawLine(QPointF(8, 19), QPointF(16, 19));
        break;
    case I_UNDO: case I_REDO: {
        if (ic == I_REDO) { p->translate(24, 0); p->scale(-1, 1); }
        QPainterPath path(QPointF(4, 10));
        path.lineTo(13, 10); path.cubicTo(22, 10, 22, 19, 15, 19);
        p->drawPath(path);
        p->drawLine(QPointF(4, 10), QPointF(9, 5));
        p->drawLine(QPointF(4, 10), QPointF(9, 15));
        break;
    }
    case I_COPY:                       // два листа
        p->drawRoundedRect(QRectF(4, 4, 11, 11), 1.5, 1.5);
        p->setBrush(Qt::white);
        p->drawRoundedRect(QRectF(9, 9, 11, 11), 1.5, 1.5);
        break;
    case I_CUT:                        // ножницы
        p->drawEllipse(QPointF(7, 18), 3, 3);
        p->drawEllipse(QPointF(17, 18), 3, 3);
        p->drawLine(QPointF(9, 15.6), QPointF(17, 4));
        p->drawLine(QPointF(15, 15.6), QPointF(7, 4));
        break;
    case I_TRASH: { // Lid, handle and three vertical bars.
        p->setPen(QPen(c, chromeOutlineWidth(outlineScale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawRect(QRectF(2.8, 6.4, 18.4, 1.5));
        QPainterPath handle; handle.moveTo(9, 6.3); handle.lineTo(9, 4.9);
        handle.quadTo(9, 3.8, 10.2, 3.8); handle.lineTo(13.8, 3.8);
        handle.quadTo(15, 3.8, 15, 4.9); handle.lineTo(15, 6.3); p->drawPath(handle);
        QPainterPath body; body.moveTo(4.2, 8); body.lineTo(5.6, 21);
        body.lineTo(18.4, 21); body.lineTo(19.8, 8); p->drawPath(body);
        p->drawLine(QPointF(8.0, 10.1), QPointF(8.4, 19));
        p->drawLine(QPointF(12, 10.1), QPointF(12, 19));
        p->drawLine(QPointF(16.0, 10.1), QPointF(15.6, 19));
        break;
    }
    case I_INFO:                       // «i» в круге
        p->drawEllipse(QPointF(12, 12), 9, 9);
        p->drawLine(QPointF(12, 11), QPointF(12, 16.5));
        p->setBrush(c);
        p->drawEllipse(QPointF(12, 7.8), 0.6, 0.6);
        break;
    case I_DESELECT: {                 // пунктирная рамка
        QPen d = pen; d.setStyle(Qt::DashLine); d.setCapStyle(Qt::FlatCap);
        p->setPen(d);
        p->drawRect(QRectF(4, 4, 16, 16));
        break;
    }
    case I_ROTATE_LEFT:
    case I_ROTATE_RIGHT: {
        p->save();
        if (ic == I_ROTATE_LEFT) { p->translate(24, 0); p->scale(-1, 1); }
        p->drawArc(QRectF(4, 4, 16, 16), 25 * 16, 295 * 16);
        p->drawPolyline(QPolygonF() << QPointF(15, 8) << QPointF(19.2, 8.6) << QPointF(20, 4.2));
        p->restore();
        break;
    }
    case I_FOLDER_UP: {                // папка со стрелкой вверх
        QPolygonF f; f << QPointF(3, 6) << QPointF(9, 6) << QPointF(11, 8) << QPointF(21, 8)
                       << QPointF(21, 19) << QPointF(3, 19) << QPointF(3, 6);
        p->drawPolyline(f);
        p->drawLine(QPointF(12, 17), QPointF(12, 11));
        QPolygonF a; a << QPointF(9.5, 13.5) << QPointF(12, 11) << QPointF(14.5, 13.5);
        p->drawPolyline(a);
        break;
    }
    case I_CHEV_UP:
    case I_CHEV_DOWN: { // Broad chevron, not a solid triangle.
        QPolygonF shape;
        shape << QPointF(1.5, 5) << QPointF(7.0, 5) << QPointF(12, 11.0)
              << QPointF(17.0, 5) << QPointF(22.5, 5) << QPointF(12, 19);
        if (ic == I_CHEV_UP) for (int i = 0; i < shape.size(); ++i) shape[i].setY(24 - shape[i].y());
        p->setPen(Qt::NoPen); p->setBrush(c); p->drawPolygon(shape);
        break;
    }
    case I_EYE:
    case I_EYE_OFF: {                  // глаз; перечёркнутый — скрытые не показаны
        QPainterPath e;
        e.moveTo(2, 12);
        e.cubicTo(6, 5, 18, 5, 22, 12);
        e.cubicTo(18, 19, 6, 19, 2, 12);
        p->drawPath(e);
        p->drawEllipse(QPointF(12, 12), 3, 3);
        if (ic == I_EYE_OFF) p->drawLine(QPointF(4, 4), QPointF(20, 20));
        break;
    }
    case I_ACTUAL_SIZE:
    case I_FIT_IMAGE: {
        p->setPen(QPen(c, 2.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        for (int sx : {-1, 1}) for (int sy : {-1, 1}) {
            const bool outward = ic == I_FIT_IMAGE;
            const qreal tip = outward ? 9 : 4.5;
            const qreal tail = outward ? 4.5 : 9;
            const qreal wing = outward ? 5 : 8.5;
            const QPointF head(12 + sx * tip, 12 + sy * tip);
            p->drawLine(head, QPointF(12 + sx * tail, 12 + sy * tail));
            p->drawLine(head, QPointF(12 + sx * wing, head.y()));
            p->drawLine(head, QPointF(head.x(), 12 + sy * wing));
        }
        break;
    }
    case I_CLOSE:
        p->drawLine(QPointF(6, 6), QPointF(18, 18));
        p->drawLine(QPointF(18, 6), QPointF(6, 18));
        break;
    case I_GEAR: { // Rounded eight-tooth outline and a single large inner circle.
        QVector<QPointF> points;
        const qreal pi = 3.141592653589793;
        for (int i = 0; i < 8; ++i) {
            const qreal center = -pi / 2 + i * pi / 4;
            const qreal offsets[] = { -.34, -.22, .22, .34 };
            const qreal radii[] = { 8.0, 10.5, 10.5, 8.0 };
            for (int j = 0; j < 4; ++j)
                points << QPointF(12 + radii[j] * qCos(center + offsets[j]), 12 + radii[j] * qSin(center + offsets[j]));
        }
        QPainterPath gear;
        for (int i = 0; i < points.size(); ++i) {
            const QPointF prev = points[(i + points.size() - 1) % points.size()];
            const QPointF cur = points[i], next = points[(i + 1) % points.size()];
            const QPointF start = cur * .7 + prev * .3, end = cur * .7 + next * .3;
            if (i == 0) gear.moveTo(start); else gear.lineTo(start);
            gear.quadTo(cur, end);
        }
        gear.closeSubpath();
        p->setPen(QPen(c, chromeOutlineWidth(outlineScale), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawPath(gear); p->drawEllipse(QPointF(12, 12), 4.5, 4.5);
        break;
    }
    case I_CLIPBOARD:
    case I_CLIPBOARD_X:                // планшет; с крестиком — очистить
        p->drawRoundedRect(QRectF(5, 5, 14, 16), 1.5, 1.5);
        p->setBrush(Qt::white);
        p->drawRoundedRect(QRectF(9, 3, 6, 4), 1, 1);
        if (ic == I_CLIPBOARD_X) {
            p->drawLine(QPointF(10, 12), QPointF(14, 16));
            p->drawLine(QPointF(14, 12), QPointF(10, 16));
        }
        break;
    case I_NONE:
        break;
    }
    p->restore();
}

// Лицевая сторона кнопки: иконка сверху, подпись под ней (по центру, перенос по словам).
// Прозрачна для касаний — tapAt поднимается от неё к QPushButton.
struct ChromeStyle {
    int iconPx;
    qreal pen, radius;
};
using ChromeStyleProvider = ChromeStyle (*)();

// Компактные элементы навигации по образцу верхней панели Kobalt.
class ChromeControl : public QPushButton {
public:
    ChromeControl(Icon icon, const QString &text, QWidget *parent,
                  ChromeStyleProvider style, bool framed = false)
        : QPushButton(parent), m_icon(icon), m_text(text), m_framed(framed), m_style(style) {
        setFocusPolicy(Qt::NoFocus);
        setAccessibleName(text);
    }
    void setChromeIcon(Icon icon) { if (m_icon != icon) { m_icon = icon; update(); } }
    void setIconScale(qreal scale) { m_iconScale = scale; update(); }
    void setFunctionKeyStyle() { m_functionKey = true; update(); }
    void setLargePlainIcon(bool value) { m_largePlainIcon = value; update(); }
protected:
    void paintEvent(QPaintEvent *) override {
        const ChromeStyle style = m_style();
        QPainter p(this);
        const bool pressed = isEnabled() && (isDown() || isChecked()) && !m_largePlainIcon;
        const QColor ink = m_functionKey ? (isEnabled() ? QColor(Qt::white) : QColor(115, 115, 115))
            : pressed ? QColor(Qt::white) : (isEnabled() ? QColor(Qt::black) : QColor(165, 165, 165));
        if (m_functionKey) {
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            p.setBrush(!isEnabled() ? QColor(220, 220, 220) : isChecked() ? QColor(Qt::black) : QColor(85, 85, 85));
            p.drawRoundedRect(rect(), 8, 8);
        } else if (pressed) p.fillRect(rect(), Qt::black);
        if (m_framed && !m_functionKey) {
            p.setRenderHint(QPainter::Antialiasing, true); p.setPen(QPen(ink, qMax(1.0, style.pen)));
            p.setBrush(pressed ? Qt::black : Qt::white); p.drawRoundedRect(QRectF(rect()).adjusted(2, 2, -2, -2), style.radius, style.radius);
        }
        const int iconSize = qRound(style.iconPx * m_iconScale * ((m_icon == I_CHEV_UP || m_icon == I_CHEV_DOWN) ? 1.6 : 1.0));
        const int size = m_largePlainIcon ? qRound(qMin(height(), width()) * 1.08 * m_iconScale)
                                          : qMin(iconSize, qMin(height() - 8, width() - 8));
        if (size <= 0) return;
        const int left = m_text.isEmpty() ? (width() - size) / 2 : (m_framed ? 12 : 4);
        // Enlarging a toolbar icon must not thicken its outline compared with
        // the search lens, which is drawn at the unscaled toolbar size.
        const qreal outlineScale = m_largePlainIcon ? qRound(qMin(height(), width()) * 1.08) / qreal(size) : 1.0;
        drawIcon(&p, m_icon, QRectF(left, (height() - size) / 2, size, size), ink, outlineScale);
        if (!m_text.isEmpty()) {
            p.setPen(ink); p.setFont(font());
            p.drawText(QRect(left + size + 8, 0, width() - left - size - 8, height()),
                       Qt::AlignLeft | Qt::AlignVCenter, m_text);
        }
    }
private:
    Icon m_icon;
    QString m_text;
    bool m_framed;
    ChromeStyleProvider m_style;
    bool m_largePlainIcon = false, m_functionKey = false;
    qreal m_iconScale = 1.0;
};

class PlainLabel : public QLabel {
public:
    explicit PlainLabel(const QString &t, QWidget *parent = nullptr) : QLabel(t, parent) {}
    void setTextBaseline(int baseline) { m_baseline = baseline; update(); }
    int textBaseline() const {
        const QFontMetrics fm(font());
        return m_baseline >= 0 ? m_baseline : (height() - fm.height()) / 2 + fm.ascent();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setPen(palette().color(QPalette::WindowText));
        const QFont f = font();
        p.setFont(f);
        const QFontMetrics fm(f);
        const QString t = text();
        const int y = textBaseline();
        int x = 0;
        for (int i = 0; i < t.size(); ++i) {
            const QString ch(t.at(i));
            p.drawText(x, y, ch);
            x += fm.width(ch);
        }
    }
private:
    int m_baseline = -1;
};


#endif
