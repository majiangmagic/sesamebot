#pragma once

#include <memory>
#include <mutex>
#include <string>

#include "sesame/logging/Logger.h"
#include "sesame/storage/IStore.h"

// 前置声明 SQLite 句柄，避免在头文件里引入 sqlite3.h
struct sqlite3;

namespace sesame
{
    // 基于 SQLite 的持久化实现，线程安全，单连接串行访问
    class SqliteStore final : public IStore
    {
    public:
        // 以日志器构造存储，未 Open 前不可用
        explicit SqliteStore(std::shared_ptr<ILogger> logger);

        // 析构时关闭连接
        ~SqliteStore() override;

        // 打开或创建数据库文件并建表
        bool Open(const std::string& path) override;

        // 关闭数据库连接
        void Close() override;

        // 返回存储是否可用
        bool IsOpen() const override;

        // 追加一轮对话记录
        bool SaveTurn(const StoredTurn& turn) override;

        // 读取指定会话最近若干轮记录
        std::vector<StoredTurn> LoadRecentTurns(const std::string& sessionId,
                                                std::size_t limit) override;

        // 列出最近活跃的会话摘要
        std::vector<StoredSessionSummary> ListSessions(std::size_t limit) override;

        // 保存会话状态
        bool SaveSessionState(const StoredSessionState& state) override;

        // 读取会话状态
        bool LoadSessionState(const std::string& sessionId,
                              StoredSessionState& state) override;

        // 返回会话数量
        std::size_t CountSessions() override;

        // 返回最近一次失败原因
        const std::string& GetLastError() const override;

    private:
        // 执行建表语句，确保 schema 就绪
        bool EnsureSchema();

        // 记录失败原因，便于统一上报
        void SetError(const std::string& message);

        // SQLite 连接句柄
        sqlite3* m_connection;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 保护连接的互斥量，保证串行访问
        mutable std::mutex m_mutex;

        // 最近一次失败原因
        std::string m_lastError;
    };
}
