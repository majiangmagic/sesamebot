#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "sesame/core/IScheduler.h"
#include "sesame/logging/Logger.h"

namespace sesame
{
    // 单个定时任务的内部记录
    class ScheduledEntry
    {
    public:
        // 任务标识
        std::string id;

        // 任务名称，用于按插件批量取消
        std::string name;

        // 间隔秒数，0 表示只执行一次
        std::uint64_t intervalSeconds = 0;

        // 下一次应执行的时刻
        std::chrono::steady_clock::time_point nextRunAt;

        // 任务回调
        ScheduledTask task;

        // 是否仍然有效
        bool active = true;
    };

    // 调度器实现：一个计时线程负责到点入队，一个执行线程串行执行任务
    class TaskScheduler final : public IScheduler
    {
    public:
        // 以日志器构造调度器，构造后立即开始工作
        explicit TaskScheduler(std::shared_ptr<ILogger> logger);

        // 析构时停止全部线程
        ~TaskScheduler() override;

        // 注册固定间隔任务
        std::string ScheduleInterval(const std::string& name,
                                     std::uint64_t intervalSeconds,
                                     ScheduledTask task) override;

        // 注册一次性延迟任务
        std::string ScheduleOnce(const std::string& name,
                                 std::uint64_t delaySeconds,
                                 ScheduledTask task) override;

        // 取消指定任务
        bool Cancel(const std::string& taskId) override;

        // 取消某个名字下的全部任务
        std::size_t CancelByName(const std::string& name) override;

        // 返回任务数量
        std::size_t GetTaskCount() const override;

        // 停止调度器，等待线程退出
        void Stop();

    private:
        // 计时线程主循环
        void TimerLoop();

        // 执行线程主循环
        void WorkerLoop();

        // 生成任务标识
        std::string NextTaskId();

        // 日志器
        std::shared_ptr<ILogger> m_logger;

        // 任务表
        std::vector<std::shared_ptr<ScheduledEntry>> m_entries;

        // 保护任务表的互斥量
        mutable std::mutex m_entriesMutex;

        // 待执行任务队列
        std::deque<std::shared_ptr<ScheduledEntry>> m_readyQueue;

        // 保护队列的互斥量
        std::mutex m_queueMutex;

        // 队列非空时唤醒执行线程
        std::condition_variable m_queueCondition;

        // 计时线程
        std::thread m_timerThread;

        // 执行线程
        std::thread m_workerThread;

        // 是否继续运行
        std::atomic<bool> m_running;

        // 任务标识自增序号
        std::atomic<std::uint64_t> m_taskCounter;
    };
}
