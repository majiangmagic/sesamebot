#pragma once

#include <memory>
#include <string>

#include "sesame/contract/IHttpClient.h"
#include "sesame/logging/Logger.h"

namespace sesame
{
    // 基于 WinHTTP 的 HTTP 客户端实现，支持 HTTPS 与系统代理设置
    class WinHttpClient final : public IHttpClient
    {
    public:
        // 以日志器与超时秒数构造客户端
        explicit WinHttpClient(std::shared_ptr<ILogger> logger, std::uint64_t timeoutSeconds = 30);

        // 发起 GET 请求
        HttpResponse Get(const std::string& url, const std::string& headers) override;

        // 发起 JSON POST 请求
        HttpResponse PostJson(const std::string& url,
                              const std::string& jsonBody,
                              const std::string& headers) override;

        // 发起 GET 请求，正文按二进制返回
        HttpResponse GetBinary(const std::string& url, const std::string& headers) override;

        // 设置超时秒数
        void SetTimeoutSeconds(std::uint64_t seconds);

        // 返回超时秒数
        std::uint64_t GetTimeoutSeconds() const;

    private:
        // 发请求的公共实现
        HttpResponse Send(const std::string& method,
                          const std::string& url,
                          const std::string& body,
                          const std::string& headers);

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 超时秒数
        std::uint64_t m_timeoutSeconds;
    };
}
