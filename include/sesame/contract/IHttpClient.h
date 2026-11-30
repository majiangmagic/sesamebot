#pragma once

#include <string>

namespace sesame
{
    // 一次 HTTP 调用的结果
    class HttpResponse
    {
    public:
        // 请求是否成功完成（拿到响应，且状态码为 2xx）
        bool succeeded = false;

        // HTTP 状态码，0 表示未拿到响应
        int statusCode = 0;

        // 响应正文
        std::string body;

        // 失败原因，成功时为空
        std::string failureReason;
    };

    // HTTP 客户端接口：插件通过它访问外部服务，不直接触碰系统网络 API
    class IHttpClient
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~IHttpClient() = default;

        // 发起 GET 请求，headers 为 "Key: Value\r\n" 形式的原始文本，可为空
        virtual HttpResponse Get(const std::string& url,
                                 const std::string& headers) = 0;

        // 发起 JSON POST 请求
        virtual HttpResponse PostJson(const std::string& url,
                                      const std::string& jsonBody,
                                      const std::string& headers) = 0;

        // 发起 GET 请求并把正文当二进制返回（用于图片等资源）
        virtual HttpResponse GetBinary(const std::string& url,
                                       const std::string& headers) = 0;
    };
}
