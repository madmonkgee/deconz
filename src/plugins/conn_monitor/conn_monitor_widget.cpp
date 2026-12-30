/*
 * Copyright (c) 2026
 *
 * Connectivity monitor plugin widget.
 */

#include <QAbstractItemView>
#include <QCheckBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

#include "conn_monitor_widget.h"
#include "conn_monitor_plugin.h"

static const int kRecentEventLimit = 50;

static QString formatRemain(qint64 ms)
{
    if (ms < 0)
    {
        ms = 0;
    }

    const qint64 totalSec = ms / 1000;
    const qint64 hours = totalSec / 3600;
    const qint64 minutes = (totalSec % 3600) / 60;
    const qint64 seconds = totalSec % 60;
    return QStringLiteral("%1:%2:%3")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
}

static QString eventLabel(const QString &kind)
{
    if (kind == QLatin1String("aps_indication")) return QLatin1String("APS received");
    if (kind == QLatin1String("aps_confirm")) return QLatin1String("APS sent");
    if (kind == QLatin1String("cluster_zcl_report")) return QLatin1String("ZCL report");
    if (kind == QLatin1String("cluster_zcl_read")) return QLatin1String("ZCL read");
    if (kind == QLatin1String("cluster_update")) return QLatin1String("Cluster update");
    if (kind == QLatin1String("mac_poll")) return QLatin1String("MAC poll");
    if (kind == QLatin1String("node_added")) return QLatin1String("Node added");
    if (kind == QLatin1String("node_removed")) return QLatin1String("Node removed");
    if (kind == QLatin1String("zombie_change")) return QLatin1String("Zombie change");
    if (kind == QLatin1String("address_change")) return QLatin1String("Address change");
    if (kind == QLatin1String("node_descriptor")) return QLatin1String("Node descriptor");
    if (kind == QLatin1String("power_descriptor")) return QLatin1String("Power descriptor");
    if (kind == QLatin1String("user_descriptor")) return QLatin1String("User descriptor");
    if (kind == QLatin1String("simple_descriptor")) return QLatin1String("Simple descriptor");
    return kind;
}

static QString clusterLabel(quint16 clusterId)
{
    const char *name = nullptr;
    switch (clusterId)
    {
    case 0x0000: name = "Basic"; break;
    case 0x0001: name = "Power configuration"; break;
    case 0x0003: name = "Identify"; break;
    case 0x0004: name = "Groups"; break;
    case 0x0005: name = "Scenes"; break;
    case 0x0006: name = "On/Off"; break;
    case 0x0008: name = "Level control"; break;
    case 0x0012: name = "Multistate input"; break;
    case 0x0019: name = "OTA upgrade"; break;
    case 0x0020: name = "Poll control"; break;
    case 0x0400: name = "Illuminance"; break;
    case 0x0402: name = "Temperature"; break;
    case 0x0403: name = "Pressure"; break;
    case 0x0405: name = "Humidity"; break;
    case 0x0406: name = "Occupancy"; break;
    case 0x0702: name = "Metering"; break;
    case 0x0B04: name = "Electrical measurement"; break;
    case 0x0B05: name = "Diagnostics"; break;
    case 0xFC00: name = "Manufacturer"; break;
    case 0xFCC0: name = "Hue remote"; break;
    default: break;
    }

    const QString hex = QStringLiteral("0x%1").arg(clusterId, 4, 16, QLatin1Char('0'));
    if (!name)
    {
        return hex;
    }
    return hex + QLatin1Char(' ') + QLatin1String(name);
}

static QString hexStatus(quint8 status)
{
    return QStringLiteral("0x%1").arg(status, 2, 16, QLatin1Char('0'));
}

static QTableWidgetItem *textItem(const QString &text)
{
    QTableWidgetItem *item = new QTableWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    return item;
}

