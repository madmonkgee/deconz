#ifndef CONN_MONITOR_NAMES_H
#define CONN_MONITOR_NAMES_H

#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <stdint.h>

struct sqlite3;

//! Read-only speaking names from zll.db, keyed by IEEE address.
class ConnMonitorNames
{
public:
    ConnMonitorNames();
    ~ConnMonitorNames();

    bool open(const QString &path);
    void close();
    bool isOpen() const { return m_db != nullptr; }
    void refresh();
    //! Reloads names only when the cache is older than \p maxAgeMs. A locked zll.db keeps the previous cache.
    void refreshIfDue(qint64 nowMs, int maxAgeMs);
    int generation() const { return m_generation; }
    //! Node name, sensor name, model id, or the colon MAC. Empty only when \p ieee is unused.
    QString nameForIeee(quint64 ieee, bool hasEndpoint, quint8 endpoint) const;
    static QString colonMac(quint64 ieee);

private:
    struct DeviceNames
    {
        QMap<int, QString> nodeByEndpoint;
        QStringList nodeNames;
        QStringList nodeModels;
        QStringList sensorNames;
        QStringList sensorModels;
    };

    static QString ieeeKey(const QString &macOrUniqueId);
    static void appendUnique(QStringList &list, const QString &value);
    static QString joined(const QStringList &list);

    sqlite3 *m_db = nullptr;
    QString m_path;
    QHash<QString, DeviceNames> m_devices;
    qint64 m_refreshedMs = 0;
    qint64 m_attemptedMs = 0;
    int m_generation = 0;
};

#endif // CONN_MONITOR_NAMES_H
