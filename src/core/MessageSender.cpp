#include "sesame/core/MessageSender.h"
#include "sesame/tools/ITool.h"

#include <regex>
#include <string_view>

namespace sesame
{
    namespace
    {
        const char* kSentMentions = "builtin.mention.sent";

        std::string_view TrimReply(std::string_view text)
        {
            const auto start = text.find_first_not_of(" \t\r\n");
            if (start == std::string_view::npos)
            {
                return {};
            }
            return text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
        }
    }

    void RecordSentMention(const ToolContext& context, const std::string& qq, const std::string& text)
    {
        context.TurnValues(kSentMentions).push_back(qq + " " + text);
    }

    std::string StripMentionEcho(const ToolContext& context, std::string text)
    {
        // 只处理本轮已成功发出的目标和正文。保留最终回复中真正追加的新内容。
        std::string_view reply = TrimReply(text);
        bool removedMention = false;
        for (const std::string& sent : context.TurnValues(kSentMentions))
        {
            const auto space = sent.find(' ');
            const std::string_view qq(sent.data(), space);
            const auto atSize = reply.compare(0, 1, "@") == 0 ? 1u
                : reply.compare(0, sizeof("＠") - 1, "＠") == 0 ? sizeof("＠") - 1 : 0u;
            const auto prefixSize = atSize + qq.size();
            if (atSize != 0 && reply.substr(atSize, qq.size()) == qq &&
                (reply.size() == prefixSize || reply.find_first_of(" \t\r\n", prefixSize) == prefixSize))
            {
                reply = TrimReply(reply.substr(prefixSize));
                removedMention = true;
            }
            if (reply == TrimReply(std::string_view(sent).substr(space + 1)))
            {
                return {};
            }
        }
        return removedMention ? std::string(reply) : std::move(text);
    }

    std::string StripContextMarkers(const std::string& text)
    {
        static const std::regex metadata(R"(^[ \t]*\[元信息\](?:[ \t]|$))");
        static const std::regex prefix(
            R"(^(?:[ \t]*\[(?:我|QQ号|[0-9]{5,12}|(?:[01][0-9]|2[0-3]):[0-5][0-9]:[0-5][0-9])\])+[ \t]*)");
        static const std::regex suffix(R"((?:^|[ \t]+)(?:(?:#|＃)-?[0-9]{1,19}[ \t]*)+$)");

        static const std::regex hintMarker(
            R"(<(sesame_speaker_role|mention_hint)(?:[ \t][^>]*)?>.*?</\1>|</?(?:sesame_speaker_role|mention_hint)(?:[ \t][^>]*)?>)");

        std::string cleaned;
        cleaned.reserve(text.size());
        for (std::size_t start = 0; start < text.size();)
        {
            const std::size_t newline = text.find('\n', start);
            const std::size_t end = newline == std::string::npos ? text.size() : newline;
            const bool carriageReturn = end > start && text[end - 1] == '\r';
            const std::string line = text.substr(start, end - start - carriageReturn);
            if (!std::regex_search(line, metadata))
            {
                std::string body = std::regex_replace(line, hintMarker, "");
                body = std::regex_replace(std::regex_replace(body, prefix, ""), suffix, "");
                if (body == line || body.find_first_not_of(" \t") != std::string::npos)
                {
                    cleaned += body;
                    if (carriageReturn) cleaned += '\r';
                    if (newline != std::string::npos) cleaned += '\n';
                }
            }
            start = newline == std::string::npos ? text.size() : newline + 1;
        }
        if (cleaned.find_first_not_of(" \t\r\n") == std::string::npos)
        {
            cleaned.clear();
        }
        return cleaned;
    }

    bool SendFinalReply(IMessageSender& sender, const ToolContext& context,
                        const std::string& text)
    {
        std::int64_t sentMessageId = 0;
        return SendFinalReply(sender, context, text, sentMessageId);
    }

    bool SendFinalReply(IMessageSender& sender, const ToolContext& context,
                        const std::string& text, std::int64_t& sentMessageId)
    {
        sentMessageId = 0;
        if (text.empty() || context.IsSilent())
        {
            return false;
        }

        const auto& target = context.GetTarget();
        if (const auto& handler = context.GetReplyHandler())
        {
            const auto result = handler(sender, target, text, 0);
            if (result.has_value()) return *result;
        }

        return sender.SendText(target, text, sentMessageId);
    }

    void SendDeferredReplies(IMessageSender& sender, const ToolContext& context)
    {
        if (context.IsSilent())
        {
            return;
        }
        for (const auto& queued : context.GetDeferredReplies())
        {
            if (queued.second.empty())
            {
                continue;
            }
            std::string segments = "[";
            for (const std::string& segment : queued.second)
            {
                segments += segment + ",";
            }
            segments.back() = ']';
            sender.SendSegments(context.GetTarget(), segments);
        }
    }
}