ConnMonitorWidget::ConnMonitorWidget(ConnMonitorPlugin *plugin, QWidget *parent) :
    QWidget(parent),
    m_plugin(plugin)
{
    setWindowTitle(QLatin1String("Connectivity Monitor"));

    m_status = new QLabel(this);
    m_dbPath = new QLabel(this);
    m_eventCount = new QLabel(this);
    m_start = new QPushButton(tr("Start"), this);
    m_stop = new QPushButton(tr("Stop"), this);
    m_stopAfter = new QCheckBox(tr("Stop after interval"), this);
    m_batteryOnly = new QCheckBox(tr("Battery devices only"), this);
    m_durationMinutes = new QSpinBox(this);
    m_events = new QTableWidget(this);

    m_dbPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_dbPath->setWordWrap(true);

    m_durationMinutes->setRange(1, 525600);
    m_durationMinutes->setValue(60);
    m_durationMinutes->setSuffix(tr(" min"));
    m_durationMinutes->setEnabled(false);

    m_events->setColumnCount(9);
    m_events->setHorizontalHeaderLabels(QStringList()
                                        << tr("Time")
                                        << tr("Event")
                                        << tr("Device")
                                        << tr("From")
                                        << tr("To")
                                        << tr("Cluster")
                                        << tr("Signal")
                                        << tr("Hop")
                                        << tr("Result"));
    m_events->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_events->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_events->setSelectionMode(QAbstractItemView::SingleSelection);
    m_events->setAlternatingRowColors(true);
    m_events->verticalHeader()->setVisible(false);
    m_events->horizontalHeader()->setStretchLastSection(true);
    m_events->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_events->setMinimumHeight(220);

    QHBoxLayout *buttons = new QHBoxLayout;
    buttons->addWidget(m_start);
    buttons->addWidget(m_stop);
    buttons->addStretch();

    QHBoxLayout *interval = new QHBoxLayout;
    interval->addWidget(m_stopAfter);
    interval->addWidget(m_durationMinutes);
    interval->addStretch();

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->addWidget(m_status);
    layout->addWidget(m_dbPath);
    layout->addWidget(m_eventCount);
    layout->addWidget(m_batteryOnly);
    layout->addLayout(interval);
    layout->addLayout(buttons);
    layout->addWidget(m_events, 1);

    connect(m_start, SIGNAL(clicked()), this, SLOT(startClicked()));
    connect(m_stop, SIGNAL(clicked()), this, SLOT(stopClicked()));
    connect(m_stopAfter, SIGNAL(toggled(bool)), this, SLOT(stopAfterToggled(bool)));
    connect(m_batteryOnly, SIGNAL(toggled(bool)), this, SLOT(refresh()));

    if (m_plugin)
    {
        connect(m_plugin, SIGNAL(captureStateChanged()), this, SLOT(refresh()));
    }

    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setInterval(1000);
    connect(m_refreshTimer, SIGNAL(timeout()), this, SLOT(refresh()));
    m_refreshTimer->start();

    refresh();
}

ConnMonitorWidget::~ConnMonitorWidget()
{
}

void ConnMonitorWidget::setPlugin(ConnMonitorPlugin *plugin)
{
    if (m_plugin)
    {
        disconnect(m_plugin, nullptr, this, nullptr);
    }

    m_plugin = plugin;

    if (m_plugin)
    {
        connect(m_plugin, SIGNAL(captureStateChanged()), this, SLOT(refresh()));
    }

    refresh();
}

void ConnMonitorWidget::onPluginUnloaded()
{
    if (m_refreshTimer)
    {
        m_refreshTimer->stop();
    }
    setPlugin(nullptr);
}

void ConnMonitorWidget::onPluginReloaded(ConnMonitorPlugin *plugin)
{
    setPlugin(plugin);
    if (m_refreshTimer && !m_refreshTimer->isActive())
    {
        m_refreshTimer->start();
    }
}

void ConnMonitorWidget::startClicked()
{
    if (m_plugin)
    {
        m_plugin->startCapture(m_stopAfter->isChecked(), m_durationMinutes->value(), m_batteryOnly->isChecked());
    }
    refresh();
}

void ConnMonitorWidget::stopClicked()
{
    if (m_plugin)
    {
        m_plugin->stopCapture();
    }
    refresh();
}

void ConnMonitorWidget::stopAfterToggled(bool checked)
{
    const bool capturing = m_plugin && m_plugin->isCapturing();
    m_durationMinutes->setEnabled(m_plugin && !capturing && checked);
}

void ConnMonitorWidget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    m_eventFingerprint.clear();
    m_eventViewKey.clear();
    refresh();
}

