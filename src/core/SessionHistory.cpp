#include "sesame/core/SessionHistory.h"

#include <ctime>
#include <string>
#include <utility>

namespace sesame
{
    std::string SessionHistoryBuilder::FormatLine(std::string text, std::int64_t unixSeconds,
                                                  std::int64_t messageId, bool assistant)
    {
        if (messageId != 0)
        {
            const auto body = text.find("] ");
            const std::string forwardHeader = "[聊天记录: ";
            const bool startsWithForward = body != std::string::npos &&
                text.compare(body + 2, forwardHeader.size(), forwardHeader) == 0;
            const auto header = startsWithForward ? 0 : text.find("\n" + forwardHeader);
            const auto headerEnd = header == std::string::npos ? header : text.find('\n', header + 1);
            text.insert(headerEnd == std::string::npos ? text.size() : headerEnd,
                        " #" + std::to_string(messageId));
        }

        if (unixSeconds > 0)
        {
            const std::time_t stamp = static_cast<std::time_t>(unixSeconds);
            std::tm local{};
            localtime_s(&local, &stamp);

            char buffer[16] = {};
            if (std::strftime(buffer, sizeof(buffer), "[%H:%M:%S] ", &local) > 0)
            {
                text.insert(0, buffer);
            }
        }
        if (assistant)
        {
            text.insert(0, "[我] ");
        }
        return text;
    }

    std::vector<ChatMessage> SessionHistoryBuilder::Build(const Session& session,
                                                          std::size_t maxTurns,
                                                          const FormatBody& formatBody,
                                                          std::int64_t assistantNumber)
    {
        std::vector<ChatMessage> messages;

        const std::deque<ConversationTurn>& turns = session.GetTurns();
        if (turns.empty() || maxTurns == 0)
        {
            return messages;
        }

        // 只取最近 maxTurns 轮，避免历史无限增长推高 token。
        // 注意：窗口起点可能正好落在机器人发言上，下面按协议要求就地修正
        const std::size_t beginIndex = turns.size() > maxTurns ? turns.size() - maxTurns : 0;
        const std::vector<ConversationTurn> snapshot(turns.begin() + beginIndex, turns.end());

        std::vector<std::pair<MessageRole, std::string>> items;
        items.reserve(snapshot.size());

        for (const ConversationTurn& turn : snapshot)
        {
            const MessageRole role = (turn.GetSpeaker() == ConversationTurn::Speaker::Assistant)
                                         ? MessageRole::Assistant
                                         : MessageRole::User;

            // 空正文既没有信息量，也会被模型端当成非法 content 直接判 400
            if (turn.GetText().empty())
            {
                continue;
            }

            std::string body = role == MessageRole::User && formatBody
                ? formatBody(turn.GetText()) : turn.GetText();
            const bool assistant = role == MessageRole::Assistant;
            if (assistant && assistantNumber != 0)
            {
                body.insert(0, "[" + std::to_string(assistantNumber) + "] ");
            }
            std::string line = FormatLine(std::move(body), turn.GetUnixSeconds(),
                                          turn.GetMessageId(), assistant && assistantNumber == 0);

            // 模型端硬性要求每条 assistant 前面紧跟一条 user：
            // 1) 窗口切在机器人发言上时首条就是 assistant，整轮请求被判 400
            //    （报错形如 "an assistant message must follow a user message"）；
            // 2) 机器人连发多条时历史里会出现连续 assistant，同样非法。
            // 两种情况在这里就地修掉：开头那条丢掉，连发的合并成一条保留内容
            if (role == MessageRole::Assistant)
            {
                if (items.empty())
                {
                    continue;
                }

                if (items.back().first == MessageRole::Assistant)
                {
                    items.back().second += "\n" + line;
                    continue;
                }
            }

            items.emplace_back(role, std::move(line));
        }

        messages.reserve(items.size());
        for (std::pair<MessageRole, std::string>& item : items)
        {
            messages.emplace_back(item.first, std::move(item.second));
        }

        return messages;
    }

    std::size_t SessionHistoryBuilder::EstimateBytes(
        const std::vector<ChatMessage>& messages)
    {
        std::size_t total = 0;
        for (const ChatMessage& message : messages)
        {
            total += message.GetContent().size();
        }
        return total;
    }
}
