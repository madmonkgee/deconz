/*
 * Copyright (c) 2026
 *
 * Connectivity monitor SQLite storage. Own connection, WAL, batched inserts.
 * Does not open or write zll.db. Does not store ASDU, network keys, or link keys.
 */

#include "conn_monitor_db.h"

#include <QByteArray>
#include <sqlite3.h>
#include <deconz/dbg_trace.h>

static const int kFlushBatchSize = 64;
static const int kMaxPendingEvents = 4096;
static const int kSchemaVersion = 4;

static QString ieeeToHex(quint64 value)
{
    return QStringLiteral("%1").arg(static_cast<qulonglong>(value), 16, 16, QLatin1Char('0'));
}

ConnMonitorDb::ConnMonitorDb()
{
}

ConnMonitorDb::~ConnMonitorDb()
{
    close();
}

bool ConnMonitorDb::exec(const char *sql)
{
    if (!m_db)
    {
        return false;
    }

    char *errmsg = nullptr;
    const int rc = sqlite3_exec(m_db, sql, nullptr, nullptr, &errmsg);
    if (rc != SQLITE_OK)
    {
        m_lastError = QString::fromUtf8(errmsg ? errmsg : "sqlite exec failed");
        DBG_Printf(DBG_ERROR, "conn_monitor: sqlite exec failed: %s (%s)\n",
                   errmsg ? errmsg : "unknown", sql);
        sqlite3_free(errmsg);
        return false;
    }
    return true;
}

bool ConnMonitorDb::initSchema()
{
    static const char *sql =
        "CREATE TABLE IF NOT EXISTS sessions ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  started_utc TEXT NOT NULL,"
        "  started_ms INTEGER NOT NULL,"
        "  duration_hours INTEGER NOT NULL DEFAULT 0,"
        "  duration_minutes INTEGER,"
        "  timer_used INTEGER NOT NULL DEFAULT 0,"
        "  ends_ms INTEGER,"
        "  stopped_ms INTEGER,"
        "  event_count INTEGER NOT NULL DEFAULT 0,"
        "  dropped_events INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS events ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  ts_utc TEXT NOT NULL,"
        "  ts_ms INTEGER NOT NULL,"
        "  session_id INTEGER NOT NULL,"
        "  kind TEXT NOT NULL,"
        "  src_ieee TEXT,"
        "  src_nwk INTEGER,"
        "  src_group INTEGER,"
        "  dst_ieee TEXT,"
        "  dst_nwk INTEGER,"
        "  dst_group INTEGER,"
        "  src_ep INTEGER,"
        "  dst_ep INTEGER,"
        "  profile_id INTEGER,"
        "  cluster_id INTEGER,"
        "  lqi INTEGER,"
        "  rssi INTEGER,"
        "  prev_hop INTEGER,"
        "  status INTEGER,"
        "  is_end_device INTEGER,"
        "  rx_on_when_idle INTEGER,"
        "  is_zombie INTEGER,"
        "  is_mains_powered INTEGER,"
        "  is_battery INTEGER,"
        "  payload_len INTEGER,"
        "  FOREIGN KEY(session_id) REFERENCES sessions(id)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_events_session ON events(session_id);"
        "CREATE INDEX IF NOT EXISTS idx_events_ts ON events(ts_ms);";

    if (!exec(sql))
    {
        return false;
    }

    return migrateSchema();
}

int ConnMonitorDb::schemaVersion()
{
    sqlite3_stmt *stmt = nullptr;
    int version = -1;
    if (sqlite3_prepare_v2(m_db, "PRAGMA user_version", -1, &stmt, nullptr) != SQLITE_OK ||
        sqlite3_step(stmt) != SQLITE_ROW)
    {
        m_lastError = QString::fromUtf8(m_db ? sqlite3_errmsg(m_db) : "schema version unavailable");
        sqlite3_finalize(stmt);
        return -1;
    }

    version = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return version;
}

