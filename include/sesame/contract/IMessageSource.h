#pragma once

#include <string>
#include <vector>

#include "sesame/api/InboundEvent.h"

namespace sesame
{
    // 管理消息来源的连接，并将归一化的事件交给上层。
    class IMessageSource
    {
    public:
        virtual ~IMessageSource() = default;

        virtual bool Start() = 0;
        virtual void Stop() = 0;
        // 回调可能并发执行。消息来源按会话限制并发并为超限事件排队
        virtual void SetEventHandler(EventHandler handler) = 0;
        virtual TransportState GetState() const = 0;
        virtual std::vector<std::string> GetConnectedAccounts() const = 0;
    };
}
