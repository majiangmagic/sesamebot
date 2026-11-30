#include "sesame/domain/Session.h"

namespace sesame
{
    ConversationTurn::ConversationTurn(Speaker speaker, std::string text)
        : m_speaker(speaker), m_text(std::move(text))
    {
    }

    ConversationTurn::ConversationTurn(Speaker speaker,
                                       std::string text,
                                       std::int64_t unixSeconds,
                                       std::int64_t messageId)
        : m_speaker(speaker),
          m_text(std::move(text)),
          m_unixSeconds(unixSeconds),
          m_messageId(messageId)
    {
    }

    ConversationTurn::Speaker ConversationTurn::GetSpeaker() const
    {
        return m_speaker;
    }

    std::int64_t ConversationTurn::GetUnixSeconds() const
    {
        return m_unixSeconds;
    }

    std::int64_t ConversationTurn::GetMessageId() const
    {
        return m_messageId;
    }

    const std::string& ConversationTurn::GetText() const
    {
        return m_text;
    }

    Session::Session(SessionId id, std::size_t historyLimit)
        : m_id(std::move(id)),
          m_historyLimit(historyLimit == 0 ? 1 : historyLimit),
          m_lastReplyAt(std::chrono::steady_clock::time_point{})
    {
    }

    const SessionId& Session::GetId() const
    {
        return m_id;
    }

    void Session::AppendTurn(ConversationTurn turn)
    {
        m_turns.push_back(std::move(turn));
        while (m_turns.size() > m_historyLimit)
        {
            m_turns.pop_front();
        }
    }

    const std::deque<ConversationTurn>& Session::GetTurns() const
    {
        return m_turns;
    }

    void Session::NoteAssistantReply(const std::string& text)
    {
        m_lastAssistantReply = text;
        m_lastReplyAt = std::chrono::steady_clock::now();
    }

    void Session::RestoreLastAssistantReply(const std::string& text)
    {
        // 只恢复文本用于让模型知道"上一句说了什么"；
        // 时间戳保持默认值，重启后不会凭空激活续聊窗口
        m_lastAssistantReply = text;
    }

    const std::string& Session::GetLastAssistantReply() const
    {
        return m_lastAssistantReply;
    }

    bool Session::IsWithinContinuationWindow(std::chrono::seconds window) const
    {
        if (m_lastReplyAt == std::chrono::steady_clock::time_point{})
        {
            return false;
        }
        const auto elapsed = std::chrono::steady_clock::now() - m_lastReplyAt;
        return elapsed < window;
    }
}
