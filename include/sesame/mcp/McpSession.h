#pragma once

#include <memory>
#include <string>
#include <vector>

namespace sesame
{
    // 一个远端 MCP 工具的静态描述，直接来自服务器的 tools/list
    class McpToolDescriptor
    {
    public:
        // 远端工具名
        std::string name;

        // 面向模型的描述
        std::string description;

        // 参数 JSON Schema 文本
        std::string parametersJson;

        // 校验宿主参数并从给模型的 schema 移除它们，失败时返回空串。
        std::string BuildModelParameters(const std::vector<std::string>& hostArguments,
                                         std::string& failureReason) const;
    };

    // 一次工具调用的摊平结果
    class McpCallResult
    {
    public:
        // 服务器是否把它判成错误
        bool failed = false;

        // 文本内容，多个 text 块用换行拼接
        std::string text;

        // 图片内容，已转成 data URI
        std::vector<std::string> imageUrls;
    };

    // 与一个 MCP 服务器子进程的会话：stdio 上的换行分隔 JSON-RPC 2.0
    class McpSession
    {
    public:
        // 以命令行、工作目录与超时构造，不启动进程
        McpSession(std::string command, std::string workingDirectory, int timeoutSeconds);

        // 析构时终止子进程
        ~McpSession();

        // 启动子进程并完成 initialize 握手
        bool Start(std::string& failureReason);

        // 取工具清单
        bool ListTools(std::vector<McpToolDescriptor>& tools, std::string& failureReason);

        // 调用一个远端工具
        bool CallTool(const std::string& toolName, const std::string& argumentsJson,
                      McpCallResult& result, std::string& failureReason,
                      const std::vector<std::string>& hostArguments = {});

        // 子进程是否还活着
        bool IsRunning() const;

        // 终止子进程并复位通道
        void Stop();

    private:
        // 实现细节，避免把 Windows 句柄暴露到头文件
        class Impl;

        // 会话实现
        std::unique_ptr<Impl> m_impl;
    };
}
