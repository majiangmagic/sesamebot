#include "sesame/logging/FileLogger.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>

#define NOMINMAX
#include <windows.h>

namespace sesame
{
    namespace
    {
        // UTF-8 转 GBK：Windows 控制台和记事本默认按 ANSI 解码，
        // 写成 GBK 后中文直接可读，不必依赖 BOM
        std::string ToWindowsEncoding(const std::string& utf8)
        {
            if (utf8.empty())
            {
                return std::string();
            }

            const int wideLength = MultiByteToWideChar(
                CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
            if (wideLength <= 0)
            {
                return utf8;
            }

            std::wstring wide(static_cast<std::size_t>(wideLength), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
                                wide.data(), wideLength);

            const int ansiLength = WideCharToMultiByte(936, 0, wide.c_str(), wideLength,
                                                       nullptr, 0, nullptr, nullptr);
            if (ansiLength <= 0)
            {
                return utf8;
            }

            std::string ansi(static_cast<std::size_t>(ansiLength), '\0');
            WideCharToMultiByte(936, 0, wide.c_str(), wideLength, ansi.data(), ansiLength,
                                nullptr, nullptr);
            return ansi;
        }

        // 把当前时间格式化为带毫秒的本地时间串，控制台与文件格式保持一致
        std::string FormatTimestamp()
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
    }

    FileLogger::FileLogger(LogLevel minimumLevel, std::string path, bool alsoWriteToConsole)
        : m_path(std::move(path)),
          m_alsoWriteToConsole(alsoWriteToConsole),
            m_minimumLevel(minimumLevel),
          m_windowsEncoding(true)
        {
        std::error_code code;
        const auto filePath = std::filesystem::u8path(m_path);
        if (filePath.has_parent_path())
        {
            std::filesystem::create_directories(filePath.parent_path(), code);
        }

        m_stream.open(filePath, std::ios::out | std::ios::app | std::ios::binary);
        if (!m_stream.is_open())
        {
            m_openError = "cannot open log file: " + m_path;
            return;
        }

        // 只有 UTF-8 模式才写 BOM；GBK 模式加了 BOM 反而会让读取端判断错编码
        // 没有 BOM 时中文会显示成乱码，加上 BOM 才能自动识别
        std::error_code sizeCode;
        const std::uintmax_t existingSize = std::filesystem::file_size(filePath, sizeCode);
        if (!sizeCode && existingSize == 0 && !m_windowsEncoding)
        {
            m_stream.write("\xEF\xBB\xBF", 3);
            m_stream.flush();
        }
    }

    FileLogger::~FileLogger()
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (m_stream.is_open())
        {
            m_stream.flush();
            m_stream.close();
        }
    }

    void FileLogger::SetWindowsEncoding(bool enabled)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_windowsEncoding = enabled;
    }

    bool FileLogger::IsOpen() const
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        return m_stream.is_open();
    }

    const std::string& FileLogger::GetOpenError() const
    {
        return m_openError;
    }

    const std::string& FileLogger::GetPath() const
    {
        return m_path;
    }

    void FileLogger::WriteUnlocked(LogLevel level,
                                   const std::string& module,
                                   const std::string& message)
    {
        const std::string line = FormatTimestamp() + " [" + ConsoleLogger::LevelToText(level) +
                                 "] [" + module + "] " + message;

        if (m_stream.is_open())
        {
            // 按配置转码：GBK 让 Windows 控制台和记事本直接可读，
            // UTF-8 便于跨平台工具与日志采集
            const std::string output = m_windowsEncoding ? ToWindowsEncoding(line) : line;
            m_stream.write(output.c_str(), static_cast<std::streamsize>(output.size()));
            m_stream.put('\n');

            // 立即刷盘：进程被强制终止时也不丢最后几条日志
            m_stream.flush();
        }

        if (m_alsoWriteToConsole)
        {
            // 控制台同样要转码：Windows 控制台按代码页（通常是 936）解码，
            // 直接写 UTF-8 字节会显示成乱码
            const std::string consoleLine = ToWindowsEncoding(line);
            std::fprintf(stdout, "%s\n", consoleLine.c_str());
            std::fflush(stdout);
        }
    }

    void FileLogger::Write(LogLevel level,
                           const std::string& module,
                           const std::string& message)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (level < m_minimumLevel)
        {
            return;
        }
        WriteUnlocked(level, module, message);
    }

    void FileLogger::SetMinimumLevel(LogLevel level)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_minimumLevel = level;
    }

    LogLevel FileLogger::GetMinimumLevel() const
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        return m_minimumLevel;
    }
}
