#include "sesame/transport/onebot/OneBotMessageSender.h"

#include <charconv>
#include <utility>

#include <nlohmann/json.hpp>

namespace sesame
{
    OneBotMessageSender::OneBotMessageSender(IOneBotTransport& transport,
                                             std::shared_ptr<ILogger> logger,
                                             BotMessageTracker* tracker)
        : m_transport(transport), m_logger(std::move(logger)), m_tracker(tracker)
    {
    }

    std::string OneBotMessageSender::BuildMessageJson(const std::string& text,
                                                      std::int64_t replyToMessageId)
    {
        nlohmann::json segments = nlohmann::json::array();

        // 需要引用回复时，先放一个 reply 段
        if (replyToMessageId != 0)
        {
            nlohmann::json replySegment;
            replySegment["type"] = "reply";
            replySegment["data"]["id"] = std::to_string(replyToMessageId);
            segments.push_back(replySegment);
        }

        nlohmann::json textSegment;
        textSegment["type"] = "text";
        textSegment["data"]["text"] = text;
        segments.push_back(textSegment);

        return segments.dump(-1, ' ', false);
    }

    std::int64_t OneBotMessageSender::RecordSentMessageId(const ActionResponse& response) const
    {
        const auto data = nlohmann::json::parse(response.GetData(), nullptr, false);
        const auto id = data.find("message_id");
        std::int64_t messageId = 0;
        if (id != data.end())
        {
            if (id->is_number_integer())
            {
                messageId = id->get<std::int64_t>();
            }
            else if (id->is_string())
            {
                const auto& text = id->get_ref<const std::string&>();
                const auto result = std::from_chars(text.data(), text.data() + text.size(), messageId);
                if (result.ec != std::errc() || result.ptr != text.data() + text.size())
                {
                    return 0;
                }
            }
        }
        if (messageId != 0 && m_tracker != nullptr)
        {
            m_tracker->Record(messageId);
        }
        return messageId;
    }

    bool OneBotMessageSender::SendText(const MessageTarget& target, const std::string& text)
    {
        std::int64_t sentMessageId = 0;
        return SendText(target, text, sentMessageId);
    }

    bool OneBotMessageSender::SendText(const MessageTarget& target, const std::string& text,
                                      std::int64_t& sentMessageId)
    {
        return SendMessage(target, text, 0, sentMessageId);
    }

    bool OneBotMessageSender::SendMessage(const MessageTarget& target, const std::string& text,
                                          std::int64_t replyToMessageId, std::int64_t& sentMessageId)
    {
        if (!target.IsValid())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "sender", "invalid target, message dropped");
            }
            return false;
        }

        nlohmann::json params;
        try
        {
            params["message"] = nlohmann::json::parse(BuildMessageJson(text, replyToMessageId));
        }
        catch (const std::exception& error)
        {
            // 非法 UTF-8 等内容会让 JSON 序列化失败，这里必须阻断而不是让异常穿透
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "sender",
                                std::string("cannot build message json: ") + error.what());
            }
            return false;
        }

        const std::string action =
            (target.GetKind() == TargetKind::Group) ? "send_group_msg" : "send_private_msg";
        if (target.GetKind() == TargetKind::Group)
        {
            params["group_id"] = target.GetNumber();
        }
        else
        {
            params["user_id"] = target.GetNumber();
        }

        const ActionResponse response =
            m_transport.CallAction(ActionRequest(action, params.dump(-1, ' ', false)));
        if (!response.IsSucceeded())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "sender",
                                action + " failed: " + response.GetFailureReason());
            }
            return false;
        }

        sentMessageId = RecordSentMessageId(response);

        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "sender",
                            action + " sent to " + target.ToSessionId() +
                                " bytes=" + std::to_string(text.size()));
        }
        return true;
    }

    bool OneBotMessageSender::SendSegments(const MessageTarget& target,
                                           const std::string& segmentsJson)
    {
        if (!target.IsValid())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "sender", "invalid target, message dropped");
            }
            return false;
        }

        nlohmann::json params;
        try
        {
            params["message"] = nlohmann::json::parse(segmentsJson);
        }
        catch (const std::exception& error)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "sender",
                                std::string("cannot parse segments: ") + error.what());
            }
            return false;
        }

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
        const ActionResponse response =
            m_transport.CallAction(ActionRequest(action, params.dump(-1, ' ', false)));
        if (!response.IsSucceeded())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "sender",
                                action + " failed: " + response.GetFailureReason());
            }
            return false;
        }

        RecordSentMessageId(response);
        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "sender",
                            action + " segments sent to " + target.ToSessionId());
        }
        return true;
    }

    bool OneBotMessageSender::SendReply(const MessageTarget& target,
                                        const std::string& text,
                                        std::int64_t replyToMessageId)
    {
        std::int64_t sentMessageId = 0;
        return SendMessage(target, text, replyToMessageId, sentMessageId);
    }
}
