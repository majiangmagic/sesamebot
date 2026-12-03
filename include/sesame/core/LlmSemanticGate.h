#pragma once

#include <memory>
#include <string>

#include "sesame/contract/ILlmClient.h"
#include "sesame/core/ISemanticGate.h"
#include "sesame/logging/Logger.h"

namespace sesame
{
    class ModelProviders;
    // 基于模型的语义门：用一次短判定替代关键词匹配，判定失败一律按不响应处理
    class LlmSemanticGate final : public ISemanticGate
    {
    public:
        // 以模型客户端与日志器构造语义门
        LlmSemanticGate(ILlmClient& client, std::shared_ptr<ILogger> logger,
                        const ModelProviders* models = nullptr);

        // 判断这条消息是否指向机器人
        SemanticVerdict Judge(const GateMessage& message) override;

        // 设置判定超时秒数
        void SetTimeoutSeconds(std::size_t seconds);

        // 返回判定超时秒数
        std::size_t GetTimeoutSeconds() const;

    private:
        // 构造判定提示词
        static std::string BuildPrompt(const GateMessage& message);

        // 从模型回复中解析 YES/NO，无法判断时返回未判定
        static SemanticVerdict ParseVerdict(const std::string& reply);

        // 模型客户端引用
        ILlmClient& m_client;
        const ModelProviders* m_models;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 判定超时秒数，仅在日志与后续扩展中使用
        std::size_t m_timeoutSeconds = 8;
    };
}
