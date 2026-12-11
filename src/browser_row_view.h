#ifndef KOBROWSE_BROWSER_ROW_VIEW_H
#define KOBROWSE_BROWSER_ROW_VIEW_H

#include <QAbstractScrollArea>
#include <QCoreApplication>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QVector>
#include <QtMath>
#include "file_kind.h"
#include "item_style.h"
#include "ui_fonts.h"
#include "wrapped_text.h"

static const int ROLE_PATH = Qt::UserRole,     // полный путь
                 ROLE_DIR  = Qt::UserRole + 1, // это папка
                 ROLE_MARK = Qt::UserRole + 2, // строка отмечена
                 ROLE_DETAIL = Qt::UserRole + 4, // дата и размер
                 ROLE_PARENT = Qt::UserRole + 5, // специальная строка «..»
                 ROLE_READONLY = Qt::UserRole + 6, // защита от операций
                 ROLE_KIND = Qt::UserRole + 7, // тип файла для значка
                 ROLE_DATE = Qt::UserRole + 8, ROLE_SIZE = Qt::UserRole + 9, ROLE_RESTORE_PATH = Qt::UserRole + 10;

// Share exact pixel boundaries between header hit areas and painted rows.
struct BrowserColumns { int name, date, size; };
// Отступ текста внутри колонки: заголовок встаёт ровно над значениями.
static const int COLUMN_TEXT_INSET = 3;
// References preserve live settings updates for both header and delegate.
struct BrowserRowMetrics {
    const double &dpi;
    const int &iconPx;
    const int &detailPx;
};
inline BrowserColumns browserColumns(int width, const QFont &listFont, const BrowserRowMetrics &metrics) {
    QFont detail = listFont; detail.setPixelSize(qMax(10, metrics.detailPx));
    const QFontMetrics fm(detail);
    // Allow for the arrow, label and padding even when the column is active.
    QFont header = listFont;
    header.setPixelSize(qRound(qMax(10, qMax(12, qRound(26 * metrics.dpi / 300.0)) * 3 / 4) * 1.5));
    const QFontMetrics hm(header);
    const int inset = qMax(6, qRound(8 * metrics.dpi / 300.0));
    int date = qMax(fm.width(QString::fromUtf8("88.88.88")) + 12, hm.width(QString::fromUtf8("↓  ") + QCoreApplication::translate("BrowserListing", "Дата")) + 2 * inset + 2);
    int size = qMax(fm.width(QCoreApplication::translate("Browser", "888.8 МБ")) + 12, hm.width(QString::fromUtf8("↓  ") + QCoreApplication::translate("BrowserListing", "Размер")) + 2 * inset + 2);
    const int budget = qMax(2, width - qMax(qMax(32, metrics.iconPx * 2) + 24, width / 3));
    if (date + size > budget) {
        date = qMax(1, budget * date / (date + size));
        size = qMax(1, budget - date);
    }
    BrowserColumns result = { qMax(1, width - date - size), date, size };
    return result;
}

