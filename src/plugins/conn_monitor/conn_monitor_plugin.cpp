/*
 * Copyright (c) 2026
 *
 * Connectivity monitor plugin. Records APS and node-cache events during a capture session.
 */

#include <climits>
#include <QtPlugin>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QTimer>
#include <QWidget>

#include <deconz/aps_controller.h>
#include <deconz/dbg_trace.h>
#include <deconz/node.h>
#include <deconz/util.h>
#include <deconz/zdp_descriptors.h>

#include "conn_monitor_plugin.h"
#include "conn_monitor_widget.h"
#include "conn_monitor_db.h"

static QString utcStamp(qint64 tsMs)
{
    return QDateTime::fromMSecsSinceEpoch(tsMs, Qt::UTC)
        .toString(QLatin1String("yyyy-MM-ddTHH:mm:ss.zzz'Z'"));
}

ConnMonitorPlugin::ConnMonitorPlugin(QObject *parent) :
    QObject(parent)
{
    m_autoStopTimer = new QTimer(this);
    m_autoStopTimer->setSingleShot(true);
    connect(m_autoStopTimer, SIGNAL(timeout()), this, SLOT(autoStopTimerFired()));

    m_flushTimer = new QTimer(this);
    m_flushTimer->setSingleShot(false);
    m_flushTimer->setInterval(500);
    connect(m_flushTimer, SIGNAL(timeout()), this, SLOT(flushTimerFired()));

    m_db = new ConnMonitorDb;
}

ConnMonitorPlugin::~ConnMonitorPlugin()
{
    prepareUnload();
    destroyWidget();

    delete m_db;
    m_db = nullptr;
}

bool ConnMonitorPlugin::ensureDb()
{
    if (!m_db)
    {
        m_db = new ConnMonitorDb;
    }

    if (m_db->isOpen() && !m_db->isReadOnly())
    {
        return true;
    }

    if (m_db->isOpen())
    {
        m_db->close();
    }

    const QString dir = deCONZ::getStorageLocation(deCONZ::ApplicationsDataLocation);
    if (dir.isEmpty())
    {
        m_lastError = QLatin1String("deCONZ data directory is unavailable");
        return false;
    }

    if (!QDir().mkpath(dir))
    {
        m_lastError = QLatin1String("failed to create deCONZ data directory");
        return false;
    }

    const QString path = dir + QLatin1String("/conn_monitor.sqlite");
    if (!m_db->open(path))
    {
        m_lastError = QLatin1String("failed to open conn_monitor.sqlite");
        if (!m_db->lastError().isEmpty())
        {
            m_lastError += QLatin1String(": ") + m_db->lastError();
        }
        return false;
    }

    m_lastError.clear();
    DBG_Printf(DBG_INFO, "conn_monitor: database %s\n", qPrintable(path));
    return true;
}

void ConnMonitorPlugin::connectController()
{
    if (m_connected || m_unloaded)
    {
        return;
    }

    deCONZ::ApsController *apsCtrl = deCONZ::ApsController::instance();
    if (!apsCtrl)
    {
        return;
    }

    connect(apsCtrl, SIGNAL(apsdeDataConfirm(deCONZ::ApsDataConfirm)),
            this, SLOT(apsdeDataConfirm(deCONZ::ApsDataConfirm)));

    connect(apsCtrl, SIGNAL(apsdeDataIndication(deCONZ::ApsDataIndication)),
            this, SLOT(apsdeDataIndication(deCONZ::ApsDataIndication)));

    connect(apsCtrl, SIGNAL(nodeEvent(deCONZ::NodeEvent)),
            this, SLOT(nodeEvent(deCONZ::NodeEvent)));

    m_connected = true;
}

void ConnMonitorPlugin::disconnectController()
{
    deCONZ::ApsController *apsCtrl = deCONZ::ApsController::instance();
    if (apsCtrl)
    {
        disconnect(apsCtrl, nullptr, this, nullptr);
    }
    m_connected = false;
}

void ConnMonitorPlugin::prepareUnload()
{
    if (m_unloaded)
    {
        return;
    }

    m_unloaded = true;

    if (m_autoStopTimer)
    {
        m_autoStopTimer->stop();
    }
    if (m_flushTimer)
    {
        m_flushTimer->stop();
    }

    stopCapture();

    if (m_db)
    {
        m_db->close();
    }
    m_names.close();

    disconnectController();

    if (m_w)
    {
        m_w->onPluginUnloaded();
    }

    emit captureStateChanged();
}

