#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace sesame
{
    // 定时任务回调
    using ScheduledTask = std::function<void()>;

    // 调度器接口：内置能力与插件共用同一套定时机制
    class IScheduler
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~IScheduler() = default;

        // 注册固定间隔任务，返回任务标识；间隔小于 1 秒按 1 秒处理
        virtual std::string ScheduleInterval(const std::string& name,
                                             std::uint64_t intervalSeconds,
                                             ScheduledTask task) = 0;

        // 注册只执行一次的延迟任务，返回任务标识
        virtual std::string ScheduleOnce(const std::string& name,
                                         std::uint64_t delaySeconds,
                                         ScheduledTask task) = 0;

        // 取消任务，成功返回 true
        virtual bool Cancel(const std::string& taskId) = 0;

        // 取消某个名字下的全部任务，插件卸载时使用
        virtual std::size_t CancelByName(const std::string& name) = 0;

        // 返回当前任务数量
        virtual std::size_t GetTaskCount() const = 0;
    };
}