bool ConnMonitorDb::hasColumn(const char *table, const char *column)
{
    if (!m_db || !table || !column)
    {
        return false;
    }

    sqlite3_stmt *stmt = nullptr;
    const QByteArray sql = QByteArray("PRAGMA table_info(") + table + ")";
    if (sqlite3_prepare_v2(m_db, sql.constData(), -1, &stmt, nullptr) != SQLITE_OK)
    {
        sqlite3_finalize(stmt);
        return false;
    }

    bool found = false;
    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        const char *name = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
        if (name && QLatin1String(name) == QLatin1String(column))
        {
            found = true;
            break;
        }
    }
    sqlite3_finalize(stmt);
    return found;
}

bool ConnMonitorDb::migrateSchema()
{
    const int version = schemaVersion();
    if (version < 0)
    {
        return false;
    }

    if (!hasColumn("sessions", "duration_minutes"))
    {
        if (!exec("ALTER TABLE sessions ADD COLUMN duration_minutes INTEGER;"))
        {
            return false;
        }
    }

    if (!hasColumn("sessions", "timer_used"))
    {
        if (!exec("ALTER TABLE sessions ADD COLUMN timer_used INTEGER NOT NULL DEFAULT 0;"))
        {
            return false;
        }
    }

    // Version 4 stores group addresses apart from network addresses.
    if (!hasColumn("events", "src_group"))
    {
        if (!exec("ALTER TABLE events ADD COLUMN src_group INTEGER;"))
        {
            return false;
        }
    }

    if (!hasColumn("events", "dst_group"))
    {
        if (!exec("ALTER TABLE events ADD COLUMN dst_group INTEGER;"))
        {
            return false;
        }
    }

    // Version 3 counts events which could not be written.
    if (!hasColumn("sessions", "dropped_events"))
    {
        if (!exec("ALTER TABLE sessions ADD COLUMN dropped_events INTEGER NOT NULL DEFAULT 0;"))
        {
            return false;
        }
    }

    if (version < 2)
    {
        // Version 1 sessions were always timed captures stored as hours.
        if (!exec("UPDATE sessions SET duration_minutes = duration_hours * 60,"
                  " timer_used = 1"
                  " WHERE duration_minutes IS NULL AND duration_hours > 0;"))
        {
            return false;
        }
    }

    if (version < kSchemaVersion)
    {
        const QByteArray sql = "PRAGMA user_version = " + QByteArray::number(kSchemaVersion) + ";";
        if (!exec(sql.constData()))
        {
            return false;
        }
    }

    return true;
}

bool ConnMonitorDb::closeInterruptedSessions()
{
    if (!m_db)
    {
        return false;
    }

    // A session without an end was cut off, for example by a crash or power loss.
    // Nothing was recorded after its last event, so that is where the capture ends,
    // not the time at which the database is opened again.
    return exec("UPDATE sessions SET"
                " stopped_ms = COALESCE((SELECT MAX(ts_ms) FROM events WHERE events.session_id = sessions.id), started_ms),"
                " event_count = (SELECT COUNT(*) FROM events WHERE events.session_id = sessions.id)"
                " WHERE stopped_ms IS NULL;");
}

bool ConnMonitorDb::openConnection(const QString &path, int flags)
{
    const QByteArray utf8 = path.toUtf8();
    const int rc = sqlite3_open_v2(utf8.constData(), &m_db, flags, nullptr);
    if (rc != SQLITE_OK)
    {
        m_lastError = QString::fromUtf8(m_db ? sqlite3_errmsg(m_db) : "open failed");
        DBG_Printf(DBG_ERROR, "conn_monitor: can't open database %s: %s\n",
                   qPrintable(path), m_db ? sqlite3_errmsg(m_db) : "open failed");
        if (m_db)
        {
            sqlite3_close(m_db);
            m_db = nullptr;
        }
        return false;
    }

    m_path = path;
    return true;
}

