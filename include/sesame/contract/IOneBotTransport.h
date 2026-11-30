#pragma once

#include <functional>
#include <string>

#include "sesame/api/BotTypes.h"
#include "sesame/api/OneBotTypes.h"

namespace sesame
{
    // OneBot 传输层接口，上层只依赖它，不感知 WebSocket 实现
    class IOneBotTransport
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~IOneBotTransport() = default;

        // 开始监听，等待协议端反向连接
        virtual bool Start() = 0;

        // 停止监听并断开所有连接
        virtual void Stop() = 0;

        // 发送动作请求并等待响应
        virtual ActionResponse CallAction(const ActionRequest& request) = 0;

        // 注册入站事件处理器
        virtual void SetEventHandler(EventHandler handler) = 0;

        // 返回当前连接状态
        virtual TransportState GetState() const = 0;

        // 返回已建立连接的账户列表
        virtual std::vector<std::string> GetConnectedAccounts() const = 0;
    };
}
