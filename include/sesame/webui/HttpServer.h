#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "sesame/logging/Logger.h"

namespace sesame
{
    // 一次 HTTP 请求的解析结果
    class HttpRequest
    {
    public:
        // 请求方法，GET / POST 等
        std::string method;

        // 去掉查询串的路径
        std::string path;

        // 原始查询串，不含问号
        std::string query;

        // 请求头，键统一转小写
        std::map<std::string, std::string> headers;

        // 请求体
        std::string body;

        // 按名字取查询参数，缺失返回空串
        std::string GetQueryValue(const std::string& name) const;

        // 按名字取请求头，缺失返回空串
        std::string GetHeader(const std::string& name) const;
    };

    // 一次 HTTP 响应的内容
    class HttpReply
    {
    public:
        // 状态码
        int statusCode = 200;

        // 内容类型
        std::string contentType = "application/json; charset=utf-8";

        // 响应体
        std::string body;

        // 构造一个 JSON 响应
        static HttpReply Json(int statusCode, const std::string& jsonBody);

        // 构造一个纯文本响应
        static HttpReply Text(int statusCode, const std::string& text);
    };

    // 极简 HTTP 服务：只支持单次请求-响应，够 WebUI 使用
    class HttpServer
    {
    public:
        // 请求处理函数
        using Handler = std::function<HttpReply(const HttpRequest&)>;

        // 以监听地址、端口与日志器构造
        HttpServer(std::string host, std::uint16_t port, std::shared_ptr<ILogger> logger);

        // 析构时停止服务
        ~HttpServer();

        // 注册精确路径的处理函数
        void Route(const std::string& path, Handler handler);

        // 设置静态文件根目录，用于返回前端页面
        void SetStaticRoot(std::string directory);

        // 设置访问令牌，为空表示不校验
        void SetAccessToken(std::string token);

        // 启动监听与接受线程
        bool Start();

        // 停止服务并等待线程退出
        void Stop();

        // 返回是否正在运行
        bool IsRunning() const;

        // 返回实际监听端口，便于端口被占用时排查
        std::uint16_t GetPort() const;

    private:
        // 接受连接的循环
        void AcceptLoop();

        // 处理单个连接：解析请求、分发、写响应
        void HandleClient(std::uintptr_t clientSocket);

        // 解析请求，失败返回 false
        static bool ParseRequest(const std::string& raw, HttpRequest& request, std::string& error);

        // 生成响应文本
        static std::string BuildResponse(const HttpReply& response);

        // 尝试以静态文件方式响应，未命中返回 false
        bool TryServeStatic(const HttpRequest& request, HttpReply& response);

        // 判断请求是否通过令牌校验
        bool IsAuthorized(const HttpRequest& request) const;

        // 监听地址
        std::string m_host;

        // 监听端口
        std::uint16_t m_port;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 路由表
        std::map<std::string, Handler> m_routes;

        // 静态文件根目录
        std::string m_staticRoot;

        // 访问令牌
        std::string m_accessToken;

        // 监听套接字
        std::uintptr_t m_listenSocket;

        // 接受线程
        std::thread m_acceptThread;

        // 是否运行中
        std::atomic<bool> m_running;

        // 保护路由表与配置
        mutable std::mutex m_configMutex;
    };
}
