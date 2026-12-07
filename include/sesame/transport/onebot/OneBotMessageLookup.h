#pragma once

#include <memory>

#include "sesame/api/MessageReference.h"
#include "sesame/contract/IOneBotTransport.h"
#include "sesame/logging/Logger.h"
#include "sesame/transport/platform/RecentMessageCache.h"

namespace sesame
{
    class OneBotMessageLookup
    {
    public:
        OneBotMessageLookup(IOneBotTransport& transport, std::shared_ptr<ILogger> logger);

        ReferencedMessage FetchMessage(std::int64_t messageId);
        std::optional<ContextForward> FetchForward(const std::string& id, std::size_t maxEntries);

    private:
        IOneBotTransport& m_transport;
        std::shared_ptr<ILogger> m_logger;
        RecentMessageCache<std::string> m_recentForwards;
    };
}
