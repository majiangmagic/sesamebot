#include "sesame/transport/onebot/OneBotClientTransport.h"

#include <algorithm>
#include <chrono>

#include <nlohmann/json.hpp>

#include "sesame/transport/onebot/OneBotProtocol.h"
#include "InboundEventQueue.h"

namespace sesame
{
    OneBotClientTransport::OneBotClientTransport(RuntimeConfig config,
                                                 std::shared_ptr<ILogger> logger)
        : m_config(std::move(config)),
          m_logger(std::move(logger)),
          m_state(TransportState::Stopped),
          m_echoCounter(0),
          m_reading(false),
          m_dispatching(false)
    {
    }

    OneBotClientTransport::~OneBotClientTransport()
    {
        Stop();
    }

    bool OneBotClientTransport::ParseUrl(const std::string& url,
                                         std::string& host,
                                         std::uint16_t& port,
                                         std::string& path)
    {
        std::string working = url;

        // 只支持 ws:// 与 http://，wss 需要 TLS，当前未实现
        if (working.rfind("ws://", 0) == 0)
        {
            working = working.substr(5);
            port = 80;
        }
        else if (working.rfind("http://", 0) == 0)
        {
            working = working.substr(7);
            port = 80;
        }
        else
        {
            return false;
        }

        const std::size_t slash = working.find('/');
        std::string hostPart = (slash == std::string::npos) ? working : working.substr(0, slash);
        path = (slash == std::string::npos) ? std::string("/") : working.substr(slash);

        const std::size_t colon = hostPart.find(':');
        if (colon == std::string::npos)
        {
            host = hostPart;
        }
        else
        {
            host = hostPart.substr(0, colon);
            try
            {
                port = static_cast<std::uint16_t>(std::stoi(hostPart.substr(colon + 1)));
            }
            catch (...)
            {
                return false;
            }
        }

        return !host.empty();
    }