bool ConnMonitorDb::loadEventCount()
{
    sqlite3_stmt *countStmt = nullptr;
    if (sqlite3_prepare_v2(m_db, "SELECT COUNT(*) FROM events", -1, &countStmt, nullptr) != SQLITE_OK ||
        sqlite3_step(countStmt) != SQLITE_ROW)
    {
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        sqlite3_finalize(countStmt);
        DBG_Printf(DBG_ERROR, "conn_monitor: event count failed: %s\n", sqlite3_errmsg(m_db));
        return false;
    }
    m_cachedCount = sqlite3_column_int64(countStmt, 0);
    sqlite3_finalize(countStmt);
    return true;
}

bool ConnMonitorDb::open(const QString &path)
{
    if (m_db)
    {
        return !m_readOnly;
    }

    if (!openConnection(path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE))
    {
        return false;
    }

    m_readOnly = false;

    if (!exec("PRAGMA journal_mode=WAL;") ||
        !exec("PRAGMA synchronous=NORMAL;") ||
        // Writes run on the deCONZ main thread, so waiting for a locked database must stay short.
        !exec("PRAGMA busy_timeout=250;") ||
        !exec("PRAGMA foreign_keys=ON;") ||
        !initSchema() ||
        !closeInterruptedSessions())
    {
        close();
        return false;
    }

    static const char *insertSql =
        "INSERT INTO events ("
        " ts_utc, ts_ms, session_id, kind,"
        " src_ieee, src_nwk, src_group, dst_ieee, dst_nwk, dst_group,"
        " src_ep, dst_ep, profile_id, cluster_id,"
        " lqi, rssi, prev_hop, status,"
        " is_end_device, rx_on_when_idle, is_zombie, is_mains_powered, is_battery,"
        " payload_len"
        ") VALUES ("
        " ?, ?, ?, ?,"
        " ?, ?, ?, ?,"
        " ?, ?,"
        " ?, ?, ?, ?,"
        " ?, ?, ?, ?,"
        " ?, ?, ?, ?, ?,"
        " ?"
        ")";

    if (sqlite3_prepare_v2(m_db, insertSql, -1, &m_insertStmt, nullptr) != SQLITE_OK)
    {
        sqlite3_finalize(m_insertStmt);
        m_insertStmt = nullptr;
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        DBG_Printf(DBG_ERROR, "conn_monitor: prepare insert failed: %s\n", sqlite3_errmsg(m_db));
        close();
        return false;
    }

    if (!loadEventCount())
    {
        close();
        return false;
    }

    m_pending.clear();
    m_sessionId = 0;
    m_sessionStored = 0;
    m_sessionDropped = 0;
    m_lastError.clear();
    return true;
}

bool ConnMonitorDb::openReadOnly(const QString &path)
{
    if (m_db)
    {
        return m_readOnly;
    }

    if (!openConnection(path, SQLITE_OPEN_READONLY))
    {
        return false;
    }

    m_readOnly = true;
    // Viewing runs on the UI thread. Do not wait if a capture writer holds the lock.
    sqlite3_busy_timeout(m_db, 0);

    if (!loadEventCount())
    {
        close();
        return false;
    }

    m_pending.clear();
    m_sessionId = 0;
    m_sessionStored = 0;
    m_sessionDropped = 0;
    m_lastError.clear();
    return true;
}

bool ConnMonitorDb::persistDroppedEvents()
{
    if (!m_db || m_sessionId <= 0)
    {
        return false;
    }

    sqlite3_stmt *stmt = nullptr;
    const char *sql = "UPDATE sessions SET dropped_events = ? WHERE id = ?";
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        sqlite3_finalize(stmt);
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        return false;
    }

    sqlite3_bind_int64(stmt, 1, m_sessionDropped);
    sqlite3_bind_int64(stmt, 2, m_sessionId);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE)
    {
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        DBG_Printf(DBG_ERROR, "conn_monitor: persist dropped events failed: %s\n", sqlite3_errmsg(m_db));
        return false;
    }

    return true;
}

