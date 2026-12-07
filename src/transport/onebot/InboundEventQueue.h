#pragma once

#include <algorithm>
#include <deque>

#include "sesame/api/InboundEvent.h"

namespace sesame
{
    // 调用方持有队列锁。撤回等通知仍按原顺序处理。
    inline std::size_t DiscardQueuedMessages(std::deque<InboundEvent>& queue)
    {
        const std::size_t previousSize = queue.size();
        queue.erase(std::remove_if(queue.begin(), queue.end(), [](const InboundEvent& event) {
            return event.GetKind() == EventKind::Message;
        }), queue.end());
        return previousSize - queue.size();
    }
}
