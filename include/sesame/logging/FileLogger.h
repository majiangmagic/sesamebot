#pragma once

#include <fstream>
#include <mutex>
#include <string>

#include "sesame/logging/Logger.h"

namespace sesame
{
    // 文件日志器：每条日志立即刷盘，进程意外终止也不丢关键记录
    class FileLogger final : public ILogger
    {
    public:
        // 以最低级别、文件路径与是否同步输出到控制台构造
        FileLogger(LogLevel minimumLevel, std::string path, bool alsoWriteToConsole);

        // 设置文件编码；true 表示写 GBK（Windows 控制台/记事本直接可读），false 写 UTF-8
        void SetWindowsEncoding(bool enabled);

        // 析构时刷盘并关闭文件
        ~FileLogger() override;

        // 输出一条日志并立即落盘
        void Write(LogLevel level,
                   const std::string& module,
                   const std::string& message) override;

        // 设置最低输出级别
        void SetMinimumLevel(LogLevel level) override;

        // 返回当前最低输出级别
        LogLevel GetMinimumLevel() const override;

        // 返回日志文件是否成功打开
        bool IsOpen() const;

        // 返回打开失败原因，成功时为空
        const std::string& GetOpenError() const;

        // 返回当前日志文件路径
        const std::string& GetPath() const;

    private:
        // 在已持锁状态下写入一行并刷盘
        void WriteUnlocked(LogLevel level,
                           const std::string& module,
                           const std::string& message);

        // 保护文件写入的互斥量
        mutable std::mutex m_mutex;

        // 日志文件流
        std::ofstream m_stream;

        // 日志文件路径
        std::string m_path;

        // 打开失败原因
        std::string m_openError;

        // 是否同时输出到控制台
        bool m_alsoWriteToConsole;

        // 当前最低输出级别
        LogLevel m_minimumLevel;

        // 是否按 GBK 写文件
        bool m_windowsEncoding = true;
    };
}
