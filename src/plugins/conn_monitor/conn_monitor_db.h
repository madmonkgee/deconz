#ifndef CONN_MONITOR_DB_H
#define CONN_MONITOR_DB_H

#include <QString>
#include <QVector>
#include <stdint.h>

struct sqlite3;
struct sqlite3_stmt;

struct ConnMonitorEvent
{
    QString tsUtc;
    qint64 id = 0;
    qint64 tsMs = 0;
    qint64 sessionId = 0;
    QString kind;
    bool hasSrcIeee = false;
    quint64 srcIeee = 0;
    bool hasSrcNwk = false;
    quint16 srcNwk = 0;
    bool hasSrcGroup = false;
    quint16 srcGroup = 0;
    bool hasDstIeee = false;
    quint64 dstIeee = 0;
    bool hasDstNwk = false;
    quint16 dstNwk = 0;
    bool hasDstGroup = false;
    quint16 dstGroup = 0;
    bool hasSrcEp = false;
    quint8 srcEp = 0;
    bool hasDstEp = false;
    quint8 dstEp = 0;
    bool hasProfile = false;
    quint16 profileId = 0;
    bool hasCluster = false;
    quint16 clusterId = 0;
    bool hasLqi = false;
    quint8 lqi = 0;
    bool hasRssi = false;
    qint8 rssi = 0;
    bool hasPrevHop = false;
    quint16 prevHop = 0;
    bool hasStatus = false;
    quint8 status = 0;
    bool hasEndDevice = false;
    bool isEndDevice = false;
    bool hasRxOnWhenIdle = false;
    bool rxOnWhenIdle = false;
    bool hasZombie = false;
    bool isZombie = false;
    bool hasMainsPowered = false;
    bool isMainsPowered = false;
    bool hasBattery = false;
    bool isBattery = false;
    bool hasPayloadLen = false;
    int payloadLen = 0;
};

class ConnMonitorDb
{
public:
    ConnMonitorDb();
    ~ConnMonitorDb();

    bool open(const QString &path);
    //! Opens an existing capture database for reading only. Does not create, migrate, or repair it.
    bool openReadOnly(const QString &path);
    void close();
    bool isOpen() const { return m_db != nullptr; }
    bool isReadOnly() const { return m_db != nullptr && m_readOnly; }
    QString path() const { return m_path; }

    qint64 startSession(bool timerUsed, int durationMinutes, qint64 startedMs, qint64 endsMs, const QString &startedUtc);
    //! Writes the pending events and the end of the session. Events which can't be written are counted as dropped.
    bool stopSession(qint64 sessionId, qint64 stoppedMs);
    bool enqueue(const ConnMonitorEvent &event);
    bool flush();
    bool needsFlush() const;
    qint64 eventCount() const;
    const QVector<ConnMonitorEvent> &pendingEvents() const { return m_pending; }
    //! Newest stored events first. When \p batteryOnly is set, only rows with is_battery = 1.
    bool readRecentEvents(QVector<ConnMonitorEvent> &events, int limit, bool batteryOnly);
    //! Events of the current session which are stored or wait to be stored.
    qint64 sessionEventCount() const { return m_sessionStored + m_pending.size(); }
    //! Events of the current session which were lost, because the database could not be written.
    qint64 sessionDroppedCount() const { return m_sessionDropped; }
    QString lastError() const { return m_lastError; }

private:
    bool exec(const char *sql);
    bool initSchema();
    bool migrateSchema();
    bool closeInterruptedSessions();
    int schemaVersion();
    bool hasColumn(const char *table, const char *column);
    bool persistDroppedEvents();
    bool insertEvent(const ConnMonitorEvent &event);
    void bindOptionalInt(sqlite3_stmt *stmt, int index, bool present, qint64 value);
    void bindOptionalText(sqlite3_stmt *stmt, int index, bool present, const QString &value);

    bool openConnection(const QString &path, int flags);
    bool loadEventCount();

    sqlite3 *m_db = nullptr;
    sqlite3_stmt *m_insertStmt = nullptr;
    QString m_path;
    bool m_readOnly = false;
    QVector<ConnMonitorEvent> m_pending;
    qint64 m_sessionId = 0;
    qint64 m_sessionStored = 0;
    qint64 m_sessionDropped = 0;
    qint64 m_cachedCount = 0;
    QString m_lastError;
};

#endif // CONN_MONITOR_DB_H