void ConnMonitorPlugin::destroyWidget()
{
    if (!m_w)
    {
        return;
    }

    ConnMonitorWidget *widget = m_w.data();
    m_w = nullptr;
    widget->hide();
    widget->setParent(nullptr);
    delete widget;
}

void ConnMonitorPlugin::destroyWidgetSlot()
{
    destroyWidget();
}

void ConnMonitorPlugin::resumeAfterFailedUnload()
{
    m_unloaded = false;
    if (m_w)
    {
        m_w->onPluginReloaded(this);
    }
    emit captureStateChanged();
}

const char *ConnMonitorPlugin::name()
{
    return "Connectivity Monitor";
}

bool ConnMonitorPlugin::hasFeature(Features feature)
{
    switch (feature)
    {
    case WidgetFeature:
        return true;

    default:
        break;
    }

    return false;
}

QWidget *ConnMonitorPlugin::createWidget()
{
    if (m_unloaded)
    {
        return nullptr;
    }

    if (!m_w)
    {
        m_w = new ConnMonitorWidget(this, nullptr);
    }
    return m_w;
}

QDialog *ConnMonitorPlugin::createDialog()
{
    return nullptr;
}

QString ConnMonitorPlugin::dbPath() const
{
    if (m_db && !m_db->path().isEmpty())
    {
        return m_db->path();
    }

    const QString dir = deCONZ::getStorageLocation(deCONZ::ApplicationsDataLocation);
    return dir + QLatin1String("/conn_monitor.sqlite");
}

qint64 ConnMonitorPlugin::eventCount() const
{
    return m_db ? m_db->eventCount() : 0;
}

void ConnMonitorPlugin::refreshNames()
{
    if (m_unloaded)
    {
        return;
    }

    ensureNames();
}

void ConnMonitorPlugin::prepareView()
{
    if (m_unloaded)
    {
        return;
    }

    if (!m_capturing)
    {
        ensureViewDb();
    }
    ensureNames();
}

bool ConnMonitorPlugin::ensureViewDb()
{
    if (!m_db)
    {
        m_db = new ConnMonitorDb;
    }

    if (m_db->isOpen())
    {
        return true;
    }

    const QString path = dbPath();
    if (path.isEmpty() || !QFileInfo::exists(path))
    {
        return false;
    }

    if (!m_db->openReadOnly(path))
    {
        m_viewError = QLatin1String("failed to open conn_monitor.sqlite for viewing");
        if (!m_db->lastError().isEmpty())
        {
            m_viewError += QLatin1String(": ") + m_db->lastError();
        }
        return false;
    }

    m_viewError.clear();
    return true;
}

void ConnMonitorPlugin::closeViewDb()
{
    if (m_capturing || !m_db || !m_db->isReadOnly())
    {
        return;
    }

    m_db->close();
}

void ConnMonitorPlugin::ensureNames()
{
    const QString dir = deCONZ::getStorageLocation(deCONZ::ApplicationsDataLocation);
    if (dir.isEmpty())
    {
        return;
    }

    const QString path = dir + QLatin1String("/zll.db");
    if (!QFileInfo::exists(path))
    {
        return;
    }

    if (m_names.open(path))
    {
        m_names.refreshIfDue(QDateTime::currentMSecsSinceEpoch(), 30000);
    }
}

static bool eventIsBattery(const ConnMonitorEvent &event)
{
    return event.hasBattery && event.isBattery;
}

bool ConnMonitorPlugin::recentEvents(QVector<ConnMonitorEvent> &events, int limit, bool batteryOnly)
{
    events.clear();
    if (limit <= 0)
    {
        return true;
    }

    if (!m_db || !m_db->isOpen())
    {
        const QString path = dbPath();
        if (path.isEmpty() || !QFileInfo::exists(path))
        {
            m_viewError.clear();
            return true;
        }
        return false;
    }

    const QVector<ConnMonitorEvent> &pending = m_db->pendingEvents();
    for (int i = pending.size() - 1; i >= 0 && events.size() < limit; i--)
    {
        if (!batteryOnly || eventIsBattery(pending.at(i)))
        {
            events.push_back(pending.at(i));
        }
    }

    if (events.size() < limit)
    {
        QVector<ConnMonitorEvent> stored;
        if (!m_db->readRecentEvents(stored, limit - events.size(), batteryOnly))
        {
            events.clear();
            if (!m_capturing)
            {
                m_viewError = m_db->lastError().isEmpty()
                    ? QLatin1String("failed to read recent events")
                    : m_db->lastError();
            }
            return false;
        }
        events += stored;
    }

    m_viewError.clear();
    return true;
}

