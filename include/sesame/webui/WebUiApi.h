#pragma once

#include <memory>
#include <string>

#include "sesame/config/ConfigManager.h"
#include "sesame/config/PersonaProvider.h"
#include "sesame/contract/IOneBotTransport.h"
#include "sesame/core/BotRuntime.h"
#include "sesame/core/MessageSender.h"
#include "sesame/logging/Logger.h"
#include "sesame/plugin/PluginHost.h"
#include "sesame/tools/ITool.h"
#include "sesame/webui/HttpServer.h"

namespace sesame
{
    class ModelProviders;
    // WebUI 的后端接口：只暴露只读状态与少量安全操作，不提供任意命令执行
    class WebUiApi
    {
    public:
        // 以运行时各部件构造接口层
        WebUiApi(const RuntimeConfig& config,
                 BotRuntime& runtime,
                 ToolRegistry& tools,
                 PluginHost& plugins,
                 IOneBotTransport& transport,
                 PersonaProvider& persona,
                 IMessageSender& sender,
                 std::shared_ptr<ILogger> logger, ModelProviders& models);

        // 把全部路由注册到 HTTP 服务上
        void RegisterRoutes(HttpServer& server);

    private:
        // 运行状态总览
        HttpReply HandleStatus(const HttpRequest& request);
        HttpReply HandleModels(const HttpRequest& request);

        // 插件列表
        HttpReply HandlePlugins(const HttpRequest& request);

        // 工具列表
        HttpReply HandleTools(const HttpRequest& request);

        // 会话列表
        HttpReply HandleSessions(const HttpRequest& request);

        // 指定会话的历史消息
        HttpReply HandleTurns(const HttpRequest& request);

        // 角色卡列表
        HttpReply HandlePersonas(const HttpRequest& request);

        // 单张角色卡全文
        HttpReply HandlePersonaDetail(const HttpRequest& request);

        // 保存角色卡全文
        HttpReply HandleSavePersona(const HttpRequest& request);

        // 新建角色卡
        HttpReply HandleCreatePersona(const HttpRequest& request);

        // 删除角色卡
        HttpReply HandleDeletePersona(const HttpRequest& request);

        // 切换角色卡
        HttpReply HandleSwitchPersona(const HttpRequest& request);

        // 手动发送一条消息
        HttpReply HandleSend(const HttpRequest& request);

        // 日志尾部
        HttpReply HandleLogs(const HttpRequest& request);

        // 读出日志文件最后若干行
        std::string ReadLogTail(std::size_t lines) const;

        // 运行时配置，引用宿主配置，生命周期由调用方保证
        const RuntimeConfig& m_config;

        // 运行时
        BotRuntime& m_runtime;

        // 工具表
        ToolRegistry& m_tools;

        // 插件宿主
        PluginHost& m_plugins;

        // 传输层
        IOneBotTransport& m_transport;

        // 角色卡
        PersonaProvider& m_persona;

        // 消息发送器
        IMessageSender& m_sender;

        // 日志器
        std::shared_ptr<ILogger> m_logger;
        ModelProviders& m_models;

        // 进程启动时间点，用于计算运行时长
        std::chrono::steady_clock::time_point m_startedAt;
    };
}
