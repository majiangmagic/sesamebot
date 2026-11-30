#include "sesame/llm/LlmTypes.h"

namespace sesame
{
    ToolCall::ToolCall(std::string id, std::string name, std::string argumentsJson)
        : m_id(std::move(id)),
          m_name(std::move(name)),
          m_argumentsJson(std::move(argumentsJson))
    {
    }

    const std::string& ToolCall::GetId() const
    {
        return m_id;
    }

    const std::string& ToolCall::GetName() const
    {
        return m_name;
    }

    const std::string& ToolCall::GetArgumentsJson() const
    {
        return m_argumentsJson;
    }

    ChatMessage::ChatMessage(MessageRole role, std::string content)
        : m_role(role), m_content(std::move(content))
    {
    }

    MessageRole ChatMessage::GetRole() const
    {
        return m_role;
    }

    const std::string& ChatMessage::GetContent() const
    {
        return m_content;
    }

    void ChatMessage::AddToolCall(ToolCall call)
    {
        m_toolCalls.push_back(std::move(call));
    }

    const std::vector<ToolCall>& ChatMessage::GetToolCalls() const
    {
        return m_toolCalls;
    }

    void ChatMessage::SetToolCallId(const std::string& callId)
    {
        m_toolCallId = callId;
    }

    const std::string& ChatMessage::GetToolCallId() const
    {
        return m_toolCallId;
    }

    void ChatMessage::AddImageUrl(const std::string& url)
    {
        if (!url.empty())
        {
            m_imageUrls.push_back(url);
        }
    }

    const std::vector<std::string>& ChatMessage::GetImageUrls() const
    {
        return m_imageUrls;
    }

    bool ChatMessage::HasImages() const
    {
        return !m_imageUrls.empty();
    }

    ToolDefinition::ToolDefinition(std::string name,
                                   std::string description,
                                   std::string parametersJson)
        : m_name(std::move(name)),
          m_description(std::move(description)),
          m_parametersJson(std::move(parametersJson))
    {
    }

    const std::string& ToolDefinition::GetName() const
    {
        return m_name;
    }

    const std::string& ToolDefinition::GetDescription() const
    {
        return m_description;
    }

    const std::string& ToolDefinition::GetParametersJson() const
    {
        return m_parametersJson;
    }

    bool ChatResponse::HasToolCalls() const
    {
        return !toolCalls.empty();
    }
}
