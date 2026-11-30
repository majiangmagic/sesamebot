#pragma once

#include <string>
#include <vector>

#include "sesame/llm/LlmTypes.h"

namespace sesame
{
    // 模型客户端接口，上层只依赖它，不感知具体服务商
    class ILlmClient
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~ILlmClient() = default;

        // 发起一次对话请求并返回结果，失败时带失败原因
        virtual ChatResponse Chat(const std::vector<ChatMessage>& messages,
                                  const std::vector<ToolDefinition>& tools,
                                  const LlmOptions& options) = 0;

        // 返回当前使用的模型名
        virtual const std::string& GetModelName() const = 0;
    };
}
