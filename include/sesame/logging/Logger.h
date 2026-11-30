#pragma once

#include <mutex>
#include <string>

namespace sesame
{
    // 日志级别，数值越大越严重
    enum class LogLevel
    {
        // 最细粒度，仅开发时开启
        Trace = 0,
        // 调试信息
        Debug = 1,
        // 正常运行信息
        Info = 2,
        // 可恢复的异常情况
        Warn = 3,
        // 功能失败的严重问题
        Error = 4,
        // 导致进程无法继续的问题
        Fatal = 5
    };

    // 日志器接口，插件与核心共享同一实现
    class ILogger
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~ILogger() = default;

        // 输出一条日志，module 为来源模块名
        virtual void Write(LogLevel level,
                           const std::string& module,
                           const std::string& message) = 0;

        // 设置最低输出级别
        virtual void SetMinimumLevel(LogLevel level) = 0;

        // 返回当前最低输出级别
        virtual LogLevel GetMinimumLevel() const = 0;
    };

    // 控制台日志器实现，线程安全，输出到标准输出
    class ConsoleLogger final : public ILogger
    {
    public:
        // 构造时可指定最低级别
        explicit ConsoleLogger(LogLevel minimumLevel = LogLevel::Info);

        // 输出日志到标准输出
        void Write(LogLevel level,
                   const std::string& module,
                   const std::string& message) override;

        // 设置最低输出级别
        void SetMinimumLevel(LogLevel level) override;

        // 返回当前最低输出级别
        LogLevel GetMinimumLevel() const override;

        // 把日志级别转成固定宽度的大写文本
        static const char* LevelToText(LogLevel level);

    private:
        // 保护最低级别读写的互斥量
        mutable std::mutex m_mutex;

        // 当前最低输出级别
        LogLevel m_minimumLevel;
    };
}