QString ConnMonitorPlugin::displayName(bool hasIeee, quint64 ieee, bool hasEndpoint, quint8 endpoint) const
{
    if (!hasIeee)
    {
        return QString();
    }

    return m_names.nameForIeee(ieee, hasEndpoint, endpoint);
}

QString ConnMonitorPlugin::displayNameForNwk(quint16 nwk) const
{
    deCONZ::Address addr;
    addr.setNwk(nwk);
    const deCONZ::Node *node = findNode(addr);
    if (node && node->address().hasExt())
    {
        return displayName(true, node->address().ext(), false, 0);
    }

    return QStringLiteral("0x%1").arg(nwk, 4, 16, QLatin1Char('0'));
}

qint64 ConnMonitorPlugin::sessionEventCount() const
{
    return m_db ? m_db->sessionEventCount() : 0;
}

qint64 ConnMonitorPlugin::sessionDroppedCount() const
{
    return m_db ? m_db->sessionDroppedCount() : 0;
}

qint64 ConnMonitorPlugin::remainingMs() const
{
    if (!m_capturing || !m_timerUsed || !m_sessionClock.isValid())
    {
        return 0;
    }

    const qint64 remain = m_sessionDurationMs - m_sessionClock.elapsed();
    return remain > 0 ? remain : 0;
}

bool ConnMonitorPlugin::intervalElapsed() const
{
    return m_capturing && m_timerUsed && remainingMs() <= 0;
}

void ConnMonitorPlugin::scheduleAutoStop()
{
    if (!m_timerUsed)
    {
        m_autoStopTimer->stop();
        return;
    }

    const qint64 remain = remainingMs();
    if (remain <= 0)
    {
        m_autoStopTimer->start(0);
        return;
    }

    const int ms = remain > INT_MAX ? INT_MAX : static_cast<int>(remain);
    m_autoStopTimer->start(ms);
}

bool ConnMonitorPlugin::startCapture(bool stopAfterInterval, int durationMinutes, bool batteryOnly)
{
    m_lastError.clear();

    if (m_unloaded)
    {
        m_lastError = QLatin1String("plugin is unloading");
        return false;
    }

    if (stopAfterInterval && durationMinutes < 1)
    {
        m_lastError = QLatin1String("interval must be at least 1 minute");
        return false;
    }

    if (m_capturing)
    {
        stopCapture();
    }

    if (!ensureDb())
    {
        return false;
    }

    connectController();

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 durationMs = stopAfterInterval
        ? static_cast<qint64>(durationMinutes) * 60 * 1000
        : 0;
    m_sessionId = m_db->startSession(stopAfterInterval, durationMinutes, now, now + durationMs, utcStamp(now));
    if (m_sessionId <= 0)
    {
        m_sessionId = 0;
        m_lastError = QLatin1String("failed to start capture session");
        if (!m_db->lastError().isEmpty())
        {
            m_lastError += QLatin1String(": ") + m_db->lastError();
        }
        disconnectController();
        m_db->close();
        emit captureStateChanged();
        return false;
    }

    m_capturing = true;
    m_timerUsed = stopAfterInterval;
    m_batteryOnly = batteryOnly;
    m_durationMinutes = durationMinutes;
    m_sessionDurationMs = durationMs;
    m_sessionClock.start();
    m_flushQueued = false;
    m_flushFailed = false;
    m_flushTimer->start();
    scheduleAutoStop();

    if (stopAfterInterval)
    {
        DBG_Printf(DBG_INFO, "conn_monitor: started capture, stop after %d min, battery only %d, session %lld\n",
                   durationMinutes, batteryOnly ? 1 : 0, static_cast<long long>(m_sessionId));
    }
    else
    {
        DBG_Printf(DBG_INFO, "conn_monitor: started capture until stopped, battery only %d, session %lld\n",
                   batteryOnly ? 1 : 0, static_cast<long long>(m_sessionId));
    }
    emit captureStateChanged();
    return true;
}

