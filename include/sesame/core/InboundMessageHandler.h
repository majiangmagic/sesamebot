#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <unordered_set>

#include "sesame/api/InboundEvent.h"
#include "sesame/core/MessageContext.h"
#include "sesame/transport/platform/RecentMessageCache.h"

namespace sesame
{
    class RuntimeConfig;
    class AgentLoop;
    class BotRuntime;
    class ILogger;
    class IMessageSender;
    class IStore;
    class RoleMarker;
    class WakeupPolicy;

    class InboundMessageHandler
    {
    public:
        using FetchMessage = std::function<ReferencedMessage(std::int64_t)>;
        using TurnObserver = std::function<void(const InboundEvent&, bool, const std::string&)>;

        InboundMessageHandler(const RuntimeConfig& config, BotRuntime& runtime, IStore& store,
                              const WakeupPolicy& wakeupPolicy, const RoleMarker& roleMarker,
                              AgentLoop& agentLoop, IMessageSender& sender, ILogger& logger,
                              const std::string& systemPrompt, FetchMessage fetchMessage,
                              MessageContext::FetchForward fetchForward, TurnObserver observeTurn);

        void Handle(const InboundEvent& event, bool& discardQueuedMessages);

    private:
        const RuntimeConfig& m_config;
        BotRuntime& m_runtime;
        IStore& m_store;
        const WakeupPolicy& m_wakeupPolicy;
        const RoleMarker& m_roleMarker;
        AgentLoop& m_agentLoop;
        IMessageSender& m_sender;
        ILogger& m_logger;
        const std::string& m_systemPrompt;
        FetchMessage m_fetchMessage;
        MessageContext::FetchForward m_fetchForward;
        TurnObserver m_observeTurn;
        std::mutex m_restoredSessionsMutex;
        std::unordered_set<SessionId> m_restoredSessions;
        RecentMessageCache<std::int64_t> m_recentMessages;
    };
}
