#ifndef KOBROWSE_BROWSER_PAGES_H
#define KOBROWSE_BROWSER_PAGES_H

#include "pagination.h"

class BrowserPages {
public:
    BrowserPages() = default;
    explicit BrowserPages(const std::vector<int> &starts, int index = 0) : m_starts(starts) { select(index); }

    int count() const { return m_starts.empty() ? 0 : int(m_starts.size()) - 1; }
    int index() const { return m_index; }
    int beginRow() const { return count() ? m_starts[m_index] : 0; }
    int endRow() const { return count() ? m_starts[m_index + 1] : 0; }

    void rebuild(const std::vector<int> &heights, int available, bool pinFirstRow = false) {
        const int anchor = beginRow();
        if (pinFirstRow && !heights.empty()) {
            const std::vector<int> content(heights.begin() + 1, heights.end());
            m_starts = pageBoundaries(content, available - heights.front());
            for (int &row : m_starts) ++row;
        } else {
            m_starts = pageBoundaries(heights, available);
        }
        m_index = 0;
        reveal(anchor);
    }

    bool reveal(int row) {
        for (int page = 0; page < count(); ++page)
            if (row >= m_starts[page] && row < m_starts[page + 1]) return select(page);
        return false;
    }

    bool select(int page) {
        if (page < 0 || page >= count() || page == m_index) return false;
        m_index = page;
        return true;
    }

    bool turn(int direction, bool wrap) {
        if (!count() || !direction) return false;
        int next = m_index + direction;
        if (wrap && next < 0) next = count() - 1;
        else if (wrap && next >= count()) next = 0;
        else next = std::max(0, std::min(next, count() - 1));
        return select(next);
    }

private:
    std::vector<int> m_starts;
    int m_index = 0;
};
#endif
