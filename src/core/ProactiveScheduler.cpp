#include "sesame/core/ProactiveScheduler.h"

#include <ctime>
#include <mutex>
#include <sstream>

#include "sesame/core/SessionHistory.h"
#include "sesame/storage/IStore.h"

namespace sesame
{
    namespace
    {
        // 主动回合的系统指令：让模型自己决定说不说话
        const char* PROACTIVE_INSTRUCTION =
            "[系统] 你自己醒了，现在是主动回合。\n"
            "先看看这个群最近在聊什么：如果有值得接的话就说一句；"
            "如果没什么可说的，就只输出 <skip>，不要硬凑。\n"
            "不要解释你是被唤醒的，也不要说自己在主动找话说。";

        // 模型选择不说话时输出的标记
        const char* SKIP_MARKER = "<skip>";
    }

    ProactiveScheduler::ProactiveScheduler(RuntimeConfig config,
                                           AgentLoop& agentLoop,
                                           IMessageSender& sender,
                                           BotRuntime& runtime,
                                           std::shared_ptr<ILogger> logger,
                                           MessageContext::FetchQuote fetchQuote,
                                           MessageContext::FetchForward fetchForward)
        : m_config(std::move(config)),
          m_agentLoop(agentLoop),
          m_sender(sender),
          m_runtime(runtime),
          m_logger(std::move(logger)),
          m_fetchQuote(std::move(fetchQuote)),
          m_fetchForward(std::move(fetchForward))
    {
    }

    bool ProactiveScheduler::IsRunning() const
    {
        return m_running;
    }

    std::size_t ProactiveScheduler::GetTargetCount() const
    {
        return m_targets.size();
    }

    std::string ProactiveScheduler::BuildProactivePrompt() const
    {
        return m_systemPrompt + "\n\n" + PROACTIVE_INSTRUCTION;
    }

