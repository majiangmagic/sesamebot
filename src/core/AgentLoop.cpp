#include "sesame/core/AgentLoop.h"
#include "sesame/core/MessageSender.h"
#include "sesame/llm/ModelProviders.h"
#include "sesame/plugin/PluginHost.h"

namespace sesame
{
    namespace
    {
        // 历史来源不止一处（群消息、主动发言等），模型端却对序列有硬性要求：
        // assistant 必须紧跟 user，序列也不能以 assistant 开头。
        // 这里做最后一道规范化：丢掉还没有 user 打头的 assistant 与连续的 assistant，
        // 避免整轮请求因为历史形态被判 400 而白白失败
        std::vector<ChatMessage> SanitizeHistory(const std::vector<ChatMessage>& history)
        {
            std::vector<ChatMessage> sanitized;
            sanitized.reserve(history.size());

            for (const ChatMessage& message : history)
            {
                if (message.GetRole() == MessageRole::Assistant)
                {
                    if (sanitized.empty() ||
                        sanitized.back().GetRole() == MessageRole::Assistant)
                    {
                        continue;
                    }
                }

                sanitized.push_back(message);
            }

            return sanitized;
        }
    }

    std::string AgentLoop::BuildToolMessageText(const ToolResult& result)
    {
        // 成功时原样回灌，不做任何改写
        if (result.IsSucceeded())
        {
            return result.GetContent();
        }

        // 失败时必须把"没有数据"说死在消息里：
        // 否则模型很容易把"这次没取到"叙述成"我看到了什么"，凭空编造榜单一类内容
        return "[工具调用失败，本轮没有取到任何数据] " + result.GetContent() +
               "\n这条失败只说明没拿到数据，不要凭印象补内容；"
               "要么换个工具或参数再试，要么如实告诉用户这次没取到。";
    }

    AgentLoop::AgentLoop(ILlmClient& client,
                         ToolRegistry& tools,
                         RuntimeConfig config,
                         std::shared_ptr<ILogger> logger, const ModelProviders* models,
                         const PluginHost* plugins)
        : m_client(client), m_models(models), m_plugins(plugins), m_tools(tools),
          m_config(std::move(config)), m_logger(std::move(logger))
    {
    }

    std::vector<ToolDefinition> AgentLoop::BuildToolDefinitions() const
    {
        std::vector<ToolDefinition> definitions;
        definitions.reserve(m_tools.GetTools().size());

        for (ITool* tool : m_tools.GetTools())
        {
            if (tool == nullptr)
            {
                continue;
            }
            definitions.emplace_back(tool->GetName(),
                                     tool->GetDescription(),
                                     tool->GetParametersJson());
        }
        return definitions;
    }

