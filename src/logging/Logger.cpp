#include "sesame/logging/Logger.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace sesame
{
    // 把时间点格式化为带毫秒的本地时间串
    static std::string FormatNow()
    {
        const auto now = std::chrono::system_clock::now();
        const auto seconds = std::chrono::system_clock::to_time_t(now);
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                                now.time_since_epoch())
                                .count() %
                            1000;

        std::tm localTime{};
#if defined(_WIN32)
        localtime_s(&localTime, &seconds);
#else
        localtime_r(&seconds, &localTime);
#endif

        std::ostringstream stream;
        stream << std::put_time(&localTime, "%Y-%m-%d %H:%M:%S")
               << '.' << std::setw(3) << std::setfill('0') << millis;
        return stream.str();
    }

    ConsoleLogger::ConsoleLogger(LogLevel minimumLevel)
        : m_minimumLevel(minimumLevel)
    {
    }

    void ConsoleLogger::Write(LogLevel level,
                              const std::string& module,
                              const std::string& message)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (level < m_minimumLevel)
        {
            return;
        }

        std::fprintf(stdout, "%s [%s] [%s] %s\n",
                     FormatNow().c_str(),
                     LevelToText(level),
                     module.c_str(),
                     message.c_str());
        std::fflush(stdout);
    }

    void ConsoleLogger::SetMinimumLevel(LogLevel level)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_minimumLevel = level;
    }

    LogLevel ConsoleLogger::GetMinimumLevel() const
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        return m_minimumLevel;
    }

    const char* ConsoleLogger::LevelToText(LogLevel level)
    {
        switch (level)
        {
        case LogLevel::Trace:
            return "TRACE";
        case LogLevel::Debug:
            return "DEBUG";
        case LogLevel::Info:
            return "INFO ";
        case LogLevel::Warn:
            return "WARN ";
        case LogLevel::Error:
            return "ERROR";
        case LogLevel::Fatal:
            return "FATAL";
        default:
            return "UNKWN";
        }
    }
}