    bool ProactiveScheduler::Start(IScheduler& scheduler, const std::string& systemPrompt)
    {
        if (m_running)
        {
            return true;
        }

        m_systemPrompt = systemPrompt;

        // 解析目标群号，逗号分隔；非法条目直接跳过
        std::stringstream stream(m_config.proactiveGroups);
        std::string item;
        while (std::getline(stream, item, ','))
        {
            std::size_t begin = 0;
            while (begin < item.size() && (item[begin] == ' ' || item[begin] == '\t'))
            {
                ++begin;
            }
            if (begin >= item.size())
            {
                continue;
            }

            try
            {
                const std::int64_t value = std::stoll(item.substr(begin));
                if (value > 0)
                {
                    m_targets.push_back(value);
                }
            }
            catch (...)
            {
            }
        }

        if (m_targets.empty())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Info, "proactive",
                                "no target groups configured, proactive stays idle");
            }
            return false;
        }

        const std::uint64_t intervalSeconds =
            static_cast<std::uint64_t>(m_config.proactiveIntervalMinutes) * 60;

        m_taskId = scheduler.ScheduleInterval(
            "proactive", intervalSeconds, [this]() { RunOnce(); });

        if (m_taskId.empty())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "proactive",
                                "failed to register proactive task");
            }
            return false;
        }

        m_running = true;
        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "proactive",
                            "task registered: " + m_taskId +
                                " targets=" + std::to_string(m_targets.size()) +
                                " intervalMinutes=" +
                                std::to_string(m_config.proactiveIntervalMinutes));
        }
        return true;
    }

    void ProactiveScheduler::Stop(IScheduler& scheduler)
    {
        if (!m_running)
        {
            return;
        }

        scheduler.Cancel(m_taskId);
        m_taskId.clear();
        m_running = false;

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "proactive", "task cancelled");
        }
    }

    void ProactiveScheduler::RestoreHistory(const std::string& sessionKey)
    {
        IStore* store = m_runtime.GetStore();
        if (store == nullptr || !store->IsOpen())
        {
            return;
        }

        Session& session = m_runtime.AcquireSession(sessionKey);
        if (!session.GetTurns().empty())
        {
            return;
        }

        const std::vector<StoredTurn> stored =
            store->LoadRecentTurns(sessionKey, m_config.historyLimit);
        for (const StoredTurn& turn : stored)
        {
            const ConversationTurn::Speaker speaker =
                (turn.speaker == "assistant") ? ConversationTurn::Speaker::Assistant
                                              : ConversationTurn::Speaker::User;
            session.AppendTurn(ConversationTurn(speaker, turn.text));
        }

        if (m_logger && !stored.empty())
        {
            m_logger->Write(LogLevel::Debug, "proactive",
                            "restored " + std::to_string(stored.size()) + " turns for " +
                                sessionKey);
        }
    }

    bool ProactiveScheduler::IsWithinActiveHours() const
    {
        const std::size_t start = m_config.proactiveActiveStart;
        const std::size_t end = m_config.proactiveActiveEnd;

        // 起止相同表示全天不限
        if (start == end)
        {
            return true;
        }

        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_s(&local, &now);
        const std::size_t hour = static_cast<std::size_t>(local.tm_hour);

        if (start < end)
        {
            return hour >= start && hour < end;
        }
        // 跨午夜，例如 22 点到次日 6 点
        return hour >= start || hour < end;
    }

    void ProactiveScheduler::RunOnce()
    {
        if (m_targets.empty())
        {
            return;
        }

        if (!IsWithinActiveHours())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Debug, "proactive",
                                "outside active hours (" +
                                    std::to_string(m_config.proactiveActiveStart) + "-" +
                                    std::to_string(m_config.proactiveActiveEnd) +
                                    "), skipped this round");
            }
            return;
        }

        for (const std::int64_t groupNumber : m_targets)
        {
            WakeSession(groupNumber);
        }
    }

    void ProactiveScheduler::WakeSession(std::int64_t groupNumber)
    {
        const MessageTarget target(TargetKind::Group, groupNumber);
        const std::string sessionKey = target.ToSessionId();
        const auto sessionMutex = m_runtime.AcquireSessionMutex(sessionKey);
        std::lock_guard<std::mutex> sessionGuard(*sessionMutex);

        // 主动回合依赖历史判断话题，先确保历史已从存储恢复
        RestoreHistory(sessionKey);

        Session& session = m_runtime.AcquireSession(sessionKey);
        if (session.GetTurns().empty())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Debug, "proactive",
                                "skip " + sessionKey + ": no history to continue");
            }
            return;
        }

        MessageContext formatter(m_fetchQuote, m_fetchForward);
        const auto history = SessionHistoryBuilder::Build(session, m_config.historyInjectTurns,
            [&](const std::string& text) { return formatter.Format(text); });

        const ToolContext context(target, 0);
        const AgentResult result = m_agentLoop.Run(
            context, BuildProactivePrompt(), history,
            std::string("[系统] 主动回合开始，请按指令判断是否说话。"));

        if (!result.succeeded)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "proactive",
                                "agent failed for " + sessionKey + ": " + result.failureReason);
            }
            return;
        }

        // 模型选择不说话时不做任何发送
        if (result.silent || result.finalText.find(SKIP_MARKER) != std::string::npos ||
            (result.finalText.empty() && context.GetDeferredReplies().empty()))
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Info, "proactive",
                                "stayed silent in " + sessionKey);
            }
            return;
        }

        const bool delivered = SendFinalReply(m_sender, context, result.finalText);
        SendDeferredReplies(m_sender, context);
        if (delivered)
        {
            session.NoteAssistantReply(result.finalText);
            session.AppendTurn(ConversationTurn(ConversationTurn::Speaker::Assistant,
                                                result.finalText));
        }

        if (m_logger)
        {
            m_logger->Write(delivered ? LogLevel::Info : LogLevel::Error, "proactive",
                            "woke " + sessionKey + " steps=" + std::to_string(result.steps) +
                                " delivered=" + (delivered ? "yes" : "no") +
                                " bytes=" + std::to_string(result.finalText.size()));
        }
    }
}