bool ConnMonitorPlugin::stopCapture()
{
    if (!m_capturing)
    {
        return true;
    }

    m_capturing = false;
    m_autoStopTimer->stop();
    m_flushTimer->stop();
    m_flushQueued = false;
    m_flushFailed = false;
    disconnectController();

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    qint64 sessionEvents = 0;
    qint64 dropped = 0;
    bool stored = false;
    QString dbError;
    if (m_db && m_db->isOpen())
    {
        stored = m_db->stopSession(m_sessionId, now);
        sessionEvents = m_db->sessionEventCount();
        dropped = m_db->sessionDroppedCount();
        dbError = m_db->lastError();

        // The database is only open during a capture. Closing moves the write-ahead log
        // into conn_monitor.sqlite, so that file alone holds the complete capture.
        m_db->close();
        if (dbError.isEmpty() && !m_db->lastError().isEmpty())
        {
            dbError = m_db->lastError();
        }
    }

    if (dropped > 0)
    {
        m_lastError = QString(QLatin1String("last capture lost %1 events")).arg(dropped);
        if (!dbError.isEmpty())
        {
            m_lastError += QLatin1String(": ") + dbError;
        }
    }
    else if (!stored)
    {
        m_lastError = QLatin1String("failed to store the end of the capture");
        if (!dbError.isEmpty())
        {
            m_lastError += QLatin1String(": ") + dbError;
        }
    }
    else if (!dbError.isEmpty())
    {
        m_lastError = QLatin1String("capture saved, but conn_monitor.sqlite may be incomplete: ") + dbError;
    }
    else
    {
        m_lastError.clear();
    }

    DBG_Printf(DBG_INFO, "conn_monitor: stopped capture, session %lld, events %lld, dropped %lld\n",
               static_cast<long long>(m_sessionId), static_cast<long long>(sessionEvents),
               static_cast<long long>(dropped));

    m_sessionId = 0;
    m_sessionDurationMs = 0;
    m_sessionClock.invalidate();
    m_timerUsed = false;
    m_batteryOnly = false;
    m_durationMinutes = 0;
    emit captureStateChanged();
    return true;
}

void ConnMonitorPlugin::autoStopTimerFired()
{
    if (!m_capturing || !m_timerUsed)
    {
        return;
    }

    if (remainingMs() > 0)
    {
        scheduleAutoStop();
        return;
    }

    DBG_Printf(DBG_INFO, "conn_monitor: capture interval ended, auto-stop\n");
    stopCapture();
}

void ConnMonitorPlugin::scheduleFlush()
{
    // After a failed write only the flush timer retries. An extra attempt for every
    // incoming event would keep the main thread waiting on a locked database.
    if (m_flushQueued || m_flushFailed || m_unloaded)
    {
        return;
    }

    m_flushQueued = true;
    QMetaObject::invokeMethod(this, "flushTimerFired", Qt::QueuedConnection);
}

void ConnMonitorPlugin::noteDbError()
{
    QString error = QLatin1String("database write failed");
    if (m_db && !m_db->lastError().isEmpty())
    {
        error = m_db->lastError();
    }

    if (error != m_lastError)
    {
        m_lastError = error;
        emit captureStateChanged();
    }
}

void ConnMonitorPlugin::flushTimerFired()
{
    m_flushQueued = false;

    // A queued call can arrive after the capture was stopped and the database closed.
    if (!m_capturing || !m_db || !m_db->isOpen())
    {
        return;
    }

    if (!m_db->flush())
    {
        m_flushFailed = true;
        noteDbError();
    }
    else
    {
        m_flushFailed = false;
        if (!m_lastError.isEmpty())
        {
            m_lastError.clear();
            emit captureStateChanged();
        }
    }

    if (intervalElapsed())
    {
        stopCapture();
    }
}

const deCONZ::Node *ConnMonitorPlugin::findNode(const deCONZ::Address &addr) const
{
    deCONZ::ApsController *ctrl = deCONZ::ApsController::instance();
    if (!ctrl)
    {
        return nullptr;
    }

    deCONZ::Address resolved = addr;
    if (resolved.hasNwk() || resolved.hasExt())
    {
        ctrl->resolveAddress(resolved);
    }

    int i = 0;
    const deCONZ::Node *node = nullptr;
    while (ctrl->getNode(i, &node) == 0)
    {
        if (resolved.hasExt() && node->address().hasExt() && node->address().ext() == resolved.ext())
        {
            return node;
        }
        if (!resolved.hasExt() && resolved.hasNwk() && node->address().hasNwk() &&
            node->address().nwk() == resolved.nwk())
        {
            return node;
        }
        i++;
    }

    return nullptr;
}

