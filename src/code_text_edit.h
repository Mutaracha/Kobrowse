#ifndef KOBROWSE_CODE_TEXT_EDIT_H
#define KOBROWSE_CODE_TEXT_EDIT_H

#include "screen_trace.h"
#include <QAbstractTextDocumentLayout>
#include <QPainter>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextFrame>
#include <QTextLayout>
#include <QTimer>
#include <QtMath>

// Поле текста с колонкой нумерации логических строк (\n), тонким серым разделителем
// и постраничным выводом без обрезанных по вертикали строк сверху и снизу.
class CodeTextEdit : public QTextEdit {
public:
    struct VisualLineSpan {
        int top;
        int bottom;
        int blockNum; // >0 только у первой визуальной строки абзаца (\n), 0 у переносов
    };

    explicit CodeTextEdit(QWidget *parent, double dpi) : QTextEdit(parent), m_dpi(dpi) {
        document()->setDocumentMargin(0);
        m_gutter = new GutterWidget(this);
        m_gutter->setObjectName(QStringLiteral("textEditorGutter"));
        preferPartialEink(m_gutter);
        connect(document(), &QTextDocument::blockCountChanged, this, [this](int) {
            if (!m_updatingLayout) {
                QTimer::singleShot(0, this, [this]() {
                    if (!m_updatingLayout) updateGutterMetrics();
                });
            }
        });
        connect(document(), &QTextDocument::contentsChanged, this, [this]() {
            if (m_updatingLayout) return;
            if (m_gutter && m_gutter->isVisible()) m_gutter->update();
        });
        connect(this, &QTextEdit::cursorPositionChanged, this, [this]() {
            if (!m_updatingLayout && m_editMode) {
                m_gutter->update();
                viewport()->update();
                QTimer::singleShot(0, this, [this]() {
                    if (!m_updatingLayout && m_editMode) ensureWholeCursorLineVisible();
                });
            }
        });
        connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int val) {
            if (!m_snappingScroll && !m_updatingLayout && val > 0) snapScrollToWholeLine(val);
            if (m_gutter && m_gutter->isVisible()) m_gutter->update();
            viewport()->update();
        });
        updateGutterMetrics();
    }

    void setLineNumbersVisible(bool visible) {
        if (m_showLineNumbers == visible) {
            updateGutterMetrics();
            return;
        }
        m_showLineNumbers = visible;
        updateGutterMetrics();
        viewport()->update();
    }
    bool lineNumbersVisible() const { return m_showLineNumbers; }
    int gutterWidth() const { return m_gutterW; }
    QWidget *gutterWidget() const { return m_gutter; }

    QFont gutterFont() const {
        QFont gf = font();
        gf.setPixelSize(qMax(11, qRound(font().pixelSize() * 0.75)));
        gf.setBold(false);
        return gf;
    }

    QVector<VisualLineSpan> collectVisualLines(int stopAfterY = -1) const {
        QVector<VisualLineSpan> out;
        QTextDocument *doc = document();
        if (!doc) return out;
        QAbstractTextDocumentLayout *lay = doc->documentLayout();
        if (!lay) return out;
        for (QTextBlock blk = doc->begin(); blk.isValid(); blk = blk.next()) {
            if (!blk.isVisible()) continue;
            const QRectF br = lay->blockBoundingRect(blk);
            if (stopAfterY >= 0 && qFloor(br.top()) > stopAfterY) break;
            const QTextLayout *tl = blk.layout();
            const int lineCnt = tl ? tl->lineCount() : 0;
            if (lineCnt <= 0) {
                VisualLineSpan sp;
                sp.top = qFloor(br.top());
                sp.bottom = qMax(sp.top + 1, qCeil(br.bottom()));
                sp.blockNum = blk.blockNumber() + 1;
                out << sp;
            } else {
                for (int li = 0; li < lineCnt; ++li) {
                    const QTextLine ln = tl->lineAt(li);
                    const QRectF lr = ln.rect().translated(br.topLeft());
                    const int top = qFloor(lr.top());
                    if (stopAfterY >= 0 && top > stopAfterY) break;
                    VisualLineSpan sp;
                    sp.top = top;
                    sp.bottom = qMax(sp.top + 1, qCeil(lr.bottom()));
                    sp.blockNum = (li == 0) ? (blk.blockNumber() + 1) : 0;
                    out << sp;
                }
            }
        }
        return out;
    }

    void computeVisibleLineWindow(const QVector<VisualLineSpan> &lines, int scrollY, int vpH,
                                  int &firstIdx, int &lastIdx) const {
        firstIdx = -1;
        lastIdx = -1;
        if (lines.isEmpty() || vpH <= 0) return;
        for (int i = 0; i < lines.size(); ++i) {
            if (lines.at(i).top >= scrollY - 1) {
                firstIdx = i;
                break;
            }
            if (lines.at(i).top < scrollY && lines.at(i).bottom > scrollY + vpH) {
                firstIdx = i;
                lastIdx = i;
                return;
            }
        }
        if (firstIdx < 0) return;
        lastIdx = firstIdx - 1;
        for (int i = firstIdx; i < lines.size(); ++i) {
            if (lines.at(i).bottom <= scrollY + vpH + 1) lastIdx = i;
            else break;
        }
        if (lastIdx < firstIdx) lastIdx = firstIdx;
    }

    void rebuildPagination(bool editMode) {
        if (m_updatingLayout) return;
        m_updatingLayout = true;
        m_editMode = editMode;
        const int editInset = editMode ? qMax(7, qRound(9 * m_dpi / 300.0)) : 0;
        if (qRound(document()->documentMargin()) != editInset)
            document()->setDocumentMargin(editInset);
        updateGutterMetrics();

        if (editMode || !isVisible() || viewport()->width() < 120 || viewport()->height() < 60) {
            m_pageOffsets.clear();
            m_pageOffsets << 0;
            m_updatingLayout = false;
            if (m_gutter && m_gutter->isVisible()) m_gutter->update();
            viewport()->update();
            return;
        }

        const int vpW = viewport()->width();
        const int vpH = viewport()->height();
        {
            const bool wasBlocked = document()->blockSignals(true);
            if (qRound(document()->documentMargin()) != 0)
                document()->setDocumentMargin(0);
            if (qRound(document()->textWidth()) != vpW)
                document()->setTextWidth(vpW);
            document()->blockSignals(wasBlocked);
        }

        const QVector<VisualLineSpan> lines = collectVisualLines();
        m_pageOffsets.clear();
        if (lines.isEmpty()) {
            m_pageOffsets << 0;
        } else {
            int idx = 0;
            while (idx < lines.size()) {
                const int pageTop = qMax(0, lines.at(idx).top);
                int endIdx = idx;
                while (endIdx + 1 < lines.size() && lines.at(endIdx + 1).bottom - pageTop <= vpH)
                    ++endIdx;
                m_pageOffsets << pageTop;
                idx = endIdx + 1;
            }
        }

        const int desiredBottom = (m_pageOffsets.size() > 1) ? vpH : 0;
        {
            const bool wasBlocked = document()->blockSignals(true);
            QTextFrame *root = document()->rootFrame();
            QTextFrameFormat fmt = root->frameFormat();
            if (qRound(fmt.topMargin()) != 0 || qRound(fmt.leftMargin()) != 0
                || qRound(fmt.rightMargin()) != 0 || qRound(fmt.bottomMargin()) != desiredBottom) {
                fmt.setTopMargin(0);
                fmt.setLeftMargin(0);
                fmt.setRightMargin(0);
                fmt.setBottomMargin(desiredBottom);
                root->setFrameFormat(fmt);
                document()->setTextWidth(vpW);
            }
            document()->blockSignals(wasBlocked);
        }
        m_updatingLayout = false;
        if (m_gutter && m_gutter->isVisible()) m_gutter->update();
        viewport()->update();
    }

    int pageCount() const { return qMax(1, m_pageOffsets.size()); }

    int currentPageIndex() const {
        if (m_pageOffsets.isEmpty()) return 0;
        const int val = verticalScrollBar() ? verticalScrollBar()->value() : 0;
        int cur = 0;
        for (int i = 0; i < m_pageOffsets.size(); ++i) {
            if (m_pageOffsets.at(i) <= val + 2) cur = i;
            else break;
        }
        return cur;
    }

    void goToPage(int pageIdx) {
        if (m_pageOffsets.isEmpty() || !verticalScrollBar()) return;
        const int clamped = qBound(0, pageIdx, m_pageOffsets.size() - 1);
        m_snappingScroll = true;
        verticalScrollBar()->setValue(m_pageOffsets.at(clamped));
        m_snappingScroll = false;
        if (m_gutter && m_gutter->isVisible()) m_gutter->update();
        viewport()->update();
    }

    void ensureWholeCursorLineVisible() {
        QScrollBar *sb = verticalScrollBar();
        if (!sb) return;
        const QTextCursor cur = textCursor();
        const QTextBlock blk = cur.block();
        if (!blk.isValid() || !document() || !document()->documentLayout()) return;
        const QRectF br = document()->documentLayout()->blockBoundingRect(blk);
        const QTextLayout *tl = blk.layout();
        QRectF lr = br;
        if (tl && tl->lineCount() > 0) {
            QTextLine ln = tl->lineForTextPosition(cur.positionInBlock());
            if (!ln.isValid()) ln = tl->lineAt(tl->lineCount() - 1);
            lr = ln.rect().translated(br.topLeft());
        }
        const int lineTop = qMax(0, qFloor(lr.top()));
        const int lineBottom = qMax(lineTop + 1, qCeil(lr.bottom()));
        const int scrollY = sb->value();
        const int vpH = qMax(40, viewport()->height());
        const int inset = editScrollInset();
        if (lineTop < scrollY + inset) {
            m_snappingScroll = true;
            sb->setValue(qMax(0, lineTop - inset));
            m_snappingScroll = false;
        } else if (lineBottom + inset > scrollY + vpH) {
            const QVector<VisualLineSpan> lines = collectVisualLines();
            int target = qMax(0, lineTop - inset);
            for (int i = 0; i < lines.size(); ++i) {
                if (lines.at(i).top <= lineTop && lineBottom - lines.at(i).top + 2 * inset <= vpH) {
                    target = qMax(0, lines.at(i).top - inset);
                    break;
                }
            }
            m_snappingScroll = true;
            sb->setValue(qBound(0, target, sb->maximum()));
            m_snappingScroll = false;
        }
    }

    void updateGutterMetrics() {
        const double sc = m_dpi / 300.0;
        m_vPad = qMax(6, qRound(8 * sc));
        m_hPad = qMax(8, qRound(10 * sc));
        m_leftPad = qMax(4, qRound(6 * sc));
        m_sepGap = qMax(4, qRound(6 * sc));
        m_textGap = qMax(5, qRound(7 * sc));
        if (m_showLineNumbers) {
            const QFontMetrics gfm(gutterFont());
            int digitW = 0;
            for (char d = '0'; d <= '9'; ++d) digitW = qMax(digitW, gfm.width(QLatin1Char(d)));
            const int digits = qMax(2, QString::number(qMax(1, document() ? document()->blockCount() : 1)).size());
            m_gutterW = m_leftPad + digits * digitW + m_sepGap + 1;
            const int leftM = m_gutterW + m_textGap;
            if (m_appliedLeft != leftM || m_appliedVPad != m_vPad || m_appliedHPad != m_hPad) {
                m_appliedLeft = leftM; m_appliedVPad = m_vPad; m_appliedHPad = m_hPad;
                setViewportMargins(leftM, m_vPad, m_hPad, m_vPad);
            }
            placeGutter();
            if (m_gutter) m_gutter->show();
        } else {
            m_gutterW = 0;
            if (m_appliedLeft != m_hPad || m_appliedVPad != m_vPad || m_appliedHPad != m_hPad) {
                m_appliedLeft = m_hPad; m_appliedVPad = m_vPad; m_appliedHPad = m_hPad;
                setViewportMargins(m_hPad, m_vPad, m_hPad, m_vPad);
            }
            if (m_gutter) m_gutter->hide();
        }
    }