    bool OneBotClientTransport::Start()
    {
        std::string host;
        std::uint16_t port = 0;
        std::string path;

        if (!ParseUrl(m_config.oneBotClientUrl, host, port, path))
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "onebot",
                                "invalid client url: " + m_config.oneBotClientUrl);
            }
            return false;
        }

        m_client = std::make_unique<WebSocketClient>(
            host, port, path, m_config.oneBotClientToken, m_logger);

        if (!m_client->Connect())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "onebot",
                                "cannot connect to " + m_config.oneBotClientUrl);
            }
            m_client.reset();
            return false;
        }

        {
            std::lock_guard<std::mutex> guard(m_stateMutex);
            m_state = TransportState::Connected;
            m_connectedAccounts.push_back(m_client->GetRemoteDescription());
        }

        m_reading = true;
        m_readThread = std::thread(&OneBotClientTransport::ReadLoop, this);

        m_dispatching = true;
        m_dispatchThreads.reserve(m_config.messageWorkerCount);
        for (std::size_t index = 0; index < m_config.messageWorkerCount; ++index)
        {
            m_dispatchThreads.emplace_back(&OneBotClientTransport::DispatchLoop, this);
        }
        return true;
    }

    void OneBotClientTransport::Stop()
    {
        if (m_reading.exchange(false))
        {
            if (m_readThread.joinable())
            {
                m_readThread.join();
            }
        }

        if (m_dispatching.exchange(false))
        {
            m_queueCondition.notify_all();
            for (std::thread& worker : m_dispatchThreads)
            {
                if (worker.joinable())
                {
                    worker.join();
                }
            }
            m_dispatchThreads.clear();
        }

        if (m_client)
        {
            m_client->Close();
            m_client.reset();
        }

        {
            std::lock_guard<std::mutex> guard(m_queueMutex);
            m_eventQueue.clear();
            m_activeSessions.clear();
        }

        {
            std::lock_guard<std::mutex> guard(m_stateMutex);
            m_state = TransportState::Stopped;
            m_connectedAccounts.clear();
        }
    }

    TransportState OneBotClientTransport::GetState() const
    {
        std::lock_guard<std::mutex> guard(m_stateMutex);
        return m_state;
    }

    std::vector<std::string> OneBotClientTransport::GetConnectedAccounts() const
    {
        std::lock_guard<std::mutex> guard(m_stateMutex);
        return m_connectedAccounts;
    }

    void OneBotClientTransport::SetEventHandler(EventHandler handler)
    {
        std::lock_guard<std::mutex> guard(m_stateMutex);
        m_eventHandler = std::move(handler);
    }

    std::string OneBotClientTransport::NextEcho()
    {
        const std::uint64_t value = ++m_echoCounter;
        return std::string("c") + std::to_string(value);
    }

    ActionResponse OneBotClientTransport::CallAction(const ActionRequest& request)
    {
        if (!m_client || !m_client->IsOpen())
        {
            ActionResponse failed;
            failed.SetFailureReason("onebot client is not connected");
            return failed;
        }

        const std::string echo = NextEcho();

        nlohmann::json payload;
        payload["action"] = request.GetAction();
        payload["echo"] = echo;
        if (request.GetParams().empty())
        {
            payload["params"] = nlohmann::json::object();
        }
        else
        {
            try
            {
                payload["params"] = nlohmann::json::parse(request.GetParams());
            }
            catch (const std::exception& error)
            {
                ActionResponse failed;
                failed.SetFailureReason(std::string("invalid params json: ") + error.what());
                return failed;
            }
        }

        if (!m_client->SendText(payload.dump(-1, ' ', false)))
        {
            ActionResponse failed;
            failed.SetFailureReason("send failed");
            return failed;
        }

        std::unique_lock<std::mutex> lock(m_pendingMutex);
        const bool ready = m_responseCondition.wait_for(
            lock,
            std::chrono::seconds(m_config.llmTimeoutSeconds),
            [this, &echo]() {
                return m_pendingResponses.find(echo) != m_pendingResponses.end();
            });

        if (!ready)
        {
            ActionResponse timeoutResponse;
            timeoutResponse.SetFailureReason("action response timeout");
            return timeoutResponse;
        }

        const ActionResponse response = m_pendingResponses.at(echo);
        m_pendingResponses.erase(echo);
        return response;
    }

    void OneBotClientTransport::ReadLoop()
    {
        while (m_reading.load() && m_client && m_client->IsOpen())
        {
            const bool alive = m_client->PumpMessages(
                [this](const std::string& text) { HandleText(text); });
            if (!alive)
            {
                break;
            }
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Warn, "onebot", "client read loop ended");
        }
    }

    void OneBotClientTransport::DispatchLoop()
    {
        while (true)
        {
            InboundEvent event;
            std::string sessionKey;

            {
                std::unique_lock<std::mutex> lock(m_queueMutex);
                m_queueCondition.wait(lock, [this]() {
                    return !m_dispatching.load() ||
                        std::any_of(m_eventQueue.begin(), m_eventQueue.end(), [this](const InboundEvent& queued) {
                            return m_activeSessions.find(queued.GetTarget().ToSessionId()) ==
                                   m_activeSessions.end();
                        });
                });

                if (!m_dispatching.load())
                {
                    return;
                }

                const auto ready = std::find_if(m_eventQueue.begin(), m_eventQueue.end(),
                    [this](const InboundEvent& queued) {
                        return m_activeSessions.find(queued.GetTarget().ToSessionId()) ==
                               m_activeSessions.end();
                    });
                if (ready == m_eventQueue.end())
                {
                    continue;
                }
                event = std::move(*ready);
                sessionKey = event.GetTarget().ToSessionId();
                m_eventQueue.erase(ready);
                m_activeSessions.insert(sessionKey);
            }

            EventHandler handler;
            {
                std::lock_guard<std::mutex> guard(m_stateMutex);
                handler = m_eventHandler;
            }

            bool discardQueuedMessages = false;
            if (handler)
            {
                try
                {
                    handler(event, discardQueuedMessages);
                }
                catch (const std::exception& error)
                {
                    if (m_logger)
                    {
                        m_logger->Write(LogLevel::Error, "onebot",
                                        std::string("event handler threw: ") + error.what());
                    }
                }
                catch (...)
                {
                    if (m_logger)
                    {
                        m_logger->Write(LogLevel::Error, "onebot",
                                        "event handler threw unknown exception");
                    }
                }
            }

            std::size_t discarded = 0;
            {
                std::lock_guard<std::mutex> guard(m_queueMutex);
                if (discardQueuedMessages)
                {
                    discarded = DiscardQueuedMessages(m_eventQueue);
                }
                m_activeSessions.erase(sessionKey);
            }
            m_queueCondition.notify_all();
            if (m_logger && discarded > 0)
            {
                m_logger->Write(LogLevel::Info, "onebot",
                                "discarded queued messages=" + std::to_string(discarded));
            }
        }
    }

    void OneBotClientTransport::HandleText(const std::string& text)
    {
        if (OneBotProtocol::IsActionResponse(text))
        {
            HandleActionResponse(text);
            return;
        }
        HandleEvent(text);
    }

    void OneBotClientTransport::HandleActionResponse(const std::string& text)
    {
        std::string echo;
        ActionResponse response;
        if (!OneBotProtocol::ParseActionResponse(text, echo, response))
        {
            return;
        }

        {
            std::lock_guard<std::mutex> guard(m_pendingMutex);
            m_pendingResponses[echo] = response;
        }
        m_responseCondition.notify_all();
    }

    void OneBotClientTransport::HandleEvent(const std::string& text)
    {
        const InboundEvent event = OneBotProtocol::ParseEvent(text);
        if (event.GetKind() == EventKind::Unknown)
        {
            return;
        }

        EventHandler handler;
        {
            std::lock_guard<std::mutex> guard(m_stateMutex);
            handler = m_eventHandler;
        }

        if (!handler)
        {
            return;
        }

        InboundEvent queued = event;
        {
            std::lock_guard<std::mutex> guard(m_queueMutex);
            m_eventQueue.push_back(std::move(queued));
        }
        m_queueCondition.notify_one();
    }
}
