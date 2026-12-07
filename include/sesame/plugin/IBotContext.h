#pragma once

#include <functional>
#include <string>
#include <vector>

#include "sesame/contract/IHttpClient.h"
#include "sesame/api/InboundEvent.h"
#include "sesame/core/IScheduler.h"
#include "sesame/logging/Logger.h"
#include "sesame/tools/ITool.h"
#include "sesame/storage/IDatabase.h"
#include "sesame/webui/HttpServer.h"

namespace sesame
{
    // 宿主交付给插件的全部能力入口，插件只能通过它触及宿主内部
    class IBotContext
    {
    public:
        // 虚析构，允许宿主实现自由扩展
        virtual ~IBotContext() = default;

        // 注册一个可被模型调用的工具，工具生命周期归插件所有
        virtual void RegisterTool(ITool* tool) = 0;

        // 取得日志器，日志前缀会自动带上插件名
        virtual ILogger* GetLogger() = 0;

        // 返回当前插件的名称，便于插件自述日志
        virtual const std::string& GetPluginName() const = 0;

        // 查询宿主接口版本，插件可据此拒绝在不兼容的宿主上运行
        virtual int GetHostApiVersion() const = 0;

        // 调用 OneBot 动作，参数与返回值均为 JSON 文本；失败时返回空串
        virtual std::string CallAction(const std::string& action,
                                       const std::string& paramsJson) = 0;

        // 返回最近一次动作调用的失败原因，成功时为空
        virtual const std::string& GetLastActionError() const = 0;

        // 判断当前是否存在可用的协议端连接
        virtual bool IsProtocolConnected() const = 0;

        // 取得调度器，插件可注册定时任务；返回空表示宿主未提供调度能力
        virtual IScheduler* GetScheduler() = 0;

        // 取得 HTTP 客户端，插件访问外部服务时使用；返回空表示宿主未提供
        virtual IHttpClient* GetHttpClient() = 0;

        // 调用另一个已注册的工具（包括 MCP 接入的工具），结果文本写进 content。
        // 返回是否成功；失败时 failureReason 说明原因，工具不存在也算失败。
        // 嵌套调用使用空的 ToolContext，拿不到本轮会话目标，只适合取数据类工具。
        virtual bool CallTool(const std::string& toolName,
                              const std::string& argumentsJson,
                              std::string& content,
                              std::string& failureReason) = 0;

        // 让当前模型看一张图并回答关于它的问题；失败时返回空串
        virtual std::string DescribeImage(const std::string& imageUrl,
                                          const std::string& prompt) = 0;

        // 注册一条每轮都会注入系统提示的说明，让模型知道该能力的存在
        virtual void RegisterPromptHint(const std::string& hint) = 0;

        // 注册一条动态提示：每轮按上下文现算，返回空串表示本轮不注入
        virtual void RegisterDynamicHint(
            const std::string& name,
            std::function<std::string(const ToolContext&)> factory) = 0;

        // 注册一条用户消息级提示：追加在本轮用户消息末尾，距模型输出最近、影响力最大
        // 适合"这轮先用某工具试试"这类催促，等价于原版的 extra_user_content_parts
        virtual void RegisterUserHint(
            const std::string& name,
            std::function<std::string(const ToolContext&)> factory) = 0;

        // 用主模型做一次纯文本问答，不带工具；失败时返回空串
        virtual std::string Chat(const std::string& systemPrompt,
                                 const std::string& userText,
                                 const std::string& model = {}) = 0;

        // 读取指定会话最近的对话记录，返回 JSON 数组文本，元素含 speaker/text/created_at
        virtual std::string LoadRecentTurns(const std::string& sessionId,
                                            std::size_t limit) = 0;

        // 列出最近活跃的会话标识
        virtual std::vector<std::string> ListSessionIds(std::size_t limit) = 0;

        virtual void RegisterWebRoute(const std::string& path, HttpServer::Handler handler) = 0;

        // 回复为空表示收到消息，否则表示该消息发起的一轮模型回复。
        using TurnObserver = std::function<void(const InboundEvent&, bool continuation,
                                                const std::string& reply)>;
        virtual void RegisterTurnObserver(TurnObserver observer) = 0;

        // Opens or creates a SQLite file. Use a plugin-owned path.
        virtual std::shared_ptr<IDatabase> OpenDatabase(const std::filesystem::path& file) = 0;
    };
}
