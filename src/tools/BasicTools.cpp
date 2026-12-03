#include "sesame/tools/BasicTools.h"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

#include <nlohmann/json.hpp>

namespace sesame
{
    SendTextTool::SendTextTool(IMessageSender& sender, std::shared_ptr<ILogger> logger)
        : m_sender(sender), m_logger(std::move(logger))
    {
        m_name = "send_text";
        m_description =
            "Send an extra text message to the current conversation.\n"
            "Use this only when you must send something additional or earlier than the final "
            "reply, for example a short acknowledgement while the answer is still being "
            "prepared, or a separate follow-up line.\n"
            "Do NOT call this for the normal reply: your final plain text is delivered "
            "automatically. Calling it with the same content as the final reply sends it twice.\n"
            "Args:\n"
            "    text(string): The exact text to send. Keep it short and natural.";
        m_parametersJson =
            R"({"type":"object","properties":{"text":{"type":"string","description":"The exact text to send to the conversation"}},"required":["text"]})";
    }

    const std::string& SendTextTool::GetName() const
    {
        return m_name;
    }

    const std::string& SendTextTool::GetDescription() const
    {
        return m_description;
    }

    const std::string& SendTextTool::GetParametersJson() const
    {
        return m_parametersJson;
    }

    ToolResult SendTextTool::Execute(const ToolContext& context,
                                     const std::string& argumentsJson)
    {
        nlohmann::json arguments;
        try
        {
            arguments = nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
        }
        catch (const std::exception& error)
        {
            return ToolResult::Failure(std::string("invalid arguments json: ") + error.what());
        }

        if (!arguments.contains("text") || !arguments["text"].is_string())
        {
            return ToolResult::Failure("missing required string field: text");
        }

        const std::string text = StripContextMarkers(arguments["text"].get_ref<const std::string&>());
        if (text.empty())
        {
            return ToolResult::Failure("text must not be empty");
        }

        const bool delivered = m_sender.SendReply(
            context.GetTarget(), text, context.GetReplyToMessageId());

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "tool",
                            "send_text delivered=" + std::string(delivered ? "true" : "false") +
                                " bytes=" + std::to_string(text.size()));
        }

        return delivered ? ToolResult::Success("message delivered")
                         : ToolResult::Failure("delivery failed, no active onebot connection");
    }

    GetTimeTool::GetTimeTool()
    {
        m_name = "get_current_time";
        m_description =
            "Return the current local date and time of the bot host.\n"
            "Use this when the user asks about the current time or date, or when you need to "
            "reason about how long has passed since an event.\n"
            "Args: none";
        m_parametersJson = R"({"type":"object","properties":{}})";
    }

    const std::string& GetTimeTool::GetName() const
    {
        return m_name;
    }

    const std::string& GetTimeTool::GetDescription() const
    {
        return m_description;
    }

    const std::string& GetTimeTool::GetParametersJson() const
    {
        return m_parametersJson;
    }

    bool GetTimeTool::IsParallelSafe() const
    {
        return true;
    }

    ToolResult GetTimeTool::Execute(const ToolContext& context,
                                    const std::string& argumentsJson)
    {
        (void)context;
        (void)argumentsJson;

        const auto now = std::chrono::system_clock::now();
        const auto seconds = std::chrono::system_clock::to_time_t(now);
        std::tm localTime{};
#if defined(_WIN32)
        localtime_s(&localTime, &seconds);
#else
        localtime_r(&seconds, &localTime);
#endif

        std::ostringstream stream;
        stream << std::put_time(&localTime, "%Y-%m-%d %H:%M:%S");
        return ToolResult::Success(stream.str());
    }

    namespace
    {
        // QQ 号只允许 5 到 12 位数字
        bool IsNumericId(const std::string& text)
        {
            if (text.size() < 5 || text.size() > 12)
            {
                return false;
            }
            for (const char character : text)
            {
                if (character < '0' || character > '9')
                {
                    return false;
                }
            }
            return true;
        }
    }

    MentionTool::MentionTool(IMessageSender& sender)
        : m_sender(sender)
    {
        m_name = "mention";
        m_description =
            "真正艾特一位 QQ 用户，并立即把 text 发送到当前会话。"
            "qq 只填数字，text 只写艾特后要发的正文。"
            "工具成功后，该条艾特和正文已经发出。只有还有其他要求时才继续，"
            "只处理未完成的部分，不要重复艾特、复述或另发确认。";
        m_parametersJson =
            R"({"type":"object","properties":{"qq":{"type":"string","description":"QQ number, digits only"},"text":{"type":"string","description":"What to say after the mention"}},"required":["qq","text"]})";
    }

    const std::string& MentionTool::GetName() const
    {
        return m_name;
    }

    const std::string& MentionTool::GetDescription() const
    {
        return m_description;
    }

    const std::string& MentionTool::GetParametersJson() const
    {
        return m_parametersJson;
    }

    ToolResult MentionTool::Execute(const ToolContext& context,
                                    const std::string& argumentsJson)
    {
        const MessageTarget& target = context.GetTarget();
        if (!target.IsValid())
        {
            return ToolResult::Failure("no valid conversation target");
        }

        std::string qq;
        std::string text;
        try
        {
            const nlohmann::json arguments =
                nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
            qq = arguments.value("qq", std::string());
            text = StripContextMarkers(arguments.value("text", std::string()));
        }
        catch (...)
        {
            return ToolResult::Failure("invalid arguments json");
        }

        // 去掉模型可能带上的 @ 前缀
        while (!qq.empty() && (qq.front() == '@' || qq.front() == ' '))
        {
            qq.erase(qq.begin());
        }

        if (!IsNumericId(qq))
        {
            return ToolResult::Failure("qq must be 5-12 digits");
        }
        if (text.empty())
        {
            return ToolResult::Failure("text must not be empty");
        }
        if (text.size() > 200)
        {
            text = text.substr(0, 200) + "…";
        }

        nlohmann::json segments = nlohmann::json::array();

        nlohmann::json atSegment;
        atSegment["type"] = "at";
        atSegment["data"]["qq"] = qq;
        segments.push_back(atSegment);

        nlohmann::json textSegment;
        textSegment["type"] = "text";
        textSegment["data"]["text"] = " " + text;
        segments.push_back(textSegment);

        nlohmann::json params;
        params["message"] = segments;

        const bool isGroup = target.GetKind() == TargetKind::Group;
        if (isGroup)
        {
            params["group_id"] = target.GetNumber();
        }
        else
        {
            params["user_id"] = target.GetNumber();
        }

        const std::string action = isGroup ? "send_group_msg" : "send_private_msg";
        const bool delivered =
            m_sender.SendSegments(target, params["message"].dump(-1, ' ', false));
        if (!delivered)
        {
            return ToolResult::Failure("send failed");
        }

        RecordSentMention(context, qq, text);
        return ToolResult::Success(nlohmann::json{
            {"ok", true}, {"status", "sent"}, {"qq", qq}, {"text", text},
            {"instruction", "艾特和正文已发到当前会话。只有这项要求时直接结束本轮，不再发正文或确认。"
                            "还有其他要求时，只处理尚未完成的部分，不要再次艾特同一人或复述已发的内容。"}
        }.dump());
    }

    ReplyTool::ReplyTool(IMessageSender& sender)
        : m_sender(sender)
    {
        m_name = "reply";
        m_description =
            "发送一条带 QQ 引用的消息到当前会话。message_id 是要引用的消息 ID，"
            "可从当前消息的元信息或历史消息末尾的 #数字 获取。text 是要发送的正文。";
        m_parametersJson =
            R"({"type":"object","properties":{"message_id":{"type":"integer","description":"Id of the message to quote"},"text":{"type":"string","description":"What to say"}},"required":["message_id","text"]})";
    }

    const std::string& ReplyTool::GetName() const
    {
        return m_name;
    }

    const std::string& ReplyTool::GetDescription() const
    {
        return m_description;
    }

    const std::string& ReplyTool::GetParametersJson() const
    {
        return m_parametersJson;
    }

    ToolResult ReplyTool::Execute(const ToolContext& context,
                                  const std::string& argumentsJson)
    {
        const MessageTarget& target = context.GetTarget();
        if (!target.IsValid())
        {
            return ToolResult::Failure("no valid conversation target");
        }

        std::int64_t messageId = 0;
        std::string text;
        try
        {
            const nlohmann::json arguments =
                nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
            const auto idIterator = arguments.find("message_id");
            if (idIterator != arguments.end())
            {
                if (idIterator->is_number())
                {
                    messageId = idIterator->get<std::int64_t>();
                }
                else if (idIterator->is_string())
                {
                    messageId = std::stoll(idIterator->get<std::string>());
                }
            }
            text = StripContextMarkers(arguments.value("text", std::string()));
        }
        catch (...)
        {
            return ToolResult::Failure("invalid arguments json");
        }

        if (messageId == 0)
        {
            return ToolResult::Failure("message_id is required");
        }
        if (text.empty())
        {
            return ToolResult::Failure("text must not be empty");
        }

        const bool delivered = m_sender.SendReply(target, text, messageId);
        if (!delivered)
        {
            return ToolResult::Failure("send failed");
        }

        return ToolResult::Success("replied to " + std::to_string(messageId));
    }
}
