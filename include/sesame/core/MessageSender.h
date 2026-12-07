#pragma once

#include <string>

#include "sesame/api/BotTypes.h"

namespace sesame
{
    class ToolContext;
    // 消息发送接口，工具与运行时通过它把内容送达会话
    class IMessageSender
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~IMessageSender() = default;

        // 向目标会话发送一条纯文本，返回是否成功
        virtual bool SendText(const MessageTarget& target, const std::string& text) = 0;

        // 向目标会话回复一条消息，附带被引用消息编号，返回是否成功
        virtual bool SendReply(const MessageTarget& target,
                               const std::string& text,
                               std::int64_t replyToMessageId) = 0;

        // 发送任意消息段数组，用于 @ 人这类需要组合段的消息
        virtual bool SendSegments(const MessageTarget& target,
                                  const std::string& segmentsJson) = 0;

        // 支持返回平台生成的消息编号。没有编号的实现返回 0。
        virtual bool SendText(const MessageTarget& target, const std::string& text,
                              std::int64_t& sentMessageId)
        {
            sentMessageId = 0;
            return SendText(target, text);
        }
    };

    // 从模型生成的公开回复中去掉聊天记录的行首、行尾标记。
    std::string StripContextMarkers(const std::string& text);
    void RecordSentMention(const ToolContext& context, const std::string& qq, const std::string& text);
    std::string StripMentionEcho(const ToolContext& context, std::string text);

    void SendDeferredReplies(IMessageSender& sender, const ToolContext& context);
    bool SendFinalReply(IMessageSender& sender, const ToolContext& context,
                        const std::string& text);
    bool SendFinalReply(IMessageSender& sender, const ToolContext& context,
                        const std::string& text, std::int64_t& sentMessageId);
}
