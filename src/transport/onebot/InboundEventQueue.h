#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include "sesame/api/InboundEvent.h"
#include "sesame/logging/Logger.h"

namespace sesame
{
    class InboundEventQueue
    {
    public:
        using Handler = std::function<void(const InboundEvent&)>;

        InboundEventQueue(std::size_t workersPerSession, std::shared_ptr<ILogger> logger)
            : m_workersPerSession(workersPerSession == 0 ? 1 : workersPerSession),
              m_logger(std::move(logger))
        {
        }

        ~InboundEventQueue()
        {
            Stop();
        }

        void Start(Handler handler)
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            m_handler = std::move(handler);
            m_running = true;
        }

        void Stop()
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_running = false;
            for (auto& entry : m_sessions)
            {
                entry.second.events.clear();
            }
            m_idleCondition.wait(lock, [this]() { return m_activeWorkers == 0; });
            m_sessions.clear();
            m_handler = {};
        }

        void Enqueue(InboundEvent event)
        {
            const std::string sessionKey = event.GetTarget().ToSessionId();
            bool launchWorker = false;
            {
                std::lock_guard<std::mutex> guard(m_mutex);
                if (!m_running)
                {
                    return;
                }

                SessionQueue& session = m_sessions[sessionKey];
                session.events.push_back(std::move(event));
                if (session.activeWorkers < m_workersPerSession)
                {
                    ++session.activeWorkers;
                    ++m_activeWorkers;
                    launchWorker = true;
                }
            }

            if (launchWorker)
            {
                LaunchWorker(sessionKey);
            }
        }

    private:
        struct SessionQueue
        {
            std::deque<InboundEvent> events;
            std::size_t activeWorkers = 0;
        };

        void LaunchWorker(const std::string& sessionKey)
        {
            try
            {
                std::thread(&InboundEventQueue::WorkerLoop, this, sessionKey).detach();
            }
            catch (const std::exception& error)
            {
                WorkerLaunchFailed(sessionKey, error.what());
            }
            catch (...)
            {
                WorkerLaunchFailed(sessionKey, "unknown error");
            }
        }

        void WorkerLaunchFailed(const std::string& sessionKey, const std::string& reason)
        {
            {
                std::lock_guard<std::mutex> guard(m_mutex);
                const auto session = m_sessions.find(sessionKey);
                if (session != m_sessions.end() && session->second.activeWorkers > 0)
                {
                    --session->second.activeWorkers;
                    --m_activeWorkers;
                    if (session->second.activeWorkers == 0 && session->second.events.empty())
                    {
                        m_sessions.erase(session);
                    }
                }
            }
            m_idleCondition.notify_all();
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "onebot",
                                "cannot start message worker: " + reason);
            }
        }

        void WorkerLoop(const std::string& sessionKey)
        {
            while (true)
            {
                InboundEvent event;
                Handler handler;
                {
                    std::lock_guard<std::mutex> guard(m_mutex);
                    const auto session = m_sessions.find(sessionKey);
                    if (!m_running || session == m_sessions.end() ||
                        session->second.events.empty())
                    {
                        if (session != m_sessions.end())
                        {
                            --session->second.activeWorkers;
                            if (session->second.activeWorkers == 0)
                            {
                                m_sessions.erase(session);
                            }
                        }
                        --m_activeWorkers;
                        m_idleCondition.notify_all();
                        return;
                    }

                    event = std::move(session->second.events.front());
                    session->second.events.pop_front();
                    handler = m_handler;
                }

                try
                {
                    if (handler)
                    {
                        handler(event);
                    }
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
        }

        const std::size_t m_workersPerSession;
        std::shared_ptr<ILogger> m_logger;
        std::unordered_map<std::string, SessionQueue> m_sessions;
        std::size_t m_activeWorkers = 0;
        bool m_running = false;
        Handler m_handler;
        std::mutex m_mutex;
        std::condition_variable m_idleCondition;
    };
}
