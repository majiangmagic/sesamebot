#include "sesame/storage/SqliteStore.h"

#include <algorithm>
#include <filesystem>

#include <sqlite3.h>

namespace sesame
{
    namespace
    {
        // 建表语句：对话记录与会话状态
        const char* SCHEMA_SQL =
            "CREATE TABLE IF NOT EXISTS turns ("
            "    id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "    session_id TEXT NOT NULL,"
            "    speaker TEXT NOT NULL,"
            "    text TEXT NOT NULL,"
            "    created_at INTEGER NOT NULL"
            ");"
            "CREATE INDEX IF NOT EXISTS idx_turns_session ON turns(session_id, id DESC);"
            "CREATE TABLE IF NOT EXISTS session_state ("
            "    session_id TEXT PRIMARY KEY,"
            "    last_reply TEXT NOT NULL DEFAULT '',"
            "    last_reply_at INTEGER NOT NULL DEFAULT 0"
            ");";
    }

    SqliteStore::SqliteStore(std::shared_ptr<ILogger> logger)
        : m_connection(nullptr), m_logger(std::move(logger))
    {
    }

    SqliteStore::~SqliteStore()
    {
        Close();
    }

    void SqliteStore::SetError(const std::string& message)
    {
        m_lastError = message;
        if (m_logger)
        {
            m_logger->Write(LogLevel::Error, "store", message);
        }
    }

    const std::string& SqliteStore::GetLastError() const
    {
        return m_lastError;
    }

    bool SqliteStore::Open(const std::string& path)
    {
        std::lock_guard<std::mutex> guard(m_mutex);

        if (m_connection != nullptr)
        {
            return true;
        }

        // 数据库所在目录可能不存在，先创建
        std::error_code code;
        const auto filePath = std::filesystem::u8path(path);
        if (filePath.has_parent_path())
        {
            std::filesystem::create_directories(filePath.parent_path(), code);
        }

        const int result = sqlite3_open_v2(path.c_str(),
                                           &m_connection,
                                           SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                                               SQLITE_OPEN_FULLMUTEX,
                                           nullptr);
        if (result != SQLITE_OK)
        {
            SetError("cannot open database: " + path + " (" +
                     std::string(m_connection ? sqlite3_errmsg(m_connection) : "unknown") + ")");
            if (m_connection != nullptr)
            {
                sqlite3_close(m_connection);
                m_connection = nullptr;
            }
            return false;
        }

        // 打开 WAL，提高并发读性能并降低写阻塞
        sqlite3_exec(m_connection, "PRAGMA journal_mode=WAL;", nullptr, nullptr, nullptr);
        sqlite3_exec(m_connection, "PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);

        if (!EnsureSchema())
        {
            sqlite3_close(m_connection);
            m_connection = nullptr;
            return false;
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "store",
                            "database ready at " + path + " (sqlite " +
                                std::string(sqlite3_libversion()) + ")");
        }
        return true;
    }

    bool SqliteStore::EnsureSchema()
    {
        char* errorText = nullptr;
        const int result = sqlite3_exec(m_connection, SCHEMA_SQL, nullptr, nullptr, &errorText);

        // 老库补列：message_id 用于让模型能引用具体某条消息。
        // 列已存在时 sqlite 会返回错误，这里刻意忽略。
        sqlite3_exec(m_connection,
                     "ALTER TABLE turns ADD COLUMN message_id INTEGER NOT NULL DEFAULT 0;",
                     nullptr, nullptr, nullptr);
        if (result != SQLITE_OK)
        {
            const std::string message = errorText != nullptr ? errorText : "unknown error";
            if (errorText != nullptr)
            {
                sqlite3_free(errorText);
            }
            SetError("schema creation failed: " + message);
            return false;
        }
        return true;
    }

