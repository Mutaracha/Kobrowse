#ifndef KOBROWSE_SCREENSHOT_RESTORE_H
#define KOBROWSE_SCREENSHOT_RESTORE_H

#include <QElapsedTimer>
#include <atomic>

// GUI thread owns the restore flow. The path hook reads only atomic state.
template <typename Clock = QElapsedTimer>
class ScreenshotRestore {
public:
    enum class Result { Idle, Applied, Exhausted };

    bool requested() const { return m_requested; }
    bool pending() const { return m_pending; }
    bool redirecting() const { return m_redirect.load(); }
    bool routeEnabled() const { return m_redirect.load() || m_preparedRoute.load(); }

    void prepareStartup(bool enabled, bool usableDestination) {
        configure(enabled);
        // Nickel may already have screenshots on before FeatureSettings is ready.
        m_preparedRoute.store(enabled && usableDestination);
    }

    void configure(bool enabled) {
        if (enabled && !m_requested) {
            m_requested = true;
            queue();
        } else if (!enabled) {
            if (m_requested) m_pending = false;
            m_requested = false;
            m_redirect.store(false);
            m_preparedRoute.store(false);
        }
    }

    void queue() {
        if (!m_requested) return;
        schedule();
        m_redirect.store(false);
        // Do not drop boot routing on wake/USB requeue. The path hook
        // independently checks storage and suppresses routing during USB close.
    }

    void settingsApplied(bool applied) {
        m_redirect.store(m_requested && applied);
        if (m_requested && applied) m_preparedRoute.store(true);
        m_pending = !applied;
        if (!applied) schedule();
    }

    template <typename UsbVisible, typename Apply>
    Result poll(bool pathHookAvailable, UsbVisible usbVisible, Apply apply) {
        if (!m_pending || (m_requested && !pathHookAvailable)) return Result::Idle;
        if (usbVisible()) { m_readyTicks = 0; return Result::Idle; }
        // Require consecutive eligible polls and pace attempts independently.
        if (++m_readyTicks < 3 || m_delay.elapsed() < 2000) return Result::Idle;
        m_readyTicks = 0;
        m_delay.restart();
        if (apply(m_requested)) {
            m_pending = false;
            m_redirect.store(m_requested);
            m_preparedRoute.store(m_requested);
            return Result::Applied;
        }
        if (++m_attempts >= 8) {
            m_pending = false;
            return Result::Exhausted;
        }
        return Result::Idle;
    }

private:
    void schedule() {
        m_pending = true;
        m_readyTicks = m_attempts = 0;
        m_delay.start();
    }

    bool m_requested = false, m_pending = false;
    int m_readyTicks = 0, m_attempts = 0;
    Clock m_delay;
    std::atomic<bool> m_redirect{false}, m_preparedRoute{false};
};

#endif