void ConnMonitorDb::close()
{
    if (m_db && !flush())
    {
        DBG_Printf(DBG_ERROR, "conn_monitor: %d events not written on close\n", static_cast<int>(m_pending.size()));
    }

    // A failed session stop leaves the row open. Keep the dropped count before the connection closes.
    if (m_db && m_sessionId > 0)
    {
        persistDroppedEvents();
    }

    if (m_insertStmt)
    {
        sqlite3_finalize(m_insertStmt);
        m_insertStmt = nullptr;
    }

    if (m_db)
    {
        // A read-only view must not rewrite the capture file. The write connection checkpoints on close.
        if (!m_readOnly)
        {
            // Move everything into the main database file, so that file alone is a complete capture.
            const int checkpointRc = sqlite3_wal_checkpoint_v2(m_db, nullptr, SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
            if (checkpointRc != SQLITE_OK)
            {
                m_lastError = QString::fromUtf8(sqlite3_errstr(checkpointRc));
                DBG_Printf(DBG_INFO, "conn_monitor: WAL checkpoint on close incomplete: %s\n", sqlite3_errstr(checkpointRc));
            }
        }
        sqlite3_close_v2(m_db);
        m_db = nullptr;
    }

    m_readOnly = false;
    m_pending.clear();
    m_sessionId = 0;
    m_sessionStored = 0;
    m_sessionDropped = 0;
}

qint64 ConnMonitorDb::startSession(bool timerUsed, int durationMinutes, qint64 startedMs, qint64 endsMs, const QString &startedUtc)
{
    if (!m_db)
    {
        return 0;
    }

    flush();

    sqlite3_stmt *stmt = nullptr;
    const char *sql =
        "INSERT INTO sessions (started_utc, started_ms, duration_hours, duration_minutes,"
        " timer_used, ends_ms, event_count)"
        " VALUES (?, ?, ?, ?, ?, ?, 0)";

    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        sqlite3_finalize(stmt);
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        DBG_Printf(DBG_ERROR, "conn_monitor: prepare start session failed: %s\n", sqlite3_errmsg(m_db));
        return 0;
    }

    const QByteArray utc = startedUtc.toUtf8();
    sqlite3_bind_text(stmt, 1, utc.constData(), utc.size(), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, startedMs);
    sqlite3_bind_int(stmt, 3, timerUsed ? (durationMinutes / 60) : 0);
    if (timerUsed && durationMinutes > 0)
    {
        sqlite3_bind_int(stmt, 4, durationMinutes);
    }
    else
    {
        sqlite3_bind_null(stmt, 4);
    }
    sqlite3_bind_int(stmt, 5, timerUsed ? 1 : 0);
    bindOptionalInt(stmt, 6, timerUsed, endsMs);

    const int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE)
    {
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        DBG_Printf(DBG_ERROR, "conn_monitor: start session failed: %s\n", sqlite3_errmsg(m_db));
        sqlite3_finalize(stmt);
        return 0;
    }
    sqlite3_finalize(stmt);

    m_sessionId = sqlite3_last_insert_rowid(m_db);
    m_sessionStored = 0;
    m_sessionDropped = 0;
    return m_sessionId;
}

