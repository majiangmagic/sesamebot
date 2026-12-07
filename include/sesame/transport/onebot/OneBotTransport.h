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
#include "sesame/transport/platform/WebSocketServer.h"

namespace sesame
{
    // OneBot v11 传输实现，负责协议端连接、事件解析与动作调用
    class OneBotTransport final : public IOneBotTransport
    {
    public:
        // 以配置与日志器构造传输层
        OneBotTransport(RuntimeConfig config, std::shared_ptr<ILogger> logger);

        // 析构时停止监听
        ~OneBotTransport() override;

        // 开始监听，等待协议端反向连接
        bool Start() override;

        // 停止监听并断开连接
        void Stop() override;

        // 发送动作请求并等待响应
        ActionResponse CallAction(const ActionRequest& request) override;

        // 注册入站事件处理器
        void SetEventHandler(EventHandler handler) override;

        // 返回当前连接状态
        TransportState GetState() const override;

        // 返回已连接的账户列表
        std::vector<std::string> GetConnectedAccounts() const override;

    private:
        // 处理一帧文本，分流为响应或事件
        void HandleText(const std::string& text);

        // 处理动作响应，唤醒等待方
        void HandleActionResponse(const std::string& text);

        // 处理入站事件，解析后投递到分发队列
        void HandleEvent(const std::string& text);

        // 分发工作线程主循环，同一会话串行消费，不同会话可并发
        void DispatchLoop();

        // 生成下一个回显标识
        std::string NextEcho();

        // 运行时配置
        RuntimeConfig m_config;

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 底层 WebSocket 服务端
        std::unique_ptr<WebSocketServer> m_server;

        // 事件处理器
        EventHandler m_eventHandler;

        // 保护事件处理器与状态读取的互斥量
        mutable std::mutex m_stateMutex;

        // 等待响应的条件变量
        std::condition_variable m_responseCondition;

        // 回显标识到响应的映射
        std::map<std::string, ActionResponse> m_pendingResponses;

        // 保护待响应表的互斥量
        std::mutex m_pendingMutex;

        // 当前连接状态
        TransportState m_state;

        // 已连接账户列表
        std::vector<std::string> m_connectedAccounts;

        // 回显自增序号
        std::atomic<std::uint64_t> m_echoCounter;

        // 待分发的入站事件队列，保证网络线程不被业务阻塞
        std::deque<InboundEvent> m_eventQueue;

        // 当前正在处理的会话，防止同一会话的消息乱序并发
        std::unordered_set<std::string> m_activeSessions;

        // 保护事件队列的互斥量
        std::mutex m_queueMutex;

        // 队列变化或会话释放时唤醒工作线程
        std::condition_variable m_queueCondition;

        // 事件分发工作线程
        std::vector<std::thread> m_dispatchThreads;

        // 分发线程是否继续运行
        std::atomic<bool> m_dispatching;
    };
}
