/*
 * Copyright (c) 2026
 *
 * Connectivity monitor plugin widget.
 */

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include "conn_monitor_widget.h"
#include "conn_monitor_plugin.h"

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
    m_durationMinutes = new QSpinBox(this);

    m_dbPath->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_dbPath->setWordWrap(true);

    m_durationMinutes->setRange(1, 525600);
    m_durationMinutes->setValue(60);
    m_durationMinutes->setSuffix(tr(" min"));
    m_durationMinutes->setEnabled(false);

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
    layout->addLayout(interval);
    layout->addLayout(buttons);
    layout->addStretch();

    connect(m_start, SIGNAL(clicked()), this, SLOT(startClicked()));
    connect(m_stop, SIGNAL(clicked()), this, SLOT(stopClicked()));
    connect(m_stopAfter, SIGNAL(toggled(bool)), this, SLOT(stopAfterToggled(bool)));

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
        m_plugin->startCapture(m_stopAfter->isChecked(), m_durationMinutes->value());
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

void ConnMonitorWidget::refresh()
{
    if (!m_plugin)
    {
        m_status->setText(tr("Status: plugin unloaded"));
        m_start->setEnabled(false);
        m_stop->setEnabled(false);
        m_stopAfter->setEnabled(false);
        m_durationMinutes->setEnabled(false);
        return;
    }

    m_dbPath->setText(tr("Database: %1").arg(m_plugin->dbPath()));
    m_eventCount->setText(tr("Event count: %1").arg(m_plugin->eventCount()));

    const bool capturing = m_plugin->isCapturing();
    m_start->setEnabled(!capturing);
    m_stop->setEnabled(capturing);
    m_stopAfter->setEnabled(!capturing);
    m_durationMinutes->setEnabled(!capturing && m_stopAfter->isChecked());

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
}