    std::vector<ChatMessage> AgentLoop::ExecuteToolCall(const ToolContext& context,
                                                        const ToolCall& call,
                                                        const ModelRouting& routing)
    {
        ITool* tool = m_tools.Find(call.GetName());

        const auto started = std::chrono::steady_clock::now();
        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "agent", "starting tool " + call.GetName() +
                            " session=" + context.GetTarget().ToSessionId());
        }
        ToolResult result = ToolResult::Failure(
            "unknown tool: " + call.GetName() + ", available tools are listed in the schema");
        if (tool != nullptr)
        {
            try
            {
                std::unique_lock<std::mutex> toolLock(m_nonParallelToolMutex, std::defer_lock);
                if (!tool->IsParallelSafe())
                {
                    toolLock.lock();
                }
                result = tool->Execute(context, call.GetArgumentsJson());
            }
            catch (const std::exception& error)
            {
                result = ToolResult::Failure(std::string("tool threw exception: ") + error.what());
            }
            catch (...)
            {
                result = ToolResult::Failure("tool threw unknown exception");
            }
        }

        if (m_logger)
        {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started).count();
            m_logger->Write(result.IsSucceeded() ? LogLevel::Info : LogLevel::Warn,
                            "agent",
                            "tool " + call.GetName() +
                                " ok=" + std::string(result.IsSucceeded() ? "true" : "false") +
                                " resultBytes=" + std::to_string(result.GetContent().size()) +
                                " elapsedMs=" + std::to_string(elapsed) +
                                " session=" + context.GetTarget().ToSessionId());
        }

        ChatMessage toolMessage(MessageRole::Tool, BuildToolMessageText(result));
        toolMessage.SetToolCallId(call.GetId());

        std::vector<ChatMessage> produced;
        produced.push_back(std::move(toolMessage));

        // 工具图片由单独的 user 消息承载，等同批 tool 结果写完后再追加。
        if (result.HasImages())
        {
            ChatMessage imageMessage(MessageRole::User,
                                     "以下是工具返回的图片，请据此判断：");
            for (const std::string& url : result.GetImageUrls())
            {
                imageMessage.AddImageUrl(url);
            }
            const auto imageModel = routing.ForPlugin(
                tool && m_plugins ? m_plugins->GetToolOwner(tool) : std::string(), true);
            if (!imageModel || imageModel == routing.chat)
            {
                produced.push_back(std::move(imageMessage));
            }
            else
            {
                std::vector<ChatMessage> visualMessages;
                visualMessages.emplace_back(MessageRole::System,
                    "根据图片说明真实可见的内容。按图片顺序保留编号和关键信息。");
                ChatMessage visualInput(MessageRole::User, result.GetContent());
                for (const auto& url : result.GetImageUrls()) visualInput.AddImageUrl(url);
                visualMessages.push_back(std::move(visualInput));
                LlmOptions options;
                options.enableTools = false;
                options.maxOutputTokens = 1500;
                const auto description = imageModel->Chat(visualMessages, {}, options);
                const auto& text = description.content;
                ChatMessage described(MessageRole::Tool, produced.front().GetContent() +
                    (description.succeeded && !text.empty() ? "\n视觉模型描述：\n" + text :
                     "\n视觉模型未返回有效描述，无法判断画面。"));
                described.SetToolCallId(call.GetId());
                produced.front() = std::move(described);
                if ((!description.succeeded || text.empty()) && m_logger)
                    m_logger->Write(LogLevel::Warn, "agent",
                                    "visual model failed for tool " + call.GetName());
            }
        }

        return produced;
    }

    void AgentLoop::SetExtraHints(std::vector<std::string> hints)
    {
        m_extraHints = std::move(hints);
    }

    const std::vector<std::string>& AgentLoop::GetExtraHints() const
    {
        return m_extraHints;
    }

    void AgentLoop::SetDynamicHintProvider(
        std::function<std::vector<std::string>(const ToolContext&)> provider)
    {
        m_dynamicHintProvider = std::move(provider);
    }

    void AgentLoop::SetUserHintProvider(
        std::function<std::vector<std::string>(const ToolContext&)> provider)
    {
        m_userHintProvider = std::move(provider);
    }

    AgentResult AgentLoop::Run(const ToolContext& context,
                               const std::string& systemPrompt,
                               const std::vector<ChatMessage>& history,
                               const std::string& userText)
    {
        AgentResult result;
        const auto routing = m_models ? m_models->Snapshot() : ModelRouting{};
        auto& client = routing.chat ? *routing.chat : m_client;

        // 组装初始消息序列：系统提示 + 历史 + 本次输入
        std::vector<ChatMessage> messages;
        messages.reserve(history.size() + 2);

        // 插件登记的每轮提示追加到系统提示末尾，让模型知道这些能力可用
        std::string effectivePrompt = systemPrompt;
        if (!m_extraHints.empty())
        {
            effectivePrompt += "\n\n## 可用能力提示\n";
            for (const std::string& hint : m_extraHints)
            {
                effectivePrompt += "- " + hint + "\n";
            }
        }

        // 动态提示按本轮上下文现算，例如"当前发言者是谁、跟它什么关系"
        if (m_dynamicHintProvider)
        {
            const std::vector<std::string> dynamicHints = m_dynamicHintProvider(context);
            if (!dynamicHints.empty())
            {
                effectivePrompt += "\n## 本轮上下文\n";
                for (const std::string& hint : dynamicHints)
                {
                    effectivePrompt += "- " + hint + "\n";
                }
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Debug, "agent",
                                    "injected " + std::to_string(dynamicHints.size()) +
                                        " dynamic hint(s), promptBytes=" +
                                        std::to_string(effectivePrompt.size()));
                }
            }
        }

        messages.emplace_back(MessageRole::System, effectivePrompt);
        const std::vector<ChatMessage> safeHistory = SanitizeHistory(history);
        for (const ChatMessage& message : safeHistory)
        {
            messages.push_back(message);
        }
        // 用户消息级提示追加在正文之后：距模型输出最近，对"这轮先试试某工具"最有效
        std::string effectiveUserText = userText;
        if (m_userHintProvider)
        {
            const std::vector<std::string> userHints = m_userHintProvider(context);
            for (const std::string& hint : userHints)
            {
                effectiveUserText += "\n\n" + hint;
            }
            if (!userHints.empty() && m_logger)
            {
                m_logger->Write(LogLevel::Debug, "agent",
                                "injected " + std::to_string(userHints.size()) +
                                    " user hint(s)");
            }
        }
        messages.emplace_back(MessageRole::User, effectiveUserText);

        const std::vector<ToolDefinition> tools = BuildToolDefinitions();

        LlmOptions options;
        options.enableTools = true;
        options.temperature = 0.7;

        const std::size_t maxSteps = m_config.maxAgentSteps == 0 ? 1 : m_config.maxAgentSteps;

        for (std::size_t step = 0; step < maxSteps; ++step)
        {
            result.steps = step + 1;

            ChatResponse response = client.Chat(messages, tools, options);
            result.promptTokens += response.promptTokens;
            result.completionTokens += response.completionTokens;

            if (!response.succeeded)
            {
                result.succeeded = false;
                result.failureReason = response.failureReason;
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Error, "agent",
                                    "step " + std::to_string(step + 1) +
                                        " llm failed: " + response.failureReason);
                }
                return result;
            }

            // 没有工具调用说明模型给出终稿
            if (!response.HasToolCalls())
            {
                result.succeeded = true;
                result.finalText = StripMentionEcho(context, StripContextMarkers(response.content));
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Info, "agent",
                                    "finished in " + std::to_string(result.steps) +
                                        " step(s), toolCalls=" +
                                        std::to_string(result.toolCallCount) +
                                        ", replyBytes=" +
                                        std::to_string(result.finalText.size()));
                }
                return result;
            }

            // 把助手消息（含工具调用）写回序列，保持协议正确
            ChatMessage assistantMessage(MessageRole::Assistant, response.content);
            for (const ToolCall& call : response.toolCalls)
            {
                assistantMessage.AddToolCall(call);
            }
            messages.push_back(assistantMessage);

            // 同批 tool 结果必须紧跟 assistant，图片等所有结果写完再回灌。
            std::vector<ChatMessage> imageMessages;
            for (const ToolCall& call : response.toolCalls)
            {
                for (ChatMessage& produced : ExecuteToolCall(context, call, routing))
                {
                    if (produced.GetRole() == MessageRole::Tool)
                    {
                        messages.push_back(std::move(produced));
                    }
                    else
                    {
                        imageMessages.push_back(std::move(produced));
                    }
                }
                ++result.toolCallCount;

                // 模型选择不接话时立即停止，不再继续调用模型
                if (context.IsSilent())
                {
                    break;
                }
            }

            // 沉默不是失败：正常结束，但正文留空，由上层决定不发送
            if (context.IsSilent())
            {
                result.succeeded = true;
                result.silent = true;
                result.finalText.clear();
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Info, "agent",
                                    "model chose to stay silent after " +
                                        std::to_string(result.toolCallCount) + " tool call(s)");
                }
                return result;
            }

            for (ChatMessage& imageMessage : imageMessages)
            {
                messages.push_back(std::move(imageMessage));
            }
        }

        result.succeeded = false;
        result.failureReason =
            "max agent steps reached without final answer (" +
            std::to_string(maxSteps) + " steps)";
        if (m_logger)
        {
            m_logger->Write(LogLevel::Warn, "agent", result.failureReason);
        }
        return result;
    }

    PromptBuilder::PromptBuilder(std::string personaText, std::string extraRules)
        : m_personaText(std::move(personaText)), m_extraRules(std::move(extraRules))
    {
    }

    std::string PromptBuilder::BuildSystemPrompt() const
    {
        std::string prompt = m_personaText;
        if (!m_extraRules.empty())
        {
            prompt += "\n\n";
            prompt += m_extraRules;
        }
        return prompt;
    }
}
