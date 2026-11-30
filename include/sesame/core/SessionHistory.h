#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "sesame/domain/Session.h"
#include "sesame/llm/LlmTypes.h"

namespace sesame
{
    // 会话历史构造器，负责把领域会话转成模型可消费的消息序列
    class SessionHistoryBuilder
    {
    public:
        // 把会话历史转成对话消息，最多保留最近若干轮
        using FormatBody = std::function<std::string(const std::string&)>;
        static std::vector<ChatMessage> Build(const Session& session, std::size_t maxTurns,
                                               const FormatBody& formatBody = {},
                                               std::int64_t assistantNumber = 0);

        static std::string FormatLine(std::string text, std::int64_t unixSeconds,
                                      std::int64_t messageId, bool assistant = false);

        // 估算历史正文的总字节数，用于控制提示长度
        static std::size_t EstimateBytes(const std::vector<ChatMessage>& messages);
    };
}
