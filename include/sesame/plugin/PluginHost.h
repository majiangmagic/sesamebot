#pragma once

#include <memory>
#include <string>
#include <vector>

#include "sesame/contract/IHttpClient.h"
#include "sesame/contract/ILlmClient.h"
#include "sesame/contract/IOneBotTransport.h"
#include "sesame/core/IScheduler.h"
#include "sesame/logging/Logger.h"
#include "sesame/storage/IStore.h"
#include "sesame/plugin/IBotContext.h"
#include "sesame/plugin/IPlugin.h"
#include "sesame/tools/ITool.h"

namespace sesame
{
    class ModelProviders;
    // 单个插件注册的工具记录，用于卸载时精确注销
    class PluginOwnedTool
    {
    public:
        // 记录工具指针与是否由插件负责销毁
        PluginOwnedTool(ITool* tool, bool ownedByPlugin);

        // 返回工具指针
        ITool* GetTool() const;

        // 返回工具是否由插件负责销毁
        bool IsOwnedByPlugin() const;

    private:
        // 工具指针，生命周期由插件决定
        ITool* m_tool;

        // 插件是否持有工具的所有权
        bool m_ownedByPlugin;
    };

    class PluginContext;

    struct PluginPromptHint
    {
        const PluginContext* owner;
        std::string text;
    };

    struct PluginHintFactory
    {
        const PluginContext* owner;
        std::string name;
        std::function<std::string(const ToolContext&)> build;
    };

    // 交付给插件的宿主上下文实现，限定插件只能经由它接触宿主
    class PluginContext final : public IBotContext
    {
    public:
        // 以插件名、工具表、日志器、传输层、调度器、HTTP 客户端与模型客户端构造上下文
        PluginContext(std::string pluginName,
                      ToolRegistry& tools,
                      ILogger* logger,
                      IOneBotTransport* transport,
                      IScheduler* scheduler,
                      IHttpClient* httpClient,
                      ILlmClient* llmClient,
                      ILlmClient* visionClient,
                      std::size_t visionMaxImageBytes,
                      std::vector<PluginPromptHint>* promptHints,
                      std::mutex* promptHintsMutex,
                      std::vector<PluginHintFactory>* dynamicHints,
                      std::mutex* dynamicHintsMutex,
                      std::vector<PluginHintFactory>* userHints,
                      std::mutex* userHintsMutex,
                      IStore* store, ModelProviders* models = nullptr);

        // 注册工具并记录归属，供卸载时注销
        void RegisterTool(ITool* tool) override;

        // 返回日志器
        ILogger* GetLogger() override;

        // 返回当前插件名
        const std::string& GetPluginName() const override;

        // 返回宿主接口版本
        int GetHostApiVersion() const override;

        // 调用 OneBot 动作并返回响应数据 JSON
        std::string CallAction(const std::string& action,
                               const std::string& paramsJson) override;

        // 返回最近一次动作调用失败原因
        const std::string& GetLastActionError() const override;

        // 判断协议端是否已连接
        bool IsProtocolConnected() const override;

        // 返回调度器，可为空
        IScheduler* GetScheduler() override;

        // 返回 HTTP 客户端，可为空
        IHttpClient* GetHttpClient() override;

        // 调用另一个已注册的工具，取回结果文本
        bool CallTool(const std::string& toolName,
                      const std::string& argumentsJson,
                      std::string& content,
                      std::string& failureReason) override;

        // 让当前模型看图并回答问题
        std::string DescribeImage(const std::string& imageUrl,
                                  const std::string& prompt) override;

        // 注册每轮提示
        void RegisterPromptHint(const std::string& hint) override;

        // 注册动态提示
        void RegisterDynamicHint(const std::string& name,
                                 std::function<std::string(const ToolContext&)> factory) override;

        // 注册用户消息级提示
        void RegisterUserHint(const std::string& name,
                              std::function<std::string(const ToolContext&)> factory) override;

        // 用主模型做一次纯文本问答
        std::string Chat(const std::string& systemPrompt, const std::string& userText,
                         const std::string& model = {}) override;

        // 读取会话最近的对话记录
        std::string LoadRecentTurns(const std::string& sessionId, std::size_t limit) override;

        // 列出最近活跃的会话
        std::vector<std::string> ListSessionIds(std::size_t limit) override;

        // 返回本插件注册的全部工具
        const std::vector<PluginOwnedTool>& GetRegisteredTools() const;

        void RegisterWebRoute(const std::string& path, HttpServer::Handler handler) override;
        const std::map<std::string, HttpServer::Handler>& GetWebRoutes() const;
        void RegisterTurnObserver(TurnObserver observer) override;
        std::shared_ptr<IDatabase> OpenDatabase(const std::filesystem::path& file) override;
        const std::vector<TurnObserver>& GetTurnObservers() const;

    private:
        // 插件名称
        std::string m_pluginName;

        // 宿主工具表引用
        ToolRegistry& m_tools;

        // 日志器指针，由宿主保证生命周期
        ILogger* m_logger;

        // 传输层指针，可为空表示未接入协议端
        IOneBotTransport* m_transport;

