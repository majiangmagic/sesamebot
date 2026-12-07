#pragma once

#include <memory>

#include "sesame/contract/IOneBotTransport.h"
#include "sesame/core/BotMessageTracker.h"
#include "sesame/core/MessageSender.h"
#include "sesame/logging/Logger.h"

namespace sesame
{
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

        bool SendText(const MessageTarget& target, const std::string& text,
                      std::int64_t& sentMessageId) override;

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