void ConnMonitorWidget::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    if (m_plugin && !m_plugin->isCapturing())
    {
        m_plugin->closeViewDb();
    }
}

void ConnMonitorWidget::refreshHopNames()
{
    if (!m_events || !m_plugin)
    {
        return;
    }

    for (int row = 0; row < m_events->rowCount(); row++)
    {
        QTableWidgetItem *item = m_events->item(row, 7);
        if (!item)
        {
            continue;
        }

        const QVariant hop = item->data(Qt::UserRole);
        if (!hop.isValid())
        {
            continue;
        }

        const QString name = m_plugin->displayNameForNwk(static_cast<quint16>(hop.toUInt()));
        if (item->text() != name)
        {
            item->setText(name);
        }
    }
}

void ConnMonitorWidget::refreshEvents()
{
    if (!m_events)
    {
        return;
    }

    if (!m_plugin)
    {
        m_events->setRowCount(0);
        m_eventFingerprint.clear();
        m_eventViewKey.clear();
        return;
    }

    const bool batteryOnly = m_plugin->isCapturing() ? m_plugin->batteryOnly() : m_batteryOnly->isChecked();
    const QString viewKey = QStringLiteral("%1|%2|%3")
                                .arg(batteryOnly ? 1 : 0)
                                .arg(m_plugin->eventCount())
                                .arg(m_plugin->namesGeneration());
    if (!m_eventViewKey.isEmpty() && viewKey == m_eventViewKey)
    {
        refreshHopNames();
        return;
    }

    m_plugin->prepareView();

    const QString loadedKey = QStringLiteral("%1|%2|%3")
                                  .arg(batteryOnly ? 1 : 0)
                                  .arg(m_plugin->eventCount())
                                  .arg(m_plugin->namesGeneration());

    QVector<ConnMonitorEvent> events;
    if (!m_plugin->recentEvents(events, kRecentEventLimit, batteryOnly))
    {
        refreshHopNames();
        return;
    }

    QString fingerprint = loadedKey + QLatin1Char('|') + QString::number(events.size());
    for (int i = 0; i < events.size(); i++)
    {
        const ConnMonitorEvent &event = events.at(i);
        fingerprint += QLatin1Char('|') + QString::number(event.id);
        if (event.id == 0)
        {
            fingerprint += QLatin1Char(':') + QString::number(event.tsMs);
            fingerprint += QLatin1Char(':') + event.kind;
            fingerprint += QLatin1Char(':') + QString::number(event.srcIeee);
            fingerprint += QLatin1Char(':') + QString::number(event.dstIeee);
        }
    }
    m_eventViewKey = loadedKey;
    if (fingerprint == m_eventFingerprint)
    {
        refreshHopNames();
        return;
    }
    m_eventFingerprint = fingerprint;

    m_events->setUpdatesEnabled(false);
    m_events->setRowCount(events.size());
    for (int row = 0; row < events.size(); row++)
    {
        const ConnMonitorEvent &event = events.at(row);
        const bool confirm = event.kind == QLatin1String("aps_confirm");
        const bool hasSubjectIeee = confirm ? event.hasDstIeee : event.hasSrcIeee;
        const quint64 subjectIeee = confirm ? event.dstIeee : event.srcIeee;
        const bool hasSubjectEp = confirm ? event.hasDstEp : event.hasSrcEp;
        const quint8 subjectEp = confirm ? event.dstEp : event.srcEp;

        QString toName;
        if (event.hasDstIeee)
        {
            toName = m_plugin->displayName(true, event.dstIeee, event.hasDstEp, event.dstEp);
        }
        else if (event.hasDstGroup)
        {
            toName = tr("Group 0x%1").arg(event.dstGroup, 4, 16, QLatin1Char('0'));
        }
        else if (event.hasDstNwk)
        {
            toName = m_plugin->displayNameForNwk(event.dstNwk);
        }

        QString signal;
        if (event.hasLqi)
        {
            signal = tr("LQI %1").arg(event.lqi);
        }
        if (event.hasRssi)
        {
            if (!signal.isEmpty())
            {
                signal += QLatin1String(", ");
            }
            signal += tr("RSSI %1").arg(event.rssi);
        }

        QString result;
        if (event.hasStatus)
        {
            result = event.status == 0 ? tr("OK") : hexStatus(event.status);
        }

        const QString time = QDateTime::fromMSecsSinceEpoch(event.tsMs).toLocalTime()
                                 .toString(QLatin1String("yyyy-MM-dd HH:mm:ss.zzz"));

        m_events->setItem(row, 0, textItem(time));
        m_events->setItem(row, 1, textItem(eventLabel(event.kind)));
        m_events->setItem(row, 2, textItem(m_plugin->displayName(hasSubjectIeee, subjectIeee, hasSubjectEp, subjectEp)));
        m_events->setItem(row, 3, textItem(m_plugin->displayName(event.hasSrcIeee, event.srcIeee, event.hasSrcEp, event.srcEp)));
        m_events->setItem(row, 4, textItem(toName));
        m_events->setItem(row, 5, textItem(event.hasCluster ? clusterLabel(event.clusterId) : QString()));
        m_events->setItem(row, 6, textItem(signal));
        QTableWidgetItem *hopItem = textItem(event.hasPrevHop ? m_plugin->displayNameForNwk(event.prevHop) : QString());
        if (event.hasPrevHop)
        {
            hopItem->setData(Qt::UserRole, event.prevHop);
        }
        m_events->setItem(row, 7, hopItem);
        m_events->setItem(row, 8, textItem(result));
    }
    m_events->setUpdatesEnabled(true);
}

