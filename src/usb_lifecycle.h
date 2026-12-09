#ifndef KOBROWSE_USB_LIFECYCLE_H
#define KOBROWSE_USB_LIFECYCLE_H

#include <QAction>
#include <QCoreApplication>
#include <QPointer>
#include <QTimer>
#include <atomic>
#include <functional>

// Coordinates USB notifications and draining filesystem work. The application
// supplies its window policy, logging, and screenshot restoration callbacks.
class UsbLifecycle : public QObject {
public:
    struct Jobs { bool paste, zip; };
    struct Host {
        std::function<Jobs()> activeJobs;
        std::function<void()> cancelJobs;
        std::function<bool()> hasWindows;
        std::function<void()> closeWindows;
        std::function<void(const QString &)> log;
        std::function<void()> queueScreenshotRestore;
        std::function<bool()> screenshotRestorePending;
    };

    UsbLifecycle(const Host &host, std::atomic<bool> &closing, QObject *parent)
        : QObject(parent), m_host(host), m_closing(closing), m_retry(this), m_plug(this), m_unplug(this) {
        m_retry.setSingleShot(true);
        m_retry.setInterval(0);
        connect(&m_retry, &QTimer::timeout, this, [this]() { close(true); });
        connect(&m_plug, &QAction::triggered, this, [this]() {
            m_host.queueScreenshotRestore();
            close(true);
        });
        connect(&m_unplug, &QAction::triggered, this, [this]() { m_host.queueScreenshotRestore(); });
    }

    void bind(QObject *plug, QObject *workflow) {
        if (plug && plug != m_manager) {
            if (m_manager) {
                disconnect(m_manager.data(), SIGNAL(plugged()), &m_plug, SLOT(trigger()));
                disconnect(m_manager.data(), SIGNAL(unplugged()), &m_unplug, SLOT(trigger()));
            }
            m_manager = plug;
            // AutoConnection delivers synchronously on the GUI thread.
            connect(plug, SIGNAL(plugged()), &m_plug, SLOT(trigger()), Qt::AutoConnection);
            if (plug->metaObject()->indexOfSignal("unplugged()") >= 0)
                connect(plug, SIGNAL(unplugged()), &m_unplug, SLOT(trigger()), Qt::AutoConnection);
        }
        if (workflow && workflow != m_workflow) {
            if (m_workflow) disconnect(m_workflow.data(), SIGNAL(aboutToConnect()), &m_plug, SLOT(trigger()));
            m_workflow = workflow;
            connect(workflow, SIGNAL(aboutToConnect()), &m_plug, SLOT(trigger()), Qt::AutoConnection);
        }
    }

    bool managersBound() const { return m_manager && m_workflow; }
    const QTimer &retryTimer() const { return m_retry; }

    void observeNativeView() {
        if (!m_host.screenshotRestorePending()) m_host.queueScreenshotRestore();
        close(true);
    }

    void close(bool usbSignal) {
        const Jobs jobs = m_host.activeJobs();
        if (jobs.paste || jobs.zip) {
            m_host.cancelJobs();
            if (!usbSignal && !m_stopLogged) {
                m_stopLogged = true;
                m_host.log(jobs.paste ? QStringLiteral("USB lifecycle: stopping paste before closing")
                                      : QStringLiteral("USB lifecycle: stopping zip before closing"));
            }
            if (!m_retry.isActive()) m_retry.start(200);
            return;
        }
        m_stopLogged = false;
        if (m_retry.isActive()) m_retry.stop();
        m_retry.setInterval(0);
        // Prevent writes to onboard storage during native USB-triggered closure.
        struct LogSilence {
            std::atomic<bool> &closing;
            bool active;
            LogSilence(std::atomic<bool> &flag, bool enabled) : closing(flag), active(enabled) {
                if (active) closing.store(true);
            }
            ~LogSilence() { if (active) closing.store(false); }
        } silence(m_closing, usbSignal);
        if (!usbSignal && m_host.hasWindows()) m_host.log(QStringLiteral("USB lifecycle: closing windows"));
        m_host.closeWindows();
    }

private:
    const Host m_host;
    std::atomic<bool> &m_closing;
    QTimer m_retry;
    QAction m_plug, m_unplug;
    QPointer<QObject> m_manager, m_workflow;
    bool m_stopLogged = false;
};

#endif
