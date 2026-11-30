#include "sesame/api/MessageTypes.h"

namespace sesame
{
    MessageSegment::MessageSegment(SegmentKind kind, std::string text)
        : m_kind(kind), m_text(std::move(text))
    {
    }

    SegmentKind MessageSegment::GetKind() const
    {
        return m_kind;
    }

    const std::string& MessageSegment::GetText() const
    {
        return m_text;
    }

    bool MessageSegment::IsTextual() const
    {
        return m_kind == SegmentKind::Text;
    }

    void Message::Append(MessageSegment segment)
    {
        m_segments.push_back(std::move(segment));
    }

    const std::vector<MessageSegment>& Message::GetSegments() const
    {
        return m_segments;
    }

    std::string Message::GetPlainText() const
    {
        std::string text;
        for (const MessageSegment& segment : m_segments)
        {
            if (segment.IsTextual())
            {
                text += segment.GetText();
            }
        }
        return text;
    }

    bool Message::IsEmpty() const
    {
        return m_segments.empty();
    }
}
