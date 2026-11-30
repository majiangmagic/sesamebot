#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "sesame/api/BotTypes.h"

namespace sesame
{
    class IMessageSender;

    // 工具执行上下文，携带本次调用所属的会话与引用信息
    class ToolContext
    {
    public:
        // 默认构造表示无目标上下文
        ToolContext() = default;

        // 以目标会话与可选引用消息编号构造上下文
        ToolContext(MessageTarget target, std::int64_t replyToMessageId)
            : m_target(std::move(target)), m_replyToMessageId(replyToMessageId)
        {
        }

        // 返回消息目标
        const MessageTarget& GetTarget() const
        {
            return m_target;
        }

        // 返回被引用消息编号，0 表示不引用
        std::int64_t GetReplyToMessageId() const
        {
            return m_replyToMessageId;
        }

        // 设置被引用消息编号
        void SetReplyToMessageId(std::int64_t messageId)
        {
            m_replyToMessageId = messageId;
        }

        // 标记本轮不再说话，供 stay_silent 工具使用
        void MarkSilent() const
        {
            m_silent = true;
        }

        // 返回本轮是否已被标记为沉默
        bool IsSilent() const
        {
            return m_silent;
        }

        // 设置本轮发言者编号，供动态提示使用
        void SetSenderNumber(std::int64_t senderNumber)
        {
            m_senderNumber = senderNumber;
        }

        // 返回本轮发言者编号
        std::int64_t GetSenderNumber() const
        {
            return m_senderNumber;
        }

        void SetSenderName(std::string name)
        {
            m_senderName = std::move(name);
        }

        const std::string& GetSenderName() const
        {
            return m_senderName;
        }

        // 设置机器人自己的编号
        void SetSelfNumber(std::int64_t selfNumber)
        {
            m_selfNumber = selfNumber;
        }

        // 返回机器人自己的编号
        std::int64_t GetSelfNumber() const
        {
            return m_selfNumber;
        }

        void SetInputImages(std::vector<std::string> images)
        {
            m_inputImages = std::move(images);
        }

        const std::vector<std::string>& GetInputImages() const
        {
            return m_inputImages;
        }

        std::vector<std::string>& TurnValues(const std::string& key) const
        {
            return m_turnValues[key];
        }

        std::vector<std::string>& DeferredReplies(const std::string& key) const
        {
            return m_deferredReplies[key];
        }

        const std::map<std::string, std::vector<std::string>>& GetDeferredReplies() const
        {
            return m_deferredReplies;
        }

        // 无结果时走普通文本发送，发送失败则原样返回给宿主。
        using ReplyHandler = std::function<std::optional<bool>(
            IMessageSender&, const MessageTarget&, const std::string&, std::int64_t)>;

        void SetReplyHandler(ReplyHandler handler) const
        {
            m_replyHandler = std::move(handler);
        }

        const ReplyHandler& GetReplyHandler() const
        {
            return m_replyHandler;
        }

    private:
        // 消息目标
        MessageTarget m_target;

        // 被引用消息编号
        std::int64_t m_replyToMessageId = 0;

        // 是否放弃本轮发言，允许工具在常量上下文里修改
        mutable bool m_silent = false;

        // 本轮发言者编号
        std::int64_t m_senderNumber = 0;
        std::string m_senderName;

        // 机器人自己的编号
        std::int64_t m_selfNumber = 0;

        std::vector<std::string> m_inputImages;
        mutable std::map<std::string, std::vector<std::string>> m_turnValues;
        mutable std::map<std::string, std::vector<std::string>> m_deferredReplies;
        mutable ReplyHandler m_replyHandler;
    };

    // 工具执行结果，内容会作为工具消息回灌给模型
    class ToolResult
    {
    public:
        // 以成功标志与回灌文本构造结果
        ToolResult(bool succeeded, std::string content)
            : m_succeeded(succeeded), m_content(std::move(content))
        {
        }

        // 返回是否成功
        bool IsSucceeded() const
        {
            return m_succeeded;
        }

        // 返回回灌给模型的文本
        const std::string& GetContent() const
        {
            return m_content;
        }

        // 追加一张要交给模型看的图片
        void AddImageUrl(const std::string& url)
        {
            if (!url.empty())
            {
                m_imageUrls.push_back(url);
            }
        }

        // 返回随结果一并交给模型的图片
        const std::vector<std::string>& GetImageUrls() const
        {
            return m_imageUrls;
        }

        // 判断结果是否携带图片
        bool HasImages() const
        {
            return !m_imageUrls.empty();
        }

        // 构造一个成功结果
        static ToolResult Success(std::string content)
        {
            return ToolResult(true, std::move(content));
        }

        // 构造一个失败结果
        static ToolResult Failure(std::string content)
        {
            return ToolResult(false, std::move(content));
        }

    private:
        // 是否成功
        bool m_succeeded;

        // 回灌文本
        std::string m_content;

        // 随结果一并交给模型查看的图片地址
        std::vector<std::string> m_imageUrls;
    };

    // 工具接口，模型通过名称与参数调用，实现类各自决定行为
    class ITool
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~ITool() = default;

        // 返回工具名，必须全局唯一
        virtual const std::string& GetName() const = 0;

        // 返回面向模型的描述，说明何时该用、何时不该用
        virtual const std::string& GetDescription() const = 0;

        // 返回参数 JSON Schema 文本
        virtual const std::string& GetParametersJson() const = 0;

        // 在给定上下文下执行工具，参数为模型给出的 JSON 文本
        virtual ToolResult Execute(const ToolContext& context,
                                   const std::string& argumentsJson) = 0;

        // 返回该工具是否允许并行执行，默认不允许以保证安全
        virtual bool IsParallelSafe() const
        {
            return false;
        }
    };

    // 工具注册表，负责登记、查找与导出定义
    class ToolRegistry
    {
    public:
        // 默认构造空注册表
        ToolRegistry() = default;

        // 注册一个工具，重名时后者覆盖前者
        void Register(ITool* tool);

        // 注销一个工具，插件卸载时使用
        void Unregister(ITool* tool);

        // 按名称查找工具，未注册时返回空指针
        ITool* Find(const std::string& name) const;

        // 返回全部已注册工具
        const std::vector<ITool*>& GetTools() const;

        // 返回当前工具数量
        std::size_t GetCount() const;

        // 判断是否已注册同名工具
        bool Contains(const std::string& name) const;

    private:
        // 已注册工具列表，保持注册顺序
        std::vector<ITool*> m_tools;
    };
}
