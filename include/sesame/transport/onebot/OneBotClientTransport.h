#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "sesame/api/OneBotTypes.h"
#include "sesame/config/ConfigManager.h"
#include "sesame/contract/IOneBotTransport.h"
#include "sesame/logging/Logger.h"
#include "sesame/transport/platform/WebSocketClient.h"

namespace sesame
{
    // OneBot v11 客户端传输：主动连接协议端提供的 WS 服务，适用于不改动协议端配置的场景
    class OneBotClientTransport final : public IOneBotTransport
    {
    public:
        // 以配置与日志器构造客户端传输
        OneBotClientTransport(RuntimeConfig config, std::shared_ptr<ILogger> logger);

        // 析构时停止连接
        ~OneBotClientTransport() override;

        // 连接到配置中的服务地址
        bool Start() override;

        // 断开连接并停止线程
        void Stop() override;

        // 发送动作请求并等待响应
        ActionResponse CallAction(const ActionRequest& request) override;

        // 注册入站事件处理器
        void SetEventHandler(EventHandler handler) override;

        // 返回当前连接状态
        TransportState GetState() const override;

        // 返回已连接账户列表
        std::vector<std::string> GetConnectedAccounts() const override;

    private:
        // 读线程主循环，负责收帧与分流
        void ReadLoop();

        // 分发工作线程主循环，同一会话串行消费，不同会话可并发
        void DispatchLoop();

        // 处理一帧文本
        void HandleText(const std::string& text);

        // 处理动作响应
        void HandleActionResponse(const std::string& text);

        // 处理入站事件
        void HandleEvent(const std::string& text);

        // 生成下一个回显标识
        std::string NextEcho();

        // 把 ws:// URL 拆成主机、端口与路径
        static bool ParseUrl(const std::string& url,
                             std::string& host,
                             std::uint16_t& port,
                             std::string& path);

        // 运行时配置
        RuntimeConfig m_config;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 底层 WebSocket 客户端
        std::unique_ptr<WebSocketClient> m_client;

        // 事件处理器
        EventHandler m_eventHandler;

        // 保护事件处理器与状态的互斥量
        mutable std::mutex m_stateMutex;

        // 等待响应的条件变量
        std::condition_variable m_responseCondition;

        // 回显到响应的映射
        std::map<std::string, ActionResponse> m_pendingResponses;

        // 保护待响应表的互斥量
        std::mutex m_pendingMutex;

        // 当前连接状态
        TransportState m_state;

        // 已连接账户列表
        std::vector<std::string> m_connectedAccounts;

        // 回显自增序号
        std::atomic<std::uint64_t> m_echoCounter;

        // 待分发事件队列
        std::deque<InboundEvent> m_eventQueue;

        // 当前正在处理的会话，防止同一会话的消息乱序并发
        std::unordered_set<std::string> m_activeSessions;

        // 保护事件队列的互斥量
        std::mutex m_queueMutex;

        // 队列非空时唤醒分发线程
        std::condition_variable m_queueCondition;

        // 读线程
        std::thread m_readThread;

        // 事件分发工作线程
        std::vector<std::thread> m_dispatchThreads;

        // 读线程是否继续运行
        std::atomic<bool> m_reading;

        // 分发线程是否继续运行
        std::atomic<bool> m_dispatching;
    };
}
