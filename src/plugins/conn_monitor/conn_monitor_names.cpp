/*
 * Copyright (c) 2026
 *
 * Read-only device names for the connectivity monitor. Opens zll.db for SELECT only.
 */

#include "conn_monitor_names.h"

#include <QByteArray>
#include <QDateTime>
#include <sqlite3.h>
#include <deconz/dbg_trace.h>

ConnMonitorNames::ConnMonitorNames()
{
}

ConnMonitorNames::~ConnMonitorNames()
{
    close();
}

QString ConnMonitorNames::colonMac(quint64 ieee)
{
    const QString hex = QStringLiteral("%1").arg(static_cast<qulonglong>(ieee), 16, 16, QLatin1Char('0'));
    QString mac;
    mac.reserve(23);
    for (int i = 0; i < 16; i += 2)
    {
        if (i > 0)
        {
            mac += QLatin1Char(':');
        }
        mac += hex.mid(i, 2);
    }
    return mac;
}

QString ConnMonitorNames::ieeeKey(const QString &macOrUniqueId)
{
    if (macOrUniqueId.size() < 23)
    {
        return QString();
    }

    const QString key = macOrUniqueId.left(23).toLower();
    for (int i = 0; i < 23; i++)
    {
        const QChar ch = key.at(i);
        if ((i % 3) == 2)
        {
            if (ch != QLatin1Char(':'))
            {
                return QString();
            }
        }
        else if (!((ch >= QLatin1Char('0') && ch <= QLatin1Char('9')) ||
                   (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'))))
        {
            return QString();
        }
    }
    return key;
}

void ConnMonitorNames::appendUnique(QStringList &list, const QString &value)
{
    const QString trimmed = value.trimmed();
    if (trimmed.isEmpty() || list.contains(trimmed))
    {
        return;
    }
    list.append(trimmed);
}

QString ConnMonitorNames::joined(const QStringList &list)
{
    return list.join(QLatin1String(" / "));
}

bool ConnMonitorNames::open(const QString &path)
{
    if (m_db && m_path == path)
    {
        return true;
    }

    close();

    const QByteArray utf8 = path.toUtf8();
    const int rc = sqlite3_open_v2(utf8.constData(), &m_db, SQLITE_OPEN_READONLY, nullptr);
    if (rc != SQLITE_OK)
    {
        DBG_Printf(DBG_INFO, "conn_monitor: can't open zll.db read-only: %s\n",
                   m_db ? sqlite3_errmsg(m_db) : "open failed");
        if (m_db)
        {
            sqlite3_close(m_db);
            m_db = nullptr;
        }
        return false;
    }

    m_path = path;
    // zll.db uses a rollback journal. Do not wait on the UI thread if the REST plugin holds the lock.
    sqlite3_busy_timeout(m_db, 0);
    refresh();
    return true;
}

void ConnMonitorNames::close()
{
    if (m_db)
    {
        sqlite3_close(m_db);
        m_db = nullptr;
    }
    m_path.clear();
    m_devices.clear();
    m_refreshedMs = 0;
    m_attemptedMs = 0;
}

void ConnMonitorNames::refreshIfDue(qint64 nowMs, int maxAgeMs)
{
    if (!m_db)
    {
        return;
    }

    if (m_attemptedMs > 0 && maxAgeMs > 0 && (nowMs - m_attemptedMs) < maxAgeMs)
    {
        return;
    }

    refresh();
}

void ConnMonitorNames::refresh()
{
    if (!m_db)
    {
        return;
    }

    m_attemptedMs = QDateTime::currentMSecsSinceEpoch();

    QHash<QString, DeviceNames> devices;

    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "SELECT mac, name, modelid FROM nodes", -1, &stmt, nullptr) != SQLITE_OK)
    {
        DBG_Printf(DBG_INFO, "conn_monitor: can't read node names: %s\n", sqlite3_errmsg(m_db));
        sqlite3_finalize(stmt);
        return;
    }

    int stepRc = SQLITE_OK;
    while ((stepRc = sqlite3_step(stmt)) == SQLITE_ROW)
    {
        const char *macText = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
        if (!macText)
        {
            continue;
        }

        const QString mac = QString::fromUtf8(macText);
        const QString key = ieeeKey(mac);
        if (key.isEmpty())
        {
            continue;
        }

        DeviceNames &dev = devices[key];
        const char *nameText = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
        const char *modelText = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 2));
        const QString name = nameText ? QString::fromUtf8(nameText) : QString();
        appendUnique(dev.nodeNames, name);
        appendUnique(dev.nodeModels, modelText ? QString::fromUtf8(modelText) : QString());

        int endpoint = -1;
        if (mac.size() > 24 && mac.at(23) == QLatin1Char('-'))
        {
            bool ok = false;
            endpoint = mac.mid(24).toInt(&ok, 16);
            if (!ok)
            {
                endpoint = -1;
            }
        }
        if (endpoint >= 0 && !name.trimmed().isEmpty() && !dev.nodeByEndpoint.contains(endpoint))
        {
            dev.nodeByEndpoint.insert(endpoint, name.trimmed());
        }
    }
    sqlite3_finalize(stmt);
    if (stepRc != SQLITE_DONE)
    {
        return;
    }

    stmt = nullptr;
    if (sqlite3_prepare_v2(m_db,
                           "SELECT uniqueid, name, modelid FROM sensors"
                           " WHERE deletedState IS NULL OR deletedState = 'normal'",
                           -1, &stmt, nullptr) != SQLITE_OK)
    {
        DBG_Printf(DBG_INFO, "conn_monitor: can't read sensor names: %s\n", sqlite3_errmsg(m_db));
        sqlite3_finalize(stmt);
        return;
    }

    stepRc = SQLITE_OK;
    while ((stepRc = sqlite3_step(stmt)) == SQLITE_ROW)
    {
        const char *idText = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
        if (!idText)
        {
            continue;
        }

        const QString key = ieeeKey(QString::fromUtf8(idText));
        if (key.isEmpty())
        {
            continue;
        }

        DeviceNames &dev = devices[key];
        const char *nameText = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
        const char *modelText = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 2));
        appendUnique(dev.sensorNames, nameText ? QString::fromUtf8(nameText) : QString());
        appendUnique(dev.sensorModels, modelText ? QString::fromUtf8(modelText) : QString());
    }
    sqlite3_finalize(stmt);
    if (stepRc != SQLITE_DONE)
    {
        return;
    }

    m_devices.swap(devices);
    m_refreshedMs = QDateTime::currentMSecsSinceEpoch();
    m_generation++;
}

QString ConnMonitorNames::nameForIeee(quint64 ieee, bool hasEndpoint, quint8 endpoint) const
{
    const QString mac = colonMac(ieee);
    const DeviceNames dev = m_devices.value(mac);

    if (hasEndpoint && dev.nodeByEndpoint.contains(endpoint))
    {
        return dev.nodeByEndpoint.value(endpoint);
    }

    // Prefer the node name when one exists. The coordinator sensor can be named Daylight.
    if (!dev.nodeNames.isEmpty())
    {
        return joined(dev.nodeNames);
    }

    if (!dev.sensorNames.isEmpty())
    {
        return joined(dev.sensorNames);
    }

    if (!dev.nodeModels.isEmpty())
    {
        return joined(dev.nodeModels);
    }

    if (!dev.sensorModels.isEmpty())
    {
        return joined(dev.sensorModels);
    }

    return mac;
}
