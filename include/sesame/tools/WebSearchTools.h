#pragma once

#include <memory>
#include <string>

#include "sesame/contract/IHttpClient.h"
#include "sesame/logging/Logger.h"
#include "sesame/tools/ITool.h"

namespace sesame
{
    // 联网搜索：对模型是一个普通工具，内部另发一次只带服务端搜索工具的请求。
    //
    // 为什么不把 deepseek_web_search 直接混进主对话的 tools 数组：
    // 实测当同一次请求里还有几十个 function 工具时，模型会优先调 function 工具，
    // 服务端搜索工具基本不会被触发（usage.server_tool_use 为空）。
    // 拆成独立子请求后，服务端搜索稳定生效，且按官方现行规则不计费
    // （模型调用时触发的服务端搜索只收 token 费）。
    class WebSearchTool final : public ITool
    {
    public:
        // 以 HTTP 客户端、密钥、服务地址与模型名构造
        WebSearchTool(IHttpClient& http, std::string apiKey, std::string baseUrl,
                      std::string model, std::shared_ptr<ILogger> logger);

        // 返回工具名
        const std::string& GetName() const override;

        // 返回面向模型的描述
        const std::string& GetDescription() const override;

        // 返回参数 JSON Schema
        const std::string& GetParametersJson() const override;

        // 执行搜索
        ToolResult Execute(const ToolContext& context,
                           const std::string& argumentsJson) override;

        // 只读请求，允许并行
        bool IsParallelSafe() const override;

    private:
        // HTTP 客户端
        IHttpClient& m_http;

        // 接口密钥
        std::string m_apiKey;

        // 服务地址，已去掉末尾斜杠
        std::string m_baseUrl;

        // 模型名
        std::string m_model;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 工具名缓存
        std::string m_name;

        // 工具描述缓存
        std::string m_description;

        // 参数 Schema 缓存
        std::string m_parametersJson;
    };

    // 读链接：对模型是普通工具，内部同样另发一次只带读链接工具的请求
    class ReadUrlTool final : public ITool
    {
    public:
        // 以 HTTP 客户端、密钥、服务地址与模型名构造
        ReadUrlTool(IHttpClient& http, std::string apiKey, std::string baseUrl,
                    std::string model, std::shared_ptr<ILogger> logger);

        // 返回工具名
        const std::string& GetName() const override;

        // 返回面向模型的描述
        const std::string& GetDescription() const override;

        // 返回参数 JSON Schema
        const std::string& GetParametersJson() const override;

        // 执行抓取
        ToolResult Execute(const ToolContext& context,
                           const std::string& argumentsJson) override;

        // 只读请求，允许并行
        bool IsParallelSafe() const override;

    private:
        // HTTP 客户端
        IHttpClient& m_http;

        // 接口密钥
        std::string m_apiKey;

        // 服务地址，已去掉末尾斜杠
        std::string m_baseUrl;

        // 模型名
        std::string m_model;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 工具名缓存
        std::string m_name;

        // 工具描述缓存
        std::string m_description;

        // 参数 Schema 缓存
        std::string m_parametersJson;
    };
}