        // 调度器指针，可为空表示不可注册定时任务
        IScheduler* m_scheduler;

        // HTTP 客户端指针，可为空表示不可访问外部服务
        IHttpClient* m_httpClient;

        // 主模型客户端，支持图片输入时直接用于看图
        ILlmClient* m_llmClient;

        // 专用视觉模型客户端，可为空
        ILlmClient* m_visionClient;

        // 看图时允许的最大图片字节数
        std::size_t m_visionMaxImageBytes;

        // 每轮提示的共享容器，由 PluginHost 统一收拢
        std::vector<PluginPromptHint>* m_promptHints;

        // 保护提示容器
        std::mutex* m_promptHintsMutex;

        // 动态提示工厂的共享容器
        std::vector<PluginHintFactory>* m_dynamicHints;

        // 保护动态提示容器
        std::mutex* m_dynamicHintsMutex;

        // 用户消息级提示的共享容器
        std::vector<PluginHintFactory>* m_userHints;

        // 保护用户提示容器
        std::mutex* m_userHintsMutex;

        // 持久化存储指针，可为空
        IStore* m_store;
        ModelProviders* m_models;

        // 本插件注册的工具记录
        std::vector<PluginOwnedTool> m_registeredTools;
        std::map<std::string, HttpServer::Handler> m_webRoutes;
        std::vector<TurnObserver> m_turnObservers;

        // 最近一次动作调用失败原因
        std::string m_lastActionError;
    };

    // 插件加载器，负责动态库加载、ABI 校验、生命周期与异常隔离
    class PluginHost
    {
    public:
        // 以工具表、日志器、传输层、调度器、客户端与存储构造插件宿主
        PluginHost(ToolRegistry& tools,
                   std::shared_ptr<ILogger> logger,
                   IOneBotTransport* transport,
                   IScheduler* scheduler,
                   IHttpClient* httpClient,
                   ILlmClient* llmClient,
                   ILlmClient* visionClient,
                   std::size_t visionMaxImageBytes,
                   IStore* store, ModelProviders* models = nullptr);

        // 析构时卸载全部插件
        ~PluginHost();

        // 加载单个插件动态库，成功返回 true
        bool LoadPlugin(const std::string& path);

        // 加载目录下全部动态库，返回成功加载数量
        std::size_t LoadDirectory(const std::string& directory);

        // 卸载全部已加载插件，注销其工具
        void UnloadAll();

        // 返回已加载插件数量
        std::size_t GetPluginCount() const;

        // 返回已加载插件名称列表
        std::vector<std::string> GetPluginNames() const;
        std::string GetToolOwner(const ITool* tool) const;

        // 返回所有插件注册的每轮提示
        std::vector<std::string> GetPromptHints() const;

        // 按当前上下文现算全部动态提示
        std::vector<std::string> BuildDynamicHints(const ToolContext& context) const;

        // 按当前上下文现算全部用户消息级提示
        std::vector<std::string> BuildUserHints(const ToolContext& context) const;

        void RegisterWebRoutes(HttpServer& server) const;
        void NotifyTurn(const InboundEvent& event, bool continuation,
                        const std::string& reply = {}) const;

    private:
        // 已加载插件的运行时记录
        class LoadedPlugin
        {
        public:
            // 插件动态库路径
            std::string path;

            // 插件名称
            std::string name;

            // 动态库句柄，用空指针表示无效
            void* module = nullptr;

            // 插件实例指针
            IPlugin* instance = nullptr;

            // 插件销毁函数指针
            void (*destroyFunction)(IPlugin*) = nullptr;

            // 交付给插件的上下文
            std::unique_ptr<PluginContext> context;
        };

        // 从动态库解析导出符号并创建实例
        bool CreateInstance(LoadedPlugin& plugin);

        // 调用插件卸载并注销其工具
        void ReleasePlugin(LoadedPlugin& plugin);

        // 宿主工具表引用
        ToolRegistry& m_tools;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 传输层指针，可为空
        IOneBotTransport* m_transport;

        // 调度器指针，可为空
        IScheduler* m_scheduler;

        // HTTP 客户端指针，可为空
        IHttpClient* m_httpClient;

        // 主模型客户端指针，可为空
        ILlmClient* m_llmClient;

        // 专用视觉模型客户端，可为空
        ILlmClient* m_visionClient;

        // 看图时允许的最大图片字节数
        std::size_t m_visionMaxImageBytes;

        // 持久化存储指针，可为空
        IStore* m_store;
        ModelProviders* m_models;

        // 已加载插件列表
        std::vector<std::unique_ptr<LoadedPlugin>> m_plugins;

        // 插件注册的每轮提示
        std::vector<PluginPromptHint> m_promptHints;

        // 保护提示容器
        mutable std::mutex m_promptHintsMutex;

        // 插件注册的动态提示工厂
        std::vector<PluginHintFactory> m_dynamicHints;

        // 保护动态提示容器
        mutable std::mutex m_dynamicHintsMutex;

        // 插件注册的用户消息级提示工厂
        std::vector<PluginHintFactory> m_userHints;

        // 保护用户提示容器
        mutable std::mutex m_userHintsMutex;
    };
}
