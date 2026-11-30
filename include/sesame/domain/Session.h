#pragma once

#include <chrono>
#include <deque>
#include <string>

#include "sesame/api/BotTypes.h"
#include "sesame/api/MessageTypes.h"

namespace sesame
{
    // 会话内保存的一条历史记录，区分说话方
    class ConversationTurn
    {
    public:
        // 说话方身份
        enum class Speaker
        {
            // 用户侧
            User,
            // 机器人侧
            Assistant
        };

        // 以说话方与正文构造一条历史
        ConversationTurn(Speaker speaker, std::string text);

        // 以说话方、正文、发送时间与消息编号构造一条历史
        ConversationTurn(Speaker speaker,
                         std::string text,
                         std::int64_t unixSeconds,
                         std::int64_t messageId);

        // 返回说话方
        Speaker GetSpeaker() const;

        // 返回正文
        const std::string& GetText() const;

        // 返回发送时间（unix 秒），未知时为 0
        std::int64_t GetUnixSeconds() const;

        // 返回消息编号，未知时为 0
        std::int64_t GetMessageId() const;

    private:
        // 说话方
        Speaker m_speaker;

        // 正文内容
        std::string m_text;

        // 发送时间（unix 秒）
        std::int64_t m_unixSeconds = 0;

        // 消息编号
        std::int64_t m_messageId = 0;
    };

    // 单个会话的状态，包含历史、续聊窗口与最近一次机器人回复
    class Session
    {
    public:
        // 以会话标识与历史上限构造会话
        Session(SessionId id, std::size_t historyLimit);

        // 返回会话标识
        const SessionId& GetId() const;

        // 追加一轮历史，超出上限时丢弃最旧记录
        void AppendTurn(ConversationTurn turn);

        // 返回当前历史，按时间从旧到新
        const std::deque<ConversationTurn>& GetTurns() const;

        // 记录机器人最近一次回复的正文
        void NoteAssistantReply(const std::string& text);

        // 从持久化历史恢复最近一次回复的正文，不激活续聊窗口
        void RestoreLastAssistantReply(const std::string& text);

        // 返回机器人最近一次回复的正文
        const std::string& GetLastAssistantReply() const;

        // 判断当前是否处于续聊窗口内
        bool IsWithinContinuationWindow(std::chrono::seconds window) const;

    private:
        // 会话标识
        SessionId m_id;

        // 历史记录条数上限
        std::size_t m_historyLimit;

        // 历史记录，按时间升序
        std::deque<ConversationTurn> m_turns;

        // 机器人最近一次回复正文
        std::string m_lastAssistantReply;

        // 机器人最近一次回复时间
        std::chrono::steady_clock::time_point m_lastReplyAt;
    };
}