void ConnMonitorWidget::refresh()
{
    if (!isVisible())
    {
        if (m_plugin && !m_plugin->isCapturing())
        {
            m_plugin->closeViewDb();
        }
        return;
    }

    if (!m_plugin)
    {
        m_status->setText(tr("Status: plugin unloaded"));
        m_start->setEnabled(false);
        m_stop->setEnabled(false);
        m_stopAfter->setEnabled(false);
        m_batteryOnly->setEnabled(false);
        m_durationMinutes->setEnabled(false);
        refreshEvents();
        return;
    }

    m_plugin->refreshNames();
    m_dbPath->setText(tr("Database: %1").arg(m_plugin->dbPath()));
    m_eventCount->setText(tr("Event count: %1").arg(m_plugin->eventCount()));

    const bool capturing = m_plugin->isCapturing();
    m_start->setEnabled(!capturing);
    m_stop->setEnabled(capturing);
    m_stopAfter->setEnabled(!capturing);
    m_batteryOnly->setEnabled(!capturing);
    m_durationMinutes->setEnabled(!capturing && m_stopAfter->isChecked());

    if (capturing && m_batteryOnly->isChecked() != m_plugin->batteryOnly())
    {
        m_batteryOnly->setChecked(m_plugin->batteryOnly());
    }

    if (capturing)
    {
        QString status;
        if (m_plugin->timerUsed())
        {
            status = tr("Status: capturing, stop after %1 min, %2 remaining, session events %3")
                         .arg(m_plugin->durationMinutes())
                         .arg(formatRemain(m_plugin->remainingMs()))
                         .arg(m_plugin->sessionEventCount());
        }
        else
        {
            status = tr("Status: capturing until stopped, session events %1")
                         .arg(m_plugin->sessionEventCount());
        }

        if (m_plugin->batteryOnly())
        {
            status += tr(", battery devices only");
        }

        // Lost events stay visible for the whole capture, a gap must not look like a silent node.
        const qint64 dropped = m_plugin->sessionDroppedCount();
        if (dropped > 0)
        {
            status += tr(", dropped %1").arg(dropped);
        }

        if (!m_plugin->lastError().isEmpty())
        {
            status += tr(" (%1)").arg(m_plugin->lastError());
        }
        m_status->setText(status);
    }
    else if (!m_plugin->lastError().isEmpty())
    {
        m_status->setText(tr("Status: idle (%1)").arg(m_plugin->lastError()));
    }
    else
    {
        m_status->setText(tr("Status: idle"));
    }

    refreshEvents();
    m_eventCount->setText(tr("Event count: %1").arg(m_plugin->eventCount()));
    if (!m_plugin->isCapturing())
    {
        if (!m_plugin->lastError().isEmpty())
        {
            m_status->setText(tr("Status: idle (%1)").arg(m_plugin->lastError()));
        }
        m_plugin->closeViewDb();
    }
}
