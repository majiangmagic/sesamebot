#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "sesame/config/ConfigManager.h"
#include "sesame/contract/ILlmClient.h"
#include "sesame/llm/LlmTypes.h"
#include "sesame/logging/Logger.h"
#include "sesame/tools/ITool.h"

namespace sesame
{
    class ModelProviders;
    class PluginHost;
    struct ModelRouting;
    // 一次 Agent 循环的最终结果
    class AgentResult
    {
    public:
        // 是否正常结束
        bool succeeded = false;
        // 模型的最终正文
        std::string finalText;
        // 失败原因，成功时为空
        std::string failureReason;
        // 实际消耗的步数
        std::size_t steps = 0;
        // 执行的工具调用次数
        std::size_t toolCallCount = 0;
        // 输入 token 合计
        std::int64_t promptTokens = 0;
        // 输出 token 合计
        std::int64_t completionTokens = 0;
        // 本轮是否被模型主动放弃（stay_silent）
        bool silent = false;
    };

    // Agent 循环，负责模型与工具之间的多步协作
    class AgentLoop
    {
    public:
        // 以模型客户端、工具表、配置与日志器构造循环
        AgentLoop(ILlmClient& client,
                  ToolRegistry& tools,
                  RuntimeConfig config,
                  std::shared_ptr<ILogger> logger,
                  const ModelProviders* models = nullptr,
                  const PluginHost* plugins = nullptr);

        // 执行一次完整循环，返回最终文本或失败原因
        AgentResult Run(const ToolContext& context,
                        const std::string& systemPrompt,
                        const std::vector<ChatMessage>& history,
                        const std::string& userText);

        // 导出当前工具定义，供模型选择
        std::vector<ToolDefinition> BuildToolDefinitions() const;

        // 设置额外提示，每轮追加到系统提示之后，用于告知模型有哪些可用能力
        void SetExtraHints(std::vector<std::string> hints);

        // 返回当前额外提示
        const std::vector<std::string>& GetExtraHints() const;

        // 设置动态提示提供者，每轮按上下文现算
        void SetDynamicHintProvider(
            std::function<std::vector<std::string>(const ToolContext&)> provider);

        // 设置用户消息级提示提供者，内容追加在本轮用户消息末尾
        void SetUserHintProvider(
            std::function<std::vector<std::string>(const ToolContext&)> provider);

    private:
        // 执行单个工具调用并返回回灌消息
        std::vector<ChatMessage> ExecuteToolCall(const ToolContext& context,
                                                 const ToolCall& call,
                                                 const ModelRouting& routing);

        // 组装回灌给模型的工具消息文本：失败时钉一句"没数据、别编"
        static std::string BuildToolMessageText(const ToolResult& result);

        // 模型客户端引用
        ILlmClient& m_client;
        const ModelProviders* m_models;
        const PluginHost* m_plugins;

        // 工具注册表引用
        ToolRegistry& m_tools;

        // 运行时配置
        RuntimeConfig m_config;

        // 每轮追加到系统提示之后的额外说明
        std::vector<std::string> m_extraHints;

        // 动态提示提供者
        std::function<std::vector<std::string>(const ToolContext&)> m_dynamicHintProvider;

        // 用户消息级提示提供者
        std::function<std::vector<std::string>(const ToolContext&)> m_userHintProvider;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 默认非并行安全的工具共用此锁，避免并发调用插件内部状态
        std::mutex m_nonParallelToolMutex;
    };

    // 系统提示构造器，负责产出人设与行为约束文本
    class PromptBuilder
    {
    public:
        // 以人设正文与补充规则构造提示器
        PromptBuilder(std::string personaText, std::string extraRules);

        // 返回完整系统提示
        std::string BuildSystemPrompt() const;

    private:
        // 人设正文
        std::string m_personaText;

        // 补充规则，例如禁止复述内部机制
        std::string m_extraRules;
    };
}
