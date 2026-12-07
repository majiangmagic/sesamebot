#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "sesame/logging/Logger.h"

// 前置声明 Winsock 句柄类型，避免在头文件中引入 Windows 头
using ClientSocketHandle = std::uintptr_t;

namespace sesame
{
    // WebSocket 客户端，用于主动连接协议端提供的 WS 服务
    class WebSocketClient
    {
    public:
        // 以目标主机、端口、路径、令牌与日志器构造客户端
        WebSocketClient(std::string host,
                        std::uint16_t port,
                        std::string path,
                        std::string accessToken,
                        std::shared_ptr<ILogger> logger);

        // 析构时关闭连接
        ~WebSocketClient();

        // 建立 TCP 连接并完成 HTTP 升级握手
        bool Connect();

        // 关闭连接，重复调用安全
        void Close();

        // 发送一段文本，客户端方向自动加掩码
        bool SendText(const std::string& text);

        // 读取并分派一帧，返回 false 表示连接应结束
        bool PumpMessages(const std::function<void(const std::string&)>& onText);

        // 返回连接是否可用
        bool IsOpen() const;

        // 返回对端描述，用于日志
        const std::string& GetRemoteDescription() const;

    private:
        // 发送 HTTP 升级请求并校验对端 101 响应
        bool PerformHandshake();

        // 生成随机的 Sec-WebSocket-Key
        static std::string MakeClientKey();

        // 读取直到 HTTP 头结束，返回完整响应文本
        bool ReadHttpHeader(std::string& header);

        // 向套接字写入全部字节
        bool SendAll(const std::vector<std::uint8_t>& data);

        // 目标主机
        std::string m_host;

        // 目标端口
        std::uint16_t m_port;

        // 请求路径
        std::string m_path;

        // 访问令牌
        std::string m_accessToken;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 套接字句柄
        ClientSocketHandle m_socketHandle;

        // 对端描述
        std::string m_remoteDescription;

        // 连接是否已经完成握手
        std::atomic<bool> m_open;

        // 保护发送操作的互斥量
        std::mutex m_sendMutex;

        // 接收缓冲区，跨帧保留半包数据
        std::vector<std::uint8_t> m_receiveBuffer;
    };
}
