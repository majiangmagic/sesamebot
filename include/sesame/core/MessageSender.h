#pragma once

#include <string>

#include "sesame/api/BotTypes.h"
#include "sesame/api/OneBotTypes.h"
#include "sesame/contract/IOneBotTransport.h"
#include "sesame/core/BotMessageTracker.h"
#include "sesame/logging/Logger.h"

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
    };

    // 从模型生成的公开回复中去掉聊天记录的行首、行尾标记。
    std::string StripContextMarkers(const std::string& text);
    void RecordSentMention(const ToolContext& context, const std::string& qq, const std::string& text);
    std::string StripMentionEcho(const ToolContext& context, std::string text);

    void SendDeferredReplies(IMessageSender& sender, const ToolContext& context);
    bool SendFinalReply(IMessageSender& sender, const ToolContext& context,
                        const std::string& text);

    // 基于 OneBot 动作的消息发送实现
    class OneBotMessageSender final : public IMessageSender
    {
    public:
        // 以传输层、日志器与可选的机器人消息追踪器构造发送器
        OneBotMessageSender(IOneBotTransport& transport,
                            std::shared_ptr<ILogger> logger,
                            BotMessageTracker* tracker = nullptr);

        // 发送纯文本消息
        bool SendText(const MessageTarget& target, const std::string& text) override;

        // 发送任意消息段数组
        bool SendSegments(const MessageTarget& target,
                          const std::string& segmentsJson) override;

        // 发送引用回复
        bool SendReply(const MessageTarget& target,
                       const std::string& text,
                       std::int64_t replyToMessageId) override;

        bool SendFinal(const ToolContext& context, const std::string& text,
                       std::int64_t& sentMessageId);

    private:
        bool SendMessage(const MessageTarget& target, const std::string& text,
                         std::int64_t replyToMessageId, std::int64_t& sentMessageId);

        // 组装消息段数组 JSON
        static std::string BuildMessageJson(const std::string& text,
                                            std::int64_t replyToMessageId);

        // 从动作响应中取出新消息编号并登记，便于识别后续的引用回复
        std::int64_t RecordSentMessageId(const ActionResponse& response) const;

        // 传输层引用
        IOneBotTransport& m_transport;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 机器人消息追踪器，可为空表示不追踪
        BotMessageTracker* m_tracker;
    };
}
