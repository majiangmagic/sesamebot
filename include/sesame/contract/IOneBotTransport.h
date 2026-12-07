#pragma once

#include "sesame/api/OneBotTypes.h"
#include "sesame/contract/IMessageSource.h"

namespace sesame
{
    // OneBot 适配器额外提供原生动作请求，供协议相关功能使用。
    class IOneBotTransport : public IMessageSource
    {
    public:
        virtual ActionResponse CallAction(const ActionRequest& request) = 0;
    };
}