void ConnMonitorPlugin::fillAddresses(ConnMonitorEvent &event, const deCONZ::Address &src, const deCONZ::Address &dst) const
{
    deCONZ::Address srcResolved = src;
    deCONZ::Address dstResolved = dst;
    deCONZ::ApsController *ctrl = deCONZ::ApsController::instance();
    if (ctrl)
    {
        if (srcResolved.hasNwk() || srcResolved.hasExt())
        {
            ctrl->resolveAddress(srcResolved);
        }
        if (dstResolved.hasNwk() || dstResolved.hasExt())
        {
            ctrl->resolveAddress(dstResolved);
        }
    }

    if (srcResolved.hasExt())
    {
        event.hasSrcIeee = true;
        event.srcIeee = srcResolved.ext();
    }
    if (srcResolved.hasNwk())
    {
        event.hasSrcNwk = true;
        event.srcNwk = srcResolved.nwk();
    }
    if (dstResolved.hasExt())
    {
        event.hasDstIeee = true;
        event.dstIeee = dstResolved.ext();
    }
    if (dstResolved.hasNwk())
    {
        event.hasDstNwk = true;
        event.dstNwk = dstResolved.nwk();
    }

    if (srcResolved.hasGroup())
    {
        event.hasSrcGroup = true;
        event.srcGroup = srcResolved.group();
    }
    if (dstResolved.hasGroup())
    {
        event.hasDstGroup = true;
        event.dstGroup = dstResolved.group();
    }
}

void ConnMonitorPlugin::fillSnapshot(ConnMonitorEvent &event, const deCONZ::Node *node) const
{
    if (!node)
    {
        return;
    }

    event.hasEndDevice = true;
    event.isEndDevice = node->isEndDevice();
    event.hasZombie = true;
    event.isZombie = node->isZombie();

    bool rxOnWhenIdle = (node->macCapabilities() & deCONZ::MacReceiverOnWhenIdle) != 0;
    bool mainsPowered = (node->macCapabilities() & deCONZ::MacIsMainsPowered) != 0;

    if (!node->nodeDescriptor().isNull())
    {
        rxOnWhenIdle = node->nodeDescriptor().receiverOnWhenIdle();
        mainsPowered = node->nodeDescriptor().isMainsPowered();
    }

    event.hasRxOnWhenIdle = true;
    event.rxOnWhenIdle = rxOnWhenIdle;
    event.hasMainsPowered = true;
    event.isMainsPowered = mainsPowered;

    // Sleepy battery devices are end devices with the receiver off when idle and not mains powered.
    event.hasBattery = true;
    event.isBattery = event.isEndDevice && !rxOnWhenIdle && !mainsPowered;
}

