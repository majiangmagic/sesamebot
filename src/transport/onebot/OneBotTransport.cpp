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
          m_dispatching(false)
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

        // 启动独立分发线程前清理诊断代码，保留正式启动路径
        m_dispatching = true;
        m_dispatchThreads.reserve(m_config.messageWorkerCount);
        for (std::size_t index = 0; index < m_config.messageWorkerCount; ++index)
        {
            m_dispatchThreads.emplace_back(&OneBotTransport::DispatchLoop, this);
        }

        return true;
    }

    void OneBotTransport::Stop()
    {
        // 先停止分发线程，避免其内部发起的动作调用在服务器关闭后长时间等待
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

        if (m_server)
        {
            m_server->Stop();
            m_server.reset();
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

    void OneBotTransport::DispatchLoop()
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

        // 入队后由分发线程串行处理，网络读线程继续读取动作响应
        InboundEvent queued = event;
        {
            std::lock_guard<std::mutex> guard(m_queueMutex);
            m_eventQueue.push_back(std::move(queued));
        }
        m_queueCondition.notify_one();
    }

}
