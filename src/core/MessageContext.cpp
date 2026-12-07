#include "sesame/core/MessageContext.h"

#include <algorithm>
#include <charconv>
#include <utility>

namespace
{
    const std::string kQuote = "[引用:";
    const std::string kForward = "[聊天记录:";
    constexpr int kForwardDepth = 3;

    std::string TrimSpaces(std::string text)
    {
        const auto first = text.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
        {
            return {};
        }
        return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    }

    // 嵌入一条卡片消息时，整段正文的后续行也要随当前行多缩进两格。
    void AppendIndented(std::string& output, const std::string& text)
    {
        for (char ch : text)
        {
            output += ch;
            if (ch == '\n')
            {
                output += "  ";
            }
        }
    }
}

namespace sesame
{
    MessageContext::MessageContext(FetchQuote fetchQuote, FetchForward fetchForward)
        : m_fetchQuote(std::move(fetchQuote)), m_fetchForward(std::move(fetchForward))
    {
    }

    std::string MessageContext::Format(const std::string& text, int quoteDepth)
    {
        auto formatted = Expand(text, 1, quoteDepth, quoteDepth == 1, true);
        formatted.erase(std::remove(formatted.begin(), formatted.end(), '\x1e'), formatted.end());
        return formatted;
    }

    std::string MessageContext::Snapshot(const std::string& text)
    {
        return Expand(text, 1, 1, true, false);
    }

    std::string MessageContext::Expand(const std::string& text, int forwardDepth,
                                       int quoteDepth, bool omitOuterQuote, bool expandForwards)
    {
        std::string output;
        std::size_t position = 0;
        while (position < text.size())
        {
            const auto quote = text.find(kQuote, position);
            const auto forward = expandForwards ? text.find(kForward, position) : std::string::npos;
            const bool isQuote = quote < forward;
            const auto start = isQuote ? quote : forward;
            if (start == std::string::npos)
            {
                output.append(text, position);
                break;
            }

            output.append(text, position, start - position);
            const auto idStart = start + (isQuote ? kQuote.size() : kForward.size());
            const auto end = text.find(']', idStart);
            if (end == std::string::npos)
            {
                output.append(text, start);
                break;
            }
            position = end + 1;
            const auto id = text.substr(idStart, end - idStart);
            std::string replacement;
            if (isQuote)
            {
                std::int64_t messageId = 0;
                const auto idEnd = id.data() + id.size();
                const auto parsed = std::from_chars(id.data(), idEnd, messageId);
                if (parsed.ec == std::errc() && parsed.ptr == idEnd && messageId != 0)
                {
                    if (quoteDepth == 0 && omitOuterQuote)
                    {
                        position = text.find_first_not_of(" \t", position);
                        continue;
                    }
                    if (quoteDepth == 0)
                    {
                        replacement = "[更深层的引用略]";
                    }
                    else
                    {
                        const auto stored = m_quotes.try_emplace(messageId);
                        if (stored.second)
                        {
                            stored.first->second = m_fetchQuote(messageId);
                        }
                        const auto& quoted = stored.first->second;
                        if (!quoted.text.empty())
                        {
                            const auto body = Expand(quoted.text, forwardDepth, quoteDepth - 1,
                                                     omitOuterQuote, expandForwards);
                            replacement = "[引用 " + std::to_string(quoted.sender) + " #" +
                                id + ": " + body + (body.find('\n') == std::string::npos ? "]" : "\n]");
                        }
                    }
                }
            }
            // 已展开的标题含条数和空格，只有协议占位符中的 ID 需要回查。
            else if (!id.empty() && id.find_first_of(" \t\r\n[") == std::string::npos)
            {
                replacement = FormatForward(id, forwardDepth);
                if (replacement.find('\n') != std::string::npos)
                {
                    const bool afterSpeaker = output.size() >= 2 && output.front() == '[' &&
                        output.find(']') == output.size() - 2;
                    const bool insideQuote = output.size() >= 2 &&
                        output.compare(output.size() - 2, 2, ": ") == 0;
                    if (!output.empty() && output.back() != '\n' && !afterSpeaker && !insideQuote)
                    {
                        output += '\n';
                    }
                    const auto next = text.find_first_not_of(" \t", position);
                    if (next != std::string::npos && text[next] != '\n')
                    {
                        replacement += '\n';
                        position = next;
                    }
                }
            }

            output += replacement.empty() ? text.substr(start, end - start + 1) : replacement;
        }
        return TrimSpaces(std::move(output));
    }

    std::string MessageContext::FormatForward(const std::string& id, int depth)
    {
        if (depth > kForwardDepth)
        {
            return "[聊天记录:" + id + "] [更深的转发略]";
        }

        constexpr std::size_t outerLimit = 5;
        constexpr std::size_t nestedLimit = 3;

        const auto stored = m_forwards.try_emplace(id);
        if (stored.second)
        {
            stored.first->second = m_fetchForward(id, outerLimit);
        }
        const auto& forward = stored.first->second;
        if (!forward)
        {
            return {};
        }

        std::string output = "[聊天记录: " + std::to_string(forward->total) + "条]";
        const auto limit = std::min(forward->messages.size(), depth == 1 ? outerLimit : nestedLimit);
        for (std::size_t index = 0; index < limit; ++index)
        {
            const auto& message = forward->messages[index];
            if (!message)
            {
                continue;
            }
            output += "\n  · " + std::to_string(message->sender) + ": ";
            AppendIndented(output, Expand(message->text, depth + 1, 1, true, true));
        }
        return output;
    }
}
