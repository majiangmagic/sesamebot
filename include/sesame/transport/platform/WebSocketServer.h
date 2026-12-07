#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "sesame/logging/Logger.h"

// 前置声明 Winsock 句柄类型，避免在头文件中引入 Windows 头
using SocketHandle = std::uintptr_t;

namespace sesame
{
    // 一条已建立的 WebSocket 连接，负责握手、收发与关闭
    class WebSocketConnection : public std::enable_shared_from_this<WebSocketConnection>
    {
    public:
        // 创建连接对象，接管套接字所有权
        WebSocketConnection(SocketHandle socketHandle,
                            std::string remoteAddress,
                            std::string accessToken);

        // 关闭套接字，重复调用安全
        ~WebSocketConnection();

        // 执行 HTTP 升级握手，失败返回 false
        bool PerformHandshake();

        // 发送一段文本，返回是否写入成功
        bool SendText(const std::string& text);

        // 关闭连接并发送关闭帧
        void Close();

        // 返回对端地址描述
        const std::string& GetRemoteAddress() const;

        // 返回连接是否仍然可用
        bool IsOpen() const;

        // 读取并分派一帧，返回 false 表示连接应结束
        bool PumpMessages(const std::function<void(const std::string&)>& onText);

    private:
        // 读取直到遇到 HTTP 头结束标记，返回完整头文本
        bool ReadHttpHeader(std::string& header);

        // 校验访问令牌，令牌为空时跳过
        bool IsAuthorized(const std::string& header) const;

        // 从握手头中提取 Sec-WebSocket-Key 的值
        static bool ExtractWebSocketKey(const std::string& header, std::string& key);

        // 计算握手应答值
        static std::string ComputeAcceptValue(const std::string& clientKey);

        // 向套接字写入全部字节
        bool SendAll(const std::vector<std::uint8_t>& data);

        // 套接字句柄
        SocketHandle m_socketHandle;

        // 对端地址描述
        std::string m_remoteAddress;

        // 期望的访问令牌
        std::string m_accessToken;

        // 连接是否处于打开状态
        std::atomic<bool> m_open;

        // 保护发送操作的互斥量，避免帧交叉
        std::mutex m_sendMutex;

        // 接收缓冲区，跨帧保留半包数据
        std::vector<std::uint8_t> m_receiveBuffer;
    };

    // WebSocket 服务端，负责监听并接受协议端连接
    class WebSocketServer
    {
    public:
        // 以监听地址、端口与日志器构造服务端
        WebSocketServer(std::string host,
                        std::uint16_t port,
                        std::string accessToken,
                        std::shared_ptr<ILogger> logger);

        // 析构时确保线程与套接字释放
        ~WebSocketServer();

        // 一个连接的文本消息回调
        using TextHandler = std::function<void(const std::string&)>;

        // 连接建立或关闭时的回调，参数为对端地址
        using ConnectionHandler = std::function<void(const std::string&)>;

        // 开始监听，成功返回 true
        bool Start(TextHandler onText,
                   ConnectionHandler onOpen,
                   ConnectionHandler onClose);

        // 停止监听并关闭全部连接
        void Stop();

        // 向所有连接广播文本，返回成功发送的条数
        std::size_t Broadcast(const std::string& text);

        // 返回当前活动连接数
        std::size_t GetConnectionCount() const;

    private:
        // 接受循环，运行在独立线程
        void AcceptLoop();

        // 单连接读循环，运行在独立线程
        void ServeConnection(std::shared_ptr<WebSocketConnection> connection);

        // 关闭监听套接字
        void CloseListener();

        // 监听地址
        std::string m_host;

        // 监听端口
        std::uint16_t m_port;

        // 期望的访问令牌
        std::string m_accessToken;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 监听套接字
        SocketHandle m_listenSocket;

        // 是否已启动
        std::atomic<bool> m_running;

        // 接受循环线程
        std::thread m_acceptThread;

        // 活动连接表
        std::vector<std::shared_ptr<WebSocketConnection>> m_connections;

        // 连接表互斥量
        mutable std::mutex m_connectionsMutex;

        // 各个连接的读线程
        std::vector<std::thread> m_workerThreads;

        // 文本消息回调
        TextHandler m_onText;

        // 连接建立回调
        ConnectionHandler m_onOpen;

        // 连接关闭回调
        ConnectionHandler m_onClose;
    };
}
