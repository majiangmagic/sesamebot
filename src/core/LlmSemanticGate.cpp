#include "sesame/core/LlmSemanticGate.h"
#include "sesame/llm/ModelProviders.h"

#include <algorithm>
#include <cctype>

namespace sesame
{
    namespace
    {
        // 语义门使用的系统提示，明确禁止扮演角色
        const char* GATE_SYSTEM_PROMPT =
            "You are a chat routing classifier. "
            "You never role-play and never write user-facing replies. "
            "You decide whether the newest group message expects the assistant to respond. "
            "Consider: if the assistant just asked for or mentioned an image, a following "
            "image-only message is a reply to the assistant. "
            "A random image from other members is usually NOT addressed to the assistant. "
            "Answer with exactly one token: YES or NO.";

        // 把文本转成大写，便于匹配 YES/NO
        std::string ToUpper(const std::string& text)
        {
            std::string result = text;
            std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) {
                return static_cast<char>(std::toupper(character));
            });
            return result;
        }
    }

    LlmSemanticGate::LlmSemanticGate(ILlmClient& client, std::shared_ptr<ILogger> logger,
                                     const ModelProviders* models)
        : m_client(client), m_models(models), m_logger(std::move(logger))
    {
    }

    void LlmSemanticGate::SetTimeoutSeconds(std::size_t seconds)
    {
        m_timeoutSeconds = seconds == 0 ? 1 : seconds;
    }

    std::size_t LlmSemanticGate::GetTimeoutSeconds() const
    {
        return m_timeoutSeconds;
    }

    std::string LlmSemanticGate::BuildPrompt(const GateMessage& message)
    {
        std::string prompt;

        if (!message.botLastMessage.empty())
        {
            prompt += "Last message from the bot:\n";
            prompt += message.botLastMessage;
            prompt += "\n\n";
        }

        prompt += "Newest message in the group:\n";
        if (!message.text.empty())
        {
            prompt += message.text;
        }
        if (message.containsImage)
        {
            if (!message.text.empty())
            {
                prompt += "\n";
            }
            prompt += "[this message contains " + std::to_string(message.imageCount) +
                      " image(s)]";
        }
        prompt += "\n\n";
        prompt +=
            "Question: does this newest message expect the bot to answer? "
            "Weigh the conversation with the bot's last message.\n"
            "Answer NO when:\n"
            "- the bot has already answered this same thing and the newest message adds no "
            "new question or new content (a bare acknowledgement, an empty message, a repeat);\n"
            "- the newest message is an unrelated image or chatter from someone else.\n"
            "Answer YES when:\n"
            "- it asks something new, or corrects earlier information;\n"
            "- it sends an image right after the bot asked for one or talked about images.\n"
            "Answer YES or NO only.";

        return prompt;
    }

    SemanticVerdict LlmSemanticGate::ParseVerdict(const std::string& reply)
    {
        SemanticVerdict verdict;

        const std::string upper = ToUpper(reply);
        const std::size_t yesPosition = upper.find("YES");
        const std::size_t noPosition = upper.find("NO");

        // 两个都出现时以先出现的为准，避免把 "NO, not yes" 误判为 YES
        if (yesPosition != std::string::npos &&
            (noPosition == std::string::npos || yesPosition < noPosition))
        {
            verdict.addressedToBot = true;
            verdict.evaluated = true;
            return verdict;
        }

        if (noPosition != std::string::npos)
        {
            verdict.addressedToBot = false;
            verdict.evaluated = true;
            return verdict;
        }

        verdict.evaluated = false;
        verdict.failureReason = "reply contains neither YES nor NO";
        return verdict;
    }

    SemanticVerdict LlmSemanticGate::Judge(const GateMessage& message)
    {
        SemanticVerdict verdict;

        // 既无文本也无图片时没有任何可判内容
        if (message.text.empty() && !message.containsImage)
        {
            verdict.evaluated = false;
            verdict.failureReason = "empty message";
            return verdict;
        }

        std::vector<ChatMessage> messages;
        messages.emplace_back(MessageRole::System, GATE_SYSTEM_PROMPT);
        messages.emplace_back(MessageRole::User, BuildPrompt(message));

        LlmOptions options;
        options.enableTools = false;
        // 推理型模型会先写 reasoning，预算过小会让 content 为空、判定失效，
        // 这里留足余量，靠解析 YES/NO 取结论而不是靠 token 上限截断
        options.maxOutputTokens = 256;
        options.temperature = 0.0;

        const auto routing = m_models ? m_models->Snapshot() : ModelRouting{};
        if (m_models && !routing.chatReady) return {};
        const ChatResponse response =
            (routing.chat ? *routing.chat : m_client).Chat(messages, {}, options);
        if (!response.succeeded)
        {
            verdict.evaluated = false;
            verdict.failureReason = response.failureReason;
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "gate",
                                "semantic gate call failed: " + response.failureReason);
            }
            return verdict;
        }

        verdict = ParseVerdict(response.content);
        if (m_logger)
        {
            // 回复为空时记录 token 用量，便于判断是否被推理部分占满
            m_logger->Write(LogLevel::Debug, "gate",
                            "gate verdict addressed=" +
                                std::string(verdict.addressedToBot ? "yes" : "no") +
                                " evaluated=" + std::string(verdict.evaluated ? "yes" : "no") +
                                " completionTokens=" +
                                std::to_string(response.completionTokens) +
                                " reply=[" + response.content + "]");
        }
        return verdict;
    }
}