protected:
    void resizeEvent(QResizeEvent *e) override {
        QTextEdit::resizeEvent(e);
        placeGutter();
    }

    void paintEvent(QPaintEvent *e) override {
        QTextEdit::paintEvent(e);
        const int vpW = viewport()->width();
        const int vpH = viewport()->height();
        if (vpW <= 0 || vpH <= 0) return;
        const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
        const QVector<VisualLineSpan> lines = collectVisualLines();
        int firstIdx = -1, lastIdx = -1;
        computeVisibleLineWindow(lines, scrollY, vpH, firstIdx, lastIdx);
        QPainter mask(viewport());
        if (firstIdx < 0 || lastIdx < firstIdx) {
            mask.fillRect(0, 0, vpW, vpH, Qt::white);
            return;
        }
        const int clipTop = qMax(0, lines.at(firstIdx).top - scrollY);
        const int clipBottom = qMin(vpH, lines.at(lastIdx).bottom - scrollY);
        if (clipTop > 0)
            mask.fillRect(0, 0, vpW, clipTop, Qt::white);
        if (clipBottom < vpH && !(firstIdx == lastIdx && lines.at(firstIdx).bottom - lines.at(firstIdx).top > vpH))
            mask.fillRect(0, clipBottom, vpW, vpH - clipBottom, Qt::white);
        if (m_editMode && hasFocus() && !textCursor().hasSelection()) {
            const QRect caret = cursorRect();
            const int wing = qMax(2, caret.height() / 9);
            const int overhang = qMax(1, caret.height() / 16);
            const int x = caret.left();
            mask.setPen(QPen(Qt::black, qMax(2, qRound(3.0 * m_dpi / 300.0))));
            const int top = caret.top() - overhang;
            const int bottom = caret.bottom() + overhang;
            mask.drawLine(x, top, x, bottom);
            mask.drawLine(x - wing, top, x + wing, top);
            mask.drawLine(x - wing, bottom, x + wing, bottom);
        }
    }

