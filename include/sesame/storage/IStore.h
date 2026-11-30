#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sesame
{
    // 持久化的一轮对话记录
    class StoredTurn
    {
    public:
        // 会话标识
        std::string sessionId;

        // 说话方，user 或 assistant
        std::string speaker;

        // 正文内容
        std::string text;

        // 产生时间，Unix 秒
        std::int64_t createdAt = 0;

        // 消息编号，未知时为 0
        std::int64_t messageId = 0;
    };

    // 会话级持久化状态，用于恢复续聊窗口
    class StoredSessionState
    {
    public:
        // 会话标识
        std::string sessionId;

        // 机器人最近一次回复正文
        std::string lastReply;

        // 机器人最近一次回复时间，Unix 秒
        std::int64_t lastReplyAt = 0;
    };

    // 会话级摘要，用于 WebUI 的会话列表
    class StoredSessionSummary
    {
    public:
        // 会话标识
        std::string sessionId;

        // 累计轮数
        std::size_t turnCount = 0;

        // 最后一条记录时间，Unix 秒
        std::int64_t lastAt = 0;

        // 最后一条记录正文预览
        std::string lastText;
    };

    // 持久化存储接口，上层只依赖它，不感知具体数据库
    class IStore
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~IStore() = default;

        // 打开或创建存储，成功返回 true
        virtual bool Open(const std::string& path) = 0;

        // 关闭存储，幂等
        virtual void Close() = 0;

        // 返回存储是否可用
        virtual bool IsOpen() const = 0;

        // 追加一轮对话记录
        virtual bool SaveTurn(const StoredTurn& turn) = 0;

        // 读取指定会话最近若干轮记录，按时间从旧到新
        virtual std::vector<StoredTurn> LoadRecentTurns(const std::string& sessionId,
                                                        std::size_t limit) = 0;

        // 列出最近活跃的会话摘要
        virtual std::vector<StoredSessionSummary> ListSessions(std::size_t limit) = 0;

        // 保存会话状态，覆盖写
        virtual bool SaveSessionState(const StoredSessionState& state) = 0;

        // 读取会话状态，不存在时返回 false
        virtual bool LoadSessionState(const std::string& sessionId,
                                      StoredSessionState& state) = 0;

        // 返回存储中的会话数量，用于诊断
        virtual std::size_t CountSessions() = 0;

        // 返回最近一次失败原因，成功时为空
        virtual const std::string& GetLastError() const = 0;
    };
}
