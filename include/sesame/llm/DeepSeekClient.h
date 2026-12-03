#pragma once

#include <memory>
#include <string>
#include <vector>

#include "sesame/config/ConfigManager.h"
#include "sesame/contract/ILlmClient.h"
#include "sesame/logging/Logger.h"

namespace sesame
{
    // DeepSeek 客户端，通过 WinHTTP 走 HTTPS，密钥来自环境变量
    class DeepSeekClient final : public ILlmClient
    {
    public:
        // 以配置、密钥与日志器构造客户端
        DeepSeekClient(RuntimeConfig config, std::string apiKey,
                       std::shared_ptr<ILogger> logger, bool allowRedirects = true);

        // 发起一次对话请求
        ChatResponse Chat(const std::vector<ChatMessage>& messages,
                          const std::vector<ToolDefinition>& tools,
                          const LlmOptions& options) override;

        // 返回当前使用的模型名
        const std::string& GetModelName() const override;

        // 从环境变量取得密钥，缺失时返回空串
        static std::string ResolveApiKey(const std::string& environmentName);

    private:
        // 构造请求体 JSON 文本
        std::string BuildRequestBody(const std::vector<ChatMessage>& messages,
                                     const std::vector<ToolDefinition>& tools,
                                     const LlmOptions& options) const;

        // 解析响应体 JSON 文本为结果对象
        static ChatResponse ParseResponseBody(const std::string& body);

        // 通过 WinHTTP 发送 HTTPS POST，返回响应正文与状态码
        bool SendHttpsPost(const std::string& path,
                           const std::string& body,
                           std::string& responseBody,
                           long& statusCode);

        // 拆解服务地址为主机、端口与路径前缀
        void ParseEndpoint(const std::string& baseUrl,
                           std::string& host,
                           unsigned short& port,
                           bool& secure,
                           std::string& pathPrefix) const;

        // 运行时配置
        RuntimeConfig m_config;

        // API 密钥
        std::string m_apiKey;
        bool m_allowRedirects;

        // 日志器
        std::shared_ptr<ILogger> m_logger;
    };
}