bool ConnMonitorDb::stopSession(qint64 sessionId, qint64 stoppedMs)
{
    if (!m_db || sessionId <= 0)
    {
        return false;
    }

    if (!flush() && !m_pending.isEmpty())
    {
        // The session ends here. Count what can't be stored instead of writing it after the end.
        DBG_Printf(DBG_ERROR, "conn_monitor: %d events not written at session end\n", static_cast<int>(m_pending.size()));
        m_sessionDropped += m_pending.size();
        m_pending.clear();
    }

    // Only events which reached the database are counted.
    sqlite3_stmt *stmt = nullptr;
    const char *sql = "UPDATE sessions SET stopped_ms = ?, event_count = ?, dropped_events = ? WHERE id = ?";
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        sqlite3_finalize(stmt);
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        DBG_Printf(DBG_ERROR, "conn_monitor: prepare stop session failed: %s\n", sqlite3_errmsg(m_db));
        persistDroppedEvents();
        return false;
    }

    sqlite3_bind_int64(stmt, 1, stoppedMs);
    sqlite3_bind_int64(stmt, 2, m_sessionStored);
    sqlite3_bind_int64(stmt, 3, m_sessionDropped);
    sqlite3_bind_int64(stmt, 4, sessionId);

    const int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE)
    {
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        DBG_Printf(DBG_ERROR, "conn_monitor: stop session failed: %s\n", sqlite3_errmsg(m_db));
        sqlite3_finalize(stmt);
        persistDroppedEvents();
        return false;
    }
    sqlite3_finalize(stmt);

    m_sessionId = 0;
    return true;
}

bool ConnMonitorDb::enqueue(const ConnMonitorEvent &event)
{
    if (!m_db)
    {
        return false;
    }

    if (m_pending.size() >= kMaxPendingEvents)
    {
        // The queue only fills up while flushing fails. Retrying is left to the caller's timer,
        // a flush per incoming event would block the main thread on a locked database.
        m_sessionDropped++;
        m_lastError = QStringLiteral("event queue is full");
        return false;
    }

    m_pending.push_back(event);
    return true;
}

void ConnMonitorDb::bindOptionalInt(sqlite3_stmt *stmt, int index, bool present, qint64 value)
{
    if (present)
    {
        sqlite3_bind_int64(stmt, index, value);
    }
    else
    {
        sqlite3_bind_null(stmt, index);
    }
}

void ConnMonitorDb::bindOptionalText(sqlite3_stmt *stmt, int index, bool present, const QString &value)
{
    if (present)
    {
        const QByteArray utf8 = value.toUtf8();
        sqlite3_bind_text(stmt, index, utf8.constData(), utf8.size(), SQLITE_TRANSIENT);
    }
    else
    {
        sqlite3_bind_null(stmt, index);
    }
}

bool ConnMonitorDb::insertEvent(const ConnMonitorEvent &event)
{
    if (!m_insertStmt)
    {
        return false;
    }

    sqlite3_reset(m_insertStmt);
    sqlite3_clear_bindings(m_insertStmt);

    const QByteArray ts = event.tsUtc.toUtf8();
    const QByteArray kind = event.kind.toUtf8();

    sqlite3_bind_text(m_insertStmt, 1, ts.constData(), ts.size(), SQLITE_TRANSIENT);
    sqlite3_bind_int64(m_insertStmt, 2, event.tsMs);
    sqlite3_bind_int64(m_insertStmt, 3, event.sessionId);
    sqlite3_bind_text(m_insertStmt, 4, kind.constData(), kind.size(), SQLITE_TRANSIENT);

    bindOptionalText(m_insertStmt, 5, event.hasSrcIeee, ieeeToHex(event.srcIeee));
    bindOptionalInt(m_insertStmt, 6, event.hasSrcNwk, event.srcNwk);
    bindOptionalInt(m_insertStmt, 7, event.hasSrcGroup, event.srcGroup);
    bindOptionalText(m_insertStmt, 8, event.hasDstIeee, ieeeToHex(event.dstIeee));
    bindOptionalInt(m_insertStmt, 9, event.hasDstNwk, event.dstNwk);
    bindOptionalInt(m_insertStmt, 10, event.hasDstGroup, event.dstGroup);
    bindOptionalInt(m_insertStmt, 11, event.hasSrcEp, event.srcEp);
    bindOptionalInt(m_insertStmt, 12, event.hasDstEp, event.dstEp);
    bindOptionalInt(m_insertStmt, 13, event.hasProfile, event.profileId);
    bindOptionalInt(m_insertStmt, 14, event.hasCluster, event.clusterId);
    bindOptionalInt(m_insertStmt, 15, event.hasLqi, event.lqi);
    bindOptionalInt(m_insertStmt, 16, event.hasRssi, event.rssi);
    bindOptionalInt(m_insertStmt, 17, event.hasPrevHop, event.prevHop);
    bindOptionalInt(m_insertStmt, 18, event.hasStatus, event.status);
    bindOptionalInt(m_insertStmt, 19, event.hasEndDevice, event.isEndDevice ? 1 : 0);
    bindOptionalInt(m_insertStmt, 20, event.hasRxOnWhenIdle, event.rxOnWhenIdle ? 1 : 0);
    bindOptionalInt(m_insertStmt, 21, event.hasZombie, event.isZombie ? 1 : 0);
    bindOptionalInt(m_insertStmt, 22, event.hasMainsPowered, event.isMainsPowered ? 1 : 0);
    bindOptionalInt(m_insertStmt, 23, event.hasBattery, event.isBattery ? 1 : 0);
    bindOptionalInt(m_insertStmt, 24, event.hasPayloadLen, event.payloadLen);

    const int rc = sqlite3_step(m_insertStmt);
    if (rc != SQLITE_DONE)
    {
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        DBG_Printf(DBG_ERROR, "conn_monitor: insert event failed: %s\n", sqlite3_errmsg(m_db));
    }

    // Don't leave the statement active until the next insert.
    sqlite3_reset(m_insertStmt);
    return rc == SQLITE_DONE;
}