private:
    class GutterWidget : public QWidget {
    public:
        explicit GutterWidget(CodeTextEdit *owner) : QWidget(owner), m_owner(owner) {
            setAttribute(Qt::WA_TransparentForMouseEvents, true);
        }
    protected:
        void paintEvent(QPaintEvent *) override {
            if (m_owner) m_owner->paintGutter(this);
        }
    private:
        CodeTextEdit *m_owner;
    };

    void placeGutter() {
        if (!m_gutter || m_gutterW <= 0) return;
        m_gutter->setGeometry(0, 2, m_gutterW, qMax(1, height() - 3));
    }

    int editScrollInset() const {
        return m_editMode ? qRound(document()->documentMargin()) : 0;
    }

    void snapScrollToWholeLine(int val) {
        QScrollBar *sb = verticalScrollBar();
        if (!sb) return;
        const int vpH = qMax(40, viewport()->height());
        const QVector<VisualLineSpan> lines = collectVisualLines(val + vpH + 8);
        if (lines.isEmpty()) return;
        const int inset = editScrollInset();
        int bestTop = qMax(0, lines.first().top - inset);
        int bestDist = qAbs(val - bestTop);
        for (int i = 1; i < lines.size(); ++i) {
            const int t = qMax(0, lines.at(i).top - inset);
            const int d = qAbs(val - t);
            if (d < bestDist) {
                bestDist = d;
                bestTop = t;
            }
        }
        const int snapped = qBound(0, bestTop, sb->maximum());
        if (snapped != val) {
            m_snappingScroll = true;
            sb->setValue(snapped);
            m_snappingScroll = false;
        }
    }

    void paintGutter(QWidget *g) {
        QPainter p(g);
        p.fillRect(g->rect(), Qt::white);
        p.setPen(QPen(QColor(150, 150, 150), 1, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(g->width() - 1, 0, g->width() - 1, g->height());

        const int vpH = viewport()->height();
        if (vpH <= 0) return;
        const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
        const QVector<VisualLineSpan> lines = collectVisualLines(scrollY + vpH + 8);
        int firstIdx = -1, lastIdx = -1;
        computeVisibleLineWindow(lines, scrollY, vpH, firstIdx, lastIdx);
        if (firstIdx < 0 || lastIdx < firstIdx) return;

        const int vpOffsetY = viewport()->y() - g->y();
        const int numW = qMax(1, g->width() - 1 - m_leftPad - m_sepGap);
        p.setFont(gutterFont());
        const int active = m_editMode ? textCursor().blockNumber() + 1 : -1;
        for (int i = firstIdx; i <= lastIdx; ++i) {
            const VisualLineSpan &sp = lines.at(i);
            if (sp.blockNum <= 0) continue;
            const int y = vpOffsetY + (sp.top - scrollY);
            const int h = qMax(1, sp.bottom - sp.top);
            const bool current = sp.blockNum == active;
            if (current) p.fillRect(0, y, g->width() - 1, h, Qt::black);
            p.setPen(current ? Qt::white : QColor(110, 110, 110));
            p.drawText(QRect(m_leftPad, y, numW, h), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(sp.blockNum));
        }
    }

    GutterWidget *m_gutter = nullptr;
    const double m_dpi;
    QVector<int> m_pageOffsets;
    bool m_showLineNumbers = true;
    bool m_editMode = false;
    bool m_updatingLayout = false;
    bool m_snappingScroll = false;
    int m_gutterW = 0, m_vPad = 8, m_hPad = 10, m_leftPad = 6, m_sepGap = 6, m_textGap = 7;
    int m_appliedLeft = -1, m_appliedVPad = -1, m_appliedHPad = -1;
};

#endif
