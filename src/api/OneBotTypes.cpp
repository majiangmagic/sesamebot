#include "sesame/api/OneBotTypes.h"

namespace sesame
{
    ActionRequest::ActionRequest(std::string action, std::string paramsJson)
        : m_action(std::move(action)), m_params(std::move(paramsJson))
    {
    }

    const std::string& ActionRequest::GetAction() const
    {
        return m_action;
    }

    const std::string& ActionRequest::GetParams() const
    {
        return m_params;
    }

    void ActionRequest::SetEcho(const std::string& echo)
    {
        m_echo = echo;
    }

    const std::string& ActionRequest::GetEcho() const
    {
        return m_echo;
    }

    ActionResponse::ActionResponse(bool succeeded, std::int32_t statusCode, std::string dataJson)
        : m_succeeded(succeeded), m_statusCode(statusCode), m_data(std::move(dataJson))
    {
    }

    bool ActionResponse::IsSucceeded() const
    {
        return m_succeeded;
    }

    std::int32_t ActionResponse::GetStatusCode() const
    {
        return m_statusCode;
    }

    const std::string& ActionResponse::GetData() const
    {
        return m_data;
    }

    const std::string& ActionResponse::GetFailureReason() const
    {
        return m_failureReason;
    }

    void ActionResponse::SetFailureReason(const std::string& reason)
    {
        m_failureReason = reason;
    }

    InboundEvent::InboundEvent(EventKind kind, std::string rawJson)
        : m_kind(kind), m_rawJson(std::move(rawJson))
    {
    }

    EventKind InboundEvent::GetKind() const
    {
        return m_kind;
    }

    const std::string& InboundEvent::GetRawJson() const
    {
        return m_rawJson;
    }

    void InboundEvent::SetTarget(const MessageTarget& target)
    {
        m_target = target;
    }

    const MessageTarget& InboundEvent::GetTarget() const
    {
        return m_target;
    }

    void InboundEvent::SetSenderName(const std::string& name)
    {
        m_senderName = name;
    }

    const std::string& InboundEvent::GetSenderName() const
    {
        return m_senderName;
    }

    void InboundEvent::SetSenderNumber(std::int64_t number)
    {
        m_senderNumber = number;
    }

    std::int64_t InboundEvent::GetSenderNumber() const
    {
        return m_senderNumber;
    }

    void InboundEvent::SetNoticeType(const std::string& type)
    {
        m_noticeType = type;
    }

    const std::string& InboundEvent::GetNoticeType() const
    {
        return m_noticeType;
    }

    void InboundEvent::SetTimestamp(std::int64_t unixSeconds)
    {
        m_timestamp = unixSeconds;
    }

    std::int64_t InboundEvent::GetTimestamp() const
    {
        return m_timestamp;
    }

    void InboundEvent::SetForwardId(const std::string& id)
    {
        m_forwardId = id;
    }

    const std::string& InboundEvent::GetForwardId() const
    {
        return m_forwardId;
    }

    void InboundEvent::SetRichText(const std::string& text)
    {
        m_richText = text;
    }

    const std::string& InboundEvent::GetRichText() const
    {
        return m_richText.empty() ? m_plainText : m_richText;
    }

    void InboundEvent::SetPlainText(const std::string& text)
    {
        m_plainText = text;
    }

    const std::string& InboundEvent::GetPlainText() const
    {
        return m_plainText;
    }

    void InboundEvent::SetMessageId(std::int64_t messageId)
    {
        m_messageId = messageId;
    }

    std::int64_t InboundEvent::GetMessageId() const
    {
        return m_messageId;
    }

    void InboundEvent::SetSelfNumber(std::int64_t selfNumber)
    {
        m_selfNumber = selfNumber;
    }

    std::int64_t InboundEvent::GetSelfNumber() const
    {
        return m_selfNumber;
    }

    void InboundEvent::SetSelfMentioned(bool mentioned)
    {
        m_selfMentioned = mentioned;
    }

    bool InboundEvent::IsSelfMentioned() const
    {
        return m_selfMentioned;
    }

    void InboundEvent::SetReplyToMessageId(std::int64_t messageId)
    {
        m_replyToMessageId = messageId;
    }

    std::int64_t InboundEvent::GetReplyToMessageId() const
    {
        return m_replyToMessageId;
    }

    void InboundEvent::SetMatchedWakeWord(const std::string& word)
    {
        m_matchedWakeWord = word;
    }

    const std::string& InboundEvent::GetMatchedWakeWord() const
    {
        return m_matchedWakeWord;
    }

    void InboundEvent::AddImageUrl(const std::string& url)
    {
        if (!url.empty())
        {
            m_imageUrls.push_back(url);
        }
    }

    const std::vector<std::string>& InboundEvent::GetImageUrls() const
    {
        return m_imageUrls;
    }

    void InboundEvent::MarkHasImageContent()
    {
        m_hasImageContent = true;
    }

    bool InboundEvent::HasImageContent() const
    {
        return m_hasImageContent;
    }
}