bool ConnMonitorDb::flush()
{
    if (!m_db || m_pending.isEmpty())
    {
        return m_db != nullptr;
    }

    if (!exec("BEGIN IMMEDIATE;"))
    {
        return false;
    }

    for (int i = 0; i < m_pending.size(); i++)
    {
        if (!insertEvent(m_pending.at(i)))
        {
            exec("ROLLBACK;");
            return false;
        }
    }

    if (!exec("COMMIT;"))
    {
        exec("ROLLBACK;");
        return false;
    }

    m_cachedCount += m_pending.size();
    m_sessionStored += m_pending.size();
    m_pending.clear();
    m_lastError.clear();
    return true;
}

qint64 ConnMonitorDb::eventCount() const
{
    return m_cachedCount + m_pending.size();
}

bool ConnMonitorDb::needsFlush() const
{
    return m_pending.size() >= kFlushBatchSize;
}

static bool columnPresent(sqlite3_stmt *stmt, int index)
{
    return sqlite3_column_type(stmt, index) != SQLITE_NULL;
}

static bool parseIeee(sqlite3_stmt *stmt, int index, quint64 &value)
{
    if (!columnPresent(stmt, index))
    {
        return false;
    }

    const char *text = reinterpret_cast<const char *>(sqlite3_column_text(stmt, index));
    if (!text)
    {
        return false;
    }

    bool ok = false;
    value = QString::fromUtf8(text).toULongLong(&ok, 16);
    return ok;
}

static void readOptionalInt(sqlite3_stmt *stmt, int index, bool &present, qint64 &value)
{
    present = columnPresent(stmt, index);
    value = present ? sqlite3_column_int64(stmt, index) : 0;
}

