#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sesame
{
    // 对话消息的角色，与 OpenAI 兼容接口一致
    enum class MessageRole
    {
        // 系统提示，定义人设与规则
        System,
        // 用户输入
        User,
        // 模型输出
        Assistant,
        // 工具执行结果回灌
        Tool
    };

    // 一次工具调用请求，由模型发起
    class ToolCall
    {
    public:
        // 默认构造表示空调用
        ToolCall() = default;

        // 以调用标识、工具名与参数 JSON 构造调用
        ToolCall(std::string id, std::string name, std::string argumentsJson);

        // 返回调用标识，用于回灌结果时对应
        const std::string& GetId() const;

        // 返回工具名
        const std::string& GetName() const;

        // 返回参数 JSON 文本
        const std::string& GetArgumentsJson() const;

    private:
        // 调用标识
        std::string m_id;

        // 工具名
        std::string m_name;

        // 参数 JSON 文本
        std::string m_argumentsJson;
    };

    // 一条对话消息，可携带工具调用或工具结果
    class ChatMessage
    {
    public:
        // 以角色与正文构造消息
        ChatMessage(MessageRole role, std::string content);

        // 返回角色
        MessageRole GetRole() const;

        // 返回正文
        const std::string& GetContent() const;

        // 追加一个模型发起的工具调用
        void AddToolCall(ToolCall call);

        // 返回全部工具调用
        const std::vector<ToolCall>& GetToolCalls() const;

        // 工具结果消息使用，记录对应的调用标识
        void SetToolCallId(const std::string& callId);

        // 返回对应的调用标识
        const std::string& GetToolCallId() const;

        // 追加一张图片的地址，支持 http(s) 与 data URI
        void AddImageUrl(const std::string& url);

        // 返回本条消息携带的图片地址
        const std::vector<std::string>& GetImageUrls() const;

        // 判断消息是否携带图片
        bool HasImages() const;

    private:
        // 角色
        MessageRole m_role;

        // 正文
        std::string m_content;

        // 模型发起的工具调用列表
        std::vector<ToolCall> m_toolCalls;

        // 工具结果对应的调用标识
        std::string m_toolCallId;

        // 消息携带的图片地址，多模态输入使用
        std::vector<std::string> m_imageUrls;
    };

    // 一份工具定义，供模型选择调用
    class ToolDefinition
    {
    public:
        // 以名称、描述与参数 JSON Schema 构造定义
        ToolDefinition(std::string name, std::string description, std::string parametersJson);

        // 返回工具名
        const std::string& GetName() const;

        // 返回面向模型的描述
        const std::string& GetDescription() const;

        // 返回参数 JSON Schema 文本
        const std::string& GetParametersJson() const;

    private:
        // 工具名
        std::string m_name;

        // 面向模型的描述
        std::string m_description;

        // 参数 JSON Schema 文本
        std::string m_parametersJson;
    };

    // 一次模型调用的可调参数
    class LlmOptions
    {
    public:
        // 是否启用工具调用
        bool enableTools = true;
        // 最大输出 token 数，0 表示交给服务端默认
        int maxOutputTokens = 0;
        // 采样温度，负值表示使用服务端默认
        double temperature = -1.0;
        std::string model;
    };

    // 一次模型调用的结果，保留正文与工具调用两部分
    class ChatResponse
    {
    public:
        // 请求是否成功
        bool succeeded = false;
        // 失败原因，成功时为空
        std::string failureReason;
        // 模型正文，可能为空
        std::string content;
        // 模型要求的工具调用
        std::vector<ToolCall> toolCalls;
        // 输入 token 数
        std::int64_t promptTokens = 0;
        // 输出 token 数
        std::int64_t completionTokens = 0;

        // 判断本次回复是否要求执行工具
        bool HasToolCalls() const;
    };
}
