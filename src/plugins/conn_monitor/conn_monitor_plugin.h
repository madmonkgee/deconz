#ifndef CONN_MONITOR_PLUGIN_H
#define CONN_MONITOR_PLUGIN_H

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <deconz/types.h>
#include <deconz/aps.h>
#include <deconz/node_interface.h>
#include <deconz/node_event.h>
#include "conn_monitor_db.h"
#include "conn_monitor_names.h"

class QTimer;
class ConnMonitorWidget;

namespace deCONZ {
class Node;
}

class ConnMonitorPlugin : public QObject,
                          public deCONZ::NodeInterface
{
    Q_OBJECT
    Q_INTERFACES(deCONZ::NodeInterface)
#if QT_VERSION >= 0x050000
    Q_PLUGIN_METADATA(IID "org.ericgee.ConnMonitorPlugin")
#endif

public:
    explicit ConnMonitorPlugin(QObject *parent = nullptr);
    ~ConnMonitorPlugin() override;

    const char *name() override;
    bool hasFeature(Features feature) override;
    QWidget *createWidget() override;
    QDialog *createDialog() override;
    void destroyWidget();

    bool startCapture(bool stopAfterInterval, int durationMinutes, bool batteryOnly);
    bool stopCapture();
    bool isCapturing() const { return m_capturing; }
    bool batteryOnly() const { return m_batteryOnly; }
    bool timerUsed() const { return m_timerUsed; }
    int durationMinutes() const { return m_durationMinutes; }
    qint64 remainingMs() const;
    QString dbPath() const;
    qint64 eventCount() const;
    qint64 sessionEventCount() const;
    qint64 sessionDroppedCount() const;
    QString lastError() const { return m_lastError.isEmpty() ? m_viewError : m_lastError; }
    //! Reloads speaking names when the cache is due.
    void refreshNames();
    //! Opens the databases needed to show stored events while the widget is idle.
    void prepareView();
    //! Closes an idle read-only view connection. A running capture keeps its write connection.
    void closeViewDb();
    bool recentEvents(QVector<ConnMonitorEvent> &events, int limit, bool batteryOnly);
    QString displayName(bool hasIeee, quint64 ieee, bool hasEndpoint, quint8 endpoint) const;
    QString displayNameForNwk(quint16 nwk) const;
    int namesGeneration() const { return m_names.generation(); }

public Q_SLOTS:
    void prepareUnload();
    void resumeAfterFailedUnload();
    void destroyWidgetSlot();
    void apsdeDataIndication(const deCONZ::ApsDataIndication &ind);
    void apsdeDataConfirm(const deCONZ::ApsDataConfirm &conf);
    void nodeEvent(const deCONZ::NodeEvent &event);
    void autoStopTimerFired();
    void flushTimerFired();

Q_SIGNALS:
    void captureStateChanged();

private:
    bool ensureDb();
    bool ensureViewDb();
    void ensureNames();
    void connectController();
    void disconnectController();
    void recordEvent(ConnMonitorEvent &event);
    const deCONZ::Node *findNode(const deCONZ::Address &addr) const;
    void fillAddresses(ConnMonitorEvent &event, const deCONZ::Address &src, const deCONZ::Address &dst) const;
    void fillSnapshot(ConnMonitorEvent &event, const deCONZ::Node *node) const;
    void scheduleAutoStop();
    void scheduleFlush();
    bool intervalElapsed() const;
    void noteDbError();

    ConnMonitorDb *m_db = nullptr;
    ConnMonitorNames m_names;
    QPointer<ConnMonitorWidget> m_w;
    QTimer *m_autoStopTimer = nullptr;
    QTimer *m_flushTimer = nullptr;
    bool m_capturing = false;
    bool m_unloaded = false;
    bool m_connected = false;
    bool m_flushQueued = false;
    bool m_flushFailed = false;
    bool m_timerUsed = false;
    bool m_batteryOnly = false;
    int m_durationMinutes = 0;
    qint64 m_sessionId = 0;
    qint64 m_sessionDurationMs = 0;
    QElapsedTimer m_sessionClock; //!< Monotonic, the interval must not follow wall clock steps.
    QString m_lastError;
    QString m_viewError;
};

#endif // CONN_MONITOR_PLUGIN_H