bool ConnMonitorDb::readRecentEvents(QVector<ConnMonitorEvent> &events, int limit, bool batteryOnly)
{
    events.clear();
    if (!m_db || limit <= 0)
    {
        return m_db != nullptr;
    }

    const char *sql = batteryOnly
        ? "SELECT ts_utc, ts_ms, session_id, kind,"
          " src_ieee, src_nwk, src_group, dst_ieee, dst_nwk, dst_group,"
          " src_ep, dst_ep, profile_id, cluster_id,"
          " lqi, rssi, prev_hop, status,"
          " is_end_device, rx_on_when_idle, is_zombie, is_mains_powered, is_battery,"
          " payload_len, id"
          " FROM events WHERE is_battery = 1"
          " ORDER BY id DESC LIMIT ?"
        : "SELECT ts_utc, ts_ms, session_id, kind,"
          " src_ieee, src_nwk, src_group, dst_ieee, dst_nwk, dst_group,"
          " src_ep, dst_ep, profile_id, cluster_id,"
          " lqi, rssi, prev_hop, status,"
          " is_end_device, rx_on_when_idle, is_zombie, is_mains_powered, is_battery,"
          " payload_len, id"
          " FROM events"
          " ORDER BY id DESC LIMIT ?";

    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(m_db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    {
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        sqlite3_finalize(stmt);
        return false;
    }

    sqlite3_bind_int(stmt, 1, limit);

    int stepRc = SQLITE_OK;
    while ((stepRc = sqlite3_step(stmt)) == SQLITE_ROW)
    {
        ConnMonitorEvent event;
        const char *ts = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
        const char *kind = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 3));
        event.tsUtc = ts ? QString::fromUtf8(ts) : QString();
        event.tsMs = sqlite3_column_int64(stmt, 1);
        event.sessionId = sqlite3_column_int64(stmt, 2);
        event.kind = kind ? QString::fromUtf8(kind) : QString();

        event.hasSrcIeee = parseIeee(stmt, 4, event.srcIeee);
        qint64 number = 0;
        readOptionalInt(stmt, 5, event.hasSrcNwk, number);
        event.srcNwk = static_cast<quint16>(number);
        readOptionalInt(stmt, 6, event.hasSrcGroup, number);
        event.srcGroup = static_cast<quint16>(number);
        event.hasDstIeee = parseIeee(stmt, 7, event.dstIeee);
        readOptionalInt(stmt, 8, event.hasDstNwk, number);
        event.dstNwk = static_cast<quint16>(number);
        readOptionalInt(stmt, 9, event.hasDstGroup, number);
        event.dstGroup = static_cast<quint16>(number);
        readOptionalInt(stmt, 10, event.hasSrcEp, number);
        event.srcEp = static_cast<quint8>(number);
        readOptionalInt(stmt, 11, event.hasDstEp, number);
        event.dstEp = static_cast<quint8>(number);
        readOptionalInt(stmt, 12, event.hasProfile, number);
        event.profileId = static_cast<quint16>(number);
        readOptionalInt(stmt, 13, event.hasCluster, number);
        event.clusterId = static_cast<quint16>(number);
        readOptionalInt(stmt, 14, event.hasLqi, number);
        event.lqi = static_cast<quint8>(number);
        readOptionalInt(stmt, 15, event.hasRssi, number);
        event.rssi = static_cast<qint8>(number);
        readOptionalInt(stmt, 16, event.hasPrevHop, number);
        event.prevHop = static_cast<quint16>(number);
        readOptionalInt(stmt, 17, event.hasStatus, number);
        event.status = static_cast<quint8>(number);
        readOptionalInt(stmt, 18, event.hasEndDevice, number);
        event.isEndDevice = number != 0;
        readOptionalInt(stmt, 19, event.hasRxOnWhenIdle, number);
        event.rxOnWhenIdle = number != 0;
        readOptionalInt(stmt, 20, event.hasZombie, number);
        event.isZombie = number != 0;
        readOptionalInt(stmt, 21, event.hasMainsPowered, number);
        event.isMainsPowered = number != 0;
        readOptionalInt(stmt, 22, event.hasBattery, number);
        event.isBattery = number != 0;
        readOptionalInt(stmt, 23, event.hasPayloadLen, number);
        event.payloadLen = static_cast<int>(number);
        event.id = sqlite3_column_int64(stmt, 24);
        events.push_back(event);
    }

    sqlite3_finalize(stmt);
    if (stepRc != SQLITE_DONE)
    {
        events.clear();
        m_lastError = QString::fromUtf8(sqlite3_errmsg(m_db));
        return false;
    }
    return true;
}
