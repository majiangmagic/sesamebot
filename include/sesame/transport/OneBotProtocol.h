#pragma once

#include <string>
#include <vector>

#include "sesame/api/BotTypes.h"
#include "sesame/api/OneBotTypes.h"

namespace sesame
{
    struct ForwardMessage
    {
        std::int64_t sender = 0;
        std::string text;
    };

    // OneBot v11 报文解析器，服务端与客户端模式共用同一套解析逻辑
    class OneBotProtocol
    {
    public:
        // 判断报文是否为动作响应（含 echo 且无 post_type）
        static bool IsActionResponse(const std::string& text);

        // 解析动作响应，成功填充 echo 与响应对象
        static bool ParseActionResponse(const std::string& text,
                                        std::string& echo,
                                        ActionResponse& response);
        // 把单独的 message 数组解析成带段标记的富文本（用于被引用消息）
        static InboundEvent ParseEventFromMessageArray(const std::string& messageArrayJson);

        // 普通文本中的引用标记按字面显示，只有协议消息段可触发查询。
        static std::string EscapeContextText(std::string text);

        // 解析协议返回的消息正文，展开与缩进由上下文层负责。
        static bool ParseForwardMessages(const std::string& dataJson,
                                         std::size_t maxEntries,
                                         std::size_t& total,
                                         std::vector<ForwardMessage>& messages);
        // 解析入站事件，无法解析时返回 Unknown 类型事件
        static InboundEvent ParseEvent(const std::string& text);
    };
}
