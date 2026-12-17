#ifndef KOBROWSE_CODE_TEXT_EDIT_H
#define KOBROWSE_CODE_TEXT_EDIT_H

#include "screen_trace.h"
#include <QAbstractTextDocumentLayout>
#include <QElapsedTimer>
#include <QPainter>
#include <QPixmap>
#include <functional>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextEdit>
#include <QTextLayout>
#include <QTimer>
#include <QtMath>
#include <algorithm>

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
        m_typingTimer.setSingleShot(true);
        m_typingTimer.setInterval(1000);
        m_typingTimer.setTimerType(Qt::PreciseTimer);
        connect(&m_typingTimer, &QTimer::timeout, this, [this]() { flushTypingPaint(); });
        document()->setDocumentMargin(qMax(7, qRound(9 * m_dpi / 300.0)));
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
            if (!m_inTypingEdit) flushTypingPaint("external-edit");
            m_cachedWidth = -1;
            m_viewLines.clear();
            if (m_updatingLayout) return;
            if (m_gutter && m_gutter->isVisible()) m_gutter->update();
        });
        connect(this, &QTextEdit::cursorPositionChanged, this, [this]() {
            if (!m_inTypingEdit) flushTypingPaint("cursor-move");
            if (!m_updatingLayout && m_editMode) {
                m_gutter->update();
                if (m_typingFrame.isNull()) viewport()->update();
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
        if (m_cachedWidth == viewport()->width() && !m_viewLines.isEmpty()) {
            if (stopAfterY < 0) return m_viewLines;
            const auto end = std::upper_bound(m_viewLines.constBegin(), m_viewLines.constEnd(), stopAfterY,
                [](int y, const VisualLineSpan &line) { return y < line.top; });
            return m_viewLines.mid(0, int(end - m_viewLines.constBegin()));
        }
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

    void setPaginationProfiling(bool enabled) { m_profilePagination = enabled; }
    int layoutPasses() const { return m_layoutPasses; }
    qint64 qtLayoutMs() const { return m_qtLayoutMs; }
    qint64 lineScanMs() const { return m_lineScanMs; }

    int openingSlices() const { return m_openingSlices; }

    void rebuildPagination(bool editMode, int completedWidth = -1) {
        if (m_updatingLayout || m_openingLayout) return;
        m_updatingLayout = true;
        m_editMode = editMode;
        updateGutterMetrics();

        if (editMode || !isVisible() || viewport()->width() < 120 || viewport()->height() < 60) {
            // The keyboard changes height, not the document's wrapping width.
            // Retain the line cache; contentsChanged and width/font/wrap changes
            // invalidate it independently of the current mode.
            m_cachedHeight = -1;
            m_pageOffsets.clear();
            m_pageOffsets << 0;
            m_updatingLayout = false;
            if (m_gutter && m_gutter->isVisible()) m_gutter->update();
            viewport()->update();
            return;
        }

        const int vpW = viewport()->width();
        const int vpH = viewport()->height();
        const QFont docFont = document()->defaultFont();
        if (m_cachedWidth != vpW || m_cachedFont != docFont || m_cachedWrap != wordWrapMode()) {
            ++m_layoutPasses;
            QElapsedTimer phase;
            if (m_profilePagination) phase.start();
            if (completedWidth != vpW || qRound(document()->textWidth()) != vpW) {
                const bool wasBlocked = document()->blockSignals(true);
                if (qRound(document()->textWidth()) != vpW) document()->setTextWidth(vpW);
                // Qt 5.2's blockBoundingRect() advances lazy layout by position.
                // Finish it in one pass instead of repeatedly restarting at the
                // nearest checkpoint while scanning blocks in document order.
                document()->documentLayout()->documentSize();
                document()->blockSignals(wasBlocked);
            }
            if (m_profilePagination) m_qtLayoutMs += phase.restart();
            m_viewLines = collectVisualLines();
            if (m_profilePagination) m_lineScanMs += phase.elapsed();
            m_cachedWidth = vpW;
            m_cachedHeight = -1;
            m_cachedFont = docFont;
            m_cachedWrap = wordWrapMode();
        }
        if (m_cachedHeight != vpH) {
            m_pageOffsets.clear();
            int idx = 0;
            while (idx < m_viewLines.size()) {
                const int pageTop = qMax(0, m_viewLines.at(idx).top - textTopInset());
                int endIdx = idx;
                while (endIdx + 1 < m_viewLines.size() && m_viewLines.at(endIdx + 1).bottom - pageTop <= vpH)
                    ++endIdx;
                m_pageOffsets << pageTop;
                idx = endIdx + 1;
            }
            if (m_pageOffsets.isEmpty()) m_pageOffsets << 0;
            m_cachedHeight = vpH;
        }
        m_updatingLayout = false;
        if (m_gutter && m_gutter->isVisible()) m_gutter->update();
        viewport()->update();
    }

    void beginOpeningLayout() {
        m_openingLayout = true;
        m_openingWidth = -1;
        m_openingStride = 2048;
        m_openingSlices = 0;
        document()->documentLayout()->installEventFilter(this);
    }

    // Advance Qt's lazy layout, yielding to touch events between slices. Qt
    // cannot interrupt one paragraph internally (notably a long unbroken log).
    bool stepOpeningLayout() {
        if (!m_openingLayout) return true;
        const int width = viewport()->width();
        if (width != m_openingWidth) {
            m_openingWidth = width;
            m_openingBlock = document()->begin();
            if (qRound(document()->textWidth()) != width) document()->setTextWidth(width);
        }
        QElapsedTimer phase;
        phase.start();
        ++m_openingSlices;
        auto *layout = document()->documentLayout();
        while (m_openingBlock.isValid()) {
            // Ask for a later block, not every line, so Qt can reuse checkpoints.
            const int pos = m_openingBlock.position();
            const qint64 beforeProbe = phase.elapsed();
            m_openingBlock = document()->findBlock(qMin(pos + m_openingStride, document()->characterCount() - 1));
            layout->blockBoundingRect(m_openingBlock);
            m_openingBlock = m_openingBlock.next();
            const qint64 probeMs = phase.elapsed() - beforeProbe;
            // Batch cheap probes, but keep the next probe small on slow layouts.
            if (probeMs < 4) m_openingStride = qMin(m_openingStride * 2, 8192);
            else if (probeMs > 12) m_openingStride = qMax(m_openingStride / 2, 1024);
            if (phase.elapsed() >= 20 && m_openingBlock.isValid()) {
                if (m_profilePagination) m_qtLayoutMs += phase.elapsed();
                return false;
            }
        }
        if (m_profilePagination) m_qtLayoutMs += phase.elapsed();
        layout->removeEventFilter(this);
        m_openingLayout = false;
        rebuildPagination(false, m_openingWidth);
        return true;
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

    void goToPageContainingPosition(int position) {
        if (m_pageOffsets.isEmpty() || m_editMode) return;
        QTextCursor cursor(document());
        cursor.setPosition(qBound(0, position, document()->characterCount() - 1));
        const QTextBlock block = cursor.block();
        const QTextLayout *layout = block.layout();
        const QTextLine line = layout ? layout->lineForTextPosition(cursor.positionInBlock()) : QTextLine();
        const QRectF bounds = document()->documentLayout()->blockBoundingRect(block);
        const int documentY = qFloor(bounds.top() + (line.isValid() ? line.y() : 0)) - textTopInset();
        const auto nextPage = std::upper_bound(m_pageOffsets.constBegin(), m_pageOffsets.constEnd(), documentY);
        goToPage(int(nextPage - m_pageOffsets.constBegin()) - 1);
    }

    void goToPage(int pageIdx) {
        if (m_pageOffsets.isEmpty() || !verticalScrollBar()) return;
        const int clamped = qBound(0, pageIdx, m_pageOffsets.size() - 1);
        m_snappingScroll = true;
        QScrollBar *scroll = verticalScrollBar();
        const int top = m_pageOffsets.at(clamped);
        // The last short page must still align at the top. Extending the
        // hidden range on demand avoids a root-frame format change and a
        // second full Qt layout on every multi-page document.
        if (!m_editMode && top > scroll->maximum()) scroll->setMaximum(top);
        scroll->setValue(top);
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
        const int inset = textTopInset();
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

    // Keep the previous frame paintable: suppressing updates on the viewport
    // can leave its backing-store region erased when a sibling repaints.
    void typingEdit(const std::function<void()> &edit) {
        if (m_typingFrame.isNull() && isVisible() && viewport()->isVisible()) {
            m_typingBefore = typingGeometry();
            viewport()->setProperty("kobrowseTypingCapture", true);
            m_typingFrame = viewport()->grab();
            viewport()->setProperty("kobrowseTypingCapture", false);
            if (!m_typingFrame.isNull()) m_typingTimer.start();
        }
        m_inTypingEdit = true;
        edit();
        m_inTypingEdit = false;
    }

    void flushTypingPaint(const char *reason = nullptr) {
        if (m_typingFrame.isNull()) return;
        m_typingTimer.stop();
        m_typingFrame = QPixmap();
        const auto after = typingGeometry();
        const auto &before = m_typingBefore;
        if (!reason) {
            if (before.blocks != after.blocks || before.block != after.block) reason = "block-change";
            // Wrapped paragraphs can redistribute text across lines even if
            // the total line count is unchanged. Fall back conservatively.
            else if (before.lines != 1 || after.lines != 1) reason = "wrap";
            else if (before.caret.top() != after.caret.top() || before.caret.height() != after.caret.height()
                     || before.selection || after.selection) reason = "geometry-or-selection";
        }
        if (reason) viewport()->update();
        else {
            const QRect caret = before.caret.united(after.caret);
            const int pad = qMax(3, caret.height() / 8);
            viewport()->update(QRect(0, caret.top() - pad, viewport()->width(), caret.height() + 2 * pad));
        }
        if (typingPaintTrace) typingPaintTrace(reason ? reason : "line");
    }

    std::function<void(const char *)> typingPaintTrace;

protected:
    void scrollContentsBy(int dx, int dy) override {
        if (dx || dy) flushTypingPaint("scroll");
        QTextEdit::scrollContentsBy(dx, dy);
    }

    void resizeEvent(QResizeEvent *e) override {
        flushTypingPaint("resize");
        QTextEdit::resizeEvent(e);
        placeGutter();
    }

    bool eventFilter(QObject *object, QEvent *event) override {
        // Qt's own lazy timer grows its work exponentially. During opening,
        // the slices above drive the same layout without those long callbacks.
        if (m_openingLayout && object == document()->documentLayout() && event->type() == QEvent::Timer)
            return true;
        return QTextEdit::eventFilter(object, event);
    }

    void paintEvent(QPaintEvent *e) override {
        if (m_openingLayout) return;
        if (!m_typingFrame.isNull()) {
            QPainter painter(viewport());
            painter.drawPixmap(0, 0, m_typingFrame);
            return;
        }
        QTextEdit::paintEvent(e);
        const int vpW = viewport()->width();
        const int vpH = viewport()->height();
        if (vpW <= 0 || vpH <= 0) return;
        const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
        const QVector<VisualLineSpan> lines = m_editMode ? collectVisualLines(scrollY + vpH) : collectVisualLines();
        int firstIdx = -1, lastIdx = -1;
        const int inset = m_editMode ? 0 : textTopInset();
        computeVisibleLineWindow(lines, scrollY + inset, vpH - inset, firstIdx, lastIdx);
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
    struct TypingGeometry {
        QRect caret;
        int blocks, block, lines;
        bool selection;
    };
    TypingGeometry typingGeometry() const {
        const auto cursor = textCursor();
        const auto caret = cursorRect(); // ensure Qt has laid out the current block
        const auto *layout = cursor.block().layout();
        return {caret, document()->blockCount(), cursor.blockNumber(), layout ? layout->lineCount() : 0,
                cursor.hasSelection()};
    }
    QTimer m_typingTimer;
    QPixmap m_typingFrame;
    TypingGeometry m_typingBefore = {};
    bool m_inTypingEdit = false;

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

    int textTopInset() const { return qRound(document()->documentMargin()); }

    void snapScrollToWholeLine(int val) {
        QScrollBar *sb = verticalScrollBar();
        if (!sb) return;
        const int vpH = qMax(40, viewport()->height());
        const QVector<VisualLineSpan> lines = collectVisualLines(val + vpH + 8);
        if (lines.isEmpty()) return;
        const int inset = textTopInset();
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
        if (m_openingLayout) return;
        QPainter p(g);
        p.fillRect(g->rect(), Qt::white);
        p.setPen(QPen(QColor(150, 150, 150), 1, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(g->width() - 1, 0, g->width() - 1, g->height());

        const int vpH = viewport()->height();
        if (vpH <= 0) return;
        const int scrollY = verticalScrollBar() ? verticalScrollBar()->value() : 0;
        const QVector<VisualLineSpan> lines = m_editMode ? collectVisualLines(scrollY + vpH + 8) : collectVisualLines();
        int firstIdx = -1, lastIdx = -1;
        const int inset = m_editMode ? 0 : textTopInset();
        computeVisibleLineWindow(lines, scrollY + inset, vpH - inset, firstIdx, lastIdx);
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
    QVector<VisualLineSpan> m_viewLines;
    bool m_profilePagination = false;
    qint64 m_qtLayoutMs = 0, m_lineScanMs = 0;
    int m_cachedWidth = -1, m_cachedHeight = -1;
    QFont m_cachedFont;
    QTextOption::WrapMode m_cachedWrap = QTextOption::NoWrap;
    bool m_showLineNumbers = true;
    bool m_openingLayout = false;
    int m_openingWidth = -1, m_openingStride = 2048, m_openingSlices = 0;
    QTextBlock m_openingBlock;
    int m_layoutPasses = 0;
    bool m_editMode = false;
    bool m_updatingLayout = false;
    bool m_snappingScroll = false;
    int m_gutterW = 0, m_vPad = 8, m_hPad = 10, m_leftPad = 6, m_sepGap = 6, m_textGap = 7;
    int m_appliedLeft = -1, m_appliedVPad = -1, m_appliedHPad = -1;
};

#endif
