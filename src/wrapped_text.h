#ifndef KOBROWSE_WRAPPED_TEXT_H
#define KOBROWSE_WRAPPED_TEXT_H

#include <QTextLayout>

// Разбивка текста на строки по ширине: по словам, а слово длиннее строки — где угодно.
// Возвращает высоту; если painter задан — ещё и рисует.
inline qreal layoutText(const QString &text, const QFont &f, qreal width,
                        QPainter *p = nullptr, const QPointF &pos = QPointF()) {
    QTextLayout tl(text, f);
    QTextOption o;
    o.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    tl.setTextOption(o);
    tl.beginLayout();
    qreal y = 0;
    for (;;) {
        QTextLine line = tl.createLine();
        if (!line.isValid()) break;
        line.setLineWidth(width);
        line.setPosition(QPointF(0, y));
        y += line.height();
    }
    tl.endLayout();
    if (p) tl.draw(p, pos);
    return y;
}

#endif
