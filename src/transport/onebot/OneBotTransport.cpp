#include "sesame/transport/onebot/OneBotTransport.h"

#include <algorithm>
#include <chrono>

#include <nlohmann/json.hpp>

#include "sesame/transport/onebot/OneBotProtocol.h"
#include "InboundEventQueue.h"

namespace sesame
{

    OneBotTransport::OneBotTransport(RuntimeConfig config, std::shared_ptr<ILogger> logger)
        : m_config(std::move(config)),
          m_logger(std::move(logger)),
          m_state(TransportState::Stopped),
          m_echoCounter(0),
          m_eventQueue(std::make_unique<InboundEventQueue>(
              m_config.messageWorkerCount, m_logger))
    {
    }

    OneBotTransport::~OneBotTransport()
    {
        Stop();
    }

    bool OneBotTransport::Start()
    {
        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "onebot", "start: creating websocket server");
        }

        m_server = std::make_unique<WebSocketServer>(
            m_config.listenHost, m_config.listenPort, m_config.accessToken, m_logger);

        m_eventQueue->Start([this](const InboundEvent& event) {
            EventHandler handler;
            {
                std::lock_guard<std::mutex> guard(m_stateMutex);
                handler = m_eventHandler;
            }
            if (handler)
            {
                handler(event);
            }
        });

        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "onebot", "start: invoking server start");
        }

        const bool started = m_server->Start(
            [this](const std::string& text) { HandleText(text); },
            [this](const std::string& remote) {
                {
                    std::lock_guard<std::mutex> guard(m_stateMutex);
                    m_state = TransportState::Connected;
                    m_connectedAccounts.push_back(remote);
                }
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Info, "onebot", "client attached: " + remote);
                }
            },
            [this](const std::string& remote) {
                {
                    std::lock_guard<std::mutex> guard(m_stateMutex);
                    m_connectedAccounts.erase(
                        std::remove(m_connectedAccounts.begin(),
                                    m_connectedAccounts.end(),
                                    remote),
                        m_connectedAccounts.end());
                    if (m_connectedAccounts.empty())
                    {
                        m_state = TransportState::Listening;
                    }
                }
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Info, "onebot", "client detached: " + remote);
                }
            });

        if (!started)
        {
            m_eventQueue->Stop();
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "onebot", "transport failed to start");
            }
            return false;
        }

        {
            std::lock_guard<std::mutex> guard(m_stateMutex);
            m_state = TransportState::Listening;
        }

        return true;
    }

    void OneBotTransport::Stop()
    {
        m_eventQueue->Stop();

        if (m_server)
        {
            m_server->Stop();
            m_server.reset();
        }

        {
            std::lock_guard<std::mutex> guard(m_stateMutex);
            m_state = TransportState::Stopped;
            m_connectedAccounts.clear();
        }
    }

    TransportState OneBotTransport::GetState() const
    {
        std::lock_guard<std::mutex> guard(m_stateMutex);
        return m_state;
    }

    std::vector<std::string> OneBotTransport::GetConnectedAccounts() const
    {
        std::lock_guard<std::mutex> guard(m_stateMutex);
        return m_connectedAccounts;
    }

    void OneBotTransport::SetEventHandler(EventHandler handler)
    {
        std::lock_guard<std::mutex> guard(m_stateMutex);
        m_eventHandler = std::move(handler);
    }

    std::string OneBotTransport::NextEcho()
    {
        const std::uint64_t value = ++m_echoCounter;
        return std::string("echo-") + std::to_string(value);
    }

    ActionResponse OneBotTransport::CallAction(const ActionRequest& request)
    {
        ActionRequest working = request;
        const std::string echo = NextEcho();
        working.SetEcho(echo);

        nlohmann::json payload;
        payload["action"] = working.GetAction();
        payload["echo"] = echo;

        // 参数为空时传空对象，保证协议端解析稳定
        if (working.GetParams().empty())
        {
            payload["params"] = nlohmann::json::object();
        }
        else
        {
            try
            {
                payload["params"] = nlohmann::json::parse(working.GetParams());
            }
            catch (const std::exception& error)
            {
                ActionResponse failed;
                failed.SetFailureReason(std::string("invalid params json: ") + error.what());
                return failed;
            }
        }

        if (!m_server || m_server->Broadcast(payload.dump(-1, ' ', false)) == 0)
        {
            ActionResponse failed;
            failed.SetFailureReason("no active onebot connection");
            return failed;
        }

        std::unique_lock<std::mutex> lock(m_pendingMutex);
        const auto ready = m_responseCondition.wait_for(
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

    void OneBotTransport::HandleText(const std::string& text)
    {
        if (OneBotProtocol::IsActionResponse(text))
        {
            HandleActionResponse(text);
            return;
        }

        HandleEvent(text);
    }

    void OneBotTransport::HandleActionResponse(const std::string& text)
    {
        std::string echo;
        ActionResponse response;

        // 解析逻辑集中在 OneBotProtocol，服务端与客户端共用同一份实现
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

    void OneBotTransport::HandleEvent(const std::string& text)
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

        // 未注册处理器时直接丢弃，避免无意义入队
        if (!handler)
        {
            return;
        }

        m_eventQueue->Enqueue(event);
    }

}
