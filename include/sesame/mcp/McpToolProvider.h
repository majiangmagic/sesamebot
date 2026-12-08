#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "sesame/logging/Logger.h"
#include "sesame/mcp/McpServerConfig.h"
#include "sesame/tools/ITool.h"

namespace sesame
{
    // 会话类型只在这里被持有，具体实现放在源文件里
    class McpSession;

    // MCP 工具提供者：拉起配置里的全部服务器，把它们的工具登记进宿主工具表。
    // 与插件并列，都属于「外部能力接入」；区别是这是宿主内置能力，不需要插件。
    class McpToolProvider
    {
    public:
        // 以服务器配置与日志器构造，不启动任何进程
        McpToolProvider(std::vector<McpServerConfig> servers, std::shared_ptr<ILogger> logger);

        // 析构时停掉全部服务器
        ~McpToolProvider();

        // 启动服务器并注册工具，返回实际注册的数量
        std::size_t StartAndRegister(ToolRegistry& registry);

        // 返回已注册的工具数量
        std::size_t GetToolCount() const;

        // 返回已注册的本地工具名，按注册顺序
        const std::vector<std::string>& GetToolNames() const;

        // 拼一条每轮提示，让模型知道这些能力存在；没有工具时返回空串
        std::string BuildHint() const;

        std::vector<std::string> BuildDownloadHints(const ToolContext& context) const;

        // 停掉全部子进程
        void Stop();

    private:
        class RemoteTool;
        class DownloadRegistration;
        using DownloadKey = std::pair<SessionId, std::string>;

        // 注册一个工具的本地名是否与已有工具冲突
        static bool Conflicts(ToolRegistry& registry, const std::string& name);

        // 服务器配置
        std::vector<McpServerConfig> m_servers;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        mutable std::mutex m_downloadsMutex;
        std::map<DownloadKey, std::string> m_activeDownloads;

        // 会话表，与 m_servers 一一对应
        std::vector<std::unique_ptr<McpSession>> m_sessions;

        // 注册出去的工具，生命周期归本对象
        std::vector<std::unique_ptr<ITool>> m_tools;

        // 已注册的本地工具名
        std::vector<std::string> m_toolNames;
    };
}