void ConnMonitorPlugin::recordEvent(ConnMonitorEvent &event)
{
    if (!m_capturing || m_unloaded || !m_db || !m_db->isOpen())
    {
        return;
    }

    if (intervalElapsed())
    {
        stopCapture();
        return;
    }

    // Battery-only captures keep the subject device of the event: the source for
    // incoming APS and node events, and the destination for outgoing confirms.
    if (m_batteryOnly && !(event.hasBattery && event.isBattery))
    {
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    event.tsMs = now;
    event.tsUtc = utcStamp(now);
    event.sessionId = m_sessionId;
    if (!m_db->enqueue(event))
    {
        noteDbError();
        return;
    }

    if (m_db->needsFlush())
    {
        scheduleFlush();
    }
}

void ConnMonitorPlugin::apsdeDataIndication(const deCONZ::ApsDataIndication &ind)
{
    if (!m_capturing)
    {
        return;
    }

    ConnMonitorEvent event;
    event.kind = QLatin1String("aps_indication");
    fillAddresses(event, ind.srcAddress(), ind.dstAddress());
    event.hasSrcEp = true;
    event.srcEp = ind.srcEndpoint();
    event.hasDstEp = true;
    event.dstEp = ind.dstEndpoint();
    event.hasProfile = true;
    event.profileId = ind.profileId();
    event.hasCluster = true;
    event.clusterId = ind.clusterId();
    if (ind.linkQuality() != 0xFF)
    {
        event.hasLqi = true;
        event.lqi = ind.linkQuality();
    }
    if (ind.version() >= 2)
    {
        // Older indications have no RSSI field and keep the default 0.
        // From version 2 on, 0 dBm is a real measurement.
        event.hasRssi = true;
        event.rssi = ind.rssi();
    }
    if (ind.previousHop() != 0xFFFF)
    {
        event.hasPrevHop = true;
        event.prevHop = ind.previousHop();
    }
    event.hasStatus = true;
    event.status = ind.status();
    event.hasPayloadLen = true;
    event.payloadLen = ind.asdu().size();

    fillSnapshot(event, findNode(ind.srcAddress()));
    recordEvent(event);
}

void ConnMonitorPlugin::apsdeDataConfirm(const deCONZ::ApsDataConfirm &conf)
{
    if (!m_capturing)
    {
        return;
    }

    ConnMonitorEvent event;
    event.kind = QLatin1String("aps_confirm");

    deCONZ::Address src;
    deCONZ::ApsController *ctrl = deCONZ::ApsController::instance();
    const deCONZ::Node *self = nullptr;
    if (ctrl && ctrl->getNode(0, &self) == 0 && self)
    {
        src = self->address();
    }
    fillAddresses(event, src, conf.dstAddress());
    event.hasSrcEp = true;
    event.srcEp = conf.srcEndpoint();
    // A group confirm has no destination endpoint. The field stays at the unset value 0xFF.
    if (conf.dstAddressMode() == deCONZ::ApsNwkAddress ||
        conf.dstAddressMode() == deCONZ::ApsExtAddress)
    {
        event.hasDstEp = true;
        event.dstEp = conf.dstEndpoint();
    }
    event.hasStatus = true;
    event.status = conf.status();

    fillSnapshot(event, findNode(conf.dstAddress()));
    recordEvent(event);
}

void ConnMonitorPlugin::nodeEvent(const deCONZ::NodeEvent &event)
{
    if (!m_capturing)
    {
        return;
    }

    QString kind;
    switch (event.event())
    {
    case deCONZ::NodeEvent::NodeAdded:
        kind = QLatin1String("node_added");
        break;
    case deCONZ::NodeEvent::NodeRemoved:
        kind = QLatin1String("node_removed");
        break;
    case deCONZ::NodeEvent::NodeMacDataRequest:
        kind = QLatin1String("mac_poll");
        break;
    case deCONZ::NodeEvent::NodeZombieChanged:
        kind = QLatin1String("zombie_change");
        break;
    case deCONZ::NodeEvent::UpdatedNodeAddress:
        kind = QLatin1String("address_change");
        break;
    case deCONZ::NodeEvent::UpdatedNodeDescriptor:
        kind = QLatin1String("node_descriptor");
        break;
    case deCONZ::NodeEvent::UpdatedPowerDescriptor:
        kind = QLatin1String("power_descriptor");
        break;
    case deCONZ::NodeEvent::UpdatedUserDescriptor:
        kind = QLatin1String("user_descriptor");
        break;
    case deCONZ::NodeEvent::UpdatedSimpleDescriptor:
        kind = QLatin1String("simple_descriptor");
        break;
    case deCONZ::NodeEvent::UpdatedClusterData:
        kind = QLatin1String("cluster_update");
        break;
    case deCONZ::NodeEvent::UpdatedClusterDataZclRead:
        kind = QLatin1String("cluster_zcl_read");
        break;
    case deCONZ::NodeEvent::UpdatedClusterDataZclReport:
        kind = QLatin1String("cluster_zcl_report");
        break;
    default:
        return;
    }

    if (!event.node())
    {
        return;
    }

    ConnMonitorEvent rec;
    rec.kind = kind;
    fillAddresses(rec, event.node()->address(), deCONZ::Address());

    // Endpoint 0, profile 0 and cluster 0 are valid. Store them only for events that carry them.
    const bool clusterEvent = event.event() == deCONZ::NodeEvent::UpdatedClusterData ||
                              event.event() == deCONZ::NodeEvent::UpdatedClusterDataZclRead ||
                              event.event() == deCONZ::NodeEvent::UpdatedClusterDataZclReport;
    if (clusterEvent || event.event() == deCONZ::NodeEvent::UpdatedSimpleDescriptor)
    {
        rec.hasSrcEp = true;
        rec.srcEp = event.endpoint();
    }
    if (clusterEvent)
    {
        rec.hasProfile = true;
        rec.profileId = event.profileId();
        rec.hasCluster = true;
        rec.clusterId = event.clusterId();
    }
    fillSnapshot(rec, event.node());
    recordEvent(rec);
}
