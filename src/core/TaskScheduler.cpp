#include "sesame/core/TaskScheduler.h"

#include <algorithm>

namespace sesame
{
    TaskScheduler::TaskScheduler(std::shared_ptr<ILogger> logger)
        : m_logger(std::move(logger)), m_running(true), m_taskCounter(0)
    {
        m_timerThread = std::thread(&TaskScheduler::TimerLoop, this);
        m_workerThread = std::thread(&TaskScheduler::WorkerLoop, this);
    }

    TaskScheduler::~TaskScheduler()
    {
        Stop();
    }

    void TaskScheduler::Stop()
    {
        if (!m_running.exchange(false))
        {
            return;
        }

        m_queueCondition.notify_all();

        if (m_timerThread.joinable())
        {
            m_timerThread.join();
        }
        if (m_workerThread.joinable())
        {
            m_workerThread.join();
        }

        std::scoped_lock lock(m_entriesMutex, m_queueMutex);
        m_readyQueue.clear();
        m_entries.clear();
    }

    std::string TaskScheduler::NextTaskId()
    {
        const std::uint64_t value = ++m_taskCounter;
        return "task-" + std::to_string(value);
    }

    std::string TaskScheduler::ScheduleInterval(const std::string& name,
                                                std::uint64_t intervalSeconds,
                                                ScheduledTask task)
    {
        if (!task)
        {
            return std::string();
        }

        // 间隔过小会打满 CPU，强制下限 1 秒
        const std::uint64_t effective = intervalSeconds < 1 ? 1 : intervalSeconds;

        auto entry = std::make_shared<ScheduledEntry>();
        entry->id = NextTaskId();
        entry->name = name;
        entry->intervalSeconds = effective;
        entry->nextRunAt = std::chrono::steady_clock::now() +
                           std::chrono::seconds(effective);
        entry->task = std::move(task);

        {
            std::lock_guard<std::mutex> guard(m_entriesMutex);
            m_entries.push_back(entry);
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "scheduler",
                            "interval task registered: " + entry->id + " name=" + name +
                                " intervalSeconds=" + std::to_string(effective));
        }
        return entry->id;
    }

    std::string TaskScheduler::ScheduleOnce(const std::string& name,
                                            std::uint64_t delaySeconds,
                                            ScheduledTask task)
    {
        if (!task)
        {
            return std::string();
        }

        auto entry = std::make_shared<ScheduledEntry>();
        entry->id = NextTaskId();
        entry->name = name;
        entry->intervalSeconds = 0;
        entry->nextRunAt = std::chrono::steady_clock::now() +
                           std::chrono::seconds(delaySeconds == 0 ? 1 : delaySeconds);
        entry->task = std::move(task);

        {
            std::lock_guard<std::mutex> guard(m_entriesMutex);
            m_entries.push_back(entry);
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "scheduler",
                            "one-shot task registered: " + entry->id + " name=" + name +
                                " delaySeconds=" + std::to_string(delaySeconds));
        }
        return entry->id;
    }

    bool TaskScheduler::Cancel(const std::string& taskId)
    {
        std::lock_guard<std::mutex> guard(m_entriesMutex);
        for (auto& entry : m_entries)
        {
            if (entry && entry->id == taskId)
            {
                entry->active = false;
                return true;
            }
        }
        return false;
    }

    std::size_t TaskScheduler::CancelByName(const std::string& name)
    {
        std::lock_guard<std::mutex> guard(m_entriesMutex);
        std::size_t cancelled = 0;
        for (auto& entry : m_entries)
        {
            if (entry && entry->active && entry->name == name)
            {
                entry->active = false;
                ++cancelled;
            }
        }
        return cancelled;
    }

    std::size_t TaskScheduler::GetTaskCount() const
    {
        std::lock_guard<std::mutex> guard(m_entriesMutex);
        std::size_t count = 0;
        for (const auto& entry : m_entries)
        {
            if (entry && entry->active)
            {
                ++count;
            }
        }
        return count;
    }

    void TaskScheduler::TimerLoop()
    {
        while (m_running.load())
        {
            // 200ms 粒度足以支撑秒级任务，同时保持低唤醒频率
            std::this_thread::sleep_for(std::chrono::milliseconds(200));

            if (!m_running.load())
            {
                break;
            }

            const auto now = std::chrono::steady_clock::now();
            std::vector<std::shared_ptr<ScheduledEntry>> due;

            {
                std::lock_guard<std::mutex> guard(m_entriesMutex);
                for (auto& entry : m_entries)
                {
                    if (!entry || !entry->active)
                    {
                        continue;
                    }
                    if (now < entry->nextRunAt)
                    {
                        continue;
                    }

                    due.push_back(entry);

                    if (entry->intervalSeconds > 0)
                    {
                        // 固定间隔：从当前时刻重新计算，避免任务耗时导致漂移累积
                        entry->nextRunAt = now + std::chrono::seconds(entry->intervalSeconds);
                    }
                    else
                    {
                        entry->active = false;
                    }
                }

                // 清理已结束的一次性任务
                m_entries.erase(
                    std::remove_if(m_entries.begin(), m_entries.end(),
                                   [](const std::shared_ptr<ScheduledEntry>& entry) {
                                       return !entry || !entry->active;
                                   }),
                    m_entries.end());
            }

            if (due.empty())
            {
                continue;
            }

            {
                std::lock_guard<std::mutex> guard(m_queueMutex);
                for (auto& entry : due)
                {
                    m_readyQueue.push_back(entry);
                }
            }
            m_queueCondition.notify_all();
        }
    }

    void TaskScheduler::WorkerLoop()
    {
        while (m_running.load())
        {
            std::shared_ptr<ScheduledEntry> entry;

            {
                std::unique_lock<std::mutex> lock(m_queueMutex);
                m_queueCondition.wait_for(lock, std::chrono::milliseconds(200), [this]() {
                    return !m_readyQueue.empty() || !m_running.load();
                });

                if (!m_readyQueue.empty())
                {
                    entry = m_readyQueue.front();
                    m_readyQueue.pop_front();
                }
            }

            if (!entry || !entry->task)
            {
                continue;
            }

            // 任务异常不得终止执行线程，否则后续所有定时任务都会静默失效
            try
            {
                entry->task();
            }
            catch (const std::exception& error)
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Error, "scheduler",
                                    "task " + entry->id + " threw: " + error.what());
                }
            }
            catch (...)
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Error, "scheduler",
                                    "task " + entry->id + " threw unknown exception");
                }
            }
        }
    }
}
