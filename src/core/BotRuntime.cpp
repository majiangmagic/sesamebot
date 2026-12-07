#include "sesame/core/BotRuntime.h"

#include <sstream>

namespace sesame
{
    BotRuntime::BotRuntime(RuntimeConfig config, std::shared_ptr<ILogger> logger)
        : m_config(std::move(config)), m_logger(std::move(logger))
    {
    }

    StartupReport BotRuntime::Start()
    {
        StartupReport report;

        if (m_running)
        {
            report.succeeded = true;
            report.failureReason = "already running";
            return report;
        }

        if (!m_logger)
        {
            report.succeeded = false;
            report.failureReason = "logger is not available";
            return report;
        }

        if (m_config.listenPort == 0)
        {
            m_logger->Write(LogLevel::Error, "runtime", "listen port is invalid");
            report.succeeded = false;
            report.failureReason = "listen port is invalid";
            return report;
        }

        if (m_config.maxAgentSteps == 0)
        {
            m_logger->Write(LogLevel::Warn, "runtime", "max agent steps is zero, using 1");
            m_config.maxAgentSteps = 1;
        }

        std::ostringstream summary;
        summary << "listen=" << m_config.listenHost << ":" << m_config.listenPort
                << " model=" << m_config.llmModel
                << " maxAgentSteps=" << m_config.maxAgentSteps
                << " messageWorkersPerSession=" << m_config.messageWorkerCount
                << " historyLimit=" << m_config.historyLimit
                << " continuationWindow=" << m_config.continuationWindowSeconds << "s"
                << " pluginDirectory=" << m_config.pluginDirectory;
        report.configSummary = summary.str();

        m_logger->Write(LogLevel::Info, "runtime", "configuration loaded: " + report.configSummary);
        m_logger->Write(LogLevel::Info, "runtime", "runtime started");

        m_running = true;
        report.succeeded = true;
        return report;
    }

    void BotRuntime::Stop()
    {
        if (!m_running)
        {
            return;
        }

        m_logger->Write(LogLevel::Info, "runtime", "runtime stopping");
        {
            std::lock_guard<std::mutex> guard(m_sessionsMutex);
            m_sessions.clear();
            m_sessionMutexes.clear();
        }
        m_running = false;
        m_logger->Write(LogLevel::Info, "runtime", "runtime stopped");
    }

    Session& BotRuntime::AcquireSession(const SessionId& sessionId)
    {
        std::lock_guard<std::mutex> guard(m_sessionsMutex);
        const auto existing = m_sessions.find(sessionId);
        if (existing != m_sessions.end())
        {
            return existing->second;
        }

        const auto inserted = m_sessions.emplace(
            sessionId, Session(sessionId, m_config.historyLimit));
        return inserted.first->second;
    }

    std::shared_ptr<std::mutex> BotRuntime::AcquireSessionMutex(const SessionId& sessionId)
    {
        std::lock_guard<std::mutex> guard(m_sessionsMutex);
        auto& sessionMutex = m_sessionMutexes[sessionId];
        if (!sessionMutex)
        {
            sessionMutex = std::make_shared<std::mutex>();
        }
        return sessionMutex;
    }

    std::size_t BotRuntime::GetSessionCount() const
    {
        std::lock_guard<std::mutex> guard(m_sessionsMutex);
        return m_sessions.size();
    }

    const RuntimeConfig& BotRuntime::GetConfig() const
    {
        return m_config;
    }

    void BotRuntime::SetStore(IStore* store)
    {
        m_store = store;
    }

    IStore* BotRuntime::GetStore() const
    {
        return m_store;
    }
}