// Контрастные пиктограммы и двухстрочные сведения удобны на e-ink.
class RowDelegate : public QStyledItemDelegate {
public:
    RowDelegate(QWidget *view, const QFont &f, BrowserRowMetrics metrics)
        : QStyledItemDelegate(view), m_view(view), m_font(f), m_metrics(metrics) {}
    void setMaxRowHeight(int height) { m_maxHeight = height; }
    void setListFont(const QFont &font) { m_font = font; }
    QString displayedName(const QModelIndex &idx) const {
        QString name = idx.data().toString();
        name.replace(QLatin1Char('\n'), QLatin1Char(' '));
        name.replace(QLatin1Char('\r'), QLatin1Char(' '));
        name.replace(QLatin1Char('\t'), QLatin1Char(' '));
        // The model retains the full name for every file operation and sort.
        // Keep extensions visible for text documents (.txt, .log, .md) so logs and notes remain distinct.
        const FileKind kind = fileKind(name);
        if (!idx.data(ROLE_DIR).toBool() && kind != FileGeneric && kind != FileText) {
            const int dot = name.lastIndexOf(QLatin1Char('.'));
            if (dot > 0) name.truncate(dot);
        }
        return QFontMetrics(fontFor(idx)).elidedText(name, Qt::ElideRight, int(textWidth()));
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &idx) const override {
        const qreal h = idx.data(ROLE_PARENT).toBool() ? 0 : layoutText(displayedName(idx), fontFor(idx), textWidth());
        // Parent row uses the same two-line minimum as entries with a date.
        const int detailHeight = QFontMetrics(detailFont()).lineSpacing() * 2;
        const int originHeight = idx.data(ROLE_RESTORE_PATH).toString().isEmpty() ? 0 : QFontMetrics(detailFont()).lineSpacing();
        const int wanted = qMax(iconSize(), qMax(int(qCeil(h)) + originHeight, detailHeight)) + 2 * PAD_V + 1;
        return QSize(m_view->width(), m_maxHeight > 0 && !idx.data(ROLE_PARENT).toBool()
            ? qMin(wanted, m_maxHeight) : wanted);
    }
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const override {
        const bool mark = idx.data(ROLE_MARK).toBool();
        const QColor ink = mark ? Qt::white : Qt::black;
        p->save();
        p->fillRect(opt.rect, mark ? Qt::black : Qt::white);
        p->setPen(QPen(itemIconColor(idx.data(ROLE_READONLY).toBool(), mark),
                       qMax(1, m_metrics.iconPx / 16)));
        p->setBrush(Qt::NoBrush);
        const int sz = iconSize();
        const QRectF r(opt.rect.left() + PAD_H, opt.rect.top() + PAD_V, sz, sz);
        if (idx.data(ROLE_DIR).toBool()) {
            // Two overlapping folders: outlined back and filled front.
            p->setRenderHint(QPainter::Antialiasing, true);
            QPen outline = p->pen(); outline.setWidthF(qMax(1.0, sz * .035));
            outline.setJoinStyle(Qt::RoundJoin); outline.setCapStyle(Qt::RoundCap);
            p->setPen(outline);
            QPainterPath rear;
            rear.moveTo(r.left() + sz * .16, r.top() + sz * .25);
            rear.lineTo(r.left() + sz * .16, r.top() + sz * .14);
            rear.quadTo(r.left() + sz * .16, r.top() + sz * .11, r.left() + sz * .20, r.top() + sz * .11);
            rear.lineTo(r.left() + sz * .46, r.top() + sz * .11);
            rear.quadTo(r.left() + sz * .49, r.top() + sz * .11, r.left() + sz * .52, r.top() + sz * .19);
            rear.lineTo(r.left() + sz * .94, r.top() + sz * .19);
            rear.quadTo(r.left() + sz * .97, r.top() + sz * .19, r.left() + sz * .97, r.top() + sz * .22);
            rear.lineTo(r.left() + sz * .97, r.top() + sz * .80);
            rear.lineTo(r.left() + sz * .87, r.top() + sz * .80);
            p->drawPath(rear);
            QPainterPath front;
            front.moveTo(r.left() + sz * .09, r.top() + sz * .24);
            front.quadTo(r.left() + sz * .09, r.top() + sz * .20, r.left() + sz * .13, r.top() + sz * .20);
            front.lineTo(r.left() + sz * .37, r.top() + sz * .20);
            front.quadTo(r.left() + sz * .40, r.top() + sz * .20, r.left() + sz * .43, r.top() + sz * .28);
            front.lineTo(r.left() + sz * .86, r.top() + sz * .28);
            front.quadTo(r.left() + sz * .89, r.top() + sz * .28, r.left() + sz * .89, r.top() + sz * .31);
            front.lineTo(r.left() + sz * .89, r.top() + sz * .86);
            front.quadTo(r.left() + sz * .89, r.top() + sz * .89, r.left() + sz * .86, r.top() + sz * .89);
            front.lineTo(r.left() + sz * .12, r.top() + sz * .89);
            front.quadTo(r.left() + sz * .09, r.top() + sz * .89, r.left() + sz * .09, r.top() + sz * .86);
            front.closeSubpath();
            p->setBrush(outline.color()); p->drawPath(front); p->setBrush(Qt::NoBrush);
            p->setRenderHint(QPainter::Antialiasing, false);
        } else {
            const QRectF box = r.adjusted(sz * .03, sz * .07, -sz * .03, -sz * .07);
            const int kind = idx.data(ROLE_KIND).toInt();
            if (kind == FileImage) p->drawRect(box);
            if (kind == FileBook || kind == FileFb2 || kind == FilePdf || kind == FileEpub) {
                // Book outline based on the supplied FB2 reference, with a thin spine.
                QPainterPath book;
                book.moveTo(box.right(), box.top()); book.lineTo(box.left() + sz * .18, box.top());
                book.cubicTo(box.left(), box.top(), box.left(), box.top() + sz * .13, box.left(), box.top() + sz * .2);
                book.lineTo(box.left(), box.bottom() - sz * .16);
                book.cubicTo(box.left(), box.bottom() - sz * .04, box.left() + sz * .08, box.bottom(), box.left() + sz * .18, box.bottom());
                book.lineTo(box.right(), box.bottom());
                book.moveTo(box.left(), box.bottom() - sz * .16);
                book.cubicTo(box.left(), box.bottom() - sz * .27, box.left() + sz * .08, box.bottom() - sz * .30, box.left() + sz * .18, box.bottom() - sz * .30);
                book.lineTo(box.right(), box.bottom() - sz * .30); book.lineTo(box.right(), box.top());
                QPen bookPen = p->pen(); bookPen.setWidthF(qMax(1.0, bookPen.widthF() * 1.3)); p->setPen(bookPen);
                p->drawPath(book);
                QString ext = QFileInfo(idx.data().toString()).suffix().toUpper();
                if (ext.isEmpty()) ext = QString::fromUtf8("TXT");
                QFont badge = KobrowseFonts::avenirFont(); badge.setWeight(QFont::Bold);
                int badgeSize = qMax(8, qRound(sz * .30)); badge.setPixelSize(badgeSize);
                while (badgeSize > 8 && QFontMetrics(badge).width(ext) > box.width() * .82) badge.setPixelSize(--badgeSize);
                p->setFont(badge);
                p->drawText(QRectF(box.left() + sz * .08, box.top(), box.width() - sz * .13, box.height() * .70), Qt::AlignCenter, ext);
            } else if (kind == FileImage) {
                p->drawEllipse(QPointF(box.left() + sz * .20, box.top() + sz * .21), sz * .06, sz * .06);
                QPolygonF mountains;
                mountains << QPointF(box.left() + sz * .05, box.bottom() - sz * .10)
                          << QPointF(box.left() + sz * .28, box.top() + sz * .48)
                          << QPointF(box.left() + sz * .40, box.top() + sz * .60)
                          << QPointF(box.left() + sz * .52, box.top() + sz * .43)
                          << QPointF(box.right() - sz * .05, box.bottom() - sz * .10);
                p->drawPolyline(mountains);
            } else if (kind == FileTgz) {
                const qreal x=box.left(), y=box.top(), w=box.width(), h=box.height();
                QPen line = p->pen(); line.setWidthF(qMax(1.0, sz * .075));
                line.setJoinStyle(Qt::RoundJoin); p->setPen(line);
                QPainterPath parcel; parcel.moveTo(x+w*.05,y+h*.25); parcel.lineTo(x+w*.22,y+h*.05);
                parcel.lineTo(x+w*.78,y+h*.05); parcel.lineTo(x+w*.95,y+h*.25);
                parcel.lineTo(x+w*.95,y+h*.92); parcel.lineTo(x+w*.05,y+h*.92); parcel.closeSubpath();
                p->drawPath(parcel);
                p->drawLine(QPointF(x+w*.05,y+h*.25), QPointF(x+w*.95,y+h*.25));
                QPolygonF arrow; arrow << QPointF(x+w*.42,y+h*.40) << QPointF(x+w*.58,y+h*.40)
                    << QPointF(x+w*.58,y+h*.57) << QPointF(x+w*.73,y+h*.57)
                    << QPointF(x+w*.50,y+h*.78) << QPointF(x+w*.27,y+h*.57)
                    << QPointF(x+w*.42,y+h*.57);
                p->setPen(Qt::NoPen); p->setBrush(line.color()); p->drawPolygon(arrow); p->setBrush(Qt::NoBrush);
            } else if (kind == FileArchive || kind == FileText || kind == FileGeneric) {
                const qreal x = box.left(), y = box.top(), w = box.width(), h = box.height();
                QPen pagePen = p->pen(); pagePen.setWidthF(qMax(1.0, sz * .06));
                pagePen.setJoinStyle(Qt::RoundJoin); pagePen.setCapStyle(Qt::RoundCap); p->setPen(pagePen);
                QPainterPath page;
                page.moveTo(x+w*.10, y); page.lineTo(x+w*.65, y); page.lineTo(x+w*.98, y+h*.25);
                page.lineTo(x+w*.98, y+h*.93); page.quadTo(x+w*.98, y+h, x+w*.91, y+h);
                page.lineTo(x+w*.10, y+h); page.quadTo(x+w*.02, y+h, x+w*.02, y+h*.93);
                page.lineTo(x+w*.02, y+h*.07); page.quadTo(x+w*.02, y, x+w*.10, y); page.closeSubpath();
                p->drawPath(page);
                p->drawLine(QPointF(x+w*.65,y), QPointF(x+w*.65,y+h*.25));
                p->drawLine(QPointF(x+w*.65,y+h*.25), QPointF(x+w*.98,y+h*.25));
                if (kind == FileArchive) {
                    p->setBrush(pagePen.color()); p->setPen(Qt::NoPen);
                    for (int i=0; i<5; ++i)
                        p->drawRect(QRectF(x+w*(i%2 ? .36 : .41), y+h*(.05+i*.075), w*.09, h*.045));
                    p->setBrush(Qt::NoBrush); p->setPen(pagePen);
                    p->drawRoundedRect(QRectF(x+w*.36, y+h*.44, w*.16, h*.18), w*.04, w*.04);
                } else if (kind == FileText) {
                    p->drawLine(QPointF(x+w*.22, y+h*.42), QPointF(x+w*.78, y+h*.42));
                    p->drawLine(QPointF(x+w*.22, y+h*.58), QPointF(x+w*.78, y+h*.58));
                    p->drawLine(QPointF(x+w*.22, y+h*.74), QPointF(x+w*.60, y+h*.74));
                }
            }
        }
        p->setPen(ink);
        const QPointF pos(opt.rect.left() + PAD_H * 2 + sz, opt.rect.top() + PAD_V);
        p->setClipRect(opt.rect);
        if (idx.data(ROLE_PARENT).toBool()) {
            const qreal x = pos.x() + sz * .3, y = opt.rect.center().y();
            p->setPen(QPen(ink, qMax(2.0, sz * .045), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p->drawPolyline(QPolygonF() << QPointF(x + sz * .5, y + sz * .2)
                            << QPointF(x, y + sz * .2) << QPointF(x, y - sz * .22));
            p->drawPolyline(QPolygonF() << QPointF(x - sz * .14, y - sz * .07)
                            << QPointF(x, y - sz * .22) << QPointF(x + sz * .14, y - sz * .07));
        } else {
            const qreal nameHeight = layoutText(displayedName(idx), fontFor(idx), textWidth(), p, pos);
            const QString origin = idx.data(ROLE_RESTORE_PATH).toString();
            if (!origin.isEmpty()) {
                const QFont detail = detailFont();
                const QFontMetrics fm(detail);
                p->setFont(detail);
                p->drawText(QPointF(pos.x(), pos.y() + nameHeight + fm.ascent()),
                            fm.elidedText(origin, Qt::ElideMiddle, int(textWidth())));
            }
        }
        const BrowserColumns columns = browserColumns(opt.rect.width(), m_font, m_metrics);
        const int dateLeft = opt.rect.left() + columns.name;
        const int sizeLeft = dateLeft + columns.date;
        const QRect dateRect(dateLeft + COLUMN_TEXT_INSET, opt.rect.top() + PAD_V,
                             qMax(1, sizeLeft - dateLeft - 2 * COLUMN_TEXT_INSET), opt.rect.height() - 2 * PAD_V);
        const QRect sizeRect(sizeLeft + COLUMN_TEXT_INSET, opt.rect.top() + PAD_V,
                             qMax(1, opt.rect.right() - sizeLeft - 2 * COLUMN_TEXT_INSET), opt.rect.height() - 2 * PAD_V);
        QFont dateFont = detailFont();
        const QString date = idx.data(ROLE_DATE).toString();
        const QStringList dateLines = date.split(QLatin1Char('\n'));
        int datePx = dateFont.pixelSize();
        while (datePx > 10 && (QFontMetrics(dateFont).width(dateLines.value(0)) > dateRect.width()
                              || QFontMetrics(dateFont).width(dateLines.value(1)) > dateRect.width()))
            dateFont.setPixelSize(--datePx);
        p->setFont(dateFont);
        p->setPen(mark ? QColor(Qt::white) : QColor(80, 80, 80));
        p->drawText(dateRect, Qt::AlignVCenter | Qt::AlignLeft, date);
        QFont sizeFont = detailFont(); int sizePx = sizeFont.pixelSize();
        const QString size = idx.data(ROLE_SIZE).toString();
        while (sizePx > 10 && QFontMetrics(sizeFont).width(size) > sizeRect.width()) sizeFont.setPixelSize(--sizePx);
        p->setFont(sizeFont);
        p->setPen(ink);
        p->drawText(sizeRect, Qt::AlignVCenter | Qt::AlignRight,
                    QFontMetrics(sizeFont).elidedText(size, Qt::ElideRight, sizeRect.width()));
        if (!mark) {
            // Строка «..» остаётся пунктиром прежней толщины, но того же серого,
            // что и сплошные разделители остальных строк.
            const bool parentRow = idx.data(ROLE_PARENT).toBool();
            p->setPen(QPen(QColor(150, 150, 150),
                           parentRow ? qMax(1, qRound(1.5 * m_metrics.dpi / 300.0)) : 1,
                           parentRow ? Qt::DashLine : Qt::SolidLine, Qt::FlatCap));
            p->drawLine(opt.rect.bottomLeft(), opt.rect.bottomRight());
        }
        p->restore();
    }
private:
    enum { PAD_V = 10, PAD_H = 6 };
    int iconSize() const { return qMax(32, m_metrics.iconPx * 2); }
    QFont detailFont() const { QFont f = m_font; f.setPixelSize(qMax(10, m_metrics.detailPx)); return f; }
    QFont fontFor(const QModelIndex &idx) const {
        QFont f = m_font;
        f.setBold(idx.data(ROLE_DIR).toBool());
        return f;
    }
    qreal textWidth() const {
        const QAbstractScrollArea *area = qobject_cast<const QAbstractScrollArea *>(m_view);
        const int width = area ? area->viewport()->width() : m_view->width();
        return qMax(1, browserColumns(width, m_font, m_metrics).name - iconSize() - 3 * PAD_H);
    }
    QWidget *m_view;
    QFont m_font;
    BrowserRowMetrics m_metrics;
    int m_maxHeight = 0;
};

class BrowserColumnHeader : public QWidget {
public:
    BrowserColumnHeader(QWidget *parent, const QFont &listFont, BrowserRowMetrics metrics)
        : QWidget(parent), m_listFont(listFont), m_metrics(metrics) {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_layout = new QHBoxLayout(this); m_layout->setContentsMargins(0, 0, 0, 3); m_layout->setSpacing(0);
    }
    void addColumn(QPushButton *button) { m_columns << button; m_layout->addWidget(button); }
    void setListFont(const QFont &font) { m_listFont = font; applyWidths(); }
protected:
    void paintEvent(QPaintEvent *event) override {
        QWidget::paintEvent(event);
        QPainter painter(this);
        // Одна линия вместо двух: две тонкие на e-ink читались как двойной разделитель.
        painter.fillRect(0, height() - 2, width(), 2, QColor(150, 150, 150));
    }
    void resizeEvent(QResizeEvent *event) override { QWidget::resizeEvent(event); applyWidths(); }
private:
    void applyWidths() {
        if (m_columns.size() != 3 || width() <= 1) return;
        const BrowserColumns c = browserColumns(width(), m_listFont, m_metrics);
        m_columns[0]->setFixedWidth(c.name); m_columns[1]->setFixedWidth(c.date); m_columns[2]->setFixedWidth(c.size);
    }
    QFont m_listFont;
    BrowserRowMetrics m_metrics;
    QHBoxLayout *m_layout;
    QVector<QPushButton *> m_columns;
};

#endif