    void SqliteStore::Close()
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (m_connection == nullptr)
        {
            return;
        }
        sqlite3_close(m_connection);
        m_connection = nullptr;
    }

    bool SqliteStore::IsOpen() const
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        return m_connection != nullptr;
    }

    bool SqliteStore::SaveTurn(const StoredTurn& turn)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (m_connection == nullptr)
        {
            return false;
        }

        const char* sql =
            "INSERT INTO turns (session_id, speaker, text, created_at, message_id) "
            "VALUES (?, ?, ?, ?, ?);";
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(m_connection, sql, -1, &statement, nullptr) != SQLITE_OK)
        {
            SetError("prepare SaveTurn failed: " + std::string(sqlite3_errmsg(m_connection)));
            return false;
        }

        sqlite3_bind_text(statement, 1, turn.sessionId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, turn.speaker.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 3, turn.text.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(statement, 4, turn.createdAt);
        sqlite3_bind_int64(statement, 5, turn.messageId);

        const int result = sqlite3_step(statement);
        sqlite3_finalize(statement);

        if (result != SQLITE_DONE)
        {
            SetError("SaveTurn failed: " + std::string(sqlite3_errmsg(m_connection)));
            return false;
        }
        return true;
    }

    std::vector<StoredTurn> SqliteStore::LoadRecentTurns(const std::string& sessionId,
                                                        std::size_t limit)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        std::vector<StoredTurn> turns;

        if (m_connection == nullptr || limit == 0)
        {
            return turns;
        }

        const char* sql =
            "SELECT session_id, speaker, text, created_at, message_id FROM turns "
            "WHERE session_id = ? ORDER BY id DESC LIMIT ?;";
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(m_connection, sql, -1, &statement, nullptr) != SQLITE_OK)
        {
            SetError("prepare LoadRecentTurns failed: " +
                     std::string(sqlite3_errmsg(m_connection)));
            return turns;
        }

        sqlite3_bind_text(statement, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(statement, 2, static_cast<int>(limit));

        while (sqlite3_step(statement) == SQLITE_ROW)
        {
            StoredTurn turn;
            const unsigned char* sessionValue = sqlite3_column_text(statement, 0);
            const unsigned char* speakerValue = sqlite3_column_text(statement, 1);
            const unsigned char* textValue = sqlite3_column_text(statement, 2);

            turn.sessionId = sessionValue != nullptr
                                 ? reinterpret_cast<const char*>(sessionValue)
                                 : std::string();
            turn.speaker = speakerValue != nullptr
                               ? reinterpret_cast<const char*>(speakerValue)
                               : std::string();
            turn.text = textValue != nullptr ? reinterpret_cast<const char*>(textValue)
                                             : std::string();
            turn.createdAt = sqlite3_column_int64(statement, 3);
            turn.messageId = sqlite3_column_int64(statement, 4);
            turns.push_back(std::move(turn));
        }

        sqlite3_finalize(statement);

        // 查询按 id 降序取最近记录，返回前反转成时间升序
        std::reverse(turns.begin(), turns.end());
        return turns;
    }

    std::vector<StoredSessionSummary> SqliteStore::ListSessions(std::size_t limit)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        std::vector<StoredSessionSummary> sessions;

        if (m_connection == nullptr || limit == 0)
        {
            return sessions;
        }

        // 每个会话取轮数、最后时间与最后一条正文，供 WebUI 列表展示
        const char* sql =
            "SELECT t.session_id, "
            "       (SELECT COUNT(*) FROM turns c WHERE c.session_id = t.session_id), "
            "       MAX(t.created_at), "
            "       (SELECT c2.text FROM turns c2 WHERE c2.session_id = t.session_id "
            "        ORDER BY c2.id DESC LIMIT 1) "
            "FROM turns t GROUP BY t.session_id ORDER BY MAX(t.created_at) DESC LIMIT ?;";

        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(m_connection, sql, -1, &statement, nullptr) != SQLITE_OK)
        {
            SetError("prepare ListSessions failed: " +
                     std::string(sqlite3_errmsg(m_connection)));
            return sessions;
        }

        sqlite3_bind_int(statement, 1, static_cast<int>(limit));

        while (sqlite3_step(statement) == SQLITE_ROW)
        {
            StoredSessionSummary summary;
            const unsigned char* sessionValue = sqlite3_column_text(statement, 0);
            const unsigned char* lastTextValue = sqlite3_column_text(statement, 3);

            summary.sessionId = sessionValue != nullptr
                                    ? reinterpret_cast<const char*>(sessionValue)
                                    : std::string();
            summary.turnCount = static_cast<std::size_t>(sqlite3_column_int64(statement, 1));
            summary.lastAt = sqlite3_column_int64(statement, 2);
            summary.lastText = lastTextValue != nullptr
                                   ? reinterpret_cast<const char*>(lastTextValue)
                                   : std::string();

            if (!summary.sessionId.empty())
            {
                sessions.push_back(std::move(summary));
            }
        }

        sqlite3_finalize(statement);
        return sessions;
    }

    bool SqliteStore::SaveSessionState(const StoredSessionState& state)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (m_connection == nullptr)
        {
            return false;
        }

        const char* sql =
            "INSERT INTO session_state (session_id, last_reply, last_reply_at) "
            "VALUES (?, ?, ?) "
            "ON CONFLICT(session_id) DO UPDATE SET "
            "last_reply = excluded.last_reply, last_reply_at = excluded.last_reply_at;";
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(m_connection, sql, -1, &statement, nullptr) != SQLITE_OK)
        {
            SetError("prepare SaveSessionState failed: " +
                     std::string(sqlite3_errmsg(m_connection)));
            return false;
        }

        sqlite3_bind_text(statement, 1, state.sessionId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, state.lastReply.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(statement, 3, state.lastReplyAt);

        const int result = sqlite3_step(statement);
        sqlite3_finalize(statement);

        if (result != SQLITE_DONE)
        {
            SetError("SaveSessionState failed: " + std::string(sqlite3_errmsg(m_connection)));
            return false;
        }
        return true;
    }

    bool SqliteStore::LoadSessionState(const std::string& sessionId,
                                       StoredSessionState& state)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (m_connection == nullptr)
        {
            return false;
        }

        const char* sql =
            "SELECT session_id, last_reply, last_reply_at FROM session_state "
            "WHERE session_id = ?;";
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(m_connection, sql, -1, &statement, nullptr) != SQLITE_OK)
        {
            SetError("prepare LoadSessionState failed: " +
                     std::string(sqlite3_errmsg(m_connection)));
            return false;
        }

        sqlite3_bind_text(statement, 1, sessionId.c_str(), -1, SQLITE_TRANSIENT);

        const int result = sqlite3_step(statement);
        if (result != SQLITE_ROW)
        {
            sqlite3_finalize(statement);
            return false;
        }

        const unsigned char* sessionValue = sqlite3_column_text(statement, 0);
        const unsigned char* replyValue = sqlite3_column_text(statement, 1);
        state.sessionId = sessionValue != nullptr
                              ? reinterpret_cast<const char*>(sessionValue)
                              : std::string();
        state.lastReply = replyValue != nullptr ? reinterpret_cast<const char*>(replyValue)
                                               : std::string();
        state.lastReplyAt = sqlite3_column_int64(statement, 2);

        sqlite3_finalize(statement);
        return true;
    }

    std::size_t SqliteStore::CountSessions()
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (m_connection == nullptr)
        {
            return 0;
        }

        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(m_connection, "SELECT COUNT(*) FROM session_state;", -1,
                               &statement, nullptr) != SQLITE_OK)
        {
            return 0;
        }

        std::size_t count = 0;
        if (sqlite3_step(statement) == SQLITE_ROW)
        {
            count = static_cast<std::size_t>(sqlite3_column_int64(statement, 0));
        }
        sqlite3_finalize(statement);
        return count;
    }
}
