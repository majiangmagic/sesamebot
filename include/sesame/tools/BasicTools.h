#pragma once

#include <memory>
#include <string>

#include "sesame/core/MessageSender.h"
#include "sesame/logging/Logger.h"
#include "sesame/tools/ITool.h"

namespace sesame
{
    // 把一段文本发送到当前会话，用于主动补充说明或分段发送
    class SendTextTool final : public ITool
    {
    public:
        // 以消息发送器与日志器构造工具
        SendTextTool(IMessageSender& sender, std::shared_ptr<ILogger> logger);

        // 返回工具名
        const std::string& GetName() const override;

        // 返回面向模型的描述
        const std::string& GetDescription() const override;

        // 返回参数 JSON Schema
        const std::string& GetParametersJson() const override;

        // 执行发送
        ToolResult Execute(const ToolContext& context,
                           const std::string& argumentsJson) override;

    private:
        // 消息发送器引用
        IMessageSender& m_sender;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 工具名缓存
        std::string m_name;

        // 工具描述缓存
        std::string m_description;

        // 参数 Schema 缓存
        std::string m_parametersJson;
    };

    // 返回当前本地时间，无副作用，用于验证工具循环与提供时间信息
    class GetTimeTool final : public ITool
    {
    public:
        // 构造不需要外部依赖
        GetTimeTool();

        // 返回工具名
        const std::string& GetName() const override;

        // 返回面向模型的描述
        const std::string& GetDescription() const override;

        // 返回参数 JSON Schema
        const std::string& GetParametersJson() const override;

        // 返回格式化后的当前时间
        ToolResult Execute(const ToolContext& context,
                           const std::string& argumentsJson) override;

        // 该工具无副作用，允许并行
        bool IsParallelSafe() const override;

    private:
        // 工具名缓存
        std::string m_name;

        // 工具描述缓存
        std::string m_description;

        // 参数 Schema 缓存
        std::string m_parametersJson;
    };
    // 艾特一个人并对他说一句话，用于呼唤、提醒或把问题递过去
    class MentionTool final : public ITool
    {
    public:
        // 以消息发送器构造工具
        explicit MentionTool(IMessageSender& sender);

        // 返回工具名
        const std::string& GetName() const override;

        // 返回面向模型的描述
        const std::string& GetDescription() const override;

        // 返回参数 JSON Schema
        const std::string& GetParametersJson() const override;

        // 执行艾特
        ToolResult Execute(const ToolContext& context,
                           const std::string& argumentsJson) override;

    private:
        // 消息发送器引用
        IMessageSender& m_sender;

        // 工具名缓存
        std::string m_name;

        // 工具描述缓存
        std::string m_description;

        // 参数 Schema 缓存
        std::string m_parametersJson;
    };
    // 引用某条消息回复，用于明确对话指向
    class ReplyTool final : public ITool
    {
    public:
        // 以消息发送器构造工具
        explicit ReplyTool(IMessageSender& sender);

        // 返回工具名
        const std::string& GetName() const override;

        // 返回面向模型的描述
        const std::string& GetDescription() const override;

        // 返回参数 JSON Schema
        const std::string& GetParametersJson() const override;

        // 执行引用回复
        ToolResult Execute(const ToolContext& context,
                           const std::string& argumentsJson) override;

    private:
        // 消息发送器引用
        IMessageSender& m_sender;

        // 工具名缓存
        std::string m_name;

        // 工具描述缓存
        std::string m_description;

        // 参数 Schema 缓存
        std::string m_parametersJson;
    };
}